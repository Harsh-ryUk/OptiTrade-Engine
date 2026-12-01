# Retaining full depth and measuring the cost

`MarketBooks` now retains every representable price level for every accepted
order. `max_levels_per_side` and CLI `--levels`/`--book-levels` size the fast array
cache; they no longer cap reconstructed depth. A shared, preallocated AVL arena
holds deeper levels and promotes them when cached levels disappear.

**Measurement limits:** the new performance results below use synthetic traffic
on an unpinned Apple M5. They do not replace the historical M1/Nasdaq numbers.
The full Nasdaq file was unavailable for those synthetic measurements. It has
since been [rerun successfully](NASDAQ_RERUN.md): 268.7 million messages, zero
capacity refusals and zero depth overflows.
Lossless storage adds **48 bytes per `max_orders` arena slot** on this build:
384 MiB per book set at 8,388,608 orders. The backtester owns two sets. This is a
correctness/memory trade-off, not a claim that memory consumption improved.

## What changed

With a one-level bid ladder, the sequence `add 100; add 101; delete 101` used to
leave the ladder empty while the order at 100 remained live. Successful eviction
returned `Applied::ok`, so engine/backtest error counters could all remain zero.
The original differential reference mirrored that lossy policy.

The same sequence now ends with bid 100 and its original quantity. The full
ladder includes both prices before deletion, and the reference model retains all
prices in unbounded `std::map`s, independently of cache size. Level ids survive
cache/tree moves; reductions, same-price additions and replacements include all
orders at the price. Even a zero-sized array cache reconstructs the complete book.

Every level contains at least one live order. Reserving `max_orders` arena nodes
therefore bounds storage for all accepted orders across every instrument, without
heap allocation during order processing. Order-table exhaustion, allocation
failure and aggregate quantities beyond `Qty` remain explicit errors; such runs
must not be presented as complete.

The simulator's request report budget now uses
`min(request shares, books.max_orders) + 2`, independent of array cache size.
Every fill consumes at least one share and every level needs at least one market
order, so the bound remains valid if depth changes before the request arrives.
Large requests can be refused conservatively when the report queue is too small.
The regression walks 250 levels with a one-level cache without dropping reports.

## Performance work

A three-second local sampling profile identified level removal/insertion during
ITCH replacements as a substantial remaining cost. The measured implementation:

* Resizes same-price ITCH replacements in place, preserving the level's aggregate
  order count. Numeric overflow falls back to the checked remove/add behavior.
  Simulator OUCH replacements still lose queue priority.
* Reserves new order records with one hash probe and extracts deleted records
  with one probe, instead of repeating lookups.
* Routes engine callbacks using the locate resolved by the book update, rather
  than looking up the same order before applying it. Corrupt header locates still
  cannot redirect the callback.

Scan windows of 2, 4 and 16 and early equality checks did not consistently improve
both workloads; the existing eight-level search window was retained.

## Measured results, 1 December 2026

Baseline: `32f5092fced780cf6b77f7683ab30caf31a481c2`. Candidate: this change.
Both use Apple Clang 21, C++20, `-O3 -DNDEBUG -pthread`, on the same unpinned
Apple M5/macOS host. Each binary gets one discarded warm-up, followed by seven
measured runs in alternating baseline/candidate order. Generation, construction,
and final-book digest calculation are outside the timed replay loop.

The deep fixture has seed 42, 64 instruments, 128 levels per side, 16,384 live
orders and 2,016,449 total messages (2,000,000 flow messages). It is 67,172,921 bytes.
70% of updates select the best eight prices and 30% select the whole ladder;
45% of flow choices are same-price replacements. This workload intentionally
exercises the optimization and is not a model of all real market traffic.

| Replay configuration | Baseline median | Candidate median | Throughput gain |
|---|---:|---:|---:|
| Decode + books, no prefetch | 58.058 ns/msg, 17.22 M/s | 42.814 ns/msg, 23.36 M/s | **35.6%** |
| Decode + books, prefetch 16 messages ahead | 59.439 ns/msg, 16.82 M/s | 45.231 ns/msg, 22.11 M/s | **31.4%** |

