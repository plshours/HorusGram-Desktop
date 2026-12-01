// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/chats/status_schedule.h"

#include "api/api_user_privacy.h"
#include "apiwrap.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "hoursgram/music/music_common.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QTime>

namespace HoursGram::Chats {
namespace {

using HoursGram::Music::Tr;

constexpr auto kDay = 24 * 60;
constexpr auto kCheckEach = 30 * crl::time(1000);

// Minutes from the start of the day. The whole day is always shown, an
// empty range is never shown, and a range may go over midnight.
struct Schedule {
	int from = 0;
	int till = kDay;

	friend inline bool operator==(const Schedule &, const Schedule &)
		= default;
};

enum class Mode {
	Default,
	Always,
	Never,
	Hours,
};

using Schedules = base::flat_map<uint64, Schedule>;

struct AccountState {
	Schedules schedules;
	base::flat_set<uint64> forgotten;
	base::flat_map<uint64, bool> applied;
	bool requesting = false;
};

struct State {
	bool loaded = false;
	base::flat_map<uint64, AccountState> accounts;
};

[[nodiscard]] State &Get() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString Path() {
	return cWorkingDir() + u"tdata/hoursgram_status.json"_q;
}

[[nodiscard]] int Clamp(int minutes) {
	return std::clamp(minutes, 0, kDay);
}

void Load() {
	auto &state = Get();
	if (state.loaded) {
		return;
	}
	state.loaded = true;
	auto file = QFile(Path());
	if (file.size() > 4 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto root = QJsonDocument::fromJson(file.readAll()).object();
	const auto accounts = root.value(u"accounts"_q).toObject();
	for (auto i = accounts.begin(); i != accounts.end(); ++i) {
		auto &account = state.accounts[i.key().toULongLong()];
		const auto peers = i.value().toObject();
		for (auto j = peers.begin(); j != peers.end(); ++j) {
			const auto value = j.value().toObject();
			account.schedules[j.key().toULongLong()] = Schedule{
				.from = Clamp(value.value(u"from"_q).toInt()),
				.till = Clamp(value.value(u"till"_q).toInt(kDay)),
			};
		}
	}
}

void Save() {
	auto accounts = QJsonObject();
	for (const auto &[id, account] : Get().accounts) {
		auto peers = QJsonObject();
		for (const auto &[peer, schedule] : account.schedules) {
			auto value = QJsonObject();
			value.insert(u"from"_q, schedule.from);
			value.insert(u"till"_q, schedule.till);
			peers.insert(QString::number(peer), value);
		}
		if (!peers.isEmpty()) {
			accounts.insert(QString::number(id), peers);
		}
	}
	auto root = QJsonObject();
	root.insert(u"accounts"_q, accounts);
	auto file = QFile(Path());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
	}
}

[[nodiscard]] Mode ModeOf(const std::optional<Schedule> &schedule) {
	if (!schedule) {
		return Mode::Default;
	} else if (schedule->from == schedule->till) {
		return Mode::Never;
	} else if (!schedule->from && schedule->till == kDay) {
		return Mode::Always;
	}
	return Mode::Hours;
}

[[nodiscard]] bool Visible(const Schedule &schedule, int now) {
	const auto from = schedule.from;
	const auto till = schedule.till;
	if (from == till) {
		return false;
	} else if (from < till) {
		return (now >= from) && (now < till);
	}
	return (now >= from) || (now < till);
}

[[nodiscard]] int NowMinutes() {
	const auto now = QTime::currentTime();
	return now.hour() * 60 + now.minute();
}

[[nodiscard]] QString TimeText(int minutes) {
	return u"%1:%2"_q
		.arg((minutes / 60) % 24, 2, 10, QChar('0'))
		.arg(minutes % 60, 2, 10, QChar('0'));
}

[[nodiscard]] std::optional<int> ParseTime(QString text) {
	static const auto re = QRegularExpression(
		u"^\\s*(\\d{1,2})(?:[:.\\s](\\d{1,2}))?\\s*$"_q);
	const auto match = re.match(text);
	if (!match.hasMatch()) {
		return std::nullopt;
	}
	const auto hours = match.captured(1).toInt();
	const auto minutes = match.captured(2).isEmpty()
		? 0
		: match.captured(2).toInt();
	if (hours > 24 || minutes > 59 || (hours == 24 && minutes)) {
		return std::nullopt;
	}
	return hours * 60 + minutes;
}

[[nodiscard]] bool Supported(not_null<PeerData*> peer) {
	if (peer->isSelf()) {
		return false;
	} else if (const auto user = peer->asUser()) {
		return !user->isBot() && !user->isServiceUser();
	}
	return peer->isChat() || peer->isMegagroup();
}

[[nodiscard]] std::optional<Schedule> ScheduleOf(not_null<PeerData*> peer) {
	Load();
	const auto &accounts = Get().accounts;
	const auto i = accounts.find(peer->session().userId().bare);
	if (i == end(accounts)) {
		return std::nullopt;
	}
	const auto j = i->second.schedules.find(peer->id.value);
	if (j == end(i->second.schedules)) {
		return std::nullopt;
	}
	return j->second;
}

void RemovePeer(
		std::vector<not_null<PeerData*>> &list,
		not_null<PeerData*> peer) {
	list.erase(ranges::remove(list, peer), end(list));
}

// Puts the chats into the exceptions of the rule as the hours say and
// returns whether the rule changed.
bool ApplyTo(
		Api::UserPrivacy::Rule &rule,
		not_null<Main::Session*> session,
		const base::flat_map<uint64, bool> &visible,
		const base::flat_set<uint64> &forgotten) {
	using Option = Api::UserPrivacy::Option;
	const auto was = std::pair(rule.always.peers, rule.never.peers);
	auto &always = rule.always.peers;
	auto &never = rule.never.peers;
	for (const auto id : forgotten) {
		if (const auto peer = session->data().peerLoaded(PeerId(id))) {
			RemovePeer(always, peer);
			RemovePeer(never, peer);
		}
	}
	for (const auto &[id, show] : visible) {
		const auto peer = session->data().peerLoaded(PeerId(id));
		if (!peer) {
			continue;
		}
		RemovePeer(always, peer);
		RemovePeer(never, peer);
		if (show && rule.option != Option::Everyone) {
			always.push_back(peer);
		} else if (!show && rule.option != Option::Nobody) {
			never.push_back(peer);
		}
	}
	return (was.first != always) || (was.second != never);
}

void Sync(not_null<Main::Session*> session) {
	auto &account = Get().accounts[session->userId().bare];
	if (account.requesting) {
		return;
	}
	const auto now = NowMinutes();
	auto visible = base::flat_map<uint64, bool>();
	for (const auto &[peer, schedule] : account.schedules) {
		visible.emplace(peer, Visible(schedule, now));
	}
	if (visible == account.applied && account.forgotten.empty()) {
		return;
	}
	account.requesting = true;
	const auto id = session->userId().bare;
	const auto forgotten = account.forgotten;
	const auto weak = base::make_weak(session);
	const auto finish = [=](bool done) {
		auto &account = Get().accounts[id];
		account.requesting = false;
		if (done) {
			account.applied = visible;
			for (const auto peer : forgotten) {
				account.forgotten.remove(peer);
			}
		}
	};
	session->api().request(MTPaccount_GetPrivacy(
		MTP_inputPrivacyKeyStatusTimestamp()
	)).done([=](const MTPaccount_PrivacyRules &result) {
		const auto strong = weak.get();
		if (!strong) {
			finish(false);
			return;
		}
		const auto &data = result.data();
		strong->data().processUsers(data.vusers());
		strong->data().processChats(data.vchats());
		auto rule = Api::PrivacyRulesFromTL(data.vrules(), strong->data());
		if (ApplyTo(rule, strong, visible, forgotten)) {
			strong->api().userPrivacy().save(
				Api::UserPrivacy::Key::LastSeen,
				rule);
		}
		finish(true);
	}).fail([=] {
		finish(false);
	}).send();
}

void SyncAll() {
	if (!Core::IsAppLaunched()
		|| Core::Quitting()
		|| !Core::App().domain().started()) {
		return;
	}
	Load();
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto session = account ? account->maybeSession() : nullptr) {
			const auto i = Get().accounts.find(session->userId().bare);
			if (i != end(Get().accounts)
				&& (!i->second.schedules.empty()
					|| !i->second.forgotten.empty())) {
				Sync(session);
			}
		}
	}
}

