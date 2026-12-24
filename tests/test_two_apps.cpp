// SPDX-License-Identifier: GPL-3.0-or-later
// Two apps on one NOVA: two real nova-sdk clients, a PC app and a TV app, against the real nova-bridge-host in a
// process of its own, which can so be stopped, started again and replaced by another build.
// Exits 77 (ctest SKIP) when nova-sdk did not provide nova::client.
#include <cstdio>

#ifndef NOVA_HEN_HAVE_SDK_CLIENT
int main() {
    std::puts("SKIP: nova-sdk nova::client target not available; two-apps test not built");
    return 77;
}
#else

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <set>
#include <thread>

#include <nova/client.hpp>

#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace std::chrono_literals;
using nova::protocol::Scope;

namespace {

template <typename Pred>
bool wait_until(Pred p, std::chrono::milliseconds timeout = 10s) {
    for (auto end = std::chrono::steady_clock::now() + timeout; std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(5ms))
        if (p()) return true;
    return p();
}

// A running nova-bridge-host and what it printed.
class Nova {
public:
    Nova(const char* program, const std::string& data, std::vector<std::string> args, int port = 0) {
        args.insert(args.begin(), {program, "--data-dir", data + "/data", "--port", std::to_string(port)});
        int p[2];
        if (::pipe(p) != 0) return;
        pid_ = ::fork();
        if (pid_ == 0) {
            std::vector<char*> argv;
            for (auto& a : args) argv.push_back(a.data());
            argv.push_back(nullptr);
            ::dup2(p[1], STDOUT_FILENO);
            for (int fd = 3; fd < 1024; ++fd) ::close(fd);  // the clients' sockets are not NOVA's to hold open
            ::execv(program, argv.data());
            ::_exit(127);
        }
        ::close(p[1]);
        out_ = p[0];
        const std::string line = wait_line("listening on port ");
        if (!line.empty()) port_ = std::stoi(line.substr(line.find("on port ") + 8));
    }
    ~Nova() { stop(); }
    // The exit status of a clean end (SIGTERM).
    int stop() {
        if (pid_ <= 0) return -1;
        ::kill(pid_, SIGTERM);
        int status = 0;
        ::waitpid(pid_, &status, 0);
        ::close(out_);
        pid_ = 0;
        return status;
    }
    // The next line that has `part`; empty after 5 s.
    std::string wait_line(const std::string& part, std::chrono::milliseconds timeout = 5s) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            for (std::size_t nl; (nl = text_.find('\n')) != std::string::npos;) {
                const std::string line = text_.substr(0, nl);
                text_.erase(0, nl + 1);
                if (line.find(part) != std::string::npos) return line;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
            pollfd p{out_, POLLIN, 0};
            if (left <= 0 || ::poll(&p, 1, static_cast<int>(left)) <= 0) return "";
            char buf[512];
            const ssize_t n = ::read(out_, buf, sizeof buf);
            if (n <= 0) return "";
            text_.append(buf, static_cast<std::size_t>(n));
        }
    }
    int port() const { return port_; }

private:
    pid_t pid_ = 0;
    int out_ = -1, port_ = 0;
    std::string text_;
};

struct App {
    std::string name;
    nova::ClientKind kind;
    nova::DeviceCredentials credentials{};
    std::unique_ptr<nova::Client> client{};

