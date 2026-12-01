# OptiTrade

[![CI](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/workflows/ci.yml/badge.svg)](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![License: MIT](https://img.shields.io/badge/license-MIT-green)
![Tests](https://img.shields.io/badge/tests-671%20cases-brightgreen)
![Real data](https://img.shields.io/badge/real%20Nasdaq%20data-268.7M%20messages-blue)
![Replay](https://img.shields.io/badge/feed%20replay-5.2M%20msg%2Fs-blue)

A deterministic, allocation-free **trading client** in modern C++20. It consumes the real Nasdaq market data
protocol (ITCH 5.0 over MoldUDP64), maintains full-depth order books, runs strategies against them, applies
pre-trade risk limits and speaks the real order entry protocol (OUCH 4.2). A built-in exchange simulator,
capture/replay and a backtester let you test everything without a market connection.

* **Real protocols.** ITCH 5.0, OUCH 4.2 and MoldUDP64 implemented against the published specifications
  ([conformance notes](docs/PROTOCOLS.md)).
* **Allocation-free hot path.** All tables are sized at construction; a test using a replaced `operator new`
  proves message processing allocates nothing ([design](docs/DESIGN.md)).
* **Deterministic.** Integer arithmetic only. A full backtest produces the same digest on macOS (Apple clang),
  Linux gcc and Linux clang, and the repository tests that.
* **Heavily verified.** 671 test cases in 39 programs, differential and model-based tests, 4 fuzz targets,
  ASan/UBSan/TSan ([testing](docs/TESTING.md)).
* **Header-only, no dependencies** beyond the C++ standard library and POSIX sockets.

## At a glance

| | |
|---|---|
| **Real market data replayed** | 268,744,780 Nasdaq messages (one full trading day, 8,906 instruments) |
| **Real-data correctness** | 0 decode errors, 0 unknown orders, 0 duplicates, **0 live orders at the close** |
| **Feed replay** | **5.2 M messages/s** over the whole day with disk reads, **6.8 M/s** in memory |
| **Engine processing** | **70 to 82 ns** per message (book update, strategy, risk, order) |
| **Whole-day backtest** | 208 to 254 s per strategy through the full pipeline, 3 to 3.5 GB |
| **Tests** | **671 test cases**, 39 programs; unit, differential, model-based and concurrency checks |
| **Verification** | 8 CI jobs: gcc, clang, macOS, ASan+UBSan, TSan, fuzzing, cross-compiler determinism |
| **Defects fixed** | 12 found by independent review and real data, each with a regression test |

The M1 and full-day figures are historical measurements from before the lossless-depth fix.
The current implementation retains deep levels in a shared arena; the full Nasdaq day has not yet been rerun.
See [the current completeness and performance results](docs/BOOK_COMPLETENESS.md).

Every historical table, the command that reproduces it and what is **not** measured: [docs/METRICS.md](docs/METRICS.md).

## Quick start

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release

# generate a synthetic market and backtest a strategy on it
./build/release/ot_backtest --synthetic 42:8:200000 --strategy maker

# latency benchmark
./build/release/ot_bench --strategy all --messages 2000000

# live-style pipeline over loopback UDP (MoldUDP64 -> SPSC ring -> engine thread)
./build/release/ot_udp_demo --messages 100000 --rate 200000
```

| Tool | Purpose |
|---|---|
| `ot_gen` | write a deterministic synthetic ITCH capture |
| `ot_backtest` | replay a capture, a Nasdaq BinaryFILE or a synthetic market through the engine and simulator; PnL report and digest |
| `ot_bench` | tick-to-decision latency, with coordinated-omission-aware open-loop mode |
| `ot_udp_demo` | three-thread MoldUDP64 pipeline with loss injection and gap handling |
| `ot_itch_inspect` | statistics and book state for a Nasdaq ITCH file |
| `ot_replay_bench` | feed replay throughput (decode + order books) on a Nasdaq BinaryFILE |
| `scripts/linux_benchmark.sh` | pinned, multi-run latency benchmark for a Linux machine; writes a results folder |
| `ot_book_dump` | print an order-book ladder as CSV (`tools/plot_book.py` draws it) |

Presets: `dev`, `release`, `asan` (ASan + UBSan), `tsan`, `fuzz` (libFuzzer, clang).

## Architecture

```mermaid
flowchart LR
    F["ITCH 5.0 feed<br/>(MoldUDP64 or file)"] --> D["decode"]
    D --> B["MarketBooks<br/>full-depth books"]
    B --> S["Strategy"]
    S --> O["OrderManager"]
    O --> R["RiskEngine"]
    R --> G["OUCH 4.2 gateway"]
    G --> X["exchange / ExchangeSim"]
    X -- "reports, fills" --> O
```

Modules: `core` (fixed-capacity containers, SPSC ring, deterministic RNG), `itch`/`ouch`/`net` (wire formats,
MoldUDP64, UDP), `book`, `strategy` (a C++20 concept with three implementations), `risk`, `oms`, `engine`,
`sim` (exchange simulator, synthetic market), `replay` (capture files, backtester). See
[docs/DESIGN.md](docs/DESIGN.md).

## Results

All numbers below come from runs of the code in this repository.

**Latency** (Apple M1, Release, unpinned desktop, 2 M messages, 8 symbols, closed loop;
[method and caveats](docs/BENCHMARKING.md)):

| Strategy | Mean cost per message | Throughput |
|---|---:|---:|
| Imbalance taker | 81.6 ns | 12.3 M msg/s |
| Microprice maker | 78.0 ns | 12.8 M msg/s |
| EMA crossover | 70.1 ns | 14.3 M msg/s |

This is the engine's own processing time for one message, not wire-to-wire latency, and it has not been
measured on x86 or an isolated core.

**Feed replay on the real Nasdaq file** (30 December 2019, 268.7 M messages, memory-mapped, single thread, decode plus
order books): 5.2 M messages/s over the whole day including disk reads, and 6.4 to 6.8 M messages/s when the file is in
memory ([details](docs/BENCHMARKING.md#feed-replay-throughput-ot_replay_bench)). A profile-guided pass raised these from
3.7 and 4.6 M messages/s.

![Replay speedup](docs/img/replay_speedup.png)

![Latency](docs/img/latency.png)

**Backtests** on the synthetic market (seed 42, 8 symbols, 200 000 messages, 50 µs latency each way). They
show that the tooling works end to end; the market is synthetic and these are not claims about real
profitability:

| Strategy | Orders | Fills | Volume | Total PnL | Digest |
|---|---:|---:|---:|---:|---|
| Imbalance taker | 2 736 | 2 648 | 251 662 | -957.98 | `71b2bc32e2aaea05` |
| Microprice maker | 850 | 888 | 81 939 | 378.13 | `003844521f903d75` |
| EMA crossover | 2 897 | 2 832 | 276 919 | -2 654.86 | `8ae3940c57b17a0d` |

## See it run

A backtest, replaying 200 000 synthetic market messages through the engine and simulator. The digest is a
fingerprint of every order and every exchange reply and is identical on every platform:

![Backtest output](docs/img/demo_backtest.png)

Streaming the feed over UDP while dropping every 7th packet. The engine counts exactly what was lost,
cancels its orders and halts trading rather than trade on a broken book (the book errors are the direct
consequence of the missing messages):

![UDP loss demo](docs/img/demo_udp_loss.png)

The order book the engine maintains for one instrument (synthetic market):

![Order book depth](docs/img/book_depth.png)

## Real Nasdaq data

The tools were run on Nasdaq's public sample file for 30 December 2019 (`12302019.NASDAQ_ITCH50.gz`,
8.25 GB uncompressed, **268 744 780 messages, 8 906 instruments**). Raw output is in
[`results/real_data_nasdaq_2019-12-30.txt`](results/real_data_nasdaq_2019-12-30.txt).

![Real trading day](docs/img/real_day.png)

* **Decoder and order books:** zero decode errors, zero unknown orders, zero duplicates, zero invalid updates,
  and **zero live orders at the end of the day**: every order the feed added was later cancelled, deleted or
  executed, so the book accounting agrees with Nasdaq's for the whole session.
* **Full pipeline** (decode, books, strategy, risk, order manager, exchange simulator) over the whole day takes
  3.5 to 4.2 minutes per strategy on an M1 laptop and about 3 GB of memory.
* Running on real data found and fixed three problems that the synthetic market could not show: quotes at
  placeholder prices were used as a reference price, the backtester re-marked positions against such
  quotes at the end of the run, and the backtester ran without a price band, so strategies traded at those quotes.
* This historical run refused 58,314 messages (0.02 %) at the old 1,024-level cap; successful level evictions could also hide depth. The current implementation replaces this cap with lossless shared storage. Updated full-day results are pending a rerun.

| Strategy (real data, full day) | Orders | Shares traded | Total PnL |
|---|---:|---:|---:|
| Imbalance taker | 6.96 M | 444 M | -$5.6 M |
| Microprice maker | 1.68 M | 36 M | -$1.2 M |
| EMA crossover | 8.36 M | 539 M | -$93.1 M |

The strategies are simple and untuned, and the simulator is an approximation, so these losses (mostly the cost of
crossing the spread) are not a statement about any real strategy. They show that the whole stack handles a full
real trading day.

To reproduce (the file is not redistributed here):

```bash
curl -O "https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz"   # 3.5 GB
gunzip 12302019.NASDAQ_ITCH50.gz
./build/release/ot_itch_inspect --max-orders 8388608 --levels 1024 12302019.NASDAQ_ITCH50
./build/release/ot_backtest --itch 12302019.NASDAQ_ITCH50 --strategy imbalance \
    --book-orders 8388608 --book-levels 1024 --session-orders 4194304
```

## Verification

Every change is checked by CI on Linux (gcc and clang), macOS, with AddressSanitizer + UBSan, with
ThreadSanitizer, with a short libFuzzer run on each decoder, and by comparing gcc and clang backtest digests.
Independent review passes found and fixed real defects in the order manager and the exchange simulator; each
has a regression test. Details and the list of what is **not** covered are in
[docs/TESTING.md](docs/TESTING.md).

![Codebase and tests](docs/img/codebase.png)

## Limitations

* The exchange simulator is an approximation (displayed liquidity, no market impact, conservative queue
  position), and the strategies are untuned: backtest PnL says nothing about real profitability. Real data has
  been run for one trading day (30 December 2019) only.
* No retransmission requests, no SoupBinTCP or TCP order entry, no kernel-bypass networking.
* GCC and Clang only (`__int128` is used for overflow-free accounting).

## Layout

```
include/optitrade/   the engine (header-only)
apps/                command line tools and benchmarks (ot_*.cpp)
tools/               scripts that build the charts and code metrics from the repo and results
tests/               unit, differential, model-based, property and concurrency tests
fuzz/                libFuzzer targets
docs/                design, protocols, testing, benchmarking
results/             benchmark output committed as evidence
```

## License

MIT. See [LICENSE](LICENSE).
