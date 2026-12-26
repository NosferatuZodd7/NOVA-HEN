// SPDX-License-Identifier: GPL-3.0-or-later
// SIMULATED platform. Each provider answers from its fixture section:
// {"supported": false} -> Unsupported, {"available": false} -> Unavailable,
// {"error": "..."} -> BackendError. Nothing here is console behaviour.
#include "nova_hen/platform/host_platform.hpp"

#include <filesystem>
#include <mutex>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/pairing_toast.hpp"

using nlohmann::json;

namespace nova::hen::host {

namespace {

const char* kBuiltinFixture = R"({
  "fixture_version": 1,
  "platform": {"firmware": "simulated", "model": "host-simulator", "os_release": "host"},
  "hen": {"id": "host-sim", "name": "Simulated homebrew environment", "version": "0.0.0", "features": []},
  "games": {"supported": true, "active": null, "library": []},
  "processes": {"supported": false},
  "plugins": {"supported": true, "items": []},
  "storage": {"supported": true, "roots": [{"id": "nova-data", "path": "${DATA_DIR}", "writable": true}]},
  "capture": {"supported": false},
  "telemetry": {"supported": true, "metrics": []},
  "updates": {"supported": true, "running_version": "0.1.0", "activation": "unsupported"},
  "recovery": {"supported": true, "previous_shutdown_clean": true},
  "events": []
})";

struct Section {
    json j;
    ProviderSupport support() const {
        ProviderSupport s;
        s.supported = j.value("supported", false);
        s.available = s.supported && j.value("available", true) && !j.contains("error");
        s.limitations.push_back("simulated (host fixture)");
        if (j.contains("limitations") && j["limitations"].is_array())
            for (auto& l : j["limitations"])
                if (l.is_string()) s.limitations.push_back(l);
        return s;
    }
    // Shared gate: Unsupported / Unavailable / BackendError before any data is returned.
    template <class T>
    std::optional<Outcome<T>> gate() const {
        if (!j.value("supported", false)) return Outcome<T>::unsupported();
        if (j.contains("error")) return Outcome<T>::backend_error(j["error"].is_string() ? j["error"].get<std::string>() : "simulated error");
        if (!j.value("available", true)) return Outcome<T>::unavailable("simulated: not available");
        return std::nullopt;
    }
};

GameInfo game_from(const json& g) {
    return {g.value("title_id", ""), g.value("name", ""), g.value("started_at_ms", std::int64_t{0})};
}

class HostInfo final : public IPlatformInfo {
public:
    explicit HostInfo(json j) : j_(std::move(j)) {}
    std::string platform_id() const override { return "host"; }
    Outcome<std::string> firmware_version() const override { return field("firmware"); }
    Outcome<std::string> model() const override { return field("model"); }
    Outcome<std::string> os_release() const override { return field("os_release"); }

private:
    Outcome<std::string> field(const char* k) const {
        if (!j_.contains(k) || !j_[k].is_string()) return Outcome<std::string>::unsupported();
        return Outcome<std::string>::ok(j_[k].get<std::string>());
    }
    json j_;
};

