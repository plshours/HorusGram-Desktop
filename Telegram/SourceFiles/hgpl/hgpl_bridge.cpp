// This is the source code of HorusGram for Desktop.
//
// Hardened hgpl plugin bridge with anti-account-theft guardrails.
#include "hgpl/hgpl_bridge.h"

#include "logs.h"
#include "core/application.h"
#include "core/version.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "lang/lang_instance.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/toast/toast.h"
#include "window/window_controller.h"

#include <crl/crl.h>
#include <QtCore/QDir>
#include <rpl/event_stream.h>

#include "hgpl/controller.h"
#include "hgpl/security.h"

#include <filesystem>
#include <memory>

namespace Hgpl {
namespace {

[[nodiscard]] std::filesystem::path ToFsPath(const QString &value) {
	return std::filesystem::path(value.toStdU16String());
}

[[nodiscard]] std::int64_t BarePeerId(not_null<PeerData*> peer) {
	if (peerIsUser(peer->id)) {
		return static_cast<std::int64_t>(peerToUser(peer->id).bare);
	} else if (peerIsChat(peer->id)) {
		return static_cast<std::int64_t>(peerToChat(peer->id).bare);
	} else if (peerIsChannel(peer->id)) {
		return static_cast<std::int64_t>(peerToChannel(peer->id).bare);
	}
	return static_cast<std::int64_t>(peer->id.value);
}

class HorusHost final : public hgpl::Host {
public:
	static HorusHost &Instance() {
		static HorusHost instance;
		return instance;
	}

	rpl::producer<> pluginsChanged() const {
		return _pluginsChanged.events();
	}

	void log(
			hgpl::LogLevel level,
			std::string_view plugin_id,
			std::string_view message) override {
		const char *tag = "info";
		switch (level) {
		case hgpl::LogLevel::Debug: tag = "debug"; break;
		case hgpl::LogLevel::Info: tag = "info"; break;
		case hgpl::LogLevel::Warn: tag = "warn"; break;
		case hgpl::LogLevel::Error: tag = "error"; break;
		}
		LOG(("[hgpl.%1] %2: %3")
			.arg(QString::fromUtf8(plugin_id.data(), int(plugin_id.size())))
			.arg(QString::fromLatin1(tag))
			.arg(QString::fromUtf8(message.data(), int(message.size()))));
	}

	// Defense-in-depth: Host itself refuses unsolicited background message sending
	// and raw MTProto requests so no plugin can steal accounts or exfiltrate codes.
	bool send_message(int, const hgpl::Json &, std::string *error) override {
		if (error) {
			*error = "blocked by HorusGram Security (background sendMessage disabled)";
		}
		return false;
	}

	hgpl::Json request(
			int,
			std::string_view,
			const hgpl::Json &,
			std::string *error) override {
		if (error) {
			*error = "blocked by HorusGram Security (raw MTProto requests disabled)";
		}
		return hgpl::Json();
	}

	std::string app_version() const override {
		return QString::fromLatin1(AppVersionStr).toStdString();
	}

	std::string locale() const override {
		const auto id = Lang::GetInstance().id();
		return id.isEmpty() ? std::string("en") : id.toStdString();
	}

	int active_account() const override {
		return 0;
	}

	void invoke_later(std::function<void()> task) override {
		if (!task) {
			return;
		}
		crl::on_main(std::move(task));
	}

	void toast(std::string_view, std::string_view text) override {
		const auto message = QString::fromUtf8(text.data(), int(text.size()));
		crl::on_main([message] {
			Ui::Toast::Show(message);
		});
	}

	void alert(
			std::string_view plugin_id,
			std::string_view title,
			std::string_view message) override {
		const auto caption = title.empty()
			? QString::fromUtf8(plugin_id.data(), int(plugin_id.size()))
			: QString::fromUtf8(title.data(), int(title.size()));
		const auto body = QString::fromUtf8(message.data(), int(message.size()));
		crl::on_main([caption, body] {
			if (!Core::IsAppLaunched()) {
				return;
			}
			if (const auto window = Core::App().activePrimaryWindow()) {
				const auto full = caption.isEmpty()
					? body
					: (caption + u"\n\n"_q + body);
				window->show(Ui::MakeInformBox(full));
			}
		});
	}

