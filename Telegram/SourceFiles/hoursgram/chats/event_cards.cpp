// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/chats/event_cards.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

namespace HoursGram::Chats {
namespace {

using HoursGram::Music::Tr;

constexpr auto kTitleLimit = 64;
constexpr auto kMinScheduleDelay = 60;

const auto kOptions = QRegularExpression::CaseInsensitiveOption
	| QRegularExpression::UseUnicodePropertiesOption;

struct Found {
	int position = -1;
	int length = 0;
};

struct Time {
	int hours = 0;
	int minutes = 0;
	Found found;
};

[[nodiscard]] Found FoundOf(const QRegularExpressionMatch &match) {
	return { int(match.capturedStart(0)), int(match.capturedLength(0)) };
}

// "19:00", "в 19 часов", "в 7 вечера", "at 7pm", "7:30 am".
[[nodiscard]] std::optional<Time> FindTime(const QString &text) {
	static const auto clock = QRegularExpression(
		u"(?<![\\d:.])([01]?\\d|2[0-3]):([0-5]\\d)(?![\\d:])"
		"(?:\\s*(am|pm|утра|дня|вечера|ночи))?"_q,
		kOptions);
	static const auto words = QRegularExpression(
		u"(?:\\bв|\\bк|\\bat|\\bby)\\s+([01]?\\d|2[0-3])"
		"(?:\\s*(?:час(?:а|ов)?|ч)\\b)?"
		"(?:\\s*(am|pm|утра|дня|вечера|ночи))?"
		"(?![\\d:.,]|\\s*(?:мин|числ|январ|феврал|март|апрел|ма[яй]"
		"|июн|июл|август|сентябр|октябр|ноябр|декабр))"_q,
		kOptions);
	static const auto english = QRegularExpression(
		u"(?<![\\d:.])(1[0-2]|0?[1-9])\\s*(am|pm)\\b"_q,
		kOptions);
	const auto build = [](
			const QRegularExpressionMatch &match,
			int hours,
			int minutes,
			const QString &suffix) -> std::optional<Time> {
		const auto part = suffix.toLower();
		if (part == u"pm"_q || part == u"дня"_q || part == u"вечера"_q) {
			if (hours < 12) {
				hours += 12;
			}
		} else if ((part == u"am"_q || part == u"ночи"_q) && hours == 12) {
			hours = 0;
		}
		if (hours > 23) {
			return std::nullopt;
		}
		return Time{ hours, minutes, FoundOf(match) };
	};
	const auto exact = clock.match(text);
	if (exact.hasMatch()) {
		return build(
			exact,
			exact.captured(1).toInt(),
			exact.captured(2).toInt(),
			exact.captured(3));
	}
	const auto hours = english.match(text);
	if (hours.hasMatch()) {
		return build(hours, hours.captured(1).toInt(), 0, hours.captured(2));
	}
	const auto spoken = words.match(text);
	if (spoken.hasMatch()) {
		const auto marked = !spoken.captured(2).isEmpty()
			|| spoken.captured(0).contains(u"час"_q, Qt::CaseInsensitive)
			|| spoken.captured(0).endsWith(u"ч"_q, Qt::CaseInsensitive);
		// "в 5" alone is too often not a time at all.
		if (!marked) {
			return std::nullopt;
		}
		return build(
			spoken,
			spoken.captured(1).toInt(),
			0,
			spoken.captured(2));
	}
	return std::nullopt;
}

struct Day {
	QDate date;
	Found found;
};

[[nodiscard]] int MonthOf(const QString &word) {
	static const auto months = std::array<const char*, 12>{
		"янв|jan", "фев|feb", "мар|mar", "апр|apr", "ма[йя]|may",
		"июн|jun", "июл|jul", "авг|aug", "сен|sep", "окт|oct",
		"ноя|nov", "дек|dec",
	};
	for (auto i = 0; i != 12; ++i) {
		const auto re = QRegularExpression(
			u"^(?:"_q + QString::fromUtf8(months[i]) + u")"_q,
			kOptions);
		if (re.match(word).hasMatch()) {
			return i + 1;
		}
	}
	return 0;
}

// The nearest date with this day and month that is not in the past.
[[nodiscard]] QDate NearestDate(int day, int month, int year, QDate from) {
	if (year) {
		if (year < 100) {
			year += 2000;
		}
		return QDate(year, month, day);
	}
	auto result = QDate(from.year(), month, day);
	if (result.isValid() && result < from) {
		result = QDate(from.year() + 1, month, day);
	}
	return result;
}

[[nodiscard]] std::optional<Day> FindDay(const QString &text, QDate from) {
	struct Relative {
		const char *pattern;
		int days;
	};
	static const auto relative = std::array<Relative, 4>{ {
		{ "послезавтра|day after tomorrow", 2 },
		{ "завтра|tomorrow", 1 },
		{ "сегодня|today|tonight", 0 },
		{ "вечером|this evening", 0 },
	} };
	for (const auto &[pattern, days] : relative) {
		const auto re = QRegularExpression(
			u"\\b(?:"_q + QString::fromUtf8(pattern) + u")\\b"_q,
			kOptions);
		if (const auto m = re.match(text); m.hasMatch()) {
			return Day{ from.addDays(days), FoundOf(m) };
		}
	}

	static const auto weekdays = std::array<const char*, 7>{
		"понедельник\\w*|пн|monday|mon",
		"вторник\\w*|вт|tuesday|tue",
		"сред[ауы]|ср|wednesday|wed",
		"четверг\\w*|чт|thursday|thu",
		"пятниц[аеуы]|пт|friday|fri",
		"суббот[аеуы]|сб|saturday|sat",
		"воскресень[еяю]|вс|sunday|sun",
	};
	for (auto i = 0; i != 7; ++i) {
		const auto re = QRegularExpression(
			u"\\b(?:"_q + QString::fromUtf8(weekdays[i]) + u")\\b"_q,
			kOptions);
		if (const auto m = re.match(text); m.hasMatch()) {
			const auto wanted = i + 1;
			auto days = (wanted - from.dayOfWeek() + 7) % 7;
			return Day{ from.addDays(days), FoundOf(m) };
		}
	}

	// "12.12", "12.12.2026", "12/12".
	static const auto numeric = QRegularExpression(
		u"(?<![\\d:.])(0?[1-9]|[12]\\d|3[01])[./](0?[1-9]|1[0-2])"
		"(?:[./](\\d{4}|\\d{2}))?(?![\\d:])"_q,
		kOptions);
	if (const auto m = numeric.match(text); m.hasMatch()) {
		const auto date = NearestDate(
			m.captured(1).toInt(),
			m.captured(2).toInt(),
			m.captured(3).toInt(),
			from);
		if (date.isValid()) {
			return Day{ date, FoundOf(m) };
		}
	}

	// "5 декабря", "5 december", "december 5".
	static const auto named = QRegularExpression(
		u"\\b(0?[1-9]|[12]\\d|3[01])\\s+([a-zа-яё]{3,})"
		"|\\b([a-z]{3,})\\s+(0?[1-9]|[12]\\d|3[01])\\b"_q,
		kOptions);
	auto i = named.globalMatch(text);
	while (i.hasNext()) {
		const auto m = i.next();
		const auto dayFirst = !m.captured(1).isEmpty();
		const auto month = MonthOf(dayFirst ? m.captured(2) : m.captured(3));
		if (!month) {
			continue;
		}
		const auto day = (dayFirst ? m.captured(1) : m.captured(4)).toInt();
		const auto date = NearestDate(day, month, 0, from);
		if (date.isValid()) {
			return Day{ date, FoundOf(m) };
		}
	}
	return std::nullopt;
}

[[nodiscard]] QString WeekdayName(int day) {
	switch (day) {
	case 1: return Tr("Monday", "Понедельник");
	case 2: return Tr("Tuesday", "Вторник");
	case 3: return Tr("Wednesday", "Среда");
	case 4: return Tr("Thursday", "Четверг");
	case 5: return Tr("Friday", "Пятница");
	case 6: return Tr("Saturday", "Суббота");
	case 7: return Tr("Sunday", "Воскресенье");
	}
	return QString();
}

[[nodiscard]] QString MonthName(int month) {
	static const auto en = std::array<const char*, 12>{
		"January", "February", "March", "April", "May", "June", "July",
		"August", "September", "October", "November", "December" };
	static const auto ru = std::array<const char*, 12>{
		"января", "февраля", "марта", "апреля", "мая", "июня", "июля",
		"августа", "сентября", "октября", "ноября", "декабря" };
	if (month < 1 || month > 12) {
		return QString();
	}
	return Tr(en[month - 1], ru[month - 1]);
}

[[nodiscard]] QString ShortWhen(const QDateTime &when) {
	static const auto en = std::array<const char*, 7>{
		"mon", "tue", "wed", "thu", "fri", "sat", "sun" };
	static const auto ru = std::array<const char*, 7>{
		"пн", "вт", "ср", "чт", "пт", "сб", "вс" };
	const auto day = when.date().dayOfWeek();
	if (day < 1 || day > 7) {
		return when.toString(u"HH:mm"_q);
	}
	return Tr(en[day - 1], ru[day - 1])
		+ u", "_q
		+ when.toString(u"HH:mm"_q);
}

[[nodiscard]] QString LongWhen(const QDateTime &when) {
	const auto date = when.date();
	return WeekdayName(date.dayOfWeek())
		+ u", "_q
		+ QString::number(date.day())
		+ QChar(' ')
		+ MonthName(date.month())
		+ ((date.year() != QDate::currentDate().year())
			? (QChar(' ') + QString::number(date.year()))
			: QString())
		+ u", "_q
		+ when.toString(u"HH:mm"_q);
}

[[nodiscard]] QString BeforeText(int minutes) {
	if (minutes >= 24 * 60 && !(minutes % (24 * 60))) {
		return Tr("%1 d before", "за %1 д").arg(minutes / (24 * 60));
	} else if (minutes >= 60 && !(minutes % 60)) {
		return Tr("%1 h before", "за %1 ч").arg(minutes / 60);
	}
	return Tr("%1 min before", "за %1 мин").arg(minutes);
}

[[nodiscard]] QString Title(QString text) {
	text = text.simplified();
	if (text.size() > kTitleLimit) {
		text = text.left(kTitleLimit - 1).trimmed() + QChar(0x2026);
	}
	return text;
}

[[nodiscard]] QString IcsText(QString text) {
	auto cleaned = QString();
	cleaned.reserve(text.size());
	for (const auto ch : text) {
		const auto code = ch.unicode();
		if (code == '\r') {
			continue;
		} else if (code == '\n'
			|| code == 0x0085
			|| code == 0x2028
			|| code == 0x2029) {
			cleaned += u"\\n"_q;
		} else if (code < 0x20 || code == 0x7F) {
			continue;
		} else if (ch == '\\' || ch == ';' || ch == ',') {
			cleaned += QChar('\\');
			cleaned += ch;
		} else {
			cleaned += ch;
		}
	}
	return cleaned;
}

[[nodiscard]] QString IcsTime(const QDateTime &when) {
	return when.toUTC().toString(u"yyyyMMdd'T'HHmmss'Z'"_q);
}

// Writes the event into a file of the iCalendar format in the user's private
// cache directory and gives it to the calendar of the system.
bool ExportToCalendar(
		const QString &title,
		const QString &details,
		const QDateTime &when,
		int remindBefore) {
	const auto base = QStandardPaths::writableLocation(
		QStandardPaths::CacheLocation);
	if (base.isEmpty()) {
		return false;
	}
	const auto folder = QDir(base).filePath(u"hoursgram_events"_q);
	if (!QDir().mkpath(folder)) {
		return false;
	}
	const auto token = base::RandomValue<uint64>();
	const auto path = QDir(folder).filePath(
		u"horusgram-event-%1-%2.ics"_q
			.arg(when.toSecsSinceEpoch())
			.arg(token, 16, 16, QChar('0')));
	const auto safeRemind = std::clamp(remindBefore, 0, 60 * 24 * 365);
	auto lines = QStringList{
		u"BEGIN:VCALENDAR"_q,
		u"VERSION:2.0"_q,
		u"PRODID:-//HorusGram//Events//EN"_q,
		u"CALSCALE:GREGORIAN"_q,
		u"BEGIN:VEVENT"_q,
		u"UID:%1-%2@horusgram"_q
			.arg(when.toSecsSinceEpoch())
			.arg(base::unixtime::now()),
		u"DTSTAMP:"_q + IcsTime(QDateTime::currentDateTimeUtc()),
		u"DTSTART:"_q + IcsTime(when),
		u"DTEND:"_q + IcsTime(when.addSecs(3600)),
		u"SUMMARY:"_q + IcsText(title),
		u"DESCRIPTION:"_q + IcsText(details),
	};
	if (safeRemind > 0) {
		lines.append(QStringList{
			u"BEGIN:VALARM"_q,
			u"TRIGGER:-PT%1M"_q.arg(safeRemind),
			u"ACTION:DISPLAY"_q,
			u"DESCRIPTION:"_q + IcsText(title),
			u"END:VALARM"_q,
		});
	}
	lines.append(QStringList{ u"END:VEVENT"_q, u"END:VCALENDAR"_q });
	const auto payload = (lines.join(u"\r\n"_q) + u"\r\n"_q).toUtf8();
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(payload) != payload.size()
		|| !file.commit()) {
		return false;
	}
	QFile::setPermissions(
		path,
		QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	File::Launch(path);
	return true;
}

void SendText(
		not_null<HistoryItem*> item,
		const QString &text,
		TimeId scheduled) {
	const auto history = item->history();
	auto options = Api::SendOptions();
	options.scheduled = scheduled;
	auto action = Api::SendAction(history, options);
	if (item->topic()) {
		action.replyTo.topicRootId = item->topicRootId();
	}
	action.clearDraft = false;
	auto message = Api::MessageToSend(action);
	message.textWithTags = TextWithTags{ text };
	history->session().api().sendMessage(std::move(message));
}

[[nodiscard]] std::optional<QDateTime> ParseWhen(
		const QString &date,
		const QString &time) {
	static const auto dateRe = QRegularExpression(
		u"^\\s*(\\d{1,2})[./](\\d{1,2})(?:[./](\\d{2,4}))?\\s*$"_q);
	static const auto timeRe = QRegularExpression(
		u"^\\s*(\\d{1,2})[:.](\\d{2})\\s*$"_q);
	const auto d = dateRe.match(date);
	const auto t = timeRe.match(time);
	if (!d.hasMatch() || !t.hasMatch()) {
		return std::nullopt;
	}
	const auto day = NearestDate(
		d.captured(1).toInt(),
		d.captured(2).toInt(),
		d.captured(3).toInt(),
		QDate::currentDate());
	const auto clock = QTime(t.captured(1).toInt(), t.captured(2).toInt());
	if (!day.isValid() || !clock.isValid()) {
		return std::nullopt;
	}
	return QDateTime(day, clock);
}

void ShowEventBox(
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller,
		FoundEvent found) {
	const auto peer = item->history()->peer;
	const auto canSend = Data::CanSendTexts(peer);
	const auto weak = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr("Event", "Событие")));

