#!/usr/bin/env python3
"""Round-trip tests for JopXP import/export (run under Wine)."""
import base64
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "interop_harness.exe"


def run(*args, expect=0):
    cmd = ["wine", str(EXE)] + [str(a) for a in args]
    env = os.environ.copy()
    env.setdefault("WINEDEBUG", "-all")
    p = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=180)
    out = p.stdout + p.stderr
    if expect is not None and p.returncode != expect:
        print("COMMAND FAILED:", " ".join(cmd))
        print(out)
        raise SystemExit(1)
    return out


def parse_kv(line):
    prefix, rest = line.split(" ", 1)
    kv = {}
    for part in rest.split(" "):
        if "=" in part:
            k, v = part.split("=", 1)
            kv[k] = v
    return prefix, kv


def dump(profile):
    out = {}
    for line in run("dump", profile).splitlines():
        line = line.rstrip("\r")
        if not line or "|" not in line:
            continue
        parts = line.split("|")
        kind = parts[0]
        if kind == "FOLDER":
            out.setdefault("folders", []).append(parts[1])
        elif kind == "TAG":
            out.setdefault("tags", []).append(parts[1])
        elif kind == "NOTE":
            out.setdefault("notes", []).append({
                "title": parts[1], "folder": parts[2],
                "body": base64.b64decode(parts[3]).decode("utf-8"),
                "tags": [t for t in parts[4].split(",") if t],
                "favorite": parts[5] == "1", "todo": parts[6] == "1", "trash": parts[7] == "1",
            })
        elif kind == "RESOURCE":
            out.setdefault("resources", []).append({
                "title": parts[1], "ext": parts[2], "data": base64.b64decode(parts[3]),
            })
    return out


def stats(profile):
    line = [l for l in run("stats", profile).splitlines() if l.startswith("STATS ")][0]
    return parse_kv(line)[1]


