// SPDX-License-Identifier: GPL-3.0-or-later
// Real TCP + WebSocket transport on loopback, driven by a raw socket client
// built from the nova-sdk codec (no nova::client needed).
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include <nova/protocol/websocket.hpp>

#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nlohmann::json;
namespace ws = nova::protocol::ws;
namespace P = nova::protocol;

namespace {
struct RawWs {
    int fd = -1;
    ws::Decoder dec{ws::Role::Client, 1 << 20};
    std::string http;
    ~RawWs() {
        if (fd >= 0) ::close(fd);
    }
    bool connect(std::uint16_t port, const std::string& path = "/nova/v1", const std::string& extra_headers = "") {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        const std::string key = ws::make_client_key();
        std::string rq = ws::make_upgrade_request("127.0.0.1", port, path, key);
        send_raw(rq.insert(rq.size() - 2, extra_headers));  // before the blank line
        std::string buf;
        char tmp[4096];
        for (int i = 0; i < 50; ++i) {
            if (!readable(100)) continue;
            ssize_t n = ::recv(fd, tmp, sizeof tmp, 0);
            if (n <= 0) break;
            buf.append(tmp, static_cast<std::size_t>(n));
            std::size_t consumed = 0;
            std::string err;
            auto st = ws::parse_upgrade_response(buf, key, consumed, err);
            if (st == ws::ParseStatus::Ok) {
                dec.feed(buf.data() + consumed, buf.size() - consumed);
                return true;
            }
            if (st == ws::ParseStatus::Invalid) break;
        }
        http = buf;
        return false;
    }
    bool readable(int ms) {
        pollfd p{fd, POLLIN, 0};
        return ::poll(&p, 1, ms) > 0;
    }
    void send_raw(const std::string& s) { (void)!::send(fd, s.data(), s.size(), MSG_NOSIGNAL); }
    void send_text(const std::string& s) { send_raw(ws::encode_message(ws::Role::Client, ws::Opcode::Text, s)); }
    std::optional<ws::Message> next(int timeout_ms = 2000) {
        char tmp[65536];
        for (int waited = 0; waited < timeout_ms; waited += 50) {
            ws::Message m;
            auto st = dec.next(m);
            if (st == ws::Decoder::Status::Message) return m;
            if (st == ws::Decoder::Status::Error) return std::nullopt;
            if (!readable(50)) continue;
            ssize_t n = ::recv(fd, tmp, sizeof tmp, 0);
            if (n <= 0) return std::nullopt;
            dec.feed(tmp, static_cast<std::size_t>(n));
        }
        return std::nullopt;
    }
};

std::string req(const std::string& id, const std::string& method) {
    P::Request r;
    r.id = id;
    r.method = method;
    return P::encode(r);
}
}  // namespace

TEST(handshake_hello_request_response) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    auto hello = c.next();
    REQUIRE(hello.has_value());
    CHECK_EQ(json::parse(hello->payload)["event"], "hello");
    c.send_text(req("t1", "system.getInfo"));
    auto resp = c.next();
    REQUIRE(resp.has_value());
    auto j = json::parse(resp->payload);
    CHECK_EQ(j["id"], "t1");
    CHECK_EQ(j["result"]["platform"], "host");
    // ping -> pong
    c.send_raw(ws::encode_message(ws::Role::Client, ws::Opcode::Ping, "hi"));
    auto pong = c.next();
    REQUIRE(pong.has_value());
    CHECK(pong->opcode == ws::Opcode::Pong);
    server.stop();
}

TEST(oversized_frame_closes_1009) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    REQUIRE(c.next().has_value());  // hello
    c.send_text(std::string(300 * 1024, 'x'));
    std::optional<ws::Message> m;
    while ((m = c.next()) && m->opcode != ws::Opcode::Close) {
    }
    REQUIRE(m.has_value());
    CHECK_EQ(m->close_code, 1009);
    server.stop();
}

// A client still sending the rest of an oversized frame gets its 1009 and an orderly end, not a reset:
// the bridge shuts down only its send side and drains (bounded) before it closes.
TEST(oversized_frame_sent_in_pieces_gets_1009_without_a_reset) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    REQUIRE(c.next().has_value());  // hello
    const std::string frame = ws::encode_message(ws::Role::Client, ws::Opcode::Text, std::string(600 * 1024, 'x'));
    std::atomic<int> send_errors{0};
    std::thread sender([&] {
        for (std::size_t off = 0; off < frame.size(); off += 16 * 1024) {
            const std::size_t len = std::min<std::size_t>(16 * 1024, frame.size() - off);
            if (::send(c.fd, frame.data() + off, len, MSG_NOSIGNAL) != static_cast<ssize_t>(len)) ++send_errors;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    std::optional<ws::Message> m;
    while ((m = c.next(3000)) && m->opcode != ws::Opcode::Close) {
    }
    sender.join();
    REQUIRE(m.has_value());
    CHECK_EQ(m->close_code, 1009);
    CHECK_EQ(send_errors.load(), 0);  // the rest of the frame was drained, not answered with a reset
    char tmp[4096];
    ssize_t n = 1;
    while (n > 0 && c.readable(2000)) n = ::recv(c.fd, tmp, sizeof tmp, 0);
    CHECK_EQ(n, 0);  // orderly end after the close frame
    const auto t0 = std::chrono::steady_clock::now();
    server.stop();  // the client never closes: the drain is cut short
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(2500));
}

TEST(binary_frame_and_bad_path_are_rejected) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    REQUIRE(c.next().has_value());
    c.send_raw(ws::encode_message(ws::Role::Client, ws::Opcode::Binary, "abc"));
    auto m = c.next();
    REQUIRE(m.has_value());
    CHECK(m->opcode == ws::Opcode::Close);
    CHECK_EQ(m->close_code, 1003);
    RawWs u;  // a text message that is not valid UTF-8: 1007, not answered
    REQUIRE(u.connect(server.port()));
    REQUIRE(u.next().has_value());
    u.send_raw(ws::encode_message(ws::Role::Client, ws::Opcode::Text, "{\"id\":\"\xff\"}"));
    m = u.next();
    REQUIRE(m.has_value());
    CHECK(m->opcode == ws::Opcode::Close);
    CHECK_EQ(m->close_code, 1007);
    RawWs bad;
    CHECK(!bad.connect(server.port(), "/other"));
    CHECK(bad.http.find("404") != std::string::npos);
    RawWs web;  // PROTOCOL.md 1: no browser clients; an upgrade with an Origin header is refused
    CHECK(!web.connect(server.port(), "/nova/v1", "Origin: http://192.0.2.1\r\n"));
    CHECK(web.http.find("403") != std::string::npos);
    server.stop();
}

