// Separate from latency timing: replacing operator new adds its own overhead.
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <numeric>
#include <string>
#include <vector>
#include "optitrade/live/coinbase_feed.hpp"

#ifdef BENCHMARK_DOM_REFERENCE
#include "dom_reference_feed.hpp"
using BenchmarkFeed = optitrade::live::test_reference::DomReferenceFeed;
#else
using BenchmarkFeed = optitrade::live::CoinbaseFeed;
#endif

namespace {
bool measuring = false;
std::size_t calls = 0, bytes = 0;
}
void* operator new(std::size_t n) {
    if (measuring) { ++calls; bytes += n; }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream in(argv[1]);
    if (!in) return 2;
    BenchmarkFeed feed("BTC-USD");
    feed.connected(1);
    std::vector<std::size_t> counts, sizes;
    for (std::string line; std::getline(in, line);) {
        calls = bytes = 0;
        measuring = true;
        const auto outcome = feed.consume(line, 2);
        measuring = false;
        if (outcome == optitrade::live::FeedOutcome::update) {
            counts.push_back(calls); sizes.push_back(bytes);
        }
        if (outcome == optitrade::live::FeedOutcome::resync || outcome == optitrade::live::FeedOutcome::fatal) return 1;
    }
    if (counts.empty()) return 2;
    std::sort(counts.begin(), counts.end());
    nlohmann::json result = {{"batches", counts.size()},
        {"mean_allocations_per_batch", static_cast<double>(std::accumulate(counts.begin(), counts.end(), std::size_t{})) / static_cast<double>(counts.size())},
        {"p50_allocations_per_batch", counts[(counts.size() + 1) / 2 - 1]},
        {"p99_allocations_per_batch", counts[(counts.size() * 99 + 99) / 100 - 1]},
        {"mean_allocated_bytes_per_batch", static_cast<double>(std::accumulate(sizes.begin(), sizes.end(), std::size_t{})) / static_cast<double>(sizes.size())},
        {"book_digest_decimal", feed.book().digest()}};
    std::cout << result.dump(2) << '\n';
}