    bool connect(const Nova& nova) {
        nova::ConnectionOptions o;
        o.endpoint.port = static_cast<std::uint16_t>(nova.port());
        o.client_name = name;
        o.client_kind = kind;
        o.request_timeout = 5s;
        o.reconnect.initial_delay = 50ms;
        o.reconnect.max_delay = 200ms;
        if (!credentials.device_id.empty()) o.credentials = credentials;
        client = std::make_unique<nova::Client>();
        return client->connect(o).ok();
    }
    nova::Future<nova::PairingTicket> begin() {
        return client->pair_begin(name, kind, nova::protocol::default_scopes(kind).unite({Scope::NotifyConsole}));
    }
    // With the code where the answer says it is, as a person would.
    bool complete(Nova& nova, const nova::PairingTicket& ticket) {
        const std::string line = nova.wait_line(ticket.code_shown_on == "screen" ? "SIMULATED SCREEN: for '" + name + "': PAIRING CODE "
                                                                                 : "PAIRING CODE for '" + name + "': ");
        if (line.size() < 6) return false;
        auto paired = client->pair_complete(ticket, line.substr(line.size() - 6)).get();
        if (!paired.ok()) return false;
        credentials = paired->credentials;
        return client->login(credentials).get().ok() && connect(nova);  // from now on as an app that was paired before
    }
    bool pair(Nova& nova) {
        if (!connect(nova)) return false;
        auto ticket = begin().get();
        return ticket.ok() && complete(nova, *ticket);
    }
    bool works() const {
        auto free = client->storage().get_space("internal").get();
        return client->system().get_status().get().ok() && free.ok() && free->free_bytes.has_value();
    }
    bool logged_in() const { return client->state() == nova::ConnectionState::Authenticated; }
};
App pc() { return {"OrbisLink", nova::ClientKind::Desktop}; }
App tv() { return {"OrbisLink TV", nova::ClientKind::Tv}; }

const std::vector<std::string> kFeatures = {"--fixtures", nht::fixture_path(), "--notify", "--disk-space"};
std::vector<std::string> closed_output() {
    auto a = kFeatures;
    a.push_back("--output-closed");
    return a;
}

// Asks for the status without a pause for as long as it lives, below the 20 requests/s limit.
class Busy {
public:
    explicit Busy(App& app) : t_([this, &app] {
        while (!end_) {
            ++(app.client->system().get_status().get().ok() ? ok_ : failed_);
            std::this_thread::sleep_for(70ms);
        }
    }) {}
    ~Busy() { finish(); }
    // More requests from here on went well, and none failed at any time.
    bool goes_on() {
        const int from = ok_;
        return wait_until([&] { return ok_ >= from + 5; }) && failed_ == 0;
    }
    void finish() {
        end_ = true;
        if (t_.joinable()) t_.join();
    }

private:
    std::atomic<bool> end_{false};
    std::atomic<int> ok_{0}, failed_{0};
    std::thread t_;
};

// This process's sockets to NOVA: those of the clients.
std::set<int> sockets_to(int port) {
    std::set<int> out;
    for (int fd = 0; fd < 1024; ++fd) {
        sockaddr_in a{};
        socklen_t len = sizeof a;
        if (::getpeername(fd, reinterpret_cast<sockaddr*>(&a), &len) == 0 && a.sin_family == AF_INET && ntohs(a.sin_port) == port) out.insert(fd);
    }
    return out;
}
}  // namespace

TEST(two_apps_use_one_nova_and_one_leaves) {
    nht::TempDir dir;
    Nova nova(NOVA_BRIDGE_HOST, dir.path, kFeatures);
    REQUIRE(nova.port() != 0);
    App a = pc(), b = tv();
    REQUIRE(a.pair(nova));
    const auto first = sockets_to(nova.port());
    REQUIRE(b.pair(nova));
    CHECK(a.credentials.device_id != b.credentials.device_id);

    // Both at the same time: state, free space, and a notice each, under its own name.
    CHECK(a.works() && b.works());
    CHECK(a.client->call("console.notify", {{"text", "Transfer done"}}).get().ok());
    CHECK_EQ(nova.wait_line("SIMULATED SCREEN: "), "SIMULATED SCREEN: NOVA (OrbisLink): Transfer done");
    CHECK(b.client->call("console.notify", {{"text", "Ready"}}).get().ok());
    CHECK_EQ(nova.wait_line("SIMULATED SCREEN: "), "SIMULATED SCREEN: NOVA (OrbisLink TV): Ready");

    Busy busy(a);
    CHECK(busy.goes_on());
    b.client->disconnect();  // leaves as it should
    CHECK(busy.goes_on());
    REQUIRE(b.connect(nova) && b.works());
    int cut = 0;
    for (int fd : sockets_to(nova.port()))
        if (!first.count(fd)) cut += ::shutdown(fd, SHUT_RDWR) == 0;  // no close frame: the network is gone
    CHECK_EQ(cut, 1);
    CHECK(wait_until([&] { return !b.logged_in(); }));
    CHECK(busy.goes_on());
    CHECK(wait_until([&] { return b.logged_in(); }));  // back by itself
    CHECK(b.works() && busy.goes_on());
}

