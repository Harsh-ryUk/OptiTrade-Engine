#!/usr/bin/env python3
"""Render the 1280x640 repository social preview card.

    python3 tools/social_preview.py docs/img/social_preview.png
"""
import sys
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch

BG, FG, DIM, ACCENT = "#0f172a", "#f8fafc", "#94a3b8", "#38bdf8"

ROOT = Path(__file__).resolve().parent.parent
LATENCY = json.loads((ROOT / "results/live_coinbase_p99_2026-12-01/comparison.json").read_text())
STATS = [
    ("268.7 M", "Nasdaq messages in\nfull-day validation"),
    ("13.79 M/s", "warm full-day Nasdaq\ndecode + book replay"),
    (f"{LATENCY['update_batch_ns']['p99_ns']['after'] / 1000:.2f} µs", "local JSON + book\nupdate p99 per batch"),
    ("690", "test cases + replay smoke\nwith optional live build"),
]


def main(dst):
    fig = plt.figure(figsize=(12.8, 6.4), dpi=100)
    fig.patch.set_facecolor(BG)
    ax = fig.add_axes([0, 0, 1, 1])
    ax.set_xlim(0, 1280)
    ax.set_ylim(0, 640)
    ax.axis("off")

    ax.text(64, 540, "OptiTrade", color=FG, fontsize=54, fontweight="bold", va="center")
    ax.text(64, 470, "C++20 market data, full-depth books, live crypto viewer", color=ACCENT, fontsize=22, va="center")
    ax.text(64, 425, "Nasdaq ITCH 5.0 market data  >  order books  >  strategy  >  risk  >  OUCH 4.2 orders",
            color=DIM, fontsize=15, va="center")

    x = 64
    for big, small in STATS:
        ax.add_patch(FancyBboxPatch((x, 150), 270, 190, boxstyle="round,pad=0,rounding_size=14",
                                    fc="#1e293b", ec="#334155", lw=1.5))
        ax.text(x + 135, 285, big, color=FG, fontsize=34, fontweight="bold", ha="center", va="center")
        ax.text(x + 135, 205, small, color=DIM, fontsize=13, ha="center", va="center", linespacing=1.4)
        x += 290

    ax.text(64, 78, "59.4% lower local batch p99   |   allocation-free Nasdaq path   |   validated live replay",
            color=DIM, fontsize=14, va="center")
    ax.text(64, 40, "github.com/Harsh-ryUk/OptiTrade-Engine", color=ACCENT, fontsize=14, va="center")
    fig.savefig(dst, facecolor=BG)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
