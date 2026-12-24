// SPDX-License-Identifier: GPL-3.0-or-later
// Wires NOVA services, the Bridge and its transport on top of one Platform.
// Platform-agnostic: host, PS4 and PS5 entry points all use this.
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "nova_hen/bridge/bridge.hpp"
#include "nova_hen/bridge/server.hpp"
#include "nova_hen/services/drive_reads.hpp"
#include "nova_hen/services/recovery.hpp"
#include "nova_hen/services/updates.hpp"

namespace nova::hen {

struct RuntimeOptions {
    std::string data_dir;                // NOVA-owned directory; nothing outside it is written
    std::optional<int> port;             // overrides config (not persisted)
    std::optional<bool> lan_enabled;     // overrides config (not persisted)
    std::optional<Config::Features> features;  // overrides config `features` (host tests; not persisted)
    bool echo_logs = false;
    const IClock* clock = nullptr;       // default: system clock
};

class Runtime {
public:
    static Outcome<std::unique_ptr<Runtime>> create(Platform platform, RuntimeOptions opts);
    ~Runtime();

    Status start_server();  // binds the WebSocket listener
    void stop();            // graceful; marks a clean shutdown

    bridge::Bridge& bridge() { return *bridge_; }
    JobManager& jobs() { return *jobs_; }
    ProfileManager& profiles() { return *profiles_; }
    PluginManager& plugins() { return *plugins_; }
    UpdateStager& updates() { return *updates_; }
    FilesService& files() { return *files_; }
    KlogRelay& klog() { return *klog_; }
    DiagnosticsManager& diagnostics() { return *diagnostics_; }
    EventBus& bus() { return bus_; }
    Logger& log() { return *log_; }
    Platform& platform() { return platform_; }
    ConfigStore& config() { return *config_; }
    std::uint16_t port() const { return server_ ? server_->port() : 0; }
    bridge::BridgeServer* server() { return server_.get(); }
    bool safe_mode() const { return recovery_->safe_mode(); }
    const std::string& data_dir() const { return opts_.data_dir; }

private:
    Runtime(Platform p, RuntimeOptions o) : platform_(std::move(p)), opts_(std::move(o)) {}
    struct Lock {
        int fd = -1;
        ~Lock();
    } lock_;  // on the data directory; first, so that it is released last
    Platform platform_;
    RuntimeOptions opts_;
    const IClock* clock_ = nullptr;
    EventBus bus_;
    std::unique_ptr<Logger> log_;
    std::unique_ptr<ConfigStore> config_;
    std::unique_ptr<RecoveryService> recovery_;
    std::unique_ptr<JobManager> jobs_;
    std::unique_ptr<ProfileManager> profiles_;
    std::unique_ptr<PluginManager> plugins_;
    std::unique_ptr<TelemetryService> telemetry_;
    DriveReads<std::uint64_t> data_dir_reads_{std::chrono::seconds(2)};  // the health check's
    std::unique_ptr<DiagnosticsManager> diagnostics_;
    std::unique_ptr<GameContextService> games_;
    std::unique_ptr<UpdateStager> updates_;
    std::unique_ptr<FilesService> files_;  // before bridge_: the Bridge refers to these three
    std::unique_ptr<KlogRelay> klog_;
    std::unique_ptr<DiskSpaceService> disks_;
    std::unique_ptr<bridge::Bridge> bridge_;
    std::unique_ptr<bridge::BridgeServer> server_;
    std::vector<std::string> config_warnings_;
    bool stopped_ = false;
    bool keep_marker_ = false;  // the server did not start: `.running` may belong to a running copy
};

}  // namespace nova::hen
