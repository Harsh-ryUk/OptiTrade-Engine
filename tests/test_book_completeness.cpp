#include <array>
#include <cstdint>
#include <iterator>
#include <map>
#include <vector>

#include "check.hpp"
#include "optitrade/book/market_books.hpp"
#include "optitrade/core/rng.hpp"

using namespace optitrade;
using book::Applied;
using book::MarketBooks;

namespace {

itch::AddOrder add(OrderRef ref, Side side, Price price, Qty qty = 10, Locate loc = 1) {
    itch::AddOrder m{};
    m.h.locate = loc;
    m.ref = ref;
    m.side = side;
    m.price = price;
    m.shares = qty;
    return m;
}

itch::OrderDelete del(OrderRef ref) { itch::OrderDelete m{}; m.ref = ref; return m; }

void expect_prices(const MarketBooks& books, Side side, const std::vector<Price>& prices) {
    const auto* b = books.book(1);
    OT_CHECK(b != nullptr);
    if (b == nullptr) return;
    OT_CHECK_EQ(b->depth(side), prices.size());
    for (std::size_t i = 0; i < prices.size(); ++i) OT_CHECK_EQ(b->level(side, i).price, prices[i]);
}

}  // namespace

OT_TEST(deleting_the_best_price_restores_previously_displaced_levels) {
    for (const Side side : {Side::buy, Side::sell}) {
        MarketBooks books({32, 1, 16});
        const Price old = side == Side::buy ? 100 : 110;
        const Price better = side == Side::buy ? 101 : 109;
        OT_CHECK_EQ(books.on(add(1, side, old)), Applied::ok);
        OT_CHECK_EQ(books.on(add(2, side, better)), Applied::ok);
        expect_prices(books, side, {better, old});
        OT_CHECK_EQ(books.overflows(), std::uint64_t{0});
        OT_CHECK_EQ(books.pooled_levels(), std::size_t{1});
        OT_CHECK_EQ(books.on(del(2)), Applied::ok);
        expect_prices(books, side, {old});
        const auto best = books.book(1)->best(side);
        OT_CHECK(best.has_value());
        if (best) OT_CHECK_EQ(best->qty, Qty{10});
        OT_CHECK_EQ(books.pooled_levels(), std::size_t{0});
    }
}

OT_TEST(deep_orders_keep_their_full_quantities_through_promotion_and_replacement) {
    MarketBooks books({32, 1, 16});
    OT_CHECK_EQ(books.on(add(1, Side::buy, 100, 10)), Applied::ok);
    OT_CHECK_EQ(books.on(add(2, Side::buy, 101, 20)), Applied::ok);
    OT_CHECK_EQ(books.on(add(3, Side::buy, 100, 30)), Applied::ok);
    OT_CHECK_EQ(books.book(1)->qty_at(Side::buy, 100), Qty{40});
    itch::OrderCancel cancel{}; cancel.ref = 1; cancel.shares = 4;
    OT_CHECK_EQ(books.on(cancel), Applied::ok);
    itch::OrderReplace replace{}; replace.old_ref = 2; replace.new_ref = 4; replace.price = 99; replace.shares = 5;
    OT_CHECK_EQ(books.on(replace), Applied::ok);
    expect_prices(books, Side::buy, {100, 99});
    const auto promoted = books.book(1)->best(Side::buy);
    OT_CHECK(promoted.has_value());
    if (promoted) {
        OT_CHECK_EQ(promoted->qty, Qty{36});
        OT_CHECK_EQ(promoted->orders, std::uint32_t{2});
    }
    OT_CHECK_EQ(books.on(del(1)), Applied::ok);
    OT_CHECK_EQ(books.book(1)->qty_at(Side::buy, 100), Qty{30});
    OT_CHECK_EQ(books.on(del(3)), Applied::ok);
    expect_prices(books, Side::buy, {99});
    const auto final = books.book(1)->best(Side::buy);
    OT_CHECK(final.has_value());
    if (final) OT_CHECK_EQ(final->qty, Qty{5});
}

OT_TEST(the_shared_arena_handles_all_orders_with_no_inline_cache_and_reuses_nodes) {
    MarketBooks books({64, 0, 16});
    for (int round = 0; round < 3; ++round) {
        for (OrderRef ref = 1; ref <= 64; ++ref) {
            OT_CHECK_EQ(books.on(add(ref, ref % 2 ? Side::buy : Side::sell,
                                     static_cast<Price>(ref), 10, static_cast<Locate>(ref % 3))), Applied::ok);
        }
        OT_CHECK_EQ(books.pooled_levels(), std::size_t{64});
        OT_CHECK_EQ(books.overflows(), std::uint64_t{0});
        for (OrderRef ref = 1; ref <= 64; ++ref) OT_CHECK_EQ(books.on(del(ref)), Applied::ok);
        OT_CHECK_EQ(books.pooled_levels(), std::size_t{0});
        OT_CHECK_EQ(books.live_orders(), std::size_t{0});
    }
}

