// Store tests for full-text search, paging, backups and large attachments.
#include "core/db.h"
#include "core/util.h"
#include "../third_party/sqlite/sqlite3.h"
#include <algorithm>
#include <cstdio>
#include <map>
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

struct ProfileDump {
    std::map<std::wstring, std::wstring> folders, tags, notes;
    std::map<std::wstring, std::string> resources;
};

static ProfileDump dumpProfile(Store& s) {
    ProfileDump d;
    for (const auto& f : s.folders()) {
        d.folders[f.id] = util::format(L"%s|%s|%lld|%lld|%lld|%lld",
            f.title.c_str(), f.parentId.c_str(), (long long)f.created, (long long)f.updated,
            (long long)f.userCreated, (long long)f.userUpdated);
    }
    for (const auto& t : s.tags()) {
        d.tags[t.id] = util::format(L"%s|%lld|%lld|%lld|%lld",
            t.title.c_str(), (long long)t.created, (long long)t.updated,
            (long long)t.userCreated, (long long)t.userUpdated);
    }
    for (const auto& n : s.allNotes()) {
        std::vector<std::wstring> tagIds;
        for (const auto& t : s.tagsForNote(n.id)) tagIds.push_back(t.id);
        std::sort(tagIds.begin(), tagIds.end());
        std::wstring joined;
        for (const auto& id : tagIds) joined += (joined.empty() ? L"" : L",") + id;
        d.notes[n.id] = util::format(L"%s|%s|%s|%s|%d|%d|%d|%lld|%lld|%lld|%lld|%lld|%d|%s",
            n.parentId.c_str(), n.title.c_str(), n.body.c_str(), joined.c_str(),
            n.favorite ? 1 : 0, n.isTodo ? 1 : 0, n.isConflict ? 1 : 0,
            (long long)n.created, (long long)n.updated, (long long)n.deletedTime,
            (long long)n.todoDue, (long long)n.todoCompleted, n.markupLanguage, n.source.c_str());
    }
    for (const auto& r : s.resources()) {
        std::string bytes;
        util::readFile(s.resourcePath(r), bytes);
        std::wstring meta = util::format(L"%s|%s|%s|%s|%lld|%lld|%lld|%lld|%lld|%lld|%lld",
            r.title.c_str(), r.mime.c_str(), r.filename.c_str(), r.fileExtension.c_str(),
            (long long)r.size, (long long)r.created, (long long)r.updated,
            (long long)r.userCreated, (long long)r.userUpdated, (long long)r.blobUpdated, (long long)bytes.size());
        d.resources[r.id] = util::narrow(meta) + "|" + bytes;
    }
    return d;
}

