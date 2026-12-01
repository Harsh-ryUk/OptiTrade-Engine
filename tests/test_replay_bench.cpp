// Exercise the benchmark's actual replay/validation path, including the digest
// used to reject fast but incomplete comparisons.
#define main ot_replay_bench_main
#include "../apps/ot_replay_bench.cpp"
#undef main

#include <array>
#include "check.hpp"
#include "optitrade/itch/encoder.hpp"

namespace {

template <class M>
void append(std::vector<std::byte>& feed, const M& message) {
    std::array<std::byte, 64> bytes{};
    const auto n = itch::encode_framed(message, bytes);
    OT_CHECK(n != 0);
    feed.insert(feed.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n));
}

std::vector<std::byte> deep_feed() {
    std::vector<std::byte> feed;
    itch::StockDirectory directory{}; directory.h.locate = 1; directory.symbol = Symbol("AAPL");
    append(feed, directory);
    for (OrderRef ref = 1; ref <= 20; ++ref) {
        itch::AddOrder add{}; add.h.locate = 1; add.ref = ref; add.side = Side::buy;
        add.shares = 10; add.price = static_cast<Price>(ref) * 100;
        append(feed, add);
    }
    itch::OrderDelete remove{}; remove.ref = 20; append(feed, remove);
    return feed;
}

}  // namespace

OT_TEST(replay_digest_is_identical_for_full_tiny_and_zero_inline_caches) {
    const auto feed = deep_feed();
    const Result full = run(Mode::books, feed.data(), feed.size(), 64, 32, 0);
    OT_CHECK_EQ(full.messages, std::uint64_t{22});
    OT_CHECK_EQ(full.refused, std::uint64_t{0});
    for (const std::size_t levels : {std::size_t{0}, std::size_t{1}, std::size_t{4}}) {
        for (const std::size_t ahead : {std::size_t{0}, std::size_t{16}}) {
            const Result small = run(Mode::books, feed.data(), feed.size(), 64, levels, ahead);
            OT_CHECK_EQ(small.checksum, full.checksum);
            OT_CHECK_EQ(small.refused, std::uint64_t{0});
            OT_CHECK_EQ(small.overflows, std::uint64_t{0});
            OT_CHECK_EQ(small.messages, full.messages);
        }
    }
}

OT_TEST(replay_distinguishes_malformed_payloads_from_unsupported_message_types) {
    std::vector<std::byte> feed{std::byte{0}, std::byte{1}, std::byte{'H'}};
    Result r = run(Mode::books, feed.data(), feed.size(), 16, 1, 0);
    OT_CHECK_EQ(r.messages, std::uint64_t{1});
    OT_CHECK_EQ(r.decode_errors, std::uint64_t{0});  // unsupported types are explicitly skipped
    feed.back() = std::byte{'A'};  // a supported Add with a truncated body
    r = run(Mode::books, feed.data(), feed.size(), 16, 1, 0);
    OT_CHECK_EQ(r.decode_errors, std::uint64_t{1});
    OT_CHECK_EQ(r.trailing_bytes, std::size_t{0});  // frame is intact; payload is malformed
    feed.pop_back();
    r = run(Mode::books, feed.data(), feed.size(), 16, 1, 0);
    OT_CHECK_EQ(r.messages, std::uint64_t{0});
    OT_CHECK_EQ(r.trailing_bytes, std::size_t{2});
}

OT_TEST(replay_reports_actual_capacity_and_numeric_failures) {
    const auto feed = deep_feed();
    const Result small = run(Mode::books, feed.data(), feed.size(), 2, 1, 0);
    OT_CHECK(small.refused > 0);
    std::vector<std::byte> overflow;
    itch::AddOrder add{}; add.h.locate = 1; add.side = Side::buy; add.price = 100;
    add.ref = 1; add.shares = UINT32_MAX; append(overflow, add);
    add.ref = 2; add.shares = 1; append(overflow, add);
    const Result numeric = run(Mode::books, overflow.data(), overflow.size(), 16, 1, 0);
    OT_CHECK_EQ(numeric.refused, std::uint64_t{1});
    OT_CHECK_EQ(numeric.overflows, std::uint64_t{1});
}

OT_TEST_MAIN()