	void plugins_changed() override {
		crl::on_main([this] {
			_pluginsChanged.fire({});
		});
	}

private:
	rpl::event_stream<> _pluginsChanged;
};

std::unique_ptr<hgpl::Controller> gController;

} // namespace

QString PluginsDir() {
	return cWorkingDir() + u"tdata/hgpl/plugins"_q;
}

void Start() {
	if (gController) {
		return;
	}
	const auto pluginsPath = PluginsDir();
	const auto dataPath = cWorkingDir() + u"tdata/hgpl/data"_q;
	QDir().mkpath(pluginsPath);
	QDir().mkpath(dataPath);

	hgpl::Paths paths{
		ToFsPath(pluginsPath),
		ToFsPath(dataPath),
	};
	gController = std::make_unique<hgpl::Controller>(
		std::move(paths),
		&HorusHost::Instance());

	// Enforce maximum anti-account-theft security policy.
	hgpl::SecurityPolicy policy;
	policy.allow_send_message = false;
	policy.allow_raw_requests = false;
	policy.max_memory_bytes = 16u * 1024u * 1024u;
	policy.load_timeout_ms = 500;
	policy.call_timeout_ms = 150;
	policy.max_security_violations = 5;
	gController->set_security_policy(policy);

	std::string error;
	if (!gController->start(&error)) {
		LOG(("[hgpl] start failed: %1").arg(QString::fromStdString(error)));
		return;
	}
	gController->dispatch_app_event("app_start");
}

void Stop() {
	if (!gController) {
		return;
	}
	gController->dispatch_app_event("app_stop");
	gController->shutdown();
	gController.reset();
}

hgpl::Controller *Controller() {
	return gController.get();
}

rpl::producer<> PluginsChanged() {
	return HorusHost::Instance().pluginsChanged();
}

bool ApplySendMessageHooks(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		QString &text,
		bool &textModified) {
	textModified = false;
	if (!gController) {
		return true;
	}
	const auto bareId = BarePeerId(peer);
	if (hgpl::security::is_protected_peer_id(bareId)) {
		// Never expose messages to Telegram official/login/support accounts to plugins.
		return true;
	}
	hgpl::Json params{ hgpl::Json::Object{} };
	const auto originalUtf8 = text.toStdString();
	params["message"] = originalUtf8;
	params["peer_id"] = static_cast<double>(bareId);
	params["account"] = 0;

	const auto result = gController->dispatch_send_message(0, params);
	if (result.cancelled()) {
		return false;
	}
	if (result.replaces() && result.payload.is_object() && result.payload.contains("message")) {
		const auto updated = result.payload["message"].as_string();
		if (updated != originalUtf8) {
			text = QString::fromStdString(updated);
			textModified = true;
		}
	}
	return true;
}

bool ShouldCancelTyping(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer) {
	if (!gController) {
		return false;
	}
	const auto bareId = BarePeerId(peer);
	if (hgpl::security::is_protected_peer_id(bareId)) {
		return false;
	}
	hgpl::Json obj{ hgpl::Json::Object{} };
	obj["_"] = std::string("TL_messages_setTyping");
	obj["peer_id"] = static_cast<double>(bareId);
	const auto result = gController->dispatch_pre_request(
		"TL_messages_setTyping",
		0,
		obj);
	return result.cancelled();
}

bool ApplyOnlineStatusHooks(
		not_null<Main::Session*> session,
		bool &offline) {
	if (!gController) {
		return true;
	}
	hgpl::Json obj{ hgpl::Json::Object{} };
	obj["_"] = std::string("TL_account_updateStatus");
	obj["offline"] = offline;
	const auto result = gController->dispatch_pre_request(
		"TL_account_updateStatus",
		0,
		obj);
	if (result.cancelled()) {
		return false;
	}
	if (result.replaces() && result.payload.is_object() && result.payload.contains("offline")) {
		offline = result.payload["offline"].as_bool(offline);
	}
	return true;
}

} // namespace Hgpl
