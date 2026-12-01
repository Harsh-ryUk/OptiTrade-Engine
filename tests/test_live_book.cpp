#include <array>
#include <limits>
#include "check.hpp"
#include "optitrade/live/level2_book.hpp"

using namespace optitrade::live;

OT_TEST(decimal_exact_precision_and_overflow) {
    Units out = 7;
    OT_CHECK(parse_decimal("0.00000001", out)); OT_CHECK_EQ(out, 1u);
    OT_CHECK(parse_decimal("12345.67890123", out)); OT_CHECK_EQ(out, 1'234'567'890'123ull);
    OT_CHECK(parse_decimal("1.0000000000", out)); OT_CHECK_EQ(out, kScale);
    OT_CHECK(parse_decimal("184467440737.09551615", out)); OT_CHECK_EQ(out, std::numeric_limits<Units>::max());
    for (const auto text : {"", "-1", "+1", ".1", "1.", "1e3", " 1", "1.1.1", "0.000000001", "184467440737.09551616", "999999999999999999999999"}) {
        out = 7; OT_CHECK(!parse_decimal(text, out)); OT_CHECK_EQ(out, 7u);
    }
}
OT_TEST(decimal_round_trip_extremes) {
    for (const Units value : {Units{0}, Units{1}, kScale, Units{12'345'678'901}, std::numeric_limits<Units>::max()}) {
        Units out{}; OT_CHECK(parse_decimal(format_decimal(value), out)); OT_CHECK_EQ(out, value);
    }
    OT_CHECK_EQ(format_decimal(1, 8), "0.00000001");
    OT_CHECK_EQ(format_decimal(kScale, 2), "1.00");
}
OT_TEST(l2_snapshot_sorting_and_absolute_updates) {
    Level2Book book;
    const std::array initial{Level2Update{BookSide::bid, 99, 8}, Level2Update{BookSide::ask, 102, 9},
        Level2Update{BookSide::bid, 100, 7}, Level2Update{BookSide::ask, 101, 6}};
    OT_CHECK_EQ(book.update(initial), BookResult::awaiting_snapshot);
    OT_CHECK_EQ(book.snapshot(initial), BookResult::ok);
    const auto bids = book.top(BookSide::bid, 1), asks = book.top(BookSide::ask, 1);
    OT_CHECK_EQ(bids.front().price, 100u);
    OT_CHECK_EQ(asks.front().price, 101u);
    const std::array changes{Level2Update{BookSide::bid, 100, 2}, Level2Update{BookSide::bid, 99, 0}};
    OT_CHECK_EQ(book.update(changes), BookResult::ok);
    OT_CHECK_EQ(Units(book.best(BookSide::bid)->quantity), 2u);
    OT_CHECK_EQ(book.depth(BookSide::bid), 1u);
}
OT_TEST(l2_full_depth_survives_display_window) {
    Level2Book book;
    std::vector<Level2Update> levels;
    for (Units price = 1; price <= 1000; ++price) levels.push_back({BookSide::bid, price, price});
    levels.push_back({BookSide::ask, 1001, 1});
    OT_CHECK_EQ(book.snapshot(levels), BookResult::ok);
    OT_CHECK_EQ(book.top(BookSide::bid, 10).size(), 10u);
    OT_CHECK_EQ(book.depth(BookSide::bid), 1000u);
    levels.clear();
    for (Units price = 1000; price > 1; --price) levels.push_back({BookSide::bid, price, 0});
    OT_CHECK_EQ(book.update(levels), BookResult::ok);
    OT_CHECK_EQ(Units(book.best(BookSide::bid)->price), 1u);
}
OT_TEST(l2_validates_crossing_after_entire_batch) {
    Level2Book book;
    const std::array initial{Level2Update{BookSide::bid, 100, 1}, Level2Update{BookSide::ask, 101, 1}};
    OT_CHECK_EQ(book.snapshot(initial), BookResult::ok);
    const std::array changes{Level2Update{BookSide::bid, 102, 1}, Level2Update{BookSide::ask, 101, 0}, Level2Update{BookSide::ask, 103, 1}};
    OT_CHECK_EQ(book.update(changes), BookResult::ok);
    OT_CHECK_EQ(Units(book.best(BookSide::bid)->price), 102u);
}
OT_TEST(l2_invalid_and_capacity_clear_published_book) {
    const std::array initial{Level2Update{BookSide::bid, 100, 1}, Level2Update{BookSide::ask, 101, 1}};
    Level2Book book(1);
    OT_CHECK_EQ(book.snapshot(initial), BookResult::ok);
    const std::array too_deep{Level2Update{BookSide::bid, 99, 1}};
    OT_CHECK_EQ(book.update(too_deep), BookResult::capacity);
    OT_CHECK(!book.ready()); OT_CHECK(book.top(BookSide::bid, 10).empty());
    OT_CHECK_EQ(book.snapshot(initial), BookResult::ok);
    const std::array crossed{Level2Update{BookSide::bid, 100, 0}, Level2Update{BookSide::bid, 101, 1}};
    OT_CHECK_EQ(book.update(crossed), BookResult::crossed); OT_CHECK(!book.ready());
    const std::array bad{Level2Update{BookSide::bid, 0, 1}};
    OT_CHECK_EQ(book.snapshot(bad), BookResult::invalid_price); OT_CHECK(!book.ready());
}
OT_TEST(l2_repeated_price_last_value_wins_and_resnapshot_replaces) {
    Level2Book book;
    const std::array initial{Level2Update{BookSide::bid, 100, 1}, Level2Update{BookSide::bid, 100, 7}, Level2Update{BookSide::ask, 101, 1}};
    OT_CHECK_EQ(book.snapshot(initial), BookResult::ok); OT_CHECK_EQ(Units(book.best(BookSide::bid)->quantity), 7u);
    const std::array fresh{Level2Update{BookSide::bid, 90, 1}, Level2Update{BookSide::ask, 91, 1}};
    OT_CHECK_EQ(book.snapshot(fresh), BookResult::ok);
    OT_CHECK_EQ(book.depth(BookSide::bid), 1u); OT_CHECK_EQ(Units(book.best(BookSide::bid)->price), 90u);
    book.invalidate(); OT_CHECK(!book.best(BookSide::bid));
}
OT_TEST(l2_digest_covers_deep_levels_and_is_order_independent) {
    const std::array levels{Level2Update{BookSide::bid, 100, 1}, Level2Update{BookSide::bid, 90, 2}, Level2Update{BookSide::ask, 101, 3}};
    const std::array reversed{levels[2], levels[1], levels[0]};
    Level2Book a, b;
    OT_CHECK_EQ(a.snapshot(levels), BookResult::ok); OT_CHECK_EQ(b.snapshot(reversed), BookResult::ok);
    const auto before = a.digest(); OT_CHECK_EQ(before, b.digest());
    const std::array change{Level2Update{BookSide::bid, 90, 4}};
    OT_CHECK_EQ(a.update(change), BookResult::ok);
    OT_CHECK(a.top(BookSide::bid, 1) == b.top(BookSide::bid, 1));
    OT_CHECK(a.digest() != b.digest());
    OT_CHECK_EQ(a.snapshot(levels), BookResult::ok); OT_CHECK_EQ(a.digest(), before);
    a.invalidate(); OT_CHECK(a.digest() != before);
}
OT_TEST_MAIN()
