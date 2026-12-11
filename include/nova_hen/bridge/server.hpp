// SPDX-License-Identifier: GPL-3.0-or-later
// BridgeServer: POSIX TCP listener + RFC 6455 WebSocket (nova-sdk codec),
// one bounded thread per connection. Binds 127.0.0.1 unless LAN is opted in.
#pragma once

#include <atomic>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "nova_hen/bridge/bridge.hpp"

namespace nova::hen::bridge {

class BridgeServer {
public:
    struct Options {
        std::string bind_address = "127.0.0.1";
        std::uint16_t port = 7710;  // 0 = ephemeral (tests)
        int max_connections = 8;
        int handshake_timeout_ms = 5000;
    };
    BridgeServer(Bridge& bridge, Logger& log, Options opts);
    ~BridgeServer();

    Status start();
    void stop();  // graceful: close 1001 to every client, join all threads
    std::uint16_t port() const { return bound_port_; }

private:
    struct Conn;
    void accept_loop();
    void serve(std::shared_ptr<Conn> c);

    Bridge& bridge_;
    Logger& log_;
    Options opts_;
    int listen_fd_ = -1;
    int wake_[2] = {-1, -1};
    std::uint16_t bound_port_ = 0;
    std::atomic<bool> stopping_{false};
    std::atomic<int> active_{0};
    std::thread accept_thread_;
    std::mutex mu_;
    std::list<std::shared_ptr<Conn>> conns_;
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::list<Worker> workers_;
};

}  // namespace nova::hen::bridge
