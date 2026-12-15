#pragma once
// logos_sync/pace.hpp — when to open a catch-up round (docs/adr/0021). Mirror of
// src/pace.ts; see it for the rationale. Both are pinned by test/golden/pace.json.
#include "event.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace logos_sync {
namespace catchup {

struct PaceConfig {
    int64_t minMs = 15000;     // after a join, a reconnect, or a peer that disagrees
    int64_t activeMs = 60000;  // after an event was added to the log
    int64_t emptyMs = 60000;   // the longest interval while the log is still empty
    int64_t maxMs = 600000;    // the longest interval when idle
};

class Pacer {
public:
    Pacer() : Pacer(PaceConfig{}) {}
    explicit Pacer(PaceConfig cfg, std::function<double()> rnd = {}) : c_(cfg), rnd_(std::move(rnd)) {
        if (!rnd_) rnd_ = [] {
            static thread_local std::mt19937_64 g{std::random_device{}()};
            return std::uniform_real_distribution<double>(0.0, 1.0)(g);
        };
    }

    // Joined, reconnected, or the user asked: rounds are frequent again.
    void reset(int64_t now) { seen_.clear(); begin(now, c_.minMs); }

    // My log gained an event (mine or a peer's).
    void changed(int64_t now) { shrink(now, c_.activeMs); }

    // A peer's root fingerprint matched my log: it spoke for me in this interval.
    void heardSame() { heard_ = true; }

    // A peer's root fingerprint differs; each distinct one only speeds us up once.
    void heardDifferent(const json& msg, int64_t now) {
        std::string key = str(msg, "from") + "|";
        if (msg.is_object() && msg.contains("fps") && msg["fps"].is_array()) {
            bool first = true;
            for (const auto& f : msg["fps"]) {
                if (!first) key += ",";
                first = false;
                if (f.is_string()) key += f.get<std::string>();
            }
        }
        if (std::find(seen_.begin(), seen_.end(), key) != seen_.end()) return;
        seen_.push_back(key);
        if (seen_.size() > 32) seen_.pop_front();
        shrink(now, c_.minMs);
    }

    // Call on every tick. True = publish buildInitial() now.
    bool due(int64_t now, bool empty = false) {
        if (len_ == 0 || now < start_) begin(now, c_.minMs);
        bool fire = false;
        if (!done_ && now >= fireAt_) { done_ = true; fire = !heard_; }
        if (now >= start_ + len_) begin(now, std::min(len_ * 2, empty ? c_.emptyMs : c_.maxMs));
        return fire;
    }

private:
    static std::string str(const json& m, const char* k) {
        return m.is_object() && m.contains(k) && m[k].is_string() ? m[k].get<std::string>() : std::string();
    }
    void begin(int64_t now, int64_t len) {
        start_ = now; len_ = len;
        fireAt_ = now + len / 2 + (int64_t)(rnd_() * (double)len / 2);
        done_ = false; heard_ = false;
    }
    void shrink(int64_t now, int64_t to) { if (len_ == 0 || len_ > to) begin(now, to); }

    PaceConfig c_;
    std::function<double()> rnd_;
    int64_t start_ = 0, len_ = 0, fireAt_ = 0;
    bool done_ = false, heard_ = false;
    std::deque<std::string> seen_;
};

// Ids handled a moment ago: don't ask for, or serve, the same event twice because
// several peers answered one round.
class Recent {
public:
    Recent() : Recent(10000) {}
    explicit Recent(int64_t ttlMs) : ttl_(ttlMs) {}
    bool fresh(const std::string& id, int64_t now) {
        for (auto it = at_.begin(); it != at_.end();)
            it = (now - it->second >= ttl_ || now < it->second) ? at_.erase(it) : std::next(it);
        return at_.emplace(id, now).second;
    }
private:
    int64_t ttl_;
    std::map<std::string, int64_t> at_;
};

} // namespace catchup
} // namespace logos_sync
