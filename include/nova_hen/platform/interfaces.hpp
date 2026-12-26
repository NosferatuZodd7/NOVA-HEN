// SPDX-License-Identifier: GPL-3.0-or-later
// Provider interfaces. Shared core code depends only on these; no Orbis/Prospero
// headers may appear here or in anything under source/common, services or bridge.
// Every call returns a typed Outcome; a provider that cannot do something says
// Unsupported (never implemented) or Unavailable (implemented, not usable now).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

using Json = nlohmann::json;

// What a provider declares about itself. The CapabilityRegistry is built only
// from these declarations, never from the platform name.
struct ProviderSupport {
    bool supported = false;
    bool available = false;
    std::vector<std::string> limitations;
};

struct GameInfo {
    std::string title_id;
    std::string name;
    std::int64_t started_at_ms = 0;  // wall clock; 0 when unknown
};

struct ProcessInfo {  // read-only metadata
    std::int64_t pid = 0;
    std::string name;
    std::string title_id;
};

struct PluginDescriptor {
    std::string id;
    std::string name;
    std::string version;
    std::string api_version;
};

enum class MetricQuality { Measured, Estimated, Unavailable };
inline const char* to_string(MetricQuality q) {
    return q == MetricQuality::Measured ? "measured" : q == MetricQuality::Estimated ? "estimated" : "unavailable";
}

struct Metric {
    std::string id;
    std::optional<double> value;  // empty when quality is Unavailable
    std::string unit;
    std::int64_t ts_ms = 0;
    MetricQuality quality = MetricQuality::Unavailable;
    std::string source;
};

struct StorageRoot {
    std::string id;    // e.g. "nova-data", "usb0"
    std::string path;  // absolute; only these roots are reachable
    bool writable = false;
};

// Draft 1.2 (nova-sdk PROTOCOL.md §10.1): a read-only files root the maintainer chose for a platform.
// NOVA probes it, keeps every request inside it and never follows a symbolic link (services/files.hpp).
struct FileRoot {
    std::string id;            // e.g. "usb0"
    std::string path;          // absolute
    bool mount_point = false;  // available only while a file system is mounted there (USB drives)
};

struct HenInfo {  // the already-authorized homebrew environment NOVA runs on
    std::string id;
    std::string name;
    std::string version;
    std::vector<std::string> features;
    bool simulated = false;
};

struct PlatformEvent {
    std::string name;  // protocol event name, e.g. "game.started"
    Json payload = Json::object();
};

class IPlatformInfo {
public:
    virtual ~IPlatformInfo() = default;
    virtual std::string platform_id() const = 0;  // "ps4" | "ps5" | "host"
    virtual Outcome<std::string> firmware_version() const = 0;
    virtual Outcome<std::string> model() const = 0;
    virtual Outcome<std::string> os_release() const = 0;
};

class IGameContextProvider {
public:
    virtual ~IGameContextProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::optional<GameInfo>> active_game() const = 0;
    virtual Outcome<std::vector<GameInfo>> library() const = 0;
};

class IProcessObserver {
public:
    virtual ~IProcessObserver() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::vector<ProcessInfo>> list_processes() const = 0;
};

class IPluginProvider {
public:
    virtual ~IPluginProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::vector<PluginDescriptor>> discover() const = 0;
    // Load result only. NOVA does not claim in-process isolation of plugins.
    virtual Status load(const std::string& plugin_id) = 0;
};

class IStorageProvider {
public:
    virtual ~IStorageProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual std::vector<StorageRoot> roots() const = 0;
    // May never return, as IDisksProvider::stat_place.
    virtual Outcome<std::uint64_t> free_bytes(const std::string& root_id) const = 0;
};

class ICaptureProvider {
public:
    virtual ~ICaptureProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::string> capture_screenshot() = 0;  // returns stored file name
};

class ITelemetryProvider {
public:
    virtual ~ITelemetryProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::vector<Metric>> sample() const = 0;
};

