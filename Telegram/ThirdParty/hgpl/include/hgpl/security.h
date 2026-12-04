// C++20 header, hgpl, anti-account-theft security policy, static scanner, and runtime guard.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "hgpl/json.h"

namespace hgpl {

struct SecurityPolicy {
    // By default, plugins CANNOT send background messages or raw MTProto/TL requests.
    // Even if explicitly enabled by the user/host, hard account-protection filters
    // (auth/*, account/*, payments/*, 777000, login codes, WebView/UrlAuth) can NEVER be bypassed.
    bool allow_send_message = false;
    bool allow_raw_requests = false;

    // Sandbox resource limits per plugin.
    std::size_t max_memory_bytes = 16u * 1024u * 1024u;
    int load_timeout_ms = 500;
    int call_timeout_ms = 150;
    std::size_t max_hooks_per_plugin = 64;
    std::size_t max_menus_per_plugin = 32;
    std::size_t max_callbacks_per_plugin = 512;
    std::size_t max_async_per_plugin = 64;
    std::size_t max_settings_bytes = 256u * 1024u;
    std::size_t max_send_per_minute = 5;

    // Auto-disable (quarantine) a plugin after repeated blocked security violations.
    int max_security_violations = 5;
};

struct SecurityScanResult {
    bool allowed = true;
    std::vector<std::string> blocked_reasons;
    std::vector<std::string> warnings;
};

struct SecurityEvent {
    std::int64_t timestamp = 0;
    std::string plugin_id;
    std::string action;
    std::string reason;
};

namespace security {

// Normalizes a TL constructor or method name for security comparisons:
// lowercases ASCII, strips leading "tl_" or "tl.", converts '.' to '_'.
std::string normalize_tl_name(std::string_view name);

// Returns true if the TL method/update name is security-sensitive (auth, 2FA,
// sessions, phone/email change, payments/stars/gifts, channel ownership,
// WebView/UrlAuth tokens, takeout, login notifications, message reading/deletion).
bool is_blocked_tl_name(std::string_view name);

// Returns true if a hook subscription (exact or substring) is forbidden or too broad.
bool is_blocked_hook_pattern(std::string_view event, bool match_substring, std::string* reason);

// Returns true ONLY for explicitly safe, non-account-sensitive TL methods
// when allow_raw_requests is enabled.
bool is_safe_raw_request(std::string_view name, std::string* reason);

// Returns true if a peer id belongs to Telegram official service/login/support accounts
// (e.g. 777000, 42777, 333000, 424000, 429000).
bool is_protected_peer_id(std::int64_t peer_id);

// Recursively scans a JSON payload (update, request, response, or send_message params)
// for protected Telegram system peers (777000) or login-code / session / 2FA secrets.
bool contains_sensitive_account_data(const Json& value, std::string* reason);

// Validates a background client.sendMessage() call from a plugin against
// exfiltration of login codes, protected peers, and secrets.
bool validate_plugin_send_message(const Json& params, std::string* reason);

// Sanitizes the result of an on_send_message_hook so a plugin can ONLY modify
// message text and can NEVER hijack peer/chat/user/account/reply destination.
Json sanitize_send_message_modification(const Json& original, const Json& modified, bool* tampered);

// Static pre-load / pre-install scanner for plugin JavaScript source.
// Rejects sources containing account-takeover TL methods, 777000 targeting,
// session/tdata harvesting, or Duktape sandbox-escape primitives.
SecurityScanResult scan_plugin_source(std::string_view source);

// Sanitizes a filename (e.g. from DevServer install_plugin) to a safe basename.
std::string sanitize_filename(std::string_view raw);

} // namespace security

} // namespace hgpl
