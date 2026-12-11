// SPDX-License-Identifier: GPL-3.0-or-later
// JobManager: queued/running/completed/failed/cancelled, progress phases,
// cooperative cancellation, idempotency keys (10 min) and persistence of
// recoverable jobs to a JSON file.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/core/clock.hpp"
#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

enum class JobState { Queued, Running, Completed, Failed, Cancelled };
const char* to_string(JobState s);

struct JobError {
    std::string code;  // protocol error code, e.g. BACKEND_ERROR
    std::string message;
};

struct Job {
    std::string job_id;
    std::string kind;
    JobState state = JobState::Queued;
    double progress = 0.0;
    std::string phase = "queued";
    std::int64_t created_ms = 0;
    std::int64_t updated_ms = 0;
    nlohmann::json params = nlohmann::json::object();
    std::optional<nlohmann::json> result;
    std::optional<JobError> error;
    std::string idempotency_key;
    std::int64_t idempotency_ms = 0;
    bool finished() const {
        return state == JobState::Completed || state == JobState::Failed || state == JobState::Cancelled;
    }
};

nlohmann::json job_to_json(const Job& j);  // protocol job object (§7)

class JobContext {
public:
    void progress(double fraction, const std::string& phase);
    bool cancelled() const { return cancel_->load(); }
    const nlohmann::json& params() const { return params_; }

private:
    friend class JobManager;
    JobContext(class JobManager& m, std::string id, nlohmann::json params, std::shared_ptr<std::atomic<bool>> c)
        : mgr_(m), id_(std::move(id)), params_(std::move(params)), cancel_(std::move(c)) {}
    class JobManager& mgr_;
    std::string id_;
    nlohmann::json params_;
    std::shared_ptr<std::atomic<bool>> cancel_;
};

// A job body returns its result, or a failed Outcome mapped to a job error.
using JobFn = std::function<Outcome<nlohmann::json>(JobContext&)>;

enum class CancelResult { Cancelled, CancelRequested, NotFound, AlreadyFinished };

class JobManager {
public:
    // persist_path empty = no persistence.
    JobManager(EventBus& bus, const IClock& clock, std::string persist_path);
    ~JobManager();

    // recoverable kinds are re-queued after a restart; others are marked failed.
    void register_kind(const std::string& kind, JobFn fn, bool recoverable = false);
    // Loads persisted jobs and starts the worker. Call after register_kind.
    void start();
    void stop();

    // Same (kind, idempotency_key) within 10 minutes returns the existing job.
    Outcome<Job> submit(const std::string& kind, nlohmann::json params, const std::string& idempotency_key = {});
    std::optional<Job> get(const std::string& id) const;
    std::vector<Job> list() const;  // newest first
    CancelResult cancel(const std::string& id);
    // Blocks until the job finished or timeout; for tests and the host tool.
    std::optional<Job> wait(const std::string& id, int timeout_ms) const;

private:
    friend class JobContext;
    void update_progress(const std::string& id, double p, const std::string& phase);
    void worker();
    void emit(const std::string& event, const Job& j);
    void persist_locked();
    void load_persisted_locked();

    struct Kind {
        JobFn fn;
        bool recoverable = false;
    };
    EventBus& bus_;
    const IClock& clock_;
    std::string persist_path_;
    mutable std::mutex mu_;
    mutable std::condition_variable cv_;
    std::map<std::string, Kind> kinds_;
    std::map<std::string, Job> jobs_;
    std::map<std::string, std::shared_ptr<std::atomic<bool>>> cancel_flags_;
    std::deque<std::string> queue_;
    std::uint64_t counter_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace nova::hen
