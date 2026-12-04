// C++20, hgpl/src/cli/main.cpp, headless driver: scan, check, simulate hooks, dev server.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "hgpl/controller.h"
#include "hgpl/dev_server.h"
#include "hgpl/engine.h"
#include "hgpl/json.h"
#include "hgpl/zip.h"

namespace {

using namespace hgpl;

class ConsoleHost final : public Host {
public:
    std::string app_version() const override { return "1.0.0"; }

    bool send_message(int account, const Json& params, std::string* error) override {
        std::printf("send_message account=%d params=%s\n", account, params.dump().c_str());
        if (error) error->clear();
        return true;
    }

    void log(LogLevel level, std::string_view plugin_id, std::string_view message) override {
        const char* tag = level == LogLevel::Error ? "error"
            : level == LogLevel::Warn ? "warn"
            : level == LogLevel::Debug ? "debug" : "info";
        std::printf("[%.*s] %s: %.*s\n",
            static_cast<int>(plugin_id.size()), plugin_id.data(), tag,
            static_cast<int>(message.size()), message.data());
    }
};

std::string read_file(const std::filesystem::path& path) {
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    if (!file) return {};
    std::string data;
    char buffer[8192];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) data.append(buffer, got);
    std::fclose(file);
    return data;
}

int usage() {
    std::printf(
        "hgpl_cli <command> [options]\n"
        "  scan  --plugins DIR --data DIR            list discovered plugins\n"
        "  check FILE                                parse metadata and JS syntax\n"
        "  run   FILE [--send TEXT] [--hook NAME]    load one plugin and simulate\n"
        "  install FILE --plugins DIR --data DIR     install a .plugin or .zip\n"
        "  serve --plugins DIR --data DIR [--port N] start the dev server\n");
    return 2;
}

struct Args {
    std::string command;
    std::vector<std::string> positional;
    std::map<std::string, std::string, std::less<>> options;

    std::string get(std::string_view key, std::string fallback = {}) const {
        auto it = options.find(key);
        return it == options.end() ? std::move(fallback) : it->second;
    }
};

Args parse_args(int argc, char** argv) {
    Args args;
    for (int i = 1; i < argc; ++i) {
        std::string value = argv[i];
        if (value.rfind("--", 0) == 0) {
            std::string key = value.substr(2);
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                args.options[key] = argv[++i];
            } else {
                args.options[key] = "1";
            }
        } else if (args.command.empty()) {
            args.command = value;
        } else {
            args.positional.push_back(value);
        }
    }
    return args;
}

int command_check(const std::filesystem::path& file) {
    std::string source;
    if (file.extension() == kBundleExtension) {
        std::string error;
        if (!zip::read_text(file, "plugin.js", source, &error)) {
            std::printf("bundle error: %s\n", error.c_str());
            return 1;
        }
    } else {
        source = read_file(file);
    }
    if (source.empty()) {
        std::printf("cannot read %s\n", file.string().c_str());
        return 1;
    }
    Metadata meta;
    std::string error;
    if (!parse_metadata(source, meta, &error)) {
        std::printf("metadata error: %s\n", error.c_str());
        return 1;
    }
    if (!check_plugin_source(source, &error)) {
        std::printf("js error: %s\n", error.c_str());
        return 1;
    }
    std::printf("ok: %s (%s %s) author=%s\n",
        meta.id.c_str(), meta.name.c_str(), meta.version.c_str(), meta.author.c_str());
    return 0;
}