Both versions use a 256-level cache for this performance comparison, large enough
to represent the fixture without loss in the baseline. Every replay has zero
refusals, overflows, malformed messages or trailing bytes, and the final-book
digest is identical. The comparison script refuses to report timings as a valid
comparison if outcomes differ or any input/book errors occur.

The existing eight-symbol strategy workload did **not** show a material speedup:

| Strategy | Baseline median ns/msg | Candidate median ns/msg | Throughput change |
|---|---:|---:|---:|
| Imbalance taker | 50.690 | 51.111 | -0.8% |
| Microprice maker | 46.708 | 46.444 | +0.6% |
| EMA crossover | 42.900 | 43.173 | -0.6% |

These changes overlap normal run variation on this host. No improvement in tail
latency or real-day replay throughput is claimed.

Raw runs, CSV/JSON summaries, input hash, compiler flags and library source hashes
are in [`results/book_completeness_2026-12-01/`](../results/book_completeness_2026-12-01/).

## Correctness checks

| Evidence | Result |
|---|---|
| Release build, warnings treated as errors | All 46 executables built; 39 test programs passed, 671 registered cases |
| ASan + UBSan | Book completeness, book differential, hash-map differential, engine, simulator, replay benchmark and deterministic book fuzz smoke passed |
| Allocation counter | Deep-level spill and promotion allocate nothing after directory initialization |
| Full fixture, caches 0/1/4/8/32/256, prefetch 0/16 | All 12 outcomes match digest `ced3f737eb21f5fb`; zero refusals/overflows/decode errors |
| Synthetic backtests, seed 42, 8 symbols, 200,000 flow messages | All three published strategy digests unchanged |
| Coverage-guided libFuzzer | Not rerun locally: this Xcode installation lacks `libclang_rt.fuzzer_osx.a`; the deterministic fuzz body passed under ASan/UBSan |

The local build used Clang directly because CMake/Ninja were unavailable. Linux
GCC, Linux Clang and ThreadSanitizer are covered by the subsequent successful
[CI workflow](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/runs/46611404438)
on the pushed commit.

## Reproduce the comparison

Prerequisites: CMake 3.22+, Ninja, a C++20 GCC/Clang compiler, Python 3 and Git.
Run from the repository root. Both replay binaries below deliberately use the
same current benchmark harness against different library headers.

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release

mkdir -p build/benchmark-baseline
git archive 32f5092fced780cf6b77f7683ab30caf31a481c2 include |
    tar -x -C build/benchmark-baseline
c++ -std=c++20 -O3 -DNDEBUG -pthread -Ibuild/benchmark-baseline/include \
    apps/ot_bench.cpp -o build/benchmark-baseline/ot_bench
c++ -std=c++20 -O3 -DNDEBUG -pthread -Ibuild/benchmark-baseline/include \
    apps/ot_replay_bench.cpp -o build/benchmark-baseline/ot_replay_bench

python3 tools/generate_benchmark_feed.py build/deep.itch --messages 2000000
python3 scripts/compare_benchmarks.py \
    --baseline build/benchmark-baseline/ot_bench \
    --candidate build/release/ot_bench --runs 7 --out build/comparison/engine
python3 scripts/compare_benchmarks.py --kind replay \
    --baseline build/benchmark-baseline/ot_replay_bench \
    --candidate build/release/ot_replay_bench --file build/deep.itch \
    --runs 7 --out build/comparison/replay
```

`ot_replay_bench --json` emits JSON lines for every pass and returns a nonzero
status on refused updates, lost depth, malformed supported messages or incomplete
frames. Its `checksum` fingerprints complete final ladders outside the timed
region. On Linux, use an otherwise idle, isolated core before quoting tail latency.
