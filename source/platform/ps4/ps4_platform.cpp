// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 platform backend. Allowed here: declarations from ps4-payload-sdk public
// headers only, plus the approved per-function exception below
// (sceKernelSendNotificationRequest). No exploit, kernel access (the SDK's ps4/kernel.h is not used),
// privilege change, DRM/licence bypass or keys. PS4 and PS5 backends are kept
// separate; each claim below stands on its own.
#include "ps4_platform.hpp"

#include <sys/mount.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>

#include "nova_hen/bridge/bridge.hpp"
#include "nova_hen/common/fs.hpp"
#include "nova_hen/platform/pairing_toast.hpp"
#include "nova_hen/services/disk_space.hpp"

// On-screen toast. Not declared in any ps4-payload-sdk header: declared here exactly as the SDK's
// samples/hello_world/main.c:21-27 does, and approved as a per-function exception
// (docs/COMPATIBILITY_MATRIX.md, "Per-function exceptions"). Exported by the libkernel link stub;
// not a private kernel interface. Needs a hardware test before release.
extern "C" {
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);
}

namespace nova::hen::ps4 {

namespace {

const char* kNoHeaderApi = "ps4-payload-sdk declares no public API for this";

ProviderSupport unsupported() { return {false, false, {kNoHeaderApi}}; }
ProviderSupport supported(std::vector<std::string> limitations) {
    limitations.push_back("not verified on PS4 hardware");
    return {true, true, std::move(limitations)};
}

// The only statfs() call and the only reader of its numbers here; disk_bytes() turns them into bytes.
int read_place(const std::string& place, DiskStat& out) {
    struct statfs s {};
    if (statfs(place.c_str(), &s) != 0) return errno;
    out = {std::string(s.f_mntonname, ::strnlen(s.f_mntonname, sizeof s.f_mntonname)), s.f_bsize, s.f_blocks, s.f_bavail};
    return 0;
}

std::optional<DiskBytes> place_bytes(const std::string& place) {
    DiskStat s;
    return read_place(place, s) == 0 ? disk_bytes(s) : std::nullopt;
}

class Info final : public IPlatformInfo {
public:
    std::string platform_id() const override { return "ps4"; }
    Outcome<std::string> firmware_version() const override { return Outcome<std::string>::unsupported(kNoHeaderApi); }
    Outcome<std::string> model() const override { return Outcome<std::string>::unsupported(kNoHeaderApi); }
    // uname() is an inline wrapper around __xuname, which the PS4 payload libc
    // does not export; read the same values with sysctl(KERN_OSTYPE/OSRELEASE).
    Outcome<std::string> os_release() const override {
        auto read = [](int leaf, std::string& out) {
            int mib[2] = {CTL_KERN, leaf};
            char buf[256] = {};
            size_t len = sizeof buf - 1;
            if (sysctl(mib, 2, buf, &len, nullptr, 0) != 0) return false;
            out.assign(buf);
            return true;
        };
        std::string type, release;
        if (!read(KERN_OSTYPE, type) || !read(KERN_OSRELEASE, release))
            return Outcome<std::string>::backend_error("sysctl(KERN_OSTYPE/KERN_OSRELEASE) failed");
        return Outcome<std::string>::ok(type + " " + release);
    }
};

class Games final : public IGameContextProvider {
public:
    ProviderSupport support() const override { return unsupported(); }
    Outcome<std::optional<GameInfo>> active_game() const override {
        return Outcome<std::optional<GameInfo>>::unsupported(kNoHeaderApi);
    }
    Outcome<std::vector<GameInfo>> library() const override { return Outcome<std::vector<GameInfo>>::unsupported(kNoHeaderApi); }
};

// Read-only: sysctl(KERN_PROC_PROC), the same call as the SDK's "ps" sample.
class Processes final : public IProcessObserver {
public:
    ProviderSupport support() const override { return supported({"pid and command name only, via sysctl(KERN_PROC)"}); }
    Outcome<std::vector<ProcessInfo>> list_processes() const override {
        int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
        size_t size = 0;
        if (sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0) return Outcome<std::vector<ProcessInfo>>::backend_error("sysctl size query failed");
        std::vector<char> buf(size + size / 4);
        size = buf.size();
        if (sysctl(mib, 4, buf.data(), &size, nullptr, 0) != 0) return Outcome<std::vector<ProcessInfo>>::backend_error("sysctl failed");
        std::vector<ProcessInfo> out;
        for (size_t off = 0; off + sizeof(kinfo_proc) <= size;) {
            const auto* kp = reinterpret_cast<const kinfo_proc*>(buf.data() + off);
            if (kp->ki_structsize <= 0) break;
            out.push_back({kp->ki_pid, kp->ki_comm, {}});
            off += static_cast<size_t>(kp->ki_structsize);
        }
        return Outcome<std::vector<ProcessInfo>>::ok(out);
    }
};

class Plugins final : public IPluginProvider {
public:
    ProviderSupport support() const override { return {false, false, {"plugin loading not implemented on PS4 yet"}}; }
    Outcome<std::vector<PluginDescriptor>> discover() const override {
        return Outcome<std::vector<PluginDescriptor>>::unsupported("plugin loading not implemented on PS4 yet");
    }
    Status load(const std::string&) override { return Status::unsupported("plugin loading not implemented on PS4 yet"); }
};

class Storage final : public IStorageProvider {
public:
    explicit Storage(std::string data_dir) : root_{"nova-data", std::move(data_dir), true} {}
    ProviderSupport support() const override { return supported({"NOVA data directory only"}); }
    std::vector<StorageRoot> roots() const override { return {root_}; }
    Outcome<std::uint64_t> free_bytes(const std::string& id) const override {
        if (id != root_.id) return Outcome<std::uint64_t>::denied("root not allow-listed");
        const auto b = place_bytes(root_.path);
        return b ? Outcome<std::uint64_t>::ok(b->free) : Outcome<std::uint64_t>::unavailable("statfs gave no usable numbers");
    }

private:
    StorageRoot root_;
};

class Capture final : public ICaptureProvider {
public:
    ProviderSupport support() const override { return unsupported(); }
    Outcome<std::string> capture_screenshot() override { return Outcome<std::string>::unsupported(kNoHeaderApi); }
};

class Telemetry final : public ITelemetryProvider {
public:
    ProviderSupport support() const override { return unsupported(); }
    Outcome<std::vector<Metric>> sample() const override { return Outcome<std::vector<Metric>>::unsupported(kNoHeaderApi); }
};

class Updates final : public IUpdateProvider {
public:
    ProviderSupport support() const override { return supported({"a staged update becomes active when the payload is started again"}); }
    Outcome<std::string> running_version() const override { return Outcome<std::string>::ok(bridge::kBridgeVersion); }
    Status request_activation() override { return Status::unsupported("restart the payload to activate a staged update"); }
};

class Recovery final : public IRecoveryProvider {
public:
    ProviderSupport support() const override { return {false, false, {"NOVA's own run marker is used instead"}}; }
    Outcome<bool> previous_shutdown_clean() const override { return Outcome<bool>::unsupported(kNoHeaderApi); }
};

class Hen final : public IHenProvider {
public:
    Outcome<HenInfo> info() const override {
        return Outcome<HenInfo>::ok({"nova", "NOVA Runtime (PS4 payload)", bridge::kBridgeVersion, {"bridge"}, false});
    }
};

class Events final : public IEventSource {
public:
    std::vector<std::string> supported_events() const override { return {}; }
    void set_sink(Sink) override {}
};

// Draft 1.2 (nova-sdk PROTOCOL.md §10.1), not released, needs a hardware test. Read-only metadata of USB
// drives only: the maintainer chose /mnt/usb0..7, each available only while a drive is mounted there
// (services/files.cpp probes it at start and every 5 s). NOVA's data directory and the kernel trees are
// always hidden; the activators' folders below are hidden too. Uses only POSIX calls the SDK headers
// declare (lstat, realpath, open with O_NOFOLLOW, opendir/readdir, dirfd); the link checks they resolve.
class Files final : public IFilesProvider {
public:
    ProviderSupport support() const override {
        return supported({"draft 1.2: not released, needs hardware test", "off unless features.files is true in the config", "USB drives only (/mnt/usb0..7)", "metadata only, no file bytes"});
    }
    std::vector<FileRoot> roots() const override {
        std::vector<FileRoot> r;
        for (int i = 0; i < 8; ++i) r.push_back({"usb" + std::to_string(i), "/mnt/usb" + std::to_string(i), true});
        return r;
    }
    std::vector<std::string> hidden() const override { return {"/data/GoldHEN", "/user/data/GoldHEN", "/data/etaHEN", "/user/data/etaHEN"}; }
    std::optional<std::uint64_t> free_bytes(const std::string& path) const override {
        const auto b = place_bytes(path);
        return b ? std::optional<std::uint64_t>(b->free) : std::nullopt;
    }
};

// Draft 1.2 (nova-sdk PROTOCOL.md §10.6), not released, needs a hardware test. statfs() of the fixed places of
// services/disk_space.cpp (from community projects, not from the SDK): nothing is opened or listed. Off unless
// features.disk_space.
class Disks final : public IDisksProvider {
public:
    ProviderSupport support() const override {
        return supported({"draft 1.2: not released, needs hardware test", "off unless features.disk_space is true in the config",
                          "free and total bytes of the internal disk, the external one and USB drives"});
    }
    int stat_place(const std::string& place, DiskStat& out) const override { return read_place(place, out); }
};

// Draft 1.2 (nova-sdk PROTOCOL.md §10.5), not released, needs a hardware test. Reads the fixed sysctl list of
// discovery.probe by MIB (the same call os_release() uses), never writes one. Off unless features.discovery.
class Discovery final : public IDiscoveryProvider {
public:
    ProviderSupport support() const override {
        return supported({"draft 1.2: not released, needs hardware test", "off unless features.discovery is true in the config",
                          "sysctl values only; firmware, temperatures and the running title come from providers this build lacks"});
    }
    Outcome<Json> sysctl(const std::string& name, bool integer) const override {
        static const struct {
            const char* name;
            int mib[2];
        } kMibs[] = {{"kern.ostype", {CTL_KERN, KERN_OSTYPE}}, {"kern.osrelease", {CTL_KERN, KERN_OSRELEASE}},
                     {"kern.osreldate", {CTL_KERN, KERN_OSRELDATE}}, {"kern.version", {CTL_KERN, KERN_VERSION}},
                     {"hw.model", {CTL_HW, HW_MODEL}}, {"hw.machine", {CTL_HW, HW_MACHINE}},
                     {"hw.ncpu", {CTL_HW, HW_NCPU}}, {"hw.physmem", {CTL_HW, HW_PHYSMEM}},
                     {"hw.pagesize", {CTL_HW, HW_PAGESIZE}}};
        for (const auto& m : kMibs) {
            if (name != m.name) continue;
            int mib[2] = {m.mib[0], m.mib[1]};
            if (integer) {
                std::int64_t v = 0;
                size_t len = sizeof v;
                if (::sysctl(mib, 2, &v, &len, nullptr, 0) != 0) return Outcome<Json>::not_found("no such sysctl");
                if (len == sizeof(std::int32_t)) {
                    std::int32_t v32 = 0;
                    std::memcpy(&v32, &v, sizeof v32);
                    return Outcome<Json>::ok(Json(v32));
                }
                return len == sizeof v ? Outcome<Json>::ok(Json(v)) : Outcome<Json>::unavailable("unexpected sysctl size");
            }
            char buf[1100] = {};  // the probe withholds values over 1024 code points anyway
            size_t len = sizeof buf - 1;
            if (::sysctl(mib, 2, buf, &len, nullptr, 0) != 0) return Outcome<Json>::not_found("no such sysctl (or over 1099 bytes)");
            return Outcome<Json>::ok(Json(std::string(buf, ::strnlen(buf, len))));
        }
        return Outcome<Json>::not_found("not in the discovery list");
    }
};

// Draft 1.2 (PROTOCOL.md §10.2), not released, needs a hardware test. The activator's own klog service on
// 127.0.0.1:3232, relayed as a TCP client (services/klog_relay.cpp); NOVA never opens the kernel log device.
// READ_KERNEL_LOG is privileged and this backend approves no privileged scope, so on PS4 the relay never
// starts today; the manifest still says what would be used.
class Klog final : public IKlogProvider {
public:
    ProviderSupport support() const override {
        return supported({"draft 1.2: not released, needs hardware test", "relays the activator's klog service on 127.0.0.1:3232; unavailable when it is off",
                          "READ_KERNEL_LOG is privileged: never granted on a console today"});
    }
    std::uint16_t service_port() const override { return 3232; }
};

// The pairing code goes to the payload's standard output, and only while that is a connected socket:
// the loader's connection to the PC that sent the payload (PROTOCOL.md 4.2; L3: that connection crosses the
// LAN in cleartext). When the loader gave stdout to klog, a console device, a pipe or a file, or the PC has
// closed it, nothing is printed and the code goes to the screen only: klog is commonly readable from the LAN.
// Once printed, the code is also shown as an on-screen toast (CAPABILITY_FEASIBILITY.md §4.8), off the
// Bridge thread and only while the pairing is pending; its outcome (the call's status, or why it was skipped) is logged.
class Notifier final : public INotifier {
public:
    Status show_pairing_code(const std::string& client, const std::string& code) override {
        if (!is_connected_socket(STDOUT_FILENO))
            return Status::unavailable("standard output is not the loader's connection; send the payload again and keep that connection open");
        if (std::printf("NOVA pairing code for '%s': %s\n", client.c_str(), code.c_str()) < 0 || std::fflush(stdout) != 0)
            return Status::unavailable("stdout not writable");
        if (peer_closed_after_write(STDOUT_FILENO)) return Status::unavailable("the loader's connection is closed");
        return ok_status();
    }
    Outcome<bool> confirm_elevated_scopes(const std::string&, const std::vector<std::string>&) override {
        return Outcome<bool>::ok(false);  // no console approval UI: privileged scopes are never granted
    }
    void toast_pairing_code(const std::string& client, const std::string& code, std::function<bool()> still_pending,
                            std::function<void(const std::string&)> report) override {
        toast_.post("NOVA pairing code: " + code + " (for '" + client + "')", std::move(still_pending), std::move(report));
    }
    // Draft 1.2. An on-screen code uses the pairing toast's slot.
    bool has_screen() const override { return true; }
    Outcome<int> show_notice(const std::string& text) override { return notice_.show(text); }
    bool show_code_on_screen(const std::string& client, const std::string& code, const std::vector<std::string>& scopes,
                             std::function<bool()> still_pending, std::function<void(const std::string&)> report,
                             std::function<void(bool)> done) override {
        std::string asked;
        for (const auto& s : scopes) asked += (asked.empty() ? "; approves " : ", ") + s;
        return toast_.post("NOVA pairing code: " + code + " (for '" + client + "'" + asked + ")", std::move(still_pending),
                           std::move(report), std::move(done));
    }

private:
    static int send(const std::string& text) {
        notify_request_t req{};
        std::strncpy(req.message, text.c_str(), sizeof req.message - 1);
        return sceKernelSendNotificationRequest(0, &req, sizeof req, 0);  // logged; 0 is no proof the toast showed
    }
    PairingToast toast_{send};
    PairingToast notice_{send};  // its own slot: a notice whose call hangs never holds back a pairing code
};

}  // namespace

Platform make_platform(const std::string& data_dir) {
    Platform p;
    p.info = std::make_unique<Info>();
    p.games = std::make_unique<Games>();
    p.processes = std::make_unique<Processes>();
    p.plugins = std::make_unique<Plugins>();
    p.storage = std::make_unique<Storage>(data_dir);
    p.capture = std::make_unique<Capture>();
    p.telemetry = std::make_unique<Telemetry>();
    p.updates = std::make_unique<Updates>();
    p.recovery = std::make_unique<Recovery>();
    p.hen = std::make_unique<Hen>();
    p.events = std::make_unique<Events>();
    p.notifier = std::make_unique<Notifier>();
    p.files = std::make_unique<Files>();
    p.klog = std::make_unique<Klog>();
    p.discovery = std::make_unique<Discovery>();
    p.disks = std::make_shared<Disks>();
    return p;
}

}  // namespace nova::hen::ps4
