// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/klog_relay.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>

#include <nova/protocol/envelope.hpp>
#include <nova/protocol/websocket.hpp>

using nlohmann::json;

namespace nova::hen {

namespace {

// Valid UTF-8 (each bad byte becomes '?'; kernel output is untrusted bytes), cut to `max` bytes at a character
// boundary, then redaction v1 (nova-sdk PROTOCOL.md §10.2, §10.5): display-safe, tags for accounts, addresses,
// paths, long hex runs and serial-like words, at most 256 code points; over 1024 code points it is "<withheld>".
std::string clean(const std::string& raw, std::size_t max) {
    std::string utf8;
    for (std::size_t i = 0; i < raw.size();) {
        const auto c = static_cast<unsigned char>(raw[i]);
        const std::size_t len = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (len && i + len <= raw.size() && nova::protocol::ws::is_valid_utf8(std::string_view(raw).substr(i, len))) {
            utf8.append(raw, i, len);
            i += len;
        } else {
            utf8 += '?';
            ++i;
        }
    }
    if (utf8.size() > max) {
        std::size_t cut = max;
        while (cut > 0 && (static_cast<unsigned char>(utf8[cut]) & 0xC0) == 0x80) --cut;
        utf8.resize(cut);
    }
    return nova::protocol::redact_log_line(utf8);
}

constexpr std::size_t kPageBudget = 200 * 1024;  // a page stays under the 256 KiB message limit

}  // namespace

KlogRelay::KlogRelay(IKlogProvider* provider, const IClock& clock, Options o)
    : provider_(provider), clock_(clock), o_(o), run_id_(std::to_string(clock.wall_ms())) {}

KlogRelay::~KlogRelay() { stop(); }

ProviderSupport KlogRelay::support() const {
    if (!provider_) return {false, false, {"no klog relay on this platform"}};
    ProviderSupport s = provider_->support();
    std::lock_guard<std::mutex> lk(mu_);
    s.available = s.supported && s.available && provider_->service_port() != 0 && (!started_ || connected_);
    return s;
}

bool KlogRelay::ensure_connected(std::int64_t wait_ms) {
    if (!provider_ || !provider_->support().supported || provider_->service_port() == 0) return false;
    std::unique_lock<std::mutex> lk(mu_);
    if (!started_ && !stopping_) {
        started_ = true;
        thread_ = std::thread([this] { run(); });
    }
    const std::uint64_t seen = attempts_;  // wait for the next attempt's outcome at most
    cv_.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return connected_ || stopping_ || attempts_ > seen; });
    return connected_;
}

void KlogRelay::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void KlogRelay::run() {
    const std::uint16_t port = provider_->service_port();
    std::unique_lock<std::mutex> lk(mu_);
    while (!stopping_) {
        lk.unlock();
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // only the local service, never a LAN host
        const bool up = fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
        lk.lock();
        connected_ = up;
        ++attempts_;
        cv_.notify_all();
        while (up && !stopping_) {
            lk.unlock();
            pollfd p{fd, POLLIN, 0};
            const int ready = ::poll(&p, 1, 250);  // short, so stop() is quick
            char buf[4096];
            const long n = ready > 0 ? static_cast<long>(::recv(fd, buf, sizeof buf, 0)) : 0;
            if (n > 0) feed(buf, static_cast<std::size_t>(n));
            lk.lock();
            if (ready < 0 || (ready > 0 && n <= 0)) break;  // the service closed or failed
        }
        connected_ = false;
        partial_.clear();
        cv_.notify_all();
        if (fd >= 0) {
            lk.unlock();
            ::close(fd);
            lk.lock();
        }
        cv_.wait_for(lk, std::chrono::milliseconds(o_.retry_ms), [this] { return stopping_; });
    }
}

void KlogRelay::feed(const char* data, std::size_t n) {
    std::lock_guard<std::mutex> lk(mu_);
    partial_.append(data, n);
    std::size_t start = 0;
    for (std::size_t nl; (nl = partial_.find('\n', start)) != std::string::npos; start = nl + 1) {
        std::size_t end = nl > start && partial_[nl - 1] == '\r' ? nl - 1 : nl;
        push_line(partial_.substr(start, end - start));
    }
    partial_.erase(0, start);
    if (partial_.size() > o_.max_line * 4) {  // no line break for too long: keep what fits, drop the rest
        push_line(partial_);
        partial_.clear();
    }
}

void KlogRelay::push_line(std::string line) {  // mu_ held
    ring_.push_back({next_seq_++, clock_.wall_ms(), clean(line, o_.max_line)});
    while (ring_.size() > o_.capacity) ring_.pop_front();
}

std::optional<std::uint64_t> KlogRelay::parse_cursor(const std::string& cursor) const {
    const std::string prefix = run_id_ + ".";
    if (cursor.compare(0, prefix.size(), prefix) != 0) return std::nullopt;
    const std::string n = cursor.substr(prefix.size());
    if (n.empty() || n.size() > 19 || n.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    const std::uint64_t seq = std::stoull(n);
    std::lock_guard<std::mutex> lk(mu_);
    if (seq > next_seq_) return std::nullopt;  // ahead of the newest line
    return seq;
}

Outcome<json> KlogRelay::read(std::optional<std::uint64_t> from, std::size_t limit) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!connected_) return Outcome<json>::unavailable("the activator's klog service is not reachable on 127.0.0.1");
    const std::uint64_t oldest = ring_.empty() ? next_seq_ : ring_.front().seq;
    std::uint64_t at = from.value_or(oldest);
    const std::uint64_t lost = at < oldest ? oldest - at : 0;
    at = std::max(at, oldest);
    json items = json::array();
    std::size_t bytes = 0;
    for (std::size_t i = static_cast<std::size_t>(at - oldest); i < ring_.size() && items.size() < limit; ++i) {
        bytes += ring_[i].text.size() * 2 + 64;  // worst case after JSON escaping
        if (bytes > kPageBudget && !items.empty()) break;
        items.push_back({{"ts", iso8601(ring_[i].ts_ms)}, {"text", ring_[i].text}});
        ++at;
    }
    return Outcome<json>::ok({{"items", items}, {"next_cursor", run_id_ + "." + std::to_string(at)}, {"lost", lost}, {"redaction", "v1"}});
}

}  // namespace nova::hen
