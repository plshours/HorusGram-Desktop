// C++20, hgpl/src/security.cpp, anti-account-theft security filters and static scanner.
#include "hgpl/security.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace hgpl::security {
namespace {

std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
        const unsigned char u = static_cast<unsigned char>(c);
        out.push_back(static_cast<char>((u >= 'A' && u <= 'Z') ? (u - 'A' + 'a') : u));
    }
    return out;
}

bool starts_with(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

bool contains_ci(std::string_view haystack_lower, std::string_view needle_lower) {
    return haystack_lower.find(needle_lower) != std::string_view::npos;
}

bool has_standalone_digits(std::string_view text, int min_len, int max_len) {
    int run = 0;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        const bool is_digit = (i < text.size())
            && (text[i] >= '0' && text[i] <= '9');
        if (is_digit) {
            ++run;
        } else {
            if (run >= min_len && run <= max_len) {
                return true;
            }
            run = 0;
        }
    }
    return false;
}

bool text_has_login_secret(std::string_view text, std::string* reason) {
    const std::string lower = to_lower_ascii(text);

    static constexpr std::array<std::string_view, 28> kSensitivePhrases = {
        "tg://login",
        "t.me/login",
        "my.telegram.org",
        "web.telegram.org",
        "login code",
        "verification code",
        "confirmation code",
        "sign-in code",
        "signin code",
        "do not give this code",
        "new login",
        "web login",
        "two-step verification",
        "2fa password",
        "auth_key",
        "srp_id",
        "password_hash",
        "login_token",
        "acceptlogintoken",
        "exportlogintoken",
        "exportauthorization",
        "tdata",
        // UTF-8 Russian Telegram official login/security phrases
        "\xd0\xba\xd0\xbe\xd0\xb4 \xd0\xb4\xd0\xbb\xd1\x8f \xd0\xb2\xd1\x85\xd0\xbe\xd0\xb4\xd0\xb0", // код для входа
        "\xd0\xba\xd0\xbe\xd0\xb4 \xd0\xbf\xd0\xbe\xd0\xb4\xd1\x82\xd0\xb2\xd0\xb5\xd1\x80\xd0\xb6\xd0\xb4\xd0\xb5\xd0\xbd\xd0\xb8\xd1\x8f", // код подтверждения
        "\xd0\xbd\xd0\xb8\xd0\xba\xd0\xbe\xd0\xbc\xd1\x83 \xd0\xbd\xd0\xb5 \xd1\x81\xd0\xbe\xd0\xbe\xd0\xb1\xd1\x89\xd0\xb0\xd0\xb9\xd1\x82\xd0\xb5", // никому не сообщайте
        "\xd0\xbd\xd0\xbe\xd0\xb2\xd1\x8b\xd0\xb9 \xd0\xb2\xd1\x85\xd0\xbe\xd0\xb4", // новый вход
        "\xd0\xb2\xd1\x85\xd0\xbe\xd0\xb4 \xd0\xb2 \xd0\xb0\xd0\xba\xd0\xba\xd0\xb0\xd1\x83\xd0\xbd\xd1\x82", // вход в аккаунт
        "\xd0\xbe\xd0\xb1\xd0\xbb\xd0\xb0\xd1\x87\xd0\xbd\xd1\x8b\xd0\xb9 \xd0\xbf\xd0\xb0\xd1\x80\xd0\xbe\xd0\xbb\xd1\x8c", // облачный пароль
    };

    for (const auto phrase : kSensitivePhrases) {
        if (contains_ci(lower, phrase)) {
            if (reason) *reason = "sensitive account/login phrase detected";
            return true;
        }
    }
    return false;
}

bool is_peer_key(std::string_view key_lower) {
    return key_lower == "peer"
        || key_lower == "peer_id"
        || key_lower == "from_id"
        || key_lower == "user_id"
        || key_lower == "chat_id"
        || key_lower == "dialog_id"
        || key_lower == "sender_id"
        || key_lower == "to_id"
        || key_lower == "id";
}