class IUpdateProvider {
public:
    virtual ~IUpdateProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<std::string> running_version() const = 0;
    // Ask the platform to restart NOVA so a staged update becomes active.
    virtual Status request_activation() = 0;
};

class IRecoveryProvider {
public:
    virtual ~IRecoveryProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<bool> previous_shutdown_clean() const = 0;
};

class IHenProvider {
public:
    virtual ~IHenProvider() = default;
    virtual Outcome<HenInfo> info() const = 0;
};

class IEventSource {
public:
    virtual ~IEventSource() = default;
    using Sink = std::function<void(const PlatformEvent&)>;
    virtual std::vector<std::string> supported_events() const = 0;
    virtual void set_sink(Sink sink) = 0;
};

// Draft 1.2: which roots exist on this platform, and what is never shown through any of them. NOVA itself
// always hides its data directory and the kernel trees (/dev, /proc, /sys, /kern).
class IFilesProvider {
public:
    virtual ~IFilesProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual std::vector<FileRoot> roots() const = 0;
    virtual std::vector<std::string> hidden() const = 0;  // absolute paths, e.g. the activators' folders
    // Free bytes of the file system holding `path` (an available root's real path); empty when unknown. As
    // IDisksProvider::stat_place: may never return, runs off the Bridge's threads and may outlive the Bridge.
    virtual std::optional<std::uint64_t> free_bytes(const std::string& path) const {
        (void)path;
        return std::nullopt;
    }
};

// Draft 1.2 (PROTOCOL.md §10.2): the activator's own klog service on 127.0.0.1, which NOVA relays as a TCP
// client. NOVA never opens the kernel log device itself.
class IKlogProvider {
public:
    virtual ~IKlogProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual std::uint16_t service_port() const = 0;  // 0: no service to relay
};

// Draft 1.2 (PROTOCOL.md §10.5): read-only sysctl values for discovery.probe. Only the names of
// nova::protocol::kDiscoveryKeys ("sysctl." + name) are asked for; NotFound when this console has no such
// key. Values are raw here: the Bridge redacts them before they leave.
class IDiscoveryProvider {
public:
    virtual ~IDiscoveryProvider() = default;
    virtual ProviderSupport support() const = 0;
    virtual Outcome<Json> sysctl(const std::string& name, bool integer) const = 0;
};

// Draft 1.2 (PROTOCOL.md §10.6): what one statfs() call says about a place. The Bridge decides from it whether the
// disk is there (services/disk_space.hpp).
struct DiskStat {
    std::string mounted_on;  // f_mntonname: where the file system that answered is mounted
    std::uint64_t block_size = 0, blocks = 0;
    std::int64_t available_blocks = 0;  // without the system's reserve; negative when it is in use
};

class IDisksProvider {
public:
    virtual ~IDisksProvider() = default;
    virtual ProviderSupport support() const = 0;
    // 0, or the errno of the failed call. May never return, when a drive does not answer: runs off the Bridge's
    // threads, at most once at a time per place, and may outlive the Bridge.
    virtual int stat_place(const std::string& place, DiskStat& out) const = 0;
};

// Draft 1.2 (PROTOCOL.md §10.8): a user signed in on the console now. The account id and the name are the user's: in
// no log, event or error.
struct ConsoleUser {
    std::int32_t id = 0;
    std::string name;                        // raw; empty when the console did not give it
    std::optional<std::uint64_t> account_id;  // 0: the user has none; empty: the console did not say
    bool foreground = false;
};