[[nodiscard]] base::Timer &Timer() {
	static auto result = base::Timer(SyncAll);
	return result;
}

void SetSchedule(
		not_null<PeerData*> peer,
		std::optional<Schedule> schedule) {
	Load();
	const auto session = &peer->session();
	auto &account = Get().accounts[session->userId().bare];
	const auto id = peer->id.value;
	if (schedule) {
		account.schedules[id] = *schedule;
		account.forgotten.remove(id);
	} else {
		account.schedules.remove(id);
		account.applied.remove(id);
		account.forgotten.emplace(id);
	}
	Save();
	Sync(session);
}

[[nodiscard]] QString Describe(const std::optional<Schedule> &schedule) {
	switch (ModeOf(schedule)) {
	case Mode::Default:
		return Tr(
			"As in the privacy settings.",
			"Как в настройках конфиденциальности.");
	case Mode::Always:
		return Tr("Always shown.", "Видно круглосуточно.");
	case Mode::Never:
		return Tr("Never shown.", "Не видно никогда.");
	case Mode::Hours:
		return Tr("Shown from %1 till %2.", "Видно с %1 до %2.")
			.arg(TimeText(schedule->from))
			.arg(TimeText(schedule->till));
	}
	return QString();
}

void ShowBox(
		not_null<PeerData*> peer,
		not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(
			Tr("Last seen for this chat", "«Был в сети» для этого чата")));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				"Choose when this chat sees your last seen time. The client "
				"changes the exceptions of your privacy settings as the "
				"hours pass, so it works while HorusGram is running. If you "
				"hide the time from someone, you can't see theirs either.",
				"Выберите, когда этот чат видит время вашего последнего "
				"входа. Клиент сам меняет исключения в настройках "
				"конфиденциальности по часам, поэтому расписание работает, "
				"пока HorusGram запущен. Кому вы не показываете время, "
				"того время не увидите и вы.")),
			st::boxLabel),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxLittleSkip));

		const auto current = ScheduleOf(peer);
		const auto group = std::make_shared<Ui::RadiobuttonGroup>(
			int(ModeOf(current)));
		const auto addRadio = [&](Mode mode, QString text) {
			box->addRow(
				object_ptr<Ui::Radiobutton>(
					box,
					group,
					int(mode),
					text,
					st::defaultBoxCheckbox),
				st::boxRowPadding
					+ style::margins(0, 0, 0, st::boxLittleSkip));
		};
		addRadio(Mode::Default, Tr(
			"As in the privacy settings",
			"Как в настройках конфиденциальности"));
		addRadio(Mode::Always, Tr("Always", "Круглосуточно"));
		addRadio(Mode::Never, Tr("Never", "Никогда"));
		addRadio(Mode::Hours, Tr("In these hours", "В эти часы"));

		const auto hours = (ModeOf(current) == Mode::Hours)
			? *current
			: Schedule{ .from = 9 * 60, .till = 18 * 60 };
		const auto from = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr("From, like 9:00", "С, например 9:00")),
			TimeText(hours.from)));
		const auto till = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr("Till, like 18:00", "До, например 18:00")),
			TimeText(hours.till)));
		const auto pick = [=] {
			group->setValue(int(Mode::Hours));
		};
		for (const auto field : { from, till }) {
			field->focusedChanges(
			) | rpl::filter([](bool focused) {
				return focused;
			}) | rpl::on_next([=](bool) {
				pick();
			}, field->lifetime());
		}

		const auto submit = [=] {
			auto result = std::optional<Schedule>();
			switch (Mode(group->current())) {
			case Mode::Default: break;
			case Mode::Always: result = Schedule(); break;
			case Mode::Never: result = Schedule{ .from = 0, .till = 0 }; break;
			case Mode::Hours: {
				const auto start = ParseTime(from->getLastText());
				const auto end = ParseTime(till->getLastText());
				if (!start) {
					from->showError();
					return;
				} else if (!end) {
					till->showError();
					return;
				}
				result = Schedule{
					.from = (*start % kDay),
					.till = (*end == kDay) ? kDay : (*end % kDay),
				};
				if (result->from == result->till) {
					// The same time twice means the whole day.
					result = Schedule();
				}
			} break;
			}
			SetSchedule(peer, result);
			controller->showToast(Describe(result));
			box->closeBox();
		};
		for (const auto field : { from, till }) {
			field->submits(
			) | rpl::on_next([=](Qt::KeyboardModifiers) {
				submit();
			}, field->lifetime());
		}
		box->addButton(rpl::single(Tr("Save", "Сохранить")), submit);
		box->addButton(rpl::single(Tr("Cancel", "Отмена")), [=] {
			box->closeBox();
		});
	}));
}

} // namespace

void StartStatusSchedule() {
	Timer().callEach(kCheckEach);
}

void AddStatusScheduleAction(
		not_null<PeerData*> peer,
		not_null<Window::SessionController*> controller,
		const Ui::Menu::MenuCallback &addAction) {
	if (!Supported(peer)) {
		return;
	}
	const auto weak = base::make_weak(controller);
	addAction(Tr("Last seen schedule", "Когда видно «был в сети»"), [=] {
		if (const auto strong = weak.get()) {
			ShowBox(peer, strong);
		}
	}, &st::menuIconTimer);
}

} // namespace HoursGram::Chats
