// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include <QtCore/QDateTime>

class HistoryItem;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Chats {

struct FoundEvent {
	QDateTime when;
	QString text;
};

// Finds a day and time in the text of a message, like "давай созвонимся в
// пятницу в 19:00" or "tomorrow at 7pm". Words like "tomorrow" count from
// the date of the message.
[[nodiscard]] std::optional<FoundEvent> FindEvent(
	const QString &text,
	const QDateTime &sent);

// "Create an event" in the menu of a message that names a day and time: a
// card in the chat, a reminder that comes to both sides as a scheduled
// message, and a file for the calendar of the system.
void AddEventAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item,
	not_null<Window::SessionController*> controller);

} // namespace HoursGram::Chats
