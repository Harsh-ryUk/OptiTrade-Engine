#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace optitrade::live {

using Units = std::uint64_t;
inline constexpr Units kScale = 100'000'000;
inline constexpr unsigned kDecimals = 8;

// Coinbase transmits prices and quantities as decimal strings. Preserve all
// eight decimals, including satoshis, without passing through floating point.
// Excess trailing zeros are harmless; excess nonzero precision is refused.
inline bool parse_decimal(std::string_view text, Units& result) noexcept {
    if (text.empty() || text.front() < '0' || text.front() > '9') return false;
    Units whole = 0, fraction = 0;
    unsigned decimals = 0;
    bool dot = false, fraction_digit = false;
    constexpr Units limit = std::numeric_limits<Units>::max();
    for (const char c : text) {
        if (c == '.' && !dot) { dot = true; continue; }
        if (c < '0' || c > '9') return false;
        const Units digit = static_cast<Units>(c - '0');
        if (!dot) {
            if (whole > (limit - digit) / 10) return false;
            whole = whole * 10 + digit;
        } else {
            fraction_digit = true;
            if (decimals < kDecimals) { fraction = fraction * 10 + digit; ++decimals; }
            else if (digit != 0) return false;
        }
    }
    if (dot && !fraction_digit) return false;
    while (decimals++ < kDecimals) fraction *= 10;
    if (whole > (limit - fraction) / kScale) return false;
    result = whole * kScale + fraction;
    return true;
}

inline std::string format_decimal(Units value, unsigned min_decimals = 0) {
    min_decimals = min_decimals > kDecimals ? kDecimals : min_decimals;
    std::string result = std::to_string(value / kScale);
    std::string fraction = std::to_string(value % kScale + kScale).substr(1);
    while (fraction.size() > min_decimals && fraction.back() == '0') fraction.pop_back();
    if (!fraction.empty()) result += "." + fraction;
    return result;
}

}  // namespace optitrade::live