class HostGames final : public IGameContextProvider {
public:
    explicit HostGames(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::optional<GameInfo>> active_game() const override {
        if (auto g = s_.gate<std::optional<GameInfo>>()) return *g;
        const json& a = s_.j.value("active", json());
        return Outcome<std::optional<GameInfo>>::ok(a.is_object() ? std::optional<GameInfo>(game_from(a)) : std::nullopt);
    }
    Outcome<std::vector<GameInfo>> library() const override {
        if (auto g = s_.gate<std::vector<GameInfo>>()) return *g;
        std::vector<GameInfo> out;
        for (auto& e : s_.j.value("library", json::array())) out.push_back(game_from(e));
        return Outcome<std::vector<GameInfo>>::ok(out);
    }

private:
    Section s_;
};

class HostProcesses final : public IProcessObserver {
public:
    explicit HostProcesses(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::vector<ProcessInfo>> list_processes() const override {
        if (auto g = s_.gate<std::vector<ProcessInfo>>()) return *g;
        std::vector<ProcessInfo> out;
        for (auto& e : s_.j.value("items", json::array()))
            out.push_back({e.value("pid", std::int64_t{0}), e.value("name", ""), e.value("title_id", "")});
        return Outcome<std::vector<ProcessInfo>>::ok(out);
    }

private:
    Section s_;
};

class HostPlugins final : public IPluginProvider {
public:
    explicit HostPlugins(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::vector<PluginDescriptor>> discover() const override {
        if (auto g = s_.gate<std::vector<PluginDescriptor>>()) return *g;
        std::vector<PluginDescriptor> out;
        for (auto& e : s_.j.value("items", json::array()))
            out.push_back({e.value("id", ""), e.value("name", ""), e.value("version", ""), e.value("api_version", "1")});
        return Outcome<std::vector<PluginDescriptor>>::ok(out);
    }
    Status load(const std::string& id) override {
        if (auto g = s_.gate<Unit>()) return *g;
        for (auto& e : s_.j.value("items", json::array()))
            if (e.value("id", "") == id)
                return e.value("load", "ok") == "ok" ? ok_status()
                                                     : Status::backend_error("simulated load failure: " + e.value("load", ""));
        return Status::unavailable("unknown plugin");
    }

private:
    Section s_;
};

class HostStorage final : public IStorageProvider {
public:
    HostStorage(json j, const std::string& data_dir) : s_{std::move(j)} {
        for (auto& r : s_.j.value("roots", json::array())) {
            std::string path = r.value("path", "");
            auto pos = path.find("${DATA_DIR}");
            if (pos != std::string::npos) path.replace(pos, 11, data_dir);
            if (!path.empty() && path.front() == '/') roots_.push_back({r.value("id", ""), path, r.value("writable", false)});
        }
    }
    ProviderSupport support() const override { return s_.support(); }
    std::vector<StorageRoot> roots() const override { return s_.support().supported ? roots_ : std::vector<StorageRoot>{}; }
    Outcome<std::uint64_t> free_bytes(const std::string& root_id) const override {
        if (auto g = s_.gate<std::uint64_t>()) return *g;
        for (auto& r : roots_)
            if (r.id == root_id) {
                std::error_code ec;
                auto sp = std::filesystem::space(r.path, ec);
                if (ec) return Outcome<std::uint64_t>::unavailable(ec.message());
                return Outcome<std::uint64_t>::ok(sp.available);
            }
        return Outcome<std::uint64_t>::denied("root not allow-listed");
    }

private:
    Section s_;
    std::vector<StorageRoot> roots_;
};

class HostCapture final : public ICaptureProvider {
public:
    explicit HostCapture(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::string> capture_screenshot() override {
        if (auto g = s_.gate<std::string>()) return *g;
        return Outcome<std::string>::unsupported("host simulator has no screen to capture");
    }

private:
    Section s_;
};

class HostTelemetry final : public ITelemetryProvider {
public:
    HostTelemetry(json j, const SystemClock& clock) : s_{std::move(j)}, clock_(clock) {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::vector<Metric>> sample() const override {
        if (auto g = s_.gate<std::vector<Metric>>()) return *g;
        std::vector<Metric> out;
        for (auto& e : s_.j.value("metrics", json::array())) {
            Metric m;
            m.id = e.value("id", "");
            m.unit = e.value("unit", "");
            m.ts_ms = clock_.wall_ms();
            std::string q = e.value("quality", "estimated");
            // A fixture value is never a measurement of real hardware.
            m.quality = q == "unavailable" ? MetricQuality::Unavailable : MetricQuality::Estimated;
            if (m.quality != MetricQuality::Unavailable && e.contains("value") && e["value"].is_number()) m.value = e["value"].get<double>();
            m.source = "host-fixture";
            out.push_back(m);
        }
        return Outcome<std::vector<Metric>>::ok(out);
    }

private:
    Section s_;
    const SystemClock& clock_;
};

class HostUpdates final : public IUpdateProvider {
public:
    explicit HostUpdates(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<std::string> running_version() const override {
        if (auto g = s_.gate<std::string>()) return *g;
        return Outcome<std::string>::ok(s_.j.value("running_version", "0.0.0"));
    }
    Status request_activation() override {
        if (auto g = s_.gate<Unit>()) return *g;
        const std::string a = s_.j.value("activation", "unsupported");
        if (a == "ok") return ok_status();
        if (a == "unavailable") return Status::unavailable("simulated: restart not possible now");
        return Status::unsupported("host simulator cannot restart NOVA");
    }

private:
    Section s_;
};

class HostRecovery final : public IRecoveryProvider {
public:
    explicit HostRecovery(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<bool> previous_shutdown_clean() const override {
        if (auto g = s_.gate<bool>()) return *g;
        return Outcome<bool>::ok(s_.j.value("previous_shutdown_clean", true));
    }

private:
    Section s_;
};

// Draft 1.2. "${FILES_DIR}" in a root path is the simulated tree; "populate": true creates its sample content;
// a root's "free_bytes" is its simulated free space.
class HostFiles final : public IFilesProvider {
public:
    HostFiles(json j, const std::string& files_dir) : s_{std::move(j)} {
        auto sub = [&](std::string p) {
            auto pos = p.find("${FILES_DIR}");
            if (pos != std::string::npos) p.replace(pos, 12, files_dir);
            return p;
        };
        for (auto& r : s_.j.value("roots", json::array())) {
            roots_.push_back({r.value("id", ""), sub(r.value("path", "")), r.value("mount_point", false)});
            if (r.contains("free_bytes") && r["free_bytes"].is_number_unsigned())
                free_.emplace_back(roots_.back().path, r["free_bytes"].get<std::uint64_t>());
        }
        for (auto& h : s_.j.value("hidden", json::array()))
            if (h.is_string()) hidden_.push_back(sub(h));
        if (s_.j.value("populate", false)) populate(files_dir);
    }
    ProviderSupport support() const override { return s_.support(); }
    std::vector<FileRoot> roots() const override { return roots_; }
    std::vector<std::string> hidden() const override { return hidden_; }
    // Simulated: the root's fixture "free_bytes" (the host disk's own free space would make tests flaky).
    std::optional<std::uint64_t> free_bytes(const std::string& path) const override {
        std::error_code ec;
        for (auto& [root, bytes] : free_)
            if (std::filesystem::equivalent(root, path, ec)) return bytes;
        return std::nullopt;
    }

private:
    static void populate(const std::string& d) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::create_directories(d + "/music", ec);
        fs::create_directories(d + "/private", ec);
        for (const char* f : {"music/one.flac", "music/two.flac", "music/three.flac", "readme.txt", "private/secret.txt"})
            if (!fs::exists(d + "/" + f)) (void)write_file_atomic(d + "/" + f, std::string("simulated\n"));
        fs::create_symlink("/", d + "/escape-link", ec);  // must never be followed
        fs::create_directory_symlink("music", d + "/inside-link", ec);
    }
    Section s_;
    std::vector<FileRoot> roots_;
    std::vector<std::pair<std::string, std::uint64_t>> free_;
    std::vector<std::string> hidden_;
};

// Draft 1.2: the port of a simulated klog service on 127.0.0.1 (a test server, or nothing listening).
class HostKlog final : public IKlogProvider {
public:
    HostKlog(json j, int port_override) : s_{std::move(j)} {
        port_ = static_cast<std::uint16_t>(port_override >= 0 ? port_override : s_.j.value("port", 0));
    }
    ProviderSupport support() const override { return s_.support(); }
    std::uint16_t service_port() const override { return port_; }

private:
    Section s_;
    std::uint16_t port_ = 0;
};

// Draft 1.2: simulated raw sysctl values for discovery.probe ("sysctl": {name: value}; "unavailable": [names]).
class HostDiscovery final : public IDiscoveryProvider {
public:
    explicit HostDiscovery(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    Outcome<Json> sysctl(const std::string& name, bool integer) const override {
        if (auto g = s_.gate<Json>()) return *g;
        for (auto& u : s_.j.value("unavailable", json::array()))
            if (u == name) return Outcome<Json>::unavailable("simulated: sysctl failed");
        const json values = s_.j.value("sysctl", json::object());
        auto v = values.find(name);
        if (v == values.end() || (integer ? !v->is_number_integer() : !v->is_string())) return Outcome<Json>::not_found("no such sysctl");
        return Outcome<Json>::ok(*v);
    }

private:
    Section s_;
};

// Draft 1.2: simulated statfs() answers ("places": {PATH: {"block_size", "blocks", "available_blocks"}}). A place that
// is not listed answers as a console does with no disk there: for the file system of a parent directory.
class HostDisks final : public IDisksProvider {
public:
    explicit HostDisks(json j) : s_{std::move(j)} {}
    ProviderSupport support() const override { return s_.support(); }
    int stat_place(const std::string& place, DiskStat& out) const override {
        const json places = s_.j.value("places", json::object());
        auto it = places.find(place);
        if (it == places.end()) {
            out = {"/", 4096, 1000, 500};
            return 0;
        }
        if (it->contains("errno")) return it->at("errno").get<int>();
        out = {place, it->at("block_size").get<std::uint64_t>(), it->at("blocks").get<std::uint64_t>(),
               it->at("available_blocks").get<std::int64_t>()};
        return 0;
    }

private:
    Section s_;
};

// Draft 1.2: simulated users and registration ("users": [{"user_id", "name", "account_id": number, 0 for none, left out
// when the console does not say, "foreground"}]; "register": {"pin", "registered", "refuses": the status of a console
// that gives no PIN}, left out on a console without it).
class HostRemotePlay final : public IRemotePlayProvider {
public:
    explicit HostRemotePlay(json j) : s_{std::move(j)}, r_{s_.j.value("register", json::object())} {}
    void load() override {}
    ProviderSupport users_support() const override { return s_.support(); }
    ProviderSupport register_support() const override {
        ProviderSupport u = s_.support(), r = r_.support();
        if (!r.supported) return r;
        return {u.supported, u.available && r.available, u.limitations};
    }
    int users(std::vector<ConsoleUser>& out) override {
        for (const auto& u : s_.j.value("users", json::array())) {
            ConsoleUser c;
            c.id = u.value("user_id", 0);
            c.name = u.value("name", "");
            c.foreground = u.value("foreground", false);
            if (u.contains("account_id")) c.account_id = u["account_id"].get<std::uint64_t>();
            out.push_back(std::move(c));
        }
        return 0;
    }
    int make_pin(std::uint32_t& pin) override {
        pin = r_.j.value("pin", 0u);
        return static_cast<int>(r_.j.value("refuses", 0u));
    }
    int device_registered(std::optional<bool>& out, std::string&) override {
        if (const auto it = r_.j.find("registered"); it != r_.j.end() && it->is_boolean()) out = it->get<bool>();
        return 0;
    }
    int invalidate_pin() override { return 0; }

private:
    Section s_, r_;
};

class HostHen final : public IHenProvider {
public:
    explicit HostHen(json j) : j_(std::move(j)) {}
    Outcome<HenInfo> info() const override {
        if (!j_.is_object()) return Outcome<HenInfo>::unsupported();
        HenInfo h{j_.value("id", "host-sim"), j_.value("name", "Simulated"), j_.value("version", "0.0.0"), {}, true};
        for (auto& f : j_.value("features", json::array()))
            if (f.is_string()) h.features.push_back(f);
        return Outcome<HenInfo>::ok(h);
    }

private:
    json j_;
};

class HostEvents final : public IEventSource {
public:
    explicit HostEvents(json j) {
        for (auto& e : j)
            if (e.is_string()) names_.push_back(e);
    }
    std::vector<std::string> supported_events() const override { return names_; }
    void set_sink(Sink sink) override {
        std::lock_guard<std::mutex> lk(mu_);
        sink_ = std::move(sink);
    }
    void emit(const PlatformEvent& ev) {
        Sink s;
        {
            std::lock_guard<std::mutex> lk(mu_);
            s = sink_;
        }
        if (s) s(ev);
    }

private:
    std::vector<std::string> names_;
    std::mutex mu_;
    Sink sink_;
};

class HostNotifier final : public INotifier {
public:
    explicit HostNotifier(const HostOptions& o)
        : show_(o.on_pairing_code), toast_(o.on_pairing_toast), approve_(o.approve_elevated), screen_(o.on_screen),
          notice_(o.notice_call ? o.notice_call : [s = o.on_screen](const std::string& text) { return s(text), 0; }),
          code_(o.code_call), code_call_(o.code_call) {}
    Status show_pairing_code(const std::string& client, const std::string& code) override {
        if (!show_) return Status::unavailable("no pairing display configured");
        return show_(client, code) ? ok_status() : Status::unavailable("the simulated output is closed");
    }
    Outcome<bool> confirm_elevated_scopes(const std::string& client, const std::vector<std::string>& scopes) override {
        if (!approve_) return Outcome<bool>::ok(false);  // no console UI: deny
        return Outcome<bool>::ok(approve_(client, scopes));
    }
    void toast_pairing_code(const std::string& client, const std::string& code, std::function<bool()> still_pending,
                            std::function<void(const std::string&)> report) override {
        if (!toast_) return INotifier::toast_pairing_code(client, code, std::move(still_pending), std::move(report));
        toast_(client, code, std::move(still_pending), std::move(report));
    }
    bool has_screen() const override { return static_cast<bool>(screen_); }
    Outcome<int> show_notice(const std::string& text) override { return screen_ ? notice_.show(text) : INotifier::show_notice(text); }
    bool show_code_on_screen(const std::string& client, const std::string& code, const std::vector<std::string>& scopes,
                             std::function<bool()> still_pending, std::function<void(const std::string&)> report,
                             std::function<void(bool)> done) override {
        if (!screen_) return INotifier::show_code_on_screen(client, code, scopes, std::move(still_pending), std::move(report), std::move(done));
        std::string line;
        for (const auto& s : scopes) line += (line.empty() ? "approve " : ", ") + s;
        line += (line.empty() ? "for '" : " for '") + client + "': PAIRING CODE " + code;
        if (code_call_) return code_.post(line, std::move(still_pending), std::move(report), std::move(done));
        if (still_pending()) screen_(line);
        report("shown on the simulated screen");
        done(true);
        return true;
    }

private:
    std::function<bool(const std::string&, const std::string&)> show_;
    std::function<void(const std::string&, const std::string&, std::function<bool()>, std::function<void(const std::string&)>)> toast_;
    std::function<bool(const std::string&, const std::vector<std::string>&)> approve_;
    std::function<void(const std::string&)> screen_;
    PairingToast notice_, code_;  // as on a console
    std::function<int(const std::string&)> code_call_;
};

const SystemClock& system_clock() {
    static SystemClock c;
    return c;
}

}  // namespace

Outcome<Platform> make_host_platform(const HostOptions& opts) {
    json f;
    if (opts.fixture_path.empty()) {
        f = json::parse(kBuiltinFixture);
    } else {
        auto text = read_file(opts.fixture_path);
        if (!text) return Outcome<Platform>::unavailable("fixture: " + text.message());
        f = json::parse(text.value(), nullptr, false);
        if (f.is_discarded() || !f.is_object()) return Outcome<Platform>::backend_error("fixture is not a JSON object");
        if (f.value("fixture_version", 0) != 1) return Outcome<Platform>::backend_error("unsupported fixture_version");
    }
    auto sect = [&](const char* k) { return f.contains(k) && f[k].is_object() ? f[k] : json{{"supported", false}}; };
    Platform p;
    p.info = std::make_unique<HostInfo>(sect("platform"));
    p.games = std::make_unique<HostGames>(sect("games"));
    p.processes = std::make_unique<HostProcesses>(sect("processes"));
    p.plugins = std::make_unique<HostPlugins>(sect("plugins"));
    p.storage = std::make_unique<HostStorage>(sect("storage"), opts.data_dir);
    p.capture = std::make_unique<HostCapture>(sect("capture"));
    p.telemetry = std::make_unique<HostTelemetry>(sect("telemetry"), system_clock());
    p.updates = std::make_unique<HostUpdates>(sect("updates"));
    p.recovery = std::make_unique<HostRecovery>(sect("recovery"));
    p.hen = std::make_unique<HostHen>(f.value("hen", json()));
    p.events = std::make_unique<HostEvents>(f.value("events", json::array()));
    p.notifier = std::make_unique<HostNotifier>(opts);
    if (f.contains("files"))
        p.files = std::make_unique<HostFiles>(sect("files"), opts.files_dir.empty() ? opts.data_dir + "-sim-files" : opts.files_dir);
    if (f.contains("klog")) p.klog = std::make_unique<HostKlog>(sect("klog"), opts.klog_port);
    if (f.contains("disks")) p.disks = std::make_shared<HostDisks>(sect("disks"));
    if (f.contains("remote_play")) p.remote_play = std::make_shared<HostRemotePlay>(sect("remote_play"));
    if (f.contains("discovery")) p.discovery = std::make_unique<HostDiscovery>(sect("discovery"));
    return Outcome<Platform>::ok(std::move(p));
}

void host_emit_event(IEventSource& source, const PlatformEvent& ev) {
    if (auto* h = dynamic_cast<HostEvents*>(&source)) h->emit(ev);
}

}  // namespace nova::hen::host
