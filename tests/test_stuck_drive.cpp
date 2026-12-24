// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 files.* with a drive that stops answering, on the SIMULATED host. The calls NOVA makes on a drive are defined
// again here, for this program only: the chosen one, at the chosen place, does not return until release(), or is slow, or
// fails.
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdarg>
#include <filesystem>
#include <mutex>
#include <thread>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/services/drive_reads.hpp"
#include "nova_hen/services/files.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nht::TestClient;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

std::atomic<bool> g_stuck{false};
std::atomic<int> g_held{0};
std::atomic<int> g_slow_ms{0};  // not 0: the chosen call only takes this long
std::atomic<int> g_names{-1};  // not negative: readdir() gives this many more names, then EIO
std::mutex g_mu;  // guards the two names
std::string g_call, g_path;

void stick(const std::string& call, const std::string& path) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_call = call;
    g_path = path;
    g_stuck = true;
}

bool release() {
    g_stuck = false;
    for (int i = 0; i < 500 && g_held; ++i) std::this_thread::sleep_for(10ms);
    return g_held == 0;
}

void gate(const char* call, const std::string& path) {
    if (!g_stuck) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (call != g_call || path != g_path) return;
        ++g_held;
    }
    if (g_slow_ms) std::this_thread::sleep_for(std::chrono::milliseconds(g_slow_ms));
    while (g_stuck && !g_slow_ms) std::this_thread::sleep_for(1ms);
    --g_held;
}

void gate(const char* call, int fd) {
    if (!g_stuck) return;
    char buf[PATH_MAX];
    const ssize_t n = ::readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), buf, sizeof buf);
    if (n > 0) gate(call, std::string(buf, static_cast<std::size_t>(n)));
}

template <class F>
F* real(F*, const char* name) {
    return reinterpret_cast<F*>(::dlsym(RTLD_NEXT, name));
}

}  // namespace

extern "C" {
int lstat(const char* p, struct stat* st) noexcept {
    static auto* const f = real(&::lstat, "lstat");
    gate("lstat", p);
    return f(p, st);
}
int fstat(int fd, struct stat* st) noexcept {
    static auto* const f = real(&::fstat, "fstat");
    gate("fstat", fd);
    return f(fd, st);
}
char* realpath(const char* p, char* out) noexcept {
    static auto* const f = real(&::realpath, "realpath");
    gate("realpath", p);
    return f(p, out);
}
// What the library calls instead in an optimised build with _FORTIFY_SOURCE, as on Ubuntu.
char* __realpath_chk(const char* p, char* out, std::size_t) noexcept { return realpath(p, out); }
int open(const char* p, int flags, ...) {
    static auto* const f = real(&::open, "open");
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    gate("open", p);
    return f(p, flags, mode);
}
DIR* opendir(const char* p) {
    static auto* const f = real(&::opendir, "opendir");
    gate("opendir", p);
    return f(p);
}
dirent* readdir(DIR* d) {
    static auto* const f = real(&::readdir, "readdir");
    gate("readdir", ::dirfd(d));
    if (g_names == 0) {
        errno = EIO;
        return nullptr;
    }
    if (g_names > 0) --g_names;
    return f(d);
}
int closedir(DIR* d) {
    static auto* const f = real(&::closedir, "closedir");
    gate("closedir", ::dirfd(d));
    return f(d);
}
}

namespace {

struct Provider : IFilesProvider {
    std::vector<FileRoot> r;
    mutable std::atomic<int> checks{0};  // of all roots
    ProviderSupport support() const override { return {true, true, {}}; }
    std::vector<FileRoot> roots() const override { return r; }
    std::vector<std::string> hidden() const override { return {}; }
    std::optional<std::uint64_t> free_bytes(const std::string& path) const override {
        ++checks;
        gate("free_bytes", path);
        return 1000ull << 20;
    }
};

// Two drives, each with dir/one.txt; "usb0" is the one that gets stuck.
struct Drives {
    nht::TempDir d;
    std::string a, b;
    EventBus bus;
    std::atomic<int> changed{0};
    std::shared_ptr<Provider> provider = std::make_shared<Provider>();

