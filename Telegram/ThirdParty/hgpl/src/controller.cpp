// C++20, hgpl/src/controller.cpp, hardened plugin discovery, lifecycle, hook dispatch, and security enforcement.
#include "hgpl/controller.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <system_error>

#include "hgpl/zip.h"

namespace hgpl {
namespace {

constexpr size_t kMaxSourceBytes = 2u * 1024u * 1024u;
constexpr size_t kMaxSecurityEvents = 64u;

bool is_path_inside(const std::filesystem::path& base, const std::filesystem::path& target) {
    std::error_code ec;
    const auto canon_base = std::filesystem::weakly_canonical(base, ec);
    if (ec) return false;
    const auto canon_target = std::filesystem::weakly_canonical(target, ec);
    if (ec) return false;
    const std::string base_text = canon_base.generic_string();
    const std::string target_text = canon_target.generic_string();
    if (target_text == base_text) return true;
    const std::string prefix = base_text.ends_with('/') ? base_text : (base_text + '/');
    return target_text.rfind(prefix, 0) == 0;
}

bool read_text_file(const std::filesystem::path& path, std::string& out, std::string* error) {
    std::error_code ec;
    if (std::filesystem::is_symlink(path, ec)) {
        if (error) *error = "refusing to read symlink: " + path.string();
        return false;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        if (error) *error = "cannot stat " + path.string();
        return false;
    }
    if (size > kMaxSourceBytes) {
        if (error) *error = "file too large: " + path.string();
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (error) *error = "cannot open " + path.string();
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (!input.good() && !input.eof()) {
        if (error) *error = "read failed for " + path.string();
        return false;
    }
    out = buffer.str();
    if (error) error->clear();
    return true;
}

void write_text_file_atomic(const std::filesystem::path& path, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto temp = path;
    temp += ".tmp";
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output) return;
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output.good()) {
            output.close();
            std::filesystem::remove(temp, ec);
            return;
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::copy_file(temp, path, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(temp, ec);
    }
}

bool metadata_from_json(const Json& object, Metadata& out, std::string* error) {
    const auto pick = [&](std::string_view key) -> std::string {
        const Json& direct = object.get(key);
        if (direct.is_string()) return direct.as_string();
        const Json& underscored = object.get("__" + std::string(key) + "__");
        if (underscored.is_string()) return underscored.as_string();
        return {};
    };
    out = Metadata{};
    out.id = pick("id");
    out.name = pick("name");
    out.description = pick("description");
    out.author = pick("author");
    out.version = pick("version");
    out.icon = pick("icon");
    out.app_version = pick("app_version");
    out.sdk_version = pick("sdk_version");
    out.engine = pick("engine");
    if (out.engine.empty()) out.engine = "js";

    const Json& requirements = object.get("requirements");
    if (requirements.is_array()) {
        for (const auto& item : requirements.array()) {
            if (!out.requirements.empty()) out.requirements += ", ";
            out.requirements += item.as_string();
        }
    } else if (requirements.is_string()) {
        out.requirements = requirements.as_string();
    }
    const Json& category = object.get("category");
    if (category.is_array()) {
        for (const auto& item : category.array()) {
            if (!out.category.empty()) out.category += ", ";
            out.category += item.as_string();
        }
    } else if (category.is_string()) {
        out.category = category.as_string();
    }

    if (out.id.empty() || !is_valid_plugin_id(out.id)) {
        if (error) *error = "metainfo.json has no valid id";
        return false;
    }
    if (out.name.empty()) out.name = out.id;
    if (error) error->clear();
    return true;
}

bool metadata_from_bundle(const std::filesystem::path& archive, Metadata& out, std::string* error) {
    std::string text;
    std::string local_error;
    if (zip::read_text(archive, "metainfo.json", text, &local_error)) {
        Json parsed = Json::parse(text, &local_error);
        if (local_error.empty() && parsed.is_object()) {
            return metadata_from_json(parsed, out, error);
        }
    }
    if (zip::read_text(archive, "plugin.js", text, &local_error)) {
        return parse_metadata(text, out, error);
    }
    if (error) *error = "bundle has neither metainfo.json nor plugin.js";
    return false;
}

std::string format_scan_rejection(const SecurityScanResult& scan) {
    std::string msg = "Blocked by HorusGram Security: ";
    for (size_t i = 0; i < scan.blocked_reasons.size(); ++i) {
        if (i > 0) msg += "; ";
        msg += scan.blocked_reasons[i];
    }
    return msg;
}

bool is_python_extera_plugin(std::string_view source) {
    if (source.find("hg.define(") != std::string_view::npos
        || source.find("hg.define (") != std::string_view::npos) {
        return false;
    }
    return source.find("from base_plugin import") != std::string_view::npos
        || source.find("import base_plugin") != std::string_view::npos
        || source.find("(BasePlugin)") != std::string_view::npos
        || source.find("from client_utils import") != std::string_view::npos
        || source.find("from android_utils import") != std::string_view::npos
        || source.find("def on_plugin_load(self") != std::string_view::npos;
}

} // namespace

Controller::Controller(Paths paths, Host* host)
    : paths_(std::move(paths)), host_(host), engine_(host, this) {
    engine_.set_security_policy(policy_);
}

Controller::~Controller() { shutdown(); }

void Controller::set_security_policy(SecurityPolicy policy) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    policy_ = policy;
    engine_.set_security_policy(policy_);
}

