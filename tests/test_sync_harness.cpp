// JopXP sync harness. Runs under Wine. Usage:
//   test_sync_harness.exe selftest <tempRoot>
//   test_sync_harness.exe webdav-test <url> <user> <pass>
//   test_sync_harness.exe webdav-push|webdav-pull <profileDir> <url> <user> <pass>
//   test_sync_harness.exe joplin-test <url> <user> <pass>
//   test_sync_harness.exe joplin-push|joplin-pull|joplin-update|joplin-delete <profileDir> <url> <user> <pass>
#include "../src/core/sync.h"
#include "../src/core/util.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

static int g_failures = 0;

static void out(const std::wstring& s) { std::string n = util::narrow(s); std::fwrite(n.data(), 1, n.size(), stdout); std::fputc('\n', stdout); std::fflush(stdout); }

static void check(bool ok, const std::wstring& what) {
    if (ok) out(L"  ok   " + what);
    else { out(L"  FAIL " + what); ++g_failures; }
}

static SyncConfig folderCfg(const std::wstring& dir) { SyncConfig c; c.target = L"folder"; c.folderPath = dir; return c; }
static SyncConfig davCfg(const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    SyncConfig c; c.target = L"webdav"; c.url = url; c.username = user; c.password = pass; return c;
}

static SyncResult doSync(Store& s, const SyncConfig& cfg) {
    SyncCallbacks cb;
    cb.progress = [](const std::wstring& line) { out(L"  ... " + line); };
    SyncResult r = syncWithTarget(s, cfg, cb);
    out(L"  => " + r.summary());
    return r;
}

static int runE2eeSync(const std::wstring& profile, const std::wstring& targetDir, const std::wstring& password, bool enabled, bool seed) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    if (seed && s.stats().notes == 0) {
        s.seedIfEmpty();
        // Add a note with an attachment so resource encryption is covered.
        std::wstring fid = s.folders().empty() ? s.addFolder(L"E2EE notebook") : s.folders()[0].id;
        std::wstring nid = s.createNote(fid, L"E2EE seed note", L"Plain body with unicode caf\u00e9 \u4e2d\u6587.\n\nAttachment below.");
        std::string blob = "secret attachment bytes\nline two\n";
        for (int i = 0; i < 300; ++i) blob += "attachment padding 0123456789abcdef\n";
        std::wstring rid = s.addResourceFromData(nid, L"secret.txt", blob, &err);
        if (!rid.empty()) s.setNoteBody(nid, L"Plain body with unicode caf\u00e9 \u4e2d\u6587.\n\n[attachment](:/" + rid + L")");
    }
    SyncConfig c = folderCfg(targetDir);
    c.e2eeEnabled = enabled;
    c.e2eePassword = password;
    SyncResult r = doSync(s, c);
    Stats st = s.stats();
    out(util::format(L"notes=%d folders=%d tags=%d resources=%d", st.notes, st.folders, st.tags, st.resources));
    if (!r.ok) { out(L"ERROR " + r.error); return 1; }
    return 0;
}

static int runE2eeAdd(const std::wstring& profile, const std::wstring& title, const std::wstring& body, const std::wstring& attachName, const std::wstring& attachData) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    std::wstring fid = s.folders().empty() ? s.addFolder(L"E2EE notebook") : s.folders()[0].id;
    std::wstring bodyW = body;
    if (!attachName.empty()) {
        std::wstring nid = s.createNote(fid, title, bodyW);
        std::wstring rid = s.addResourceFromData(nid, attachName, util::narrow(attachData), &err);
        if (!rid.empty()) s.setNoteBody(nid, bodyW + L"\n\n[file](:/" + rid + L")");
    } else {
        s.createNote(fid, title, bodyW);
    }
    out(L"added");
    return 0;
}

static int runE2eeList(const std::wstring& profile) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    for (const auto& f : s.folders()) out(L"FOLDER " + f.title);
    for (const auto& n : s.allNotes()) {
        out(L"NOTE " + n.title + L" | " + n.body);
        for (const auto& t : s.tagsForNote(n.id)) out(L"TAG " + n.title + L" | " + t.title);
    }
    for (const auto& r : s.resources()) {
        std::string data;
        util::readFile(s.resourcePath(r), data);
        out(L"RESOURCE " + r.title + L" | " + util::widen(data));
    }
    return 0;
}

