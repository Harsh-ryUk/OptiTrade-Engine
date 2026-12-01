# Full Nasdaq trading-day rerun

**Passed on 1 December 2026, using commit `8ec8328`.** The complete
30 December 2019 Nasdaq file was processed: **268,744,780 messages, 8,906 instruments**.
All **263,241,937 supported order-flow updates** were applied with zero observed
book errors, capacity refusals or depth overflows. Every strategy backtest also
finished without capacity refusals or dropped simulator reports.

This is validation of the supported order-book pipeline on this file. The decoder
intentionally skips **4,275,329 unsupported messages** (I/L/Q/Y/H/J/K/V), all counted
in the histogram. They are not malformed input. No claim of implementing every
ITCH message type or of live-network packet-loss recovery is made.

## Correctness before and after

| Metric | Historical bounded-book run | Current lossless-book run |
|---|---:|---:|
| Total input messages | 268,744,780 | 268,744,780 |
| Supported order-flow updates applied | 263,183,623 | **263,241,937** |
| Capacity-refused book updates | 58,314 | **0** |
| Depth-overflow events | 63,840 | **0** |
| Decode failures | 0 | **0** |
| Unknown / duplicate / invalid orders | 0 / 0 / 0 | **0 / 0 / 0** |
| Live orders at the close | 0 | **0** |

The new run applies **58,314 updates previously refused** and removes the old
per-side depth-loss behavior. The complete type histogram matches the historical
file. Inspection completed in **36.83 s** with
1.57 GiB maximum RSS.

## Full-file replay

Apple M5, Apple Clang 21, Release C++20 (`-O3 -DNDEBUG -pthread`), single threaded,
unpinned. The 8.25 GB file is memory-mapped; these passes follow inspection, so
filesystem caches are warm. Timing excludes book construction and final digest
calculation. This is one run per configuration, not an isolated-core latency study.

| Configuration | Timed loop | Throughput | Mean per message | Refusals / overflows |
|---|---:|---:|---:|---:|
| books+pf0 | 23.140 s | 11.61 M msg/s | 86.10 ns | 0 |
| books+pf16 | 19.490 s | 13.79 M msg/s | 72.52 ns | 0 |

Both passes have zero malformed messages or trailing bytes and the same final-book
digest, `395295ad9694c768`. End-of-day books are empty, so this digest alone
is not independent proof of every intermediate level; the application/overflow
counters and the unbounded-reference regression tests supply the other evidence.
The older M1 results use different hardware and cannot establish a speedup here.

## Strategy backtests

Same complete input, 50 microseconds each way, 8,388,608 book-order slots,
1,024 inline cached levels per side, and 4,194,304 OMS slots. Each run includes
books, strategy, risk, order management and the exchange simulator. Wall times
come from `/usr/bin/time -l`; RSS is process memory, not reserved arena capacity.

| Strategy | Book updates applied | Wall time | Max RSS | Book errors / capacity refusals / dropped reports | Digest |
|---|---:|---:|---:|---|---|
| imbalance | 263,241,937 | 68.54 s | 3.02 GiB | 0 / 0 / 0 | `defa0f7c31c8b8d4` |
| maker | 263,241,937 | 72.34 s | 3.41 GiB | 0 / 0 / 0 | `1617d58e04cc30cc` |
| ema | 263,241,937 | 67.13 s | 3.18 GiB | 0 / 0 / 0 | `8119dc4cd21416f4` |

Risk-limit rejections are intentional trade decisions, not discarded market data.
These simple strategies and approximate exchange fills do not establish real
profitability. PnL and all remaining fields are retained in the raw JSON reports.
Real-data digests differ from the old lossy-book run because the input history
seen by strategies is now complete; the frozen synthetic digests remain unchanged.

## Provenance and verification

The [official Nasdaq sample directory](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/)
provides `12302019.NASDAQ_ITCH50.gz`: **3,524,013,057 compressed bytes**, extracted to
**8,251,407,909 bytes**. Every parallel download range was checked for matching
HTTP Content-Range and length; the assembled gzip passed CRC/size verification.
Compressed and extracted SHA-256 fingerprints are recorded in
[`source.json`](../results/nasdaq_2019-12-30_rerun_2026-12-01/source.json). The publisher's MD5 sidecar returned HTTP
404, so a publisher-provided checksum was not available for comparison.

Raw stdout, stderr/resource counters, commands, source/binary fingerprints and the
machine-readable pass verdict are in [`results/nasdaq_2019-12-30_rerun_2026-12-01/`](../results/nasdaq_2019-12-30_rerun_2026-12-01/).
The raw market-data files remain under ignored `build/data/` and are not redistributed.
The [GitHub CI run](https://github.com/Harsh-ryUk/OptiTrade-Engine/actions/runs/46611404438) for the tested commit also passed.

## Reproduce

Build with CMake 3.22+, Ninja and GCC/Clang supporting C++20. Obtain the same official
sample and verify its fingerprints against `source.json`, then run from the repo root:

```bash
cmake --preset release
cmake --build --preset release
./build/release/ot_itch_inspect --max-orders 8388608 --levels 1024 build/data/12302019.NASDAQ_ITCH50
./build/release/ot_replay_bench --json --max-orders 8388608 --levels 1024 --ahead 0,16 build/data/12302019.NASDAQ_ITCH50
for strategy in imbalance maker ema; do
    ./build/release/ot_backtest --itch build/data/12302019.NASDAQ_ITCH50 \
        --strategy "$strategy" --book-orders 8388608 --book-levels 1024 \
        --session-orders 4194304 --json
done
```

Check both exit status and counters: `ot_itch_inspect`/`ot_backtest` can return zero
while reporting data/book anomalies. The saved verdict explicitly checks those
counters, the exact full-file counts, and simulator report loss.