		const auto title = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr("What", "Что")),
			Title(found.text)));
		const auto date = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr("Date, like 05.12", "Дата, например 05.12")),
			found.when.toString(u"dd.MM.yyyy"_q)));
		const auto time = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr("Time, like 19:00", "Время, например 19:00")),
			found.when.toString(u"HH:mm"_q)));

		const auto when = box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(LongWhen(found.when)),
				st::boxDividerLabel),
			st::boxRowPadding + style::margins(0, st::boxLittleSkip, 0, 0));
		const auto refresh = [=] {
			const auto parsed = ParseWhen(
				date->getLastText(),
				time->getLastText());
			when->setText(parsed
				? LongWhen(*parsed)
				: Tr("Check the date and time.", "Проверьте дату и время."));
		};
		date->changes() | rpl::on_next(refresh, date->lifetime());
		time->changes() | rpl::on_next(refresh, time->lifetime());

		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(Tr("Reminder", "Напоминание")),
				st::boxLabel),
			st::boxRowPadding + style::margins(0, st::boxLittleSkip, 0, 0));
		const auto group = std::make_shared<Ui::RadiobuttonGroup>(30);
		const auto addRadio = [&](int minutes, QString text) {
			box->addRow(
				object_ptr<Ui::Radiobutton>(
					box,
					group,
					minutes,
					text,
					st::defaultBoxCheckbox),
				st::boxRowPadding
					+ style::margins(0, 0, 0, st::boxLittleSkip));
		};
		addRadio(0, Tr("No reminder", "Без напоминания"));
		addRadio(10, Tr("10 minutes before", "За 10 минут"));
		addRadio(30, Tr("30 minutes before", "За 30 минут"));
		addRadio(60, Tr("1 hour before", "За час"));
		addRadio(24 * 60, Tr("1 day before", "За день"));

		const auto card = canSend
			? box->addRow(
				object_ptr<Ui::Checkbox>(
					box,
					Tr(
						"Send the event card to the chat",
						"Отправить карточку события в чат"),
					true,
					st::defaultBoxCheckbox),
				st::boxRowPadding + style::margins(0, st::boxLittleSkip, 0, 0))
			: nullptr;
		const auto both = canSend
			? box->addRow(
				object_ptr<Ui::Checkbox>(
					box,
					Tr(
						"Remind both sides in the chat",
						"Напомнить обоим в чате"),
					true,
					st::defaultBoxCheckbox),
				st::boxRowPadding + style::margins(0, st::boxLittleSkip, 0, 0))
			: nullptr;
		const auto calendar = box->addRow(
			object_ptr<Ui::Checkbox>(
				box,
				Tr(
					"Add to the calendar of the system",
					"Добавить в календарь системы"),
				true,
				st::defaultBoxCheckbox),
			st::boxRowPadding + style::margins(0, st::boxLittleSkip, 0, 0));

		const auto submit = [=] {
			const auto parsed = ParseWhen(
				date->getLastText(),
				time->getLastText());
			if (!parsed) {
				date->showError();
				return;
			}
			auto name = title->getLastText().trimmed();
			if (name.isEmpty()) {
				name = Tr("Event", "Событие");
			}
			const auto before = group->current();
			const auto at = TimeId(parsed->toSecsSinceEpoch());
			const auto remindAt = at - before * 60;
			const auto now = base::unixtime::now();
			if (at <= now) {
				date->showError();
				return;
			}
			auto notes = QStringList();
			const auto whenText = LongWhen(*parsed);
			if (card && card->checked()) {
				SendText(item, QString::fromUtf8("\xF0\x9F\x93\x85 ")
					+ name
					+ u"\n"_q
					+ QString::fromUtf8("\xF0\x9F\x95\x92 ")
					+ whenText
					+ (before
						? (u"\n"_q
							+ QString::fromUtf8("\xE2\x8F\xB0 ")
							+ Tr("Reminder ", "Напоминание ")
							+ BeforeText(before))
						: QString()), 0);
			}
			if (both && both->checked() && before) {
				if (remindAt > now + kMinScheduleDelay) {
					SendText(item, QString::fromUtf8("\xE2\x8F\xB0 ")
						+ Tr("Reminder: ", "Напоминание: ")
						+ name
						+ u" \u2014 "_q
						+ whenText, remindAt);
					notes.push_back(Tr(
						"the reminder is in the scheduled messages",
						"напоминание в отложенных сообщениях"));
				} else {
					notes.push_back(Tr(
						"it is too late for the reminder",
						"для напоминания уже поздно"));
				}
			}
			if (calendar->checked()) {
				const auto details = Tr("From the chat with ", "Из чата с ")
					+ peer->name()
					+ u":\n"_q
					+ found.text;
				if (ExportToCalendar(name, details, *parsed, before)) {
					notes.push_back(Tr(
						"the calendar is opened",
						"открыт календарь"));
				}
			}
			box->closeBox();
			if (const auto strong = weak.get()) {
				strong->showToast(Tr("Event created", "Событие создано")
					+ (notes.isEmpty()
						? QString()
						: (u": "_q + notes.join(u", "_q)))
					+ QChar('.'));
			}
		};
		box->addButton(rpl::single(Tr("Create", "Создать")), submit);
		box->addButton(rpl::single(Tr("Cancel", "Отмена")), [=] {
			box->closeBox();
		});
	}));
}

} // namespace

