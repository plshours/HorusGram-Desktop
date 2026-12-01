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

// Ghost mode for chosen chats only: in a chat on this list the client sends
// neither that messages were read nor that something is being typed or
// uploaded, whatever the ghost mode of the whole account says. The online
// status is one for the whole account on the side of Telegram, so it can
// not be hidden from one chat only.
[[nodiscard]] bool IsGhostChat(not_null<const PeerData*> peer);
void SetGhostChat(not_null<PeerData*> peer, bool ghost);

// "Ghost in this chat" in the menu of a chat.
void AddGhostAction(
	not_null<PeerData*> peer,
	not_null<Window::SessionController*> controller,
	const Ui::Menu::MenuCallback &addAction);

} // namespace HoursGram::Chats