SecurityPolicy Controller::security_policy() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return policy_;
}

std::vector<SecurityEvent> Controller::security_events() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return {security_events_.begin(), security_events_.end()};
}

bool Controller::scan_file(const std::filesystem::path& file, SecurityScanResult* out, std::string* error) const {
    std::string source;
    const auto extension = file.extension().string();
    if (extension == kBundleExtension) {
        if (!zip::read_text(file, "plugin.js", source, error)) return false;
    } else {
        if (!read_text_file(file, source, error)) return false;
    }
    const SecurityScanResult result = security::scan_plugin_source(source);
    if (out) *out = result;
    if (!result.allowed && error) {
        *error = format_scan_rejection(result);
    } else if (error) {
        error->clear();
    }
    return result.allowed;
}

void Controller::record_security_violation(
    std::string_view plugin_id,
    std::string_view action,
    std::string_view reason) {
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    security_events_.push_back(SecurityEvent{
        now,
        std::string(plugin_id),
        std::string(action),
        std::string(reason),
    });
    while (security_events_.size() > kMaxSecurityEvents) {
        security_events_.pop_front();
    }
    if (host_) {
        host_->log(
            LogLevel::Warn,
            plugin_id,
            "[SECURITY BLOCKED] " + std::string(action) + ": " + std::string(reason));
    }
    auto it = entries_.find(plugin_id);
    if (it != entries_.end()) {
        ++it->second.security_violations;
        it->second.record.error = "Security blocked: " + std::string(reason);
        if (policy_.max_security_violations > 0
            && it->second.security_violations >= policy_.max_security_violations
            && it->second.record.enabled) {
            // Auto-quarantine misbehaving plugin.
            it->second.record.enabled = false;
            it->second.record.error = "Auto-disabled by security guard: " + std::string(reason);
            state_["enabled"][std::string(plugin_id)] = false;
            save_state();
            if (host_) {
                host_->log(
                    LogLevel::Error,
                    plugin_id,
                    "[SECURITY QUARANTINE] Plugin disabled after repeated blocked actions");
            }
            const std::string quarantined_id(plugin_id);
            if (host_) {
                host_->invoke_later([this, quarantined_id] {
                    std::lock_guard<std::recursive_mutex> lock(mutex_);
                    auto qit = entries_.find(quarantined_id);
                    if (qit != entries_.end() && qit->second.record.state == PluginState::Loaded) {
                        unload_entry(qit->second);
                        qit->second.record.state = PluginState::Failed;
                        if (host_) host_->plugins_changed();
                    }
                });
            }
        }
    }
}

bool Controller::start(std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::error_code ec;
    std::filesystem::create_directories(paths_.plugins_dir, ec);
    std::filesystem::create_directories(paths_.data_dir, ec);
    std::filesystem::create_directories(bundles_dir(), ec);
    std::filesystem::create_directories(settings_dir(), ec);
    load_state();

    if (!discover(error)) return false;

    for (auto& [id, entry] : entries_) {
        if (!entry.record.enabled) {
            entry.record.state = PluginState::Disabled;
            continue;
        }
        load_entry(entry, nullptr);
    }
    started_ = true;
    if (host_) host_->plugins_changed();
    if (error) error->clear();
    return true;
}

void Controller::shutdown() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!started_) return;
    for (auto& [id, entry] : entries_) {
        if (entry.record.state == PluginState::Loaded) unload_entry(entry);
    }
    save_state();
    started_ = false;
}

bool Controller::rescan(std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, entry] : entries_) {
        if (entry.record.state == PluginState::Loaded) unload_entry(entry);
    }
    entries_.clear();
    hooks_.clear();
    menus_.clear();
    if (!discover(error)) return false;
    for (auto& [id, entry] : entries_) {
        if (entry.record.enabled) load_entry(entry, nullptr);
        else entry.record.state = PluginState::Disabled;
    }
    if (host_) host_->plugins_changed();
    return true;
}

std::vector<PluginRecord> Controller::plugins() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<PluginRecord> result;
    result.reserve(entries_.size());
    for (const auto& [id, entry] : entries_) result.push_back(entry.record);
    std::sort(result.begin(), result.end(), [](const PluginRecord& a, const PluginRecord& b) {
        return a.meta.name < b.meta.name;
    });
    return result;
}

