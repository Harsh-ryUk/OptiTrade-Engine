# Live crypto order book

Watch the public Coinbase BTC-USD order book in a C++ terminal viewer. No account,
API key or paid data subscription is needed. This is a market-data demo; it does
not submit trades.

## Build and run

Requires C++20, CMake 3.22+ and Ninja. Linux also needs OpenSSL development headers
(`sudo apt-get install libssl-dev`). macOS uses the system TLS backend. The first
configure downloads pinned IXWebSocket 11.4.6 and nlohmann/json 3.12.0 archives,
verified by SHA-256. Subsequent builds use CMake's local cache.

```bash
cmake --preset live
cmake --build --preset live
ctest --preset live
./build/live/ot_live_book --product BTC-USD
```

The terminal shows the best ten bid/ask levels, spread, midpoint, stored depth,
received update counts and book age. Press **q** or **Ctrl-C** to quit; **r** to
reconnect and obtain a fresh snapshot. `--depth 20` changes the display window,
while all received price levels remain stored. Use a terminal at least 82 columns
wide and enough rows for the selected depth plus 13 lines.

The default `release` preset does not download viewer dependencies.

## Record, inspect and replay

```bash
# A bounded real-data check; JSONL output is also automatic for redirected stdout.
./build/live/ot_live_book --duration 30 --json --record build/coinbase.jsonl > build/live-session.jsonl

# View the recorded feed without a network connection.
./build/live/ot_live_book --replay build/coinbase.jsonl

# Small deterministic demonstration supplied with the repository.
./build/live/ot_live_book --replay tests/live/coinbase_sample.jsonl --json
```

The supplied fixture is synthetic and follows the provider's documented message
shapes. Replay processes one message every 50 ms, rather than preserving original
arrival timing. Recording appends messages to the selected file; each connection's
snapshot replaces the preceding book when replayed. Recording is synchronous, so
slow storage can delay ingestion. It is intended for bounded demos, not archival
capture. An unwritable recording stops the session with a nonzero exit status.

JSON output includes `status`, `bids`, `asks`, `spread`, full stored depth,
`snapshots`, `batches`, `level_updates`, `heartbeats`, connection/error counters,
and `age_ms`. Prices and quantities are decimal **strings**. The final `summary`
also includes `book_digest`, an endian-independent FNV-1a fingerprint of every
stored price and quantity on both sides, including levels outside the display.
It is computed after ingestion stops, so it can be compared with a replay's final
fingerprint. It is a reproducibility check, not a cryptographic integrity proof.
The summary describes the last observed state immediately before shutdown. A successful run
requires a healthy final book, at least one snapshot and one update batch;
connection/subscription failures and incomplete sessions return nonzero.

Other flags: `--refresh-ms 100`, `--duration 30`, `--max-levels 250000`,
`--no-color`. Run `--help` for bounds and defaults. Other Coinbase products can
be selected with `--product ETH-USD`; values requiring more than eight nonzero
decimal places are rejected rather than rounded.

## Feed correctness and recovery

The client connects with certificate-verified TLS to
`wss://ws-feed.exchange.coinbase.com` and subscribes immediately to the public
`level2_batch` and `heartbeat` channels. Coinbase batches level updates every
50 ms. A snapshot supplies the full aggregated book; an update **replaces** the
quantity at its price, and zero deletes it. Repeated changes are applied in order.
The bid/ask crossing check runs after the complete batch.

The adapter stores unsigned integers with eight decimal places and uses a
separate market-by-price book. It does not invent individual orders from
aggregated depth or reuse the Nasdaq whole-share representation. Its maps, JSON
parser and display allocate memory; the engine's allocation-free ITCH claim
applies to the original Nasdaq processing path.

On disconnect, malformed data, a crossed/locked book or capacity overflow, the
published book is cleared. Updates are ignored until a fresh snapshot arrives.
Transport reconnection uses backoff up to 30 seconds; explicit resynchronization
is limited to one restart per two seconds. Ten seconds without messages, or ten
seconds without an initial snapshot, triggers a restart. Heartbeats do not hide
a missing initial snapshot. Capacity exhaustion is explicit and never silently
evicts deep levels. A mutex protects feed changes and copying display rows;
rendering runs outside that lock.

