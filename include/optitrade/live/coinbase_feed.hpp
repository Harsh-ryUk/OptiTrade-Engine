#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "optitrade/live/coinbase_message.hpp"

namespace optitrade::live {

enum class FeedPhase { connecting, syncing, live, reconnecting, error, stopped };
enum class FeedOutcome { ignored, snapshot, update, heartbeat, subscribed, resync, fatal };

inline const char* phase_name(FeedPhase phase) noexcept {
    switch (phase) {
        case FeedPhase::connecting: return "CONNECTING";
        case FeedPhase::syncing: return "SYNCING";
        case FeedPhase::live: return "LIVE";
        case FeedPhase::reconnecting: return "RECONNECTING";
        case FeedPhase::error: return "ERROR";
        case FeedPhase::stopped: return "STOPPED";
    }
    return "ERROR";
}

struct FeedStats {
    std::uint64_t messages{};
    std::uint64_t snapshots{};
    std::uint64_t batches{};
    std::uint64_t level_updates{};
    std::uint64_t heartbeats{};
    std::uint64_t connections{};
    std::uint64_t disconnects{};
    std::uint64_t invalid_messages{};
    std::uint64_t ignored_before_snapshot{};
};

class CoinbaseFeed {
public:
    static constexpr std::size_t kMaxMessageBytes = 32u << 20;

    explicit CoinbaseFeed(std::string product, std::size_t max_levels = 250'000)
        : product_(std::move(product)), book_(max_levels) {}

    // Callbacks use a caller-supplied monotonic millisecond clock. The application
    // synchronizes this single-writer state with its renderer.
    void connected(std::uint64_t now) {
        book_.invalidate();
        phase_ = FeedPhase::syncing;
        connected_ = true;
        connected_at_ = last_transport_ = now;
        last_book_ = 0;
        last_error_.clear();
        exchange_time_.clear();
        ++stats_.connections;
    }
    void disconnected(std::string reason) {
        if (connected_) ++stats_.disconnects;
        connected_ = false;
        book_.invalidate();
        phase_ = FeedPhase::reconnecting;
        last_error_ = std::move(reason);
    }
    void stop() {
        connected_ = false;
        book_.invalidate();
        phase_ = FeedPhase::stopped;
    }

    bool stale(std::uint64_t now, std::uint64_t timeout_ms = 10'000) const noexcept {
        if (!connected_) return false;
        const bool quiet = now >= last_transport_ && now - last_transport_ >= timeout_ms;
        const bool no_snapshot = !book_.ready() && now >= connected_at_ && now - connected_at_ >= timeout_ms;
        return quiet || no_snapshot;
    }

    FeedOutcome consume(std::string_view text, std::uint64_t now) {
        ++stats_.messages;
        if (!connected_) return FeedOutcome::ignored;
        if (text.size() > kMaxMessageBytes) return fail("Message exceeds size limit");
        try {
            if (!message_.parse(text) || !message_.type.valid) return fail("Malformed feed message");
            const auto& type = message_.type.value;
            last_transport_ = now;
            if (type == "error") {
                if (message_.error.present && !message_.error.valid) return fail("Invalid subscription error");
                last_error_ = message_.error.present ? message_.error.value : "Subscription rejected";
                book_.invalidate();
                phase_ = FeedPhase::error;
                return FeedOutcome::fatal;
            }
            if (type == "subscriptions") return FeedOutcome::subscribed;
            if (type != "snapshot" && type != "l2update" && type != "heartbeat") return FeedOutcome::ignored;
            if (!message_.product.valid) return fail("Missing product_id");
            if (message_.product.value != product_) return FeedOutcome::ignored;
            if (type == "heartbeat") { ++stats_.heartbeats; return FeedOutcome::heartbeat; }
            if (type == "l2update" && !book_.ready()) {
                ++stats_.ignored_before_snapshot;
                return FeedOutcome::ignored;
            }
            if (type == "snapshot" && (!message_.bids.valid || !message_.asks.valid)) return fail("Malformed snapshot levels");
            if (type == "l2update" && !message_.changes.valid) return fail("Malformed level updates");
            if (message_.time.present && !message_.time.valid) return fail("Invalid exchange timestamp");
            const auto& levels = type == "snapshot" ? message_.snapshot_levels : message_.update_levels;
            // Extract and validate the complete message before publishing any changes.
            const auto result = type == "snapshot" ? book_.snapshot(levels) : book_.update(levels);
            if (result != BookResult::ok) {
                if (result == BookResult::capacity) return fail("Book exceeds --max-levels; raise its capacity");
                if (result == BookResult::crossed) return fail("Crossed or locked book; requesting a fresh snapshot");
                return fail("Invalid price level; requesting a fresh snapshot");
            }
            last_book_ = now;
            if (message_.time.present) exchange_time_ = message_.time.value;
            phase_ = FeedPhase::live;
            last_error_.clear();
            if (type == "snapshot") { ++stats_.snapshots; return FeedOutcome::snapshot; }
            ++stats_.batches;
            stats_.level_updates += levels.size();
            return FeedOutcome::update;
        } catch (const std::exception& e) {
            return fail(std::string("Feed processing failed: ") + e.what());
        }
    }

    const Level2Book& book() const noexcept { return book_; }
    const FeedStats& stats() const noexcept { return stats_; }
    FeedPhase phase() const noexcept { return phase_; }
    const std::string& product() const noexcept { return product_; }
    const std::string& error() const noexcept { return last_error_; }
    const std::string& exchange_time() const noexcept { return exchange_time_; }
    std::uint64_t last_book_ms() const noexcept { return last_book_; }
    std::uint64_t last_transport_ms() const noexcept { return last_transport_; }

private:
    FeedOutcome fail(std::string reason) {
        ++stats_.invalid_messages;
        book_.invalidate();
        phase_ = FeedPhase::syncing;
        last_error_ = std::move(reason);
        return FeedOutcome::resync;
    }

    CoinbaseMessage message_;
    std::string product_;
    Level2Book book_;
    FeedStats stats_{};
    FeedPhase phase_{FeedPhase::connecting};
    bool connected_{false};
    std::uint64_t connected_at_{}, last_transport_{}, last_book_{};
    std::string exchange_time_, last_error_;
};

}  // namespace optitrade::live
