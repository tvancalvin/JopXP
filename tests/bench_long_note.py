#!/usr/bin/env python3
"""Repeatable long-note benchmark for save, load and paint under Wine.

Run from the project folder:
    python3 tests/bench_long_note.py

Uses a 10,500-line note and measures:
  - dirty save in Editor and Styled modes (preview is hidden in both)
  - no-change save
  - Styled note load action time
  - forced paint time (RDW_ALLCHILDREN), clearly labelled because it repaints
    every child control, not just the invalidated load region
"""
import re
import sqlite3
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import (  # noqa: E402
    CMD_LAYOUT_EDITOR,
    CMD_LAYOUT_STYLED,
    CMD_SAVE,
    WineApp,
    ensure_binaries,
    winpath,
)

# Command IDs from src/ui/win32/ui.h (not all are exported by the test helper).
CMD_NEW_NOTE = 1001
CMD_NOTE_PREV = 1066
CMD_NOTE_NEXT = 1067

LINE_COUNT = 10500
SAVE_RUNS = 3


def parse_ms(out, label):
    m = re.search(rf"{re.escape(label)}=([0-9.]+)", out)
    if not m:
        raise RuntimeError(f"Could not parse {label} from uiauto output: {out!r}")
    return float(m.group(1))


def wait_responsive(app, timeout=120):
    deadline = time.time() + timeout
    while time.time() < deadline:
        out = app.u("ping", 250, timeout=5)
        if "ping ok=1" in out:
            return
        time.sleep(0.1)
    raise RuntimeError("JopXP did not become responsive in time")


def save_bench(app, mode_label):
    """Type one char and save several times; return (style_ms_list, save_ms_list)."""
    app.u("focuseditor")
    app.u("ikey", "ctrl+end")
    time.sleep(0.08)
    style_ms = []
    save_ms = []
    for _ in range(SAVE_RUNS):
        out = app.u("typesave", "x")
        style_ms.append(parse_ms(out, "style_ms"))
        save_ms.append(parse_ms(out, "save_ms"))
        wait_responsive(app)
    print(f"{mode_label}_style_ms=" + ",".join(f"{v:.3f}" for v in style_ms))
    print(f"{mode_label}_dirty_save_ms=" + ",".join(f"{v:.3f}" for v in save_ms))
    return style_ms, save_ms


def main():
    ensure_binaries()
    lines = ["# Bench Heading"] + [f"L{i % 10}" for i in range(1, LINE_COUNT)]
    body = "\n".join(lines)
    assert len(lines) == LINE_COUNT
    expected_suffix = "xxxxxx"  # 3 saves in Editor + 3 saves in Styled

    app = WineApp()
    try:
        # Create a dedicated long note and keep an older short note next to it.
        app.u("cmdsync", CMD_LAYOUT_EDITOR)
        app.u("cmdsync", CMD_NEW_NOTE)
        time.sleep(0.2)
        body_file = app.dir / "bench-long-body.txt"
        body_file.write_bytes(body.replace("\n", "\r\n").encode("utf-8"))
        app.u("seteditorfile", winpath(body_file))
        app.u("clearundo")
        out = app.u("cmdtimed", CMD_SAVE)
        print(f"initial_save_ms={parse_ms(out, 'action_ms'):.3f}")
        wait_responsive(app)

        # Dirty saves in Editor mode. Preview is hidden, so it must not rebuild.
        save_bench(app, "editor")

        # Dirty saves in Styled mode. Preview is also hidden.
        app.u("cmdsync", CMD_LAYOUT_STYLED)
        time.sleep(0.25)
        wait_responsive(app)
        save_bench(app, "styled")

        # No-change save should be very small.
        out = app.u("cmdtimed", CMD_SAVE)
        no_change_ms = parse_ms(out, "action_ms")
        print(f"no_change_save_ms={no_change_ms:.3f}")

        # Move to the older short note, then time loading the long note back in
        # Styled mode, followed by the existing forced repaint benchmark.
        app.u("cmdsync", CMD_NOTE_NEXT)
        time.sleep(0.3)
        short_text = app.text()
        if len(short_text) >= len(body) // 2:
            raise RuntimeError(f"did not reach a short note after CMD_NOTE_NEXT (len={len(short_text)})")

        out = app.u("cmdpaintreal", CMD_NOTE_PREV)
        styled_load_ms = parse_ms(out, "action_ms")
        real_main_ms = parse_ms(out, "main_ms")
        real_children_ms = parse_ms(out, "children_ms")
        real_paint_ms = parse_ms(out, "paint_ms")
        real_total_ms = parse_ms(out, "total_ms")
        print(f"styled_load_action_ms={styled_load_ms:.3f}")
        print(f"real_load_main_ms={real_main_ms:.3f}")
        print(f"real_load_children_ms={real_children_ms:.3f}")
        print(f"real_load_paint_ms={real_paint_ms:.3f}")
        print(f"real_load_total_ms={real_total_ms:.3f}")

        # Keep the old forced repaint number as a clearly labelled comparison.
        out = app.u("cmdpaint", 0)
        forced_paint_ms = parse_ms(out, "paint_ms")
        print(f"forced_paint_ms={forced_paint_ms:.3f}")

        wait_responsive(app)

        # Sanity checks: the long note is intact and saved to the database.
        got = app.text()
        assert got.startswith("# Bench Heading\n"), repr(got[:40])
        assert got.endswith(expected_suffix), repr(got[-30:])
        assert got.count("\n") + 1 == LINE_COUNT, (got.count("\n") + 1, LINE_COUNT)
        assert len(got) == len(body) + len(expected_suffix), (len(got), len(body))

        con = sqlite3.connect(app.data / "database.sqlite")
        try:
            row = con.execute(
                "SELECT body FROM notes WHERE deleted_time=0 "
                "ORDER BY updated_time DESC, rowid DESC LIMIT 1"
            ).fetchone()
        finally:
            con.close()
        assert row is not None, "saved note not found in database"
        saved_body = row[0]
        assert saved_body.endswith(expected_suffix), repr(saved_body[-30:])
        assert saved_body.count("\n") + 1 == LINE_COUNT, (
            saved_body.count("\n") + 1,
            LINE_COUNT,
        )

        assert styled_load_ms > 0, "styled load timing was not measured"
        assert real_paint_ms > 0, "real load paint timing was not measured"
        assert real_total_ms >= styled_load_ms + real_paint_ms - 1, "real load total is inconsistent"
        assert forced_paint_ms > 0, "forced paint timing was not measured"
        assert no_change_ms > 0, "no-change save timing was not measured"

        print("BENCHMARK RESULT")
        print(f"lines={LINE_COUNT}")
        print(f"no_change_save_ms={no_change_ms:.3f}")
        print(f"styled_load_action_ms={styled_load_ms:.3f}")
        print(f"real_load_main_ms={real_main_ms:.3f}")
        print(f"real_load_children_ms={real_children_ms:.3f}")
        print(f"real_load_paint_ms={real_paint_ms:.3f} (only invalidated windows after load)")
        print(f"real_load_total_ms={real_total_ms:.3f}")
        print(f"forced_paint_ms={forced_paint_ms:.3f} (forced RDW_ALLCHILDREN repaint, for comparison)")
        print("PASS: long note text and saved database checks")
    finally:
        app.close()
        app.cleanup()


if __name__ == "__main__":
    main()
