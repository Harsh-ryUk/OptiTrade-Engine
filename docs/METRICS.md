# Metrics

> Historical snapshot at `32f5092`, before the book-completeness fix. The old full-day run
> included 58,314 capacity refusals and could lose depth through unreported evictions; zero
> unknown-order counters do not prove complete ladders. The current implementation retains deep
> levels, has 679 default registered cases in 40 programs, and has separate
> [correctness and performance evidence](BOOK_COMPLETENESS.md). The subsequent
> [full Nasdaq rerun](NASDAQ_RERUN.md) applied every supported update with zero capacity refusals or depth overflows.

Every number on this page comes from a run of the code in this repository. The raw output is in
[`results/`](../results); the command that reproduces each table is given under it. Hardware: an Apple M1 laptop
(8 cores, 17 GB), macOS, Apple clang, Release builds, unpinned, with other programs running. Linux checks ran in a
Linux container on the same machine and on GitHub's shared x86 CI runners.

## At a glance

| | |
|---|---|
| **Real market data replayed** | 268,744,780 Nasdaq messages (8.25 GB, 8,906 instruments, one full trading day) |
| **Real-data correctness** | 0 decode errors, 0 unknown orders, 0 duplicates, 0 invalid updates, **0 live orders at the close** |
| **Feed replay throughput** | **5.2 M messages/s** over the whole day including disk reads; **6.8 M messages/s** in memory |
| **Engine processing per message** | **70 to 82 ns** mean (book update + strategy + risk + order construction) |
| **Whole-day backtest, full pipeline** | 208 to 254 s per strategy, 3.0 to 3.5 GB of memory |
| **Tests** | **661 test cases in 37 programs**; 21,685 lines of tests for 7,217 lines of library code (3.0x) |
| **Fuzzing** | 4 targets, 0.47 to 1.52 M executions each per 25 s run, 0 crashes |
| **CI** | 8 jobs: Linux gcc, Linux clang, macOS, ASan+UBSan, ThreadSanitizer, libFuzzer, cross-compiler determinism, benchmark |
| **Determinism** | 3 strategies x 3 environments (macOS, Linux gcc, Linux clang): identical result digests |
| **Defects found and fixed by review and real data** | 12, each with a regression test |

![Codebase](img/codebase.png)

## 1. Engine latency

`Engine::on_itch()` for one market data message: book update, strategy callback, risk check and, when the
strategy trades, order construction. 2,000,000 measured messages per strategy, 8 synthetic symbols, closed loop.
Source: [`results/bench_apple_m1.csv`](../results/bench_apple_m1.csv).

| Strategy | Mean cost per message* | Throughput | p50 | p90 | p99 | p99.9 | p99.99 | max |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Imbalance taker | 81.6 ns | 12.3 M msg/s | 83 ns | 125 ns | 250 ns | 333 ns | 458 ns | 51.4 us |
| Microprice maker | 78.0 ns | 12.8 M msg/s | 42 ns | 84 ns | 333 ns | 458 ns | 542 ns | 28.1 us |
| EMA crossover | 70.1 ns | 14.3 M msg/s | 42 ns | 84 ns | 208 ns | 292 ns | 375 ns | 29.8 us |

\* Whole-loop mean, which has no timer overhead. The percentile columns are per call and are multiples of the
M1 timer step (41.7 ns). The max column is scheduler noise on an unpinned laptop. This is **not** wire-to-wire
latency. See [BENCHMARKING.md](BENCHMARKING.md) for the method.

![Latency](img/latency.png)

Reproduce: `ot_bench --strategy all --messages 2000000 --csv bench.csv`

## 2. Feed replay throughput (decode + order books)

Real Nasdaq file, memory-mapped, single thread. Source: [`results/replay_bench_apple_m1.txt`](../results/replay_bench_apple_m1.txt).

| Input | Original | New layout and search | + prefetch hints | Speedup |
|---|---:|---:|---:|---:|
| First 2 GB, 64.5 M messages (in memory) | 219 ns, 4.6 M/s | 177 ns, 5.7 M/s | **148 ns, 6.8 M/s** | 1.48x |
| Whole day, 268.7 M messages (with disk reads) | 270 ns, 3.7 M/s | 248 ns, 4.0 M/s | **193 ns, 5.2 M/s** | 1.40x |

Other costs on the same data: walking the frames 53 to 62 ns/msg (file reading), decoding alone 12 ns/msg in
memory. Profile of the original: about 70 % of the time in the order book's price-level handling.

![Replay speedup](img/replay_speedup.png)

Reproduce: `ot_replay_bench --max-orders 8388608 --levels 1024 --ahead 0,16,32 12302019.NASDAQ_ITCH50`

## 3. Validation on a full real trading day

Nasdaq's public TotalView-ITCH 5.0 sample for 30 December 2019. Source:
[`results/real_data_nasdaq_2019-12-30.txt`](../results/real_data_nasdaq_2019-12-30.txt).

| Metric | Value |
|---|---:|
| Messages | 268,744,780 |
| Instruments | 8,906 |
| File size (uncompressed) | 8.25 GB |
| Time covered | 03:04 to 20:05 (61,228 s) |
| Decode errors (truncated / bad length / bad field) | 0 / 0 / 0 |
| Unknown orders / duplicate orders / invalid updates | 0 / 0 / 0 |
| Live orders at the end of the day | **0** |
| Messages refused by the 1,024-level cap | 58,314 (0.02 %) |
| Decode + books (`ot_itch_inspect`) | 102 s, 2.6 M msg/s |

