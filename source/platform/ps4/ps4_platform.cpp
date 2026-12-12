// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 platform backend. Allowed here: declarations from ps4-payload-sdk public
// headers only. No exploit, kernel access (the SDK's ps4/kernel.h is not used),
// privilege change, DRM/licence bypass or keys. PS4 and PS5 backends are kept
// separate; each claim below stands on its own.
#include "ps4_platform.hpp"

#include <sys/mount.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <cstdio>
#include <vector>

#include "nova_hen/bridge/bridge.hpp"
#include "nova_hen/common/fs.hpp"

namespace nova::hen::ps4 {

namespace {

const char* kNoHeaderApi = "ps4-payload-sdk declares no public API for this";

ProviderSupport unsupported() { return {false, false, {kNoHeaderApi}}; }
ProviderSupport supported(std::vector<std::string> limitations) {
    limitations.push_back("not verified on PS4 hardware");
    return {true, true, std::move(limitations)};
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
        struct statfs s {};
        if (statfs(root_.path.c_str(), &s) != 0) return Outcome<std::uint64_t>::unavailable("statfs failed");
        return Outcome<std::uint64_t>::ok(static_cast<std::uint64_t>(s.f_bavail) * static_cast<std::uint64_t>(s.f_bsize));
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

// The pairing code goes only to the payload's standard output, and only while that is a connected socket:
// the loader's connection to the PC that sent the payload (PROTOCOL.md 4.2; L3: that connection crosses the
// LAN in cleartext). When the loader gave stdout to klog, a console device, a pipe or a file, or the PC has
// closed it, nothing is printed and pairing is refused: klog is commonly readable from the LAN. No on-screen
// notification API is declared in the SDK's public headers.
class Notifier final : public INotifier {
public:
    Status show_pairing_code(const std::string& client, const std::string& code) override {
        if (!is_connected_socket(STDOUT_FILENO))
            return Status::unavailable("standard output is not the loader's connection; send the payload again and keep that connection open");
        if (std::printf("NOVA pairing code for '%s': %s\n", client.c_str(), code.c_str()) < 0 || std::fflush(stdout) != 0)
            return Status::unavailable("stdout not writable");
        return ok_status();
    }
    Outcome<bool> confirm_elevated_scopes(const std::string&, const std::vector<std::string>&) override {
        return Outcome<bool>::ok(false);  // no console approval UI: privileged scopes are never granted
    }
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
    return p;
}

}  // namespace nova::hen::ps4
