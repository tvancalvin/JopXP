#!/usr/bin/env python3
"""Focused regression tests for code-review fixes in the core modules.

Builds a small Windows helper against the existing build/obj objects and runs
it under Wine. Covers database delete/FTS migration, crypto work-factor limits,
JSON/util edge cases and Markdown HTML sanitization.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OBJ = ROOT / "build" / "obj"
ENV = dict(os.environ, WINEDEBUG="-all")

HELPER_SRC = r'''
#include "core/db.h"
#include "core/crypto.h"
#include "core/json.h"
#include "core/markdown.h"
#include "core/util.h"
#include "third_party/sqlite/sqlite3.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

static int failures = 0;
static void check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL: %s (line %d)\n", what, line);
        ++failures;
    }
}
#define CHECK(cond, what) check((cond), (what), __LINE__)

static bool contains(const std::wstring& s, const wchar_t* needle) {
    return s.find(needle) != std::wstring::npos;
}

static int scalar(sqlite3* db, const char* sql, const std::wstring& id) {
    sqlite3_stmt* st = nullptr;
    int value = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, util::narrow(id).c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) value = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return value;
}

static bool triggerSql(sqlite3* db, std::wstring& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT sql FROM sqlite_master WHERE type='trigger' AND name='notes_fts_au'", -1, &st, nullptr) != SQLITE_OK)
        return false;
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* text = sqlite3_column_text(st, 0);
        if (text) { sql = util::widen((const char*)text); ok = true; }
    }
    sqlite3_finalize(st);
    return ok;
}

static void testDatabase(const std::wstring& dir) {
    util::setLogPath(util::joinPath(dir, L"review-test.log"));
    Store s;
    std::wstring err;
    CHECK(s.open(dir, &err), "store opens");

    // Delete a notebook subtree: active notes move to Trash, trashed notes are
    // detached, child folders disappear, and the work is transaction-safe.
    std::wstring root = s.addFolder(L"Review Root");
    std::wstring child = s.addFolder(L"Review Child", root);
    CHECK(!root.empty() && !child.empty(), "create folder tree");
    std::wstring activeId = s.createNote(child, L"Review Active Note", L"unique reviewdeletetoken alpha");
    std::wstring trashId = s.createNote(child, L"Review Trash Note", L"already trashed");
    CHECK(!activeId.empty() && !trashId.empty(), "create notes in child folder");
    CHECK(s.deleteNote(trashId), "move second note to trash");
    int trashed = 0;
    CHECK(s.deleteFolder(root, &trashed), "deleteFolder succeeds");
    CHECK(trashed == 1, "deleteFolder counts one active note moved to trash");
    CHECK(s.folder(root).id.empty() && s.folder(child).id.empty(), "folder subtree removed");
    Note a = s.note(activeId);
    Note t = s.note(trashId);
    CHECK(!a.id.empty() && a.deletedTime > 0 && a.parentId.empty(), "active note moved to trash and detached");
    CHECK(!t.id.empty() && t.deletedTime > 0 && t.parentId.empty(), "trashed note detached from deleted folder");
    CHECK(contains(a.title, L"Review Active Note"), "note title preserved after folder delete");

    // FTS update trigger must exist for title/body changes and skip metadata-only
    // updates. The migration must also have advanced user_version.
    std::wstring trg;
    CHECK(triggerSql(s.handle(), trg), "FTS update trigger exists");
    CHECK(contains(trg, L"AFTER UPDATE OF title, body"), "FTS trigger limits to title/body updates");
    CHECK(contains(trg, L"WHEN new.title IS NOT old.title OR new.body IS NOT old.body"), "FTS trigger skips metadata-only updates");
    sqlite3_stmt* st = nullptr;
    int version = 0;
    if (sqlite3_prepare_v2(s.handle(), "PRAGMA user_version", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) version = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    CHECK(version >= 3, "database user_version migrated to 3");

    // Permanent note delete removes FTS rows, tag links, revisions, resource
    // links and unreferenced resource blobs/files, and records sync deletions.
    std::wstring cleanupFolder = s.addFolder(L"Review Cleanup");
    std::wstring noteId = s.createNote(cleanupFolder, L"Review Cleanup Note", L"unique reviewcleanuptoken body");
    std::wstring tagId = s.addTag(L"ReviewCleanupTag");
    s.setNoteTags(noteId, { tagId });
    std::string blob = "review cleanup attachment bytes";
    std::wstring rid = s.addResourceFromData(noteId, L"review.txt", blob, &err);
    CHECK(!rid.empty(), "resource added to cleanup note");
    Note before = s.note(noteId);
    CHECK(s.updateNoteFields(noteId, before.title, before.body + L" :/" + rid, true), "resource linked in note body");
    Resource res = s.resource(rid);
    std::wstring resPath = s.resourcePath(res);
    CHECK(util::fileExists(resPath), "attachment file exists before delete");
    CHECK(s.deleteNotePermanently(noteId), "permanent note delete succeeds");
    CHECK(s.note(noteId).id.empty(), "deleted note row removed");
    CHECK(s.resource(rid).id.empty(), "unreferenced resource row removed");
    CHECK(!util::fileExists(resPath), "unreferenced resource file removed");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM note_fts WHERE note_id=?", noteId) == 0, "permanent delete removes FTS row");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM note_tags WHERE note_id=?", noteId) == 0, "permanent delete removes tag links");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM revisions WHERE note_id=?", noteId) == 0, "permanent delete removes revisions");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM note_resources WHERE note_id=?", noteId) == 0, "permanent delete removes resource links");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM sync_deleted WHERE item_type=1 AND item_id=?", noteId) == 1, "permanent delete records note tombstone");
    CHECK(scalar(s.handle(), "SELECT COUNT(*) FROM sync_deleted WHERE item_type=4 AND item_id=?", rid) == 1, "resource cleanup records resource tombstone");
    s.close();
}

static void testCrypto() {
    // Unknown SJCL data with an attacker-controlled work factor must fail before
    // running PBKDF2. The same shape with a normal work factor gets to decrypt.
    std::string base = "{\"v\":1,\"iter\":%s,\"ks\":128,\"ts\":64,\"mode\":\"ccm\",\"salt\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"iv\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"ct\":\"AAAA\"}";
    auto make = [&](const char* iter) {
        std::string s = base;
        size_t p = s.find("%s");
        s.replace(p, 2, iter);
        return s;
    };
    std::wstring out, err;
    CHECK(!crypto::decryptMasterKey(5, "pw", make("1000001"), out, err), "SJCL iteration count above cap rejected");
    CHECK(contains(err, L"iteration"), "SJCL cap reports iteration error");
    err.clear();
    CHECK(!crypto::decryptMasterKey(5, "pw", make("0"), out, err), "SJCL iteration count zero rejected");
    CHECK(contains(err, L"iteration"), "SJCL zero count reports iteration error");
    err.clear();
    CHECK(!crypto::decryptMasterKey(5, "pw", make("12.5"), out, err), "SJCL fractional iteration count rejected");
    CHECK(contains(err, L"iteration"), "SJCL fractional count reports iteration error");
    err.clear();
    CHECK(!crypto::decryptMasterKey(5, "pw", make("10000"), out, err), "SJCL normal count reaches decryption");
    CHECK(contains(err, L"wrong password") || contains(err, L"damaged"), "SJCL normal count fails on bad ciphertext, not work factor");
}

static void testJsonAndUtil() {
    CHECK(util::parseInt64(L"99999999999999999999999999") == std::numeric_limits<int64_t>::max(), "parseInt64 clamps huge positive value");
    CHECK(util::parseInt64(L"-99999999999999999999999999") == std::numeric_limits<int64_t>::min(), "parseInt64 clamps huge negative value");
    CHECK(util::parseInt64(L"9223372036854775807") == std::numeric_limits<int64_t>::max(), "parseInt64 keeps INT64_MAX");
    CHECK(util::parseInt64(L"-9223372036854775808") == std::numeric_limits<int64_t>::min(), "parseInt64 keeps INT64_MIN");

    std::string raw;
    raw.push_back((char)0x01);
    raw.push_back((char)0x1f);
    raw.push_back('"');
    raw.push_back('\\');
    raw.push_back('\n');
    CHECK(util::jsonEscapeA(raw) == "\\u0001\\u001f\\\"\\\\\\n", "jsonEscapeA escapes control characters");

    JsonValue nan = JsonValue::number(std::numeric_limits<double>::quiet_NaN());
    JsonValue inf = JsonValue::number(std::numeric_limits<double>::infinity());
    CHECK(nan.dump() == "null", "JSON dump writes null for NaN");
    CHECK(inf.dump() == "null", "JSON dump writes null for Infinity");

    // A fractional number just below the old 1e-9 tolerance must not be rounded
    // to an integer during serialization.
    std::string dumped = JsonValue::number(1.0000000001).dump();
    CHECK(dumped != "1", "JSON dump keeps small fractional part");
    CHECK(dumped.find('.') != std::string::npos, "JSON fractional value keeps decimal point");
}

static void testMarkdownSanitization() {
    std::wstring bad =
        L"# Safe Title\n\n"
        L"<script>alert('x')</script>\n\n"
        L"<style>body{background:url(javascript:alert(1))}</style>\n\n"
        L"<iframe src=\"https://evil.example\"></iframe>\n\n"
        L"<img src=\"x\" onerror=\"alert(1)\">\n\n"
        L"<a href=\"javascript:alert(1)\" onclick=\"evil()\">bad link</a>\n\n"
        L"<div data-ok=\"yes\" onmouseover=\"evil()\">safe text</div>\n\n"
        L"[md link](javascript:alert(1))\n";
    std::wstring html = md::renderHtml(bad);
    CHECK(!contains(html, L"<script"), "Markdown HTML strips script tags and content");
    CHECK(!contains(html, L"<style"), "Markdown HTML strips style tags and content");
    CHECK(!contains(html, L"<iframe"), "Markdown HTML strips iframe tags");
    CHECK(!contains(html, L"onerror") && !contains(html, L"onclick") && !contains(html, L"onmouseover"), "Markdown HTML strips event handler attributes");
    CHECK(!contains(html, L"javascript:"), "Markdown HTML strips javascript URLs");
    CHECK(contains(html, L"safe text"), "Markdown HTML keeps safe text");
    CHECK(contains(html, L"data-ok=\"yes\""), "Markdown HTML keeps safe attributes");

    std::wstring doc = md::renderHtmlDocument(L"Body <script>x</script>", L"Title <x> & \"q\"");
    CHECK(contains(doc, L"<title>Title &lt;x&gt; &amp; &quot;q&quot;</title>"), "HTML document escapes the title");
    CHECK(!contains(doc, L"<script"), "HTML document sanitizes body HTML");
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: review_helper <data-dir>\n");
        return 2;
    }
    testDatabase(util::widen(argv[1]));
    testCrypto();
    testJsonAndUtil();
    testMarkdownSanitization();
    if (failures) {
        std::printf("REVIEW FIXES HELPER FAILED (%d)\n", failures);
        return 1;
    }
    std::printf("REVIEW FIXES HELPER PASSED\n");
    return 0;
}
'''


def run(cmd, timeout=180, env=None):
    p = subprocess.run([str(c) for c in cmd], cwd=str(ROOT), env=env or ENV,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode("utf-8", "replace")


NATIVE_CRYPTO_SRC = textwrap.dedent(r'''
    #include "core/crypto.h"
    #include "core/util.h"
    #include <cstdio>
    #include <random>
    #include <string>

    namespace util {
    std::string randomBytes(size_t n) {
        std::random_device rd;
        std::string out(n, '\0');
        for (size_t i = 0; i < n; ++i) out[i] = (char)(rd() & 0xFF);
        return out;
    }
    }

    int main() {
        if (sizeof(wchar_t) != 4) {
            std::printf("expected 4-byte wchar_t on this platform\n");
            return 2;
        }
        const std::string mkHex(512, 'a');
        const std::string id = "0123456789abcdef0123456789abcdef";
        const std::wstring text = L"caf\u00e9 \u00e8\u00ea \u4e2d\u6587 \U0001F344 \U0001F600";
        std::string msg;
        std::wstring err;
        if (!crypto::encryptText(10, mkHex, id, text, msg, err)) {
            std::printf("encryptText failed: %ls\n", err.c_str());
            return 3;
        }
        std::wstring plain;
        int method = 0;
        std::string kid;
        if (!crypto::decryptText(mkHex, msg, plain, method, kid, err)) {
            std::printf("decryptText failed: %ls\n", err.c_str());
            return 4;
        }
        if (plain != text || method != 10 || kid != id) {
            std::printf("4-byte wchar_t unicode round-trip mismatch\n");
            return 5;
        }
        // Split the two surrogate units of U+1F344 across the 65536-wchar chunk boundary.
        std::wstring split;
        split.append(65535, L'a');
        split += (wchar_t)0xD83C;
        split += (wchar_t)0xDF44;
        split += L'z';
        const std::wstring expected = std::wstring(65535, L'a') + L"\U0001F344z";
        std::string splitMsg;
        if (!crypto::encryptText(10, mkHex, id, split, splitMsg, err)) {
            std::printf("split encryptText failed: %ls\n", err.c_str());
            return 6;
        }
        std::wstring splitPlain;
        if (!crypto::decryptText(mkHex, splitMsg, splitPlain, method, kid, err)) {
            std::printf("split decryptText failed: %ls\n", err.c_str());
            return 7;
        }
        if (splitPlain != expected) {
            std::printf("split surrogate pair was not joined across chunks\n");
            return 8;
        }
        std::printf("NATIVE CRYPTO UNICODE PASSED\n");
        return 0;
    }
''')


def run_native_crypto_unicode(tmp):
    src = tmp / "native_crypto_unicode.cpp"
    exe = tmp / "native_crypto_unicode"
    src.write_text(NATIVE_CRYPTO_SRC, encoding="utf-8")
    link = [
        "g++", "-O2", "-std=gnu++17", "-Isrc", src,
        ROOT / "src" / "core" / "crypto.cpp",
        ROOT / "src" / "core" / "json.cpp",
        ROOT / "src" / "core" / "util.cpp",
        "-o", exe,
    ]
    rc, log = run(link, timeout=240, env=dict(os.environ))
    if rc != 0:
        print(log)
        raise SystemExit("native crypto unicode helper compile failed")
    rc, log = run([exe], timeout=240, env=dict(os.environ))
    print(log, end="")
    if rc != 0 or "NATIVE CRYPTO UNICODE PASSED" not in log:
        raise SystemExit("native 4-byte wchar_t crypto unicode test failed")


def winpath(path):
    return "Z:" + str(Path(path).resolve()).replace("/", "\\")


def ensure_objects():
    needed = ["db.o", "crypto.o", "json.o", "markdown.o", "util.o", "util_win32.o", "i18n.o",
              "sqlite3.o", "md4c.o", "md4c-html.o", "entity.o"]
    if all((OBJ / name).exists() for name in needed):
        return
    rc, log = run(["bash", "scripts/build.sh"], timeout=300)
    if rc != 0:
        print(log)
        raise SystemExit("build failed")


def main():
    ensure_objects()
    tmp = Path(tempfile.mkdtemp(prefix="jopxp-review-fixes-"))
    try:
        src = tmp / "review_helper.cpp"
        exe = tmp / "review_helper.exe"
        data = tmp / "data"
        data.mkdir()
        src.write_text(HELPER_SRC, encoding="utf-8")
        objs = ["db.o", "crypto.o", "json.o", "markdown.o", "util.o", "util_win32.o", "i18n.o",
                "sqlite3.o", "md4c.o", "md4c-html.o", "entity.o"]
        link = [
            "i686-w64-mingw32-g++", "-O2", "-std=gnu++17",
            "-DUNICODE", "-D_UNICODE", "-DWINVER=0x0501", "-D_WIN32_WINNT=0x0501",
            "-Isrc", "-I.", src,
        ] + [OBJ / name for name in objs] + [
            "-o", exe,
            "-lole32", "-luuid", "-lgdi32", "-luser32", "-lcrypt32", "-ladvapi32",
            "-lshell32", "-lshlwapi",
            "-static", "-static-libgcc", "-static-libstdc++",
        ]
        rc, log = run(link, timeout=240)
        if rc != 0:
            print(log)
            raise SystemExit("review helper compile/link failed")
        rc, log = run(["wine", exe, winpath(data)], timeout=240)
        print(log, end="")
        if rc != 0 or "FAIL:" in log or "REVIEW FIXES HELPER PASSED" not in log:
            raise SystemExit("review helper checks failed")
        print("PASS: folder subtree delete moves active notes to Trash and detaches trashed notes")
        print("PASS: FTS update trigger, user_version migration and permanent note/resource cleanup")
        print("PASS: SJCL iteration limits reject bad work factors before PBKDF2")
        print("PASS: parseInt64 clamping, JSON control escaping and finite-number serialization")
        print("PASS: Markdown HTML sanitization strips dangerous tags, handlers and URLs")
        run_native_crypto_unicode(tmp)
        print("PASS: 4-byte wchar_t encryption round-trips emoji and accented characters")
        print("REVIEW FIXES TEST PASSED")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
