# OptiTrade

**Full-depth market data. Measured C++20 performance. A live order book you can run.**

[![CI](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/workflows/ci.yml/badge.svg)](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![Tests](https://img.shields.io/badge/tests-690%20cases%20%2B%20smoke-brightgreen)
[![Live p99](https://img.shields.io/badge/local%20batch%20p99-10.29%20%C2%B5s-13a881)](docs/LIVE_LATENCY.md)
![Real data](https://img.shields.io/badge/Nasdaq%20replay-268.7M%20messages-blue)
![License: MIT](https://img.shields.io/badge/license-MIT-green)

OptiTrade is a deterministic C++20 trading client with an allocation-free Nasdaq processing path
and a public Coinbase order-book viewer. It decodes real market-data protocols, preserves full
depth, runs strategies through risk checks, and supports capture, replay and simulated execution.

[Run the live viewer](#run-the-live-viewer) · [Performance](#measured-performance) · [Real-data validation](#a-full-nasdaq-day-revalidated) · [Architecture](docs/DESIGN.md)

![Actual C++ terminal viewer: live BTC-USD bids and asks, changing quantities, and snapshot recovery](docs/img/live_book.gif)

*Recorded from the working C++ viewer against Coinbase's public BTC-USD feed, including a manual
resync. This GIF is a captured session, not a continuously streaming widget.*
[Static frame](docs/img/live_book.png) · [Capture provenance](docs/img/live_demo_capture.json)

## At a glance

| Measured result | Evidence |
|---|---|
| **1.67 µs median / 10.29 µs p99** per live update batch | Local JSON parsing + full-depth book update, Apple M5, Release |
| **59.4% lower p99** | Seven alternating before/after pairs; a separate trace confirms **58.0%** |
| **90.2% fewer allocations** per update batch | Mean reduced from 150.21 to 14.78 |
| **13.79 M Nasdaq messages/s** | Warm full-day replay, decode + books + prefetch, Apple M5 |
| **263,241,937 supported book updates applied** | Full Nasdaq day; **zero capacity refusals or depth overflows** |
| **690 test cases + executable smoke test** | 41 programs with the optional viewer; 679 cases in the dependency-free default suite |

The local batch latency, Nasdaq replay throughput and historical engine benchmarks measure different
paths. Their commands, hardware and exclusions are linked below.

## Run the live viewer

Requires C++20, CMake 3.22+ and Ninja. Linux also needs OpenSSL development headers
(`sudo apt-get install libssl-dev`); macOS uses system TLS. The first configure downloads
SHA-256-pinned WebSocket and JSON dependencies. **No API key or paid data subscription is needed.**

```bash
cmake --preset live
cmake --build --preset live --target ot_live_book
./build/live/ot_live_book --product BTC-USD
```

Watch bids, asks, quantities, spread, midpoint, full stored depth and update counters.
Press **r** to reconnect and request a fresh snapshot, or **q / Ctrl-C** to quit.
The display shows ten levels per side by default; deeper levels remain stored.

```bash
# Record a bounded live session; stdout is machine-readable JSONL.
./build/live/ot_live_book --duration 30 --json --record build/coinbase.jsonl > build/live-session.jsonl

# Replay it in the terminal without a market connection.
./build/live/ot_live_book --replay build/coinbase.jsonl
```

The public feed supplies aggregated price levels. This adapter uses exact eight-decimal integers
and a separate market-by-price book. Disconnects, malformed batches and capacity failures clear the
published book until a new snapshot arrives. It does not submit crypto trades.

[Viewer setup, flags and recovery](docs/LIVE_BOOK.md) · [Parser and book validation](docs/TESTING.md)

## Measured performance

### Live JSON parsing and book updates

![Measured median, p95 and p99 before and after SAX parsing and reusable buffers](docs/img/live_latency.png)

| Per update batch | DOM baseline | SAX + reusable buffers | Reduction |
|---|---:|---:|---:|
| Median / p50 | 4.125 µs | **1.667 µs** | 59.6% |
| p95 | 15.166 µs | **6.084 µs** | 59.9% |
| **p99** | **25.333 µs** | **10.291 µs** | **59.4%** |
| Mean | 5.573 µs | **2.241 µs** | 59.8% |
| Initial full snapshot median | 7.622 ms | **3.395 ms** | 55.5% |

Apple M5, Apple clang 21, C++20 `-O3 -DNDEBUG`, ordinary unpinned desktop. Seven alternating
pairs, three warmup passes and 30 measured passes per run: **65,940 timed batch calls per variant**,
repeating the original 314 batches. Values are medians of seven per-run statistics.

A fresh one-minute live capture processed **934 batches / 11,391 price-level changes** with zero
invalid messages. Repeating the comparison on that trace lowered p99 from **28.583 to 12.000 µs**.
Both implementations, the sanitizer replay and an independent Python book model agree on the
final full-depth fingerprint.

These measurements include JSON parsing, exact decimal conversion, validation, map changes and
allocation. They exclude network/TLS, socket buffering, UI mutex contention, recording and rendering.
**Exchange-to-screen latency has not been measured.** The feed batches at 50 ms and the viewer's
default refresh interval is 100 ms. Repeated warm traces do not establish a sustained-capacity limit.

[Optimization and methodology](docs/LIVE_LATENCY.md) · [Raw before/after runs](results/live_coinbase_p99_2026-12-01/) · [Original live-session evidence](results/live_coinbase_2026-12-01/)

### A full Nasdaq day, revalidated

Revalidated on **1 December 2026** using Nasdaq's official **30 December 2019** ITCH sample:
**268,744,780 messages, 8,906 instruments, 8.25 GB extracted**.

| Full-day result | Measured value |
|---|---:|
| Supported order-flow updates applied | **263,241,937** |
| Capacity refusals / depth overflows | **0 / 0** |
| Decode errors / unknown orders / duplicates | **0 / 0 / 0** |
| Live orders at the close | **0** |
| Decode + books + prefetch throughput | **13.79 M messages/s** |
| Processing cost in that replay | **72.52 ns/message** |
| Decode + books without prefetch | **11.61 M messages/s** |

The old bounded-book run refused 58,314 updates and reported 63,840 depth-overflow events.
Lossless shared storage removes that per-side capacity loss. The inspector explicitly counts
4,275,329 unsupported ITCH messages and skips them; this is not support for every ITCH type.

Replay results are one run per setting on Apple M5 after inspection warmed filesystem caches.
They are local decode-and-book costs, not wire-to-wire latency.

| Strategy | Orders sent | Fills | Full-day wall time | Book errors / capacity refusals / dropped reports |
|---|---:|---:|---:|---|
| Imbalance taker | 6,957,146 | 6,786,893 | 68.54 s | 0 / 0 / 0 |
| Microprice maker | 1,680,381 | 417,496 | 72.34 s | 0 / 0 / 0 |
| EMA crossover | 8,355,869 | 8,296,554 | 67.13 s | 0 / 0 / 0 |

These runs validate the pipeline; the strategies are untuned and the simulator is an approximation.
They do not establish real profitability. The dataset stays under ignored `build/data/`.

[Source fingerprints and reproduction commands](docs/NASDAQ_RERUN.md) · [Raw full-day reports](results/nasdaq_2019-12-30_rerun_2026-12-01/) · [Book-completeness fix](docs/BOOK_COMPLETENESS.md)

<details>
<summary>Historical Apple M1 benchmarks and earlier visualizations</summary>

These measurements predate the current M5 runs and use different hardware. They are retained as
historical evidence, not as a same-hardware comparison with the live viewer.

| Strategy | Mean engine processing cost | Throughput |
|---|---:|---:|
| Imbalance taker | 81.6 ns/message | 12.3 M msg/s |
| Microprice maker | 78.0 ns/message | 12.8 M msg/s |
| EMA crossover | 70.1 ns/message | 14.3 M msg/s |

Apple M1, Release, unpinned desktop, 2 M synthetic messages, 8 symbols, closed loop.
The cost includes book update, strategy, risk and order construction. Historical real-data replay
measured 5.2 M messages/s including disk reads, or 6.4–6.8 M/s with the file in memory.

![Historical M1 engine latency](docs/img/latency.png)
![Historical M1 replay improvement](docs/img/replay_speedup.png)

[Historical metrics](docs/METRICS.md) · [Benchmark scope and commands](docs/BENCHMARKING.md)

</details>

## Run the Nasdaq engine and tests

The default engine is header-only and depends on the C++ standard library and POSIX sockets.
The `release` preset does not download the optional live-viewer dependencies.

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release

# Synthetic market through strategy, risk, order management and exchange simulation.
./build/release/ot_backtest --synthetic 42:8:200000 --strategy maker

# Engine processing benchmark.
./build/release/ot_bench --strategy all --messages 2000000

# MoldUDP64 -> SPSC ring -> engine thread over loopback UDP.
./build/release/ot_udp_demo --messages 100000 --rate 200000
```

To run the complete suite including Coinbase parsing and offline viewer checks:

```bash
cmake --preset live
cmake --build --preset live
ctest --preset live
```

Presets: `dev`, `release`, `live`, `asan`, `tsan`, `fuzz`.

## Architecture

```mermaid
flowchart LR
    F["Nasdaq ITCH 5.0<br/>MoldUDP64 / capture"] --> D["Decode"]
    D --> B["Full-depth<br/>MarketBooks"]
    B --> S["Strategy"]
    S --> O["OrderManager"]
    O --> R["RiskEngine"]
    R --> G["OUCH 4.2<br/>gateway / simulator"]
    G -- "reports and fills" --> O
    C["Coinbase public<br/>WebSocket + TLS"] --> J["SAX JSON<br/>exact decimals"]
    J --> L["Full-depth L2 book<br/>snapshot recovery"]
    L --> T["Terminal viewer<br/>JSONL capture / replay"]
```

* **Real wire protocols:** ITCH 5.0, OUCH 4.2 and MoldUDP64 against published specifications.
* **Allocation-free Nasdaq hot path:** tables are sized at construction; a replaced `operator new`
  verifies that message processing allocates nothing. The optional crypto adapter uses dynamic storage.
* **Deterministic backtests:** integer arithmetic and frozen result digests checked across compilers.
* **Full depth:** cached top levels and shared deep storage preserve Nasdaq book completeness.
* **Explicit recovery:** UDP gap handling and live snapshot gating expose an unusable book.

[Design](docs/DESIGN.md) · [Protocol conformance](docs/PROTOCOLS.md)

## More demos and verification

A deterministic 200,000-message synthetic backtest:

![Backtest terminal output](docs/img/demo_backtest.png)

UDP packet-loss injection demonstrates gap detection, order cancellation and trading suspension:

![UDP loss handling](docs/img/demo_udp_loss.png)

The configured CI matrix covers Linux GCC/Clang, macOS, ASan+UBSan, TSan, coverage-guided fuzzing,
cross-compiler determinism, benchmarks, and optional live-viewer builds on Linux and macOS.
The optimized parser is tested against a frozen DOM reference after generated and mutated messages.

[Testing and limitations of validation](docs/TESTING.md) · [GitHub Actions](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions)

## Tools and layout

| Tool | Purpose |
|---|---|
| `ot_live_book` | Public crypto depth viewer, recording and replay |
| `ot_gen` | Deterministic synthetic ITCH capture |
| `ot_backtest` | Capture, Nasdaq BinaryFILE or synthetic backtest; PnL and digest |
| `ot_bench` | Engine latency, including coordinated-omission-aware open-loop mode |
| `ot_udp_demo` | Three-thread MoldUDP64 pipeline with loss injection |
| `ot_itch_inspect` | Nasdaq file statistics and full book-state checks |
| `ot_replay_bench` | Nasdaq decode + order-book replay throughput |
| `ot_book_dump` | Order-book ladder as CSV |
| `scripts/linux_benchmark.sh` | Pinned, multi-run Linux latency benchmark |

```text
include/optitrade/    header-only engine and optional live adapter
apps/                C++ command-line tools and benchmarks
tests/               unit, differential, property and concurrency checks
fuzz/                coverage-guided fuzz targets
docs/                design, protocols, testing and benchmark methodology
results/             raw benchmark and validation evidence
tools/               reproducible charts, terminal captures and analysis
```

Visuals are reproducible with `tools/render_live_demo.py` (Pillow + pyte) and
`tools/plot_live_latency.py` (Matplotlib). Terminal capture requires the live executable and a
public feed connection; benchmark charts read committed result files.

## Limitations

* One full Nasdaq sample day has been validated; other equity days and live equity feeds remain untested.
* The public crypto batch feed has no per-update L2 sequence number, so upstream zero loss cannot be certified.
* The simulator approximates displayed liquidity and queue position, with no market impact model.
* No retransmission requests, SoupBinTCP, TCP order entry or kernel-bypass networking.
* GCC and Clang only; the engine uses `__int128` for overflow-free accounting.

## License

MIT. See [LICENSE](LICENSE).
