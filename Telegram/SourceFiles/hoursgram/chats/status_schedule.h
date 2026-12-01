// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

class PeerData;

namespace Ui::Menu {
struct MenuCallback;
} // namespace Ui::Menu

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Chats {

// When a chosen chat may see the "last seen" time: always, never or in some
// hours of the day, like from 9:00 till 18:00. Telegram keeps one privacy
// rule for the last seen time, so the client puts the chat into its
// exceptions and takes it out again as the hours pass. It works while the
// client runs: when it is closed the chat stays as it was last set.
void StartStatusSchedule();

void AddStatusScheduleAction(
	not_null<PeerData*> peer,
	not_null<Window::SessionController*> controller,
	const Ui::Menu::MenuCallback &addAction);

} // namespace HoursGram::Chats