static int runWebDavPush(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    if (s.stats().notes == 0) s.seedIfEmpty();
    // Make one attachment for WebDAV tests.
    std::wstring nid = s.createNote(s.folders()[0].id, L"WebDAV note", L"Hello from WebDAV. See :/resource");
    std::wstring rerr;
    std::wstring rid = s.addResourceFromData(nid, L"dav.txt", "webdav attachment bytes", &rerr);
    if (!rid.empty()) s.setNoteBody(nid, L"Hello from WebDAV.\n\n[attachment](:/" + rid + L")");
    SyncResult r = doSync(s, davCfg(url, user, pass));
    out(L"webdav push: " + r.summary());
    return r.ok ? 0 : 1;
}

static int runWebDavPull(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    SyncResult r = doSync(s, davCfg(url, user, pass));
    if (!r.ok) return 1;
    Stats st = s.stats();
    out(util::format(L"notes=%d folders=%d tags=%d resources=%d", st.notes, st.folders, st.tags, st.resources));
    return 0;
}

static int runWebDavTest(const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    SyncConfig c = davCfg(url, user, pass);
    std::wstring err;
    bool ok = testWebDav(c, err);
    out((ok ? L"testWebDav ok" : L"testWebDav failed: " + err));
    return ok ? 0 : 1;
}

static SyncConfig serverCfg(const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    SyncConfig c;
    c.target = L"joplinserver";
    c.url = url; c.username = user; c.password = pass; c.allowSelfSigned = true;
    return c;
}

static int runJoplinTest(const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    SyncConfig c = serverCfg(url, user, pass);
    std::wstring err;
    bool ok = testJoplinServer(c, err);
    out((ok ? L"testJoplinServer ok" : L"testJoplinServer failed: " + err));
    return ok ? 0 : 1;
}

static int runJoplinPush(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    if (s.stats().notes == 0) s.seedIfEmpty();
    std::wstring nid = s.createNote(s.folders()[0].id, L"Server note", L"Hello from Joplin Server.");
    std::wstring rid = s.addResourceFromData(nid, L"server.txt", "Joplin Server attachment bytes", &err);
    if (!rid.empty()) s.setNoteBody(nid, L"Hello from Joplin Server.\n\n[attachment](:/" + rid + L")");
    SyncResult r = doSync(s, serverCfg(url, user, pass));
    Stats st = s.stats();
    out(util::format(L"notes=%d folders=%d tags=%d resources=%d", st.notes, st.folders, st.tags, st.resources));
    return r.ok ? 0 : 1;
}

static int runJoplinUpdate(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    std::wstring id;
    for (const auto& n : s.allNotes()) if (n.title == L"Server note") { id = n.id; break; }
    if (id.empty()) { out(L"Server note not found"); return 2; }
    s.updateNoteFields(id, L"Server note", L"Updated body from Joplin Server.");
    s.setFavorite(id, true);
    SyncResult r = doSync(s, serverCfg(url, user, pass));
    return r.ok ? 0 : 1;
}

static int runJoplinDelete(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    std::wstring id;
    for (const auto& n : s.allNotes()) if (n.title == L"Server note") { id = n.id; break; }
    if (id.empty()) { out(L"Server note not found"); return 2; }
    s.deleteNotePermanently(id);
    SyncResult r = doSync(s, serverCfg(url, user, pass));
    return r.ok ? 0 : 1;
}

static int runJoplinPull(const std::wstring& profile, const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    SyncResult r = doSync(s, serverCfg(url, user, pass));
    if (!r.ok) return 1;
    Stats st = s.stats();
    out(util::format(L"notes=%d folders=%d tags=%d resources=%d", st.notes, st.folders, st.tags, st.resources));
    for (const auto& n : s.notes(NoteQuery{ NoteQuery::All, L"" })) out(L"NOTE " + n.title + L" | " + n.body.substr(0, 80));
    for (const auto& res : s.resources()) {
        std::string data;
        util::readFile(s.resourcePath(res), data);
        out(L"RESOURCE " + res.title + L" | " + util::format(L"%d", (int)data.size()));
    }
    return 0;
}

