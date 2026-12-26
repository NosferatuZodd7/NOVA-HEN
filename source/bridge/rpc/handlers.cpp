// SPDX-License-Identifier: GPL-3.0-or-later
// Business handlers for every non-auth method of PROTOCOL.md §6. Scope and
// capability gating already happened in Bridge::on_text.
#include <nova/protocol/methods.hpp>
#include <nova/protocol/version.hpp>

#include "nova_hen/bridge/bridge.hpp"

using nlohmann::json;
namespace P = nova::protocol;

namespace nova::hen::bridge {

namespace {

json job_result(Outcome<Job> j) { return job_to_json(unwrap(std::move(j))); }

// §7: jobs are global, their `result` is not.
json job_for(const Job& j, ScopeSet scopes) {
    json out = job_to_json(j);
    if (!may_see_job_result(j.kind, scopes)) out.erase("result");
    return out;
}

}  // namespace

void register_handlers(Bridge& b) {
    auto& d = b.d_;
    auto& rpc = b.rpc_;

    // ---- jobs backing job-returning methods
    d.jobs.register_kind("plugins.setEnabled", [&d](JobContext& ctx) -> Outcome<json> {
        ctx.progress(0.5, "persist");
        Status s = d.plugins.set_enabled(ctx.params().value("id", ""), ctx.params().value("enabled", false));
        if (!s) return Outcome<json>::from(s);
        return Outcome<json>::ok({{"id", ctx.params()["id"]}, {"enabled", ctx.params()["enabled"]}, {"effective", "next_load"}});
    }, /*recoverable=*/true);
    d.jobs.register_kind("diagnostics.report", [&d](JobContext& ctx) { return d.diagnostics.write_report(ctx); });

    // ---- auth.devices (ADMIN_OPERATIONS)
    rpc.add("auth.devices.list", [&b](RpcContext&, const Params&) {
        json arr = json::array();
        for (const auto& dev : b.auth_.devices())
            if (!dev.revoked)  // Appendix B: revoked devices are not listed
                arr.push_back({{"device_id", dev.device_id},
                               {"client_name", dev.client_name},
                               {"client_kind", std::string(P::to_string(dev.kind))},
                               {"granted_scopes", dev.scopes.to_strings()},
                               {"paired_at", iso8601(dev.created_ms)},
                               {"last_seen_at", iso8601(dev.last_seen_ms)}});
        return json{{"devices", arr}};
    });
    rpc.add("auth.devices.revoke", [&b](RpcContext& ctx, const Params& p) {
        std::string id = p.str("device_id", 64);
        if (!b.auth_.revoke(id, false)) throw RpcError(ErrorCode::NotFound, "no such device");
        ctx.after_send = [&b, id] { b.close_device(id); };  // answer first, then close (also the caller's own)
        return json{{"revoked", id}};
    });

    // ---- system
    rpc.add("system.getInfo", [&d](RpcContext& ctx, const Params&) {
        json out = {{"bridge_version", kBridgeVersion},
                    {"bridge_release", kBridgeRelease},
                    {"protocol_version", std::string(P::kProtocolVersion)},
                    {"platform", d.platform.info->platform_id()}};
        if (!ctx.authenticated) return out;  // reduced pre-login answer
        auto fw = d.platform.info->firmware_version();
        if (fw) out["firmware"] = fw.value();
        out["provider"] = {{"id", d.compat.provider.id}, {"name", d.compat.provider.name}, {"version", d.compat.provider.version}};
        out["compatibility"] = to_json(d.compat);
        return out;
    });
    rpc.add("system.getStatus", [&b, &d](RpcContext&, const Params&) {
        return json{{"uptime_ms", d.clock.mono_ms() - b.started_mono_},
                    {"connections", b.connection_count()},
                    {"lan_enabled", d.lan_enabled}};
    });
    rpc.add("system.getCapabilities", [&b](RpcContext& ctx, const Params&) {
        return json{{"capabilities", b.caps_.manifest(ctx.scopes)}};
    });
    rpc.add("system.getHealth", [&d](RpcContext&, const Params&) { return d.diagnostics.health(); });

    // ---- games
    rpc.add("games.getActive", [&d](RpcContext&, const Params&) { return unwrap(d.games.active()); });
    rpc.add("games.getLibrary", [&d](RpcContext&, const Params& p) {
        auto cursor = p.opt_str("cursor", 32);
        return unwrap(d.games.library(cursor.value_or(""), p.limit()));
    });

    // ---- sessions (Bridge client sessions, metadata only)
    rpc.add("sessions.list", [&b](RpcContext&, const Params&) { return json{{"sessions", b.sessions_json(0)}}; });
    rpc.add("sessions.getActive", [&b](RpcContext& ctx, const Params&) {
        json arr = b.sessions_json(ctx.conn_id);
        if (arr.empty()) throw RpcError(ErrorCode::NotFound, "session gone");
        return arr[0];
    });

    // ---- plugins
    auto plugin_json = [](const PluginRecord& r) {
        json j = PluginManager::to_json(r);
        j["loaded"] = r.last_result == "loaded";
        return j;
    };
    rpc.add("plugins.list", [&d, plugin_json](RpcContext&, const Params&) {
        json arr = json::array();
        for (const auto& r : d.plugins.list()) arr.push_back(plugin_json(r));
        return json{{"plugins", arr}};
    });
    rpc.add("plugins.getInfo", [&d, plugin_json](RpcContext&, const Params& p) {
        auto r = d.plugins.get(p.str("id", 128));
        if (!r) throw RpcError(ErrorCode::NotFound, r.message());
        return plugin_json(r.value());
    });
    rpc.add("plugins.getHealth", [&d](RpcContext&, const Params& p) {
        auto r = d.plugins.get(p.str("id", 128));
        if (!r) throw RpcError(ErrorCode::NotFound, r.message());
        json h = PluginManager::health_json(r.value());
        const std::string st = h["status"];
        return json{{"status", st == "ok" ? "ok" : st == "failing" ? "degraded" : "failing"},
                    {"checks", {{{"id", "plugin.load"}, {"status", st == "ok" ? "ok" : "failing"}, {"message", h["last_result"]}}}},
                    {"plugin", h}};
    });
    rpc.add("plugins.setEnabled", [&d](RpcContext& ctx, const Params& p) {
        std::string id = p.str("id", 128);
        bool enabled = p.boolean("enabled");
        if (!d.plugins.get(id)) throw RpcError(ErrorCode::NotFound, "no plugin " + id);
        return job_result(d.jobs.submit("plugins.setEnabled", {{"id", id}, {"enabled", enabled}},
                                        ctx.request->idempotency_key.value_or("")));
    });

    // ---- telemetry
    rpc.add("telemetry.getMetrics", [&d](RpcContext&, const Params&) {
        json arr = json::array();
        for (const auto& m : d.telemetry.metrics()) arr.push_back(TelemetryService::to_json(m));
        return json{{"metrics", arr}};
    });

    // ---- profiles
    auto profile_json = [&d](const Profile& pr) {
        return json{{"id", pr.id}, {"name", pr.name}, {"description", pr.description},
                    {"settings", pr.settings}, {"active", pr.id == d.profiles.active()}};
    };
    rpc.add("profiles.list", [&d, profile_json](RpcContext&, const Params&) {
        json arr = json::array();
        for (const auto& pr : d.profiles.list()) arr.push_back(profile_json(pr));
        return json{{"profiles", arr}, {"active_profile", d.profiles.active()}};
    });
    rpc.add("profiles.get", [&d, profile_json](RpcContext&, const Params& p) {
        auto pr = d.profiles.get(p.str("id", 64));
        if (!pr) throw RpcError(ErrorCode::NotFound, pr.message());
        return profile_json(pr.value());
    });
    rpc.add("profiles.apply", [&d](RpcContext&, const Params& p) {
        std::string id = p.str("id", 64);
        if (!d.profiles.get(id)) throw RpcError(ErrorCode::NotFound, "no profile " + id);
        unwrap(d.profiles.apply(id));
        return json{{"active_profile", d.profiles.active()}};
    });
    rpc.add("profiles.reset", [&d](RpcContext&, const Params&) {
        unwrap(d.profiles.reset());
        return json{{"active_profile", d.profiles.active()}};
    });

    // ---- diagnostics
    rpc.add("diagnostics.getHealth", [&d](RpcContext&, const Params&) { return d.diagnostics.health(); });
    rpc.add("diagnostics.getLogs", [&d](RpcContext&, const Params& p) {
        LogLevel min = LogLevel::Trace;  // Appendix B: trace is reported as debug
        if (auto l = p.opt_str("level", 8)) {
            auto parsed = parse_log_level(*l);
            if (!parsed || *parsed == LogLevel::Trace) Params::invalid("params.level must be debug|info|warn|error");
            if (*parsed != LogLevel::Debug) min = *parsed;
        }
        return d.diagnostics.logs(p.opt_str("cursor", 32).value_or(""), p.limit(), min);
    });
    rpc.add("diagnostics.getReport", [&d](RpcContext& ctx, const Params&) {
        return job_result(d.jobs.submit("diagnostics.report", json::object(), ctx.request->idempotency_key.value_or("")));
    });

    // ---- notifications
    rpc.add("notifications.list", [&b](RpcContext&, const Params&) {
        json arr = json::array();
        for (const auto& n : b.notifications())
            arr.push_back({{"id", n.id}, {"ts", iso8601(n.ts_ms)}, {"level", n.level}, {"title", n.title},
                           {"message", n.message}, {"acknowledged", n.acknowledged}});
        return json{{"notifications", arr}};
    });
    rpc.add("notifications.acknowledge", [&b](RpcContext&, const Params& p) {
        const std::string id = p.str("id", 64);
        std::lock_guard<std::mutex> lk(b.notes_mu_);
        for (auto& n : b.notes_)
            if (n.id == id) {
                n.acknowledged = true;
                return json{{"id", id}, {"acknowledged", true}};
            }
        throw RpcError(ErrorCode::NotFound, "no such notification");
    });

    // ---- events
    // §8: `events` holds 1..32 patterns; unsubscribe without it removes all.
    auto patterns = [](const RpcContext& ctx, const Params& p, bool required) {
        auto v = p.str_array("events", 32, 64, required);
        if (v.empty() && (required || ctx.request->params.contains("events")))
            Params::invalid("params.events must hold 1 to 32 patterns");
        for (auto& pat : v)
            if (!P::is_valid_event_pattern(pat)) Params::invalid("invalid event pattern: " + pat);
        return v;
    };
    rpc.add("events.subscribe", [&b, patterns](RpcContext& ctx, const Params& p) {
        return b.update_subscriptions(ctx.conn_id, patterns(ctx, p, true), true);
    });
    rpc.add("events.unsubscribe", [&b, patterns](RpcContext& ctx, const Params& p) {
        return b.update_subscriptions(ctx.conn_id, patterns(ctx, p, false), false);
    });

    // ---- files, klog: draft 1.2 (nova-sdk PROTOCOL.md §10), not released, needs hardware test.
    // Every param is checked before the root or the relay is used (§3.1 step 10).
    auto files_path = [](const Params& p) {
        auto it = p.raw().find("path");
        if (it == p.raw().end() || it->is_null()) return std::string();
        if (!it->is_string() || !P::is_valid_files_path(it->get<std::string>()))
            Params::invalid("params.path must be a relative path inside the root (PROTOCOL.md 10.1)");
        return it->get<std::string>();
    };
    auto files = [&d]() -> FilesService& {
        if (!d.files) throw RpcError(ErrorCode::CapabilityUnsupported, "files are not supported");
        return *d.files;
    };
    rpc.add("files.roots", [files](RpcContext&, const Params&) { return files().roots(); });
    rpc.add("files.list", [files, files_path](RpcContext& ctx, const Params& p) {
        const std::string root = p.str("root", 64), path = files_path(p);
        const auto cursor = p.opt_str("cursor", 9);
        if (cursor && cursor->find_first_not_of("0123456789") != std::string::npos) Params::invalid("params.cursor is not a cursor of files.list");
        const std::size_t limit = p.limit();
        ctx.later = files().list(root, path, cursor ? std::stoul(*cursor) : 0, limit);
        return json();
    });
    rpc.add("files.stat", [files, files_path](RpcContext& ctx, const Params& p) {
        const std::string root = p.str("root", 64), path = files_path(p);
        ctx.later = files().stat(root, path);
        return json();
    });
    rpc.add("console.notify", [&b](RpcContext& ctx, const Params& p) { return b.console_notify(ctx, p.str("text", P::kMaxNoticeLength)); });
    rpc.add("discovery.probe", [&b](RpcContext& ctx, const Params&) { return b.discovery_probe(ctx); });
    rpc.add("storage.getSpace", [&d](RpcContext& ctx, const Params& p) {
        if (!d.disks) throw RpcError(ErrorCode::CapabilityUnsupported, "disk space is not supported");
        const std::string disk = p.str("disk", 8);
        if (!P::is_valid_disk_name(disk)) Params::invalid("params.disk must be internal, external or usb0..usb7");
        ctx.later = [s = d.disks, r = d.disks->begin(disk)] { return s->poll(r); };
        return json();
    });
    rpc.add("remoteplay.users", [&b](RpcContext& ctx, const Params&) {
        ctx.later = b.remote_play_.users();
        return json();
    });
    rpc.add("remoteplay.register.begin", [&b](RpcContext& ctx, const Params&) {
        ctx.later = b.remote_play_begin(ctx);
        return json();
    });
    rpc.add("remoteplay.register.end", [&b](RpcContext& ctx, const Params&) {
        ctx.later = b.remote_play_.end(ctx.device_id);
        return json();
    });
    rpc.add("klog.read", [&d](RpcContext&, const Params& p) {
        if (!d.klog) throw RpcError(ErrorCode::CapabilityUnsupported, "klog is not supported");
        std::optional<std::uint64_t> from;
        if (auto c = p.opt_str("cursor", 64)) {
            from = d.klog->parse_cursor(*c);
            if (!from) Params::invalid("params.cursor is malformed, from an earlier run or ahead of the newest line; read again without one");
        }
        const std::size_t limit = p.limit();
        if (!d.klog->ensure_connected(1000)) throw RpcError(ErrorCode::CapabilityUnavailable, "the activator's klog service is off");
        return unwrap(d.klog->read(from, limit));
    });

    // ---- jobs
    rpc.add("jobs.get", [&d](RpcContext& ctx, const Params& p) {
        auto j = d.jobs.get(p.str("job_id", 64));
        if (!j) throw RpcError(ErrorCode::NotFound, "no such job");
        return job_for(*j, ctx.scopes);
    });
    rpc.add("jobs.list", [&d](RpcContext& ctx, const Params&) {
        json all = json::array();  // Appendix B: every kept job, not paginated
        for (const auto& j : d.jobs.list()) all.push_back(job_for(j, ctx.scopes));
        return json{{"jobs", all}};
    });
    rpc.add("jobs.cancel", [&d](RpcContext& ctx, const Params& p) {
        const std::string id = p.str("job_id", 64);
        auto j = d.jobs.get(id);
        if (!j) throw RpcError(ErrorCode::NotFound, "no such job");
        if (!may_see_job_result(j->kind, ctx.scopes))  // §7: also the starting method's scope
            throw RpcError(ErrorCode::PermissionDenied, "cancelling a " + j->kind + " job needs the scope of the method that started it");
        switch (d.jobs.cancel(id)) {
            case CancelResult::NotFound: throw RpcError(ErrorCode::NotFound, "no such job");
            case CancelResult::AlreadyFinished: throw RpcError(ErrorCode::Conflict, "job already finished");
            default: break;
        }
        j = d.jobs.get(id);  // a new job may have pushed this one out of the history meanwhile
        if (!j) throw RpcError(ErrorCode::NotFound, "no such job");
        return job_to_json(*j);
    });
}

}  // namespace nova::hen::bridge
