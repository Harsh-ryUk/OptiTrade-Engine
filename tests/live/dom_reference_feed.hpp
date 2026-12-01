#pragma once

// Frozen pre-optimization DOM parser. Differential oracle for the SAX replacement;
// never linked into the viewer. Retain its independent wire extraction logic.
#include "optitrade/live/coinbase_feed.hpp"

namespace optitrade::live::test_reference {

class DomReferenceFeed {
public:
    static constexpr std::size_t kMaxMessageBytes = 32u << 20;

    explicit DomReferenceFeed(std::string product, std::size_t max_levels = 250'000)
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
        if (text.size() > kMaxMessageBytes || !bounded_nesting(text)) return fail("Message exceeds size or nesting limit");
        try {
            const auto message = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
            if (!message.is_object() || !message.contains("type") || !message["type"].is_string())
                return fail("Malformed feed message");
            const auto& type = message["type"].get_ref<const std::string&>();
            last_transport_ = now;
            if (type == "error") {
                last_error_ = message.value("message", std::string("Subscription rejected"));
                book_.invalidate();
                phase_ = FeedPhase::error;
                return FeedOutcome::fatal;
            }
            if (type == "subscriptions") return FeedOutcome::subscribed;
            if (type != "snapshot" && type != "l2update" && type != "heartbeat") return FeedOutcome::ignored;
            if (!message.contains("product_id") || !message["product_id"].is_string()) return fail("Missing product_id");
            if (message["product_id"].get_ref<const std::string&>() != product_) return FeedOutcome::ignored;
            if (type == "heartbeat") { ++stats_.heartbeats; return FeedOutcome::heartbeat; }
            if (type == "l2update" && !book_.ready()) {
                ++stats_.ignored_before_snapshot;
                return FeedOutcome::ignored;
            }

            std::vector<Level2Update> levels;
            if (type == "snapshot") {
                if (!message.contains("bids") || !message.contains("asks") ||
                    !parse_side(message["bids"], BookSide::bid, levels) ||
                    !parse_side(message["asks"], BookSide::ask, levels)) return fail("Malformed snapshot levels");
            } else {
                if (!message.contains("changes") || !message["changes"].is_array()) return fail("Missing changes array");
                levels.reserve(message["changes"].size());
                for (const auto& change : message["changes"]) {
                    if (!change.is_array() || change.size() != 3 || !change[0].is_string()) return fail("Malformed level update");
                    const auto& side = change[0].get_ref<const std::string&>();
                    if (side != "buy" && side != "sell") return fail("Invalid update side");
                    Level2Update level{side == "buy" ? BookSide::bid : BookSide::ask, 0, 0};
                    if (!decimal(change[1], level.price) || !decimal(change[2], level.quantity)) return fail("Invalid decimal precision");
                    levels.push_back(level);
                }
            }
            // Validate the whole wire message before modifying any published book.
            if (message.contains("time") && !message["time"].is_string()) return fail("Invalid exchange timestamp");
            const auto result = type == "snapshot" ? book_.snapshot(levels) : book_.update(levels);
            if (result != BookResult::ok) {
                if (result == BookResult::capacity) return fail("Book exceeds --max-levels; raise its capacity");
                if (result == BookResult::crossed) return fail("Crossed or locked book; requesting a fresh snapshot");
                return fail("Invalid price level; requesting a fresh snapshot");
            }
            last_book_ = now;
            if (message.contains("time")) exchange_time_ = message["time"].get_ref<const std::string&>();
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
    static bool decimal(const nlohmann::json& value, Units& out) {
        return value.is_string() && parse_decimal(value.get_ref<const std::string&>(), out);
    }
    static bool parse_side(const nlohmann::json& rows, BookSide side, std::vector<Level2Update>& out) {
        if (!rows.is_array()) return false;
        out.reserve(out.size() + rows.size());
        for (const auto& row : rows) {
            if (!row.is_array() || row.size() != 2) return false;
            Level2Update level{side, 0, 0};
            if (!decimal(row[0], level.price) || !decimal(row[1], level.quantity)) return false;
            out.push_back(level);
        }
        return true;
    }
    static bool bounded_nesting(std::string_view text) noexcept {
        unsigned depth = 0;
        bool quoted = false, escaped = false;
        for (char c : text) {
            if (quoted) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') quoted = false;
            } else if (c == '"') quoted = true;
            else if (c == '[' || c == '{') { if (++depth > 32) return false; }
            else if (c == ']' || c == '}') { if (depth == 0) return false; --depth; }
        }
        return true;  // JSON parsing checks quotes, matching types and trailing content
    }
    FeedOutcome fail(std::string reason) {
        ++stats_.invalid_messages;
        book_.invalidate();
        phase_ = FeedPhase::syncing;
        last_error_ = std::move(reason);
        return FeedOutcome::resync;
    }

    std::string product_;
    Level2Book book_;
    FeedStats stats_{};
    FeedPhase phase_{FeedPhase::connecting};
    bool connected_{false};
    std::uint64_t connected_at_{}, last_transport_{}, last_book_{};
    std::string exchange_time_, last_error_;
};

} // namespace optitrade::live::test_reference
