#!/usr/bin/env python3
"""Independently rebuild one healthy recorded session using Python Decimal/dicts.

Usage: python3 verify_recording.py FEED_JSONL LIVE_SESSION_JSONL REPLAY_SESSION_JSONL
Prints validation JSON; exits nonzero on any mismatch. No external packages.
"""
import hashlib
import json
import sys
from decimal import Decimal
from pathlib import Path


def units(text):
    scaled = Decimal(text) * 100_000_000
    assert scaled >= 0 and scaled == scaled.to_integral_value()
    return int(scaled)


def summary(path):
    frames = [json.loads(line) for line in path.read_text().splitlines()]
    return next(frame for frame in reversed(frames) if frame["event"] == "summary")


def main():
    raw, session, replay = map(Path, sys.argv[1:])
    live, replayed = summary(session), summary(replay)
    product = live["product"]
    bids, asks = {}, {}
    ready = False
    snapshots = batches = changes = heartbeats = 0
    for line in raw.read_text().splitlines():
        message = json.loads(line)
        if message.get("product_id") != product:
            continue
        kind = message["type"]
        if kind == "snapshot":
            bids = {units(p): units(q) for p, q in message["bids"] if units(q)}
            asks = {units(p): units(q) for p, q in message["asks"] if units(q)}
            ready = True
            snapshots += 1
        elif kind == "l2update" and ready:
            for side, price, quantity in message["changes"]:
                assert side in ("buy", "sell")
                book = bids if side == "buy" else asks
                p, q = units(price), units(quantity)
                if q:
                    book[p] = q
                else:
                    book.pop(p, None)
            batches += 1
            changes += len(message["changes"])
        elif kind == "heartbeat":
            heartbeats += 1
        assert not bids or not asks or max(bids) < min(asks)

    # FNV-1a over fixed-width little-endian integers, matching the documented
    # digest format while using an independent Decimal/dictionary book model.
    digest = 0xCBF29CE484222325

    def update(value):
        nonlocal digest
        for byte in value.to_bytes(8, "little"):
            digest = ((digest ^ byte) * 0x100000001B3) & ((1 << 64) - 1)

    update(int(ready))
    for book, reverse in ((bids, True), (asks, False)):
        update(len(book))
        for price in sorted(book, reverse=reverse):
            update(price)
            update(book[price])
    expected = {"book_digest": f"{digest:016x}", "bid_depth": len(bids), "ask_depth": len(asks),
                "snapshots": snapshots, "batches": batches, "level_updates": changes, "heartbeats": heartbeats}
    assert live["status"] == replayed["status"] == "LIVE"
    assert live["invalid_messages"] == replayed["invalid_messages"] == 0
    for key, value in expected.items():
        assert live[key] == value, ("live", key, live[key], value)
        assert replayed[key] == value, ("replay", key, replayed[key], value)
    assert live["bids"] == replayed["bids"] and live["asks"] == replayed["asks"]
    result = {"passed": True, "model": "Python Decimal + dictionary, independent of C++ book/parser",
              "product": product, "expected": expected, "displayed_rows_match": True,
              "full_depth_digest_matches": True,
              "files": {str(path): {"bytes": path.stat().st_size,
                                     "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
                        for path in (raw, session, replay)}}
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
