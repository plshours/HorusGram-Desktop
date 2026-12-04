// C++20, hgpl/src/host.cpp, default host behaviour (logging to stderr, no app bridge).
#include "hgpl/host.h"

#include <cstdio>

namespace hgpl {

void Host::log(LogLevel level, std::string_view plugin_id, std::string_view message) {
    const char* tag = "info";
    switch (level) {
    case LogLevel::Debug: tag = "debug"; break;
    case LogLevel::Info: tag = "info"; break;
    case LogLevel::Warn: tag = "warn"; break;
    case LogLevel::Error: tag = "error"; break;
    }
    std::fprintf(
        stderr,
        "[plugin.%.*s] %s: %.*s\n",
        static_cast<int>(plugin_id.size()),
        plugin_id.data(),
        tag,
        static_cast<int>(message.size()),
        message.data());
}

bool Host::send_message(int, const Json&, std::string* error) {
    if (error) *error = "host does not implement send_message";
    return false;
}

Json Host::request(int, std::string_view name, const Json&, std::string* error) {
    if (error) *error = "host does not implement request(" + std::string(name) + ")";
    return Json();
}

std::string Host::app_version() const { return "0.0.0"; }

std::string Host::locale() const { return "en"; }

int Host::active_account() const { return 0; }

void Host::toast(std::string_view plugin_id, std::string_view text) {
    log(LogLevel::Info, plugin_id, "toast: " + std::string(text));
}

void Host::alert(std::string_view plugin_id, std::string_view title, std::string_view message) {
    log(LogLevel::Info, plugin_id, "alert: " + std::string(title) + " / " + std::string(message));
}

void Host::invoke_later(std::function<void()> task) {
    if (task) task();
}

void Host::plugins_changed() {}

void Host::settings_changed(std::string_view) {}

void Host::menu_changed() {}

bool NullHost::send_message(int, const Json& params, std::string* error) {
    // Records nothing; used by tests and the headless CLI to prove a plugin tried to send.
    if (!params.contains("message") && !params.contains("text")) {
        if (error) *error = "send_message params need a message field";
        return false;
    }
    if (error) error->clear();
    return true;
}

} // namespace hgpl
