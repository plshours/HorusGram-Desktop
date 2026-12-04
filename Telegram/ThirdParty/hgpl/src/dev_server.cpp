// C++20, hgpl/src/dev_server.cpp, exteraGram-style TCP JSON dev server.
#include "hgpl/dev_server.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

#include "hgpl/controller.h"
#include "hgpl/json.h"
#include "hgpl/security.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using socket_t = SOCKET;
static constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
#endif

namespace hgpl {
namespace {

#ifdef _WIN32
struct WsaGuard {
    WsaGuard() {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WsaGuard() { WSACleanup(); }
};
#endif

void close_socket(socket_t socket) {
#ifdef _WIN32
    closesocket(socket);
#else
    ::close(socket);
#endif
}

std::string base64_decode(std::string_view input) {
    static const auto value_of = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve(input.size() * 3 / 4);
    int accumulator = 0;
    int bits = 0;
    for (const char c : input) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        const int value = value_of(c);
        if (value < 0) return {};
        accumulator = (accumulator << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((accumulator >> bits) & 0xFF));
        }
    }
    return out;
}

// Extracts one top-level JSON object from a socket buffer, respecting strings.
bool take_message(std::string& buffer, std::string& out) {
    size_t start = 0;
    while (start < buffer.size() && std::isspace(static_cast<unsigned char>(buffer[start]))) ++start;
    if (start == buffer.size()) {
        buffer.clear();
        return false;
    }
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (size_t i = start; i < buffer.size(); ++i) {
        const char c = buffer[i];
        if (in_string) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0) {
                out = buffer.substr(start, i - start + 1);
                buffer.erase(0, i + 1);
                return true;
            }
        }
    }
    return false;
}

Json plugin_summary(const PluginRecord& record) {
    Json item = Json::Object{};
    item["id"] = record.meta.id;
    item["name"] = record.meta.name;
    item["version"] = record.meta.version;
    item["description"] = record.meta.description;
    item["author"] = record.meta.author;
    item["icon"] = record.meta.icon;
    item["category"] = record.meta.category;
    item["state"] = std::string(to_string(record.state));
    item["enabled"] = record.enabled;
    item["bundle"] = record.bundle;
    item["engine"] = record.meta.engine;
    item["has_error"] = !record.error.empty();
    item["error"] = record.error;
    return item;
}

Json settings_summary(const std::vector<SettingItem>& model) {
    Json list = Json::Array{};
    for (const auto& row : model) {
        Json item = Json::Object{};
        item["type"] = std::string(to_string(row.type));
        item["key"] = row.key;
        item["text"] = row.text;
        item["subtext"] = row.subtext;
        item["icon"] = row.icon;
        item["default"] = row.value;
        item["accent"] = row.accent;
        item["red"] = row.red;
        item["multiline"] = row.multiline;
        item["max_length"] = row.max_length;
        item["link_alias"] = row.link_alias;
        item["has_change"] = row.callback >= 0;
        item["has_long_click"] = row.long_click_callback >= 0;
        item["has_sub_page"] = row.sub_page_callback >= 0;
        item["callback"] = row.sub_page_callback;
        list.push_back(std::move(item));
    }
    return list;
}

} // namespace

struct DevServer::Impl {
#ifdef _WIN32
    WsaGuard wsa;
#endif
    socket_t listener = kInvalidSocket;
    int install_counter = 0;
};

DevServer::DevServer(Controller& controller) : controller_(controller), impl_(std::make_unique<Impl>()) {}

DevServer::~DevServer() { stop(); }

bool DevServer::start(uint16_t port, std::string* error) {
    if (running_.load()) {
        if (error) *error = "server already running";
        return false;
    }
    if (auth_token_.size() < 16) {
        if (error) *error = "dev server requires an auth_token (>= 16 chars)";
        return false;
    }
    socket_t listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == kInvalidSocket) {
        if (error) *error = "socket() failed";
        return false;
    }
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close_socket(listener);
        if (error) *error = "bind to 127.0.0.1:" + std::to_string(port) + " failed";
        return false;
    }
    if (::listen(listener, 4) != 0) {
        close_socket(listener);
        if (error) *error = "listen failed";
        return false;
    }

    sockaddr_in actual{};
    socklen_t length = sizeof(actual);
    if (getsockname(listener, reinterpret_cast<sockaddr*>(&actual), &length) == 0) {
        port_ = ntohs(actual.sin_port);
    } else {
        port_ = port;
    }

    impl_->listener = listener;
    stop_requested_.store(false);
    running_.store(true);
    thread_ = std::thread([this] { accept_loop(); });
    if (error) error->clear();
    return true;
}

