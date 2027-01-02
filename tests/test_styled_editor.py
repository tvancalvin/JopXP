#!/usr/bin/env python3
"""Functional tests for the JopXP Styled Markdown editor under Wine.

These tests launch the real JopXP.exe with a temporary data folder and drive
its UI with tests/uiauto.exe. They cover undo/redo, incremental restyling,
code fence changes, long notes, and one-step undo for formatting/paste.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
OBJ = BUILD / "obj"
APP = ROOT / "dist" / "JopXP.exe"
UIAUTO_SRC = ROOT / "tests" / "uiauto.cpp"
UIAUTO = BUILD / "uiauto.exe"

ENV = dict(os.environ, WINEDEBUG="-all")

# Command IDs from src/ui/win32/ui.h
CMD_SAVE = 1004
CMD_LAYOUT_EDITOR = 1021
CMD_LAYOUT_STYLED = 1023
CMD_FORMAT_BOLD = 1026
CMD_FORMAT_BULLETS = 1032
CMD_FORMAT_LINK = 1035

BASE_FONT_PT = 11.0
MUTED_RGB = (107, 114, 128)
TEXT_RGB = (31, 35, 40)


def winpath(path):
    return "Z:" + str(Path(path).resolve()).replace("/", "\\")


def run(cmd, cwd=ROOT, timeout=180):
    # Use a regular file instead of a pipe: Wine helper processes can keep a
    # pipe open after the wrapper exits, which makes communicate() wait.
    with tempfile.TemporaryFile() as out:
        p = subprocess.run([str(c) for c in cmd], cwd=str(cwd), env=ENV,
                           stdout=out, stderr=subprocess.STDOUT,
                           timeout=timeout)
        out.seek(0)
        return p.returncode, out.read().decode("utf-8", "replace")


def ensure_binaries():
    if not APP.exists():
        raise SystemExit(f"Missing {APP}; run: bash scripts/build.sh")
    if (not UIAUTO.exists() or UIAUTO_SRC.stat().st_mtime > UIAUTO.stat().st_mtime):
        rc, log = run([
            "i686-w64-mingw32-g++", "-O2", "-municode", "-std=gnu++17",
            "-DUNICODE", "-D_UNICODE", "-DWINVER=0x0501", "-D_WIN32_WINNT=0x0501",
            "tests/uiauto.cpp", "-o", UIAUTO,
            "-luser32", "-lgdi32", "-lshell32",
            "-static", "-static-libgcc", "-static-libstdc++",
        ])
        if rc:
            print(log)
            raise SystemExit("Failed to build tests/uiauto.exe")


def rtf_group(rtf, word):
    marker = "{\\" + word
    start = rtf.find(marker)
    if start < 0:
        return ""
    depth = 0
    i = start
    while i < len(rtf):
        if rtf[i] == "{":
            depth += 1
        elif rtf[i] == "}":
            depth -= 1
            if depth == 0:
                return rtf[start:i + 1]
        i += 1
    return rtf[start:]


def parse_rtf(rtf):
    """Parse the simple ASCII RTF produced by RichEdit into styled lines."""
    fonts = {}
    font_group = rtf_group(rtf, "fonttbl")
    for m in re.finditer(r"\{\\f(\d+)\s+([^;{}]+);\}", font_group):
        fonts[int(m.group(1))] = m.group(2).strip()

    colors = [None]
    color_group = rtf_group(rtf, "colortbl")
    if color_group:
        body = color_group[color_group.find("\\colortbl") + len("\\colortbl"):-1]
        for part in body.split(";"):
            if not part.strip():
                continue
            mr = re.search(r"\\red(\d+)", part)
            mg = re.search(r"\\green(\d+)", part)
            mb = re.search(r"\\blue(\d+)", part)
            colors.append((int(mr.group(1)) if mr else 0,
                           int(mg.group(1)) if mg else 0,
                           int(mb.group(1)) if mb else 0))

    state = {"bold": False, "italic": False, "strike": False,
             "size": None, "color": None, "font": None}
    stack = []
    skipping = 0
    skip_dest = {
        "fonttbl", "colortbl", "stylesheet", "info", "pict", "object",
        "header", "footer", "listtable", "listoverridetable", "rsidtbl",
        "generator", "xmlnstbl", "themedata", "colorschememapping",
        "latentstyles", "datastore",
    }
    lines = [[]]

    def emit(ch):
        if not skipping:
            lines[-1].append((ch, dict(state)))

    i = 0
    n = len(rtf)
    while i < n:
        c = rtf[i]
        if c == "{":
            stack.append((dict(state), skipping))
            i += 1
            if i < n and rtf[i] == "\\":
                if i + 1 < n and rtf[i + 1] == "*":
                    skipping += 1
                    i += 2
                    continue
                j = i + 1
                while j < n and rtf[j].isalpha():
                    j += 1
                word = rtf[i + 1:j]
                if word in skip_dest:
                    skipping += 1
            continue
        if c == "}":
            if stack:
                state, skipping = stack.pop()
            i += 1
            continue
        if c in "\r\n":
            i += 1
            continue
        if c == "\\":
            i += 1
            if i >= n:
                break
            ch = rtf[i]
            if ch.isalpha():
                j = i
                while j < n and rtf[j].isalpha():
                    j += 1
                word = rtf[i:j]
                i = j
                sign = 1
                if i < n and rtf[i] == "-":
                    sign = -1
                    i += 1
                ns = i
                while i < n and rtf[i].isdigit():
                    i += 1
                num = int(rtf[ns:i]) * sign if i > ns else None
                if i < n and rtf[i] == " ":
                    i += 1
                if skipping:
                    continue
                if word == "b":
                    state["bold"] = (num is None or num != 0)
                elif word == "i":
                    state["italic"] = (num is None or num != 0)
                elif word == "strike":
                    state["strike"] = (num is None or num != 0)
                elif word == "plain":
                    state.update(bold=False, italic=False, strike=False)
                elif word == "fs":
                    state["size"] = (num or 0) / 2.0
                elif word == "cf":
                    state["color"] = num
                elif word == "f":
                    state["font"] = num
                elif word in ("par", "line"):
                    lines.append([])
                elif word == "tab":
                    emit("\t")
                elif word == "u" and num is not None:
                    emit(chr(num & 0xFFFF))
                # Other control words do not change visible text/style here.
            elif ch in "\\{}":
                emit(ch)
                i += 1
            elif ch == "'":
                if i + 2 < n:
                    try:
                        val = int(rtf[i + 1:i + 3], 16)
                    except ValueError:
                        val = 0
                    emit(chr(val))
                    i += 3
                else:
                    i += 1
            elif ch == "~":
                emit(" ")
                i += 1
            elif ch == "_":
                emit("-")
                i += 1
            else:
                i += 1
            continue
        emit(c)
        i += 1

    result = []
    for chars in lines:
        text = "".join(ch for ch, _ in chars)
        if text or chars:
            result.append({"text": text, "styles": [st for _, st in chars]})
    while result and result[-1]["text"] == "":
        result.pop()
    return result, fonts, colors


def style_at(line, pos, fonts, colors):
    if pos >= len(line["text"]):
        return {}
    st = dict(line["styles"][pos])
    st["font_name"] = fonts.get(st.get("font"), "")
    ci = st.get("color")
    st["color_rgb"] = colors[ci] if ci is not None and 0 <= ci < len(colors) else None
    st["size_pt"] = st.get("size") or BASE_FONT_PT
    return st


def first_style(line, fonts, colors):
    for i, ch in enumerate(line["text"]):
        if ch not in " \t":
            return style_at(line, i, fonts, colors)
    return {}


def find_line(doc, needle):
    lines, fonts, colors = doc
    for line in lines:
        if needle in line["text"]:
            return line, fonts, colors
    raise AssertionError(f"line containing {needle!r} not found in {[l['text'] for l in lines]}")


def assert_heading_style(rtf, needle):
    line, fonts, colors = find_line(parse_rtf(rtf), needle)
    st = first_style(line, fonts, colors)
    assert st.get("bold"), f"expected {needle!r} bold, got {st}"
    assert st.get("size_pt", 0) > 14, f"expected {needle!r} large heading, got {st}"


def assert_plain_style(rtf, needle):
    line, fonts, colors = find_line(parse_rtf(rtf), needle)
    st = first_style(line, fonts, colors)
    assert not st.get("bold"), f"expected {needle!r} not bold, got {st}"
    assert st.get("size_pt", BASE_FONT_PT) <= BASE_FONT_PT + 0.5, f"expected base size for {needle!r}, got {st}"


def assert_muted_code_style(rtf, needle):
    line, fonts, colors = find_line(parse_rtf(rtf), needle)
    st = first_style(line, fonts, colors)
    assert not st.get("bold"), f"expected code {needle!r} not bold, got {st}"
    assert st.get("size_pt", 0) <= BASE_FONT_PT + 0.5, f"expected base size for code {needle!r}, got {st}"
    assert st.get("color_rgb") == MUTED_RGB or "Courier" in st.get("font_name", "") or "Consolas" in st.get("font_name", ""), \
        f"expected muted/code style for {needle!r}, got {st}"


class WineApp:
    def __init__(self, base_dir=None):
        if base_dir is None:
            self.tmpdir = tempfile.TemporaryDirectory(prefix="jopxp-styled-")
            self.dir = Path(self.tmpdir.name)
        else:
            self.tmpdir = None
            self.dir = Path(base_dir)
        self.data = self.dir / "data"
        self.data.mkdir(exist_ok=True)
        self.proc = subprocess.Popen(
            ["wine", str(APP), "--data-dir", winpath(self.data)],
            cwd=str(ROOT), env=ENV, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        deadline = time.time() + 30
        while time.time() < deadline:
            rc, out = self.run("list", check=False, timeout=10)
            if "main windows: 1" in out:
                break
            if self.proc.poll() is not None:
                raise RuntimeError(f"JopXP exited early with code {self.proc.returncode}")
            time.sleep(0.3)
        else:
            raise RuntimeError("JopXP main window did not appear")
        time.sleep(0.8)

    def run(self, *args, check=True, timeout=120):
        with tempfile.TemporaryFile() as fout:
            p = subprocess.run(
                ["wine", str(UIAUTO), *map(str, args)],
                cwd=str(ROOT), env=ENV, stdout=fout, stderr=subprocess.STDOUT,
                timeout=timeout,
            )
            fout.seek(0)
            out = fout.read().decode("utf-8", "replace")
        if check and p.returncode != 0:
            raise RuntimeError(f"uiauto {' '.join(map(str, args))} failed ({p.returncode}): {out}")
        return p.returncode, out

    def u(self, *args, check=True, timeout=120):
        return self.run(*args, check=check, timeout=timeout)[1]

    def set_body(self, body):
        """Set the current note body and fully restyle it in Styled mode."""
        body = body.replace("\r\n", "\n").replace("\r", "\n")
        p = self.dir / "body.txt"
        p.write_bytes(body.replace("\n", "\r\n").encode("utf-8"))
        self.u("cmdsync", CMD_LAYOUT_EDITOR)
        self.u("seteditorfile", winpath(p))
        self.u("cmdsync", CMD_LAYOUT_STYLED)
        self.u("clearundo")
        time.sleep(0.12)

    def text(self):
        p = self.dir / "current.txt"
        self.u("editortext", winpath(p))
        return p.read_bytes().decode("utf-8").replace("\r\n", "\n").replace("\r", "\n")

    def rtf(self):
        p = self.dir / "current.rtf"
        self.u("rtfclip", winpath(p))
        return p.read_bytes().rstrip(b"\x00").decode("latin1")

    def rtf_range(self, start, length):
        p = self.dir / "part.rtf"
        self.u("rtfrange", start, length, winpath(p))
        return p.read_bytes().rstrip(b"\x00").decode("latin1")

    def focus_key(self, spec):
        self.u("focuseditor")
        time.sleep(0.06)
        self.u("ikey", spec)
        time.sleep(0.12)

    def type_text(self, text):
        self.u("focuseditor")
        time.sleep(0.06)
        self.u("typefocus", text)

    def close(self):
        try:
            self.u("close", check=False, timeout=20)
        except Exception:
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=3)

    def cleanup(self):
        if self.tmpdir is not None:
            self.tmpdir.cleanup()


def test_undo_redo(app):
    original = "# Head\nplain"
    app.set_body(original)
    assert app.text() == original
    assert_heading_style(app.rtf(), "# Head")

    app.focus_key("ctrl+end")
    app.type_text(" XYZ")
    time.sleep(0.45)
    assert app.text() == original + " XYZ", app.text()
    after_type_rtf = app.rtf()
    assert_heading_style(after_type_rtf, "# Head")
    assert_plain_style(after_type_rtf, "plain XYZ")

    app.focus_key("ctrl+z")
    time.sleep(0.35)
    assert app.text() == original, f"undo text: {app.text()!r}"
    after_undo_rtf = app.rtf()
    assert_heading_style(after_undo_rtf, "# Head")
    assert_plain_style(after_undo_rtf, "plain")

    # A second undo must not change the text or the styling.
    app.focus_key("ctrl+z")
    time.sleep(0.25)
    assert app.text() == original, f"second undo changed text: {app.text()!r}"
    after_second_undo_rtf = app.rtf()
    assert_heading_style(after_second_undo_rtf, "# Head")
    assert_plain_style(after_second_undo_rtf, "plain")

    app.focus_key("ctrl+y")
    time.sleep(0.35)
    assert app.text() == original + " XYZ", f"redo text: {app.text()!r}"
    assert_heading_style(app.rtf(), "# Head")


def test_typing_pause_keeps_earlier_styles(app):
    app.set_body("# First\nplain")
    assert_heading_style(app.rtf(), "# First")

    app.focus_key("ctrl+end")
    app.type_text(" tail")
    time.sleep(0.4)
    assert app.text() == "# First\nplain tail", app.text()
    rtf = app.rtf()
    assert_heading_style(rtf, "# First")
    assert_plain_style(rtf, "plain tail")

    # rtf() copies the whole document and moves the caret to offset 0.
    app.focus_key("ctrl+end")
    app.focus_key("enter")
    app.type_text("# Later")
    time.sleep(0.4)
    assert app.text() == "# First\nplain tail\n# Later", app.text()
    rtf = app.rtf()
    assert_heading_style(rtf, "# First")
    assert_plain_style(rtf, "plain tail")
    assert_heading_style(rtf, "# Later")


def test_partial_restyle_multiline_and_heading_enter(app):
    # A multi-line paste must restyle all changed lines, not only the last one.
    app.set_body("base")
    app.u("sel", 0, 0)
    app.u("setclip", "# Pasted\nplain")
    app.focus_key("ctrl+v")
    time.sleep(0.4)
    assert app.text() == "# Pasted\nplainbase", app.text()
    rtf = app.rtf()
    assert_heading_style(rtf, "# Pasted")
    assert_plain_style(rtf, "plainbase")

    # Enter in the middle of a heading must restyle the split-off line as plain.
    app.set_body("# Heading\nplain")
    assert_heading_style(app.rtf(), "# Heading")
    app.u("sel", 6, 6)
    app.focus_key("enter")
    time.sleep(0.4)
    assert app.text() == "# Head\ning\nplain", app.text()
    rtf = app.rtf()
    assert_heading_style(rtf, "# Head")
    assert_plain_style(rtf, "ing")
    assert_plain_style(rtf, "plain")


def test_code_fence_widens_restyle(app):
    app.set_body("# Heading\nplain tail")
    assert_heading_style(app.rtf(), "# Heading")

    # Insert an opening fence at the top. Restyling must extend to the end.
    app.u("sel", 0, 0)
    app.u("focuseditor")
    app.u("typefocus", "```")
    app.focus_key("enter")
    time.sleep(0.4)
    assert app.text() == "```\n# Heading\nplain tail", app.text()
    rtf = app.rtf()
    assert_muted_code_style(rtf, "# Heading")
    assert_muted_code_style(rtf, "plain tail")

    # Remove the opening fence. The heading below must become styled again.
    app.u("sel", 0, 3)
    app.focus_key("del")
    time.sleep(0.4)
    assert "# Heading" in app.text() and "plain tail" in app.text(), app.text()
    assert "```" not in app.text()
    rtf = app.rtf()
    assert_heading_style(rtf, "# Heading")
    assert_plain_style(rtf, "plain tail")


def test_undo_grouping_formatting_and_paste(app):
    # Bold
    app.set_body("bold me")
    app.u("sel", 0, 4)
    app.u("cmdsync", CMD_FORMAT_BOLD)
    time.sleep(0.3)
    assert app.text() == "**bold** me", app.text()
    rtf = app.rtf()
    line, fonts, colors = find_line(parse_rtf(rtf), "**bold** me")
    st = style_at(line, line["text"].index("bold"), fonts, colors)
    assert st.get("bold"), f"bold inner text not styled bold: {st}"
    app.focus_key("ctrl+z")
    time.sleep(0.3)
    assert app.text() == "bold me", f"bold undo: {app.text()!r}"
    rtf = app.rtf()
    line, fonts, colors = find_line(parse_rtf(rtf), "bold me")
    st = first_style(line, fonts, colors)
    assert not st.get("bold"), f"bold style not removed after undo: {st}"
    app.focus_key("ctrl+z")
    time.sleep(0.2)
    assert app.text() == "bold me", f"bold second undo changed text: {app.text()!r}"

    # Link
    app.set_body("site")
    app.u("sel", 0, 4)
    app.u("cmdsync", CMD_FORMAT_LINK)
    time.sleep(0.3)
    assert app.text() == "[site](https://)", app.text()
    app.focus_key("ctrl+z")
    time.sleep(0.3)
    assert app.text() == "site", f"link undo: {app.text()!r}"
    app.focus_key("ctrl+z")
    time.sleep(0.2)
    assert app.text() == "site", f"link second undo changed text: {app.text()!r}"

    # Bullet list
    app.set_body("item")
    app.u("sel", 0, 0)
    app.u("cmdsync", CMD_FORMAT_BULLETS)
    time.sleep(0.3)
    assert app.text() == "- item", app.text()
    app.focus_key("ctrl+z")
    time.sleep(0.3)
    assert app.text() == "item", f"bullet undo: {app.text()!r}"
    app.focus_key("ctrl+z")
    time.sleep(0.2)
    assert app.text() == "item", f"bullet second undo changed text: {app.text()!r}"

    # Pasted text
    app.set_body("base")
    app.focus_key("ctrl+end")
    app.u("setclip", "PASTED")
    app.focus_key("ctrl+v")
    time.sleep(0.4)
    assert app.text() == "basePASTED", app.text()
    app.focus_key("ctrl+z")
    time.sleep(0.3)
    assert app.text() == "base", f"paste undo: {app.text()!r}"
    app.focus_key("ctrl+z")
    time.sleep(0.2)
    assert app.text() == "base", f"paste second undo changed text: {app.text()!r}"


def test_large_note(app):
    line_count = 5200
    # Keep lines short so Wine's RichEdit preview rendering stays fast while
    # the note still has more than 5,100 lines.
    lines = ["# Heading 0"] + [f"L{i % 10}" for i in range(1, line_count)]
    body = "\n".join(lines)
    app.set_body(body)
    assert app.text() == body, (len(app.text()), len(body))

    app.focus_key("ctrl+end")
    app.type_text(" END")
    time.sleep(0.5)
    expected = body + " END"
    got = app.text()
    assert got == expected, (len(got), len(expected), got[-20:])
    assert_heading_style(app.rtf_range(0, 80), "# Heading 0")

    # Save and check the database after closing.
    app.u("cmdsync", CMD_SAVE)
    time.sleep(0.2)
    assert app.text() == expected


def check_large_saved(app, line_count, expected_suffix):
    import sqlite3
    db = app.data / "database.sqlite"
    con = sqlite3.connect(str(db))
    try:
        row = con.execute("SELECT body FROM notes ORDER BY updated_time DESC, rowid DESC LIMIT 1").fetchone()
    finally:
        con.close()
    assert row is not None, "no saved note found"
    body = row[0]
    assert body.endswith(expected_suffix), repr(body[-30:])
    assert body.count("\n") + 1 == line_count, (body.count("\n") + 1, line_count)


def main():
    ensure_binaries()
    print(f"Using {APP} and {UIAUTO}")
    app = WineApp()
    try:
        tests = [
            ("undo/redo typed text", test_undo_redo),
            ("typing pause keeps earlier styles", test_typing_pause_keeps_earlier_styles),
            ("partial restyle handles multi-line paste and heading Enter", test_partial_restyle_multiline_and_heading_enter),
            ("code fence widens restyle", test_code_fence_widens_restyle),
            ("one-step undo for formatting and paste", test_undo_grouping_formatting_and_paste),
            ("long note load, edit, style, save", test_large_note),
        ]
        for name, fn in tests:
            fn(app)
            print(f"PASS: {name}")
        app.close()
        check_large_saved(app, 5200, " END")
        print("PASS: long note saved to database")
    finally:
        app.close()
        app.cleanup()
    print("STYLED EDITOR TEST PASSED")


if __name__ == "__main__":
    main()