OT_TEST(same_price_replaces_preserve_other_orders_and_report_numeric_overflow) {
    for (const std::size_t cache : {std::size_t{0}, std::size_t{1}, std::size_t{8}}) {
        MarketBooks books({32, cache, 16});
        books.on(add(1, Side::buy, 100, 10));
        books.on(add(2, Side::buy, 100, 20));
        books.on(add(3, Side::buy, 110, 5));
        itch::OrderReplace replace{}; replace.old_ref = 1; replace.new_ref = 4;
        replace.price = 100; replace.shares = 30;
        OT_CHECK_EQ(books.on(replace), Applied::ok);
        OT_CHECK(books.order(1) == nullptr);
        OT_CHECK_EQ(books.order(4)->qty, Qty{30});
        OT_CHECK_EQ(books.book(1)->qty_at(Side::buy, 100), Qty{50});
        OT_CHECK_EQ(books.book(1)->level(Side::buy, 1).orders, std::uint32_t{2});
        replace.old_ref = 4; replace.new_ref = 5; replace.shares = UINT32_MAX;
        OT_CHECK_EQ(books.on(replace), Applied::capacity);
        OT_CHECK_EQ(books.book(1)->qty_at(Side::buy, 100), Qty{20});
        OT_CHECK_EQ(books.book(1)->level(Side::buy, 1).orders, std::uint32_t{1});
        OT_CHECK_EQ(books.overflows(), std::uint64_t{1});
        OT_CHECK_EQ(books.on(del(5)), Applied::ok);  // refused quantity must not consume order 2
        OT_CHECK_EQ(books.book(1)->qty_at(Side::buy, 100), Qty{20});
    }
}

OT_TEST(full_depth_matches_an_unbounded_map_with_tiny_caches) {
    for (const std::size_t cache : {std::size_t{0}, std::size_t{1}, std::size_t{4}, std::size_t{32}}) {
        MarketBooks books({1024, cache, 16});
        Rng rng(9 + cache);
        struct Order { Side side; Price price; Qty qty; };
        std::map<OrderRef, Order> orders;
        std::array<std::map<Price, book::Level>, 2> levels;
        OrderRef next = 1;
        for (int step = 0; step < 20'000; ++step) {
            if (orders.empty() || (orders.size() < 700 && rng.chance(1, 2))) {
                const Side side = rng.chance(1, 2) ? Side::buy : Side::sell;
                const Price price = rng.range(-200, 200);
                const Qty qty = static_cast<Qty>(rng.range(1, 100));
                OT_CHECK_EQ(books.on(add(next, side, price, qty)), Applied::ok);
                orders[next++] = {side, price, qty};
                auto& lv = levels[index(side)][price];
                lv.price = price; lv.qty += qty; ++lv.orders;
            } else {
                auto it = orders.begin();
                std::advance(it, static_cast<std::ptrdiff_t>(rng.bounded(orders.size())));
                const auto [ref, order] = *it;
                auto& side = levels[index(order.side)];
                auto& lv = side.at(order.price);
                if (order.qty > 1 && rng.chance(1, 3)) {
                    itch::OrderExecuted execution{}; execution.ref = ref; execution.shares = 1;
                    OT_CHECK_EQ(books.on(execution), Applied::ok);
                    --lv.qty; --it->second.qty;
                } else {
                    OT_CHECK_EQ(books.on(del(ref)), Applied::ok);
                    lv.qty -= order.qty; --lv.orders;
                    if (lv.qty == 0) side.erase(order.price);
                    orders.erase(it);
                }
            }
            if (step % 17 != 0) continue;
            const auto* b = books.book(1);
            for (const Side side : {Side::buy, Side::sell}) {
                const auto& expected = levels[index(side)];
                OT_CHECK_EQ(b->depth(side), expected.size());
                std::size_t rank = 0;
                std::uint64_t sum = 0;
                for (const auto& [price, lv] : expected) {
                    const auto best_rank = side == Side::buy ? expected.size() - 1 - rank : rank;
                    OT_CHECK(b->level(side, best_rank) == lv);
                    OT_CHECK_EQ(b->qty_at(side, price), lv.qty);
                    sum += lv.qty; ++rank;
                }
                OT_CHECK_EQ(b->total_qty(side, 1024), sum);
                OT_CHECK(b->cached_depth(side) <= cache);
            }
            OT_CHECK_EQ(books.live_orders(), orders.size());
            OT_CHECK_EQ(books.overflows(), std::uint64_t{0});
        }
    }
}

OT_TEST_MAIN()