    Drives() : a(d.path + "/a"), b(d.path + "/b") {
        for (const auto& drive : {a, b}) {
            (void)make_dirs(drive + "/dir");
            (void)write_file_atomic(drive + "/dir/one.txt", "x");
        }
        provider->r = {{"usb0", a, false}, {"usb1", b, false}};
        bus.subscribe("files.roots_changed", [this](const BusEvent&) { ++changed; });
    }
};

Outcome<json> wait_for(const FilesService::Later& later) {
    for (;; std::this_thread::sleep_for(1ms))
        if (auto a = later()) return *a;
}

bool available(const FilesService& f, int root) { return f.roots()["roots"][static_cast<std::size_t>(root)]["available"]; }

template <class F>
bool soon(F done) {
    for (int i = 0; i < 1000 && !done(); ++i) std::this_thread::sleep_for(5ms);
    return done();
}

}  // namespace

TEST(any_call_on_a_drive_may_never_return) {
    const struct {
        const char* call;
        const char* where;
        bool list_hangs;  // files.list makes the call too, not only the check of the roots
    } cases[] = {
        {"lstat", "", true},     {"realpath", "", true},     {"free_bytes", "", false},         {"lstat", "/dir", true},
        {"realpath", "/dir", true}, {"open", "/dir", true},  {"fstat", "/dir", true},           {"opendir", "/dir", true},
        {"readdir", "/dir", true},  {"closedir", "/dir", true}, {"lstat", "/dir/one.txt", true},
    };
    for (const auto& c : cases) {
        const int failures = nht::failures();
        Drives d;
        FilesService f(d.provider, d.d.path + "/nova", d.bus, 1000ms);
        CHECK(available(f, 0) && available(f, 1));
        const int threads = nht::threads_now();

        stick(c.call, d.a + c.where);
        const auto t0 = std::chrono::steady_clock::now();
        const auto stuck = f.list("usb0", "dir", 0, 50);
        std::vector<FilesService::Later> more;
        if (c.list_hangs)
            for (int i = 0; i < 40; ++i) more.push_back(f.stat("usb0", "dir/" + std::to_string(i)));
        CHECK_EQ(wait_for(f.list("usb1", "dir", 0, 50)).value()["items"].size(), 1u);  // the other drive goes on
        if (c.list_hangs) CHECK(!stuck());
        CHECK(f.probe());
        CHECK(!available(f, 0) && available(f, 1));
        CHECK_EQ(d.changed.load(), 1);
        CHECK(wait_for(stuck).is_ok() != c.list_hangs);
        for (const auto& m : more) CHECK(wait_for(m).code() == OutcomeCode::Unavailable);
        CHECK(std::chrono::steady_clock::now() - t0 < 3s);

        // Later ones are refused at once, later checks tell nothing new, and all of it holds one thread.
        CHECK(wait_for(f.stat("usb0", "")).code() == OutcomeCode::Unavailable);
        CHECK(wait_for(f.stat("usb1", "dir/one.txt")).is_ok());
        CHECK_EQ(g_held.load(), 1);
        CHECK(nht::threads_settle_at(threads + 1));

        CHECK(release());  // the drive answers again
        CHECK(nht::threads_settle_at(threads));
        CHECK(f.probe());
        CHECK(available(f, 0));
        CHECK_EQ(d.changed.load(), 2);
        CHECK(wait_for(f.list("usb0", "dir", 0, 50)).is_ok());
        if (nht::failures() != failures) std::fprintf(stderr, "  case: %s at the drive's \"%s\"\n", c.call, c.where);
    }
}