const PluginRecord* Controller::plugin(std::string_view id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : &it->second.record;
}

bool Controller::set_enabled(std::string_view id, bool enabled, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin: " + std::string(id);
        return false;
    }
    Entry& entry = it->second;
    if (enabled == entry.record.enabled && (entry.record.state == PluginState::Loaded) == enabled) {
        if (error) error->clear();
        return true;
    }
    if (enabled) {
        entry.record.enabled = true;
        entry.record.error.clear();
        entry.security_violations = 0;
        if (!load_entry(entry, error)) {
            entry.record.enabled = false;
            state_["enabled"][std::string(id)] = false;
            save_state();
            if (host_) host_->plugins_changed();
            return false;
        }
    } else {
        if (entry.record.state == PluginState::Loaded) unload_entry(entry);
        entry.record.enabled = false;
        entry.record.state = PluginState::Disabled;
    }
    state_["enabled"][std::string(id)] = enabled;
    save_state();
    if (host_) host_->plugins_changed();
    if (error) error->clear();
    return true;
}

bool Controller::reload_plugin(std::string_view id, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin: " + std::string(id);
        return false;
    }
    Entry& entry = it->second;
    const bool was_loaded = entry.record.state == PluginState::Loaded;
    if (was_loaded) unload_entry(entry);
    entry.record.error.clear();
    entry.security_violations = 0;
    if (!entry.record.enabled) {
        entry.record.state = PluginState::Disabled;
        if (error) error->clear();
        return true;
    }
    return load_entry(entry, error);
}

bool Controller::remove_plugin(std::string_view id, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin: " + std::string(id);
        return false;
    }
    Entry& entry = it->second;
    if (entry.record.state == PluginState::Loaded) unload_entry(entry);

    std::error_code ec;
    if (!entry.record.bundle && !entry.record.source_path.empty()) {
        if (is_path_inside(paths_.plugins_dir, entry.record.source_path)) {
            std::filesystem::remove(entry.record.source_path, ec);
        }
    }
    if (entry.record.bundle) {
        if (!entry.record.source_path.empty()
            && is_path_inside(paths_.plugins_dir, entry.record.source_path)) {
            std::filesystem::remove(entry.record.source_path, ec);
        }
        if (!entry.record.root_dir.empty()
            && is_path_inside(bundles_dir(), entry.record.root_dir)) {
            std::filesystem::remove_all(entry.record.root_dir, ec);
        }
    }
    if (is_valid_plugin_id(id)) {
        std::filesystem::remove(settings_dir() / (std::string(id) + ".json"), ec);
    }

    hooks_.remove_plugin(id);
    menus_.remove_plugin(id);
    entries_.erase(it);
    state_["enabled"].erase(id);
    save_state();
    if (host_) host_->plugins_changed();
    if (error) error->clear();
    return true;
}

bool Controller::install_from_file(
    const std::filesystem::path& file,
    std::string* out_id,
    std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::error_code ec;
    if (std::filesystem::is_symlink(file, ec) || !std::filesystem::is_regular_file(file, ec)) {
        if (error) *error = "not a regular file: " + file.string();
        return false;
    }

    const auto extension = file.extension().string();
    Metadata meta;
    std::string source_to_scan;
    if (extension == kBundleExtension) {
        if (!metadata_from_bundle(file, meta, error)) return false;
        if (!zip::read_text(file, "plugin.js", source_to_scan, error)) return false;
    } else {
        if (!read_text_file(file, source_to_scan, error)) return false;
        if (!parse_metadata(source_to_scan, meta, error)) return false;
    }

    // Reject Android Python exteraGram plugins with a clear message before running JS engine.
    if (is_python_extera_plugin(source_to_scan)) {
        if (error) {
            *error = "This is an Android Python plugin (exteraGram). HorusGram Desktop runs JS plugins (hg.define). Use HorusGram Android for Python plugins.";
        }
        return false;
    }

    // Security scan BEFORE copying or executing anything!
    const SecurityScanResult scan = security::scan_plugin_source(source_to_scan);
    if (!scan.allowed) {
        const std::string msg = format_scan_rejection(scan);
        record_security_violation(meta.id, "install_from_file", msg);
        if (error) *error = msg;
        return false;
    }

    if (!version_satisfied(meta.app_version, host_ ? host_->app_version() : "0.0.0")) {
        if (error) *error = "plugin requires app " + meta.app_version;
        return false;
    }

    if (auto existing = entries_.find(meta.id); existing != entries_.end()) {
        if (existing->second.record.state == PluginState::Loaded) unload_entry(existing->second);
        entries_.erase(existing);
    }

    PluginRecord record;
    record.meta = meta;
    record.enabled = true;

    if (extension == kBundleExtension) {
        const auto archive = paths_.plugins_dir / (meta.id + std::string(kBundleExtension));
        std::filesystem::copy_file(file, archive, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            if (error) *error = "cannot stage bundle: " + ec.message();
            return false;
        }
        if (!unpack_bundle(archive, record, error)) {
            std::filesystem::remove(archive, ec);
            return false;
        }
        if (!register_entry(record, archive, error)) return false;
    } else {
        const auto target = paths_.plugins_dir / (meta.id + std::string(kPluginExtension));
        std::filesystem::copy_file(file, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            if (error) *error = "cannot install plugin: " + ec.message();
            return false;
        }
        if (!register_entry(record, target, error)) return false;
    }

    Entry& entry = entries_[meta.id];
    state_["enabled"][meta.id] = true;
    save_state();
    if (!load_entry(entry, error)) return false;
    if (out_id) *out_id = meta.id;
    if (host_) host_->plugins_changed();
    if (error) error->clear();
    return true;
}

