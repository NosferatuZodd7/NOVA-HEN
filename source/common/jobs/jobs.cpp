// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/jobs.hpp"

#include <algorithm>
#include <chrono>
#include <tuple>

#include <nova/protocol/crypto.hpp>
#include <nova/protocol/envelope.hpp>
#include <nova/protocol/types.hpp>

#include "nova_hen/common/bounds.hpp"
#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

namespace {
constexpr std::int64_t kIdempotencyWindowMs = 10 * 60 * 1000;

std::optional<JobState> parse_state(const std::string& s) {
    for (JobState st : {JobState::Queued, JobState::Running, JobState::Completed, JobState::Failed, JobState::Cancelled})
        if (s == to_string(st)) return st;
    return std::nullopt;
}
}  // namespace

const char* to_string(JobState s) {
    switch (s) {
        case JobState::Queued: return "queued";
        case JobState::Running: return "running";
        case JobState::Completed: return "completed";
        case JobState::Failed: return "failed";
        case JobState::Cancelled: return "cancelled";
    }
    return "failed";
}

json job_to_json(const Job& j) {
    namespace P = nova::protocol;
    P::Job w;
    w.job_id = j.job_id;
    w.kind = j.kind;
    w.state = static_cast<P::JobState>(static_cast<int>(j.state));  // same order by design
    w.progress = j.progress;
    w.phase = j.phase;
    w.created_at = iso8601(j.created_ms);
    w.updated_at = iso8601(j.updated_ms);
    w.result = j.result;
    if (j.error) {
        auto code = P::error_code_from_string(j.error->code).value_or(P::ErrorCode::Internal);
        w.error = P::ErrorInfo::make(code, j.error->message);
    }
    return P::to_json(w);
}

void JobContext::progress(double fraction, const std::string& phase) {
    mgr_.update_progress(id_, std::clamp(fraction, 0.0, 1.0), phase);
}

JobManager::JobManager(EventBus& bus, const IClock& clock, std::string persist_path)
    : bus_(bus), clock_(clock), persist_path_(std::move(persist_path)) {}

JobManager::~JobManager() { stop(); }

void JobManager::register_kind(const std::string& kind, JobFn fn, bool recoverable) {
    std::lock_guard<std::mutex> lk(mu_);
    kinds_[kind] = Kind{std::move(fn), recoverable};
}

void JobManager::start() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (thread_.joinable()) return;
        stopping_ = false;
        load_persisted_locked();
        persist_locked();
    }
    thread_ = std::thread([this] { worker(); });
}

void JobManager::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
        for (auto& [id, flag] : cancel_flags_) flag->store(true);
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

Outcome<Job> JobManager::submit(const std::string& kind, json params, const std::string& idempotency_key) {
    Job snapshot;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!kinds_.count(kind)) return Outcome<Job>::unsupported("unknown job kind " + kind);
        const std::int64_t now = clock_.wall_ms();
        if (!idempotency_key.empty()) {
            for (auto& [id, j] : jobs_)
                if (j.kind == kind && j.idempotency_key == idempotency_key && now - j.idempotency_ms < kIdempotencyWindowMs)
                    return Outcome<Job>::ok(j);
        }
        // Appendix B: keep at most kMaxJobs, dropping the oldest finished job first.
        if (jobs_.size() >= kMaxJobs) {
            // Oldest by creation; ids carry a counter, so a shorter id is older at equal times.
            auto older = [](const Job& a, const Job& b) {
                return std::make_tuple(a.created_ms, a.job_id.size(), a.job_id) < std::make_tuple(b.created_ms, b.job_id.size(), b.job_id);
            };
            auto oldest = jobs_.end();
            for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
                if (it->second.finished() && (oldest == jobs_.end() || older(it->second, oldest->second))) oldest = it;
            if (oldest == jobs_.end()) return Outcome<Job>::unavailable("job queue full: " + std::to_string(kMaxJobs) + " unfinished jobs");
            cancel_flags_.erase(oldest->first);
            jobs_.erase(oldest);
        }
        Job j;
        j.job_id = "job-" + std::to_string(++counter_) + "-" + nova::protocol::random_hex(4);
        j.kind = kind;
        j.params = std::move(params);
        j.created_ms = j.updated_ms = j.idempotency_ms = now;
        j.idempotency_key = idempotency_key;
        jobs_[j.job_id] = j;
        cancel_flags_[j.job_id] = std::make_shared<std::atomic<bool>>(false);
        queue_.push_back(j.job_id);
        persist_locked();
        snapshot = j;
    }
    cv_.notify_all();
    return Outcome<Job>::ok(snapshot);
}

std::optional<Job> JobManager::get(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = jobs_.find(id);
    if (it == jobs_.end()) return std::nullopt;
    return it->second;
}

std::vector<Job> JobManager::list() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Job> out;
    for (auto& [id, j] : jobs_) out.push_back(j);
    std::sort(out.begin(), out.end(), [](const Job& a, const Job& b) {
        return a.created_ms != b.created_ms ? a.created_ms > b.created_ms : a.job_id > b.job_id;
    });
    return out;
}