TEST(forgetting_one_app_leaves_the_other) {
    nht::TempDir dir;
    Nova nova(NOVA_BRIDGE_HOST, dir.path, closed_output());
    REQUIRE(nova.port() != 0);
    App a = pc(), b = tv();
    REQUIRE(a.pair(nova) && b.pair(nova));
    Busy busy(a);
    CHECK(b.client->devices().revoke(b.credentials.device_id).get().ok());
    CHECK(wait_until([&] { return !b.logged_in(); }));
    CHECK(busy.goes_on());
    busy.finish();
    CHECK(!b.connect(nova));  // its credentials are gone
    CHECK(a.logged_in() && a.works());
}

TEST(two_apps_that_pair_at_the_same_moment) {
    for (const auto& args : {kFeatures, closed_output()}) {
        nht::TempDir dir;
        Nova nova(NOVA_BRIDGE_HOST, dir.path, args);
        REQUIRE(nova.port() != 0);
        App a = pc(), b = tv();
        REQUIRE(a.connect(nova) && b.connect(nova));
        auto fa = a.begin(), fb = b.begin();
        auto ta = fa.get(), tb = fb.get();
        REQUIRE(ta.ok() != tb.ok());
        const auto& refused = ta.ok() ? tb : ta;
        CHECK(refused.code() == nova::ErrorCode::Conflict);
        const auto wait = refused.error().details.value("retry_after_ms", 0);
        CHECK(wait > 0 && wait <= 120'000);
        App &won = ta.ok() ? a : b, &lost = ta.ok() ? b : a;
        CHECK(won.complete(nova, ta.ok() ? *ta : *tb));
        CHECK(lost.pair(nova));
        CHECK(a.works() && b.works());
    }
}

// The second app pairs with a NOVA whose loader connection is closed; then NOVA starts again with the same data, first
// the same build and then another one. No app ever needs a code again.
TEST(both_apps_stay_paired_when_nova_starts_again_or_is_replaced) {
    nht::TempDir dir;
    auto nova = std::make_unique<Nova>(NOVA_BRIDGE_HOST, dir.path, kFeatures);
    REQUIRE(nova->port() != 0);
    const int port = nova->port();
    App a = pc(), b = tv();
    REQUIRE(a.pair(*nova));
    CHECK_EQ(nova->stop(), 0);
    nova = std::make_unique<Nova>(NOVA_BRIDGE_HOST, dir.path, closed_output(), port);
    REQUIRE(nova->port() == port);
    REQUIRE(b.pair(*nova));
    CHECK(wait_until([&] { return a.logged_in(); }) && a.works());
    const std::string release = a.client->hello()->bridge_release;

    for (const char* program : {NOVA_BRIDGE_HOST, NOVA_BRIDGE_HOST_NEXT}) {
        a.client->disconnect();
        CHECK_EQ(nova->stop(), 0);
        CHECK(wait_until([&] { return !b.logged_in(); }));
        nova = std::make_unique<Nova>(program, dir.path, kFeatures, port);
        REQUIRE(nova->port() == port);
        CHECK(a.connect(*nova) && a.works());
        CHECK(wait_until([&] { return b.logged_in(); }) && b.works());  // by itself, with its own credentials
        CHECK_EQ(b.client->hello()->bridge_release == release, program == std::string(NOVA_BRIDGE_HOST));
        CHECK_EQ(nova->wait_line("PAIRING CODE", 50ms), "");
    }
}

NHT_MAIN()
#endif