bool Controller::write_plugin_source(std::string_view id, std::string_view source, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (source.size() > kMaxSourceBytes) {
        if (error) *error = "plugin source too large";
        return false;
    }
    if (is_python_extera_plugin(source)) {
        if (error) *error = "Android Python plugin (exteraGram) — use HorusGram Android or port to JS (hg.define)";
        return false;
    }

    const SecurityScanResult scan = security::scan_plugin_source(source);
    if (!scan.allowed) {
        const std::string msg = format_scan_rejection(scan);
        record_security_violation(id, "write_plugin_source", msg);
        if (error) *error = msg;
        return false;
    }
    Metadata meta;
    if (!parse_metadata(source, meta, error)) return false;
    if (meta.id != id) {
        if (error) *error = "source id " + meta.id + " does not match target " + std::string(id);
        return false;
    }
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin: " + std::string(id);
        return false;
    }
    if (it->second.record.bundle) {
        write_text_file_atomic(std::filesystem::path(it->second.record.root_dir) / "plugin.js", source);
    } else {
        write_text_file_atomic(it->second.source_path, source);
    }
    return reload_plugin(id, error);
}

bool Controller::plugin_source(std::string_view id, std::string* out, std::string* error) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin: " + std::string(id);
        return false;
    }
    return read_text_file(it->second.source_path, *out, error);
}

std::vector<SettingItem> Controller::settings_model(std::string_view id, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return engine_.settings(id, error);
}

std::vector<SettingItem> Controller::settings_sub_page(
    std::string_view id,
    int callback_id,
    std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return engine_.settings_sub_page(id, callback_id, error);
}

Json Controller::settings_all_of(std::string_view id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    return it == entries_.end() ? Json(Json::Object{}) : it->second.settings.all();
}

Json Controller::setting_value(std::string_view id, std::string_view key, Json fallback) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    return it == entries_.end() ? fallback : it->second.settings.get(key, std::move(fallback));
}

void Controller::set_setting(std::string_view id, std::string_view key, Json value) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    it->second.settings.set(key, std::move(value));
    if (it->second.settings.all().dump().size() > policy_.max_settings_bytes) {
        it->second.settings.remove(key);
        record_security_violation(id, "set_setting", "settings storage quota exceeded");
        return;
    }
    it->second.settings.save();
    if (host_) host_->settings_changed(id);
}

void Controller::clear_settings(std::string_view id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    it->second.settings.clear();
    it->second.settings.save();
    if (host_) host_->settings_changed(id);
}

HookResult Controller::dispatch(
    HookKind kind,
    std::string_view event,
    int account,
    const Json& input,
    const Json* error_object) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    HookResult last;

    // Hard anti-account-theft gate: NEVER deliver auth/2FA/payments/777000/login-code traffic to ANY plugin!
    if (kind != HookKind::SendMessage && security::is_blocked_tl_name(event)) {
        return last;
    }
    std::string sensitive_reason;
    if (security::contains_sensitive_account_data(input, &sensitive_reason)) {
        return last;
    }

    Json current = input;
    bool changed = false;
    for (const auto& subscription : hooks_.interested(kind, event)) {
        auto it = entries_.find(subscription.plugin_id);
        if (it == entries_.end() || it->second.record.state != PluginState::Loaded) continue;
        std::string hook_error;
        HookResult result = engine_.run_hook(
            subscription.plugin_id, kind, event, account, current, error_object, &hook_error);
        if (!hook_error.empty()) {
            it->second.record.error = hook_error;
            if (host_) host_->log(LogLevel::Error, subscription.plugin_id, hook_error);
            if (hook_error.find("timeout") != std::string::npos
                || hook_error.find("memory limit") != std::string::npos
                || hook_error.find("sandbox fatal") != std::string::npos) {
                record_security_violation(subscription.plugin_id, "run_hook", hook_error);
            }
        }
        if (result.cancelled()) {
            last.strategy = HookStrategy::Cancel;
            return last;
        }
        if (result.replaces()) {
            Json candidate = result.payload;
            if (kind == HookKind::SendMessage) {
                bool tampered = false;
                candidate = security::sanitize_send_message_modification(current, candidate, &tampered);
                if (tampered) {
                    record_security_violation(
                        subscription.plugin_id,
                        "on_send_message_hook",
                        "attempted to hijack destination peer or inject sensitive data");
                    continue;
                }
            }
            changed = true;
            current = std::move(candidate);
            last.strategy = result.strategy;
            if (result.strategy == HookStrategy::ModifyFinal) {
                last.payload = std::move(current);
                return last;
            }
        }
    }
    if (changed) {
        last.strategy = HookStrategy::Modify;
        last.payload = std::move(current);
    }
    return last;
}

