// SPDX-License-Identifier: GPL-3.0-or-later
// POSIX socket transport. One thread per connection, bounded by
// max_connections; poll() with a 500 ms tick so stop() is prompt.
#include "nova_hen/bridge/server.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#include <nova/protocol/version.hpp>
#include <nova/protocol/websocket.hpp>

namespace ws = nova::protocol::ws;

namespace nova::hen::bridge {

namespace {
constexpr int kSendMs = 5000;  // for a whole message, however much of it the peer has read
constexpr int kWhileStoppingMs = 500;  // to send or to drain: keeps stop() near its ~2 s budget

// False: the message did not go whole, so nothing more may be sent on `fd`.
bool send_all(int fd, const std::string& data, const std::atomic<bool>& stopping) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_DONTWAIT | MSG_NOSIGNAL;
#else
    constexpr int flags = MSG_DONTWAIT;
#endif
    const auto start = std::chrono::steady_clock::now();
    std::size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = ::send(fd, data.data() + off, data.size() - off, flags);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
        } else if (n == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            return false;
        }
        if (off == data.size()) break;
        const auto limit = std::chrono::milliseconds(stopping ? kWhileStoppingMs : kSendMs);
        if (std::chrono::steady_clock::now() - start >= limit) return false;
        pollfd p{fd, POLLOUT, 0};
        (void)::poll(&p, 1, 100);  // short: `stopping` may change meanwhile
    }
    return true;
}

// Closing a socket with unread data sends a reset, and the peer may then lose our last answer (a
// close frame, an HTTP error). So: shut down the send side only, read and drop what the peer still
// sends until it closes or a limit is reached, then close. Limits are per connection.
constexpr int kDrainMs = 2000;
constexpr std::size_t kDrainBytes = 1 << 20;

void drain_and_close(int fd, int max_ms, std::size_t max_bytes, const std::atomic<bool>* stopping) {
    ::shutdown(fd, SHUT_WR);
    const auto start = std::chrono::steady_clock::now();
    char tmp[16384];
    std::size_t total = 0;
    while (total < max_bytes) {
        const auto limit = std::chrono::milliseconds(stopping && *stopping ? std::min(max_ms, kWhileStoppingMs) : max_ms);
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(start + limit - std::chrono::steady_clock::now()).count();
        if (left <= 0) break;
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(std::min<long long>(left, 100))) == 0) continue;
        ssize_t n = ::recv(fd, tmp, std::min(sizeof tmp, max_bytes - total), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        total += static_cast<std::size_t>(n);
    }
    ::close(fd);
}
}  // namespace

struct BridgeServer::Conn : IConnection {
    explicit Conn(const std::atomic<bool>& server_stopping) : stopping(server_stopping) {}
    const std::atomic<bool>& stopping;
    int fd = -1;
    std::string remote;
    std::mutex send_mu;
    std::atomic<bool> closed{false};

    void send_text(const std::string& text) override { send_message(ws::Opcode::Text, text); }
    void send_message(ws::Opcode opcode, const std::string& payload) {
        std::lock_guard<std::mutex> lk(send_mu);
        if (closed) return;
        if (!send_all(fd, ws::encode_message(ws::Role::Server, opcode, payload), stopping)) closed = true;
    }
    void close(std::uint16_t code, const std::string& reason) override {
        std::lock_guard<std::mutex> lk(send_mu);
        if (closed.exchange(true)) return;
        (void)send_all(fd, ws::encode_close(ws::Role::Server, code, reason), stopping);
        // Send side only (see drain_and_close); the reader sees `closed` within its 500 ms poll.
        ::shutdown(fd, SHUT_WR);
    }
    std::string remote_address() const override { return remote; }
};

BridgeServer::BridgeServer(Bridge& bridge, Logger& log, Options opts) : bridge_(bridge), log_(log), opts_(std::move(opts)) {}

BridgeServer::~BridgeServer() { stop(); }

Status BridgeServer::open_listener(std::uint16_t port) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, opts_.bind_address.c_str(), &addr.sin_addr) != 1)
        return Status::backend_error("invalid bind address " + opts_.bind_address);
    if (failing_reopens_ > 0 && failing_reopens_-- > 0) return Status::unavailable("simulated failure (test)");
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return Status::backend_error("socket() failed");
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(fd, 16) != 0) {
        std::string err = std::strerror(errno);
        ::close(fd);
        return Status::unavailable("cannot listen on " + opts_.bind_address + ":" + std::to_string(port) + ": " + err);
    }
    socklen_t len = sizeof addr;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    bound_port_ = ntohs(addr.sin_port);
    listen_fd_ = fd;
    return ok_status();
}

