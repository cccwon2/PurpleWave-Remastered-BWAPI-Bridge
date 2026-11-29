#!/usr/bin/env python3
"""Windows desktop GUI control panel for the Remaster BWAPI bridge.

tkinter + ttk dark theme, stdlib only. All business logic lives in gui_backend.py.
"""

from __future__ import annotations

import argparse
import sys
import webbrowser
from pathlib import Path
from typing import Any, Dict, List, Optional

_HERE = Path(__file__).resolve().parent
if str(_HERE) not in sys.path:
    sys.path.insert(0, str(_HERE))

from gui_backend import (  # noqa: E402
    DEFAULT_DASHBOARD_URL,
    GuiBackend,
    LaunchOptions,
    demo_log_lines,
    filter_log_lines,
    find_repo_root,
)

try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
except ImportError:  # pragma: no cover — Linux CI images often omit tk
    tk = None  # type: ignore[assignment]
    filedialog = messagebox = ttk = None  # type: ignore[assignment]

# Dark palette (ttk + classic widgets)
BG = "#1e1e1e"
BG2 = "#2a2a2a"
BG3 = "#333333"
FG = "#e6e6e6"
FG_DIM = "#9a9a9a"
ACCENT = "#3d8bfd"
OK = "#3dd68c"
WARN = "#f5a524"
FAIL = "#f31260"
START = "#2f9e44"
STOP = "#c92a2a"


def apply_dark_theme(root: Any) -> None:
    root.configure(bg=BG)
    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure(".", background=BG, foreground=FG, fieldbackground=BG2, bordercolor=BG3)
    style.configure("TFrame", background=BG)
    style.configure("TLabelframe", background=BG, foreground=FG)
    style.configure("TLabelframe.Label", background=BG, foreground=FG)
    style.configure("TLabel", background=BG, foreground=FG)
    style.configure("TCheckbutton", background=BG, foreground=FG)
    style.configure("TButton", background=BG3, foreground=FG, padding=6)
    style.map("TButton", background=[("active", ACCENT)])
    style.configure("Accent.TButton", background=ACCENT, foreground="#fff")
    style.configure("Start.TButton", background=START, foreground="#fff", padding=(18, 10))
    style.map("Start.TButton", background=[("active", "#40c057")])
    style.configure("Stop.TButton", background=STOP, foreground="#fff", padding=(18, 10))
    style.map("Stop.TButton", background=[("active", "#e03131")])
    style.configure("TEntry", fieldbackground=BG2, foreground=FG, insertcolor=FG)
    style.configure("TCombobox", fieldbackground=BG2, foreground=FG, background=BG2)
    style.map("TCombobox", fieldbackground=[("readonly", BG2)], foreground=[("readonly", FG)])
    style.configure("TNotebook", background=BG, borderwidth=0)
    style.configure("TNotebook.Tab", background=BG2, foreground=FG_DIM, padding=(12, 6))
    style.map(
        "TNotebook.Tab",
        background=[("selected", BG3)],
        foreground=[("selected", FG)],
    )
    style.configure(
        "Treeview",
        background=BG2,
        foreground=FG,
        fieldbackground=BG2,
        borderwidth=0,
        rowheight=24,
    )
    style.configure("Treeview.Heading", background=BG3, foreground=FG)
    style.map("Treeview", background=[("selected", ACCENT)])
    style.configure("Status.TLabel", background=BG2, foreground=FG, padding=6)
    style.configure("BadgePASS.TLabel", background=OK, foreground="#111", padding=(8, 2))
    style.configure("BadgeWARN.TLabel", background=WARN, foreground="#111", padding=(8, 2))
    style.configure("BadgeFAIL.TLabel", background=FAIL, foreground="#fff", padding=(8, 2))
    style.configure("BadgeIDLE.TLabel", background=BG3, foreground=FG, padding=(8, 2))