`level2_batch` does not carry a per-update sequence number. This demo cannot prove
exchange-wide zero loss or detect every silent upstream omission. Heartbeat
sequence values are not treated as L2 update sequences. The displayed age is time
since local book receipt, measured with a monotonic clock; it is not network
latency. Continuous heartbeats can also coexist with an inactive book.

References: [Coinbase channels and update semantics](https://docs.cdp.coinbase.com/exchange/websocket-feed/channels),
[connection and subscription requirements](https://docs.cdp.coinbase.com/exchange/websocket-feed/overview).

## Validation

`test_live_book` is in the dependency-free default suite. It checks decimal
precision/overflow, absolute quantities, deep-level preservation, batch ordering,
crossing, capacity and complete snapshot replacement. The optional
`test_coinbase` checks documented JSON shapes, malformed input, reconnects,
snapshot gating, heartbeat timeouts, product filtering and parser bounds.
`live_replay_smoke` exercises the executable end to end using the fixture.
CI builds the optional viewer on Linux/OpenSSL and macOS/system TLS, then runs
these deterministic checks without contacting the live feed.

The [local live validation evidence](../results/live_coinbase_2026-12-01/) records
a real 20-second BTC-USD session, a replay comparison, an independent Python
Decimal/dictionary reconstruction, sanitizer checks and a terminal resync test.
The raw feed recording stays under `build/`; its SHA-256 is in `validation.json`.
This verifies processing of that received stream and does not establish upstream
exchange completeness. To repeat the comparison on a new healthy session:

```bash
./build/live/ot_live_book --duration 20 --json --record build/coinbase-check.jsonl > build/coinbase-check-live.jsonl
./build/live/ot_live_book --replay build/coinbase-check.jsonl --json > build/coinbase-check-replay.jsonl
python3 results/live_coinbase_2026-12-01/verify_recording.py build/coinbase-check.jsonl build/coinbase-check-live.jsonl build/coinbase-check-replay.jsonl
```

Use a fresh recording filename for each comparison so the counters refer to one
session. This helper expects a healthy session without invalid messages.

## Current local processing latency

The SAX parser and reusable buffers reduce update-batch p99 by **59.4%**, from
25.333 µs to **10.291 µs**, across seven alternating before/after pairs on the
original recorded trace. Median batch cost is **1.667 µs**. A new one-minute
capture confirms a **58.0%** p99 reduction, from 28.583 µs to **12.000 µs**.
The full-depth fingerprints agree throughout validation.

See [the optimization, allocation profile and controlled method](LIVE_LATENCY.md).
These numbers cover local JSON parsing and book updates; network and display
latency remain outside the benchmark.

## Initial DOM baseline (historical)

A Release `-O3 -DNDEBUG` microbenchmark on Apple M5 replays the recorded healthy
BTC-USD session through `CoinbaseFeed::consume`. Timing includes JSON parsing,
exact decimal conversion, validation, map updates, allocations and counters.
Three warmup passes precede 30 measured passes over the same 314 update batches
(9,420 timed calls). These are warm cached repetitions, not independent live
observations or a sustained capacity test.

| Local processing measure | Result |
|---|---:|
| Update batch median (p50) | 4.375 µs |
| Update batch p95 | 16.208 µs |
| Update batch p99 | 26.834 µs |
| Update batch mean | 5.912 µs |
| Initial full snapshot median | 7.896 ms |

Networking/TLS, socket buffering, UI mutex contention, recording, rendering and
exchange batching are excluded. Exchange-to-screen latency has not been measured.
The public feed batches every 50 ms, and the display's default refresh interval
is 100 ms. The UI's receive age is a freshness indicator, not one-way latency.

[Benchmark source](../results/live_coinbase_2026-12-01/processing_latency.cpp)
and [raw measurements with the build command](../results/live_coinbase_2026-12-01/processing_latency.json)
are retained. To reproduce in this workspace:

```bash
clang++ -std=c++20 -O3 -DNDEBUG -pthread -I include -I build/live-vendor/json/include results/live_coinbase_2026-12-01/processing_latency.cpp -o build/coinbase_processing_latency
./build/coinbase_processing_latency build/coinbase-final-feed.jsonl
```

The recorded input and extracted JSON dependency are local build artifacts. On
a fresh clone, record a new healthy BTC-USD session and point the compiler at
the JSON include directory downloaded by CMake under `build/live/_deps/`.
