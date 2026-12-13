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

    // Self-heal: when the listening socket fails (poll reports an error on it, or accept() fails with an error
    // that is not about one connection), it is closed and opened again on the same address and port, with
    // backoff from 250 ms to 8 s. Meanwhile degraded() is true and says why (system.getHealth "listener").
    bool degraded() const;
    std::string degraded_reason() const;
    // Tests: break the listening socket (shutdown) and make the next `failing_reopens` reopen attempts fail.
    void inject_listener_failure(int failing_reopens);

private:
    struct Conn;
    Status open_listener(std::uint16_t port);
    void reopen_listener(const std::string& why);
    void accept_loop();
    void serve(std::shared_ptr<Conn> c);

    Bridge& bridge_;
    Logger& log_;
    Options opts_;
    std::atomic<int> listen_fd_{-1};  // atomic: the test hook reads it while the accept thread reopens
    int wake_[2] = {-1, -1};
    std::atomic<std::uint16_t> bound_port_{0};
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
    mutable std::mutex health_mu_;
    std::string degraded_;              // empty: listening normally
    std::atomic<int> failing_reopens_{0};  // tests only
};

}  // namespace nova::hen::bridge
