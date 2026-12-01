#!/usr/bin/env python3
"""Alternate two benchmark binaries on identical input and retain every raw run.

Uses only Python's standard library. Run benchmarks on an otherwise idle host.
Replay binaries must support ot_replay_bench --json (build the same harness
against each version's headers to compare library changes fairly).
"""

import argparse
import csv
import hashlib
import json
import pathlib
import platform
import re
import statistics
import subprocess
import sys


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--baseline", type=pathlib.Path, required=True)
    p.add_argument("--candidate", type=pathlib.Path, required=True)
    p.add_argument("--kind", choices=["engine", "replay"], default="engine")
    p.add_argument("--runs", type=int, default=7)
    p.add_argument("--messages", type=int, default=2_000_000)
    p.add_argument("--file", type=pathlib.Path)
    p.add_argument("--max-orders", type=int, default=32768)
    p.add_argument("--levels", type=int, default=256)
    p.add_argument("--ahead", default="0,16")
    p.add_argument("--out", type=pathlib.Path, required=True)
    a = p.parse_args()
    if a.runs < 1 or a.messages < 1:
        p.error("runs and messages must be positive")
    if a.kind == "replay" and a.file is None:
        p.error("--file is required for replay comparisons")
    a.out.mkdir(parents=True, exist_ok=True)
    records = []
    signature = None

    for run in range(-1, a.runs):  # one unreported warm-up per binary
        order = ["baseline", "candidate"] if run % 2 == 0 else ["candidate", "baseline"]
        for label in order:
            binary = getattr(a, label).resolve()
            name = "%s_%s" % (label, "warmup" if run == -1 else run + 1)
            csvfile = a.out / (name + ".csv")
            if a.kind == "engine":
                cmd = [str(binary), "--strategy", "all", "--messages", str(a.messages),
                       "--csv", str(csvfile)]
            else:
                cmd = [str(binary), "--json", "--max-orders", str(a.max_orders), "--levels", str(a.levels),
                       "--ahead", a.ahead, str(a.file.resolve())]
            result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            (a.out / (name + ".txt")).write_text(result.stdout)
            if result.returncode:
                raise RuntimeError("benchmark failed: %s; see %s" % (cmd, a.out / (name + ".txt")))
            if a.kind == "engine":
                with csvfile.open() as stream:
                    rows = [r for r in csv.DictReader(stream) if r["pass"] == "throughput"]
                if len(rows) != 3:
                    raise RuntimeError("expected all three strategy measurements")
                measured = {r["strategy"]: float(r["mean_ns"]) for r in rows}
                current = [(r["strategy"], int(r["count"])) for r in rows]
                counters = re.findall(r"book updates (\d+), book errors (\d+), exchange replies (\d+)", result.stdout)
                if not counters or any(int(errors) != 0 for _, errors, _ in counters):
                    raise RuntimeError("missing counters or book errors in engine benchmark")
                current.append(counters)
            else:
                rows = [json.loads(line) for line in result.stdout.splitlines()]
                if any(r[k] != 0 for r in rows for k in ["refused", "overflows", "decode_errors", "trailing_bytes"]):
                    raise RuntimeError("benchmark encountered incomplete data")
                rows = [r for r in rows if r["mode"].startswith("books+")]
                if not rows or len({r["checksum"] for r in rows}) != 1:
                    raise RuntimeError("prefetch variants reconstructed different books")
                measured = {r["mode"]: r["ns_per_message"] for r in rows}
                current = [(r["mode"], r["messages"], r["checksum"]) for r in rows]
            if signature is not None and signature != current:
                raise RuntimeError("benchmark outcomes differ; performance comparison refused")
            signature = current
            if run >= 0:
                records.append({"label": label, "run": run + 1, "command": cmd, "ns_per_message": measured})
        print("completed %s" % ("warm-up" if run == -1 else "pair %d/%d" % (run + 1, a.runs)), flush=True)

    summary = {}
    for metric in records[0]["ns_per_message"]:
        summary[metric] = {}
        for label in ["baseline", "candidate"]:
            values = [r["ns_per_message"][metric] for r in records if r["label"] == label]
            summary[metric][label] = {"median_ns": statistics.median(values), "min_ns": min(values),
                                      "max_ns": max(values), "samples_ns": values}
        baseline = summary[metric]["baseline"]["median_ns"]
        candidate = summary[metric]["candidate"]["median_ns"]
        summary[metric]["throughput_gain_percent"] = 100 * (baseline / candidate - 1)
        summary[metric]["cost_reduction_percent"] = 100 * (1 - candidate / baseline)

    environment = {"platform": platform.platform(), "architecture": platform.machine(),
                   "python": sys.version, "pinned": False}
    if platform.system() == "Darwin":
        cpu = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        banner = re.search(r"^\s+cpu\s+(.+)$", result.stdout, re.MULTILINE)
        environment["cpu"] = cpu.stdout.strip() if cpu.returncode == 0 else (
            banner.group(1) if banner else "unavailable in sandbox")
    output = {"environment": environment, "arguments": {k: str(v) for k, v in vars(a).items()},
              "outcome_signature": signature, "summary": summary, "runs": records}
    if a.file:
        sha = hashlib.sha256()
        with a.file.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1 << 20), b""):
                sha.update(chunk)
        output["input_sha256"] = sha.hexdigest()
    (a.out / "summary.json").write_text(json.dumps(output, indent=2) + "\n")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