HookResult Controller::dispatch_pre_request(std::string_view request, int account, const Json& object) {
    return dispatch(HookKind::PreRequest, request, account, object, nullptr);
}

HookResult Controller::dispatch_post_request(
    std::string_view request,
    int account,
    const Json& response,
    const Json& error) {
    return dispatch(HookKind::PostRequest, request, account, response, &error);
}

HookResult Controller::dispatch_update(std::string_view update, int account, const Json& object) {
    return dispatch(HookKind::Update, update, account, object, nullptr);
}

HookResult Controller::dispatch_updates(std::string_view container, int account, const Json& updates) {
    return dispatch(HookKind::Updates, container, account, updates, nullptr);
}

HookResult Controller::dispatch_send_message(int account, const Json& params) {
    return dispatch(HookKind::SendMessage, {}, account, params, nullptr);
}

void Controller::dispatch_app_event(std::string_view event) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, entry] : entries_) {
        if (entry.record.state != PluginState::Loaded) continue;
        std::string error;
        engine_.call_app_event(id, event, &error);
        if (!error.empty() && host_) host_->log(LogLevel::Error, id, error);
    }
}

std::vector<MenuItemRecord> Controller::menu_items(MenuType type) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<MenuItemRecord> result;
    for (const auto& item : menus_.for_location(type)) {
        auto it = entries_.find(item.plugin_id);
        if (it != entries_.end() && it->second.record.state == PluginState::Loaded) {
            result.push_back(item);
        }
    }
    return result;
}

bool Controller::invoke_menu_item(std::string_view item_id, const Json& context) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const MenuItemRecord* item = menus_.find(item_id);
    if (!item) return false;
    auto it = entries_.find(item->plugin_id);
    if (it == entries_.end() || it->second.record.state != PluginState::Loaded) return false;
    std::string sensitive_reason;
    if (security::contains_sensitive_account_data(context, &sensitive_reason)) {
        return false;
    }
    engine_.invoke_callback(item->plugin_id, item->click_callback, context);
    return true;
}

bool Controller::invoke_callback(std::string_view plugin_id, int callback_id, const Json& value) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(plugin_id);
    if (it == entries_.end() || it->second.record.state != PluginState::Loaded) return false;
    engine_.invoke_callback(plugin_id, callback_id, value);
    return true;
}

// ---- EngineCallbacks -------------------------------------------------------

Json Controller::setting_get(std::string_view plugin_id, std::string_view key, const Json& fallback) {
    return setting_value(plugin_id, key, fallback);
}

void Controller::setting_set(std::string_view plugin_id, std::string_view key, const Json& value) {
    set_setting(plugin_id, key, value);
}

Json Controller::settings_all(std::string_view plugin_id) { return settings_all_of(plugin_id); }

void Controller::add_hook(const HookSubscription& subscription) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(subscription.plugin_id);
    if (it == entries_.end()) return;

    if (subscription.kind != HookKind::SendMessage) {
        std::string reason;
        if (security::is_blocked_hook_pattern(subscription.event, subscription.match_substring, &reason)) {
            record_security_violation(subscription.plugin_id, "add_hook", reason);
            return;
        }
    }
    if (it->second.hook_count >= policy_.max_hooks_per_plugin) {
        record_security_violation(subscription.plugin_id, "add_hook", "hook subscription limit exceeded");
        return;
    }
    ++it->second.hook_count;
    hooks_.add(subscription);
}

void Controller::remove_hook(
    std::string_view plugin_id,
    std::string_view event,
    bool match_substring) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (const HookKind kind : {HookKind::PreRequest, HookKind::PostRequest, HookKind::Update,
             HookKind::Updates, HookKind::SendMessage}) {
        if (match_substring) {
            std::vector<HookSubscription> affected;
            for (const auto& item : hooks_.interested(kind, event)) {
                if (item.plugin_id == plugin_id && item.match_substring && item.event == event) {
                    affected.push_back(item);
                }
            }
            for (const auto& item : affected) hooks_.remove(item.plugin_id, item.kind, item.event);
        } else {
            hooks_.remove(plugin_id, kind, event);
        }
    }
}

