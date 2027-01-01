#!/usr/bin/env python3
"""Measure Styled editor restyling times on a 10,500-line note under Wine.

Run from the project folder:
    python3 tests/bench_styled_editor.py
"""
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import (  # noqa: E402
    APP, UIAUTO, WineApp, ensure_binaries, winpath, CMD_LAYOUT_EDITOR,
)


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


def main():
    ensure_binaries()
    print(f"Using {APP} and {UIAUTO}")
    line_count = 10500
    lines = ["# Bench Heading"] + [f"L{i % 10}" for i in range(1, line_count)]
    body = "\n".join(lines)
    assert len(lines) >= 10001

    app = WineApp()
    try:
        app.u("cmdsync", CMD_LAYOUT_EDITOR)
        p = app.dir / "bench-body.txt"
        p.write_bytes(body.replace("\n", "\r\n").encode("utf-8"))
        app.u("seteditorfile", winpath(p))

        # (a) Full Styled restyle (switches from Editor to Styled mode).
        out = app.u("fullstyle")
        full_ms = parse_ms(out, "full_style_ms")
        print(f"(a) full Styled restyle of {line_count} lines: {full_ms:.3f} ms")
        assert full_ms > 0
        wait_responsive(app)

        # (b) Incremental restyle after typing at the end of the note.
        app.u("focuseditor")
        app.u("ikey", "ctrl+end")
        time.sleep(0.05)
        out = app.u("typestyle", " X")
        incremental_ms = parse_ms(out, "style_ms")
        print(f"(b) incremental restyle after typing at end: {incremental_ms:.3f} ms")
        assert incremental_ms >= 0

        # (c) Open a code fence near the top; restyling must extend to the end.
        out = app.u("typestyleat", 0, 0, "```\n")
        fence_open_ms = parse_ms(out, "style_ms")
        print(f"(c) restyle after opening a code fence at top: {fence_open_ms:.3f} ms")
        assert fence_open_ms >= 0

        # (d) Remove that opening fence; restyling must extend to the end again.
        out = app.u("delselstyle", 0, 3)
        fence_close_ms = parse_ms(out, "style_ms")
        print(f"(d) restyle after removing the opening fence: {fence_close_ms:.3f} ms")
        assert fence_close_ms >= 0

        # Allow the pending autosave to finish, then check the final text and
        # the heading style at the top of the note.
        wait_responsive(app)
        got = app.text()
        expected = "\n" + body + " X"
        assert got == expected, (len(got), len(expected), repr(got[:40]), repr(got[-20:]))
        assert got.count("\n") + 1 == line_count + 1
        assert got.startswith("\n# Bench Heading\n"), repr(got[:40])
        print("PASS: benchmark text checks")

        print("BENCHMARK RESULT")
        print(f"  lines: {line_count}")
        print(f"  full_style_ms={full_ms:.3f}")
        print(f"  incremental_ms={incremental_ms:.3f}")
        print(f"  fence_open_ms={fence_open_ms:.3f}")
        print(f"  fence_close_ms={fence_close_ms:.3f}")
    finally:
        app.close()
        app.cleanup()


if __name__ == "__main__":
    main()
