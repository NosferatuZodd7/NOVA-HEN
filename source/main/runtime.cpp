// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/runtime.hpp"

#include <unistd.h>

#include <chrono>
#include <thread>

#include "nova_hen/common/compatibility.hpp"
#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

namespace {
const IClock& default_clock() {
    static SystemClock c;
    return c;
}

// Draft 1.2 files on a console stay off until hardware proof: the manifest says how to turn them on.
class FilesOff final : public IFilesProvider {
public:
    ProviderSupport support() const override {
        return {false, false, {"off by default: set features.files to true in the config (draft 1.2, needs hardware test)"}};
    }
    std::vector<FileRoot> roots() const override { return {}; }
    std::vector<std::string> hidden() const override { return {}; }
};

class DiscoveryOff final : public IDiscoveryProvider {
public:
    ProviderSupport support() const override {
        return {false, false, {"off by default: set features.discovery to true in the config (draft 1.2, needs hardware test)"}};
    }
    Outcome<Json> sysctl(const std::string&, bool) const override { return Outcome<Json>::unsupported(); }
};
}  // namespace

Outcome<std::unique_ptr<Runtime>> Runtime::create(Platform platform, RuntimeOptions opts) {
    using R = Outcome<std::unique_ptr<Runtime>>;
    if (opts.data_dir.empty()) return R::unavailable("data directory not set");
    Status dir_ok = make_dirs(opts.data_dir);
    if (!dir_ok) return R::from(dir_ok);
    std::unique_ptr<Runtime> rt(new Runtime(std::move(platform), std::move(opts)));
    Runtime& r = *rt;
    const std::string dir = r.opts_.data_dir;
    // Two copies can both listen (another port or address in the config) and would then overwrite each other's devices.json.
    if (!lock_file(dir + "/.lock", r.lock_.fd)) return R::unavailable("NOVA is already running with this data directory; end it first");
    r.clock_ = r.opts_.clock ? r.opts_.clock : &default_clock();

    Logger::Options lo;
    lo.file_path = dir + "/logs/nova.log";
    lo.echo_stderr = r.opts_.echo_logs;
    r.log_ = std::make_unique<Logger>(lo, *r.clock_);

    // Recovery first: an unclean previous run puts NOVA in safe mode (no plugin autoload).
    r.recovery_ = std::make_unique<RecoveryService>(dir, *r.platform_.recovery, *r.clock_);
    if (r.recovery_->begin_run())
        r.log_->log(LogLevel::Warn, "recovery", "previous run did not shut down cleanly: safe mode");
    else if (r.recovery_->previous_run_ended_by_restart())
        r.log_->log(LogLevel::Info, "recovery", "previous run ended with a restart of the machine");

    r.config_ = std::make_unique<ConfigStore>(dir + "/config.json");
    auto loaded = r.config_->load();
    if (!loaded) {
        r.log_->log(LogLevel::Error, "config", "config unreadable (" + loaded.message() + "); restoring last-good copy");
        Status restored = r.recovery_->restore_last_good("config.json");
        if (restored) loaded = r.config_->load();
        if (!loaded) {
            // Last resort: safe defaults, keeping the broken file for inspection.
            (void)rename_path(dir + "/config.json", dir + "/config.json.broken");
            loaded = r.config_->load();
            if (!loaded) return R::from(loaded);
        }
    }
    r.config_warnings_ = loaded.value().warnings;
    for (auto& w : r.config_warnings_) r.log_->log(LogLevel::Warn, "config", w);
    (void)r.recovery_->save_last_good("config.json");
    const Config cfg = r.config_->get();
    r.log_->set_level(parse_log_level(cfg.logging.level).value_or(LogLevel::Info));

    r.jobs_ = std::make_unique<JobManager>(r.bus_, *r.clock_, dir + "/jobs.json");
    Logger* logp = r.log_.get();
    r.profiles_ = std::make_unique<ProfileManager>(*r.config_, dir + "/profiles", [logp](const Config& c) {
        auto lvl = parse_log_level(c.logging.level);
        if (!lvl) return Status::backend_error("bad log level");
        logp->set_level(*lvl);
        return ok_status();
    });
    (void)r.profiles_->load();
    r.plugins_ = std::make_unique<PluginManager>(*r.platform_.plugins, r.bus_, dir + "/plugins/state.json",
                                                 cfg.plugins.quarantine_after_failures);
    r.bridge_.reset();
    r.diagnostics_ = std::make_unique<DiagnosticsManager>(*r.log_, *r.clock_, dir + "/diagnostics");
    r.games_ = std::make_unique<GameContextService>(*r.platform_.games, *r.platform_.events, r.bus_);
    r.updates_ = std::make_unique<UpdateStager>(dir, *r.platform_.updates, r.bus_);
    Runtime* self = rt.get();
    r.telemetry_ = std::make_unique<TelemetryService>(*r.platform_.telemetry, *r.clock_,
                                                      [self] { return self->bridge_ ? self->bridge_->connection_count() : 0; });
    const CompatibilityReport compat = detect_compatibility(*r.platform_.info, *r.platform_.hen);

    // Health checks.
    auto& diag = *r.diagnostics_;
    diag.add_check([compat] {
        return compat.provider.id == "unknown"
                   ? HealthCheck{"provider", HealthStatus::Degraded, "homebrew environment provider not identified"}
                   : HealthCheck{"provider", HealthStatus::Ok, compat.provider.id + " " + compat.provider.version};
    });
    diag.add_check([self] {
        return self->config_warnings_.empty()
                   ? HealthCheck{"config", HealthStatus::Ok, "valid"}
                   : HealthCheck{"config", HealthStatus::Degraded, std::to_string(self->config_warnings_.size()) + " warning(s); defaults used"};
    });
    diag.add_check([self] {
        int q = 0, f = 0;
        for (auto& p : self->plugins_->list()) {
            q += p.quarantined;
            f += p.last_result == "failed";
        }
        if (q || f)
            return HealthCheck{"plugins", HealthStatus::Degraded,
                               std::to_string(f) + " plugin(s) failed to load, " + std::to_string(q) + " quarantined"};
        return HealthCheck{"plugins", HealthStatus::Ok, "all enabled plugins loaded"};
    });
    diag.add_check([self] {
        return self->recovery_->safe_mode() ? HealthCheck{"recovery", HealthStatus::Degraded, "safe mode after unclean shutdown"}
                                            : HealthCheck{"recovery", HealthStatus::Ok, "clean start"};
    });
    diag.add_check([self] {
        // As for any other drive: a disk that does not answer costs whoever asks 2 s at most.
        const auto ask = self->data_dir_reads_.begin("nova-data", "free", [s = self->platform_.storage] { return s->free_bytes("nova-data"); });
        auto answer = ask.poll();
        for (; !answer; answer = ask.poll()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto& free = *answer;
        if (!free) return HealthCheck{"storage", HealthStatus::Degraded, "free space unknown: " + free.message()};
        return free.value() < (16u << 20) ? HealthCheck{"storage", HealthStatus::Failing, "less than 16 MiB free in data dir"}
                                          : HealthCheck{"storage", HealthStatus::Ok, "data dir has free space"};
    });
    diag.add_check([self] {
        if (!self->server_) return HealthCheck{"listener", HealthStatus::Ok, "no network listener in this process"};
        return self->server_->degraded() ? HealthCheck{"listener", HealthStatus::Degraded, self->server_->degraded_reason()}
                                         : HealthCheck{"listener", HealthStatus::Ok, "listening"};
    });
    diag.add_check([self] {
        return self->bridge_ && !self->bridge_->rng_ok()
                   ? HealthCheck{"rng", HealthStatus::Failing, "no secure random source: pairing and login refused"}
                   : HealthCheck{"rng", HealthStatus::Ok, "secure random source works"};
    });
    diag.add_report_section("compatibility", [compat] { return to_json(compat); });
    diag.add_report_section("plugins", [self] {
        json arr = json::array();
        for (auto& p : self->plugins_->list()) arr.push_back(PluginManager::health_json(p));
        return arr;
    });
    diag.add_report_section("config", [self] { return config_to_json(self->config_->get()); });

    // Draft 1.2: read-only files metadata and the klog relay (null providers: unsupported).
    const Config::Features features = r.opts_.features.value_or(cfg.features);
    const bool console = r.platform_.info->platform_id() != "host";
    if (r.platform_.files && !features.files && console) r.platform_.files = std::make_unique<FilesOff>();
    if (r.platform_.discovery && !features.discovery && console) r.platform_.discovery = std::make_unique<DiscoveryOff>();
    r.files_ = std::make_unique<FilesService>(r.platform_.files, dir, r.bus_);
    r.klog_ = std::make_unique<KlogRelay>(r.platform_.klog.get(), *r.clock_);
    r.disks_ = std::make_unique<DiskSpaceService>(r.platform_.disks, features.disk_space, *r.log_);
    bridge::BridgeDeps deps{*r.clock_,   *r.log_,      r.bus_,       *r.config_, r.platform_, *r.jobs_,
                            *r.profiles_, *r.plugins_, *r.telemetry_, *r.diagnostics_, *r.games_, compat,
                            dir,          r.opts_.lan_enabled.value_or(cfg.bridge.lan_enabled)};
    deps.files = r.files_.get();
    deps.klog = r.klog_.get();
    deps.disks = r.disks_.get();
    deps.notify = features.notify;
    deps.screen_approval = features.screen_approval;
    deps.remote_play = features.remote_play;
    if (features.notify || features.screen_approval || features.files || features.discovery || features.disk_space || features.remote_play)
        r.log_->log(LogLevel::Warn, "config", std::string("draft 1.2 features on (not hardware tested):") + (features.notify ? " notify" : "") +
                                                  (features.screen_approval ? " screen_approval" : "") + (features.files ? " files" : "") +
                                                  (features.discovery ? " discovery" : "") + (features.disk_space ? " disk_space" : "") +
                                                  (features.remote_play ? " remote_play" : ""));
    if (features.remote_play && !features.screen_approval)
        r.log_->log(LogLevel::Warn, "config", "features.remote_play is on and features.screen_approval is off: on a console no app can get PAIR_REMOTE_PLAY");
    r.bridge_ = std::make_unique<bridge::Bridge>(deps);
    Status s = r.bridge_->init();
    if (!s) return R::from(s);
    r.jobs_->start();
    r.files_->start();
    (void)r.plugins_->refresh(cfg.plugins.autoload && !r.recovery_->safe_mode());
    if (r.recovery_->safe_mode())
        r.bus_.publish(BusEvent{"system.warning", {{"title", "Safe mode"}, {"message", "previous run did not shut down cleanly; plugins not loaded"}}});
    r.log_->log(LogLevel::Info, "runtime", "NOVA runtime ready on platform " + compat.platform + " (" + compat.target + ")");
    return R::ok(std::move(rt));
}

Status Runtime::start_server() {
    const Config cfg = config_->get();
    bridge::BridgeServer::Options o;
    const bool lan = opts_.lan_enabled.value_or(cfg.bridge.lan_enabled);
    o.bind_address = lan ? cfg.bridge.lan_bind_address : "127.0.0.1";
    o.port = static_cast<std::uint16_t>(opts_.port.value_or(cfg.bridge.port));
    o.max_connections = cfg.bridge.max_connections;
    server_ = std::make_unique<bridge::BridgeServer>(*bridge_, *log_, o);
    if (lan) log_->log(LogLevel::Warn, "transport", "LAN access enabled: traffic is not encrypted (no TLS in protocol v1)");
    Status s = server_->start();
    keep_marker_ = !s;
    return s;
}

void Runtime::stop() {
    if (stopped_) return;
    stopped_ = true;
    if (server_) server_->stop();
    if (bridge_) {
        bridge_->close_all(1001, "shutting down");
        bridge_->remote_play().stop();
    }
    if (jobs_) jobs_->stop();
    if (files_) files_->stop();
    if (klog_) klog_->stop();
    if (recovery_ && !keep_marker_) recovery_->end_run();
    if (log_) log_->log(LogLevel::Info, "runtime", "stopped cleanly");
}

Runtime::~Runtime() { stop(); }

Runtime::Lock::~Lock() {
    if (fd >= 0) ::close(fd);
}

}  // namespace nova::hen