int command_run(const Args& args) {
    if (args.positional.empty()) return usage();
    const std::filesystem::path file = args.positional.front();
    const std::string source = read_file(file);
    if (source.empty()) {
        std::printf("cannot read %s\n", file.string().c_str());
        return 1;
    }
    const auto temp_root = std::filesystem::temp_directory_path() / "hgpl-cli-run";
    Paths paths{temp_root / "plugins", temp_root / "data"};
    std::error_code ec;
    std::filesystem::remove_all(temp_root, ec);
    std::filesystem::create_directories(paths.plugins_dir, ec);

    Metadata meta;
    std::string error;
    if (!parse_metadata(source, meta, &error)) {
        std::printf("metadata error: %s\n", error.c_str());
        return 1;
    }
    const auto target = paths.plugins_dir / (meta.id + std::string(kPluginExtension));
    std::filesystem::copy_file(file, target, std::filesystem::copy_options::overwrite_existing, ec);

    ConsoleHost host;
    Controller controller(paths, &host);
    if (!controller.start(&error)) {
        std::printf("start failed: %s\n", error.c_str());
        return 1;
    }
    const PluginRecord* record = controller.plugin(meta.id);
    if (!record || record->state != PluginState::Loaded) {
        std::printf("load failed: %s\n", record ? record->error.c_str() : "not found");
        return 1;
    }
    std::printf("loaded %s\n", meta.id.c_str());

    const auto model = controller.settings_model(meta.id, &error);
    for (const auto& item : model) {
        std::printf("setting %s key=%s text=%s%s%s%s\n",
            std::string(to_string(item.type)).c_str(),
            item.key.c_str(),
            item.text.c_str(),
            item.callback >= 0 ? " change" : "",
            item.long_click_callback >= 0 ? " long_click" : "",
            item.sub_page_callback >= 0 ? " sub_page" : "");
    }
    for (const auto& item : model) {
        if (item.sub_page_callback < 0) continue;
        const auto nested = controller.settings_sub_page(meta.id, item.sub_page_callback, &error);
        for (const auto& row : nested) {
            std::printf("  sub setting %s text=%s\n",
                std::string(to_string(row.type)).c_str(), row.text.c_str());
        }
    }

    const std::string send = args.get("send");
    if (!send.empty()) {
        Json::Object fields;
        fields["message"] = send;
        Json params(std::move(fields));
        const HookResult result = controller.dispatch_send_message(0, params);
        if (result.cancelled()) {
            std::printf("send cancelled by plugin\n");
        } else if (result.replaces()) {
            std::printf("send rewritten: %s\n", result.payload.dump().c_str());
        } else {
            std::printf("send unchanged\n");
        }
    }

    const std::string hook = args.get("hook");
    if (!hook.empty()) {
        Json::Object fields;
        fields["_"] = hook;
        Json object(std::move(fields));
        HookResult result = controller.dispatch_pre_request(hook, 0, object);
        std::printf("pre_request[%s]: %s %s\n",
            hook.c_str(),
            std::string(to_string(result.strategy)).c_str(),
            result.payload.dump().c_str());
        if (result.cancelled()) return 0;
        if (hook == "TL_account_updateStatus") {
            result = controller.dispatch_pre_request(hook, 0, object);
        }
    }

    const std::string update = args.get("update");
    if (!update.empty()) {
        Json::Object fields;
        fields["_"] = update;
        const HookResult result = controller.dispatch_update(update, 0, Json(std::move(fields)));
        std::printf("update[%s]: %s %s\n",
            update.c_str(),
            std::string(to_string(result.strategy)).c_str(),
            result.payload.dump().c_str());
    }

    controller.shutdown();
    return 0;
}

int command_scan(const Args& args) {
    Paths paths{
        std::filesystem::path(args.get("plugins", "plugins")),
        std::filesystem::path(args.get("data", "data"))};
    ConsoleHost host;
    Controller controller(paths, &host);
    std::string error;
    if (!controller.start(&error)) {
        std::printf("start failed: %s\n", error.c_str());
        return 1;
    }
    for (const auto& record : controller.plugins()) {
        std::printf("%-16s %-8s %-10s %s\n",
            record.meta.id.c_str(),
            record.meta.version.c_str(),
            std::string(to_string(record.state)).c_str(),
            record.meta.name.c_str());
        if (!record.error.empty()) std::printf("  error: %s\n", record.error.c_str());
    }
    controller.shutdown();
    return 0;
}

int command_install(const Args& args) {
    if (args.positional.empty()) return usage();
    Paths paths{
        std::filesystem::path(args.get("plugins", "plugins")),
        std::filesystem::path(args.get("data", "data"))};
    ConsoleHost host;
    Controller controller(paths, &host);
    std::string error;
    if (!controller.start(&error)) {
        std::printf("start failed: %s\n", error.c_str());
        return 1;
    }
    std::string installed;
    if (!controller.install_from_file(args.positional.front(), &installed, &error)) {
        std::printf("install failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("installed %s\n", installed.c_str());
    controller.shutdown();
    return 0;
}

int command_serve(const Args& args) {
    Paths paths{
        std::filesystem::path(args.get("plugins", "plugins")),
        std::filesystem::path(args.get("data", "data"))};
    ConsoleHost host;
    Controller controller(paths, &host);
    std::string error;
    if (!controller.start(&error)) {
        std::printf("start failed: %s\n", error.c_str());
        return 1;
    }
    const int port = std::stoi(args.get("port", "42690"));
    const std::string token = args.get("token");
    DevServer server(controller);
    server.set_auth_token(token);
    if (!server.start(static_cast<uint16_t>(port), &error)) {
        std::printf("dev server failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("dev server on 127.0.0.1:%d (ctrl+c to stop)\n", server.port());
    std::string line;
    std::getline(std::cin, line);
    server.stop();
    controller.shutdown();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const Args args = parse_args(argc, argv);
    if (args.command.empty() || args.command == "help") return usage();
    if (args.command == "check" && !args.positional.empty()) return command_check(args.positional.front());
    if (args.command == "run") return command_run(args);
    if (args.command == "scan") return command_scan(args);
    if (args.command == "install") return command_install(args);
    if (args.command == "serve") return command_serve(args);
    return usage();
}