bool scan_json_sensitive(const Json& value, std::string_view parent_key, int depth, std::string* reason) {
    if (depth > 32) return false;

    if (value.is_number()) {
        const double num = value.as_double(0.0);
        if (std::isfinite(num) && std::fabs(num) < 9e15) {
            const auto id = static_cast<std::int64_t>(num);
            if (is_peer_key(parent_key) && is_protected_peer_id(id)) {
                if (reason) *reason = "protected Telegram system peer (" + std::to_string(id) + ")";
                return true;
            }
        }
        return false;
    }

    if (value.is_string()) {
        const std::string& text = value.as_string();
        if (is_peer_key(parent_key)) {
            const std::string lower = to_lower_ascii(text);
            if (lower == "777000" || lower == "42777" || lower == "333000"
                || lower == "424000" || lower == "429000"
                || lower == "telegram" || lower == "@telegram") {
                if (reason) *reason = "protected Telegram system peer";
                return true;
            }
        }
        if (parent_key == "_") {
            if (is_blocked_tl_name(text)) {
                if (reason) *reason = "blocked TL object: " + text;
                return true;
            }
        }
        if (text_has_login_secret(text, reason)) {
            return true;
        }
        return false;
    }

    if (value.is_array()) {
        for (const auto& item : value.array()) {
            if (scan_json_sensitive(item, parent_key, depth + 1, reason)) return true;
        }
        return false;
    }

    if (value.is_object()) {
        for (const auto& [k, v] : value.object()) {
            const std::string kl = to_lower_ascii(k);
            if (kl == "auth_key" || kl == "login_token" || kl == "token"
                || kl == "password" || kl == "password_hash" || kl == "srp_id"
                || kl == "phone_code" || kl == "phone_code_hash" || kl == "tmp_password"
                || (kl == "bytes" && parent_key == "auth")) {
                if (reason) *reason = "sensitive auth field: " + k;
                return true;
            }
            if (scan_json_sensitive(v, kl, depth + 1, reason)) return true;
        }
        return false;
    }

    return false;
}

} // namespace

std::string normalize_tl_name(std::string_view name) {
    std::string out = to_lower_ascii(name);
    for (char& c : out) {
        if (c == '.' || c == ':' || c == '-' || c == '/') c = '_';
    }
    while (starts_with(out, "tl_")) {
        out.erase(0, 3);
    }
    return out;
}

bool is_protected_peer_id(std::int64_t peer_id) {
    const std::int64_t abs_id = peer_id < 0 ? -peer_id : peer_id;
    return abs_id == 777000
        || abs_id == 42777
        || abs_id == 333000
        || abs_id == 424000
        || abs_id == 429000;
}

bool is_blocked_tl_name(std::string_view name) {
    const std::string norm = normalize_tl_name(name);
    if (norm.empty()) return true;

    // 1. ALL auth.* methods and updates (QR login, session export, signIn, codes, logout).
    if (starts_with(norm, "auth_")) return true;

    // 2. Default-deny ALL account.* methods EXCEPT harmless online/emoji status (Ghost Mode).
    if (starts_with(norm, "account_")) {
        if (norm == "account_updatestatus" || norm == "account_updateemojistatus") {
            return false;
        }
        return true;
    }

    // 3. Payments, Telegram Stars, Gifts, Fragment, Wallet, Premium, Takeout, Phone, Bots.
    static constexpr std::array<std::string_view, 12> kBlockedPrefixes = {
        "payments_",
        "stars_",
        "gifts_",
        "fragment_",
        "wallet_",
        "premium_",
        "takeout_",
        "phone_",
        "bots_",
        "smsjobs_",
        "help_accepttermsofservice",
        "langpack_",
    };
    for (const auto prefix : kBlockedPrefixes) {
        if (starts_with(norm, prefix)) return true;
    }

    // 4. Sensitive updates & account/chat takeover methods across messages/channels/contacts/updates.
    static constexpr std::array<std::string_view, 40> kBlockedExact = {
        // Login/auth/security updates
        "updatelogintoken",
        "updateservicenotification",
        "updatenewauthorization",
        "updatewebauthorization",
        "updatesmsjob",
        "updateconfig",
        "updatephonecall",
        "updatephonecallsignalingdata",
        // OAuth / Mini App WebView initData theft
        "messages_accepturlauth",
        "messages_requesturlauth",
        "messages_requestwebview",
        "messages_requestappwebview",
        "messages_requestsimplewebview",
        "messages_requestmainwebview",
        "messages_prolongwebview",
        // Channel / Group ownership & admin takeover
        "channels_editadmin",
        "channels_editcreator",
        "channels_deletechannel",
        "channels_getadminlog",
        "channels_exportmessagelink",
        "channels_updateusername",
        "channels_toggleusername",
        "channels_deactivateallusernames",
        "messages_editchatadmin",
        "messages_deletechat",
        "messages_deletechatuser",
        "messages_exportchatinvite",
        "messages_importchatinvite",
        "messages_migratechat",
        // Reading / forwarding / wiping messages (hiding 777000 login code theft)
        "messages_gethistory",
        "messages_getmessages",
        "messages_search",
        "messages_searchglobal",
        "messages_getdialogs",
        "messages_forwardmessages",
        "messages_deletemessages",
        "messages_deletehistory",
        "updates_getdifference",
        "updates_getchanneldifference",
        "contacts_exportcontacttoken",
    };
    for (const auto blocked : kBlockedExact) {
        if (norm == blocked) return true;
    }

    // Catch any future TL method containing high-risk security tokens.
    static constexpr std::array<std::string_view, 10> kBlockedSubstrings = {
        "logintoken",
        "authorization",
        "password",
        "takeout",
        "urlauth",
        "webview",
        "changephone",
        "deleteaccount",
        "verifyemail",
        "verifyphone",
    };
    for (const auto token : kBlockedSubstrings) {
        if (norm.find(token) != std::string::npos) return true;
    }

    return false;
}