class ControlPanelApp:
    def __init__(self, backend: GuiBackend) -> None:
        if tk is None or ttk is None:
            raise RuntimeError(
                "tkinter is not available in this Python. "
                "On Windows use the official installer (tcl/tk included); "
                "on Linux install python3-tk."
            )
        self.backend = backend
        self.root = tk.Tk()
        self.root.title("PurpleWave Remaster — Bridge Control Panel")
        self.root.geometry("960x680")
        self.root.minsize(800, 560)
        apply_dark_theme(self.root)

        self._log_paused = tk.BooleanVar(value=False)
        self._log_filter = tk.StringVar(value="All")
        self._force = tk.BooleanVar(value=False)
        self._single = tk.BooleanVar(value=False)
        self._skip_attach = tk.BooleanVar(value=False)
        self._skip_report = tk.BooleanVar(value=False)
        self._preset_id = tk.StringVar()
        self._bot_path = tk.StringVar()
        self._gwd = tk.StringVar(value=backend.game_working_directory)
        self._bridge = tk.StringVar(value=str(backend.bridge_dir))
        self._cfg_dedup = tk.StringVar()
        self._cfg_hot = tk.StringVar()
        self._cfg_log = tk.StringVar()
        self._cfg_pause = tk.BooleanVar(value=False)
        self._status_text = tk.StringVar(value="frame=—  apm=—  dedup=—  process=idle")
        self._health_overall = tk.StringVar(value="—")

        self._preset_map: Dict[str, Dict[str, str]] = {}
        self._build()
        self._load_presets_into_ui()
        self._load_config_into_ui()
        self._refresh_history()
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)
        self._tick()

    # ------------------------------------------------------------------ UI
    def _build(self) -> None:
        banner = ttk.Frame(self.root)
        banner.pack(fill="x", padx=10, pady=(10, 4))
        ttk.Label(
            banner,
            text="Bridge Control Panel",
            font=("Segoe UI", 16, "bold"),
        ).pack(side="left")
        mode = "DEMO" if self.backend.demo else "LIVE"
        ttk.Label(banner, text=mode, style="BadgeWARN.TLabel" if self.backend.demo else "BadgePASS.TLabel").pack(
            side="right"
        )

        nb = ttk.Notebook(self.root)
        nb.pack(fill="both", expand=True, padx=10, pady=6)
        self.tab_launch = ttk.Frame(nb)
        self.tab_log = ttk.Frame(nb)
        self.tab_cfg = ttk.Frame(nb)
        self.tab_hist = ttk.Frame(nb)
        nb.add(self.tab_launch, text="Launch & Control")
        nb.add(self.tab_log, text="Live Log & Telemetry")
        nb.add(self.tab_cfg, text="Bridge Config")
        nb.add(self.tab_hist, text="History & Health")

        self._build_launch(self.tab_launch)
        self._build_log(self.tab_log)
        self._build_config(self.tab_cfg)
        self._build_history(self.tab_hist)

    def _build_launch(self, parent: Any) -> None:
        frm = ttk.LabelFrame(parent, text="Bot launch")
        frm.pack(fill="x", padx=8, pady=8)

        row = ttk.Frame(frm)
        row.pack(fill="x", padx=8, pady=4)
        ttk.Label(row, text="Preset").pack(side="left")
        self.preset_combo = ttk.Combobox(row, textvariable=self._preset_id, state="readonly", width=28)
        self.preset_combo.pack(side="left", padx=8)
        self.preset_combo.bind("<<ComboboxSelected>>", self._on_preset_selected)

        row = ttk.Frame(frm)
        row.pack(fill="x", padx=8, pady=4)
        ttk.Label(row, text="JAR / EXE").pack(side="left")
        ttk.Entry(row, textvariable=self._bot_path).pack(side="left", fill="x", expand=True, padx=8)
        ttk.Button(row, text="Browse…", command=self._browse_bot).pack(side="left")

        row = ttk.Frame(frm)
        row.pack(fill="x", padx=8, pady=4)
        ttk.Label(row, text="GameWorkingDirectory").pack(side="left")
        ttk.Entry(row, textvariable=self._gwd).pack(side="left", fill="x", expand=True, padx=8)
        ttk.Button(row, text="Browse…", command=lambda: self._browse_dir(self._gwd)).pack(side="left")

        row = ttk.Frame(frm)
        row.pack(fill="x", padx=8, pady=4)
        ttk.Label(row, text="BridgeDir").pack(side="left")
        ttk.Entry(row, textvariable=self._bridge).pack(side="left", fill="x", expand=True, padx=8)
        ttk.Button(row, text="Browse…", command=lambda: self._browse_dir(self._bridge)).pack(side="left")

        flags = ttk.Frame(frm)
        flags.pack(fill="x", padx=8, pady=6)
        ttk.Checkbutton(flags, text="Force", variable=self._force).pack(side="left", padx=6)
        ttk.Checkbutton(flags, text="SingleMatch", variable=self._single).pack(side="left", padx=6)
        ttk.Checkbutton(flags, text="SkipAttach", variable=self._skip_attach).pack(side="left", padx=6)
        ttk.Checkbutton(flags, text="SkipMatchReport", variable=self._skip_report).pack(side="left", padx=6)

        btns = ttk.Frame(parent)
        btns.pack(fill="x", padx=8, pady=12)
        ttk.Button(btns, text="START", style="Start.TButton", command=self._on_start).pack(
            side="left", padx=8
        )
        ttk.Button(btns, text="STOP", style="Stop.TButton", command=self._on_stop).pack(
            side="left", padx=8
        )

        tools = ttk.LabelFrame(parent, text="One-click tools")
        tools.pack(fill="x", padx=8, pady=8)
        ttk.Button(tools, text="대시보드 열기", command=self._on_dashboard).pack(side="left", padx=8, pady=8)
        ttk.Button(tools, text="HUD 오버레이", command=self._on_overlay).pack(side="left", padx=8, pady=8)
        ttk.Button(tools, text="HTML 리포트", command=self._on_report).pack(side="left", padx=8, pady=8)

        tip = ttk.Label(
            parent,
            text="Start launches scripts/Start-RemasterBot.ps1 with the selected preset & flags.",
            foreground=FG_DIM,
        )
        tip.pack(anchor="w", padx=12, pady=4)

    def _build_log(self, parent: Any) -> None:
        bar = ttk.Frame(parent)
        bar.pack(fill="x", padx=8, pady=6)
        ttk.Label(bar, text="Filter").pack(side="left")
        filt = ttk.Combobox(
            bar,
            textvariable=self._log_filter,
            values=["All", "Errors", "Commands", "Match"],
            state="readonly",
            width=12,
        )
        filt.pack(side="left", padx=8)
        ttk.Checkbutton(bar, text="Pause", variable=self._log_paused).pack(side="left", padx=8)
        ttk.Button(bar, text="Clear", command=self._clear_log).pack(side="left", padx=8)

        self.log_text = tk.Text(
            parent,
            bg=BG2,
            fg=FG,
            insertbackground=FG,
            relief="flat",
            wrap="none",
            font=("Consolas", 10),
        )
        yscroll = ttk.Scrollbar(parent, orient="vertical", command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=yscroll.set)
        self.log_text.pack(side="left", fill="both", expand=True, padx=(8, 0), pady=4)
        yscroll.pack(side="right", fill="y", padx=(0, 8), pady=4)

        status = ttk.Label(parent, textvariable=self._status_text, style="Status.TLabel")
        status.pack(fill="x", side="bottom", padx=8, pady=6)

    def _build_config(self, parent: Any) -> None:
        frm = ttk.LabelFrame(parent, text="bridge.ini [pluto]")
        frm.pack(fill="x", padx=8, pady=8)

        def add_row(label: str, var: tk.Variable, is_check: bool = False) -> None:
            row = ttk.Frame(frm)
            row.pack(fill="x", padx=8, pady=4)
            ttk.Label(row, text=label, width=32).pack(side="left")
            if is_check:
                ttk.Checkbutton(row, variable=var).pack(side="left")
            else:
                ttk.Entry(row, textvariable=var, width=16).pack(side="left")

        add_row("dedup_window_frames", self._cfg_dedup)
        add_row("hot_command_rate_limit_frames", self._cfg_hot)
        add_row("log_verbosity (0-2)", self._cfg_log)
        add_row("pause_bot_commands", self._cfg_pause, is_check=True)

        btns = ttk.Frame(parent)
        btns.pack(fill="x", padx=8, pady=12)
        ttk.Button(btns, text="Reload", command=self._on_cfg_reload).pack(side="left", padx=6)
        ttk.Button(btns, text="Save", style="Accent.TButton", command=self._on_cfg_save).pack(
            side="left", padx=6
        )
        ttk.Button(btns, text="Reset", command=self._on_cfg_reset).pack(side="left", padx=6)
        note = "Demo mode keeps edits in memory only." if self.backend.demo else f"File: {self.backend.config_path}"
        ttk.Label(parent, text=note, foreground=FG_DIM).pack(anchor="w", padx=12)

    def _build_history(self, parent: Any) -> None:
        top = ttk.Frame(parent)
        top.pack(fill="x", padx=8, pady=8)
        ttk.Button(top, text="Run environment check", command=self._on_health).pack(side="left")
        ttk.Label(top, text="Overall:").pack(side="left", padx=(16, 4))
        self.health_badge = ttk.Label(top, textvariable=self._health_overall, style="BadgeIDLE.TLabel")
        self.health_badge.pack(side="left")
        ttk.Button(top, text="Refresh history", command=self._refresh_history).pack(side="right")

        self.health_box = tk.Text(
            parent, height=8, bg=BG2, fg=FG, relief="flat", font=("Consolas", 10)
        )
        self.health_box.pack(fill="x", padx=8, pady=4)

        cols = ("timestamp", "map", "opponent", "result", "frames", "packets", "revision")
        self.hist = ttk.Treeview(parent, columns=cols, show="headings", height=12)
        for c, w in zip(
            cols, (150, 140, 90, 70, 80, 90, 120)
        ):
            self.hist.heading(c, text=c)
            self.hist.column(c, width=w, anchor="w")
        self.hist.pack(fill="both", expand=True, padx=8, pady=8)

    # --------------------------------------------------------------- helpers
    def _load_presets_into_ui(self) -> None:
        choices = self.backend.preset_choices()
        self._preset_map = {c["name"]: c for c in choices}
        names = [c["name"] for c in choices]
        self.preset_combo["values"] = names
        if names:
            self.preset_combo.set(names[0])
            self._on_preset_selected()

    def _on_preset_selected(self, _evt: Any = None) -> None:
        meta = self._preset_map.get(self._preset_id.get())
        if meta:
            self._bot_path.set(meta.get("defaultPath") or "")

    def _load_config_into_ui(self) -> None:
        cfg = self.backend.get_config()
        self._cfg_dedup.set(str(cfg.get("dedup_window_frames", 48)))
        self._cfg_hot.set(str(cfg.get("hot_command_rate_limit_frames", 24)))
        self._cfg_log.set(str(cfg.get("log_verbosity", 0)))
        self._cfg_pause.set(bool(cfg.get("pause_bot_commands", False)))

    def _browse_bot(self) -> None:
        path = filedialog.askopenfilename(
            title="Select bot JAR or EXE",
            filetypes=[
                ("Bot binaries", "*.jar;*.exe"),
                ("JAR", "*.jar"),
                ("EXE", "*.exe"),
                ("All", "*.*"),
            ],
        )
        if path:
            self._bot_path.set(path)

    def _browse_dir(self, var: tk.StringVar) -> None:
        path = filedialog.askdirectory(title="Select directory")
        if path:
            var.set(path)

    def _current_opts(self) -> LaunchOptions:
        meta = self._preset_map.get(self._preset_id.get()) or {}
        self.backend.game_working_directory = self._gwd.get().strip() or self.backend.game_working_directory
        self.backend.bridge_dir = Path(self._bridge.get().strip() or str(self.backend.bridge_dir))
        self.backend.config_path = self.backend.bridge_dir / "bridge.ini"
        self.backend.log_path = self.backend.bridge_dir / "bridge.log"
        return LaunchOptions(
            preset_id=str(meta.get("id") or "purplewave"),
            bot_path=self._bot_path.get().strip(),
            game_working_directory=self._gwd.get().strip(),
            bridge_dir=self._bridge.get().strip(),
            force=bool(self._force.get()),
            single_match=bool(self._single.get()),
            skip_attach=bool(self._skip_attach.get()),
            skip_match_report=bool(self._skip_report.get()),
            demo=self.backend.demo,
        )

    def _on_start(self) -> None:
        try:
            argv = self.backend.start_bot(self._current_opts())
            self._append_log("START → " + " ".join(argv))
        except Exception as exc:  # noqa: BLE001 — surface to operator
            messagebox.showerror("Start failed", str(exc))

    def _on_stop(self) -> None:
        self.backend.stop_bot()
        self._append_log("STOP requested")

    def _on_dashboard(self) -> None:
        # Start-Dashboard.ps1 has no -OpenBrowser; start/reuse server, then open OS browser.
        already = self.backend.processes.is_running("dashboard")
        known = self.backend.dashboard_url
        argv = self.backend.open_dashboard()
        if already and known:
            url = known
            self._append_log(f"Dashboard (reuse) → {url}")
        else:
            self._append_log("Dashboard → " + " ".join(argv))
            # Brief wait for "[dashboard] … http://127.0.0.1:<port>" banner.
            url = self.backend.resolve_dashboard_url(timeout=3.0) or DEFAULT_DASHBOARD_URL
            self._append_log(f"Dashboard URL → {url}")
        try:
            webbrowser.open(url, new=2)
        except Exception as exc:  # noqa: BLE001 — surface to operator
            messagebox.showerror("Open browser failed", str(exc))

    def _on_overlay(self) -> None:
        if self.backend.processes.is_running("overlay"):
            self.backend.open_overlay()  # logs [overlay] already running; no second start
            self._append_log("[overlay] already running")
            return
        argv = self.backend.open_overlay()
        self._append_log("Overlay → " + " ".join(argv))

    def _on_close(self) -> None:
        try:
            self.backend.processes.stop_all()
        except Exception:  # noqa: BLE001 — still destroy the window
            pass
        self.root.destroy()

    def _on_report(self) -> None:
        argv = self.backend.build_report()
        self._append_log("Report → " + " ".join(argv))

    def _on_cfg_reload(self) -> None:
        self.backend.reload_config()
        self._load_config_into_ui()

    def _on_cfg_save(self) -> None:
        try:
            updates = {
                "dedup_window_frames": int(self._cfg_dedup.get()),
                "hot_command_rate_limit_frames": int(self._cfg_hot.get()),
                "log_verbosity": int(self._cfg_log.get()),
                "pause_bot_commands": bool(self._cfg_pause.get()),
            }
            self.backend.save_config(updates)
            messagebox.showinfo("Saved", "bridge.ini settings saved.")
        except Exception as exc:  # noqa: BLE001
            messagebox.showerror("Save failed", str(exc))

    def _on_cfg_reset(self) -> None:
        try:
            self.backend.reset_config()
            self._load_config_into_ui()
        except Exception as exc:  # noqa: BLE001
            messagebox.showerror("Reset failed", str(exc))

    def _on_health(self) -> None:
        result = self.backend.health()
        overall = str(result.get("overall") or "—")
        self._health_overall.set(overall)
        style = {
            "PASS": "BadgePASS.TLabel",
            "WARN": "BadgeWARN.TLabel",
            "FAIL": "BadgeFAIL.TLabel",
        }.get(overall, "BadgeIDLE.TLabel")
        self.health_badge.configure(style=style)
        self.health_box.delete("1.0", "end")
        for c in result.get("checks") or []:
            self.health_box.insert(
                "end",
                f"{c.get('status','?'):4}  {c.get('name','?'):18}  {c.get('detail','')}\n",
            )

    def _refresh_history(self) -> None:
        for item in self.hist.get_children():
            self.hist.delete(item)
        hist = self.backend.get_history()
        for row in hist.get("recent") or []:
            self.hist.insert(
                "",
                "end",
                values=(
                    row.get("timestamp", ""),
                    row.get("map", ""),
                    row.get("opponent", ""),
                    row.get("result", ""),
                    row.get("frames", ""),
                    row.get("packets_submitted", ""),
                    row.get("revision", ""),
                ),
            )

    def _clear_log(self) -> None:
        self.log_text.delete("1.0", "end")

    def _append_log(self, line: str) -> None:
        self.log_text.insert("end", line.rstrip() + "\n")
        self.log_text.see("end")

    def _tick(self) -> None:
        tel = self.backend.get_telemetry()
        self._status_text.set(
            "frame={frame}  apm={apm}  dedup={dedup}%  process={proc}".format(
                frame=tel.get("frame", "—"),
                apm=tel.get("apm", "—"),
                dedup=tel.get("dedup_pct", "—"),
                proc=tel.get("process_status", self.backend.processes.status("bot")),
            )
        )
        if not self._log_paused.get():
            filt = self._log_filter.get().lower()
            lines: List[str] = self.backend.consume_dashboard_log_lines()
            if self.backend.demo:
                # One synthetic batch per tick (telemetry tick already advanced).
                lines.extend(demo_log_lines(self.backend._demo_tick))
            for line in filter_log_lines(lines, filt if filt != "all" else "all"):
                self._append_log(line)
        self.root.after(1000, self._tick)

    def run(self) -> None:
        if self.backend.demo:
            for line in self.backend.get_log_lines("all", max_lines=20):
                self._append_log(line)
            self._on_health()
        self.root.mainloop()


def parse_args(argv: Optional[List[str]] = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Remaster bridge desktop GUI control panel")
    p.add_argument("--demo", action="store_true", help="Synthetic telemetry/history; no live launch")
    p.add_argument("--bridge-dir", default="", help="BridgeDir (default native/build-win32/Release)")
    p.add_argument("--repo-root", default="", help="Override repo root")
    return p.parse_args(argv)


def main(argv: Optional[List[str]] = None) -> int:
    args = parse_args(argv)
    root = Path(args.repo_root).resolve() if args.repo_root else find_repo_root()
    backend = GuiBackend(
        repo_root=root,
        bridge_dir=args.bridge_dir or None,
        demo=bool(args.demo),
    )
    app = ControlPanelApp(backend)
    app.run()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
