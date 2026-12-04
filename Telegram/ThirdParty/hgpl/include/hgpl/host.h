// C++20 header, hgpl, host services the plugin engine calls into the application.
#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "hgpl/json.h"

namespace hgpl {

enum class LogLevel { Debug, Info, Warn, Error };

// Implemented by the HorusGram adapter (Qt/tdesktop) or by the CLI host.
// Every call is made while the controller lock is held: keep it short and never
// re-enter the controller from these methods.
class Host {
public:
    virtual ~Host() = default;

    virtual void log(LogLevel level, std::string_view plugin_id, std::string_view message);
    virtual bool send_message(int account, const Json& params, std::string* error);
    virtual Json request(int account, std::string_view name, const Json& payload, std::string* error);

    virtual std::string app_version() const;
    virtual std::string locale() const;
    virtual int active_account() const;

    // Plugin-facing UI. Defaults write to the log so a headless host stays usable.
    virtual void toast(std::string_view plugin_id, std::string_view text);
    virtual void alert(std::string_view plugin_id, std::string_view title, std::string_view message);

    // run_on_queue(): the default host has no event loop, so the task runs inline.
    // HorusGram overrides this with crl::on_main(). Never called with the engine
    // heap on the stack; the callback is re-entered through Controller::drain_async.
    virtual void invoke_later(std::function<void()> task);

    virtual void plugins_changed();
    virtual void settings_changed(std::string_view plugin_id);
    virtual void menu_changed();
};

class NullHost final : public Host {
public:
    bool send_message(int account, const Json& params, std::string* error) override;
};

} // namespace hgpl