// More work waits for the drive than fits in the time limit, but it answers: the check goes ahead of that work.
TEST(a_busy_drive_stays_available) {
    Drives d;
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 2000ms);
    g_slow_ms = 700;
    stick("opendir", d.a + "/dir");
    std::vector<FilesService::Later> lists;
    for (std::size_t i = 0; i < 10; ++i) lists.push_back(f.list("usb0", "dir", i, 50));
    CHECK(soon([] { return g_held == 1; }));
    CHECK(!f.probe());  // no news
    CHECK(available(f, 0) && available(f, 1));
    CHECK_EQ(d.changed.load(), 0);

    g_slow_ms = 0;  // now it is stuck, with as much work waiting
    for (std::size_t i = 10; i < 20; ++i) lists.push_back(f.list("usb0", "dir", i, 50));
    CHECK(soon([] { return g_held == 1; }));
    CHECK(f.probe());
    CHECK(!available(f, 0) && available(f, 1));
    CHECK(release());
}

// A drive pulled out while a folder is read: an error, not the names read so far as if they were all.
TEST(a_folder_read_in_part_is_an_error) {
    Drives d;
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 60s);
    for (int names : {0, 1, 3}) {  // 3: all of them, ".", ".." and "one.txt"
        g_names = names;
        const auto cut = wait_for(f.list("usb0", "dir", 0, 50));
        g_names = -1;
        CHECK(cut.code() == OutcomeCode::Unavailable);
    }
    CHECK_EQ(wait_for(f.list("usb0", "dir", 0, 50)).value()["items"].size(), 1u);
}

// The parent of a mount point is looked at too (USB drives on a console).
TEST(the_place_a_drive_is_mounted_at_may_be_stuck) {
    Drives d;
    d.provider->r[0].mount_point = true;
    stick("lstat", d.d.path);
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 1000ms);
    CHECK_EQ(g_held.load(), 1);
    CHECK(!available(f, 0) && available(f, 1));
    CHECK(release());
}

// What waits for a drive that comes back in time gets its answer.
TEST(a_slow_drive_answers_in_order) {
    Drives d;
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 60s);
    stick("lstat", d.a);
    const auto list = f.list("usb0", "dir", 0, 50), same = f.list("usb0", "dir", 0, 50), stat = f.stat("usb0", "dir/one.txt");
    std::this_thread::sleep_for(20ms);
    CHECK(!list() && !same() && !stat());
    CHECK(release());
    CHECK(wait_for(list).is_ok() && wait_for(same).is_ok());
    CHECK_EQ(wait_for(stat).value()["name"], "one.txt");
}

// A drive plugged in while another one is stuck is announced at once, not after the time limit.
TEST(a_stuck_drive_does_not_delay_the_news_of_another) {
    Drives d;
    std::filesystem::rename(d.b, d.b + "-out");
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 60s);
    CHECK(available(f, 0) && !available(f, 1));
    stick("lstat", d.a);
    std::filesystem::rename(d.b + "-out", d.b);
    f.start(1);
    CHECK(soon([&] { return d.changed == 1; }));
    CHECK(available(f, 0) && available(f, 1));  // nothing is known yet about the first
    const auto t0 = std::chrono::steady_clock::now();
    f.stop();  // in the middle of that check
    CHECK(std::chrono::steady_clock::now() - t0 < 5s);
    CHECK_EQ(g_held.load(), 1);
    CHECK(release());
}

TEST(starting_and_stopping_with_a_stuck_drive) {
    Drives d;
    stick("realpath", d.a);
    {
        FilesService f(d.provider, d.d.path + "/nova", d.bus, 1000ms);
        CHECK(!available(f, 0) && available(f, 1));
        CHECK_EQ(d.changed.load(), 0);  // the first state is no news
        f.start(1);
        std::this_thread::sleep_for(50ms);
    }
    d.provider.reset();
    CHECK_EQ(g_held.load(), 1);  // the service is gone, the call is not
    CHECK(release());
}

// Each check that a stuck drive held up would otherwise run at once afterwards, one after the other.
TEST(missed_checks_are_not_made_up) {
    Drives d;
    d.provider->r.pop_back();
    FilesService f(d.provider, d.d.path + "/nova", d.bus, 60s);
    stick("free_bytes", d.a);
    f.start(100);
    CHECK(soon([] { return g_held == 1; }));
    std::this_thread::sleep_for(2s);  // about 20 checks
    const auto t0 = std::chrono::steady_clock::now();
    const int before = d.provider->checks;
    CHECK(release());
    std::this_thread::sleep_for(500ms);
    const int made = d.provider->checks - before;
    CHECK(made >= 1 && made <= (std::chrono::steady_clock::now() - t0) / 100ms + 3);
}

