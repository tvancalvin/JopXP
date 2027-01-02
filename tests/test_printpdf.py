#!/usr/bin/env python3
"""Build and run the JopXP PDF export test under Wine."""
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
OBJ = BUILD / "obj"
EXE = BUILD / "test_printpdf.exe"
FLAGS = ['-O2', '-std=gnu++17', '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0501', '-D_WIN32_WINNT=0x0501', '-Isrc']


def run(cmd, cwd=ROOT, timeout=240):
    env = dict(os.environ, WINEDEBUG='-all')
    p = subprocess.run([str(c) for c in cmd], cwd=str(cwd), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


def build():
    for src, obj in [('src/platform/win32/printpdf.cpp', 'printpdf.o'), ('src/core/markdown.cpp', 'markdown.o'),
                     ('src/core/util.cpp', 'util.o'), ('src/core/i18n.cpp', 'i18n.o'), ('src/platform/win32/util_win32.cpp', 'util_win32.o'),
                     ('third_party/md4c/md4c.c', 'md4c.o'),
                     ('third_party/md4c/md4c-html.c', 'md4c-html.o'), ('third_party/md4c/entity.c', 'entity.o')]:
        if src.endswith('.c'):
            rc, log = run(['i686-w64-mingw32-gcc', '-O2', '-Ithird_party/md4c', '-c', src, '-o', OBJ / obj])
        else:
            rc, log = run(['i686-w64-mingw32-g++', '-c', src, '-o', OBJ / obj] + FLAGS)
        if rc:
            print(log)
            raise SystemExit('compile failed: ' + src)
    rc, log = run(['i686-w64-mingw32-g++', 'tests/test_printpdf_win.cpp',
                   OBJ / 'printpdf.o', OBJ / 'markdown.o', OBJ / 'util.o', OBJ / 'util_win32.o', OBJ / 'i18n.o',
                   OBJ / 'md4c.o', OBJ / 'md4c-html.o', OBJ / 'entity.o',
                   '-o', EXE, '-lgdiplus', '-lole32', '-luuid', '-lcomdlg32', '-lgdi32',
                   '-luser32', '-lcrypt32', '-ladvapi32', '-lshell32',
                   '-static', '-static-libgcc', '-static-libstdc++'] + FLAGS)
    if rc:
        print(log)
        raise SystemExit('link failed')


def pages(pdf):
    rc, out = run(['pdfinfo', pdf], timeout=30)
    if rc:
        raise SystemExit('pdfinfo failed: ' + out)
    m = re.search(r'^Pages:\s+(\d+)', out, re.M)
    if not m:
        raise SystemExit('no page count: ' + out)
    return int(m.group(1))


def winpath(p):
    return 'Z:' + os.path.abspath(p).replace('/', '\\')


def main():
    build()
    tmp = tempfile.mkdtemp(prefix='jopxp-pdf-')
    try:
        for name, mode, min_pages, max_pages in [('short', None, 1, 1), ('long', 'long', 2, 6), ('huge', 'huge', 15, 40)]:
            pdf = os.path.join(tmp, name + '.pdf')
            cmd = ['wine', EXE, winpath(pdf)] + ([mode] if mode else [])
            rc, log = run(cmd, timeout=300)
            if rc:
                print(log)
                raise SystemExit('PDF test failed: ' + name)
            n = pages(pdf)
            if not (min_pages <= n <= max_pages):
                raise SystemExit('%s: unexpected page count %d (want %d..%d)' % (name, n, min_pages, max_pages))
            print('  %s: %d pages OK' % (name, n))
        # Render page 1 and the last page and check that each has dark text pixels.
        huge = os.path.join(tmp, 'huge.pdf')
        last_page = pages(huge)
        for label, page in [('first', 1), ('last', last_page)]:
            base = os.path.join(tmp, 'chk-' + label)
            rc, out = run(['pdftoppm', '-r', '40', '-gray', '-f', str(page), '-l', str(page), '-singlefile', huge, base], timeout=60)
            if rc:
                raise SystemExit('pdftoppm failed: ' + out)
            data = Path(base + '.pgm').read_bytes()
            # Skip the P5 header (three lines plus the max value).
            parts = data.split(b'\n', 3)
            pixels = parts[3]
            dark = sum(1 for b in pixels if b < 180)
            if dark < 1000:
                raise SystemExit('%s page has too few dark pixels: %d' % (label, dark))
            print('  %s page rendering OK (%d dark pixels)' % (label, dark))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('PDF TEST PASSED')


if __name__ == '__main__':
    main()