// Every call may never return, runs off the Bridge's threads, one at a time, and may outlive the Bridge. Those that
// give an int give the console's own status: 0, or its error code.
class IRemotePlayProvider {
public:
    virtual ~IRemotePlayProvider() = default;
    virtual void load() = 0;  // finds the console's functions; before every other call
    virtual ProviderSupport users_support() const = 0;
    virtual ProviderSupport register_support() const = 0;
    virtual int users(std::vector<ConsoleUser>& out) = 0;
    // The console takes the registration of a new device with this PIN until invalidate_pin(). Tells the console first to
    // forget one it may still hold, of a NOVA that was killed for example.
    virtual int make_pin(std::uint32_t& pin) = 0;
    // Whether a device was registered (empty: the console gave no answer that is known). Only once the client's
    // handshake has ended: asked earlier, the console refuses the handshake. `codes`: the console's own, for the log.
    virtual int device_registered(std::optional<bool>& out, std::string& codes) = 0;
    virtual int invalidate_pin() = 0;
};

// Console UI used by pairing. Elevated scopes need an explicit console approval.
class INotifier {
public:
    virtual ~INotifier() = default;
    // On the local output channel. An error means that nobody reads it there, though part may have been written.
    virtual Status show_pairing_code(const std::string& client_name, const std::string& code) = 0;
    // Optional on-screen toast of a code show_pairing_code already delivered. Must return at once (no
    // blocking on the caller's thread), never log the code, and show it only while `still_pending()`.
    // `report` gets one outcome line without the code or client name, possibly from another thread.
    virtual void toast_pairing_code(const std::string& /*client_name*/, const std::string& /*code*/,
                                    std::function<bool()> /*still_pending*/,
                                    std::function<void(const std::string& outcome)> report) {
        report("not supported on this platform");
    }
    virtual Outcome<bool> confirm_elevated_scopes(const std::string& client_name,
                                                  const std::vector<std::string>& scopes) = 0;
    // Draft 1.2 (nova-sdk PROTOCOL.md §10.3, §10.4, §10.7).
    virtual bool has_screen() const { return false; }
    // A console.notify text, already prefixed and cleaned (nova::protocol::notice_text): the console call's status
    // (negative: an error), with the outcomes of PairingToast::show. Must return within a few seconds, and never
    // hold back a pairing code: its slot is its own.
    virtual Outcome<int> show_notice(const std::string& /*text*/) { return Outcome<int>::unsupported("no screen on this platform"); }
    // The code and the client on the screen only (never on the output channel), and only while `still_pending()`,
    // with the privileged scopes that entering it approves (none: they are not mentioned). Never logs the code. Must
    // return at once; false when nothing was started (no screen, or a toast still in flight). `report` as for
    // toast_pairing_code, `done` as for PairingToast::post.
    virtual bool show_code_on_screen(const std::string& /*client_name*/, const std::string& /*code*/,
                                     const std::vector<std::string>& /*scopes*/, std::function<bool()> /*still_pending*/,
                                     std::function<void(const std::string& outcome)> report, std::function<void(bool shown)> /*done*/) {
        report("not supported on this platform");
        return false;
    }
};

struct Platform {
    std::unique_ptr<IPlatformInfo> info;
    std::unique_ptr<IGameContextProvider> games;
    std::unique_ptr<IProcessObserver> processes;
    std::unique_ptr<IPluginProvider> plugins;
    std::shared_ptr<IStorageProvider> storage;  // shared with a read in progress
    std::unique_ptr<ICaptureProvider> capture;
    std::unique_ptr<ITelemetryProvider> telemetry;
    std::unique_ptr<IUpdateProvider> updates;
    std::unique_ptr<IRecoveryProvider> recovery;
    std::unique_ptr<IHenProvider> hen;
    std::unique_ptr<IEventSource> events;
    std::unique_ptr<INotifier> notifier;
    std::shared_ptr<IFilesProvider> files;  // null: files.read unsupported; shared with a read in progress
    std::unique_ptr<IKlogProvider> klog;    // null: klog.read unsupported
    std::unique_ptr<IDiscoveryProvider> discovery;  // null: discovery.probe unsupported
    std::shared_ptr<IDisksProvider> disks;          // null: storage.space unsupported; shared with a read in progress
    std::shared_ptr<IRemotePlayProvider> remote_play;  // null: remoteplay.* unsupported; shared with a call in progress
};

}  // namespace nova::hen