static int selftest(const std::wstring& root) {
    std::wstring profA = util::joinPath(root, L"profileA");
    std::wstring profB = util::joinPath(root, L"profileB");
    std::wstring target = util::joinPath(root, L"syncTarget");
    util::deleteDirRecursive(profA); util::deleteDirRecursive(profB); util::deleteDirRecursive(target);
    util::setLogPath(util::joinPath(root, L"harness.log"));

    Store a, b; std::wstring err;
    out(L"[1] Open profile A and seed");
    check(a.open(profA, &err), L"open A");
    check(a.seedIfEmpty(), L"seed A");
    Stats sa = a.stats();
    out(util::format(L"  A: notes=%d folders=%d tags=%d", sa.notes, sa.folders, sa.tags));

    // Extra data: nested folder, note with attachment, a todo, a trashed note.
    std::wstring parent = a.folders().front().id;
    std::wstring nested = a.addFolder(L"Nested", parent);
    std::wstring nid = a.createNote(nested, L"Attachment note", L"Initial body");
    std::wstring rid = a.addResourceFromData(nid, L"hello.txt", "Hello attachment!", &err);
    a.setNoteBody(nid, L"Initial body with file [hello.txt](:/" + rid + L")");
    std::wstring todo = a.createNote(parent, L"Todo note", L"- [ ] one\n- [x] two");
    a.setTodo(todo, true);
    std::wstring trashed = a.createNote(parent, L"Trashed note", L"in trash");
    a.setNoteTags(trashed, { a.addTag(L"trash-tag") });
    a.deleteNote(trashed);
    std::wstring tagWork = a.addTag(L"sync-tag");
    a.setNoteTags(nid, { tagWork });
    sa = a.stats();

    out(L"[2] First sync A -> empty folder target");
    SyncResult r = doSync(a, folderCfg(target));
    check(r.ok, L"sync A ok");
    check(util::fileExists(util::joinPath(target, L"info.json")), L"info.json exists");
    check(util::dirExists(util::joinPath(target, L".resource")), L".resource exists");
    int mdCount = 0;
    for (const auto& f : util::listDir(target, false)) if (f.size() == 35 && util::endsWith(f, L".md")) ++mdCount;
    out(util::format(L"  target has %d item files", mdCount));
    check(mdCount >= sa.notes + sa.folders + sa.tags + 10, L"target has item files");
    check(r.conflicts == 0, L"first sync reports no conflicts");
    check(mdCount > 0 && (int)r.uploaded == mdCount, L"first sync uploads each item once");
    std::string infoRaw;
    util::readFile(util::joinPath(target, L"info.json"), infoRaw);
    check(infoRaw.find("\"version\":3") != std::string::npos, L"info.json version 3");
    check(util::fileExists(util::joinPath(target, L".resource\\" + rid)), L"resource blob at .resource/<id>");

    out(L"[3] First sync empty B <- target");
    check(b.open(profB, &err), L"open B");
    r = doSync(b, folderCfg(target));
    check(r.ok, L"sync B ok");
    check(r.downloaded >= sa.notes, L"B downloaded notes");
    Stats sb = b.stats();
    out(util::format(L"  B: notes=%d folders=%d tags=%d resources=%d trash=%d", sb.notes, sb.folders, sb.tags, sb.resources, sb.trash));
    check(sb.notes == sa.notes, L"B active note count == A");
    check(sb.folders == sa.folders, L"B folder count == A");
    check(sb.tags == sa.tags, L"B tag count == A");
    check(sb.resources == sa.resources, L"B resource count == A");
    check(sb.trash == sa.trash, L"B trash count == A");
    Note bn = b.note(nid);
    check(bn.title == L"Attachment note", L"B imported note title");
    check(bn.parentId == nested, L"B imported note parent (nested folder)");
    check(bn.body.find(rid) != std::wstring::npos, L"B body references same resource id");
    Resource br = b.resource(rid);
    std::string blobB;
    check(!br.id.empty() && util::readFile(b.resourcePath(br), blobB) && blobB == "Hello attachment!", L"B resource blob bytes match");
    check(b.tagsForNote(nid).size() == 1 && b.tagsForNote(nid)[0].title == L"sync-tag", L"B note tag link restored");
    check(b.note(todo).isTodo && b.note(todo).todoCompleted == 0, L"B todo flag kept");
    check(!b.note(trashed).id.empty() && b.note(trashed).deletedTime > 0, L"B trashed note kept in trash");
    check(!b.folder(nested).id.empty() && b.folder(nested).parentId == parent, L"B nested folder parent kept");

    out(L"[4] Incremental sync: edit in A, pull in B");
    a.setNoteBody(nid, L"Updated body v2 with file [hello.txt](:/" + rid + L")\n\nMore text.");
    a.updateNoteFields(todo, L"Todo note renamed", L"- [x] one\n- [x] two");
    a.setTodoCompleted(todo, true);
    a.setFavorite(todo, true);
    r = doSync(a, folderCfg(target));
    check(r.ok && r.uploaded >= 2, L"A uploaded changes");
    r = doSync(b, folderCfg(target));
    check(r.ok && r.downloaded >= 2, L"B downloaded changes");
    check(b.note(nid).body.find(L"Updated body v2") != std::wstring::npos, L"B got updated body");
    check(b.note(todo).title == L"Todo note renamed" && b.note(todo).isTodo && b.note(todo).todoCompleted > 0 && b.note(todo).favorite, L"B got renamed/completed/favorite todo");
    check(b.resources().size() == a.resources().size(), L"resource count stable after update");

    out(L"[4b] Tricky note text round-trip (blank lines, prop-like lines, Unicode)");
    std::wstring trickyBody = L"First line\n\nSecond paragraph with caf\u00e9 and \u4e2d\u6587.\n\ntype_: 99\nprops: value\n\\path\\to\\file\n\n- item\n\n";
    std::wstring tricky = a.createNote(parent, L"Tricky note", trickyBody);
    a.updateNoteFields(tricky, L"Tricky title", trickyBody);
    r = doSync(a, folderCfg(target)); check(r.ok, L"A syncs tricky note");
    r = doSync(b, folderCfg(target)); check(r.ok, L"B downloads tricky note");
    Note bt = b.note(tricky);
    check(bt.title == L"Tricky title", L"tricky title round-trips");
    check(bt.body == trickyBody, L"tricky body round-trips byte for byte");
    out(util::format(L"  tricky body lengths: A=%d B=%d", (int)trickyBody.size(), (int)bt.body.size()));

    out(L"[5] Conflict: edit same note in A and B, sync A then B");
    std::wstring confNote = a.createNote(parent, L"Conflict base", L"base text");
    r = doSync(a, folderCfg(target)); check(r.ok, L"sync base note to target");
    r = doSync(b, folderCfg(target)); check(r.ok && !b.note(confNote).id.empty(), L"B receives base note");
    a.updateNoteFields(confNote, L"Conflict base", L"edit from A");
    b.updateNoteFields(confNote, L"Conflict base", L"edit from B");
    r = doSync(a, folderCfg(target)); check(r.ok, L"A syncs its edit");
    r = doSync(b, folderCfg(target));
    check(r.ok && r.conflicts >= 1, L"B reports a conflict");
    check(b.note(confNote).body == L"edit from B", L"B keeps its own version on original note");
    std::vector<Note> bConf = b.notes(NoteQuery{ NoteQuery::Conflicts, L"" });
    check(bConf.size() >= 1, L"B has a conflict copy");
    bool foundA = false, foundFolder = false;
    for (const auto& cn : bConf) if (cn.body == L"edit from A" && util::startsWith(cn.title, L"Conflict: ")) foundA = true;
    check(foundA, L"conflict copy contains A's version");
    for (const auto& f : b.folders()) if (f.title == L"Conflicts") foundFolder = true;
    check(foundFolder, L"Conflicts notebook exists in B");
    r = doSync(a, folderCfg(target));
    check(r.ok, L"A pulls B's version and conflict copy");
    check(a.note(confNote).body == L"edit from B", L"A gets B's version on original note");
    std::vector<Note> aConf = a.notes(NoteQuery{ NoteQuery::Conflicts, L"" });
    bool aHasConflict = false;
    for (const auto& cn : aConf) if (cn.body == L"edit from A" && util::startsWith(cn.title, L"Conflict: ")) aHasConflict = true;
    check(aHasConflict, L"A receives the conflict copy");
    r = doSync(b, folderCfg(target));
    check(r.ok && r.conflicts == 0, L"next sync has no new conflict");

    out(L"[6] Delete: trash in B syncs as trash; permanent delete in A removes on B");
    b.deleteNote(nid);
    r = doSync(b, folderCfg(target)); check(r.ok, L"B syncs trashed note state");
    r = doSync(a, folderCfg(target)); check(r.ok, L"A pulls trashed state");
    check(a.note(nid).deletedTime > 0, L"A note moved to trash");
    // Restore in A, sync both so both active again, then permanently delete in A.
    a.restoreNote(nid);
    r = doSync(a, folderCfg(target)); check(r.ok, L"A syncs restore");
    r = doSync(b, folderCfg(target)); check(r.ok && b.note(nid).deletedTime == 0, L"B restored");
    a.deleteNotePermanently(nid);
    r = doSync(a, folderCfg(target)); check(r.ok && r.deletedRemote >= 1, L"A deleted note and attachment on target");
    check(!util::fileExists(util::joinPath(target, L".resource\\" + rid)), L"resource blob removed from target");
    r = doSync(b, folderCfg(target)); check(r.ok && r.deletedLocal >= 1, L"B removed the permanently deleted note locally");
    check(b.note(nid).id.empty(), L"deleted note is gone in B");
    check(b.resource(rid).id.empty(), L"orphan resource record gone in B");

    out(L"[7] Tag delete and rename sync");
    a.renameTag(tagWork, L"sync-tag-renamed");
    a.deleteTag(a.addTag(L"temp-tag"));
    r = doSync(a, folderCfg(target)); check(r.ok, L"A syncs tag changes");
    r = doSync(b, folderCfg(target)); check(r.ok, L"B pulls tag changes");
    bool tagRenamed = false;
    for (const auto& t : b.tags()) if (t.title == L"sync-tag-renamed") tagRenamed = true;
    check(tagRenamed, L"B sees renamed tag");
    r = doSync(b, folderCfg(target));

    out(L"[7b] Notebook rename and delete sync");
    std::wstring book = a.addFolder(L"Temp notebook", parent);
    std::wstring bookNote = a.createNote(book, L"Note in temp notebook", L"will be trashed when the notebook is deleted");
    a.setNoteTags(bookNote, { tagWork });
    r = doSync(a, folderCfg(target)); check(r.ok, L"A syncs new notebook and note");
    r = doSync(b, folderCfg(target)); check(r.ok && b.folder(book).id == book && b.note(bookNote).parentId == book, L"B receives notebook and note");
    check(a.renameFolder(book, L"Renamed notebook"), L"rename notebook in A");
    r = doSync(a, folderCfg(target)); check(r.ok && r.uploaded >= 1, L"A syncs notebook rename");
    r = doSync(b, folderCfg(target)); check(r.ok && b.folder(book).title == L"Renamed notebook", L"B receives notebook rename");
    int trashedCount = 0;
    check(a.deleteFolder(book, &trashedCount), L"delete notebook in A");
    r = doSync(a, folderCfg(target)); check(r.ok && r.deletedRemote >= 1, L"A deletes notebook on target");
    r = doSync(b, folderCfg(target)); check(r.ok, L"B pulls notebook deletion");
    check(b.folder(book).id.empty(), L"B notebook is gone");
    Note bn2 = b.note(bookNote);
    check(!bn2.id.empty() && bn2.deletedTime > 0 && bn2.parentId.empty(), L"B note moved to Trash when its notebook was deleted");
    r = doSync(b, folderCfg(target)); check(r.ok, L"B syncs after notebook deletion");
    r = doSync(a, folderCfg(target)); check(r.ok && a.note(bookNote).deletedTime > 0, L"both sides agree the note is in Trash");

    out(L"[8] Encryption guard");
    {
        std::wstring et = util::joinPath(root, L"encTarget");
        util::deleteDirRecursive(et); util::ensureDir(et);
        util::writeFileText(util::joinPath(et, L"info.json"), L"{\"version\":3,\"e2ee\":{\"value\":true,\"updatedTime\":0},\"activeMasterKeyId\":{\"value\":\"\",\"updatedTime\":0},\"masterKeys\":[]}");
        SyncResult er = doSync(a, folderCfg(et));
        check(!er.ok && er.error.find(L"encryption") != std::wstring::npos, L"E2EE target is refused with a clear error");
        std::wstring fv = util::joinPath(root, L"futureTarget");
        util::deleteDirRecursive(fv); util::ensureDir(fv);
        util::writeFileText(util::joinPath(fv, L"info.json"), L"{\"version\":9,\"e2ee\":{\"value\":false}}");
        SyncResult fr = doSync(a, folderCfg(fv));
        check(!fr.ok && fr.error.find(L"version 9") != std::wstring::npos, L"future sync format is refused");
    }

    out(L"[9] Final consistency A <-> B");
    r = doSync(a, folderCfg(target)); check(r.ok, L"final A sync");
    r = doSync(b, folderCfg(target)); check(r.ok, L"final B sync");
    Stats fa = a.stats(), fb = b.stats();
    out(util::format(L"  A: notes=%d folders=%d tags=%d resources=%d trash=%d conflicts=%d", fa.notes, fa.folders, fa.tags, fa.resources, fa.trash, fa.conflicts));
    out(util::format(L"  B: notes=%d folders=%d tags=%d resources=%d trash=%d conflicts=%d", fb.notes, fb.folders, fb.tags, fb.resources, fb.trash, fb.conflicts));
    check(fa.notes == fb.notes && fa.folders == fb.folders && fa.tags == fb.tags && fa.resources == fb.resources && fa.trash == fb.trash && fa.conflicts == fb.conflicts, L"A and B stats match");

    out(L"[10] Local edit during pull is preserved");
    {
        std::wstring raceTarget = util::joinPath(root, L"raceTarget");
        util::deleteDirRecursive(raceTarget); util::ensureDir(raceTarget);
        Store ra, rb;
        std::wstring rerr;
        check(ra.open(util::joinPath(root, L"raceA"), &rerr), L"open race profile A");
        check(rb.open(util::joinPath(root, L"raceB"), &rerr), L"open race profile B");
        std::wstring rf = ra.addFolder(L"Race notebook");
        std::wstring upd = ra.createNote(rf, L"Race update", L"base update");
        std::wstring del = ra.createNote(rf, L"Race delete", L"base delete");
        r = doSync(ra, folderCfg(raceTarget)); check(r.ok, L"race A initial sync");
        r = doSync(rb, folderCfg(raceTarget)); check(r.ok, L"race B initial sync");
        auto syncWithLocalEdit = [&](const std::wstring& id, const std::wstring& body, const std::wstring& label) {
            bool injected = false;
            SyncCallbacks cb;
            cb.progress = [&](const std::wstring& line) {
                out(L"  ... " + line);
                if (!injected && line == L"Checking for items removed from the sync target...") {
                    injected = true;
                    check(ra.setNoteBody(id, body), L"local edit after buildLocal (" + label + L")");
                }
            };
            SyncResult res = syncWithTarget(ra, folderCfg(raceTarget), cb);
            out(L"  => " + res.summary());
            return res.ok && injected;
        };

        // Remote update: edit the local note after buildLocal() but before pullPhase().
        check(rb.setNoteBody(upd, L"remote update"), L"race B edits note remotely");
        r = doSync(rb, folderCfg(raceTarget)); check(r.ok, L"race B pushes remote update");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(syncWithLocalEdit(upd, L"local edit survives update race", L"remote update"), L"race A syncs after local edit (remote update)");
        check(ra.note(upd).body == L"local edit survives update race", L"local edit survives remote update");

        // Remote deletion: keep a local edit made after buildLocal() but before pullPhase().
        check(rb.deleteNotePermanently(del), L"race B permanently deletes note");
        r = doSync(rb, folderCfg(raceTarget)); check(r.ok, L"race B pushes remote deletion");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(syncWithLocalEdit(del, L"local edit survives delete race", L"remote delete"), L"race A syncs after local edit (remote delete)");
        Note kept = ra.note(del);
        check(!kept.id.empty() && kept.body == L"local edit survives delete race", L"local edit survives remote deletion");
    }

    if (g_failures == 0) out(L"SELFTEST PASSED");
    else out(util::format(L"SELFTEST FAILED: %d failure(s)", g_failures));
    return g_failures == 0 ? 0 : 1;
}

