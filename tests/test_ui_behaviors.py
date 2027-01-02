#!/usr/bin/env python3
"""Automated UI behavior tests under Wine.

Covers the hidden light theme shortcut/menu state, saving while the preview is
hidden, and sidebar cache refresh after creating a note.
"""
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import (  # noqa: E402
    APP, UIAUTO, WineApp, ensure_binaries, winpath,
)

CMD_NEW_NOTE = 1001
CMD_SAVE = 1004
CMD_LAYOUT_EDITOR = 1021
CMD_LAYOUT_SPLIT = 1022
CMD_TOGGLE_DARK_MODE = 1025


def setting_value(data, key):
    con = sqlite3.connect(Path(data) / "database.sqlite")
    try:
        row = con.execute("SELECT value FROM settings WHERE key=?", (key,)).fetchone()
        return None if row is None else row[0]
    finally:
        con.close()


def menu_items(app):
    app.u("menustate")
    log = app.data / "jopxp.log"
    marker = "MENUSTATE BEGIN"
    end_marker = "MENUSTATE END"
    deadline = time.time() + 5
    block = ""
    while time.time() < deadline:
        if log.exists():
            text = log.read_text(errors="replace")
            begin = text.rfind(marker)
            end = text.find(end_marker, begin + len(marker)) if begin >= 0 else -1
            if begin >= 0 and end >= 0:
                block = text[begin:end]
                break
        time.sleep(0.1)
    if not block:
        raise RuntimeError(f"menu state was not logged; log={log.read_text(errors='replace')[-500:] if log.exists() else 'missing'}")
    items = []
    for line in block.splitlines():
        m = re.search(r"MENUSTATE depth=(\d+) id=(\d+) checked=(\d+) disabled=(\d+) text=(.*)$", line)
        if m:
            items.append({
                "depth": int(m.group(1)),
                "id": int(m.group(2)),
                "checked": int(m.group(3)),
                "disabled": int(m.group(4)),
                "text": m.group(5),
            })
    return items


def menu_text_state(items, label):
    matches = [it for it in items if it["text"].split("\t")[0] == label]
    return matches


def hash_part(app, part):
    out = app.u("pixelhash", part)
    m = re.search(r"hash=([0-9a-f]+)", out)
    if not m:
        raise RuntimeError(f"pixelhash failed: {out!r}")
    return m.group(1)


def wait_responsive(app, timeout=60):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if "ping ok=1" in app.u("ping", 250, timeout=5):
            return
        time.sleep(0.1)
    raise RuntimeError("app did not become responsive")