CancelResult JobManager::cancel(const std::string& id) {
    Job snapshot;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = jobs_.find(id);
        if (it == jobs_.end()) return CancelResult::NotFound;
        Job& j = it->second;
        if (j.finished()) return CancelResult::AlreadyFinished;
        cancel_flags_[id]->store(true);
        if (j.state == JobState::Running) return CancelResult::CancelRequested;
        queue_.erase(std::remove(queue_.begin(), queue_.end(), id), queue_.end());
        j.state = JobState::Cancelled;
        j.phase = "cancelled";
        j.updated_ms = clock_.wall_ms();
        persist_locked();
        snapshot = j;
    }
    emit("job.cancelled", snapshot);
    cv_.notify_all();
    return CancelResult::Cancelled;
}

std::optional<Job> JobManager::wait(const std::string& id, int timeout_ms) const {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] {
        auto it = jobs_.find(id);
        return it == jobs_.end() || it->second.finished();
    });
    auto it = jobs_.find(id);
    if (it == jobs_.end()) return std::nullopt;
    return it->second;
}

void JobManager::update_progress(const std::string& id, double p, const std::string& phase) {
    Job snapshot;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = jobs_.find(id);
        if (it == jobs_.end() || it->second.state != JobState::Running) return;
        it->second.progress = p;
        it->second.phase = phase;
        it->second.updated_ms = clock_.wall_ms();
        snapshot = it->second;
    }
    emit("job.progress", snapshot);
}

void JobManager::worker() {
    for (;;) {
        std::string id;
        JobFn fn;
        json params;
        std::shared_ptr<std::atomic<bool>> flag;
        Job started;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            id = queue_.front();
            queue_.pop_front();
            Job& j = jobs_[id];
            j.state = JobState::Running;
            j.phase = "running";
            j.updated_ms = clock_.wall_ms();
            fn = kinds_[j.kind].fn;
            params = j.params;
            flag = cancel_flags_[id];
            persist_locked();
            started = j;
        }
        emit("job.started", started);
        JobContext ctx(*this, id, params, flag);
        Outcome<json> r = Outcome<json>::backend_error("job threw an exception");
        try {
            r = fn(ctx);
        } catch (const std::exception& e) {
            r = Outcome<json>::backend_error(std::string("job threw: ") + e.what());
        }
        Job done;
        std::string event;
        {
            std::lock_guard<std::mutex> lk(mu_);
            Job& j = jobs_[id];
            j.updated_ms = clock_.wall_ms();
            if (flag->load()) {
                j.state = JobState::Cancelled;
                j.phase = "cancelled";
                event = "job.cancelled";
            } else if (r) {
                j.state = JobState::Completed;
                j.progress = 1.0;
                j.phase = "done";
                j.result = r.value();
                event = "job.completed";
            } else {
                static const char* codes[] = {"INTERNAL", "CAPABILITY_UNSUPPORTED", "CAPABILITY_UNAVAILABLE",
                                              "PERMISSION_DENIED", "BACKEND_ERROR"};
                j.state = JobState::Failed;
                j.phase = "failed";
                // Appendix B: a job item stays within kMaxListItemBytes.
                j.error = JobError{codes[static_cast<int>(r.code())], clip_utf8(nova::protocol::display_safe(r.message()), 384)};
                event = "job.failed";
            }
            persist_locked();
            done = j;
        }
        emit(event, done);
        cv_.notify_all();
    }
}

void JobManager::emit(const std::string& event, const Job& j) {
    bus_.publish(BusEvent{event, job_to_json(j), j.job_id});
}

// Only unfinished jobs are persisted: those are the ones a restart must deal with.
void JobManager::persist_locked() {
    if (persist_path_.empty()) return;
    json arr = json::array();
    for (auto& [id, j] : jobs_) {
        if (j.finished()) continue;
        arr.push_back({{"job_id", j.job_id},
                       {"kind", j.kind},
                       {"state", to_string(j.state)},
                       {"params", j.params},
                       {"created_ms", j.created_ms},
                       {"idempotency_key", j.idempotency_key},
                       {"idempotency_ms", j.idempotency_ms}});
    }
    (void)write_file_atomic(persist_path_, json{{"version", 1}, {"jobs", arr}}.dump(2));
}

void JobManager::load_persisted_locked() {
    if (persist_path_.empty()) return;
    auto text = read_file(persist_path_);
    if (!text) return;
    json doc = json::parse(text.value(), nullptr, false);
    if (doc.is_discarded() || !doc.contains("jobs") || !doc["jobs"].is_array()) return;
    const std::int64_t now = clock_.wall_ms();
    for (const json& e : doc["jobs"]) {
        if (!e.is_object() || !e.value("job_id", json()).is_string() || !e.value("kind", json()).is_string()) continue;
        Job j;
        j.job_id = e["job_id"].get<std::string>();
        j.kind = e["kind"].get<std::string>();
        j.params = e.value("params", json::object());
        j.created_ms = e.value("created_ms", now);
        j.updated_ms = now;
        j.idempotency_key = e.value("idempotency_key", std::string());
        j.idempotency_ms = e.value("idempotency_ms", std::int64_t{0});
        auto kind = kinds_.find(j.kind);
        auto st = parse_state(e.value("state", std::string()));
        cancel_flags_[j.job_id] = std::make_shared<std::atomic<bool>>(false);
        if (kind != kinds_.end() && kind->second.recoverable && st) {
            j.state = JobState::Queued;
            j.phase = "recovered";
            queue_.push_back(j.job_id);
        } else {
            j.state = JobState::Failed;
            j.phase = "failed";
            j.error = JobError{"BACKEND_ERROR", "interrupted by restart"};
        }
        jobs_[j.job_id] = j;
    }
}

}  // namespace nova::hen