static std::wstring kvArg(int argc, char** argv, int from, const std::wstring& key) {
    std::wstring prefix = key + L"=";
    for (int i = from; i < argc; ++i) {
        std::wstring a = util::widen(argv[i]);
        if (a.size() >= prefix.size() && a.compare(0, prefix.size(), prefix) == 0) return a.substr(prefix.size());
    }
    return L"";
}

static bool kvHas(int argc, char** argv, int from, const std::wstring& key) {
    std::wstring prefix = key + L"=";
    for (int i = from; i < argc; ++i) {
        std::wstring a = util::widen(argv[i]);
        if (a.size() >= prefix.size() && a.compare(0, prefix.size(), prefix) == 0) return true;
    }
    return false;
}

static void applyTargetArgs(SyncConfig& c, int argc, char** argv, int from) {
    auto S = [&](const wchar_t* k, std::wstring& field) { if (kvHas(argc, argv, from, k)) field = kvArg(argc, argv, from, k); };
    S(L"target", c.target);
    S(L"url", c.url); S(L"user", c.username); S(L"pass", c.password); S(L"folder", c.folderPath);
    S(L"bucket", c.s3Bucket); S(L"region", c.s3Region); S(L"endpoint", c.s3Endpoint);
    S(L"access", c.s3AccessKey); S(L"secret", c.s3SecretKey);
    S(L"appkey", c.dropboxAppKey); S(L"appsecret", c.dropboxAppSecret); S(L"refresh", c.dropboxRefreshToken);
    S(L"clientid", c.oneDriveClientId); S(L"clientsecret", c.oneDriveClientSecret); S(L"odrefresh", c.oneDriveRefreshToken);
    S(L"api", c.dropboxApiBase); S(L"content", c.dropboxContentBase); S(L"oauth", c.dropboxOAuthBase);
    S(L"graph", c.oneDriveGraphBase); S(L"auth", c.oneDriveAuthBase); S(L"s3base", c.s3ApiBase);
    if (kvHas(argc, argv, from, L"pathstyle")) c.s3ForcePathStyle = kvArg(argc, argv, from, L"pathstyle") != L"0";
    if (kvHas(argc, argv, from, L"allowself")) c.allowSelfSigned = kvArg(argc, argv, from, L"allowself") != L"0";
    if (kvHas(argc, argv, from, L"e2ee")) c.e2eeEnabled = kvArg(argc, argv, from, L"e2ee") != L"0";
    S(L"e2epass", c.e2eePassword);
}

