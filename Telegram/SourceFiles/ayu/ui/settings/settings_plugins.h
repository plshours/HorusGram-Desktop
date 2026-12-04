// This is the source code of HorusGram for Desktop.
//
// Native Settings section for hardened HorusGram plugins (hgpl).
#pragma once

#include "settings/settings_common.h"
#include "settings/settings_common_session.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

class AyuPlugins : public Section<AyuPlugins> {
public:
	AyuPlugins(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();
};

[[nodiscard]] Type AyuPluginsId();

} // namespace Settings