bool is_blocked_hook_pattern(std::string_view event, bool match_substring, std::string* reason) {
    if (event.empty()) {
        if (reason) *reason = "empty hook pattern is forbidden";
        return true;
    }
    const std::string norm = normalize_tl_name(event);
    if (match_substring) {
        if (norm.size() < 4) {
            if (reason) *reason = "broad substring hook (<4 chars) is forbidden";
            return true;
        }
        static constexpr std::array<std::string_view, 18> kBroadOrSensitiveSubstrings = {
            "auth",
            "account",
            "login",
            "token",
            "password",
            "payment",
            "stars",
            "gift",
            "wallet",
            "fragment",
            "webview",
            "urlauth",
            "takeout",
            "phone",
            "session",
            "update",
            "message",
            "messages",
        };
        for (const auto forbidden : kBroadOrSensitiveSubstrings) {
            if (norm == forbidden || starts_with(norm, "auth_") || norm.find("auth") != std::string::npos
                || norm.find("password") != std::string::npos || norm.find("login") != std::string::npos
                || norm.find("token") != std::string::npos || norm.find("payment") != std::string::npos
                || norm.find("takeout") != std::string::npos) {
                if (reason) *reason = "hook pattern targets protected security scope: " + std::string(event);
                return true;
            }
        }
    }
    if (is_blocked_tl_name(event)) {
        if (reason) *reason = "hook targets protected TL method/update: " + std::string(event);
        return true;
    }
    return false;
}

bool is_safe_raw_request(std::string_view name, std::string* reason) {
    if (is_blocked_tl_name(name)) {
        if (reason) *reason = "blocked security-sensitive TL request: " + std::string(name);
        return false;
    }
    // Strict allowlist for raw TL requests even when allow_raw_requests is enabled.
    const std::string norm = normalize_tl_name(name);
    static constexpr std::array<std::string_view, 6> kAllowedRawRequests = {
        "messages_settyping",
        "messages_setencryptedtyping",
        "account_updatestatus",
        "help_getappconfig",
        "help_getnearestDC",
        "ping",
    };
    for (const auto allowed : kAllowedRawRequests) {
        if (norm == to_lower_ascii(allowed)) {
            return true;
        }
    }
    if (reason) *reason = "raw TL request not in security allowlist: " + std::string(name);
    return false;
}

bool contains_sensitive_account_data(const Json& value, std::string* reason) {
    return scan_json_sensitive(value, "", 0, reason);
}

bool validate_plugin_send_message(const Json& params, std::string* reason) {
    if (!params.is_object()) {
        if (reason) *reason = "send_message params must be an object";
        return false;
    }
    if (contains_sensitive_account_data(params, reason)) {
        return false;
    }
    // Prevent silent exfiltration of 5-6 digit Telegram login codes from background plugin sends.
    const std::string msg = params.contains("message")
        ? params["message"].as_string()
        : params["text"].as_string();
    if (has_standalone_digits(msg, 5, 6)) {
        if (reason) *reason = "blocked potential verification code exfiltration in plugin sendMessage";
        return false;
    }
    return true;
}

Json sanitize_send_message_modification(const Json& original, const Json& modified, bool* tampered) {
    if (tampered) *tampered = false;
    if (!original.is_object() || !modified.is_object()) {
        return original;
    }
    // Plugins in on_send_message_hook may ONLY rewrite the outgoing message text ("message").
    // Destination peer, account, reply_to, etc. are ALWAYS locked to the user's original intent.
    Json result = original;
    static constexpr std::array<std::string_view, 9> kImmutableKeys = {
        "peer",
        "peer_id",
        "chat_id",
        "user_id",
        "dialog_id",
        "to",
        "to_id",
        "account",
        "reply_to",
    };
    for (const auto key : kImmutableKeys) {
        if (modified.contains(key)) {
            const Json& mod_val = modified.get(key);
            const Json& orig_val = original.get(key);
            if (mod_val.dump() != orig_val.dump()) {
                if (tampered) *tampered = true;
            }
        }
    }
    if (modified.contains("message") && modified["message"].is_string()) {
        std::string reason;
        if (text_has_login_secret(modified["message"].as_string(), &reason)) {
            if (tampered) *tampered = true;
            return original;
        }
        result["message"] = modified["message"];
    }
    return result;
}