def main():
    base = Path(tempfile.mkdtemp(prefix="jopxp-interop-"))
    print("Work dir:", base)
    ok = True

    def check(cond, msg):
        nonlocal ok
        print(("PASS " if cond else "FAIL ") + msg)
        if not cond:
            ok = False

    try:
        a = base / "profileA"
        out = run("seed", a, "withres")
        print(out.strip())
        sa = stats(a)
        da = dump(a)
        check(sa["notes"] == "6" and sa["folders"] == "2" and sa["tags"] == "4", "seeded profile counts (6 notes, 2 notebooks, 4 tags)")
        check(sa["resources"] == "1", "seeded resource")
        welcome = next(n for n in da["notes"] if n["title"] == "Welcome to JopXP")
        check(":/" in welcome["body"], "welcome note has a resource link")

        # ---------- JEX export
        jex = base / "JopXP-export.jex"
        out = run("jex-export", a, jex)
        print(out.strip())
        check(jex.exists() and jex.stat().st_size > 1024, "JEX file was written")
        with tarfile.open(jex, "r:") as tf:
            members = tf.getmembers()
            names = [m.name for m in members]
            print("JEX entries:", names[:8], "... total", len(names))
            item_files = [n for n in names if "/" not in n and n.endswith(".md")]
            resource_files = [n for n in names if n.startswith("resources/")]
            check(len(item_files) >= 6, "JEX has root item .md files")
            check(len(resource_files) == 1, "JEX has resources/<id>.<ext> blob")
            check(all(len(Path(n).stem) == 32 for n in item_files), "JEX item file names are 32-char ids")
            note_texts = []
            for m in members:
                if m.isfile() and "/" not in m.name and m.name.endswith(".md"):
                    note_texts.append(tf.extractfile(m).read().decode("utf-8"))
            check(any("type_: 1" in t for t in note_texts), "JEX contains note items (type_: 1)")
            check(any("type_: 2" in t for t in note_texts), "JEX contains folder items (type_: 2)")
            check(any("type_: 5" in t for t in note_texts), "JEX contains tag items (type_: 5)")
            check(any(t.startswith("Welcome to JopXP\n\n") for t in note_texts), "note serialization starts with title, blank line, body")
            check(all("type_:" in t for t in note_texts), "every JEX item ends with type_ property")
        # System tar can read it too.
        t = subprocess.run(["tar", "-tf", str(jex)], capture_output=True, text=True)
        check(t.returncode == 0 and len(t.stdout.splitlines()) == len(names), "GNU tar lists the JEX archive")

        # ---------- JEX import into a fresh profile
        b = base / "profileB"
        out = run("jex-import", b, jex)
        print(out.strip())
        sb = stats(b)
        db = dump(b)
        check(sb["notes"] == sa["notes"] and sb["folders"] == sa["folders"] and sb["tags"] == sa["tags"] and sb["resources"] == sa["resources"],
              "JEX import preserves notes, folders, tags and resources")
        wa = next(n for n in da["notes"] if n["title"] == "Welcome to JopXP")
        wb = next(n for n in db["notes"] if n["title"] == "Welcome to JopXP")
        check(wa["tags"] == wb["tags"] and wa["favorite"] == wb["favorite"], "JEX import preserves tags and favorite flag")
        check(len(db["resources"]) == 1 and db["resources"][0]["data"] == da["resources"][0]["data"], "JEX resource bytes round-trip")
        old_rid = re.findall(r":/([a-f0-9]{32})", wa["body"])[0]
        ids_b = re.findall(r":/([a-f0-9]{32})", wb["body"])
        check(len(ids_b) == 2, "resource links preserved in note body")
        check(db["resources"][0]["title"] == da["resources"][0]["title"], "resource title preserved")
        # Real resource blob exists at the new id path.
        res_files = list((b / "resources").glob("*"))
        check(len(res_files) == 1 and res_files[0].read_bytes() == da["resources"][0]["data"], "resource file stored at new id")
        rid = res_files[0].name.split(".")[0]
        check((":/" + rid) in wb["body"], "body link remapped to new resource id")

        # ---------- RAW directory import
        raw = base / "raw"
        raw.mkdir()
        with tarfile.open(jex, "r:") as tf:
            tf.extractall(raw)
        c = base / "profileC"
        out = run("raw-import", c, raw)
        print(out.strip())
        sc = stats(c)
        check(sc["notes"] == sa["notes"] and sc["folders"] == sa["folders"] and sc["resources"] == sa["resources"], "RAW directory import matches JEX import")

        # ---------- Markdown export
        md = base / "Markdown export"
        out = run("md-export", a, md)
        print(out.strip())
        md_files = sorted(p.relative_to(md).as_posix() for p in md.rglob("*.md"))
        print("Markdown files:", md_files)
        index = (md / "index.md").read_text(encoding="utf-8")
        check("<!-- jopxp-export-index -->" in index, "Markdown export has index marker")
        check(any(p.startswith("Welcome/") for p in md_files), "Markdown export creates notebook directory")
        welcome_md = next(md.glob("Welcome/Welcome to JopXP-*.md"))
        wt = welcome_md.read_text(encoding="utf-8")
        check(wt.startswith("---\ntitle: \"Welcome to JopXP\""), "Markdown front matter has quoted title")
        check("tags: [\"getting-started\"]" in wt, "Markdown front matter has tags")
        check("_resources/" in wt and (":" + "/" + old_rid) not in wt, "Markdown export rewrites real resource links")
        res_dir = md / "Welcome" / "_resources"
        exported_res = list(res_dir.glob("*"))
        check(len(exported_res) >= 1 and exported_res[0].read_bytes() == da["resources"][0]["data"], "Markdown export copies resource bytes")

        # ---------- Markdown import
        d = base / "profileD"
        out = run("md-import", d, md, "Imported Root")
        print(out.strip())
        sd = stats(d)
        dd = dump(d)
        check(sd["notes"] == sa["notes"], "Markdown import preserves note count")
        check(sd["folders"] == sa["folders"] and sd["tags"] == sa["tags"], "Markdown import preserves notebook and tag counts")
        check(sd["resources"] == "1", "Markdown import re-attaches local resource")
        wd = next(n for n in dd["notes"] if n["title"] == "Welcome to JopXP")
        check(wd["tags"] == ["getting-started"], "Markdown import restores tags")
        check("_resources/" not in wd["body"] and ":/" in wd["body"], "Markdown import converts resource link to :/id")
        check(len(dd["resources"]) == 1 and dd["resources"][0]["data"] == da["resources"][0]["data"], "Markdown resource bytes round-trip")

        # ---------- HTML export
        html = base / "HTML export"
        out = run("html-export", a, html)
        print(out.strip())
        check((html / "index.html").exists() and (html / "style.css").exists(), "HTML export has index.html and style.css")
        pages = [p for p in html.glob("*.html") if p.name != "index.html"]
        check(len(pages) == int(sa["notes"]), "HTML export has one page per active note")
        idx_html = (html / "index.html").read_text(encoding="utf-8")
        check("Welcome to JopXP" in idx_html and "Projects" in idx_html, "HTML index lists notebooks and notes")
        wpage = next(p for p in pages if "Welcome to JopXP" in p.name)
        whtml = wpage.read_text(encoding="utf-8")
        check("_resources/" in whtml and (":" + "/" + old_rid) not in whtml, "HTML export rewrites real resource links")
        check("sample.txt" in whtml or "Welcome to JopXP" in whtml, "HTML page has content")
        html_res = list((html / "_resources").glob("*"))
        check(len(html_res) == 1 and html_res[0].read_bytes() == da["resources"][0]["data"], "HTML export copies resources")

        # ---------- invalid input
        bad = base / "bad.jex"
        bad.write_bytes(b"this is not a tar archive at all" * 40)
        out = run("jex-import", base / "profileE", bad, expect=1)
        check("ok=0" in out, "invalid JEX fails with a clear result")
        empty = base / "empty"
        empty.mkdir()
        out = run("jex-import", base / "profileF", base / "empty.jex", expect=1)
        check("ok=0" in out, "missing JEX fails cleanly")
    finally:
        if ok:
            shutil.rmtree(base, ignore_errors=True)
        else:
            print("Keeping work dir for inspection:", base)
    print("\nRESULT:", "ALL PASSED" if ok else "SOME TESTS FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
