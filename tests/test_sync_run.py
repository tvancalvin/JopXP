#!/usr/bin/env python3
"""Builds the sync harness, runs local-folder tests and WebDAV tests under Wine."""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request

ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OBJ = os.path.join(ROOT_DIR, 'build', 'obj')
EXE = os.path.join(ROOT_DIR, 'build', 'test_sync_harness.exe')
ENV = dict(os.environ, WINEDEBUG='-all')


def run(cmd, cwd=None, env=None, timeout=180):
    p = subprocess.run(cmd, cwd=cwd, env=env or ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


def build():
    env = dict(ENV, CXX='i686-w64-mingw32-g++', CC='i686-w64-mingw32-gcc')
    # Core objects are tiny; rebuild util/db to be safe.
    flags = ['-Isrc', '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0501', '-D_WIN32_WINNT=0x0501']
    for src, out in [('src/core/util.cpp', 'util.o'), ('src/core/db.cpp', 'db.o'), ('src/core/json.cpp', 'json_obj.o'), ('src/core/crypto.cpp', 'crypto_obj.o'), ('src/core/sync.cpp', 'sync_obj.o'), ('src/core/i18n.cpp', 'i18n_obj.o'), ('src/platform/win32/util_win32.cpp', 'util_win32.o'), ('src/platform/win32/http_winhttp.cpp', 'http_winhttp.o')]:
        rc, log = run(['i686-w64-mingw32-g++', '-O2', '-std=gnu++17', '-c', src, '-o', os.path.join(OBJ, out)] + flags, cwd=ROOT_DIR)
        if rc:
            print(log)
            raise SystemExit('compile failed: ' + src)
    if not os.path.exists(os.path.join(OBJ, 'sqlite3.o')):
        rc, log = run(['i686-w64-mingw32-gcc', '-O2', '-c', 'third_party/sqlite/sqlite3.c', '-o', os.path.join(OBJ, 'sqlite3.o'),
                       '-DSQLITE_THREADSAFE=1', '-DSQLITE_OS_WIN=1', '-DSQLITE_OMIT_LOAD_EXTENSION', '-DSQLITE_DQS=0', '-DSQLITE_ENABLE_FTS5', '-w'], cwd=ROOT_DIR)
        if rc:
            print(log)
            raise SystemExit('compile failed: sqlite3')
    cmd = ['i686-w64-mingw32-g++', '-O2', '-std=gnu++17', 'tests/test_sync_harness.cpp',
           os.path.join(OBJ, 'util.o'), os.path.join(OBJ, 'db.o'), os.path.join(OBJ, 'json_obj.o'), os.path.join(OBJ, 'crypto_obj.o'), os.path.join(OBJ, 'sync_obj.o'), os.path.join(OBJ, 'sqlite3.o'),
           os.path.join(OBJ, 'util_win32.o'), os.path.join(OBJ, 'http_winhttp.o'), os.path.join(OBJ, 'i18n_obj.o'),
           '-o', EXE, '-lwinhttp', '-ladvapi32', '-lcrypt32', '-lshell32', '-lole32', '-static', '-static-libgcc', '-static-libstdc++'] + flags
    rc, log = run(cmd, cwd=ROOT_DIR)
    if rc:
        print(log)
        raise SystemExit('link failed')


def winpath(p):
    return 'Z:' + os.path.abspath(p).replace('/', '\\')


def wine_expect(label, args, needles=(), want_ok=True, timeout=180):
    rc, log = run(['wine', EXE] + args, timeout=timeout)
    print(log)
    if (rc == 0) != want_ok or any(n not in log for n in needles):
        raise SystemExit(label)
    return log


def main():
    build()
    tmp = tempfile.mkdtemp(prefix='jopxp-sync-')
    try:
        print('== local folder sync selftest ==')
        rc, log = run(['wine', EXE, 'selftest', winpath(tmp)], timeout=240)
        print(log)
        if rc != 0:
            raise SystemExit('folder selftest failed (rc=%d)' % rc)

        print('== WebDAV sync test ==')
        dav_root = os.path.join(tmp, 'dav')
        port = 18765
        server = subprocess.Popen([sys.executable, os.path.join(ROOT_DIR, 'tests', 'test_sync_webdav.py'), dav_root, str(port)],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            line = server.stdout.readline().strip()
            print('server:', line)
            if not line.startswith('WEBDAV_READY'):
                raise SystemExit('webdav server did not start')
            url = line.split(' ', 1)[1]
            prof_a = os.path.join(tmp, 'davProfileA')
            prof_b = os.path.join(tmp, 'davProfileB')
            rc, log = run(['wine', EXE, 'webdav-test', url, 'jopxp', 'secret'])
            print(log)
            if rc != 0:
                raise SystemExit('webdav-test failed')
            rc, log = run(['wine', EXE, 'webdav-test', url, 'jopxp', 'wrong'])
            print(log)
            if rc == 0:
                raise SystemExit('webdav-test accepted wrong password')
            rc, log = run(['wine', EXE, 'webdav-push', winpath(prof_a), url, 'jopxp', 'secret'], timeout=240)
            print(log)
            if rc != 0:
                raise SystemExit('webdav push failed')
            rc, log = run(['wine', EXE, 'webdav-pull', winpath(prof_b), url, 'jopxp', 'secret'], timeout=240)
            print(log)
            if rc != 0:
                raise SystemExit('webdav pull failed')
            # One more push/pull to verify incremental over WebDAV.
            rc, log = run(['wine', EXE, 'webdav-pull', winpath(prof_b), url, 'jopxp', 'secret'], timeout=240)
            print(log)
            if rc != 0 or 'notes=' not in log or 'notes=0' in log:
                raise SystemExit('webdav pull verification failed')
            # Verify files really are in the server root.
            names = os.listdir(dav_root)
            items = [n for n in names if len(n) == 35 and n.endswith('.md')]
            print('webdav root items:', len(items), 'info.json' in names, '.resource' in names)
            if len(items) < 10 or 'info.json' not in names or '.resource' not in names:
                raise SystemExit('webdav target layout incomplete')
        finally:
            server.terminate()
            try:
                server.wait(timeout=5)
            except Exception:
                server.kill()

        print('== Joplin Server sync test ==')
        js_port = 18766
        server = subprocess.Popen([sys.executable, os.path.join(ROOT_DIR, 'tests', 'test_sync_joplinserver.py'), str(js_port)],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            line = server.stdout.readline().strip()
            print('server:', line)
            if not line.startswith('JOPLIN_SERVER_READY'):
                raise SystemExit('joplin server did not start')
            url = line.split(' ', 1)[1]
            user, password = 'jopxp@example.com', 'secret-pass'
            prof_a = os.path.join(tmp, 'jsProfileA')
            prof_b = os.path.join(tmp, 'jsProfileB')

            wine_expect('joplin-test failed', ['joplin-test', url, user, password], ['testJoplinServer ok'])
            wine_expect('joplin-test accepted wrong password', ['joplin-test', url, user, 'wrong'], want_ok=False)
            wine_expect('joplin-test accepted a wrong URL path',
                        ['joplin-test', 'http://127.0.0.1:%d/not-joplin' % js_port, user, password], want_ok=False)
            wine_expect('joplin push failed', ['joplin-push', winpath(prof_a), url, user, password], timeout=240)

            def debug_items():
                with urllib.request.urlopen(url + '/__debug/items', timeout=10) as resp:
                    raw = json.loads(resp.read().decode('utf-8'))
                return {k: base64.b64decode(v) for k, v in raw.items()}

            items = debug_items()
            res_names = [n for n in items if n.startswith('.resource/')]
            if len(items) <= 7 or not res_names or 'info.json' not in items or '.sync/version.txt' not in items:
                raise SystemExit('joplin server target layout incomplete (pagination check)')
            if not any(b'Hello from Joplin Server.' in v for v in items.values()):
                raise SystemExit('pushed note body missing on server')
            if not any(v == b'Joplin Server attachment bytes' for v in items.values()):
                raise SystemExit('pushed resource bytes missing on server')

            wine_expect('joplin pull failed', ['joplin-pull', winpath(prof_b), url, user, password],
                        ['Server note', 'Hello from Joplin Server.', 'RESOURCE server.txt | 30', 'notes=7'], timeout=240)
            wine_expect('joplin second pull failed', ['joplin-pull', winpath(prof_b), url, user, password], ['notes=7'], timeout=240)
            wine_expect('joplin update failed', ['joplin-update', winpath(prof_a), url, user, password], timeout=240)
            wine_expect('joplin pull did not get the updated note', ['joplin-pull', winpath(prof_b), url, user, password],
                        ['Updated body from Joplin Server.'], timeout=240)
            wine_expect('joplin delete failed', ['joplin-delete', winpath(prof_a), url, user, password], timeout=240)
            log = wine_expect('joplin delete did not reach the second profile', ['joplin-pull', winpath(prof_b), url, user, password],
                              ['notes=6'], timeout=240)
            if 'NOTE Server note' in log:
                raise SystemExit('deleted note still in the second profile')
            if any(b'Server note' in v for v in debug_items().values()):
                raise SystemExit('deleted note still on the Joplin server')
        finally:
            server.terminate()
            try:
                server.wait(timeout=5)
            except Exception:
                server.kill()
        print('ALL SYNC TESTS PASSED')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    main()
