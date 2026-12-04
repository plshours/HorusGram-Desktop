// C++20 header, hgpl, hardened JavaScript plugin engine (Duktape) and the bridge contract.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "hgpl/hooks.h"
#include "hgpl/json.h"
#include "hgpl/menu.h"
#include "hgpl/plugin.h"
#include "hgpl/security.h"
#include "hgpl/settings.h"

struct duk_hthread;
using duk_context = duk_hthread;

namespace hgpl {

class Host;

// Opaque per-plugin bridge state owned by the engine.
struct JsEngineBridge;
struct SandboxGuard;

// Services the JS runtime calls while a plugin is loaded. Implemented by the
// controller; every method may be called from the dispatcher thread only.
class EngineCallbacks {
public:
    virtual ~EngineCallbacks() = default;

    virtual Json setting_get(std::string_view plugin_id, std::string_view key, const Json& fallback) = 0;
    virtual void setting_set(std::string_view plugin_id, std::string_view key, const Json& value) = 0;
    virtual Json settings_all(std::string_view plugin_id) = 0;
    virtual void add_hook(const HookSubscription& subscription) = 0;
    virtual void remove_hook(std::string_view plugin_id, std::string_view event, bool match_substring) = 0;
    virtual void add_menu(const MenuItemRecord& item) = 0;
    virtual bool remove_menu(std::string_view plugin_id, std::string_view item_id) = 0;
    virtual bool client_send_message(
        std::string_view plugin_id,
        int account,
        const Json& params,
        std::string* error) = 0;
    virtual Json client_request(
        std::string_view plugin_id,
        int account,
        std::string_view name,
        const Json& payload,
        std::string* error) = 0;

    // Bundle assets (elyxcore.assets on Android): read-only files under the
    // plugin's own root directory.
    virtual Json assets_list(std::string_view plugin_id) = 0;
    virtual bool asset_read(std::string_view plugin_id, std::string_view name, std::string* out, std::string* error) = 0;

    // ui.alert / ui.bulletin analogue; the host owns the actual widget.
    virtual void ui_toast(std::string_view plugin_id, std::string_view text) = 0;
    virtual void ui_alert(std::string_view plugin_id, std::string_view title, std::string_view message) = 0;

    // client(account).run_on_queue(fn): defer the callback to the host loop.
    virtual void schedule(std::string_view plugin_id, int callback_id) = 0;

    virtual std::string locale() const = 0;
    virtual int active_account() const = 0;
};

class JsEngine {
public:
    JsEngine(Host* host, EngineCallbacks* callbacks);
    ~JsEngine();

    JsEngine(const JsEngine&) = delete;
    JsEngine& operator=(const JsEngine&) = delete;

    void set_security_policy(const SecurityPolicy& policy) { policy_ = policy; }
    const SecurityPolicy& security_policy() const { return policy_; }

    // Creates a fresh sandboxed heap, installs the `hg` facade, evaluates the source
    // and the plugin's hg.define({...}) call. onLoad is not called here.
    bool load(const PluginRecord& record, std::string_view source, std::string* error);
    void unload(std::string_view plugin_id);
    bool loaded(std::string_view plugin_id) const;

    bool call_lifecycle(std::string_view plugin_id, std::string_view entry, std::string* error);
    bool call_app_event(std::string_view plugin_id, std::string_view event, std::string* error);

    // Calls create_settings(); descriptors become SettingItem models for the UI.
    std::vector<SettingItem> settings(std::string_view plugin_id, std::string* error);

    // Resolves one create_sub_fragment callback into a nested settings page.
    std::vector<SettingItem> settings_sub_page(std::string_view plugin_id, int callback_id, std::string* error);

    // Runs one plugin's hook entry and decodes the returned {strategy, payload}.
    HookResult run_hook(
        std::string_view plugin_id,
        HookKind kind,
        std::string_view event,
        int account,
        const Json& input,
        const Json* error_object,
        std::string* error);

    // Invokes a stored JS callback (on_change / on_click) with a JSON argument.
    void invoke_callback(std::string_view plugin_id, int callback_id, const Json& value);

    // Invokes a stored JS callback without arguments (run_on_queue).
    void invoke_callback_noargs(std::string_view plugin_id, int callback_id);

    const Metadata* metadata(std::string_view plugin_id) const;

    // Used by the C callbacks in engine.cpp; not part of the public plugin API.
    Host* host_for_bridge() { return host_; }
    EngineCallbacks* callbacks_for_bridge() { return callbacks_; }

private:
    struct Instance {
        duk_context* ctx = nullptr;
        JsEngineBridge* bridge = nullptr;
        SandboxGuard* guard = nullptr;
        Metadata meta;
        bool evaluated = false;
    };

    Instance* find(std::string_view plugin_id);
    const Instance* find(std::string_view plugin_id) const;

    Host* host_ = nullptr;
    EngineCallbacks* callbacks_ = nullptr;
    SecurityPolicy policy_{};
    std::map<std::string, Instance, std::less<>> instances_;
};

// Evaluates `source` with a throwaway sandboxed heap and reports syntax/security errors.
bool check_plugin_source(std::string_view source, std::string* error);

} // namespace hgpl
