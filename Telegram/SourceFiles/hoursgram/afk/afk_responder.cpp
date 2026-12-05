/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/afk/afk_responder.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/flat_map.h"
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace HoursGram::Afk {
namespace {

[[nodiscard]] bool UsesRu() {
	const auto id = Lang::GetInstance().id();
	const auto base = Lang::GetInstance().baseId();
	return id.startsWith(u"ru"_q) || base.startsWith(u"ru"_q);
}

[[nodiscard]] QString Tr(const char *en, const char *ru) {
	return UsesRu() ? QString::fromUtf8(ru) : QString::fromUtf8(en);
}

[[nodiscard]] QString ConfigPath() {
	return cWorkingDir() + u"tdata/hoursgram_afk.json"_q;
}

[[nodiscard]] qint64 &LastActivitySecs() {
	static auto value = QDateTime::currentSecsSinceEpoch();
	return value;
}

[[nodiscard]] base::flat_map<PeerId, qint64> &LastRepliedAt() {
	static auto map = base::flat_map<PeerId, qint64>();
	return map;
}

[[nodiscard]] Config &CachedConfig() {
	static auto loaded = false;
	static auto cfg = Config();
	if (!loaded) {
		loaded = true;
		auto file = QFile(ConfigPath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto root = QJsonDocument::fromJson(file.readAll()).object();
			cfg.enabled = root.value(u"enabled"_q).toBool(false);
			cfg.forceAfk = root.value(u"forceAfk"_q).toBool(false);
			cfg.idleMinutes = std::clamp(root.value(u"idleMinutes"_q).toInt(15), 1, 1440);
			cfg.cooldownMinutes = std::clamp(root.value(u"cooldownMinutes"_q).toInt(60), 1, 1440);
			cfg.privateOnly = root.value(u"privateOnly"_q).toBool(true);
			const auto text = root.value(u"replyText"_q).toString();
			if (!text.trimmed().isEmpty()) {
				cfg.replyText = text;
			}
			cfg.excludedPeers = root.value(u"excludedPeers"_q).toString();
		}
	}
	return cfg;
}

class ActivityFilter final : public QObject {
public:
	explicit ActivityFilter(QObject *parent) : QObject(parent) {
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		switch (event->type()) {
		case QEvent::KeyPress:
		case QEvent::MouseButtonPress:
		case QEvent::Wheel:
			LastActivitySecs() = QDateTime::currentSecsSinceEpoch();
			break;
		default:
			break;
		}
		return QObject::eventFilter(watched, event);
	}
};

[[nodiscard]] bool IsExcludedPeer(const Config &cfg, not_null<PeerData*> peer) {
	if (cfg.excludedPeers.trimmed().isEmpty()) {
		return false;
	}
	const auto bareStr = QString::number(peer->id.value);
	const auto user = peer->asUser();
	const auto userBare = user ? QString::number(user->id.value) : QString();
	const auto username = peer->username().toLower();
	for (const auto &raw : cfg.excludedPeers.split(u","_q)) {
		auto token = raw.trimmed().toLower();
		if (token.startsWith(u"@"_q)) {
			token.remove(0, 1);
		}
		if (token.isEmpty()) {
			continue;
		}
		if (token == bareStr || (!userBare.isEmpty() && token == userBare)
			|| (!username.isEmpty() && token == username)) {
			return true;
		}
	}
	return false;
}

} // namespace

void StartActivityMonitor() {
	static auto installed = false;
	if (installed) {
		return;
	}
	if (const auto app = QCoreApplication::instance()) {
		installed = true;
		LastActivitySecs() = QDateTime::currentSecsSinceEpoch();
		app->installEventFilter(new ActivityFilter(app));
	}
}

void NotifyUserActivity() {
	LastActivitySecs() = QDateTime::currentSecsSinceEpoch();
}

Config CurrentConfig() {
	return CachedConfig();
}

void SaveConfig(const Config &config) {
	CachedConfig() = config;
	QJsonObject root;
	root.insert(u"enabled"_q, config.enabled);
	root.insert(u"forceAfk"_q, config.forceAfk);
	root.insert(u"idleMinutes"_q, config.idleMinutes);
	root.insert(u"cooldownMinutes"_q, config.cooldownMinutes);
	root.insert(u"privateOnly"_q, config.privateOnly);
	root.insert(u"replyText"_q, config.replyText);
	root.insert(u"excludedPeers"_q, config.excludedPeers);

	auto file = QSaveFile(ConfigPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

int IdleMinutes() {
	const auto now = QDateTime::currentSecsSinceEpoch();
	const auto diff = std::max<qint64>(0, now - LastActivitySecs());
	return int(diff / 60);
}

bool IsCurrentlyAfk() {
	const auto &cfg = CachedConfig();
	if (!cfg.enabled) {
		return false;
	}
	return cfg.forceAfk || (IdleMinutes() >= cfg.idleMinutes);
}

void HandleIncomingMessage(not_null<HistoryItem*> item) {
	if (item->out() || !item->isRegular() || item->isService()) {
		return;
	}
	const auto &cfg = CachedConfig();
	if (!cfg.enabled || cfg.replyText.trimmed().isEmpty()) {
		return;
	}
	if (!IsCurrentlyAfk()) {
		return;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	const auto user = peer->asUser();
	if (cfg.privateOnly && !user) {
		return;
	}
	// Never reply to self, bots, service/777000/support accounts, or channels.
	if (peer->isSelf() || peer->isServiceUser() || peer->isChannel()) {
		return;
	}
	if (user && (user->isBot() || user->isSupport() || user->isNotificationsUser())) {
		return;
	}
	if (IsExcludedPeer(cfg, peer)) {
		return;
	}

	const auto now = QDateTime::currentSecsSinceEpoch();
	// Only reply to fresh real-time messages (within 120s), never backlog sync!
	if (std::abs(now - qint64(item->date())) > 120) {
		return;
	}
	auto &replied = LastRepliedAt();
	const auto cooldownSec = qint64(cfg.cooldownMinutes) * 60;
	if (const auto it = replied.find(peer->id); it != replied.end()) {
		if (now - it->second < cooldownSec) {
			return;
		}
	}
	replied[peer->id] = now;

	auto text = cfg.replyText;
	text.replace(u"{minutes}"_q, QString::number(std::max(1, IdleMinutes())));
	text.replace(u"{time}"_q, QDateTime::currentDateTime().toString(u"HH:mm"_q));
	text.replace(u"{name}"_q, peer->shortName());

	auto message = Api::MessageToSend(Api::SendAction(history));
	message.textWithTags = { text, {} };
	message.action.replyTo.messageId = item->fullId();
	history->session().api().sendMessage(std::move(message));
}

void ShowSettingsBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"AFK Auto-Responder",
			"Автоответчик при неактивности (AFK)")));
		box->setWidth(st::boxWideWidth);

		const auto cfg = CurrentConfig();
		const auto c = box->verticalLayout();

		const auto enableCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				Tr("Enable AFK auto-responder", "Включить автоответчик при неактивности"),
				cfg.enabled,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		const auto forceCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				Tr("AFK right now (manual override)", "Режим AFK прямо сейчас (вручную)"),
				cfg.forceAfk,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		const auto privateCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				Tr("Private chats only (skip groups/bots/777000)", "Только личные чаты (без групп, ботов и 777000)"),
				cfg.privateOnly,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr("Inactivity timeout (minutes):", "Время неактивности (минут):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto idleField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"15"_q),
				QString::number(cfg.idleMinutes)),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr("Cooldown per contact (minutes):", "Пауза для одного контакта (минут):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto cooldownField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"60"_q),
				QString::number(cfg.cooldownMinutes)),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr(
					"Reply message (variables: {minutes}, {time}, {name}):",
					"Текст автоответа (переменные: {minutes}, {time}, {name}):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto replyField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				Ui::InputField::Mode::MultiLine,
				rpl::single(Tr("AFK message...", "Текст автоответа...")),
				cfg.replyText),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr(
					"Exclude users (@username or ID, comma-separated):",
					"Исключить контакты (@username или ID через запятую):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto excludeField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"@boss, @friend"_q),
				cfg.excludedPeers),
			st::boxRowPadding);
		Ui::AddSkip(c);

		box->addButton(tr::lng_settings_save(), [=] {
			Config next;
			next.enabled = enableCb->checked();
			next.forceAfk = forceCb->checked();
			next.privateOnly = privateCb->checked();
			next.idleMinutes = std::clamp(idleField->getLastText().toInt(), 1, 1440);
			next.cooldownMinutes = std::clamp(cooldownField->getLastText().toInt(), 1, 1440);
			next.replyText = replyField->getLastText().trimmed();
			next.excludedPeers = excludeField->getLastText().trimmed();
			SaveConfig(next);
			show->showToast(Tr("AFK settings saved", "Настройки автоответчика сохранены"));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace HoursGram::Afk
