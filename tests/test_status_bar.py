#!/usr/bin/env python3
"""Tests for optional status-bar position and word/character counts."""
import sqlite3
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import (  # noqa: E402
    CMD_LAYOUT_EDITOR, WineApp, ensure_binaries, winpath,
)

CMD_TOGGLE_STATUS_POSITION = 1082
CMD_TOGGLE_STATUS_COUNTS = 1083


def setting_value(data, key):
    con = sqlite3.connect(Path(data) / "database.sqlite")
    try:
        row = con.execute("SELECT value FROM settings WHERE key=?", (key,)).fetchone()
        return None if row is None else row[0]
    finally:
        con.close()


def toggle(app, cmd, key, value):
    app.u("cmdsync", cmd)
    time.sleep(0.25)
    got = setting_value(app.data, key)
    assert got == value, f"command {cmd}: {key}={got!r}, expected {value!r}"
    assert "ping ok=1" in app.u("ping", 1000)


def main():
    ensure_binaries()
    with tempfile.TemporaryDirectory(prefix="jopxp-status-") as tmp:
        body = "hello world\nsecond line"
        p = Path(tmp) / "body.txt"
        p.write_bytes(body.replace("\n", "\r\n").encode("utf-8"))

        app = WineApp(tmp)
        try:
            app.u("seteditorfile", winpath(p))
            app.u("cmdsync", CMD_LAYOUT_EDITOR)
            time.sleep(0.3)
            toggle(app, CMD_TOGGLE_STATUS_POSITION, "ui.statusPosition", "0")
            toggle(app, CMD_TOGGLE_STATUS_POSITION, "ui.statusPosition", "1")
            toggle(app, CMD_TOGGLE_STATUS_COUNTS, "ui.statusCounts", "0")
            toggle(app, CMD_TOGGLE_STATUS_COUNTS, "ui.statusCounts", "1")
            toggle(app, CMD_TOGGLE_STATUS_POSITION, "ui.statusPosition", "0")
            toggle(app, CMD_TOGGLE_STATUS_COUNTS, "ui.statusCounts", "0")
        finally:
            app.close()

        # A new process must keep both saved settings off.
        app = WineApp(tmp)
        try:
            time.sleep(0.3)
            assert setting_value(app.data, "ui.statusPosition") == "0"
            assert setting_value(app.data, "ui.statusCounts") == "0"
            toggle(app, CMD_TOGGLE_STATUS_POSITION, "ui.statusPosition", "1")
            toggle(app, CMD_TOGGLE_STATUS_COUNTS, "ui.statusCounts", "1")
        finally:
            app.close()

    print("PASS: status line/column and word/character options toggle")
    print("PASS: status bar settings saved across restarts")
    print("STATUS BAR TEST PASSED")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print(f"FAIL: {e}")
        sys.exit(1)
