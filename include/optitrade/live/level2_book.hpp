#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include "optitrade/live/decimal.hpp"
#include "optitrade/core/digest.hpp"

namespace optitrade::live {

enum class BookSide { bid, ask };
struct Level2Update { BookSide side; Units price; Units quantity; };
struct DepthLevel {
    Units price{};
    Units quantity{};
    friend bool operator==(const DepthLevel&, const DepthLevel&) = default;
};
enum class BookResult { ok, awaiting_snapshot, invalid_price, capacity, crossed };

// A market-by-price book: each update REPLACES the total quantity at one price.
// This is deliberately separate from Nasdaq's market-by-order/whole-share book.
// Dynamic storage here does not share the allocation-free ITCH hot-path claim.
// Single writer; the viewer synchronizes access before copying display rows.
class Level2Book {
public:
    explicit Level2Book(std::size_t max_levels_per_side = 250'000) : max_levels_(max_levels_per_side) {}

    void invalidate() noexcept { bids_.clear(); asks_.clear(); ready_ = false; }
    bool ready() const noexcept { return ready_; }
    std::size_t depth(BookSide side) const noexcept { return side == BookSide::bid ? bids_.size() : asks_.size(); }

    BookResult snapshot(std::span<const Level2Update> levels) {
        Level2Book fresh(max_levels_);
        const auto result = fresh.apply(levels);
        if (result != BookResult::ok) { invalidate(); return result; }
        bids_.swap(fresh.bids_);
        asks_.swap(fresh.asks_);
        ready_ = true;
        return BookResult::ok;
    }

    BookResult update(std::span<const Level2Update> levels) {
        if (!ready_) return BookResult::awaiting_snapshot;
        const auto result = apply(levels);
        if (result != BookResult::ok) invalidate();
        return result;
    }

    std::optional<DepthLevel> best(BookSide side) const noexcept {
        if (!ready_) return std::nullopt;
        if (side == BookSide::bid) {
            if (bids_.empty()) return std::nullopt;
            return DepthLevel{bids_.begin()->first, bids_.begin()->second};
        }
        if (asks_.empty()) return std::nullopt;
        return DepthLevel{asks_.begin()->first, asks_.begin()->second};
    }

    // Stable fingerprint of every stored level, independent of the display depth.
    // Call at shutdown, not on each frame: this walks the complete book.
    std::uint64_t digest() const noexcept {
        optitrade::Digest hash;
        hash.update(static_cast<std::uint64_t>(ready_));
        hash.update(bids_.size());
        for (const auto& [price, quantity] : bids_) { hash.update(price); hash.update(quantity); }
        hash.update(asks_.size());
        for (const auto& [price, quantity] : asks_) { hash.update(price); hash.update(quantity); }
        return hash.value();
    }

    std::vector<DepthLevel> top(BookSide side, std::size_t count) const {
        std::vector<DepthLevel> rows;
        if (!ready_) return rows;
        rows.reserve(std::min(count, depth(side)));
        if (side == BookSide::bid) {
            for (const auto& [price, quantity] : bids_) {
                if (rows.size() == count) break;
                rows.push_back({price, quantity});
            }
        } else {
            for (const auto& [price, quantity] : asks_) {
                if (rows.size() == count) break;
                rows.push_back({price, quantity});
            }
        }
        return rows;
    }

private:
    BookResult apply(std::span<const Level2Update> levels) {
        for (const auto& level : levels) {
            if (level.price == 0) return BookResult::invalid_price;
            if (level.side != BookSide::bid && level.side != BookSide::ask) return BookResult::invalid_price;
        }
        for (const auto& level : levels) {
            const auto set = [&](auto& side) {
                if (level.quantity == 0) side.erase(level.price);
                else side[level.price] = level.quantity;
                return side.size() <= max_levels_;
            };
            if (!(level.side == BookSide::bid ? set(bids_) : set(asks_))) return BookResult::capacity;
        }
        // Validate only after the whole batch: an intermediate crossing can be
        // resolved by a later deletion within the same ordered update message.
        if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first) return BookResult::crossed;
        return BookResult::ok;
    }

    std::size_t max_levels_;
    std::map<Units, Units, std::greater<Units>> bids_;
    std::map<Units, Units> asks_;
    bool ready_{false};
};

}  // namespace optitrade::live
