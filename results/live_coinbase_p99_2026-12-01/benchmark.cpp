// Replay microbenchmark: time the real JSON parser + full-depth book update.
// No networking, TLS, recording, rendering, UI mutex or replay pacing is timed.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>
#include "optitrade/live/coinbase_feed.hpp"

#ifdef BENCHMARK_DOM_REFERENCE
#include "dom_reference_feed.hpp"
using BenchmarkFeed = optitrade::live::test_reference::DomReferenceFeed;
#else
using BenchmarkFeed = optitrade::live::CoinbaseFeed;
#endif

using Clock = std::chrono::steady_clock;
using namespace optitrade::live;

nlohmann::json stats(std::vector<std::uint64_t> values) {
    std::sort(values.begin(), values.end());
    const auto percentile = [&](std::size_t p) { return values[(values.size() * p + 99) / 100 - 1]; };
    const auto total = std::accumulate(values.begin(), values.end(), std::uint64_t{});
    return {{"samples", values.size()}, {"mean_ns", static_cast<double>(total) / static_cast<double>(values.size())},
        {"p50_ns", percentile(50)}, {"p95_ns", percentile(95)}, {"p99_ns", percentile(99)},
        {"max_ns", values.back()}};
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream input(argv[1]);
    if (!input) return 2;
    std::vector<std::string> messages;
    for (std::string line; std::getline(input, line);) messages.push_back(std::move(line));
    if (messages.empty()) return 2;
    std::vector<std::uint64_t> snapshots, updates, quantities;
    std::uint64_t final_digest = 0, per_pass_updates = 0, per_pass_levels = 0;
    constexpr unsigned warmups = 3, passes = 30;
    for (unsigned pass = 0; pass < warmups + passes; ++pass) {
        BenchmarkFeed feed("BTC-USD");
        feed.connected(1);
        std::uint64_t now = 2;
        for (const auto& message : messages) {
            const auto before_levels = feed.stats().level_updates;
            const auto begin = Clock::now();
            const auto outcome = feed.consume(message, now++);
            const auto end = Clock::now();
            if (outcome == FeedOutcome::fatal || outcome == FeedOutcome::resync)
                throw std::runtime_error("Input did not produce a healthy book");
            if (pass >= warmups) {
                const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count());
                if (outcome == FeedOutcome::snapshot) snapshots.push_back(ns);
                if (outcome == FeedOutcome::update) {
                    updates.push_back(ns);
                    quantities.push_back(feed.stats().level_updates - before_levels);
                }
            }
        }
        if (pass == 0) final_digest = feed.book().digest();
        if (feed.book().digest() != final_digest) throw std::runtime_error("Replay digest changed");
        per_pass_updates = feed.stats().batches;
        per_pass_levels = feed.stats().level_updates;
    }
    const auto total_ns = std::accumulate(updates.begin(), updates.end(), std::uint64_t{});
    const auto total_levels = std::accumulate(quantities.begin(), quantities.end(), std::uint64_t{});
    nlohmann::json result = {{"product", "BTC-USD"}, {"input", argv[1]}, {"warmup_passes", warmups},
        {"measured_passes", passes}, {"batches_per_pass", per_pass_updates}, {"changes_per_pass", per_pass_levels},
        {"update_batch", stats(updates)}, {"initial_snapshot", stats(snapshots)},
        {"amortized_ns_per_level_change", static_cast<double>(total_ns) / static_cast<double>(total_levels)},
        {"processing_only_batches_per_second", 1e9 * static_cast<double>(updates.size()) / static_cast<double>(total_ns)},
        {"book_digest_decimal", final_digest},
        {"scope", "steady_clock duration of CoinbaseFeed::consume: JSON parse, decimal conversion, validation, full-depth map changes, statistics and allocations"},
        {"excluded", "network/TLS, socket buffering, UI mutex contention, recording, rendering and exchange batching"},
        {"method", "Release -O3 -DNDEBUG, warm cached repetition of one 20-second real feed trace; unpinned desktop; not independent live samples or a capacity/load test"}};
    std::cout << result.dump(2) << '\n';
}