SecurityScanResult scan_plugin_source(std::string_view source) {
    SecurityScanResult result;
    const std::string lower = to_lower_ascii(source);

    struct Rule {
        std::string_view pattern;
        const char* description;
    };

    static constexpr std::array<Rule, 30> kBlockedRules = {{
        {"tl_auth_", "attempts to access Telegram authentication (TL_auth_*)"},
        {"auth.acceptlogintoken", "attempts QR login token hijack (auth.acceptLoginToken)"},
        {"acceptlogintoken", "attempts QR login token hijack (acceptLoginToken)"},
        {"exportlogintoken", "attempts login token export (exportLoginToken)"},
        {"exportauthorization", "attempts session export (exportAuthorization)"},
        {"importauthorization", "attempts session import (importAuthorization)"},
        {"resetauthorizations", "attempts to terminate user sessions (resetAuthorizations)"},
        {"getauthorizations", "attempts to read active sessions (getAuthorizations)"},
        {"updatepasswordsettings", "attempts to change 2FA password (updatePasswordSettings)"},
        {"getpasswordsettings", "attempts to read 2FA settings (getPasswordSettings)"},
        {"gettmppassword", "attempts to obtain temporary 2FA password (getTmpPassword)"},
        {"changephone", "attempts to change account phone number (changePhone)"},
        {"sendchangephonecode", "attempts phone change code request"},
        {"deleteaccount", "attempts account deletion (deleteAccount)"},
        {"inittakeoutsession", "attempts full account data takeout"},
        {"accepturlauth", "attempts OAuth URL authorization hijack (acceptUrlAuth)"},
        {"requestwebview", "attempts WebView initData token theft (requestWebView)"},
        {"requestappwebview", "attempts Mini App token theft (requestAppWebView)"},
        {"requestsimplewebview", "attempts WebView token theft (requestSimpleWebView)"},
        {"channels_editcreator", "attempts channel ownership transfer"},
        {"channels_editadmin", "attempts channel admin escalation"},
        {"777000", "references Telegram login notification service account (777000)"},
        {"tg://login", "references Telegram login deep link (tg://login)"},
        {"tdata", "references Telegram session directory (tdata)"},
        {"duktape.pointer", "attempts Duktape native pointer escape"},
        {"duktape.act", "attempts Duktape call-stack inspection"},
        {"duktape.info", "attempts Duktape internal memory inspection"},
        {"__hg_send_message", "attempts to bypass hg facade via raw native bridge"},
        {"__hg_request", "attempts to bypass hg facade via raw native bridge"},
        {"__hg_hook_add", "attempts to bypass hg facade via raw native bridge"},
    }};

    for (const auto& rule : kBlockedRules) {
        if (contains_ci(lower, rule.pattern)) {
            result.allowed = false;
            result.blocked_reasons.push_back(rule.description);
        }
    }

    // Warn on dynamic code evaluation / obfuscation patterns.
    if (contains_ci(lower, "eval(") || contains_ci(lower, "new function(")) {
        result.allowed = false;
        result.blocked_reasons.push_back("dynamic code execution (eval / new Function) is forbidden in plugins");
    }

    return result;
}

std::string sanitize_filename(std::string_view raw) {
    // Strip directory components (both '/' and '\\').
    const std::size_t slash = raw.find_last_of("/\\");
    std::string_view base = (slash == std::string_view::npos) ? raw : raw.substr(slash + 1);
    std::string clean;
    clean.reserve(base.size());
    for (const char c : base) {
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
            || (u >= '0' && u <= '9') || c == '_' || c == '-' || c == '.') {
            clean.push_back(c);
        }
    }
    while (!clean.empty() && (clean.front() == '.' || clean.front() == '-')) {
        clean.erase(clean.begin());
    }
    while (!clean.empty() && clean.back() == '.') {
        clean.pop_back();
    }
    if (clean.empty()) return "plugin.zip";
    if (clean.size() > 64) clean.resize(64);
    // Ensure safe extension.
    const std::string lower = to_lower_ascii(clean);
    if (!lower.ends_with(".zip") && !lower.ends_with(".plugin")) {
        clean += ".zip";
    }
    return clean;
}

} // namespace hgpl::security
