// Test harness for src/interop.cpp. Runs with Wine.
#include "../src/core/db.h"
#include "../src/core/sync.h"
#include <cstdio>
#include <string>
#include <vector>

static std::string b64(const std::string& s) { return util::base64Encode(s); }
static void out(const std::wstring& s) { std::string n = util::narrow(s); fwrite(n.data(), 1, n.size(), stdout); }

// Linux test runners pass /tmp/... paths. Map them to Wine's Z: drive.
static std::wstring pathArg(const char* a) {
    std::wstring p = util::widen(a);
    if (!p.empty() && p[0] == L'/') {
        p = L"Z:" + p;
        for (auto& c : p) if (c == L'/') c = L'\\';
    }
    return p;
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: interop_harness <cmd> <dataDir> ...\n"); return 2; }
    std::wstring cmd = util::widen(argv[1]);
    std::wstring dataDir = pathArg(argv[2]);
    Store store;
    std::wstring err;
    if (!store.open(dataDir, &err)) { out(L"OPEN FAILED: " + err + L"\n"); return 1; }

    if (cmd == L"seed") {
        store.seedIfEmpty();
        if (argc >= 4 && std::wstring(util::widen(argv[3])) == L"withres") {
            // Attach a text resource to the Welcome note and reference it in the body.
            auto notes = store.notes(NoteQuery{ NoteQuery::All, L"", L"updated", true });
            if (!notes.empty()) {
                std::wstring nid;
                for (const auto& n : notes) if (n.title == L"Welcome to JopXP") { nid = n.id; break; }
                if (!nid.empty()) {
                    Note n = store.note(nid);
                    std::string bytes = "JopXP attachment round trip test\nline two\n";
                    std::wstring rid = store.addResourceFromData(L"", L"sample.txt", bytes, &err);
                    n.body += L"\n\n[Sample attachment](:/" + rid + L")\n\n![Fake picture](:/" + util::uuid32() + L")\n";
                    store.updateNote(n, true);
                }
            }
        }
        Stats st = store.stats();
        printf("SEEDED notes=%d folders=%d tags=%d resources=%d\n", st.notes, st.folders, st.tags, st.resources);
        return 0;
    }
    if (cmd == L"stats") {
        Stats st = store.stats();
        printf("STATS notes=%d folders=%d tags=%d resources=%d trash=%d favorites=%d conflicts=%d todos=%d\n",
               st.notes, st.folders, st.tags, st.resources, st.trash, st.favorites, st.conflicts, st.todos);
        return 0;
    }
    if (cmd == L"dump") {
        for (const auto& f : store.folders()) out(L"FOLDER|" + f.title + L"\n");
        for (const auto& t : store.tags()) out(L"TAG|" + t.title + L"\n");
        auto fmap = store.folders();
        for (const auto& n : store.allNotes()) {
            std::wstring fname;
            for (const auto& f : fmap) if (f.id == n.parentId) fname = f.title;
            std::wstring tg;
            for (const auto& t : store.tagsForNote(n.id)) tg += (tg.empty() ? L"" : L",") + t.title;
            out(L"NOTE|" + n.title + L"|" + fname + L"|" + util::widen(b64(util::narrow(n.body))) + L"|" + tg + L"|" +
                (n.favorite ? L"1" : L"0") + L"|" + (n.isTodo ? L"1" : L"0") + L"|" + (n.deletedTime > 0 ? L"1" : L"0") + L"\n");
        }
        for (const auto& r : store.resources()) {
            std::string data;
            util::readFile(store.resourcePath(r), data);
            out(L"RESOURCE|" + r.title + L"|" + r.fileExtension + L"|" + util::widen(b64(data)) + L"\n");
        }
        return 0;
    }
    if (cmd == L"add-resource") {
        if (argc < 6) { printf("add-resource needs noteTitle fileName content\n"); return 2; }
        std::wstring title = util::widen(argv[3]);
        std::wstring fileName = util::widen(argv[4]);
        std::string content = argv[5];
        std::wstring nid;
        for (const auto& n : store.allNotes()) if (n.title == title) { nid = n.id; break; }
        if (nid.empty()) { printf("note not found\n"); return 1; }
        std::wstring rid = store.addResourceFromData(L"", fileName, content, &err);
        if (rid.empty()) { out(L"ADD RESOURCE FAILED: " + err + L"\n"); return 1; }
        Note n = store.note(nid);
        n.body += L"\n\n[Attached file](:/" + rid + L")\n";
        store.updateNote(n, true);
        out(L"RESOURCEID=" + rid + L"\n");
        return 0;
    }
    if (cmd == L"jex-export") {
        ExportResult r = exportJex(store, pathArg(argv[3]));
        out(L"EXPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" resources=" + std::to_wstring(r.resources) + L" error=" + r.error + L"\n");
        return r.ok ? 0 : 1;
    }
    if (cmd == L"jex-import") {
        ImportResult r = importJex(store, pathArg(argv[3]));
        out(L"IMPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" tags=" + std::to_wstring(r.tags) + L" resources=" + std::to_wstring(r.resources) + L" skipped=" + std::to_wstring(r.skipped) + L" warnings=" + std::to_wstring(r.warnings.size()) + L" error=" + r.error + L"\n");
        for (size_t i = 0; i < r.warnings.size() && i < 8; ++i) out(L"WARN|" + r.warnings[i] + L"\n");
        return r.ok ? 0 : 1;
    }
    if (cmd == L"raw-import") {
        ImportResult r = importRawDir(store, pathArg(argv[3]));
        out(L"IMPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" tags=" + std::to_wstring(r.tags) + L" resources=" + std::to_wstring(r.resources) + L" skipped=" + std::to_wstring(r.skipped) + L" warnings=" + std::to_wstring(r.warnings.size()) + L" error=" + r.error + L"\n");
        return r.ok ? 0 : 1;
    }
    if (cmd == L"md-export") {
        ExportResult r = exportMarkdownDir(store, pathArg(argv[3]));
        out(L"EXPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" resources=" + std::to_wstring(r.resources) + L" error=" + r.error + L"\n");
        return r.ok ? 0 : 1;
    }
    if (cmd == L"md-import") {
        ImportResult r = importMarkdownDir(store, pathArg(argv[3]), argc > 4 ? util::widen(argv[4]) : L"Imported");
        out(L"IMPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" tags=" + std::to_wstring(r.tags) + L" resources=" + std::to_wstring(r.resources) + L" skipped=" + std::to_wstring(r.skipped) + L" warnings=" + std::to_wstring(r.warnings.size()) + L" error=" + r.error + L"\n");
        for (size_t i = 0; i < r.warnings.size() && i < 8; ++i) out(L"WARN|" + r.warnings[i] + L"\n");
        return r.ok ? 0 : 1;
    }
    if (cmd == L"html-export") {
        ExportResult r = exportHtmlDir(store, pathArg(argv[3]));
        out(L"EXPORT ok=" + std::wstring(r.ok ? L"1" : L"0") + L" notes=" + std::to_wstring(r.notes) + L" folders=" + std::to_wstring(r.folders) + L" resources=" + std::to_wstring(r.resources) + L" error=" + r.error + L"\n");
        return r.ok ? 0 : 1;
    }
    out(L"Unknown command\n");
    return 2;
}