def main():
    ensure_binaries()
    tmp = Path(tempfile.mkdtemp(prefix="jopxp-ui-behaviors-"))
    try:
        # 1. Hidden theme shortcut and menu state.
        app = WineApp(base_dir=tmp)
        try:
            app.u("focuseditor")
            time.sleep(0.1)
            items = menu_items(app)
            assert not menu_text_state(items, "Light mode"), "Light mode menu item must stay hidden"
            dark = menu_text_state(items, "Dark mode")
            assert len(dark) == 1 and dark[0]["checked"] == 0, f"unexpected Dark mode state: {dark}"

            app.u("ikey", "ctrl+alt+g")
            time.sleep(0.45)
            assert setting_value(app.data, "ui.girlMode") == "1", "Ctrl+Alt+G did not enable hidden girl mode"
            assert setting_value(app.data, "ui.darkMode") == "0"
            items = menu_items(app)
            assert not menu_text_state(items, "Light mode"), "Light mode item appeared after toggling"
            dark = menu_text_state(items, "Dark mode")
            assert len(dark) == 1 and dark[0]["checked"] == 0, "Dark mode must stay unchecked in girl mode"

            app.u("cmdsync", CMD_TOGGLE_DARK_MODE)
            time.sleep(0.3)
            assert setting_value(app.data, "ui.darkMode") == "1"
            assert setting_value(app.data, "ui.girlMode") == "0", "Dark mode must turn off girl mode"
            dark = menu_text_state(menu_items(app), "Dark mode")
            assert len(dark) == 1 and dark[0]["checked"] == 1, "Dark mode menu check did not update"

            app.u("ikey", "ctrl+alt+g")
            time.sleep(0.45)
            assert setting_value(app.data, "ui.girlMode") == "1"
            assert setting_value(app.data, "ui.darkMode") == "0"
            dark = menu_text_state(menu_items(app), "Dark mode")
            assert len(dark) == 1 and dark[0]["checked"] == 0, "Dark check should clear when girl mode wins"
        finally:
            app.close()

        # Saved hidden theme state survives a restart.
        app = WineApp(base_dir=tmp)
        try:
            assert setting_value(app.data, "ui.girlMode") == "1"
            assert setting_value(app.data, "ui.darkMode") == "0"
            items = menu_items(app)
            assert not menu_text_state(items, "Light mode")
            dark = menu_text_state(items, "Dark mode")
            assert len(dark) == 1 and dark[0]["checked"] == 0
            app.u("focuseditor")
            time.sleep(0.1)
            app.u("ikey", "ctrl+alt+g")
            time.sleep(0.45)
            assert setting_value(app.data, "ui.girlMode") == "0", "second Ctrl+Alt+G did not turn girl mode off"
            assert setting_value(app.data, "ui.darkMode") == "0"
        finally:
            app.close()

        # 2. Dirty save in Editor mode must not rebuild the hidden preview.
        app = WineApp(base_dir=tmp)
        try:
            app.u("cmdsync", CMD_NEW_NOTE)
            time.sleep(0.2)
            app.u("cmdsync", CMD_LAYOUT_SPLIT)
            time.sleep(0.2)
            before_file = tmp / "before.txt"
            before_file.write_bytes(b"before split preview\r\n")
            app.u("seteditorfile", winpath(before_file))
            app.u("cmdsync", CMD_SAVE)
            time.sleep(0.3)
            before_preview = app.u("previewtext").replace("\r\n", "\n")
            assert "before split preview" in before_preview, f"preview did not render: {before_preview!r}"

            app.u("cmdsync", CMD_LAYOUT_EDITOR)
            time.sleep(0.15)
            after_file = tmp / "after.txt"
            after_file.write_bytes(b"after hidden change\r\n")
            app.u("seteditorfile", winpath(after_file))
            app.u("cmdsync", CMD_SAVE)
            time.sleep(0.3)
            got = app.text()
            assert got.strip() == "after hidden change", f"save did not keep edit: {got!r}"
            hidden_preview = app.u("previewtext").replace("\r\n", "\n")
            assert "after hidden change" not in hidden_preview, "hidden preview was rebuilt during Editor-mode save"
            assert "before split preview" in hidden_preview, "hidden preview content changed unexpectedly"

            app.u("cmdsync", CMD_LAYOUT_SPLIT)
            time.sleep(0.35)
            shown_preview = app.u("previewtext").replace("\r\n", "\n")
            assert "after hidden change" in shown_preview, f"preview did not refresh when shown again: {shown_preview!r}"
        finally:
            app.close()

        # 3. Sidebar cache must refresh after creating a note (count changes on screen).
        app = WineApp(base_dir=tmp)
        try:
            time.sleep(0.25)
            h1 = hash_part(app, "sidebar")
            app.u("cmdsync", CMD_NEW_NOTE)
            time.sleep(0.35)
            h2 = hash_part(app, "sidebar")
            assert h1 != h2, "sidebar pixels did not refresh after creating a note"
        finally:
            app.close()

        print("PASS: hidden girl mode shortcut, menu state and saved setting")
        print("PASS: dirty save does not rebuild hidden preview; preview refreshes when shown")
        print("PASS: sidebar cache refreshes after note creation")
        print("UI BEHAVIORS TEST PASSED")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