![Real day](img/real_day.png)

### Whole-day backtests (full pipeline: books, strategy, risk, orders, exchange simulator)

| Strategy | Orders sent | Fills | Shares traded | Risk rejects | Total PnL | Per share | Wall time | Memory |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Imbalance taker | 6,957,148 | 6,786,892 | 444.3 M | 9,342 | -$5.61 M | -1.3 c | 231 s | 3.04 GB |
| Microprice maker | 1,680,383 | 417,500 | 36.2 M | 651,341 | -$1.25 M | -3.4 c | 254 s | 3.50 GB |
| EMA crossover | 8,355,762 | 8,296,449 | 539.0 M | 69,864 | -$93.14 M | -17.3 c | 208 s | 3.09 GB |

The strategies are simple and untuned and the simulator is an approximation (displayed liquidity, no market
impact), so these losses, mostly the cost of crossing the spread, say nothing about any real strategy. The table
shows that the whole stack handles a complete real session.

Reproduce: `ot_backtest --itch 12302019.NASDAQ_ITCH50 --strategy imbalance --book-orders 8388608 --book-levels 1024 --session-orders 4194304`

## 4. Codebase and tests

Computed from the repository by [`tools/code_metrics.py`](../tools/code_metrics.py).

| Module | Library lines | Test lines | Test cases | Test programs |
|---|---:|---:|---:|---:|
| `core` | 650 | 2,673 | 130 | 8 |
| `itch` | 618 | 1,936 | 57 | 3 |
| `ouch` | 790 | 1,756 | 51 | 3 |
| `net` | 561 | 1,886 | 76 | 4 |
| `book` | 663 | 2,388 | 71 | 6 |
| `risk` | 520 | 1,516 | 49 | 1 |
| `oms` | 793 | 3,592 | 67 | 2 |
| `strategy` | 546 | 1,422 | 52 | 4 |
| `sim` | 1,198 | 1,697 | 50 | 2 |
| `replay` | 538 | 1,423 | 35 | 3 |
| `engine` | 340 | 1,055 | 23 | 1 |
| **total** | **7,217** | **21,685** | **661** | **37** |

Plus 2,708 lines in 7 command line tools and 1,246 lines across 4 fuzz targets. The whole test suite runs in
about 8 to 12 s on the M1 with `ctest -j8`.

## 5. Verification matrix

| Environment | Configuration | Result |
|---|---|---|
| macOS, Apple clang | Release | 37 / 37 tests pass |
| Linux, gcc 13 | Release, `-Werror` | 37 / 37 |
| Linux, clang | Release, `-Werror` | 37 / 37 |
| Linux, clang | AddressSanitizer + UBSan | all tests pass (CI job) |
| Linux, clang | ThreadSanitizer | all tests pass (CI job) |
| Linux, clang | libFuzzer, 4 targets | 0 crashes; local 25 s runs: book 465 k, ITCH 1.11 M, MoldUDP64 1.52 M, OUCH 1.45 M executions |
| gcc vs clang vs macOS | backtest digests, 3 strategies | identical in all 9 cases |
| Stress | UDP pipeline test | 30 / 30 repeats pass, 40 / 40 under 8x parallel load |

Every push runs the CI jobs above; the badge at the top of the [README](../README.md) shows the current state.

## 6. Defects found and fixed

| # | Area | Defect | Found by |
|---|---|---|---|
| 1 | order manager / risk | Open-order counter drifted upward on cancels and growing replaces, so a quoting strategy could lock itself out under `max_open_orders` | independent review with a model-based test |
| 2 | order manager | A replace racing a partial cancel dropped real fills from the position | independent review |
| 3 | order manager | A duplicated Executed report was applied twice | independent review |
| 4 | order manager / risk | A replace could bypass the size, notional and price-band limits | independent review |
| 5 | order manager / risk | A refused gateway send still consumed rate-limit budget | independent review |
| 6 | order manager | Finished orders were never freed: trading stopped after 65,536 orders | independent review |
| 7 | exchange simulator | A later order of ours could queue ahead of an earlier one at the same price | independent review |
| 8 | exchange simulator | An executed-with-price report could fill an order outside its limit price | independent review |
| 9 | exchange simulator | The remainder of a marketable order was filled a second time on an unrelated message | independent review |
| 10 | engine | The mid of placeholder quotes (extreme spreads before the open) was used as reference price and mark | real market data |
| 11 | backtester | A final re-marking pass valued a $41.42 position at about $100,020, producing a fake $10 M profit | real market data |
| 12 | backtester tool | No price band for real feeds, so strategies traded at placeholder quotes | real market data |

Each has a regression test.

## 7. Not measured

* Nothing has been measured on x86 hardware with an isolated core, so tail-latency figures above are laptop
  figures. [`scripts/linux_benchmark.sh`](../scripts/linux_benchmark.sh) is ready for that run.
* No wire-to-wire or network-card latency, and no live exchange connection.
* One real trading day only.