std::optional<FoundEvent> FindEvent(
		const QString &text,
		const QDateTime &sent) {
	if (text.isEmpty() || text.size() > 4096) {
		return std::nullopt;
	}
	const auto time = FindTime(text);
	if (!time) {
		return std::nullopt;
	}
	// A day is looked for in the text without the time, so "19.00" or
	// "12:30" are never taken for a date.
	auto rest = text;
	rest.replace(
		time->found.position,
		time->found.length,
		QString(time->found.length, QChar(' ')));
	const auto from = sent.date();
	const auto clock = QTime(time->hours, time->minutes);
	const auto day = FindDay(rest, from);
	auto when = QDateTime(day ? day->date : from, clock);
	if (!day && when <= sent) {
		// Only a time: the nearest one after the message.
		when = when.addDays(1);
	}
	if (!when.isValid()) {
		return std::nullopt;
	}
	return FoundEvent{ when, text };
}

void AddEventAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	if (item->isService() || !item->isRegular()) {
		return;
	}
	const auto text = item->originalText().text;
	const auto sent = base::unixtime::parse(item->date());
	auto found = FindEvent(text, sent);
	if (!found) {
		return;
	}
	if (found->when < QDateTime::currentDateTime()) {
		return;
	}
	const auto weak = base::make_weak(controller);
	const auto itemId = item->fullId();
	const auto session = &item->history()->session();
	menu->addAction(
		Tr("Create an event", "Создать событие")
			+ u" \u00B7 "_q
			+ ShortWhen(found->when),
		[=] {
			const auto strong = weak.get();
			const auto item = session->data().message(itemId);
			if (strong && item) {
				ShowEventBox(item, strong, *found);
			}
		},
		&st::menuIconSchedule);
}

} // namespace HoursGram::Chats
