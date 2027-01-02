#!/usr/bin/env python3
"""Build and run store tests for search, paging, backups and large attachments."""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OBJ = os.path.join(ROOT, 'build', 'obj')
EXE = os.path.join(ROOT, 'build', 'test_store.exe')


def run(cmd, timeout=300, cwd=ROOT):
    p = subprocess.run(cmd, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout


def winpath(path):
    return 'Z:' + os.path.abspath(path).replace('/', '\\')


def main():
    if not os.path.exists(os.path.join(OBJ, 'db.o')):
        rc, log = run(['bash', 'scripts/build.sh'])
        if rc != 0:
            print(log)
            return rc
    link = [
        'i686-w64-mingw32-g++', '-municode', '-O2', '-std=gnu++17',
        '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0501', '-D_WIN32_WINNT=0x0501',
        '-Isrc', 'tests/test_store_win.cpp',
        os.path.join(OBJ, 'db.o'), os.path.join(OBJ, 'util.o'), os.path.join(OBJ, 'util_win32.o'), os.path.join(OBJ, 'i18n.o'), os.path.join(OBJ, 'sqlite3.o'),
        '-o', EXE,
        '-lole32', '-luuid', '-lgdi32', '-luser32', '-lcrypt32', '-ladvapi32',
        '-lshell32', '-lshlwapi',
        '-static', '-static-libgcc', '-static-libstdc++',
    ]
    rc, log = run(link)
    if rc != 0:
        print(log)
        return rc
    tmp = tempfile.mkdtemp(prefix='jopxp-store-')
    try:
        rc, log = run(['env', 'WINEDEBUG=-all', 'wine', EXE, winpath(tmp)], timeout=600)
        print(log, end='')
        return rc
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
