// C++20 header, hgpl, authenticated loopback development server (disabled by default).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace hgpl {

class Controller;

class DevServer {
public:
    explicit DevServer(Controller& controller);
    ~DevServer();

    DevServer(const DevServer&) = delete;
    DevServer& operator=(const DevServer&) = delete;

    // Mandatory bearer token required on every request ("auth" field).
    void set_auth_token(std::string token) { auth_token_ = std::move(token); }

    bool start(uint16_t port, std::string* error);
    void stop();
    bool running() const { return running_.load(); }
    uint16_t port() const { return port_; }

private:
    struct Impl;
    void accept_loop();
    void serve_connection(std::intptr_t socket);

    Controller& controller_;
    std::unique_ptr<Impl> impl_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    uint16_t port_ = 0;
    std::string auth_token_;
};

} // namespace hgpl
