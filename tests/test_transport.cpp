// SPDX-License-Identifier: GPL-3.0-or-later
// Real TCP + WebSocket transport on loopback, driven by a raw socket client
// built from the nova-sdk codec (no nova::client needed).
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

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
    bool connect(std::uint16_t port, const std::string& path = "/nova/v1") {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        const std::string key = ws::make_client_key();
        send_raw(ws::make_upgrade_request("127.0.0.1", port, path, key));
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
    RawWs bad;
    CHECK(!bad.connect(server.port(), "/other"));
    CHECK(bad.http.find("404") != std::string::npos);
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
    REQUIRE(a.next().has_value());
    server.stop();
    std::optional<ws::Message> m;
    while ((m = a.next()) && m->opcode != ws::Opcode::Close) {
    }
    REQUIRE(m.has_value());
    CHECK_EQ(m->close_code, 1001);
    CHECK_EQ(env.bridge().connection_count(), 0);
}

TEST(default_bind_is_loopback) {
    Config c;
    CHECK_EQ(c.bind_address(), "127.0.0.1");
    c.bridge.lan_enabled = true;
    CHECK_EQ(c.bind_address(), "0.0.0.0");
}

NHT_MAIN()
