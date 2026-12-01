#!/usr/bin/env python3
"""Generate the README live latency chart from the seven-pair result artifact.

Requires Matplotlib: python3 tools/plot_live_latency.py
"""
import json
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

ROOT = Path(__file__).resolve().parent.parent


def main():
    result = json.loads((ROOT / "results/live_coinbase_p99_2026-12-01/comparison.json").read_text())
    rows = result["update_batch_ns"]
    labels, keys = ["Median / p50", "p95", "p99"], ["p50_ns", "p95_ns", "p99_ns"]
    before = [rows[k]["before"] / 1000 for k in keys]
    after = [rows[k]["after"] / 1000 for k in keys]
    bg, panel, fg, dim = "#0b1019", "#111a27", "#dce6f2", "#8394a8"
    plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 11})
    fig, ax = plt.subplots(figsize=(11.5, 5.4), dpi=140)
    fig.patch.set_facecolor(bg)
    ax.set_facecolor(bg)
    y = np.arange(3)
    for values, offset, color, label in [(before, -0.18, "#61758e", "DOM baseline"),
                                         (after, 0.18, "#54d6ac", "SAX + reusable buffers")]:
        bars = ax.barh(y + offset, values, height=0.27, color=color, label=label, zorder=3)
        for bar, value in zip(bars, values):
            ax.text(value + 0.45, bar.get_y() + bar.get_height() / 2, f"{value:.2f} µs", color=fg, va="center", fontsize=11)
    ax.set_yticks(y, labels, color=fg)
    ax.invert_yaxis()
    ax.set_xlim(0, 31)
    ax.set_xticks([0, 5, 10, 15, 20, 25, 30])
    ax.tick_params(axis="x", colors=dim, length=0)
    ax.tick_params(axis="y", length=0, pad=15)
    ax.grid(axis="x", color="#263448", linewidth=0.7, zorder=0)
    ax.set_xlabel("Local JSON parsing + full-depth book update per batch (lower is better)", color=dim, labelpad=12)
    for spine in ax.spines.values(): spine.set_visible(False)
    legend = ax.legend(loc="upper right", frameon=True, facecolor=panel, edgecolor="#263448", labelcolor=fg, fontsize=10)
    legend.get_frame().set_alpha(1)
    fig.text(0.08, 0.93, "Less allocation. Lower tail latency.", color=fg, fontsize=23, weight="bold")
    reduction = rows["p99_ns"]["reduction_percent"]
    fig.text(0.08, 0.865, f"{reduction:.1f}% lower p99  ·  Apple M5  ·  7 alternating before/after pairs", color="#54d6ac", fontsize=12)
    fig.text(0.08, 0.035, "Warm recorded trace · median of per-run statistics · network, TLS, recording and display excluded", color=dim, fontsize=9)
    fig.subplots_adjust(left=0.17, right=0.96, bottom=0.18, top=0.77)
    fig.savefig(ROOT / "docs/img/live_latency.png", facecolor=bg)
    plt.close(fig)


if __name__ == "__main__":
    main()