Status BridgeServer::start() {
    Status s = open_listener(opts_.port);
    if (!s) return s;
    if (::pipe(wake_) != 0) return Status::backend_error("pipe() failed");
    stopping_ = false;
    accept_thread_ = std::thread([this] { accept_loop(); });
    log_.log(LogLevel::Info, "transport", "listening on " + opts_.bind_address + ":" + std::to_string(bound_port_));
    return ok_status();
}

void BridgeServer::stop() {
    if (wake_[1] < 0 || stopping_.exchange(true)) return;
    if (wake_[1] >= 0) (void)!::write(wake_[1], "x", 1);
    if (accept_thread_.joinable()) accept_thread_.join();
    bridge_.close_all(ws::close_code::GoingAway, "server shutting down");
    std::list<Worker> workers;
    {
        std::lock_guard<std::mutex> lk(mu_);
        workers.swap(workers_);
    }
    for (auto& w : workers) w.thread.join();
    if (listen_fd_ >= 0) ::close(listen_fd_);
    listen_fd_ = -1;
    for (int& fd : wake_) {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    log_.log(LogLevel::Info, "transport", "stopped");
}

bool BridgeServer::degraded() const {
    std::lock_guard<std::mutex> lk(health_mu_);
    return !degraded_.empty();
}

std::string BridgeServer::degraded_reason() const {
    std::lock_guard<std::mutex> lk(health_mu_);
    return degraded_;
}

void BridgeServer::inject_listener_failure(int failing_reopens) {
    failing_reopens_ = failing_reopens;
    if (listen_fd_ >= 0) ::shutdown(listen_fd_, SHUT_RDWR);  // accept() and poll() now report an error
}

// On the accept thread. Before, an error on the listening socket made the loop spin on it for ever (for
// example after rest mode took the network away); now the socket is opened again, with backoff.
void BridgeServer::reopen_listener(const std::string& why) {
    ::close(listen_fd_);
    listen_fd_ = -1;
    const std::string what = "listener failed (" + why + "); opening it again";
    {
        std::lock_guard<std::mutex> lk(health_mu_);
        degraded_ = what;
    }
    log_.log(LogLevel::Warn, "transport", what);
    for (int wait_ms = 250; !stopping_; wait_ms = std::min(wait_ms * 2, 8000)) {
        pollfd w{wake_[0], POLLIN, 0};
        if (::poll(&w, 1, wait_ms) > 0) return;  // stop() was called
        Status s = open_listener(bound_port_);  // the same port, also when it was ephemeral
        if (s) {
            {
                std::lock_guard<std::mutex> lk(health_mu_);
                degraded_.clear();
            }
            log_.log(LogLevel::Info, "transport", "listening again on " + opts_.bind_address + ":" + std::to_string(bound_port_));
            return;
        }
        {
            std::lock_guard<std::mutex> lk(health_mu_);
            degraded_ = what + ": " + s.message();
        }
    }
}

void BridgeServer::accept_loop() {
    while (!stopping_) {
        if (listen_fd_ < 0) {
            reopen_listener("not open");
            continue;
        }
        pollfd fds[2] = {{listen_fd_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
        if (::poll(fds, 2, 500) <= 0) continue;
        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            reopen_listener("poll reported an error on the socket");
            continue;
        }
        if (!(fds[0].revents & POLLIN)) continue;
        sockaddr_in peer{};
        socklen_t plen = sizeof peer;
        int fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer), &plen);
        if (fd < 0) {
            const int e = errno;
            // About one connection, or out of descriptors or memory for now: keep the socket.
            if (e == EINTR || e == EAGAIN || e == EWOULDBLOCK || e == ECONNABORTED || e == EPROTO) continue;
            if (e == EMFILE || e == ENFILE || e == ENOBUFS || e == ENOMEM) {
                pollfd w{wake_[0], POLLIN, 0};
                (void)::poll(&w, 1, 200);  // no busy loop while the process is out of descriptors
                continue;
            }
            reopen_listener(std::string("accept: ") + std::strerror(e));
            continue;
        }
        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
        if (active_.load() >= opts_.max_connections) {
            auto resp = ws::make_http_error(503, "too many connections");  // PROTOCOL.md 1: with Retry-After (s)
            (void)send_all(fd, resp.insert(resp.find("\r\n") + 2, "Retry-After: 1\r\n"), stopping_);
            // On the accept thread: only a short read of the request that already arrived, so a
            // flood of refused connections cannot hold up accepting.
            drain_and_close(fd, 50, 16 * 1024, nullptr);
            log_.log(LogLevel::Warn, "transport", std::string("rejected connection from ") + ip + ": limit reached");
            continue;
        }
        int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        auto c = std::make_shared<Conn>(stopping_);
        c->fd = fd;
        c->remote = ip;
        ++active_;
        std::lock_guard<std::mutex> lk(mu_);
        for (auto it = workers_.begin(); it != workers_.end();) {  // reap finished connections
            if (it->done->load()) {
                it->thread.join();
                it = workers_.erase(it);
            } else {
                ++it;
            }
        }
        auto done = std::make_shared<std::atomic<bool>>(false);
        workers_.push_back({std::thread([this, c, done] {
                                serve(c);
                                {
                                    std::lock_guard<std::mutex> lk2(c->send_mu);
                                    c->closed = true;  // no more sends from other threads
                                }
                                drain_and_close(c->fd, kDrainMs, kDrainBytes, &stopping_);
                                --active_;
                                *done = true;
                            }),
                            done});
    }
}

