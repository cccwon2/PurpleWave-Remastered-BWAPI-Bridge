#!/usr/bin/env python3
"""Compact always-on-top bridge HUD overlay — tkinter + stdlib only.

Data sources:
  --demo              simulated live metrics
  --log PATH          tail/parse bridge.log
  --api URL           poll dashboard GET /api/snapshot (default)

See tools/overlay/README.md.
"""

from __future__ import annotations

import argparse
import json
import sys
import tkinter as tk
import urllib.error
import urllib.request
from pathlib import Path
from typing import Optional, Tuple

import overlay_state as st

BG = "#0d1117"
FG = "#e6edf3"
MUTED = "#8b949e"
ACCENT = "#58a6ff"
OK = "#3fb950"
BAD = "#f85149"
PAD_X = 10
PAD_Y = 8
CORNERS = ("TopRight", "TopLeft", "BottomRight", "BottomLeft")


def repo_root_from_here() -> Path:
    return Path(__file__).resolve().parents[2]


def resolve_log_path(explicit: Optional[str], root: Path) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    candidates = [
        root / "native" / "build-win32" / "Release" / "bridge.log",
        root / "bridge.log",
    ]
    for c in candidates:
        if c.is_file():
            return c.resolve()
    return candidates[0].resolve()


def fetch_api_snapshot(url: str, timeout: float = 2.0) -> dict:
    req = urllib.request.Request(url, headers={"Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        raw = resp.read()
    return st.parse_api_snapshot(raw)


def corner_xy(
    screen_w: int, screen_h: int, win_w: int, win_h: int, corner: str, margin: int = 16
) -> Tuple[int, int]:
    c = corner if corner in CORNERS else "TopRight"
    if c == "TopLeft":
        return margin, margin
    if c == "TopRight":
        return max(margin, screen_w - win_w - margin), margin
    if c == "BottomLeft":
        return margin, max(margin, screen_h - win_h - margin)
    return max(margin, screen_w - win_w - margin), max(
        margin, screen_h - win_h - margin
    )


class HudOverlay:
    def __init__(
        self,
        *,
        mode: str,
        api_url: str,
        log_path: Optional[Path],
        opacity: float,
        corner: str,
        poll_ms: int,
    ) -> None:
        self.mode = mode
        self.api_url = api_url
        self.log_path = log_path
        self.opacity = max(0.2, min(1.0, float(opacity)))
        self.corner = corner if corner in CORNERS else "TopRight"
        self.poll_ms = max(250, int(poll_ms))
        self.tracker = st.ConnectionTracker()
        self.demo = st.DemoFeed() if mode == "demo" else None
        self._drag_x = 0
        self._drag_y = 0

        self.root = tk.Tk()
        self.root.title("Bridge HUD")
        self.root.configure(bg=BG)
        self.root.overrideredirect(True)
        self.root.attributes("-topmost", True)
        try:
            self.root.attributes("-alpha", self.opacity)
        except tk.TclError:
            pass

        self.panel = tk.Frame(self.root, bg=BG, padx=PAD_X, pady=PAD_Y)
        self.panel.pack(fill=tk.BOTH, expand=True)

        self.lbl_header = tk.Label(
            self.panel,
            text="BRIDGE HUD",
            bg=BG,
            fg=MUTED,
            font=("Segoe UI", 8, "bold"),
            anchor="w",
        )
        self.lbl_header.pack(fill=tk.X)

        self.lbl_time = tk.Label(
            self.panel,
            text="00:00  ·  frame 0",
            bg=BG,
            fg=FG,
            font=("Consolas", 12, "bold"),
            anchor="w",
        )
        self.lbl_time.pack(fill=tk.X, pady=(2, 0))

        self.lbl_apm = tk.Label(
            self.panel,
            text="APM  —",
            bg=BG,
            fg=ACCENT,
            font=("Consolas", 11),
            anchor="w",
        )
        self.lbl_apm.pack(fill=tk.X)

        self.lbl_spark = tk.Label(
            self.panel,
            text="",
            bg=BG,
            fg=ACCENT,
            font=("Consolas", 10),
            anchor="w",
        )
        self.lbl_spark.pack(fill=tk.X)

        self.lbl_drops = tk.Label(
            self.panel,
            text="Dedup —  ·  RL —",
            bg=BG,
            fg=MUTED,
            font=("Consolas", 9),
            anchor="w",
        )
        self.lbl_drops.pack(fill=tk.X, pady=(2, 0))

        self.lbl_badge = tk.Label(
            self.panel,
            text="● IDLE",
            bg=BG,
            fg=MUTED,
            font=("Segoe UI", 9, "bold"),
            anchor="w",
        )
        self.lbl_badge.pack(fill=tk.X, pady=(4, 0))

        for widget in (
            self.root,
            self.panel,
            self.lbl_header,
            self.lbl_time,
            self.lbl_apm,
            self.lbl_spark,
            self.lbl_drops,
            self.lbl_badge,
        ):
            widget.bind("<ButtonPress-1>", self._on_drag_start)
            widget.bind("<B1-Motion>", self._on_drag_motion)
            widget.bind("<Button-3>", self._on_right_click)

        self.menu = tk.Menu(self.root, tearoff=0)
        self.menu.add_command(label="Opacity 100%", command=lambda: self._set_opacity(1.0))
        self.menu.add_command(label="Opacity 82%", command=lambda: self._set_opacity(0.82))
        self.menu.add_command(label="Opacity 60%", command=lambda: self._set_opacity(0.60))
        self.menu.add_command(label="Opacity 40%", command=lambda: self._set_opacity(0.40))
        self.menu.add_separator()
        self.menu.add_command(label="Reset position", command=self._reset_position)
        self.menu.add_separator()
        self.menu.add_command(label="Quit", command=self.root.destroy)

        self.root.update_idletasks()
        self._place_corner()
        self.root.after(50, self._tick)

    def _place_corner(self) -> None:
        self.root.update_idletasks()
        w = max(self.root.winfo_reqwidth(), 200)
        h = max(self.root.winfo_reqheight(), 90)
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()
        x, y = corner_xy(sw, sh, w, h, self.corner)
        self.root.geometry(f"{w}x{h}+{x}+{y}")

    def _reset_position(self) -> None:
        self._place_corner()

    def _set_opacity(self, value: float) -> None:
        self.opacity = max(0.2, min(1.0, float(value)))
        try:
            self.root.attributes("-alpha", self.opacity)
        except tk.TclError:
            pass

    def _on_drag_start(self, event: tk.Event) -> None:
        self._drag_x = event.x_root - self.root.winfo_x()
        self._drag_y = event.y_root - self.root.winfo_y()

    def _on_drag_motion(self, event: tk.Event) -> None:
        x = event.x_root - self._drag_x
        y = event.y_root - self._drag_y
        self.root.geometry(f"+{x}+{y}")

    def _on_right_click(self, event: tk.Event) -> None:
        try:
            self.menu.tk_popup(event.x_root, event.y_root)
        finally:
            self.menu.grab_release()

    def _error_metrics(self) -> st.HudMetrics:
        stalled = self.tracker.seen_live
        return st.HudMetrics(
            frame=self.tracker.last_frame,
            game_time=st.format_game_time(self.tracker.last_frame),
            connection="STALL" if stalled else "IDLE",
            alert=stalled,
            alert_reasons=["stall"] if stalled else [],
            source=self.mode,
        )

    def _poll_metrics(self) -> st.HudMetrics:
        try:
            if self.mode == "demo" and self.demo is not None:
                snap = self.demo.next_snapshot()
                return st.snapshot_to_metrics(snap, self.tracker, source="demo")
            if self.mode == "log" and self.log_path is not None:
                text = st.read_log_tail(self.log_path)
                if not text:
                    empty = {
                        "max_frame": 0,
                        "apm": {"current": 0.0, "series": []},
                        "drops": {"dedup_rate": 0.0, "rate_limit_rate": 0.0},
                        "log_missing": True,
                    }
                    return st.snapshot_to_metrics(empty, self.tracker, source="log")
                parsed = st.parse_bridge_log(text)
                return st.snapshot_to_metrics(parsed, self.tracker, source="log")
            snap = fetch_api_snapshot(self.api_url)
            return st.snapshot_to_metrics(snap, self.tracker, source="api")
        except (
            urllib.error.URLError,
            urllib.error.HTTPError,
            TimeoutError,
            OSError,
            ValueError,
            json.JSONDecodeError,
        ):
            return self._error_metrics()

    def _apply(self, m: st.HudMetrics) -> None:
        alert = m.alert
        fg_main = BAD if alert else FG
        spike = "apm_spike" in m.alert_reasons
        fg_apm = BAD if spike else ACCENT
        if m.connection == "LIVE":
            badge_fg = OK
        elif m.connection == "STALL":
            badge_fg = BAD
        else:
            badge_fg = MUTED

        self.lbl_time.configure(
            text=f"{m.game_time}  ·  frame {m.frame}",
            fg=fg_main,
        )
        self.lbl_apm.configure(text=f"APM  {m.apm:.0f}", fg=fg_apm)
        self.lbl_spark.configure(text=st.sparkline_bars(m.apm_history), fg=fg_apm)
        self.lbl_drops.configure(
            text=f"Dedup {st.pct(m.dedup_rate)}  ·  RL {st.pct(m.rate_limit_rate)}",
            fg=BAD if alert and m.connection == "STALL" else MUTED,
        )
        self.lbl_badge.configure(text=f"● {m.connection}", fg=badge_fg)
        if alert:
            self.lbl_header.configure(text="BRIDGE HUD ⚠", fg=BAD)
        else:
            self.lbl_header.configure(text="BRIDGE HUD", fg=MUTED)

    def _tick(self) -> None:
        self._apply(self._poll_metrics())
        self.root.after(self.poll_ms, self._tick)

    def run(self) -> None:
        self.root.mainloop()


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Compact bridge HUD overlay (tkinter).")
    src = p.add_mutually_exclusive_group()
    src.add_argument(
        "--demo",
        action="store_true",
        help="Simulated live data (no log/API required).",
    )
    src.add_argument(
        "--log",
        metavar="PATH",
        default=None,
        help="Tail/parse bridge.log instead of polling the dashboard API.",
    )
    p.add_argument(
        "--api",
        default=st.DEFAULT_API,
        help=f"Dashboard snapshot URL (default: {st.DEFAULT_API}).",
    )
    p.add_argument(
        "--opacity",
        type=float,
        default=st.DEFAULT_ALPHA,
        help=f"Window alpha 0.2–1.0 (default {st.DEFAULT_ALPHA}).",
    )
    p.add_argument(
        "--corner",
        choices=list(CORNERS),
        default="TopRight",
        help="Initial screen corner (default TopRight).",
    )
    p.add_argument(
        "--poll-ms",
        type=int,
        default=st.DEFAULT_POLL_MS,
        help=f"Refresh interval in ms (default {st.DEFAULT_POLL_MS}).",
    )
    p.add_argument(
        "--repo-root",
        default="",
        help="Repo root for default bridge.log discovery.",
    )
    return p


def main(argv: Optional[list] = None) -> int:
    args = build_arg_parser().parse_args(argv)
    root = (
        Path(args.repo_root).expanduser().resolve()
        if args.repo_root
        else repo_root_from_here()
    )

    if args.demo:
        mode = "demo"
        log_path: Optional[Path] = None
    elif args.log is not None:
        mode = "log"
        log_path = resolve_log_path(args.log, root)
    else:
        mode = "api"
        log_path = None

    app = HudOverlay(
        mode=mode,
        api_url=args.api,
        log_path=log_path,
        opacity=args.opacity,
        corner=args.corner,
        poll_ms=args.poll_ms,
    )
    app.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
