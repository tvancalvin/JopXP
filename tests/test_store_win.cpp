// Store tests for full-text search, paging, backups and large attachments.
#include "core/db.h"
#include "core/util.h"
#include "../third_party/sqlite/sqlite3.h"
#include <cstdio>
#include <set>
#include <string>
#include <vector>

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

static bool hasTitle(const std::vector<Note>& notes, const std::wstring& title) {
    for (const Note& n : notes) if (n.title == title) return true;
    return false;
}

static std::vector<Note> search(Store& s, const std::wstring& q) {
    NoteQuery nq;
    nq.scope = NoteQuery::Search;
    nq.arg = q;
    return s.notes(nq, 100, 0);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { std::printf("usage: test_store_win <data-dir>\n"); return 2; }
    std::wstring dir = argv[1];
    util::setLogPath(util::joinPath(dir, L"test.log"));
    std::wstring err;
    Store s;
    if (!s.open(dir, &err)) { std::printf("open failed: %ls\n", err.c_str()); return 1; }
    s.setSetting(L"backup.auto", L"0");

    std::wstring bulk = s.addFolder(L"Bulk");
    check(!bulk.empty(), "create bulk notebook");
    sqlite3_exec(s.handle(), "BEGIN;", nullptr, nullptr, nullptr);
    for (int i = 0; i < 2000; ++i) {
        std::wstring title = util::format(L"Bulk note %04d", i);
        std::wstring body = util::format(L"Bulk body number %d with ordinary words.", i);
        if (i % 50 == 0) body += L" needle marker";
        std::wstring id = s.createNote(bulk, title, body);
        if (id.empty()) { check(false, "create bulk note"); break; }
    }
    sqlite3_exec(s.handle(), "COMMIT;", nullptr, nullptr, nullptr);

    std::wstring special = s.createNote(bulk, L"Quarterly Tiger Report", L"Market analysis for tigers and quarterly planning.");
    check(!special.empty(), "create special note");
    std::wstring tag = s.addTag(L"work");
    check(!tag.empty(), "create work tag");
    s.setNoteTags(special, { tag });

    // Full-text search: word, prefix, phrase, fields, tags and negation.
    check(hasTitle(search(s, L"tiger"), L"Quarterly Tiger Report"), "search word");
    check(hasTitle(search(s, L"tig"), L"Quarterly Tiger Report"), "search prefix");
    check(hasTitle(search(s, L"\"Quarterly Tiger\""), L"Quarterly Tiger Report"), "search phrase");
    check(hasTitle(search(s, L"title:tiger"), L"Quarterly Tiger Report"), "search title field");
    check(hasTitle(search(s, L"body:analysis"), L"Quarterly Tiger Report"), "search body field");
    check(hasTitle(search(s, L"tag:work"), L"Quarterly Tiger Report"), "search tag");
    auto noNeedle = search(s, L"-needle");
    check(!noNeedle.empty() && hasTitle(noNeedle, L"Quarterly Tiger Report"), "search negation");
    check(!hasTitle(noNeedle, L"Bulk note 0000"), "negation excludes matching note");

    // Update and delete must update the index.
    check(s.updateNoteFields(special, L"Updated Avocado Notes", L"Fresh avocado content."), "update special note");
    check(!hasTitle(search(s, L"tiger"), L"Updated Avocado Notes"), "old text removed from index");
    check(hasTitle(search(s, L"avocado"), L"Updated Avocado Notes"), "new text added to index");

    // Large attachment test (2 MB resource file) linked from the note body.
    std::string big(2 * 1024 * 1024, 'x');
    std::wstring rid = s.addResourceFromData(special, L"big.bin", big, &err);
    check(!rid.empty(), "add large resource");
    check(s.updateNoteFields(special, L"Updated Avocado Notes", L"Fresh avocado content. :/" + rid), "link large resource");
    check(!s.resourcesForNote(special).empty(), "resource linked to note");
    std::wstring zebra = s.createNote(bulk, L"Zebra Unique Note", L"Only one zebra here.");
    check(hasTitle(search(s, L"zebra"), L"Zebra Unique Note"), "search before delete");
    check(s.deleteNotePermanently(zebra), "delete zebra note");
    check(!hasTitle(search(s, L"zebra"), L"Zebra Unique Note"), "deleted note removed from index");

    // Paging through more than 2000 notes.
    NoteQuery all;
    all.scope = NoteQuery::All;
    all.sort = L"updated";
    all.desc = true;
    int total = s.countNotes(all);
    check(total == 2001, "total note count with paging");
    std::set<std::wstring> ids;
    int pages = 0;
    for (int offset = 0;; offset += 100) {
        auto page = s.notes(all, 100, offset);
        if (page.empty()) break;
        ++pages;
        check(page.size() <= 100, "page size limit");
        for (const Note& n : page) ids.insert(n.id);
        if (page.size() < 100) break;
    }
    check((int)ids.size() == total, "all pages cover every note exactly once");
    check(pages == 21, "expected 21 pages for 2001 notes");

    // Backup and restore.
    check(s.backupNow(L"jopxp-backup-", 3, &err), "create backup");
    auto backups = s.listBackups();
    check(!backups.empty(), "backup appears in list");
    std::wstring backupPath = backups.empty() ? L"" : backups.front().path;
    check(!backupPath.empty() && util::fileExists(backupPath), "backup file exists");
    std::wstring after = s.createNote(bulk, L"After Backup Note", L"Created after the backup.");
    check(!after.empty(), "create post-backup note");
    check(hasTitle(search(s, L"after backup"), L"After Backup Note"), "post-backup note is searchable");
    check(s.restoreBackup(backupPath, &err), "restore backup");
    check(!hasTitle(search(s, L"after backup"), L"After Backup Note"), "post-backup note removed by restore");
    check(hasTitle(search(s, L"avocado"), L"Updated Avocado Notes"), "restored index and notes work");
    check(!s.resourcesForNote(special).empty(), "restored attachment link works");
    bool foundPre = false;
    for (const auto& b : s.listBackups()) if (util::startsWith(b.name, L"jopxp-pre-restore-")) foundPre = true;
    check(foundPre, "pre-restore backup created");

    // Retention keeps only the requested number of regular backups.
    for (int i = 0; i < 4; ++i) check(s.backupNow(L"jopxp-backup-", 3, &err), "create retention backup");
    int regular = 0;
    for (const auto& b : s.listBackups()) if (util::startsWith(b.name, L"jopxp-backup-")) ++regular;
    check(regular == 3, "backup retention count");

    s.close();
    if (failures) { std::printf("FAILED: %d checks\n", failures); return 1; }
    std::printf("test_store_win: all checks passed\n");
    return 0;
}
