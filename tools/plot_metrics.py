#!/usr/bin/env python3
"""Charts for the README, built from the raw result files in results/ and from the repository itself.

    python3 tools/plot_metrics.py            # writes docs/img/{replay_speedup,real_day,codebase}.png
"""
import json
import pathlib
import re
import subprocess
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

ROOT = pathlib.Path(__file__).resolve().parent.parent
IMG = ROOT / "docs" / "img"
BLUE, GREEN, AMBER, GREY, RED = "#2563eb", "#16a34a", "#d97706", "#64748b", "#dc2626"


def clean(ax):
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.grid(axis="x", alpha=0.25)


# ---------------------------------------------------------------------------------------------
def replay_speedup():
    text = (ROOT / "results" / "replay_bench_apple_m1.txt").read_text()
    before = {k: float(v) for k, v in re.findall(r"^(slice|day)\s+books:\s+([\d.]+) ns/msg", text, re.M)}
    sections = re.split(r"^== ", text, flags=re.M)
    slice_sec = next(s for s in sections if s.startswith("first 2 GB"))
    day_sec = next(s for s in sections if s.startswith("whole day"))

    def rows(sec):
        return {m.group(1): float(m.group(2)) for m in re.finditer(r"^(books\+pf\d+)\s+\d+\s+[\d.]+\s+[\d.]+\s+([\d.]+)", sec, re.M)}

    s_rows, d_rows = rows(slice_sec), rows(day_sec)
    data = {
        "First 2 GB\n(in memory)": (before["slice"], s_rows["books+pf0"], min(s_rows.values())),
        "Whole day, 8.25 GB\n(includes disk reads)": (before["day"], d_rows["books+pf0"], min(d_rows.values())),
    }
    fig, ax = plt.subplots(figsize=(9, 4.2), dpi=160)
    labels = ["original", "+ new layout and search", "+ prefetch hints"]
    colors = [GREY, BLUE, GREEN]
    width = 0.26
    for i, (name, vals) in enumerate(data.items()):
        for j, v in enumerate(vals):
            x = i + (j - 1) * width
            ax.barh(x, v, height=width * 0.9, color=colors[j], label=labels[j] if i == 0 else None)
            ax.text(v + 3, x, f"{v:.0f} ns  ({1000 / v:.1f} M msg/s)", va="center", fontsize=8)
    ax.set_yticks(range(len(data)))
    ax.set_yticklabels(list(data), fontsize=9)
    ax.invert_yaxis()
    ax.set_xlabel("nanoseconds per message (lower is better)")
    ax.set_xlim(0, max(max(v) for v in data.values()) * 1.45)
    ax.set_title("Feed replay: decode + order books on real Nasdaq data", fontsize=11)
    ax.legend(frameon=False, fontsize=8, loc="lower right")
    clean(ax)
    fig.tight_layout()
    fig.savefig(IMG / "replay_speedup.png")


# ---------------------------------------------------------------------------------------------
NAMES = {"A": "Add order", "D": "Delete", "U": "Replace", "E": "Executed", "I": "NOII (not modelled)",
         "X": "Partial cancel", "F": "Add (MPID)", "P": "Trade", "L": "Participant position (not modelled)"}


def real_day():
    text = (ROOT / "results" / "real_data_nasdaq_2019-12-30.txt").read_text()
    mix = [(m.group(1), int(m.group(2)), float(m.group(3)))
           for m in re.finditer(r"^\s+'(\w)'\*?\s+(\d+)\s+([\d.]+)%", text, re.M)]
    total = int(re.search(r"^messages\s+(\d+)", text, re.M).group(1))
    top = [(m.group(1), int(m.group(2))) for m in re.finditer(r"^\s+([A-Z]+)\s+\d+\s+(\d+)\s+-\s+-", text, re.M)][:5]
    shown = mix[:8]
    rest = total - sum(n for _, n, _ in shown)
    shown.append(("other", rest, 100.0 * rest / total))

    fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 4.2), dpi=160, gridspec_kw={"width_ratios": [1.5, 1]})
    names = [NAMES.get(k, "other types") if k != "other" else "other types" for k, _, _ in shown]
    a1.barh(range(len(shown)), [n / 1e6 for _, n, _ in shown], color=BLUE)
    for i, (_, n, pct) in enumerate(shown):
        a1.text(n / 1e6 + 1.5, i, f"{n / 1e6:.1f} M  ({pct:.1f}%)", va="center", fontsize=8)
    a1.set_yticks(range(len(shown)))
    a1.set_yticklabels(names, fontsize=9)
    a1.invert_yaxis()
    a1.set_xlim(0, max(n for _, n, _ in shown) / 1e6 * 1.4)
    a1.set_xlabel("messages (millions)")
    a1.set_title(f"What a real trading day looks like: {total / 1e6:.1f} M messages", fontsize=10)
    clean(a1)

    a2.barh(range(len(top)), [n / 1e6 for _, n in top], color=GREEN)
    for i, (s, n) in enumerate(top):
        a2.text(n / 1e6 + 0.04, i, f"{n / 1e6:.2f} M", va="center", fontsize=8)
    a2.set_yticks(range(len(top)))
    a2.set_yticklabels([s for s, _ in top], fontsize=9)
    a2.invert_yaxis()
    a2.set_xlim(0, max(n for _, n in top) / 1e6 * 1.3)
    a2.set_xlabel("messages (millions)")
    a2.set_title("Most active of 8,906 instruments", fontsize=10)
    clean(a2)
    fig.text(0.5, 0.015, "Nasdaq TotalView-ITCH 5.0 sample, 30 December 2019: processed with zero errors and zero live orders at the close",
             ha="center", fontsize=9)
    fig.tight_layout(rect=(0, 0.07, 1, 1))
    fig.savefig(IMG / "real_day.png")


# ---------------------------------------------------------------------------------------------
def codebase():
    out = subprocess.run([sys.executable, str(ROOT / "tools" / "code_metrics.py"), "--json"],
                         capture_output=True, text=True, check=True).stdout
    data = json.loads(out)
    mods = data["modules"]
    names = list(mods)
    fig, ax = plt.subplots(figsize=(9, 4.8), dpi=160)
    h = 0.38
    for i, m in enumerate(names):
        ax.barh(i - h / 2, mods[m]["lib_loc"], height=h, color=BLUE, label="library code" if i == 0 else None)
        ax.barh(i + h / 2, mods[m]["loc"], height=h, color=GREEN, label="test code" if i == 0 else None)
        ax.text(mods[m]["loc"] + 40, i + h / 2, f"{mods[m]['cases']} test cases", va="center", fontsize=8)
    ax.set_yticks(range(len(names)))
    ax.set_yticklabels(names, fontsize=9)
    ax.invert_yaxis()
    ax.set_xlim(0, max(v["loc"] for v in mods.values()) * 1.25)
    ax.set_xlabel("lines of C++")
    t = data["totals"]
    ax.set_title(f"{t['lib_loc']:,} lines of library code, {t['test_loc']:,} lines of tests "
                 f"({t['test_loc'] / t['lib_loc']:.1f}x), {t['test_cases']} test cases", fontsize=10)
    ax.legend(frameon=False, fontsize=8, loc="lower right")
    clean(ax)
    fig.tight_layout()
    fig.savefig(IMG / "codebase.png")


if __name__ == "__main__":
    replay_speedup()
    real_day()
    codebase()
    print("wrote", ", ".join(p.name for p in sorted(IMG.glob("*.png"))))