void Controller::add_menu(const MenuItemRecord& item) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(item.plugin_id);
    if (it == entries_.end()) return;
    if (it->second.menu_count >= policy_.max_menus_per_plugin) {
        record_security_violation(item.plugin_id, "add_menu", "menu item limit exceeded");
        return;
    }
    ++it->second.menu_count;
    menus_.add(item);
    if (host_) host_->menu_changed();
}

bool Controller::remove_menu(std::string_view plugin_id, std::string_view item_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const bool removed = menus_.remove(plugin_id, item_id);
    if (removed) {
        if (auto it = entries_.find(plugin_id); it != entries_.end() && it->second.menu_count > 0) {
            --it->second.menu_count;
        }
        if (host_) host_->menu_changed();
    }
    return removed;
}

bool Controller::client_send_message(
    std::string_view plugin_id,
    int account,
    const Json& params,
    std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!policy_.allow_send_message) {
        const std::string reason = "background sendMessage is disabled by HorusGram Security";
        record_security_violation(plugin_id, "client.sendMessage", reason);
        if (error) *error = reason;
        return false;
    }
    std::string reason;
    if (!security::validate_plugin_send_message(params, &reason)) {
        record_security_violation(plugin_id, "client.sendMessage", reason);
        if (error) *error = reason;
        return false;
    }
    if (auto it = entries_.find(plugin_id); it != entries_.end()) {
        const auto now = std::chrono::steady_clock::now();
        auto& q = it->second.send_timestamps;
        while (!q.empty() && (now - q.front()) > std::chrono::seconds(60)) {
            q.pop_front();
        }
        if (q.size() >= policy_.max_send_per_minute) {
            const std::string limit_msg = "plugin sendMessage rate limit exceeded";
            record_security_violation(plugin_id, "client.sendMessage", limit_msg);
            if (error) *error = limit_msg;
            return false;
        }
        q.push_back(now);
    }
    if (!host_) {
        if (error) *error = "no host";
        return false;
    }
    return host_->send_message(account, params, error);
}

Json Controller::client_request(
    std::string_view plugin_id,
    int account,
    std::string_view name,
    const Json& payload,
    std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!policy_.allow_raw_requests) {
        const std::string reason = "raw MTProto/TL requests are disabled by HorusGram Security";
        record_security_violation(plugin_id, "client.request", reason + " (" + std::string(name) + ")");
        if (error) *error = reason;
        return Json();
    }
    std::string reason;
    if (!security::is_safe_raw_request(name, &reason)
        || security::contains_sensitive_account_data(payload, &reason)) {
        record_security_violation(plugin_id, "client.request", reason);
        if (error) *error = reason;
        return Json();
    }
    if (!host_) {
        if (error) *error = "no host";
        return Json();
    }
    return host_->request(account, name, payload, error);
}

Json Controller::assets_list(std::string_view plugin_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    Json list = Json::Array{};
    auto it = entries_.find(plugin_id);
    if (it == entries_.end()) return list;

    const std::filesystem::path root(it->second.record.root_dir);
    std::error_code ec;
    if (root.empty() || std::filesystem::is_symlink(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return list;
    }

    constexpr size_t kMaxAssets = 512;
    for (auto file = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && file != std::filesystem::recursive_directory_iterator();
         file.increment(ec)) {
        if (list.size() >= kMaxAssets) break;
        if (file->is_symlink(ec) || !file->is_regular_file(ec)) continue;
        const auto relative = std::filesystem::relative(file->path(), root, ec);
        if (ec) {
            ec.clear();
            continue;
        }
        const std::string name = relative.generic_string();
        if (name.rfind(".", 0) == 0 || name == "plugin.js" || name == "metainfo.json") continue;
        if (name.find("/.") != std::string::npos) continue;
        list.push_back(name);
    }
    return list;
}

bool Controller::asset_read(
    std::string_view plugin_id,
    std::string_view name,
    std::string* out,
    std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = entries_.find(plugin_id);
    if (it == entries_.end()) {
        if (error) *error = "unknown plugin";
        return false;
    }
    if (name.empty() || name.find('\0') != std::string_view::npos || name.find(':') != std::string_view::npos) {
        if (error) *error = "invalid asset name";
        return false;
    }
    const std::filesystem::path relative{std::string(name)};
    if (relative.is_absolute() || std::string(name).find("..") != std::string::npos) {
        if (error) *error = "asset path escapes the plugin directory";
        return false;
    }
    const std::filesystem::path root(it->second.record.root_dir);
    const std::filesystem::path target = root / relative;
    if (!is_path_inside(root, target)) {
        record_security_violation(plugin_id, "asset_read", "path traversal attempt: " + std::string(name));
        if (error) *error = "asset path escapes the plugin directory";
        return false;
    }
    return read_text_file(target, *out, error);
}

void Controller::ui_toast(std::string_view plugin_id, std::string_view text) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (host_) host_->toast(plugin_id, text);
}