TEST(expired_requests_are_dropped) {
    static std::atomic<bool> started{false}, answers{false};
    static std::atomic<int> late{0};
    const int threads = nht::threads_now();
    DriveReads<int> reads(500ms);
    const auto held = std::make_shared<int>(0);
    const auto read = [held] { return Outcome<int>::ok(++late); };
    (void)reads.begin("usb0", "stuck", [] {
        started = true;
        while (!answers) std::this_thread::sleep_for(1ms);
        return Outcome<int>::ok(0);
    });
    CHECK(soon([] { return started.load(); }));  // on a busy machine its thread may take a while
    for (int i = 0; i < 20; ++i) (void)reads.begin("usb0", std::to_string(i), read);
    std::this_thread::sleep_for(600ms);
    (void)reads.begin("usb0", "one more", [] { return Outcome<int>::ok(++late); });
    CHECK_EQ(held.use_count(), 2);  // `held` and `read`: the drive keeps none of the 20
    std::this_thread::sleep_for(600ms);
    answers = true;
    CHECK(nht::threads_settle_at(threads));
    CHECK_EQ(late.load(), 0);  // the one still kept is not read either
}

// The whole Bridge, with the real limit and two clients.
TEST(the_bridge_with_a_stuck_drive) {
    Config::Features ft;
    ft.files = ft.disk_space = true;
    nht::Env env(nht::fixture_path(), -1, ft);
    REQUIRE(env.rt != nullptr);
    std::chrono::steady_clock::time_point t1;
    {
        TestClient c(env.bridge()), other(env.bridge(), "192.0.2.11");
        for (TestClient* t : {&c, &other}) {
            auto cred = t->pair(env, "desktop", {"READ_SYSTEM", "READ_TELEMETRY", "READ_FILES"});
            REQUIRE(cred.has_value() && TestClient::code_of(t->login(*cred)) == "OK");
        }
        const json where = {{"root", "sim0"}, {"path", "music"}};
        CHECK_EQ(TestClient::code_of(c.call_and_wait("files.list", where)), "OK");
        std::this_thread::sleep_for(50ms);  // that read's thread ends
        const int threads = nht::threads_now();

        stick("readdir", env.files.path + "/sim/music");
        const auto t0 = std::chrono::steady_clock::now();
        c.call("files.list", where);  // r-5
        other.call("files.stat", where);
        CHECK(c.response("r-5").is_null() && other.response("r-4").is_null());
        CHECK_EQ(TestClient::code_of(c.call_and_wait("storage.getSpace", {{"disk", "internal"}})), "OK");
        for (TestClient* t : {&c, &other}) {
            CHECK_EQ(TestClient::code_of(t->call("system.getStatus")), "OK");
            CHECK_EQ(TestClient::code_of(t->call("files.roots")), "OK");
        }
        CHECK(std::chrono::steady_clock::now() - t0 < 1500ms);
        CHECK(nht::threads_settle_at(threads + 1));
        while (env.bridge().tick(c.id) || env.bridge().tick(other.id)) std::this_thread::sleep_for(10ms);
        const auto took = std::chrono::steady_clock::now() - t0;
        CHECK(took >= 1900ms && took < 4s);
        CHECK_EQ(TestClient::code_of(c.response("r-5")), "CAPABILITY_UNAVAILABLE");
        CHECK_EQ(c.response("r-5")["error"]["retryable"], true);
        CHECK_EQ(TestClient::code_of(other.response("r-4")), "CAPABILITY_UNAVAILABLE");

        c.call("files.list", where);
        t1 = std::chrono::steady_clock::now();
        env.rt->stop();
    }
    env.rt.reset();
    CHECK(std::chrono::steady_clock::now() - t1 < 2s);
    CHECK_EQ(g_held.load(), 1);  // NOVA is gone, the call is not
    CHECK(release());
}

NHT_MAIN()