TEST(connection_limit_and_graceful_shutdown) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 2, 2000});
    REQUIRE(server.start().is_ok());
    RawWs a, b, c;
    REQUIRE(a.connect(server.port()));
    REQUIRE(b.connect(server.port()));
    CHECK(!c.connect(server.port()));
    CHECK(c.http.find("503") != std::string::npos);
    CHECK(c.http.find("Retry-After: 1\r\n") != std::string::npos);  // PROTOCOL.md 1
    REQUIRE(a.next().has_value());
    server.stop();
    std::optional<ws::Message> m;
    while ((m = a.next()) && m->opcode != ws::Opcode::Close) {
    }
    REQUIRE(m.has_value());
    CHECK_EQ(m->close_code, 1001);
    CHECK_EQ(env.bridge().connection_count(), 0);
}

// Over the limit: the 503 and its Retry-After arrive, followed by an orderly end rather than a reset
// (the request is read before the socket is closed).
TEST(refused_connection_gets_503_and_an_orderly_end) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 1, 2000});
    REQUIRE(server.start().is_ok());
    RawWs a;
    REQUIRE(a.connect(server.port()));
    for (int i = 0; i < 5; ++i) {
        RawWs c;
        CHECK(!c.connect(server.port(), "/nova/v1", "X-Pad: " + std::string(4000, 'p') + "\r\n"));
        CHECK(c.http.find("503") != std::string::npos);
        CHECK(c.http.find("Retry-After: 1\r\n") != std::string::npos);  // PROTOCOL.md 1
        char tmp[4096];
        ssize_t n = 1;
        while (n > 0 && c.readable(2000)) n = ::recv(c.fd, tmp, sizeof tmp, 0);
        CHECK_EQ(n, 0);
    }
    server.stop();
}

TEST(transport_ticks_close_an_idle_connection) {
    nht::Env env;  // manual clock: the serve loop's tick sees the advanced time
    REQUIRE(env.rt != nullptr);
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    REQUIRE(c.next().has_value());  // hello
    env.clock.advance(nova::hen::bridge::kPreLoginIdleMs);
    auto m = c.next(3000);
    REQUIRE(m.has_value());
    CHECK(m->opcode == ws::Opcode::Close);
    CHECK_EQ(m->close_code, 1008);
    CHECK_EQ(m->close_reason, "idle");  // PROTOCOL.md 1
    server.stop();
}

// PROTOCOL.md 4.3: auth.login completes before any later request on its connection is checked, so a
// request pipelined right behind a successful login (same TCP write) is checked as signed.
TEST(request_pipelined_behind_login_is_checked_as_signed) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    std::optional<nht::Credentials> cr;
    {
        nht::TestClient pairer(env.bridge());
        cr = pairer.pair(env, "tv");
    }
    REQUIRE(cr.has_value());
    bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    RawWs c;
    REQUIRE(c.connect(server.port()));
    auto hello = c.next();
    REQUIRE(hello.has_value());
    const std::string server_nonce = json::parse(hello->payload)["payload"]["server_nonce"];
    const std::string nonce = P::generate_nonce();
    P::Request login;
    login.id = "l1";
    login.method = "auth.login";
    login.params = {{"device_id", cr->device_id}, {"client_nonce", nonce},
                    {"proof", *P::login_proof(cr->secret, server_nonce, nonce)}};
    P::Request next;
    next.id = "s1";
    next.method = "system.getInfo";
    const auto key = *P::derive_session_key(cr->secret, server_nonce, nonce);
    c.send_raw(ws::encode_message(ws::Role::Client, ws::Opcode::Text, P::encode(login)) +
               ws::encode_message(ws::Role::Client, ws::Opcode::Text, P::sign_request(next, 1, key)));
    json got_login, got_next;
    for (int i = 0; i < 2; ++i) {
        auto m = c.next();
        REQUIRE(m.has_value());
        json j = json::parse(m->payload);
        (j["id"] == "l1" ? got_login : got_next) = j;
    }
    CHECK_EQ(got_login["status"], "success");
    CHECK_EQ(got_next["id"], "s1");
    CHECK_EQ(got_next["status"], "success");
    CHECK(got_next["result"].contains("compatibility"));  // the full, logged-in answer
    server.stop();
}

TEST(default_bind_is_loopback) {
    Config c;
    CHECK_EQ(c.bind_address(), "127.0.0.1");
    c.bridge.lan_enabled = true;
    CHECK_EQ(c.bind_address(), "0.0.0.0");
}

NHT_MAIN()
