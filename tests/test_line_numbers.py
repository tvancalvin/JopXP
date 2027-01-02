#!/usr/bin/env python3
"""Tests for editor line numbers under Wine."""
import re
import sqlite3
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import (  # noqa: E402
    CMD_LAYOUT_EDITOR, CMD_LAYOUT_STYLED, WineApp, ensure_binaries, winpath,
)

CMD_LAYOUT_SPLIT = 1022
CMD_TOGGLE_LINE_NUMBERS = 1081


def gutter(app):
    out = app.u("gutter")
    vals = dict(re.findall(r"(\w+)=([^\s]+)", out))
    for key in ("visible", "x", "w", "editor_x"):
        vals[key] = int(vals[key])
    vals["lines"] = int(vals["lines"])
    return vals


def setting_value(data, key):
    con = sqlite3.connect(Path(data) / "database.sqlite")
    try:
        row = con.execute("SELECT value FROM settings WHERE key=?", (key,)).fetchone()
        return None if row is None else row[0]
    finally:
        con.close()


def check_gutter_visible(app, label):
    g = gutter(app)
    assert g["visible"] == 1, f"{label}: gutter not visible: {g}"
    assert g["w"] >= 36, f"{label}: gutter too narrow: {g}"
    gap = g["editor_x"] - (g["x"] + g["w"])
    assert 0 < gap <= 24, f"{label}: expected a small margin after gutter, got gap {gap}: {g}"
    return g


def main():
    ensure_binaries()
    with tempfile.TemporaryDirectory(prefix="jopxp-linenumbers-") as tmp:
        body = "\n".join(f"line {i} " + "x" * (i % 40) for i in range(1, 121))
        body_file = Path(tmp) / "body.txt"
        body_file.write_bytes(body.replace("\n", "\r\n").encode("utf-8"))

        app = WineApp(tmp)
        try:
            app.u("seteditorfile", winpath(body_file))
            app.u("cmdsync", CMD_LAYOUT_EDITOR)
            time.sleep(0.4)
            g = check_gutter_visible(app, "editor view")
            assert g["lines"] >= 120, f"expected at least 120 lines, got {g}"
            for cmd, label in ((CMD_LAYOUT_SPLIT, "split view"), (CMD_LAYOUT_STYLED, "styled view")):
                app.u("cmdsync", cmd)
                time.sleep(0.4)
                check_gutter_visible(app, label)
            app.u("cmdsync", CMD_LAYOUT_EDITOR)
            time.sleep(0.3)
            editor_base_x = check_gutter_visible(app, "editor view again")["x"]

            app.u("cmdsync", CMD_TOGGLE_LINE_NUMBERS)
            time.sleep(0.3)
            g = gutter(app)
            assert g["visible"] == 0, f"gutter stayed visible after toggle off: {g}"
            assert setting_value(app.data, "editor.lineNumbers") == "0"
            assert g["editor_x"] == editor_base_x, f"editor left space when gutter hidden: {g}"

            app.u("cmdsync", CMD_TOGGLE_LINE_NUMBERS)
            time.sleep(0.3)
            check_gutter_visible(app, "after toggle on")
            assert setting_value(app.data, "editor.lineNumbers") == "1"
            app.u("cmdsync", CMD_TOGGLE_LINE_NUMBERS)
            time.sleep(0.3)
            assert setting_value(app.data, "editor.lineNumbers") == "0"
        finally:
            app.close()

        # A new process must keep the saved setting.
        app = WineApp(tmp)
        try:
            time.sleep(0.4)
            g = gutter(app)
            assert g["visible"] == 0, f"gutter visible after restart with setting off: {g}"
            app.u("cmdsync", CMD_TOGGLE_LINE_NUMBERS)
            time.sleep(0.3)
            check_gutter_visible(app, "after restart toggle on")
            assert setting_value(app.data, "editor.lineNumbers") == "1"
        finally:
            app.close()

    print("PASS: line numbers visible in Editor, Split and Styled views")
    print("PASS: line numbers toggle off and on")
    print("PASS: line numbers setting saved across restarts")
    print("LINE NUMBERS TEST PASSED")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print(f"FAIL: {e}")
        sys.exit(1)