static int countBackups(Store& s, const std::wstring& prefix) {
    int n = 0;
    for (const auto& b : s.listBackups()) if (util::startsWith(b.name, prefix)) ++n;
    return n;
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

    // Full-profile backup: back up, wipe notes/notebooks/tags/attachments, then restore.
    {
        std::wstring fullDir = util::joinPath(dir, L"full-profile");
        Store full;
        check(full.open(fullDir, &err), "open full-profile store");
        std::wstring work = full.addFolder(L"Work");
        std::wstring personal = full.addFolder(L"Personal", work);
        std::wstring tag1 = full.addTag(L"urgent");
        std::wstring tag2 = full.addTag(L"home");
        check(!work.empty() && !personal.empty() && !tag1.empty() && !tag2.empty(), "seed full-profile notebooks and tags");
        std::wstring note1 = full.createNote(work, L"Plan", L"Plan body.");
        std::wstring note2 = full.createNote(personal, L"List", L"List body.");
        check(!note1.empty() && !note2.empty(), "seed full-profile notes");
        full.setNoteTags(note1, { tag1, tag2 });
        full.setNoteTags(note2, { tag2 });
        std::string photo;
        photo.push_back('P');
        photo.push_back('\0');
        photo += "binary-photo-payload";
        std::string doc = "attachment-two-payload";
        std::wstring r1 = full.addResourceFromData(note1, L"photo.png", photo, &err);
        std::wstring r2 = full.addResourceFromData(note2, L"doc.txt", doc, &err);
        check(!r1.empty() && !r2.empty(), "seed full-profile attachments");
        check(full.updateNoteFields(note1, L"Plan", L"Plan body with :/" + r1), "link first attachment");
        check(full.updateNoteFields(note2, L"List", L"List body with :/" + r2), "link second attachment");
        ProfileDump before = dumpProfile(full);
        check(before.folders.size() == 2 && before.tags.size() == 2 && before.notes.size() == 2 && before.resources.size() == 2,
              "full profile has all content before backup");

        check(full.backupNow(L"jopxp-backup-", 3, &err), "back up full profile");
        std::wstring fullBackup;
        for (const auto& b : full.listBackups()) {
            if (util::startsWith(b.name, L"jopxp-backup-")) { fullBackup = b.path; break; }
        }
        check(!fullBackup.empty() && util::dirExists(fullBackup + L".resources"), "full backup includes attachment folder");

        const char* wipeSql =
            "DELETE FROM note_tags;"
            "DELETE FROM note_resources;"
            "DELETE FROM note_order;"
            "DELETE FROM resource_ocr;"
            "DELETE FROM resources;"
            "DELETE FROM revisions;"
            "DELETE FROM notes;"
            "DELETE FROM tags;"
            "DELETE FROM folders;";
        check(sqlite3_exec(full.handle(), wipeSql, nullptr, nullptr, nullptr) == SQLITE_OK, "wipe profile database");
        check(util::deleteDirRecursive(full.resourceDir()) && util::ensureDir(full.resourceDir()), "wipe profile attachments");
        util::writeFile(util::joinPath(full.resourceDir(), L"stale.bin"), "stale");
        Stats empty = full.stats();
        check(empty.notes == 0 && empty.folders == 0 && empty.tags == 0 && empty.resources == 0, "profile is empty after wipe");

        check(full.restoreBackup(fullBackup, &err), "restore full profile");
        ProfileDump after = dumpProfile(full);
        check(after.folders == before.folders, "restored notebooks match backup exactly");
        check(after.tags == before.tags, "restored tags match backup exactly");
        check(after.notes == before.notes, "restored notes and tag links match backup exactly");
        check(after.resources == before.resources, "restored attachment records and bytes match backup exactly");
        check(!util::fileExists(util::joinPath(full.resourceDir(), L"stale.bin")), "restore removes attachments that are not in the backup");
        full.close();
    }

    // Update backup: save once before the first sync after an app version change, keeping the last few.
    {
        std::wstring updateDir = util::joinPath(dir, L"update-profile");
        Store up;
        check(up.open(updateDir, &err), "open update-profile store");
        check(!up.checkAppVersion(L"1.0"), "fresh profile records version without scheduling a backup");
        check(up.backupBeforeSyncIfPending(3, &err), "sync on fresh profile needs no update backup");
        check(countBackups(up, L"jopxp-pre-sync-") == 0, "fresh profile has no update backup");
        std::wstring uf = up.addFolder(L"Update Notes");
        std::wstring un = up.createNote(uf, L"Before Update", L"Data before update");
        std::wstring ut = up.addTag(L"keep");
        up.setNoteTags(un, { ut });
        std::wstring ur = up.addResourceFromData(un, L"before-update.txt", "update payload", &err);
        check(!ur.empty(), "seed update-profile content and attachment");
        up.close();
        check(up.open(updateDir, &err), "reopen update-profile store");
        check(!up.checkAppVersion(L"1.0"), "same app version does not schedule an update backup");
        up.close();
        check(up.open(updateDir, &err), "reopen update-profile store for update");
        check(up.checkAppVersion(L"2.0"), "existing profile schedules a backup after an app update");
        check(up.syncUpdateBackupPending(), "update backup is pending before sync");
        up.close();
        check(up.open(updateDir, &err), "restart before first sync");
        check(up.checkAppVersion(L"2.0") && up.syncUpdateBackupPending(), "pending update backup survives a restart");
        check(up.backupBeforeSyncIfPending(3, &err), "create backup before first sync after update");
        check(!up.syncUpdateBackupPending(), "pending update backup is cleared after saving");
        check(countBackups(up, L"jopxp-pre-sync-") == 1, "first sync after update creates one dated backup");
        std::wstring prePath;
        for (const auto& b : up.listBackups()) if (util::startsWith(b.name, L"jopxp-pre-sync-")) { prePath = b.path; break; }
        check(!prePath.empty() && util::dirExists(prePath + L".resources"), "update backup includes attachments");
        std::wstring resName = util::baseName(up.resourcePath(ur));
        check(!resName.empty() && util::fileExists(util::joinPath(prePath + L".resources", resName)), "update backup attachment bytes are stored");
        check(up.backupBeforeSyncIfPending(3, &err), "later sync without update needs no new backup");
        check(countBackups(up, L"jopxp-pre-sync-") == 1, "only the first sync after update creates a backup");
        for (int v = 3; v <= 6; ++v) {
            std::wstring version = util::format(L"%d.0", v);
            check(up.checkAppVersion(version), "next app update schedules a backup");
            check(up.backupBeforeSyncIfPending(3, &err), "create next update backup");
        }
        check(countBackups(up, L"jopxp-pre-sync-") == 3, "update backups keep only the last three");
        up.close();

        std::wstring legacyDir = util::joinPath(dir, L"legacy-profile");
        Store legacy;
        check(legacy.open(legacyDir, &err), "open legacy-profile store");
        legacy.createNote(L"", L"Old note", L"Created before version tracking");
        check(legacy.checkAppVersion(L"1.0"), "profile without a saved version schedules an update backup");
        legacy.close();
    }

    s.close();
    if (failures) { std::printf("FAILED: %d checks\n", failures); return 1; }
    std::printf("test_store_win: all checks passed\n");
    return 0;
}
