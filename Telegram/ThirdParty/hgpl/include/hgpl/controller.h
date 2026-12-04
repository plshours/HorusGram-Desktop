// C++20 header, hgpl, hardened plugin controller: discovery, lifecycle, hooks, settings, menus, security.
#pragma once

#include <chrono>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hgpl/engine.h"
#include "hgpl/hooks.h"
#include "hgpl/host.h"
#include "hgpl/menu.h"
#include "hgpl/plugin.h"
#include "hgpl/security.h"
#include "hgpl/settings.h"

namespace hgpl {

struct Paths {
    std::filesystem::path plugins_dir; // installed .plugin files and .zip bundles
    std::filesystem::path data_dir;    // state, settings, unpacked bundles
};

class Controller final : public EngineCallbacks {
public:
    Controller(Paths paths, Host* host);
    ~Controller() override;

    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    void set_security_policy(SecurityPolicy policy);
    SecurityPolicy security_policy() const;
    std::vector<SecurityEvent> security_events() const;
    bool scan_file(const std::filesystem::path& file, SecurityScanResult* out, std::string* error) const;

    // Discovers plugins, then loads every enabled one and fires on_plugin_load.
    bool start(std::string* error);
    void shutdown();

    bool rescan(std::string* error);

    std::vector<PluginRecord> plugins() const;
    const PluginRecord* plugin(std::string_view id) const;

    bool set_enabled(std::string_view id, bool enabled, std::string* error);
    bool reload_plugin(std::string_view id, std::string* error);
    bool remove_plugin(std::string_view id, std::string* error);

    // Copies a .plugin file or extracts a .zip bundle into the plugins directory.
    // Performs static security scan before installing.
    bool install_from_file(const std::filesystem::path& file, std::string* out_id, std::string* error);

    // Dev-server write path: full JS source for an existing plugin.
    bool write_plugin_source(std::string_view id, std::string_view source, std::string* error);
    // Dev-server read path: current source of an installed plugin.
    bool plugin_source(std::string_view id, std::string* out, std::string* error) const;

    // Settings model for the UI (create_settings() descriptors).
    std::vector<SettingItem> settings_model(std::string_view id, std::string* error);
    // Nested page for a row that used create_sub_fragment.
    std::vector<SettingItem> settings_sub_page(std::string_view id, int callback_id, std::string* error);
    Json settings_all_of(std::string_view id) const;
    Json setting_value(std::string_view id, std::string_view key, Json fallback) const;
    void set_setting(std::string_view id, std::string_view key, Json value);
    void clear_settings(std::string_view id);

    // Hook dispatch. Sensitive account events (777000, auth/*, account/*, payments/*)
    // are strictly filtered before reaching any plugin.
    HookResult dispatch_pre_request(std::string_view request, int account, const Json& request_object);
    HookResult dispatch_post_request(
        std::string_view request, int account, const Json& response, const Json& error);
    HookResult dispatch_update(std::string_view update, int account, const Json& update_object);
    HookResult dispatch_updates(std::string_view container, int account, const Json& updates);
    HookResult dispatch_send_message(int account, const Json& params);
    void dispatch_app_event(std::string_view event);

    std::vector<MenuItemRecord> menu_items(MenuType type) const;
    bool invoke_menu_item(std::string_view item_id, const Json& context);
    bool invoke_callback(std::string_view plugin_id, int callback_id, const Json& value);

    const HookTable& hooks() const { return hooks_; }
    const MenuTable& menus() const { return menus_; }
    Paths paths() const { return paths_; }
    Host* host() const { return host_; }

    // EngineCallbacks
    Json setting_get(std::string_view plugin_id, std::string_view key, const Json& fallback) override;
    void setting_set(std::string_view plugin_id, std::string_view key, const Json& value) override;
    Json settings_all(std::string_view plugin_id) override;
    void add_hook(const HookSubscription& subscription) override;
    void remove_hook(std::string_view plugin_id, std::string_view event, bool match_substring) override;
    void add_menu(const MenuItemRecord& item) override;
    bool remove_menu(std::string_view plugin_id, std::string_view item_id) override;
    bool client_send_message(
        std::string_view plugin_id,
        int account,
        const Json& params,
        std::string* error) override;
    Json client_request(
        std::string_view plugin_id,
        int account,
        std::string_view name,
        const Json& payload,
        std::string* error) override;
    Json assets_list(std::string_view plugin_id) override;
    bool asset_read(std::string_view plugin_id, std::string_view name, std::string* out, std::string* error) override;
    void ui_toast(std::string_view plugin_id, std::string_view text) override;
    void ui_alert(std::string_view plugin_id, std::string_view title, std::string_view message) override;
    void schedule(std::string_view plugin_id, int callback_id) override;
    std::string locale() const override;
    int active_account() const override;

    // Runs callbacks queued by run_on_queue on the host thread.
    void drain_async();

private:
    struct Entry {
        PluginRecord record;
        std::string source_path; // .plugin file or plugin.js inside a bundle
        SettingsStore settings;
        std::size_t hook_count = 0;
        std::size_t menu_count = 0;
        int security_violations = 0;
        std::deque<std::chrono::steady_clock::time_point> send_timestamps;
    };

    bool discover(std::string* error);
    bool register_entry(PluginRecord record, const std::filesystem::path& source_path, std::string* error);
    bool load_entry(Entry& entry, std::string* error);
    void unload_entry(Entry& entry);
    bool unpack_bundle(const std::filesystem::path& archive, PluginRecord& record, std::string* error);
    void record_security_violation(std::string_view plugin_id, std::string_view action, std::string_view reason);
    void load_state();
    void save_state() const;
    std::filesystem::path bundles_dir() const;
    std::filesystem::path settings_dir() const;
    std::filesystem::path state_path() const;
    HookResult dispatch(HookKind kind, std::string_view event, int account, const Json& input, const Json* error_object);

    Paths paths_;
    Host* host_ = nullptr;
    SecurityPolicy policy_{};
    mutable std::recursive_mutex mutex_;
    std::map<std::string, Entry, std::less<>> entries_;
    HookTable hooks_;
    MenuTable menus_;
    JsEngine engine_;
    Json state_ = Json::Object{};
    std::vector<std::pair<std::string, int>> async_queue_;
    std::deque<SecurityEvent> security_events_;
    bool drain_scheduled_ = false;
    bool started_ = false;
};

} // namespace hgpl