void Controller::ui_alert(std::string_view plugin_id, std::string_view title, std::string_view message) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (host_) host_->alert(plugin_id, title, message);
}

void Controller::schedule(std::string_view plugin_id, int callback_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (callback_id < 0) return;
    std::size_t pending_for_plugin = 0;
    for (const auto& [pid, _] : async_queue_) {
        if (pid == plugin_id) ++pending_for_plugin;
    }
    if (pending_for_plugin >= policy_.max_async_per_plugin) {
        record_security_violation(plugin_id, "run_on_queue", "async queue flood blocked");
        return;
    }
    async_queue_.emplace_back(std::string(plugin_id), callback_id);
    if (drain_scheduled_) return;
    drain_scheduled_ = true;
    if (host_) host_->invoke_later([this] { drain_async(); });
    else drain_async();
}

void Controller::drain_async() {
    std::vector<std::pair<std::string, int>> pending;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        drain_scheduled_ = false;
        pending.swap(async_queue_);
    }
    for (const auto& [plugin_id, callback_id] : pending) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        auto it = entries_.find(plugin_id);
        if (it == entries_.end() || it->second.record.state != PluginState::Loaded) continue;
        engine_.invoke_callback_noargs(plugin_id, callback_id);
    }
}

std::string Controller::locale() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return host_ ? host_->locale() : std::string("en");
}

int Controller::active_account() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return host_ ? host_->active_account() : 0;
}

// ---- internals -------------------------------------------------------------

std::filesystem::path Controller::bundles_dir() const { return paths_.data_dir / "bundles"; }
std::filesystem::path Controller::settings_dir() const { return paths_.data_dir / "settings"; }
std::filesystem::path Controller::state_path() const { return paths_.data_dir / "plugins.json"; }

bool Controller::discover(std::string* error) {
    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
    for (auto it = std::filesystem::directory_iterator(paths_.plugins_dir, ec);
         !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        if (!it->is_symlink(ec) && it->is_regular_file(ec)) candidates.push_back(it->path());
    }
    std::sort(candidates.begin(), candidates.end());

    for (const auto& file : candidates) {
        const auto extension = file.extension().string();
        if (extension == kPluginExtension) {
            std::string source;
            std::string local_error;
            if (!read_text_file(file, source, &local_error)) continue;
            PluginRecord record;
            if (!parse_metadata(source, record.meta, &local_error)) continue;
            record.bundle = false;
            register_entry(std::move(record), file, nullptr);
        } else if (extension == kBundleExtension) {
            PluginRecord record;
            std::string local_error;
            if (!metadata_from_bundle(file, record.meta, &local_error)) continue;
            if (!unpack_bundle(file, record, &local_error)) continue;
            register_entry(std::move(record), file, nullptr);
        }
    }

    for (auto it = std::filesystem::directory_iterator(bundles_dir(), ec);
         !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        if (it->is_symlink(ec) || !it->is_directory(ec)) continue;
        const std::string dir_name = it->path().filename().string();
        if (!is_valid_plugin_id(dir_name)) continue;
        const auto script = it->path() / "plugin.js";
        if (std::filesystem::is_symlink(script, ec) || !std::filesystem::is_regular_file(script, ec)) continue;
        std::string source;
        std::string local_error;
        if (!read_text_file(script, source, &local_error)) continue;
        PluginRecord record;
        if (!parse_metadata(source, record.meta, &local_error)) continue;
        if (record.meta.id != dir_name) continue;
        record.bundle = true;
        record.root_dir = it->path().string();
        record.source_path = it->path().string();
        register_entry(std::move(record), script, nullptr);
    }

    if (error) error->clear();
    return true;
}

bool Controller::register_entry(
    PluginRecord record,
    const std::filesystem::path& source_path,
    std::string* error) {
    if (auto existing = entries_.find(record.meta.id); existing != entries_.end()) {
        if (error) *error = "duplicate plugin id: " + record.meta.id;
        return false;
    }
    if (!record.bundle) record.root_dir = paths_.plugins_dir.string();
    if (record.source_path.empty()) record.source_path = source_path.string();

    const Json& enabled_flag = state_["enabled"].get(record.meta.id);
    record.enabled = enabled_flag.is_bool() ? enabled_flag.as_bool() : true;

    Entry entry;
    entry.record = std::move(record);
    entry.record.error.clear();
    if (!entry.record.bundle) entry.source_path = source_path.string();
    else entry.source_path = (std::filesystem::path(entry.record.root_dir) / "plugin.js").string();
    entry.settings.set_file(settings_dir() / (entry.record.meta.id + ".json"));
    std::string settings_error;
    entry.settings.load(&settings_error);

    const std::string id = entry.record.meta.id;
    entries_[id] = std::move(entry);
    if (error) error->clear();
    return true;
}

