#!/usr/bin/env python3
"""Generate a deterministic, deep ITCH BinaryFILE for replay benchmarks.

This is synthetic test traffic, not a Nasdaq recording or a profitability model.
70% of updates hit one of the best eight prices, 30% sample the whole ladder.
Every reference is live, quantities stay positive, and bids never cross asks.

    python3 tools/generate_benchmark_feed.py build/deep.itch --messages 2000000
"""

import argparse
import hashlib
import json
import pathlib
import random
import struct


def positive(value):
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError("must be positive")
    return number


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--symbols", type=positive, default=64)
    parser.add_argument("--levels", type=positive, default=128)
    parser.add_argument("--messages", type=positive, default=2_000_000)
    args = parser.parse_args()
    if args.symbols > 65535 or args.levels > 4096:
        parser.error("symbols must be <= 65535 and levels <= 4096")
    rng = random.Random(args.seed)
    digest = hashlib.sha256()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    count = 0
    refs = list(range(1, args.symbols * 2 * args.levels + 1))
    quantities = [1000] * len(refs)
    next_ref = len(refs) + 1

    with args.output.open("wb") as stream:
        def emit(kind, locate, body):
            nonlocal count
            payload = kind + struct.pack(">HH", locate, 0) + (count + 1).to_bytes(6, "big") + body
            frame = struct.pack(">H", len(payload)) + payload
            stream.write(frame)
            digest.update(frame)
            count += 1

        def price(side, rank):
            return 1_000_000 - rank * 100 if side == 0 else 1_010_000 + rank * 100

        def add(ref, locate, side, rank):
            symbol = ("S%07d" % locate).encode("ascii")
            emit(b"A", locate, struct.pack(">QcI8sI", ref, b"B" if side == 0 else b"S", 1000,
                                           symbol, price(side, rank)))

        emit(b"S", 0, b"O")
        for locate in range(1, args.symbols + 1):
            symbol = ("S%07d" % locate).encode("ascii")
            emit(b"R", locate, symbol + b"QN" + struct.pack(">I", 100) + b"NC  PNN1N" +
                 struct.pack(">I", 0) + b"N")
            for side in range(2):
                for rank in range(args.levels):
                    slot = ((locate - 1) * 2 + side) * args.levels + rank
                    add(refs[slot], locate, side, rank)

        preamble = count
        target = preamble + args.messages
        while count < target:
            locate = rng.randrange(args.symbols) + 1
            side = rng.randrange(2)
            rank = rng.randrange(min(8, args.levels) if rng.randrange(10) < 7 else args.levels)
            slot = ((locate - 1) * 2 + side) * args.levels + rank
            ref = refs[slot]
            choice = rng.randrange(100)
            if choice < 45 or quantities[slot] == 1:
                emit(b"U", locate, struct.pack(">QQII", ref, next_ref, 1000, price(side, rank)))
                refs[slot], quantities[slot] = next_ref, 1000
                next_ref += 1
            elif choice < 80:
                emit(b"E", locate, struct.pack(">QIQ", ref, 1, count + 1))
                quantities[slot] -= 1
            elif choice < 90:
                emit(b"X", locate, struct.pack(">QI", ref, 1))
                quantities[slot] -= 1
            elif count + 1 < target:
                emit(b"D", locate, struct.pack(">Q", ref))
                add(next_ref, locate, side, rank)
                refs[slot], quantities[slot] = next_ref, 1000
                next_ref += 1
            else:
                emit(b"X", locate, struct.pack(">QI", ref, 1))
                quantities[slot] -= 1

    print(json.dumps({"file": str(args.output), "seed": args.seed, "symbols": args.symbols,
                      "levels_per_side": args.levels, "flow_messages": args.messages,
                      "total_messages": count, "live_orders": len(refs),
                      "bytes": args.output.stat().st_size, "sha256": digest.hexdigest()}, indent=2))


if __name__ == "__main__":
    main()
