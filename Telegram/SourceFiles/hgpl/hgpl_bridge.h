// This is the source code of HorusGram for Desktop.
//
// Hardened hgpl plugin bridge with anti-account-theft guardrails.
#pragma once

#include "base/basic_types.h"

#include <QtCore/QString>
#include <rpl/producer.h>

class PeerData;
namespace Main {
class Session;
} // namespace Main

namespace hgpl {
class Controller;
} // namespace hgpl

namespace Hgpl {

void Start();
void Stop();

[[nodiscard]] hgpl::Controller *Controller();
[[nodiscard]] rpl::producer<> PluginsChanged();
[[nodiscard]] QString PluginsDir();

// Returns false if a plugin cancelled sending the message.
// Plugins may only modify text; destination peer is strictly locked and
// protected system accounts (e.g. 777000) bypass all plugins completely.
[[nodiscard]] bool ApplySendMessageHooks(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	QString &text,
	bool &textModified);

// Returns true if a plugin cancelled outgoing typing status (e.g. Ghost Mode).
[[nodiscard]] bool ShouldCancelTyping(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer);

// Returns false if a plugin cancelled TL_account_updateStatus, or updates offline flag.
[[nodiscard]] bool ApplyOnlineStatusHooks(
	not_null<Main::Session*> session,
	bool &offline);

} // namespace Hgpl