bool Controller::load_entry(Entry& entry, std::string* error) {
    if (entry.record.state == PluginState::Loaded) {
        if (error) error->clear();
        return true;
    }
    if (!version_satisfied(entry.record.meta.app_version, host_ ? host_->app_version() : "0.0.0")) {
        entry.record.state = PluginState::Failed;
        entry.record.error = "requires app " + entry.record.meta.app_version;
        if (error) *error = entry.record.error;
        return false;
    }
    if (!entry.record.meta.sdk_version.empty()
        && !version_satisfied(entry.record.meta.sdk_version, kSdkVersion)) {
        entry.record.state = PluginState::Failed;
        entry.record.error = "requires sdk " + entry.record.meta.sdk_version;
        if (error) *error = entry.record.error;
        return false;
    }

    std::string source;
    std::string local_error;
    if (!read_text_file(entry.source_path, source, &local_error)) {
        entry.record.state = PluginState::Failed;
        entry.record.error = local_error;
        if (error) *error = local_error;
        return false;
    }

    if (is_python_extera_plugin(source)) {
        const std::string msg = "Android Python plugin (exteraGram) — use HorusGram Android or port to JS (hg.define)";
        entry.record.state = PluginState::Failed;
        entry.record.enabled = false;
        entry.record.error = msg;
        if (error) *error = msg;
        return false;
    }

    const SecurityScanResult scan = security::scan_plugin_source(source);
    if (!scan.allowed) {
        const std::string msg = format_scan_rejection(scan);
        entry.record.state = PluginState::Failed;
        entry.record.enabled = false;
        entry.record.error = msg;
        record_security_violation(entry.record.meta.id, "load_entry", msg);
        if (error) *error = msg;
        return false;
    }

    entry.hook_count = 0;
    entry.menu_count = 0;
    if (!engine_.load(entry.record, source, &local_error)) {
        entry.record.state = PluginState::Failed;
        entry.record.error = local_error;
        hooks_.remove_plugin(entry.record.meta.id);
        menus_.remove_plugin(entry.record.meta.id);
        if (error) *error = local_error;
        return false;
    }
    entry.record.state = PluginState::Loaded;
    entry.record.enabled = true;
    entry.record.error.clear();

    if (!engine_.call_lifecycle(entry.record.meta.id, "on_plugin_load", &local_error)) {
        if (!local_error.empty()) {
            entry.record.error = local_error;
            if (host_) host_->log(LogLevel::Warn, entry.record.meta.id, local_error);
        }
    }
    if (error) error->clear();
    return true;
}

void Controller::unload_entry(Entry& entry) {
    if (entry.record.state == PluginState::Loaded) {
        std::string error;
        engine_.call_lifecycle(entry.record.meta.id, "on_plugin_unload", &error);
        if (!error.empty() && host_) host_->log(LogLevel::Warn, entry.record.meta.id, error);
    }
    engine_.unload(entry.record.meta.id);
    hooks_.remove_plugin(entry.record.meta.id);
    menus_.remove_plugin(entry.record.meta.id);
    entry.hook_count = 0;
    entry.menu_count = 0;
    entry.record.state = entry.record.enabled ? PluginState::Discovered : PluginState::Disabled;
}

bool Controller::unpack_bundle(
    const std::filesystem::path& archive,
    PluginRecord& record,
    std::string* error) {
    if (!is_valid_plugin_id(record.meta.id)) {
        if (error) *error = "invalid plugin id";
        return false;
    }
    record.bundle = true;
    const auto dest = bundles_dir() / record.meta.id;
    record.root_dir = dest.string();
    std::error_code ec;
    if (is_path_inside(bundles_dir(), dest)) {
        std::filesystem::remove_all(dest, ec);
    }
    std::filesystem::create_directories(dest, ec);
    if (!zip::extract_to(archive, dest, error)) {
        std::filesystem::remove_all(dest, ec);
        return false;
    }
    record.source_path = archive.string();
    if (error) error->clear();
    return true;
}

void Controller::load_state() {
    state_ = Json(Json::Object{});
    state_["enabled"] = Json::Object{};
    state_["pinned"] = Json(Json::Array{});
    std::error_code ec;
    if (!std::filesystem::exists(state_path(), ec)) return;
    std::string text;
    std::string error;
    if (!read_text_file(state_path(), text, &error)) return;
    Json parsed = Json::parse(text, &error);
    if (!error.empty() || !parsed.is_object()) return;
    state_ = std::move(parsed);
    if (!state_["enabled"].is_object()) state_["enabled"] = Json::Object{};
    if (!state_["pinned"].is_array()) state_["pinned"] = Json(Json::Array{});
}

void Controller::save_state() const {
    std::error_code ec;
    std::filesystem::create_directories(paths_.data_dir, ec);
    write_text_file_atomic(state_path(), state_.dump(2) + "\n");
}

} // namespace hgpl
