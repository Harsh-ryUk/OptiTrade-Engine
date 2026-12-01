#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "optitrade/live/level2_book.hpp"

namespace optitrade::live {

// Extract only Coinbase fields while the existing JSON parser validates syntax,
// UTF-8, escapes and numbers. No DOM is built. Buffers survive between messages.
// This parser is single-writer, just like CoinbaseFeed.
class CoinbaseMessage final : public nlohmann::json_sax<nlohmann::json> {
public:
    struct Text { std::string value; bool present{}, valid{}; };
    struct Array { bool present{}, valid{}; };
    Text type, product, time, error;
    Array bids, asks, changes;
    std::vector<Level2Update> snapshot_levels, update_levels;

    CoinbaseMessage() { update_levels.reserve(128); time.value.reserve(40); }
    bool parse(std::string_view wire) {
        for (auto* text : {&type, &product, &time, &error}) {
            text->value.clear(); text->present = text->valid = false;
        }
        bids = {}; asks = {}; changes = {};
        snapshot_levels.clear(); update_levels.clear();
        depth_ = 0; object_ = false;
        return nlohmann::json::sax_parse(wire.begin(), wire.end(), this) && object_;
    }

    bool null() override { return scalar(nullptr); }
    bool boolean(bool) override { return scalar(nullptr); }
    bool number_integer(number_integer_t) override { return scalar(nullptr); }
    bool number_unsigned(number_unsigned_t) override { return scalar(nullptr); }
    bool number_float(number_float_t, const string_t&) override { return scalar(nullptr); }
    bool string(string_t& value) override { return scalar(&value); }
    bool binary(binary_t&) override { return false; }
    bool key(string_t& value) override {
        if (depth_ && frames_[depth_ - 1].kind == Kind::root) frames_[depth_ - 1].field = field(value);
        return true;
    }
    bool start_object(std::size_t) override { return begin(true); }
    bool start_array(std::size_t) override { return begin(false); }
    bool end_object() override { return end(); }
    bool end_array() override { return end(); }
    bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) override { return false; }

private:
    enum class Field { other, type, product, time, error, bids, asks, changes };
    enum class Kind { root, other, bids, asks, changes, bid_row, ask_row, change_row };
    struct Frame {
        Kind kind{Kind::other};
        Field field{Field::other};
        unsigned columns{};
        bool valid{true};
        Level2Update level{BookSide::bid, 0, 0};
    };
    static Field field(std::string_view name) noexcept {
        if (name == "type") return Field::type;
        if (name == "product_id") return Field::product;
        if (name == "time") return Field::time;
        if (name == "message") return Field::error;
        if (name == "bids") return Field::bids;
        if (name == "asks") return Field::asks;
        if (name == "changes") return Field::changes;
        return Field::other;
    }
    Text* text(Field f) noexcept {
        switch (f) {
            case Field::type: return &type;
            case Field::product: return &product;
            case Field::time: return &time;
            case Field::error: return &error;
            default: return nullptr;
        }
    }
    Array* array(Field f) noexcept {
        switch (f) {
            case Field::bids: return &bids;
            case Field::asks: return &asks;
            case Field::changes: return &changes;
            default: return nullptr;
        }
    }
    Array* array(Kind kind) noexcept {
        if (kind == Kind::bids || kind == Kind::bid_row) return &bids;
        if (kind == Kind::asks || kind == Kind::ask_row) return &asks;
        if (kind == Kind::changes || kind == Kind::change_row) return &changes;
        return nullptr;
    }
    static bool row(Kind kind) noexcept {
        return kind == Kind::bid_row || kind == Kind::ask_row || kind == Kind::change_row;
    }
    void wrong_root_value(Field f) {
        if (auto* value = text(f)) { value->present = true; value->valid = false; }
        if (auto* value = array(f)) { value->present = true; value->valid = false; }
    }
    bool begin(bool is_object) {
        if (depth_ == frames_.size()) return false;
        Frame next;
        if (!depth_) {
            object_ = is_object;
            next.kind = is_object ? Kind::root : Kind::other;
        } else {
            auto& parent = frames_[depth_ - 1];
            if (parent.kind == Kind::root) {
                wrong_root_value(parent.field);
                if (auto* value = array(parent.field); value && !is_object) {
                    *value = {true, true};
                    if (parent.field == Field::changes) { next.kind = Kind::changes; update_levels.clear(); }
                    else {
                        const auto side = parent.field == Field::bids ? BookSide::bid : BookSide::ask;
                        next.kind = side == BookSide::bid ? Kind::bids : Kind::asks;
                        // Duplicate JSON keys follow the old DOM's last-value rule.
                        std::erase_if(snapshot_levels, [side](const auto& level) { return level.side == side; });
                    }
                }
            } else if (parent.kind == Kind::bids || parent.kind == Kind::asks || parent.kind == Kind::changes) {
                if (is_object) array(parent.kind)->valid = false;
                else {
                    next.kind = parent.kind == Kind::bids ? Kind::bid_row : parent.kind == Kind::asks ? Kind::ask_row : Kind::change_row;
                    next.level.side = parent.kind == Kind::asks ? BookSide::ask : BookSide::bid;
                }
            } else if (row(parent.kind)) {
                parent.valid = false; ++parent.columns;
            }
        }
        frames_[depth_++] = next;
        return true;
    }
    bool end() {
        if (!depth_) return false;
        const auto& current = frames_[--depth_];
        if (row(current.kind)) {
            const unsigned expected = current.kind == Kind::change_row ? 3 : 2;
            if (!current.valid || current.columns != expected) array(current.kind)->valid = false;
            else if (current.kind == Kind::change_row) update_levels.push_back(current.level);
            else snapshot_levels.push_back(current.level);
        }
        return true;
    }
    bool scalar(const std::string* value) {
        if (!depth_) return true; // A scalar root is rejected by object_.
        auto& current = frames_[depth_ - 1];
        if (current.kind == Kind::root) {
            wrong_root_value(current.field);
            if (auto* target = text(current.field); target && value) {
                target->value.assign(*value); target->valid = true;
            }
        } else if (row(current.kind)) {
            const auto column = current.columns++;
            if (!value) current.valid = false;
            else if (current.kind == Kind::change_row && column == 0) {
                if (*value == "buy") current.level.side = BookSide::bid;
                else if (*value == "sell") current.level.side = BookSide::ask;
                else current.valid = false;
            } else {
                const auto price_column = current.kind == Kind::change_row ? 1u : 0u;
                if (column == price_column) current.valid = parse_decimal(*value, current.level.price) && current.valid;
                else if (column == price_column + 1) current.valid = parse_decimal(*value, current.level.quantity) && current.valid;
                else current.valid = false;
            }
        } else if (auto* target = array(current.kind)) target->valid = false;
        return true;
    }

    std::array<Frame, 32> frames_{};
    std::size_t depth_{};
    bool object_{};
};

} // namespace optitrade::live
