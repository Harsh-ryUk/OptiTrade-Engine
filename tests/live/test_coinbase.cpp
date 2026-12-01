#include "check.hpp"
#include "optitrade/live/coinbase_feed.hpp"
#include <array>
#include <random>
#include <tuple>
#include "dom_reference_feed.hpp"
using namespace optitrade::live;
namespace {
constexpr auto snapshot = R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100.00","0.00000001"],["99","2"]],"asks":[["101.00","3"]]})";
constexpr auto update = R"({"type":"l2update","product_id":"BTC-USD","time":"2026-12-01T00:00:00Z","changes":[["buy","100","0.5"],["buy","99","0"]]})";

auto counters(const FeedStats& s) {
    return std::tuple{s.messages, s.snapshots, s.batches, s.level_updates, s.heartbeats,
        s.connections, s.disconnects, s.invalid_messages, s.ignored_before_snapshot};
}
struct Differential {
    CoinbaseFeed sax{"BTC-USD"};
    test_reference::DomReferenceFeed dom{"BTC-USD"};
    std::uint64_t now{1};
    Differential() { reset(); }
    void reset() { sax.connected(now); dom.connected(now++); consume(snapshot); }
    void consume(std::string_view wire) {
        const auto got = sax.consume(wire, now), expected = dom.consume(wire, now++);
        OT_CHECK_EQ(got, expected);
        OT_CHECK_EQ(sax.phase(), dom.phase());
        OT_CHECK_EQ(sax.book().ready(), dom.book().ready());
        OT_CHECK_EQ(sax.book().digest(), dom.book().digest());
        OT_CHECK_EQ(sax.exchange_time(), dom.exchange_time());
        OT_CHECK(counters(sax.stats()) == counters(dom.stats()));
    }
};
}
OT_TEST(coinbase_documented_snapshot_update_semantics) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1);
    OT_CHECK_EQ(feed.consume(snapshot, 2), FeedOutcome::snapshot);
    OT_CHECK_EQ(Units(feed.book().best(BookSide::bid)->quantity), 1u);
    OT_CHECK_EQ(feed.consume(update, 3), FeedOutcome::update);
    OT_CHECK_EQ(Units(feed.book().best(BookSide::bid)->quantity), kScale / 2);
    OT_CHECK_EQ(feed.book().depth(BookSide::bid), 1u);
    OT_CHECK_EQ(feed.stats().level_updates, 2u); OT_CHECK_EQ(feed.phase(), FeedPhase::live);
}
OT_TEST(coinbase_reconnect_requires_fresh_snapshot) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
    feed.disconnected("network"); OT_CHECK(!feed.book().ready());
    feed.connected(4); OT_CHECK_EQ(feed.consume(update, 5), FeedOutcome::ignored);
    OT_CHECK_EQ(feed.stats().ignored_before_snapshot, 1u); OT_CHECK(!feed.book().ready());
    OT_CHECK_EQ(feed.consume(snapshot, 6), FeedOutcome::snapshot);
    OT_CHECK_EQ(feed.stats().connections, 2u); OT_CHECK_EQ(feed.stats().disconnects, 1u);
}
OT_TEST(coinbase_malformed_batch_never_leaves_partial_book) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
    OT_CHECK_EQ(feed.consume(R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy","100","1"],["bad","99","1"]]})", 3), FeedOutcome::resync);
    OT_CHECK(!feed.book().ready()); OT_CHECK_EQ(feed.stats().invalid_messages, 1u);
    OT_CHECK_EQ(feed.consume(update, 4), FeedOutcome::ignored);
    OT_CHECK_EQ(feed.consume(snapshot, 5), FeedOutcome::snapshot);
}
OT_TEST(coinbase_bad_wire_shapes_and_precision_fail_closed) {
    for (const auto text : {"not json", "[]", "{}", R"({"type":3})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100","0.000000001"]],"asks":[]})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[[100,"1"]],"asks":[]})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100","1","extra"]],"asks":[]})"}) {
        CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
        OT_CHECK_EQ(feed.consume(text, 3), FeedOutcome::resync); OT_CHECK(!feed.book().ready());
    }
}
OT_TEST(coinbase_crossing_and_capacity_force_resync) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
    OT_CHECK_EQ(feed.consume(R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy","102","1"]]})", 3), FeedOutcome::resync);
    OT_CHECK(!feed.book().ready());
    CoinbaseFeed small("BTC-USD", 1); small.connected(1);
    OT_CHECK_EQ(small.consume(snapshot, 2), FeedOutcome::resync); OT_CHECK(!small.book().ready());
}
OT_TEST(coinbase_heartbeat_and_snapshot_timeout) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1);
    OT_CHECK(!feed.stale(10'000)); OT_CHECK(feed.stale(10'001));
    feed.consume(snapshot, 2);
    OT_CHECK_EQ(feed.consume(R"({"type":"heartbeat","product_id":"BTC-USD","sequence":1234})", 9000), FeedOutcome::heartbeat);
    OT_CHECK(!feed.stale(10002)); OT_CHECK(feed.stale(19000));
    OT_CHECK_EQ(feed.stats().heartbeats, 1u);
    feed.disconnected("gone"); OT_CHECK(!feed.stale(50000));
    CoinbaseFeed waiting("BTC-USD"); waiting.connected(1);
    waiting.consume(R"({"type":"heartbeat","product_id":"BTC-USD"})", 9999);
    OT_CHECK(waiting.stale(10001)); // Heartbeats cannot hide a missing initial snapshot.
}
OT_TEST(coinbase_unrelated_product_is_ignored) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
    OT_CHECK_EQ(feed.consume(R"({"type":"l2update","product_id":"ETH-USD","changes":[["buy","999999","1"]]})", 3), FeedOutcome::ignored);
    OT_CHECK(feed.book().ready()); OT_CHECK_EQ(feed.stats().batches, 0u);
}
OT_TEST(coinbase_subscription_error_and_nesting_guard) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1);
    OT_CHECK_EQ(feed.consume(R"({"type":"error","message":"Unknown product"})", 2), FeedOutcome::fatal);
    OT_CHECK_EQ(feed.phase(), FeedPhase::error); OT_CHECK(!feed.book().ready());
    feed.connected(3);
    const std::string deep = std::string(40, '[') + "0" + std::string(40, ']');
    OT_CHECK_EQ(feed.consume(deep, 4), FeedOutcome::resync);
    OT_CHECK_EQ(feed.consume(std::string(CoinbaseFeed::kMaxMessageBytes + 1, ' '), 5), FeedOutcome::resync);
}
OT_TEST(coinbase_sax_matches_dom_for_json_edge_cases) {
    const std::array cases{
        R"({"changes":[["buy","100","1"]],"product_id":"BTC-USD","type":"l2update"})",
        R"({"type":"l2update","type":"heartbeat","product_id":"BTC-USD"})",
        R"({"type":3,"type":"heartbeat","product_id":"BTC-USD"})",
        R"({"type":"heartbeat","type":3,"product_id":"BTC-USD"})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[null],"changes":[["buy","100","2"]]})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100","7"]],"asks":[["101","3"]],"bids":[["99","4"]]})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100","7"]],"asks":null,"asks":[["101","3"]]})",
        R"({"type":"snapshot","product_id":"BTC-USD","bids":[["100","7"]],"asks":[["101","3"]],"bids":{}})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[["b\u0075y","1\u00300","0.25"]],"ignored":{"type":"error","changes":[[]]}})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy",{},"2"]]})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy",["100"],"2"]]})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":{"buy":["100","2"]}})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[{"buy":["100","2"]}]})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy","100","2",null]]})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[],"time":{},"time":"valid"})",
        R"({"type":"l2update","product_id":"BTC-USD","changes":[],"time":null})",
        R"({"type":"l2update","product_id":"ETH-USD","changes":[["buy","bad","1"]]})",
        R"({"type":"heartbeat","product_id":"BTC-USD","time":null,"ignored":-1.5e20})",
        R"({"type":"error","message":null})", R"({"type":"error","message":"bad"})",
        R"({"type":{"type":"heartbeat"},"product_id":"BTC-USD"})",
        R"({"type":"heartbeat","product_id":null})", R"({"type":"heartbeat","product_id":"BTC-USD"} trailing)",
        "[]", "null", "true", "3", "\"string\"", "{}", "{", "[", "", "{\"type\":1e9999}"
    };
    Differential d;
    for (const auto wire : cases) { d.reset(); d.consume(wire); }
    for (unsigned nesting = 28; nesting <= 35; ++nesting) {
        d.reset();
        d.consume(std::string(R"({"type":"heartbeat","product_id":"BTC-USD","unknown":)") +
            std::string(nesting, '[') + "0" + std::string(nesting, ']') + "}");
    }
    d.reset();
    d.consume(std::string("{\"type\":\"") + static_cast<char>(0xff) + "\"}");
}
OT_TEST(coinbase_sax_matches_dom_for_generated_and_mutated_streams) {
    Differential d;
    std::mt19937_64 rng(0xC01B453);
    for (unsigned step = 0; step < 2500; ++step) {
        auto changes = nlohmann::json::array();
        for (unsigned i = 0, count = 1 + rng() % 40; i < count; ++i) {
            const bool bid = rng() % 2 == 0;
            const auto price = bid ? 1 + rng() % 100 : 101 + rng() % 100;
            const auto quantity = rng() % 10 == 0 ? 0 : rng() % kScale;
            changes.push_back({bid ? "buy" : "sell", std::to_string(price), format_decimal(quantity)});
        }
        const auto wire = nlohmann::json({{"type","l2update"},{"product_id","BTC-USD"},{"changes",changes}}).dump();
        d.consume(wire);
        if (step % 5 == 0) {
            std::string mutated = wire;
            mutated[static_cast<std::size_t>(rng() % mutated.size())] = static_cast<char>(rng() % 128);
            d.consume(mutated);
            d.reset();
        }
        if (step % 53 == 0) {
            d.sax.disconnected("test"); d.dom.disconnected("test");
            d.sax.connected(d.now); d.dom.connected(d.now++);
            d.consume(wire); // Updates before a new snapshot remain ignored.
            d.reset();
        }
    }
}
OT_TEST(coinbase_sax_reuses_batch_buffers_without_partial_publication) {
    CoinbaseFeed feed("BTC-USD"); feed.connected(1); feed.consume(snapshot, 2);
    feed.consume(update, 3);
    const auto digest = feed.book().digest();
    for (unsigned i = 0; i < 100; ++i) {
        OT_CHECK_EQ(feed.consume(update, i + 4), FeedOutcome::update);
        OT_CHECK_EQ(feed.book().digest(), digest);
    }
    OT_CHECK_EQ(feed.consume(R"({"type":"l2update","product_id":"BTC-USD","changes":[["buy","100","3"],["sell","101","-1"]]})", 200), FeedOutcome::resync);
    OT_CHECK(!feed.book().ready());
    OT_CHECK_EQ(feed.consume(snapshot, 201), FeedOutcome::snapshot);
    OT_CHECK_EQ(feed.consume(update, 202), FeedOutcome::update);
    OT_CHECK_EQ(feed.book().digest(), digest);
}
OT_TEST_MAIN()
