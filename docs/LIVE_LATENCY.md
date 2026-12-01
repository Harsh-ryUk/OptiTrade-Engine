# Live viewer p99 optimization

The C++ Coinbase adapter's local update-batch p99 fell **59.4%**, from
**25.333 µs to 10.291 µs**, in a controlled comparison on Apple M5.
A separately captured one-minute trace showed a **58.0%** p99 reduction.
These are parsing-and-book-update measurements; exchange-to-screen latency is
not measured by this benchmark.

## Change

The original adapter constructed a complete nlohmann JSON DOM, allocated a new
level vector, and scanned the wire text separately for nesting depth on every
message. It now uses nlohmann's SAX interface to extract typed Coinbase fields
directly into reusable vectors and strings. A fixed-size parser stack enforces
the same 32-container nesting limit during parsing, removing the extra scan.

The library still validates JSON syntax, escapes, UTF-8, numbers and trailing
content. The adapter validates the complete batch before modifying the book.
Decimal precision, ordered absolute quantities, duplicate-key last-value
semantics, full depth, capacity errors and snapshot gating remain covered.
The order-book storage and network/display behavior are unchanged.

Buffers retain their largest capacity to avoid repeated allocation. This uses
additional persistent scratch memory, especially after a large snapshot.
The adapter still allocates for JSON parser internals and new map levels;
this is not an allocation-free live-feed path.

## Controlled comparison

Same Apple M5 desktop, Apple clang 21, C++20 `-O3 -DNDEBUG`, same recorded input
and same timing harness. Seven pairs alternate baseline-first and optimized-first
order. Each process does three warmup passes and 30 measured passes. Values below
are medians of seven per-run statistics, not pooled percentiles. No sanitizer or
allocation instrumentation is present in these latency binaries.

| Local update-batch cost | DOM baseline | SAX + reused buffers | Reduction |
|---|---:|---:|---:|
| p50 | 4.125 µs | 1.667 µs | 59.6% |
| p95 | 15.166 µs | 6.084 µs | 59.9% |
| **p99** | **25.333 µs** | **10.291 µs** | **59.4%** |
| Mean | 5.573 µs | 2.241 µs | 59.8% |
| Initial full snapshot p50 | 7.622 ms | 3.395 ms | 55.5% |

The original 20-second trace contains 314 batches and 5,090 price-level changes.
There are 65,940 timed update calls per variant across seven runs, repeating
those same 314 unique batches. Every run ended with full-depth fingerprint
`f7e68377cd36c30a`.

An additional **60-second live capture** contains 934 batches and 11,391 changes.
The same seven-pair method gives:

| Local update-batch cost | DOM baseline | SAX + reused buffers | Reduction |
|---|---:|---:|---:|
| p50 | 3.167 µs | 1.291 µs | 59.2% |
| p95 | 11.959 µs | 4.875 µs | 59.2% |
| **p99** | **28.583 µs** | **12.000 µs** | **58.0%** |
| Mean | 4.514 µs | 1.845 µs | 59.1% |

This adds 196,140 timed update calls per variant, repeating 934 unique batches.
Both implementations ended with full-depth fingerprint `f3bd349ae21ee454`.

Different workloads have different batch sizes; use the before/after values for
the same trace. These repeated, warm cached traces on an unpinned desktop do not
establish a worst-case bound or sustained feed capacity. Networking/TLS, socket
buffering, UI mutex contention, recording, rendering and exchange batching are
excluded. Coinbase's 50 ms batching and the default 100 ms display interval still
contribute to the visible delay.

## Allocation evidence

A separate executable replaces `operator new` and measures allocations inside
each `consume` call on the original trace. It is not used for latency timing.

| Update-batch allocation measure | Before | After |
|---|---:|---:|
| Mean allocations | 150.21 | 14.78 |
| p50 allocations | 113 | 13 |
| p99 allocations | 662 | 37 |
| Mean bytes allocated | 6,156 | 464 |

Average allocation count fell **90.2%**. Remaining allocations include parser
scratch state and insertion of genuinely new price levels.

## Correctness and reproduction

The pre-optimization DOM adapter is frozen in
[`tests/live/dom_reference_feed.hpp`](../tests/live/dom_reference_feed.hpp) as an
independent wire-parsing oracle. Tests compare outcomes, phases, counters,
timestamps and full-depth fingerprints after every message across 2,500 generated
batches, 500 mutations, disconnects, duplicate fields, escaped strings, malformed
rows and nesting limits. Failure still clears the published book.

All 42 CTest entries pass: 690 registered cases in 41 programs plus the executable
smoke test. The parser/book tests and replay smoke also pass ASan/UBSan.
The fresh live session and its sanitizer replay are checked against an independent
Python Decimal/dictionary reconstruction; results are retained alongside the
benchmark evidence.

Commands for this workspace (the JSON include directory and raw trace are local
build artifacts):

```bash
# Same source; baseline selection only changes which adapter is instantiated.
clang++ -std=c++20 -O3 -DNDEBUG -pthread -I include -I tests/live -I build/live-vendor/json/include -DBENCHMARK_DOM_REFERENCE results/live_coinbase_p99_2026-12-01/benchmark.cpp -o build/live-p99/before-reference
clang++ -std=c++20 -O3 -DNDEBUG -pthread -I include -I tests/live -I build/live-vendor/json/include results/live_coinbase_p99_2026-12-01/benchmark.cpp -o build/live-p99/after-sax
./build/live-p99/before-reference build/coinbase-final-feed.jsonl
./build/live-p99/after-sax build/coinbase-final-feed.jsonl
```

On a fresh clone, use the JSON headers downloaded by CMake and record a new
healthy BTC-USD session. Preserve the same input, flags and alternating run order
for both binaries. To profile allocations, compile `allocation_profile.cpp` from
the same results directory with the same include paths and baseline switch.

Raw pair results, aggregate comparisons, source/input hashes and validation logs:
[`results/live_coinbase_p99_2026-12-01/`](../results/live_coinbase_p99_2026-12-01/).