void DevServer::stop() {
    if (!running_.exchange(false)) return;
    stop_requested_.store(true);
    if (thread_.joinable()) thread_.join();
    if (impl_->listener != kInvalidSocket) {
        close_socket(impl_->listener);
        impl_->listener = kInvalidSocket;
    }
}

void DevServer::accept_loop() {
    while (!stop_requested_.load()) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(impl_->listener, &read_set);
        timeval timeout{0, 200000};
#ifdef _WIN32
        const int ready = select(0, &read_set, nullptr, nullptr, &timeout);
#else
        const int ready = select(impl_->listener + 1, &read_set, nullptr, nullptr, &timeout);
#endif
        if (ready <= 0) continue;

        sockaddr_in client{};
        socklen_t length = sizeof(client);
        const socket_t connection = ::accept(
            impl_->listener, reinterpret_cast<sockaddr*>(&client), &length);
        if (connection == kInvalidSocket) continue;
        serve_connection(static_cast<std::intptr_t>(connection));
        close_socket(connection);
    }
}

void DevServer::serve_connection(std::intptr_t raw_socket) {
    const socket_t connection = static_cast<socket_t>(raw_socket);
    std::string buffer;
    char chunk[4096];

    while (!stop_requested_.load()) {
        const int received = ::recv(connection, chunk, sizeof(chunk), 0);
        if (received <= 0) break;
        buffer.append(chunk, static_cast<size_t>(received));
        if (buffer.size() > 8u * 1024u * 1024u) break;

        std::string message;
        while (take_message(buffer, message)) {
            std::string parse_error;
            const Json request = Json::parse(message, &parse_error);
            Json response = Json::Object{};
            if (!parse_error.empty() || !request.is_object()) {
                response["error"] = "bad json: " + parse_error;
                response["#"] = Json();
            } else {
                response["#"] = request.get("#");
                const std::string provided_token = request["auth"].as_string();
                bool token_match = (provided_token.size() == auth_token_.size());
                unsigned char diff = 0;
                for (size_t ti = 0; ti < auth_token_.size() && ti < provided_token.size(); ++ti) {
                    diff |= static_cast<unsigned char>(provided_token[ti] ^ auth_token_[ti]);
                }
                if (!token_match || diff != 0) {
                    response["ok"] = false;
                    response["error"] = "unauthorized";
                } else {
                const std::string command = request["@"].as_string();

                if (command == "ping") {
                    response["pong"] = true;
                } else if (command == "get_plugins") {
                    Json list = Json::Array{};
                    for (const auto& item : controller_.plugins()) list.push_back(plugin_summary(item));
                    response["plugins"] = std::move(list);
                } else if (command == "enable_plugin" || command == "disable_plugin"
                           || command == "reload_plugin" || command == "remove_plugin") {
                    const std::string id = request["plugin_id"].as_string();
                    std::string error;
                    bool ok = false;
                    if (command == "enable_plugin") ok = controller_.set_enabled(id, true, &error);
                    else if (command == "disable_plugin") ok = controller_.set_enabled(id, false, &error);
                    else if (command == "reload_plugin") ok = controller_.reload_plugin(id, &error);
                    else ok = controller_.remove_plugin(id, &error);
                    response["ok"] = ok;
                    if (!ok) response["error"] = error;
                } else if (command == "write_plugin") {
                    const std::string id = request["plugin_id"].as_string();
                    const std::string content = request["content"].as_string();
                    std::string error;
                    const bool ok = controller_.write_plugin_source(id, content, &error);
                    response["ok"] = ok;
                    if (!ok) response["error"] = error;
                } else if (command == "install_plugin") {
                    const std::string filename = security::sanitize_filename(
                        request["filename"].string_or("plugin.zip"));
                    const std::string bytes = base64_decode(request["content"].as_string());
                    std::string error;
                    if (bytes.empty() || bytes.size() > 8u * 1024u * 1024u) {
                        response["ok"] = false;
                        response["error"] = "empty, oversized, or invalid base64 content";
                    } else {
                        const auto temp = controller_.paths().data_dir / "tmp"
                            / ("install-" + std::to_string(++impl_->install_counter) + "-" + filename);
                        std::error_code ec;
                        std::filesystem::create_directories(temp.parent_path(), ec);
                        {
                            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
                            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                        }
                        std::string installed;
                        const bool ok = controller_.install_from_file(temp, &installed, &error);
                        std::filesystem::remove(temp, ec);
                        response["ok"] = ok;
                        if (ok) response["plugin_id"] = installed;
                        else response["error"] = error;
                    }
                } else if (command == "get_settings") {
                    response["settings"] = controller_.settings_all_of(request["plugin_id"].as_string());
                } else if (command == "set_setting") {
                    controller_.set_setting(
                        request["plugin_id"].as_string(),
                        request["key"].as_string(),
                        request["value"]);
                    response["ok"] = true;
                } else if (command == "clear_settings") {
                    controller_.clear_settings(request["plugin_id"].as_string());
                    response["ok"] = true;
                } else if (command == "get_menu_items") {
                    Json list = Json::Array{};
                    const std::string type = request["menu_type"].string_or("main_menu");
                    for (const auto& item : controller_.menu_items(menu_type_from(type))) {
                        Json entry = Json::Object{};
                        entry["plugin_id"] = item.plugin_id;
                        entry["item_id"] = item.item_id;
                        entry["text"] = item.text;
                        entry["subtext"] = item.subtext;
                        entry["icon"] = item.icon;
                        entry["menu_type"] = std::string(to_string(item.menu_type));
                        entry["priority"] = item.priority;
                        list.push_back(std::move(entry));
                    }
                    response["items"] = std::move(list);
                } else if (command == "get_plugin_source") {
                    std::string source;
                    std::string error;
                    if (controller_.plugin_source(request["plugin_id"].as_string(), &source, &error)) {
                        response["ok"] = true;
                        response["content"] = source;
                    } else {
                        response["ok"] = false;
                        response["error"] = error;
                    }
                } else if (command == "get_settings_model") {
                    std::string error;
                    const auto model = controller_.settings_model(request["plugin_id"].as_string(), &error);
                    response["ok"] = error.empty();
                    response["items"] = settings_summary(model);
                    if (!error.empty()) response["error"] = error;
                } else if (command == "get_settings_sub_page") {
                    std::string error;
                    const auto model = controller_.settings_sub_page(
                        request["plugin_id"].as_string(),
                        request["callback"].as_int(-1),
                        &error);
                    response["ok"] = error.empty();
                    response["items"] = settings_summary(model);
                    if (!error.empty()) response["error"] = error;
                } else if (command == "invoke_menu_item") {
                    const bool ok = controller_.invoke_menu_item(
                        request["item_id"].as_string(), request["context"]);
                    response["ok"] = ok;
                } else if (command == "dispatch") {
                    const std::string kind = request["kind"].string_or("update");
                    const std::string event = request["event"].as_string();
                    const int account = request["account"].as_int(0);
                    const Json payload = request["payload"];
                    HookResult result;
                    if (kind == "pre_request") {
                        result = controller_.dispatch_pre_request(event, account, payload);
                    } else if (kind == "post_request") {
                        result = controller_.dispatch_post_request(
                            event, account, payload, request["error"]);
                    } else if (kind == "update") {
                        result = controller_.dispatch_update(event, account, payload);
                    } else if (kind == "updates") {
                        result = controller_.dispatch_updates(event, account, payload);
                    } else if (kind == "send_message") {
                        result = controller_.dispatch_send_message(account, payload);
                    } else {
                        response["ok"] = false;
                        response["error"] = "unknown dispatch kind: " + kind;
                    }
                    if (!response.contains("error")) {
                        response["ok"] = true;
                        response["strategy"] = std::string(to_string(result.strategy));
                        response["payload"] = result.payload;
                    }
                } else if (command == "app_event") {
                    controller_.dispatch_app_event(request["event"].as_string());
                    response["ok"] = true;
                } else {
                    response["error"] = "unknown command: " + command;
                }
                }
            }
            const std::string payload = response.dump() + "\n";
            ::send(connection, payload.data(), static_cast<int>(payload.size()), 0);
        }
    }
}

} // namespace hgpl
