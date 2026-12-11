// SPDX-License-Identifier: GPL-3.0-or-later
// JobManager lifecycle, progress, cancellation, idempotency and persistence.
#include <atomic>
#include <chrono>
#include <thread>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/common/jobs.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nlohmann::json;

TEST(job_completes_with_progress_events) {
    EventBus bus;
    ManualClock clock;
    std::vector<std::string> seen;
    std::mutex mu;
    bus.subscribe("job.*", [&](const BusEvent& e) {
        std::lock_guard<std::mutex> lk(mu);
        seen.push_back(e.name);
    });
    JobManager jm(bus, clock, "");
    jm.register_kind("work", [](JobContext& c) -> Outcome<json> {
        c.progress(0.5, "half");
        return Outcome<json>::ok({{"answer", 42}});
    });
    jm.start();
    auto j = jm.submit("work", json::object());
    REQUIRE(j.is_ok());
    auto done = jm.wait(j.value().job_id, 2000);
    REQUIRE(done.has_value());
    CHECK(done->state == JobState::Completed);
    CHECK_EQ((*done->result)["answer"], 42);
    CHECK_EQ(job_to_json(*done)["state"], "completed");
    std::lock_guard<std::mutex> lk(mu);
    CHECK(std::find(seen.begin(), seen.end(), "job.started") != seen.end());
    CHECK(std::find(seen.begin(), seen.end(), "job.progress") != seen.end());
    CHECK(std::find(seen.begin(), seen.end(), "job.completed") != seen.end());
}

TEST(job_failure_maps_error_code) {
    EventBus bus;
    ManualClock clock;
    JobManager jm(bus, clock, "");
    jm.register_kind("bad", [](JobContext&) { return Outcome<json>::unsupported("nope"); });
    jm.start();
    auto j = jm.submit("bad", json::object());
    auto done = jm.wait(j.value().job_id, 2000);
    REQUIRE(done.has_value());
    CHECK(done->state == JobState::Failed);
    CHECK_EQ(done->error->code, "CAPABILITY_UNSUPPORTED");
    CHECK(jm.submit("unknown-kind", json::object()).code() == OutcomeCode::Unsupported);
}

TEST(cancel_running_and_queued_jobs) {
    EventBus bus;
    ManualClock clock;
    JobManager jm(bus, clock, "");
    std::atomic<bool> started{false};
    jm.register_kind("slow", [&](JobContext& c) -> Outcome<json> {
        started = true;
        while (!c.cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return Outcome<json>::unavailable("cancelled");
    });
    jm.start();
    auto a = jm.submit("slow", json::object()).value();
    auto b = jm.submit("slow", json::object()).value();
    while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(jm.cancel(b.job_id) == CancelResult::Cancelled);  // still queued
    CHECK(jm.cancel(a.job_id) == CancelResult::CancelRequested);
    auto done = jm.wait(a.job_id, 2000);
    CHECK(done->state == JobState::Cancelled);
    CHECK(jm.get(b.job_id)->state == JobState::Cancelled);
    CHECK(jm.cancel(a.job_id) == CancelResult::AlreadyFinished);
    CHECK(jm.cancel("job-nope") == CancelResult::NotFound);
}

TEST(idempotency_key_returns_same_job) {
    EventBus bus;
    ManualClock clock;
    JobManager jm(bus, clock, "");
    jm.register_kind("k", [](JobContext&) { return Outcome<json>::ok(json::object()); });
    jm.start();
    auto a = jm.submit("k", json::object(), "idem-1").value();
    auto b = jm.submit("k", json::object(), "idem-1").value();
    CHECK_EQ(a.job_id, b.job_id);
    clock.advance(11 * 60 * 1000);
    auto c = jm.submit("k", json::object(), "idem-1").value();
    CHECK(c.job_id != a.job_id);
}

TEST(persistence_requeues_recoverable_and_fails_others) {
    nht::TempDir d;
    const std::string path = d.path + "/jobs.json";
    // Simulate a previous run that died with two unfinished jobs.
    json doc = {{"version", 1},
                {"jobs",
                 {{{"job_id", "job-1-aaaa"}, {"kind", "recoverable"}, {"state", "running"}, {"params", {{"x", 1}}}},
                  {{"job_id", "job-2-bbbb"}, {"kind", "oneshot"}, {"state", "queued"}, {"params", json::object()}}}}};
    REQUIRE(write_file_atomic(path, doc.dump()).is_ok());
    EventBus bus;
    ManualClock clock;
    JobManager jm(bus, clock, path);
    std::atomic<int> got_x{0};
    jm.register_kind("recoverable", [&](JobContext& c) {
        got_x = c.params().value("x", 0);
        return Outcome<json>::ok(json::object());
    }, true);
    jm.register_kind("oneshot", [](JobContext&) { return Outcome<json>::ok(json::object()); });
    jm.start();
    auto r = jm.wait("job-1-aaaa", 2000);
    REQUIRE(r.has_value());
    CHECK(r->state == JobState::Completed);
    CHECK_EQ(got_x.load(), 1);
    auto o = jm.get("job-2-bbbb");
    REQUIRE(o.has_value());
    CHECK(o->state == JobState::Failed);
    CHECK_EQ(o->error->message, "interrupted by restart");
    jm.stop();
    auto after = json::parse(read_file(path).value());
    CHECK(after["jobs"].empty());  // nothing unfinished left to persist
}

NHT_MAIN()