static int runTargetSync(const std::wstring& profile, int argc, char** argv) {
    Store s; std::wstring err;
    if (!s.open(profile, &err)) { out(L"open failed: " + err); return 2; }
    SyncConfig c;
    applyTargetArgs(c, argc, argv, 3);
    bool seed = kvArg(argc, argv, 3, L"seed") != L"0";
    if (seed && s.stats().notes == 0) s.seedIfEmpty();
    SyncResult r = doSync(s, c);
    Stats st = s.stats();
    out(util::format(L"notes=%d folders=%d tags=%d resources=%d trash=%d conflicts=%d", st.notes, st.folders, st.tags, st.resources, st.trash, st.conflicts));
    if (!r.ok) { out(L"ERROR " + r.error); return 1; }
    return 0;
}

static int runTargetTest(int argc, char** argv) {
    SyncConfig c;
    applyTargetArgs(c, argc, argv, 2);
    std::wstring t = util::lower(util::trim(c.target));
    std::wstring err;
    bool ok = false;
    if (t == L"s3" || t == L"amazon_s3") ok = testS3(c, err);
    else if (t == L"dropbox") ok = testDropbox(c, err);
    else if (t == L"onedrive") ok = testOneDrive(c, err);
    else if (t == L"webdav") ok = testWebDav(c, err);
    else if (t == L"joplinserver") ok = testJoplinServer(c, err);
    else { out(L"unknown target"); return 2; }
    if (ok) { out(L"test ok"); return 0; }
    out(L"test failed: " + err);
    return 1;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: see file header\n"); return 2; }
    if (std::string(argv[1]) == "target-sync" && argc >= 4) return runTargetSync(util::widen(argv[2]), argc, argv);
    if (std::string(argv[1]) == "target-test" && argc >= 3) return runTargetTest(argc, argv);
    std::wstring cmd = util::widen(argv[1]);
    std::wstring p2 = util::widen(argv[2]);
    if (cmd == L"selftest") return selftest(p2);
    if (cmd == L"folder-sync" && argc >= 4) {
        Store s; std::wstring err;
        if (!s.open(p2, &err)) { out(L"open failed: " + err); return 2; }
        SyncResult r = doSync(s, folderCfg(util::widen(argv[3])));
        Stats st = s.stats();
        out(util::format(L"notes=%d folders=%d tags=%d resources=%d trash=%d", st.notes, st.folders, st.tags, st.resources, st.trash));
        if (!r.ok) return 1;
        for (const auto& n : s.notes(NoteQuery{ NoteQuery::All, L"" })) out(L"NOTE " + n.title + L" | " + util::widen(util::narrow(n.body.substr(0, 60))));
        return 0;
    }
    if (cmd == L"e2ee-sync" && argc >= 6) return runE2eeSync(p2, util::widen(argv[3]), util::widen(argv[4]), atoi(argv[5]) != 0, argc >= 7 && atoi(argv[6]) != 0);
    if (cmd == L"e2ee-add" && argc >= 5) return runE2eeAdd(p2, util::widen(argv[3]), util::widen(argv[4]), argc >= 6 ? util::widen(argv[5]) : L"", argc >= 7 ? util::widen(argv[6]) : L"");
    if (cmd == L"e2ee-list" && argc >= 3) return runE2eeList(p2);
    if (cmd == L"webdav-test" && argc >= 5) return runWebDavTest(p2, util::widen(argv[3]), util::widen(argv[4]));
    if ((cmd == L"webdav-push" || cmd == L"webdav-pull") && argc >= 6) {
        std::wstring url = util::widen(argv[3]), user = util::widen(argv[4]), pass = util::widen(argv[5]);
        if (cmd == L"webdav-push") return runWebDavPush(p2, url, user, pass);
        return runWebDavPull(p2, url, user, pass);
    }
    if (cmd == L"joplin-test" && argc >= 5) return runJoplinTest(p2, util::widen(argv[3]), util::widen(argv[4]));
    if ((cmd == L"joplin-push" || cmd == L"joplin-pull" || cmd == L"joplin-update" || cmd == L"joplin-delete") && argc >= 6) {
        std::wstring url = util::widen(argv[3]), user = util::widen(argv[4]), pass = util::widen(argv[5]);
        if (cmd == L"joplin-push") return runJoplinPush(p2, url, user, pass);
        if (cmd == L"joplin-update") return runJoplinUpdate(p2, url, user, pass);
        if (cmd == L"joplin-delete") return runJoplinDelete(p2, url, user, pass);
        return runJoplinPull(p2, url, user, pass);
    }
    std::printf("bad arguments\n");
    return 2;
}
