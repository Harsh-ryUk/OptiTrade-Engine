#!/usr/bin/env python3
"""Capture the real C++ viewer and render its terminal frames as GIF/PNG.

Requires Pillow and pyte. Run after building the optional live target:
    python3 tools/render_live_demo.py
Raw ANSI and Coinbase frames stay in the ignored build/readme-demo/ directory.
The animation is a recording of real terminal output, not a simulated book.
"""
import argparse
import codecs
import datetime
import fcntl
import hashlib
import json
import os
from pathlib import Path
import pty
import select
import struct
import subprocess
import termios
import time

from PIL import Image, ImageDraw, ImageFont
import pyte

ROOT = Path(__file__).resolve().parent.parent
BG, PANEL, FG, DIM = "#0b1019", "#111a27", "#dce6f2", "#8394a8"
COLORS = {"default": FG, "black": BG, "red": "#fb7185", "green": "#54d6ac",
          "brown": "#e4bf72", "yellow": "#e4bf72", "blue": "#70a5ff",
          "magenta": "#c39bff", "cyan": "#71d4e5", "white": FG}


def font_path():
    for path in ("/System/Library/Fonts/Menlo.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"):
        if Path(path).exists():
            return path
    raise SystemExit("Install Menlo or DejaVu Sans Mono to render terminal text")


def render(screen, font, small):
    cell_w = font.getlength("M")
    width = round(screen.columns * cell_w) + 64
    height = screen.lines * 21 + 118
    image = Image.new("RGB", (width, height), BG)
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle((12, 12, width - 13, height - 13), radius=14, fill=PANEL, outline="#263448")
    for index, color in enumerate(("#fb7185", "#e4bf72", "#54d6ac")):
        x = 31 + index * 20
        draw.ellipse((x, 31, x + 9, 40), fill=color)
    draw.text((108, 28), "OptiTrade / public BTC-USD order book", font=small, fill=DIM)
    draw.line((24, 57, width - 25, 57), fill="#263448")
    for row in range(screen.lines):
        for col in range(screen.columns):
            cell = screen.buffer[row][col]
            if cell.data and cell.data != " ":
                color = COLORS.get(cell.fg, "#" + cell.fg if len(cell.fg) == 6 else FG)
                draw.text((32 + col * cell_w, 75 + row * 21), cell.data, font=font, fill=color)
    draw.text((32, height - 35), "Recorded live public feed  /  actual C++ terminal output", font=small, fill=DIM)
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=22)
    parser.add_argument("--output-dir", type=Path, default=ROOT / "docs/img")
    parser.add_argument("--executable", type=Path, default=ROOT / "build/live/ot_live_book")
    args = parser.parse_args()
    if args.seconds < 16 or args.seconds > 60:
        parser.error("Use 16..60 seconds so a reconnect can be captured")
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    capture = ROOT / "build/readme-demo" / stamp
    capture.mkdir(parents=True)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    raw_feed = capture / "coinbase.jsonl"
    command = [str(args.executable), "--product", "BTC-USD", "--depth", "7", "--duration", str(args.seconds),
               "--record", str(raw_feed)]
    master, slave = pty.openpty()
    columns, rows = 108, 22
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))
    proc = subprocess.Popen(command, stdin=slave, stdout=slave, stderr=slave)
    os.close(slave)
    screen = pyte.Screen(columns, rows)
    stream = pyte.Stream(screen)
    decoder = codecs.getincrementaldecoder("utf-8")("replace")
    font = ImageFont.truetype(font_path(), 14)
    small = ImageFont.truetype(font_path(), 12)
    start, next_frame = time.monotonic(), 0.0
    frames, screens, raw = [], [], bytearray()
    resync_sent = False
    try:
        while proc.poll() is None:
            elapsed = time.monotonic() - start
            if elapsed > args.seconds + 10:
                raise RuntimeError("Terminal capture exceeded its time limit")
            if elapsed >= 10 and not resync_sent:
                os.write(master, b"r")
                resync_sent = True
            if select.select([master], [], [], 0.05)[0]:
                try:
                    data = os.read(master, 131072)
                except OSError:
                    break
                raw.extend(data)
                stream.feed(decoder.decode(data))
            if elapsed >= next_frame:
                text = "\n".join(screen.display)
                # Include the initial connection once there is real terminal text.
                if "OptiTrade |" in text:
                    frames.append(render(screen, font, small))
                    screens.append(text)
                next_frame = elapsed + 0.25
        proc.wait(timeout=5)
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=5)
        os.close(master)
    (capture / "terminal.ansi").write_bytes(raw)
    live = [i for i, text in enumerate(screens) if " | LIVE" in text]
    if proc.returncode or len(live) < 8:
        raise SystemExit(f"Live capture failed: exit={proc.returncode}, live_frames={len(live)}")
    # Start at the first live book; retain the later real resync/snapshot transition.
    frames = frames[live[0]:]
    poster = frames[-1]
    poster.save(args.output_dir / "live_book.png", optimize=True)
    palette = poster.quantize(colors=128)
    indexed = [frame.quantize(palette=palette, dither=Image.Dither.NONE) for frame in frames]
    indexed[0].save(args.output_dir / "live_book.gif", save_all=True, append_images=indexed[1:],
                    duration=250, loop=0, optimize=True, disposal=1)
    messages = [json.loads(line) for line in raw_feed.read_text().splitlines()]
    metadata = {"source": "Actual C++ viewer connected to Coinbase public WebSocket", "captured_at_utc": stamp,
                "command": [str(Path(command[0]).relative_to(ROOT)), *command[1:-1], str(raw_feed.relative_to(ROOT))],
                "recording_is_live_stream": False, "animation": "Recorded live terminal frames, rendered with pyte/Pillow",
                "resync_key_sent": resync_sent, "snapshots": sum(m.get("type") == "snapshot" for m in messages),
                "update_batches": sum(m.get("type") == "l2update" for m in messages),
                "raw_feed_sha256": hashlib.sha256(raw_feed.read_bytes()).hexdigest(),
                "terminal_sha256": hashlib.sha256(raw).hexdigest(), "sampled_frames": len(frames),
                "encoded_frames": Image.open(args.output_dir / "live_book.gif").n_frames,
                "sample_interval_ms": 250, "columns": columns, "rows": rows,
                "image_pixels": list(poster.size), "executable_sha256": hashlib.sha256(args.executable.read_bytes()).hexdigest()}
    (args.output_dir / "live_demo_capture.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
