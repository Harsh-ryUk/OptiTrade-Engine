#!/usr/bin/env python3
"""Per-module code and test metrics, computed from the repository itself.

    python3 tools/code_metrics.py            # markdown table
    python3 tools/code_metrics.py --json     # machine readable (used by plot_metrics.py)
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Which module each test file belongs to (first match wins).
TEST_MODULE = [
    (r"test_live_book", "live"),
    (r"test_core_", "core"), (r"test_itch_", "itch"), (r"test_ouch_", "ouch"),
    (r"test_mold64|test_udp_loopback", "net"), (r"test_risk_", "risk"),
    (r"test_order_book|test_market_books|test_book_", "book"),
    (r"test_order_manager|test_oms_", "oms"), (r"test_strategy_", "strategy"),
    (r"test_exchange_sim|test_synthetic_market", "sim"), (r"test_capture", "replay"),
    (r"test_backtest|test_determinism|test_replay_bench", "replay"), (r"test_engine", "engine"),
    (r"test_udp_pipeline", "net"),
]
ORDER = ["core", "itch", "ouch", "net", "book", "risk", "oms", "strategy", "sim", "replay", "engine", "live"]


def loc(path):
    return sum(1 for _ in path.open(errors="replace"))


def main():
    lib = {m: 0 for m in ORDER}
    for m in ORDER:
        for f in (ROOT / "include" / "optitrade" / m).glob("*.hpp"):
            lib[m] += loc(f)
    tests = {m: {"loc": 0, "cases": 0, "programs": 0} for m in ORDER}
    for f in sorted((ROOT / "tests").glob("test_*.cpp")):
        mod = next((m for pat, m in TEST_MODULE if re.search(pat, f.name)), None)
        if mod is None:
            sys.exit(f"unmapped test file: {f.name}")
        text = f.read_text(errors="replace")
        tests[mod]["loc"] += text.count("\n")
        tests[mod]["cases"] += len(re.findall(r"^OT_TEST\(", text, re.M))
        tests[mod]["programs"] += 1
    helpers = sum(loc(f) for f in (ROOT / "tests").glob("*.hpp"))
    apps = sum(loc(f) for f in (ROOT / "apps").glob("*.cpp"))
    fuzz = sum(loc(f) for f in (ROOT / "fuzz").glob("*") if f.is_file())
    out = {
        "modules": {m: {"lib_loc": lib[m], **tests[m]} for m in ORDER},
        "totals": {
            "lib_loc": sum(lib.values()),
            "test_loc": sum(t["loc"] for t in tests.values()) + helpers,
            "test_cases": sum(t["cases"] for t in tests.values()),
            "test_programs": sum(t["programs"] for t in tests.values()),
            "apps_loc": apps,
            "fuzz_loc": fuzz,
            "fuzz_targets": len(list((ROOT / "fuzz").glob("fuzz_*.cpp"))),
            "apps": len(list((ROOT / "apps").glob("ot_*.cpp"))),
        },
    }
    if "--json" in sys.argv:
        print(json.dumps(out, indent=2))
        return
    print("| Module | Library lines | Test lines | Test cases | Test programs |")
    print("|---|---:|---:|---:|---:|")
    for m, v in out["modules"].items():
        print(f"| `{m}` | {v['lib_loc']:,} | {v['loc']:,} | {v['cases']} | {v['programs']} |")
    t = out["totals"]
    print(f"| **total** | **{t['lib_loc']:,}** | **{t['test_loc']:,}** | **{t['test_cases']}** | **{t['test_programs']}** |")


if __name__ == "__main__":
    main()