void BridgeServer::serve(std::shared_ptr<Conn> c) {
    // 1. HTTP upgrade, bounded in size and time.
    std::string buf;
    char tmp[16384];
    ws::UpgradeRequest up;
    std::size_t consumed = 0;
    std::string err;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(opts_.handshake_timeout_ms);
    for (;;) {
        if (stopping_ || std::chrono::steady_clock::now() > deadline) return;
        pollfd p{c->fd, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        ssize_t n = ::recv(c->fd, tmp, sizeof tmp, 0);
        if (n <= 0) return;
        buf.append(tmp, static_cast<std::size_t>(n));
        auto st = ws::parse_upgrade_request(buf, up, consumed, err);
        if (st == ws::ParseStatus::Invalid) {
            (void)send_all(c->fd, ws::make_http_error(400, err), stopping_);
            return;
        }
        if (st == ws::ParseStatus::Ok) break;
        if (buf.size() > ws::kMaxHandshakeBytes) {
            (void)send_all(c->fd, ws::make_http_error(431, "handshake too large"), stopping_);
            return;
        }
    }
    if (up.path != nova::protocol::kDefaultPath) {
        (void)send_all(c->fd, ws::make_http_error(404, "unknown path"), stopping_);
        return;
    }
    if (up.headers.count("origin")) {  // PROTOCOL.md 1: no browser clients in v1; browsers always send Origin
        (void)send_all(c->fd, ws::make_http_error(403, "Forbidden"), stopping_);
        return;
    }
    if (!send_all(c->fd, ws::make_upgrade_response(up.key), stopping_)) return;

    // 2. Frames.
    ws::Decoder dec(ws::Role::Server, nova::protocol::kMaxMessageBytes);
    const std::uint64_t id = bridge_.open(c);
    // stop() may have run close_all before this session existed: it still gets its 1001.
    if (stopping_) c->close(ws::close_code::GoingAway, "server shutting down");
    if (consumed < buf.size()) dec.feed(buf.data() + consumed, buf.size() - consumed);
    bool done = false;
    int tick_ms = 500;  // shorter while an answer is awaited
    while (!done && !c->closed) {
        ws::Message m;
        auto st = dec.next(m);
        if (st == ws::Decoder::Status::Error) {
            c->close(dec.error_code(), dec.error_reason());
            break;
        }
        if (st == ws::Decoder::Status::Message) {
            switch (m.opcode) {
                case ws::Opcode::Text: bridge_.on_text(id, m.payload); tick_ms = 10; break;
                case ws::Opcode::Ping: c->send_message(ws::Opcode::Pong, m.payload); break;
                case ws::Opcode::Close: c->close(ws::close_code::Normal, ""); done = true; break;
                case ws::Opcode::Binary: c->close(ws::close_code::UnsupportedData, "binary frames not accepted"); done = true; break;
                default: break;
            }
            continue;
        }
        pollfd p{c->fd, POLLIN, 0};
        int pr = ::poll(&p, 1, tick_ms);
        if (stopping_) {
            // stop() may not have reached close_all yet; the client still gets its 1001.
            c->close(ws::close_code::GoingAway, "server shutting down");
            break;
        }
        tick_ms = bridge_.tick(id) ? 10 : 500;  // session expiry, pre-login idle timeout, answers that were not ready
        if (pr <= 0) continue;
        ssize_t n = ::recv(c->fd, tmp, sizeof tmp, 0);
        if (n <= 0) break;
        dec.feed(tmp, static_cast<std::size_t>(n));
    }
    bridge_.on_close(id);
}

}  // namespace nova::hen::bridge
