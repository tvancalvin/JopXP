// JopXP - SQLite note store
#include "db.h"
#include "../../third_party/sqlite/sqlite3.h"
#include <algorithm>
#include <map>
#include <set>

namespace {

class Stmt {
public:
    Stmt(sqlite3* db, const std::string& sql) {
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st_, nullptr) != SQLITE_OK) st_ = nullptr;
    }
    ~Stmt() { if (st_) sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    bool ok() const { return st_ != nullptr; }
    sqlite3_stmt* get() const { return st_; }
    void bindText(int i, const std::wstring& s) {
        // Bind UTF-8 so it works with 2-byte and 4-byte wchar_t.
        std::string u = util::narrow(s);
        sqlite3_bind_text(st_, i, u.c_str(), (int)u.size(), SQLITE_TRANSIENT);
    }
    void bindInt(int i, int64_t v) { sqlite3_bind_int64(st_, i, v); }
    void bindNull(int i) { sqlite3_bind_null(st_, i); }
    void reset() { sqlite3_reset(st_); sqlite3_clear_bindings(st_); }
    int step() { return sqlite3_step(st_); }
    bool row() { return step() == SQLITE_ROW; }
    bool done() { return step() == SQLITE_DONE; }
    std::wstring text(int c) const {
        const char* p = (const char*)sqlite3_column_text(st_, c);
        int n = sqlite3_column_bytes(st_, c);
        return p && n > 0 ? util::widen(std::string(p, (size_t)n)) : std::wstring();
    }
    int64_t i64(int c) const { return sqlite3_column_int64(st_, c); }
    int integer(int c) const { return sqlite3_column_int(st_, c); }
    bool isNull(int c) const { return sqlite3_column_type(st_, c) == SQLITE_NULL; }
private:
    sqlite3_stmt* st_ = nullptr;
};

Folder folderFromRow(Stmt& s) {
    Folder f;
    f.id = s.text(0); f.title = s.text(1); f.parentId = s.text(2);
    f.created = s.i64(3); f.updated = s.i64(4); f.userCreated = s.i64(5); f.userUpdated = s.i64(6);
    return f;
}
const char* kFolderCols = "id,title,parent_id,created_time,updated_time,user_created_time,user_updated_time";

Tag tagFromRow(Stmt& s) {
    Tag t;
    t.id = s.text(0); t.title = s.text(1);
    t.created = s.i64(2); t.updated = s.i64(3); t.userCreated = s.i64(4); t.userUpdated = s.i64(5);
    return t;
}
const char* kTagCols = "id,title,created_time,updated_time,user_created_time,user_updated_time";

Note noteFromRow(Stmt& s) {
    Note n;
    n.id = s.text(0); n.parentId = s.text(1); n.title = s.text(2); n.body = s.text(3);
    n.created = s.i64(4); n.updated = s.i64(5); n.userCreated = s.i64(6); n.userUpdated = s.i64(7);
    n.isConflict = s.integer(8) != 0; n.isTodo = s.integer(9) != 0;
    n.todoDue = s.i64(10); n.todoCompleted = s.i64(11);
    n.markupLanguage = s.integer(12); n.deletedTime = s.i64(13); n.favorite = s.integer(14) != 0;
    n.source = s.text(15); n.sourceApplication = s.text(16);
    return n;
}
const char* kNoteCols = "id,parent_id,title,body,created_time,updated_time,user_created_time,user_updated_time,"
                         "is_conflict,is_todo,todo_due,todo_completed,markup_language,deleted_time,favorite,source,source_application";

Resource resourceFromRow(Stmt& s) {
    Resource r;
    r.id = s.text(0); r.title = s.text(1); r.mime = s.text(2); r.filename = s.text(3); r.fileExtension = s.text(4);
    r.size = s.i64(5); r.created = s.i64(6); r.updated = s.i64(7); r.userCreated = s.i64(8); r.userUpdated = s.i64(9);
    r.blobUpdated = s.i64(10);
    return r;
}
const char* kResourceCols = "id,title,mime,filename,file_extension,size,created_time,updated_time,user_created_time,user_updated_time,blob_updated_time";

Revision revisionFromRow(Stmt& s) {
    Revision r;
    r.id = s.text(0); r.noteId = s.text(1); r.parentId = s.text(2); r.title = s.text(3); r.body = s.text(4);
    r.created = s.i64(5); r.updated = s.i64(6);
    return r;
}
const char* kRevisionCols = "id,note_id,parent_id,title,body,created_time,updated_time";

std::wstring likePattern(const std::wstring& term) {
    std::wstring out = L"%";
    for (wchar_t c : term) {
        if (c == L'%' || c == L'_' || c == L'\\') out += L'\\';
        out += c;
    }
    out += L"%";
    return out;
}

bool canUseFts(const std::wstring& token) {
    bool hasAlnum = false;
    for (wchar_t c : token) {
        if (c > 127 || c == L'"' || c == L'*' || c < 32) return false;
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) hasAlnum = true;
    }
    return hasAlnum;
}

std::wstring ftsPrefix(const std::wstring& token) {
    return L"\"" + token + L"\"*";
}

std::vector<std::wstring> searchTokens(const std::wstring& q) {
    std::vector<std::wstring> tokens;
    std::wstring cur;
    bool inQuote = false;
    for (wchar_t c : q) {
        if (c == L'"') { inQuote = !inQuote; continue; }
        if (!inQuote && (c == L' ' || c == L'\t')) {
            if (!cur.empty()) { tokens.push_back(cur); cur.clear(); }
        } else cur += c;
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}

// Parse YYYY-MM-DD or YYYY-MM into a UTC millisecond range [start, end).
bool parseDateRange(const std::wstring& value, bool allowMonth, int64_t& startMs, int64_t& endMs) {
    auto digits = [&](size_t a, size_t n, int& out) -> bool {
        if (a + n > value.size()) return false;
        int v = 0;
        for (size_t i = 0; i < n; ++i) {
            wchar_t c = value[a + i];
            if (c < L'0' || c > L'9') return false;
            v = v * 10 + (int)(c - L'0');
        }
        out = v;
        return true;
    };
    auto daysFromCivil = [](int y, int m, int d) -> int64_t {
        y -= m <= 2 ? 1 : 0;
        int era = (y >= 0 ? y : y - 399) / 400;
        int yoe = y - era * 400;
        int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return (int64_t)era * 146097 + (int64_t)doe - 719468;
    };
    int year = 0, month = 0, day = 0;
    if (value.size() == 7 && allowMonth) {
        if (value[4] != L'-' || !digits(0, 4, year) || !digits(5, 2, month)) return false;
        if (year < 1900 || year > 9999 || month < 1 || month > 12) return false;
        int ny = year + (month == 12 ? 1 : 0);
        int nm = month == 12 ? 1 : month + 1;
        startMs = daysFromCivil(year, month, 1) * 86400000LL;
        endMs = daysFromCivil(ny, nm, 1) * 86400000LL;
        return true;
    }
    if (value.size() != 10 || value[4] != L'-' || value[7] != L'-') return false;
    if (!digits(0, 4, year) || !digits(5, 2, month) || !digits(8, 2, day)) return false;
    if (year < 1900 || year > 9999 || month < 1 || month > 12 || day < 1) return false;
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    int maxDay = mdays[month - 1] + ((month == 2 && leap) ? 1 : 0);
    if (day > maxDay) return false;
    startMs = daysFromCivil(year, month, day) * 86400000LL;
    endMs = startMs + 86400000LL;
    return true;
}

std::vector<std::wstring> resourceIdsInBody(const std::wstring& body) {
    std::vector<std::wstring> out;
    for (size_t i = 0; i + 34 <= body.size(); ++i) {
        if (body[i] == L':' && body[i + 1] == L'/') {
            bool hex = true;
            std::wstring id = body.substr(i + 2, 32);
            for (wchar_t c : id) {
                if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) { hex = false; break; }
            }
            if (hex) {
                id = util::lower(id);
                if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
                i += 33;
            }
        }
    }
    return out;
}

} // namespace

const char* kSchemaSql =
    "CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS folders ("
    " id TEXT PRIMARY KEY, title TEXT NOT NULL, parent_id TEXT NOT NULL DEFAULT '',"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0,"
    " user_created_time INTEGER NOT NULL DEFAULT 0, user_updated_time INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS notes ("
    " id TEXT PRIMARY KEY, parent_id TEXT NOT NULL DEFAULT '', title TEXT NOT NULL DEFAULT '', body TEXT NOT NULL DEFAULT '',"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0,"
    " user_created_time INTEGER NOT NULL DEFAULT 0, user_updated_time INTEGER NOT NULL DEFAULT 0,"
    " is_conflict INTEGER NOT NULL DEFAULT 0, is_todo INTEGER NOT NULL DEFAULT 0,"
    " todo_due INTEGER NOT NULL DEFAULT 0, todo_completed INTEGER NOT NULL DEFAULT 0,"
    " markup_language INTEGER NOT NULL DEFAULT 1, deleted_time INTEGER NOT NULL DEFAULT 0,"
    " favorite INTEGER NOT NULL DEFAULT 0, source TEXT NOT NULL DEFAULT 'jopxp', source_application TEXT NOT NULL DEFAULT 'net.jopxp');"
    "CREATE INDEX IF NOT EXISTS idx_notes_parent ON notes(parent_id);"
    "CREATE INDEX IF NOT EXISTS idx_notes_updated ON notes(updated_time);"
    "CREATE INDEX IF NOT EXISTS idx_notes_deleted ON notes(deleted_time);"
    "CREATE VIRTUAL TABLE IF NOT EXISTS note_fts USING fts5(note_id UNINDEXED, title, body, tokenize='unicode61 remove_diacritics 2');"
    "CREATE TRIGGER IF NOT EXISTS notes_fts_ai AFTER INSERT ON notes BEGIN INSERT INTO note_fts(note_id,title,body) VALUES(new.id,new.title,new.body); END;"
    "CREATE TRIGGER IF NOT EXISTS notes_fts_ad AFTER DELETE ON notes BEGIN DELETE FROM note_fts WHERE note_id=old.id; END;"
    "CREATE TRIGGER IF NOT EXISTS notes_fts_au AFTER UPDATE OF title, body ON notes WHEN new.title IS NOT old.title OR new.body IS NOT old.body BEGIN DELETE FROM note_fts WHERE note_id=old.id; INSERT INTO note_fts(note_id,title,body) VALUES(new.id,new.title,new.body); END;"
    "CREATE TABLE IF NOT EXISTS tags ("
    " id TEXT PRIMARY KEY, title TEXT NOT NULL,"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0,"
    " user_created_time INTEGER NOT NULL DEFAULT 0, user_updated_time INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS note_tags ("
    " id TEXT PRIMARY KEY, note_id TEXT NOT NULL, tag_id TEXT NOT NULL,"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0, UNIQUE(note_id, tag_id));"
    "CREATE INDEX IF NOT EXISTS idx_note_tags_note ON note_tags(note_id);"
    "CREATE INDEX IF NOT EXISTS idx_note_tags_tag ON note_tags(tag_id);"
    "CREATE TABLE IF NOT EXISTS resources ("
    " id TEXT PRIMARY KEY, title TEXT NOT NULL DEFAULT '', mime TEXT NOT NULL DEFAULT '', filename TEXT NOT NULL DEFAULT '',"
    " file_extension TEXT NOT NULL DEFAULT '', size INTEGER NOT NULL DEFAULT 0,"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0,"
    " user_created_time INTEGER NOT NULL DEFAULT 0, user_updated_time INTEGER NOT NULL DEFAULT 0,"
    " blob_updated_time INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS note_resources ("
    " id TEXT PRIMARY KEY, note_id TEXT NOT NULL, resource_id TEXT NOT NULL, is_associated INTEGER NOT NULL DEFAULT 1,"
    " UNIQUE(note_id, resource_id));"
    "CREATE INDEX IF NOT EXISTS idx_note_resources_note ON note_resources(note_id);"
    "CREATE INDEX IF NOT EXISTS idx_note_resources_res ON note_resources(resource_id);"
    "CREATE TABLE IF NOT EXISTS revisions ("
    " id TEXT PRIMARY KEY, note_id TEXT NOT NULL, parent_id TEXT NOT NULL DEFAULT '', title TEXT NOT NULL DEFAULT '', body TEXT NOT NULL DEFAULT '',"
    " created_time INTEGER NOT NULL DEFAULT 0, updated_time INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX IF NOT EXISTS idx_revisions_note ON revisions(note_id);"
    "CREATE TABLE IF NOT EXISTS sync_items (item_type INTEGER NOT NULL, item_id TEXT NOT NULL, sync_time INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(item_type,item_id));"
    "CREATE TABLE IF NOT EXISTS sync_deleted (item_type INTEGER NOT NULL, item_id TEXT NOT NULL, deleted_time INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(item_type,item_id));"
    "CREATE TABLE IF NOT EXISTS note_order (note_id TEXT PRIMARY KEY, position INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS resource_ocr (resource_id TEXT PRIMARY KEY, text TEXT NOT NULL DEFAULT '');";

Store::Store() {}
Store::~Store() { close(); }

void Store::setError(const std::wstring& context) const {
    std::wstring msg = context;
    if (db_) msg += L": " + util::widen(sqlite3_errmsg(db_));
    lastError_ = msg;
    util::logLine(L"Store error: " + msg);
}

bool Store::exec(const std::wstring& sql) const {
    if (!db_) return false;
    char* err = nullptr;
    if (sqlite3_exec(db_, util::narrow(sql).c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::wstring e = err ? util::widen(err) : L"SQL error";
        if (err) sqlite3_free(err);
        lastError_ = e;
        util::logLine(L"SQL error: " + e);
        return false;
    }
    return true;
}

bool Store::migrate() {
    if (!exec(util::widen(kSchemaSql))) return false;
    int version = 0;
    {
        Stmt s(db_, "PRAGMA user_version");
        if (s.ok() && s.row()) version = s.integer(0);
    }
    if (version < 2) {
        if (!exec(L"DELETE FROM note_fts;")) return false;
        if (!exec(L"INSERT INTO note_fts(note_id,title,body) SELECT id,title,body FROM notes;")) return false;
        if (!exec(L"PRAGMA user_version=2;")) return false;
    }
    if (version < 3) {
        // Recreate the update trigger so metadata-only updates skip FTS work.
        if (!exec(L"DROP TRIGGER IF EXISTS notes_fts_au;")) return false;
        if (!exec(L"CREATE TRIGGER notes_fts_au AFTER UPDATE OF title, body ON notes WHEN new.title IS NOT old.title OR new.body IS NOT old.body BEGIN DELETE FROM note_fts WHERE note_id=old.id; INSERT INTO note_fts(note_id,title,body) VALUES(new.id,new.title,new.body); END;")) return false;
        if (!exec(L"PRAGMA user_version=3;")) return false;
    }
    return true;
}

bool Store::open(const std::wstring& dataDir, std::wstring* err) {
    close();
    dataDir_ = dataDir;
    if (!util::ensureDir(dataDir_) || !util::ensureDir(util::joinPath(dataDir_, L"resources"))) {
        lastError_ = L"Cannot create data folder: " + dataDir_;
        if (err) *err = lastError_;
        return false;
    }
    std::wstring dbPath = util::joinPath(dataDir_, L"database.sqlite");
    int rc = sqlite3_open(util::narrow(dbPath).c_str(), &db_);
    if (rc != SQLITE_OK) {
        setError(L"Cannot open database");
        if (err) *err = lastError_;
        close();
        return false;
    }
    sqlite3_busy_timeout(db_, 8000);
    exec(L"PRAGMA journal_mode=TRUNCATE;");
    exec(L"PRAGMA synchronous=NORMAL;");
    exec(L"PRAGMA foreign_keys=OFF;");
    exec(L"PRAGMA recursive_triggers=ON;");
    if (!migrate()) {
        if (err) *err = lastError_;
        close();
        return false;
    }
    return true;
}

void Store::close() {
    if (db_) { sqlite3_close(db_); db_ = nullptr; }
}

std::wstring Store::getSetting(const std::wstring& key, const std::wstring& def) const {
    if (!db_) return def;
    Stmt s(db_, "SELECT value FROM settings WHERE key=?");
    if (!s.ok()) return def;
    s.bindText(1, key);
    if (s.row()) return s.text(0);
    return def;
}

void Store::setSetting(const std::wstring& key, const std::wstring& value) {
    if (!db_) return;
    Stmt s(db_, "INSERT OR REPLACE INTO settings(key,value) VALUES(?,?)");
    if (!s.ok()) return;
    s.bindText(1, key); s.bindText(2, value);
    if (!s.done()) setError(L"setSetting");
}

int Store::getIntSetting(const std::wstring& key, int def) const {
    std::wstring v = getSetting(key, L"");
    if (v.empty()) return def;
    return util::parseInt(v);
}

void Store::setIntSetting(const std::wstring& key, int value) {
    setSetting(key, util::format(L"%d", value));
}

// ---------------------------------------------------------------- Notebooks

std::vector<Folder> Store::folders() const {
    std::vector<Folder> out;
    if (!db_) return out;
    Stmt s(db_, std::string("SELECT ") + kFolderCols + " FROM folders ORDER BY title COLLATE NOCASE ASC");
    if (!s.ok()) return out;
    while (s.row()) out.push_back(folderFromRow(s));
    return out;
}

Folder Store::folder(const std::wstring& id) const {
    Folder f;
    if (!db_ || id.empty()) return f;
    Stmt s(db_, std::string("SELECT ") + kFolderCols + " FROM folders WHERE id=?");
    if (!s.ok()) return f;
    s.bindText(1, id);
    if (s.row()) return folderFromRow(s);
    return f;
}

std::wstring Store::addFolder(const std::wstring& title, const std::wstring& parentId) {
    std::wstring t = util::trim(title);
    if (t.empty()) t = L"Untitled notebook";
    int64_t now = util::nowMs();
    Folder f;
    f.id = newId(); f.title = t; f.parentId = parentId; f.created = f.updated = f.userCreated = f.userUpdated = now;
    if (!parentId.empty() && folder(parentId).id.empty()) f.parentId.clear();
    if (!importFolder(f)) return L"";
    return f.id;
}

bool Store::renameFolder(const std::wstring& id, const std::wstring& title) {
    std::wstring t = util::trim(title);
    if (t.empty() || !db_) return false;
    Stmt s(db_, "UPDATE folders SET title=?, user_updated_time=?, updated_time=? WHERE id=?");
    if (!s.ok()) return false;
    int64_t now = util::nowMs();
    s.bindText(1, t); s.bindInt(2, now); s.bindInt(3, now); s.bindText(4, id);
    if (!s.done()) { setError(L"renameFolder"); return false; }
    return true;
}

bool Store::moveFolder(const std::wstring& id, const std::wstring& newParentId) {
    if (!db_) return false;
    if (id == newParentId) return false;
    if (folder(id).id.empty()) return false;
    // Do not allow a folder to become its own descendant.
    std::wstring p = newParentId;
    while (!p.empty()) {
        if (p == id) return false;
        Folder f = folder(p);
        if (f.id.empty()) return false;
        p = f.parentId;
    }
    Stmt s(db_, "UPDATE folders SET parent_id=?, user_updated_time=?, updated_time=? WHERE id=?");
    if (!s.ok()) return false;
    int64_t now = util::nowMs();
    s.bindText(1, newParentId); s.bindInt(2, now); s.bindInt(3, now); s.bindText(4, id);
    if (!s.done()) { setError(L"moveFolder"); return false; }
    return true;
}

std::vector<std::wstring> Store::descendantFolders(const std::wstring& id) const {
    std::vector<std::wstring> out;
    std::vector<Folder> all = folders();
    std::vector<std::wstring> stack = { id };
    while (!stack.empty()) {
        std::wstring cur = stack.back(); stack.pop_back();
        for (const Folder& f : all) {
            if (f.parentId == cur && std::find(out.begin(), out.end(), f.id) == out.end()) {
                out.push_back(f.id);
                stack.push_back(f.id);
            }
        }
    }
    return out;
}

bool Store::deleteFolder(const std::wstring& id, int* trashedNotes) {
    if (!db_) return false;
    Folder f = folder(id);
    if (f.id.empty()) return false;
    int64_t now = util::nowMs();
    int trashed = 0;
    if (!exec(L"BEGIN;")) return false;
    // Delete the whole subtree in one transaction so a failure cannot leave
    // child folders or notes detached from a half-deleted notebook.
    auto removeFolder = [&](auto&& self, const std::wstring& fid) -> bool {
        std::vector<std::wstring> children;
        {
            Stmt s(db_, "SELECT id FROM folders WHERE parent_id=?");
            if (!s.ok()) { setError(L"deleteFolder"); return false; }
            s.bindText(1, fid);
            while (s.row()) children.push_back(s.text(0));
        }
        for (const auto& child : children) if (!self(self, child)) return false;
        std::vector<std::wstring> noteIds;
        {
            Stmt s(db_, "SELECT id FROM notes WHERE parent_id=?");
            if (!s.ok()) { setError(L"deleteFolder"); return false; }
            s.bindText(1, fid);
            while (s.row()) noteIds.push_back(s.text(0));
        }
        // Move active notes to Trash; detach notes already in Trash.
        for (const auto& nid : noteIds) {
            Note full = note(nid);
            if (full.id.empty()) continue;
            if (full.deletedTime == 0) {
                full.deletedTime = now;
                full.updated = std::max(now, full.updated + 1);
                full.userUpdated = full.updated;
                full.parentId.clear();
                if (!updateNote(full, true)) return false;
                ++trashed;
            } else {
                Stmt u(db_, "UPDATE notes SET parent_id='' WHERE id=?");
                if (!u.ok()) { setError(L"deleteFolder"); return false; }
                u.bindText(1, nid);
                if (!u.done()) { setError(L"deleteFolder"); return false; }
            }
        }
        Stmt d(db_, "DELETE FROM folders WHERE id=?");
        if (!d.ok()) { setError(L"deleteFolder"); return false; }
        d.bindText(1, fid);
        if (!d.done()) { setError(L"deleteFolder"); return false; }
        return recordDeletion(2, fid, now);
    };
    if (!removeFolder(removeFolder, id) || !exec(L"COMMIT;")) {
        exec(L"ROLLBACK;");
        return false;
    }
    if (trashedNotes) *trashedNotes += trashed;
    return true;
}

// -------------------------------------------------------------------- Notes

static std::string noteWhere(const NoteQuery& q, std::vector<std::wstring>& params, bool forCount = false) {
    (void)forCount;
    std::string where;
    auto add = [&](const std::string& cond) {
        if (!where.empty()) where += " AND ";
        where += cond;
    };
    bool explicitTrash = false;
    std::vector<std::wstring> tokens;
    if (q.scope == NoteQuery::Search) {
        tokens = searchTokens(q.arg);
        for (const auto& tok : tokens) {
            if (util::lower(tok) == L"is:trash") explicitTrash = true;
        }
    }
    if (q.scope == NoteQuery::Trash) add("n.deleted_time > 0");
    else if (!explicitTrash) add("n.deleted_time = 0");

    switch (q.scope) {
        case NoteQuery::All: break;
        case NoteQuery::Folder:
            add("n.parent_id = ?"); params.push_back(q.arg); break;
        case NoteQuery::Tag:
            add("n.id IN (SELECT note_id FROM note_tags WHERE tag_id = ?)"); params.push_back(q.arg); break;
        case NoteQuery::Favorites:
            add("n.favorite = 1"); break;
        case NoteQuery::Conflicts:
            add("n.is_conflict = 1"); break;
        case NoteQuery::Trash: break;
        case NoteQuery::Search: {
            for (const auto& tok : tokens) {
                std::wstring t = tok;
                bool neg = t.size() > 1 && t[0] == L'-';
                if (neg) t = t.substr(1);
                std::wstring lt = util::lower(t);
                std::string cond;
                auto addCond = [&]() {
                    if (cond.empty()) return;
                    add(neg ? ("NOT (" + cond + ")") : cond);
                };
                int64_t rangeStart = 0, rangeEnd = 0;
                if (util::startsWith(lt, L"title:") && canUseFts(t.substr(6))) {
                    cond = "n.id IN (SELECT note_id FROM note_fts WHERE note_fts MATCH ?)";
                    params.push_back(L"title : " + ftsPrefix(t.substr(6)));
                } else if (util::startsWith(lt, L"title:")) {
                    cond = "n.title LIKE ? ESCAPE '\\'"; params.push_back(likePattern(t.substr(6)));
                } else if (util::startsWith(lt, L"body:") && canUseFts(t.substr(5))) {
                    cond = "n.id IN (SELECT note_id FROM note_fts WHERE note_fts MATCH ?)";
                    params.push_back(L"body : " + ftsPrefix(t.substr(5)));
                } else if (util::startsWith(lt, L"body:")) {
                    cond = "n.body LIKE ? ESCAPE '\\'"; params.push_back(likePattern(t.substr(5)));
                } else if (util::startsWith(lt, L"tag:")) {
                    cond = "EXISTS (SELECT 1 FROM note_tags nt JOIN tags tg ON tg.id=nt.tag_id WHERE nt.note_id=n.id AND tg.title LIKE ? ESCAPE '\\')";
                    params.push_back(likePattern(t.substr(4)));
                } else if (util::startsWith(lt, L"notebook:")) {
                    cond = "n.parent_id IN (SELECT id FROM folders WHERE title LIKE ? ESCAPE '\\')";
                    params.push_back(likePattern(t.substr(9)));
                } else if (util::startsWith(lt, L"created:") && parseDateRange(t.substr(8), true, rangeStart, rangeEnd)) {
                    cond = util::narrow(util::format(L"(n.created_time >= %lld AND n.created_time < %lld)", (long long)rangeStart, (long long)rangeEnd));
                } else if (util::startsWith(lt, L"updated:") && parseDateRange(t.substr(8), true, rangeStart, rangeEnd)) {
                    cond = util::narrow(util::format(L"(n.updated_time >= %lld AND n.updated_time < %lld)", (long long)rangeStart, (long long)rangeEnd));
                } else if (util::startsWith(lt, L"due:") && parseDateRange(t.substr(4), true, rangeStart, rangeEnd)) {
                    cond = util::narrow(util::format(L"(n.todo_due >= %lld AND n.todo_due < %lld)", (long long)rangeStart, (long long)rangeEnd));
                } else if (lt == L"is:todo") {
                    cond = "n.is_todo = 1";
                } else if (lt == L"is:favorite") {
                    cond = "n.favorite = 1";
                } else if (lt == L"is:conflict") {
                    cond = "n.is_conflict = 1";
                } else if (lt == L"is:completed") {
                    cond = "(n.is_todo = 1 AND n.todo_completed > 0)";
                } else if (lt == L"is:trash") {
                    cond = "n.deleted_time > 0";
                } else if (lt == L"is:overdue") {
                    cond = util::narrow(util::format(L"(n.is_todo = 1 AND n.todo_completed = 0 AND n.todo_due > 0 AND n.todo_due < %lld)", (long long)util::nowMs()));
                } else if (canUseFts(t)) {
                    cond = "(n.id IN (SELECT note_id FROM note_fts WHERE note_fts MATCH ?) OR EXISTS (SELECT 1 FROM resource_ocr ro JOIN note_resources nr ON nr.resource_id=ro.resource_id WHERE nr.note_id=n.id AND ro.text LIKE ? ESCAPE '\\'))";
                    params.push_back(ftsPrefix(t));
                    params.push_back(likePattern(t));
                } else {
                    cond = "(n.title LIKE ? ESCAPE '\\' OR n.body LIKE ? ESCAPE '\\' OR EXISTS (SELECT 1 FROM resource_ocr ro JOIN note_resources nr ON nr.resource_id=ro.resource_id WHERE nr.note_id=n.id AND ro.text LIKE ? ESCAPE '\\'))";
                    params.push_back(likePattern(t));
                    params.push_back(likePattern(t));
                    params.push_back(likePattern(t));
                }
                addCond();
            }
            break;
        }
    }
    return where.empty() ? "1=1" : where;
}

std::vector<Note> Store::notes(const NoteQuery& q, int limit, int offset) const {
    std::vector<Note> out;
    if (!db_) return out;
    std::vector<std::wstring> params;
    std::string where = noteWhere(q, params);
    std::string order;
    if (q.sort == L"title") order = q.desc ? "n.title COLLATE NOCASE DESC, n.updated_time DESC" : "n.title COLLATE NOCASE ASC, n.updated_time DESC";
    else if (q.sort == L"created") order = q.desc ? "n.created_time DESC, n.rowid DESC" : "n.created_time ASC, n.rowid ASC";
    else if (q.sort == L"custom") order = q.desc ? "COALESCE((SELECT position FROM note_order WHERE note_id = n.id), 2147483647) DESC, n.updated_time DESC" : "COALESCE((SELECT position FROM note_order WHERE note_id = n.id), 2147483647) ASC, n.updated_time DESC";
    else order = q.desc ? "n.updated_time DESC, n.created_time DESC, n.rowid DESC" : "n.updated_time ASC, n.created_time ASC, n.rowid ASC";
    std::string sql = std::string("SELECT ") + kNoteCols + " FROM notes n WHERE " + where + " ORDER BY " + order;
    if (limit > 0) sql += " LIMIT ? OFFSET ?";
    Stmt s(db_, sql);
    if (!s.ok()) { setError(L"notes query"); return out; }
    for (size_t i = 0; i < params.size(); ++i) s.bindText((int)i + 1, params[i]);
    if (limit > 0) {
        s.bindInt((int)params.size() + 1, limit);
        s.bindInt((int)params.size() + 2, std::max(0, offset));
    }
    while (s.row()) out.push_back(noteFromRow(s));
    return out;
}

int Store::countNotes(const NoteQuery& q) const {
    if (!db_) return 0;
    std::vector<std::wstring> params;
    std::string where = noteWhere(q, params);
    Stmt s(db_, "SELECT COUNT(*) FROM notes n WHERE " + where);
    if (!s.ok()) return 0;
    for (size_t i = 0; i < params.size(); ++i) s.bindText((int)i + 1, params[i]);
    return s.row() ? s.integer(0) : 0;
}

Note Store::note(const std::wstring& id) const {
    Note n;
    if (!db_ || id.empty()) return n;
    Stmt s(db_, std::string("SELECT ") + kNoteCols + " FROM notes WHERE id=?");
    if (!s.ok()) return n;
    s.bindText(1, id);
    if (s.row()) return noteFromRow(s);
    return n;
}

std::vector<Note> Store::allNotes() const {
    std::vector<Note> out;
    if (!db_) return out;
    Stmt s(db_, std::string("SELECT ") + kNoteCols + " FROM notes n ORDER BY updated_time DESC, rowid DESC");
    if (!s.ok()) return out;
    while (s.row()) out.push_back(noteFromRow(s));
    return out;
}

std::wstring Store::createNote(const std::wstring& parentId, const std::wstring& title, const std::wstring& body) {
    std::wstring pid = parentId;
    if (pid.empty() || folder(pid).id.empty()) {
        auto fs = folders();
        if (fs.empty()) pid = addFolder(L"Notes", L"");
        else pid = fs.front().id;
    }
    int64_t now = util::nowMs();
    Note n;
    n.id = newId(); n.parentId = pid; n.title = title; n.body = body;
    n.created = n.updated = n.userCreated = n.userUpdated = now;
    n.source = L"jopxp"; n.sourceApplication = L"net.jopxp";
    if (!importNote(n)) return L"";
    syncNoteResources(n.id);
    return n.id;
}

bool Store::saveRevision(const std::wstring& noteId, const std::wstring& title, const std::wstring& body) {
    if (!db_ || noteId.empty()) return false;
    if (title.empty() && body.empty()) return false;
    int64_t now = util::nowMs();
    Revision r;
    r.id = newId(); r.noteId = noteId; r.title = title; r.body = body;
    r.parentId = note(noteId).parentId;
    r.created = r.updated = now;
    if (!importRevision(r)) return false;
    pruneRevisions(noteId);
    return true;
}

bool Store::updateNote(Note& n, bool snapshot) {
    if (!db_) return false;
    Note old = note(n.id);
    if (old.id.empty()) return false;
    bool contentChanged = old.title != n.title || old.body != n.body;
    if (snapshot && contentChanged) {
        // Keep at most one automatic snapshot every five minutes per note.
        int64_t last = 0;
        Stmt ls(db_, "SELECT MAX(created_time) FROM revisions WHERE note_id=?");
        if (ls.ok()) { ls.bindText(1, n.id); if (ls.row() && !ls.isNull(0)) last = ls.i64(0); }
        int64_t now = util::nowMs();
        if (last == 0 || now - last >= 5 * 60 * 1000) saveRevision(n.id, old.title, old.body);
    }
    int64_t now = util::nowMs();
    n.updated = std::max(now, std::max(old.updated, n.updated) + 1);
    n.userUpdated = n.updated;
    n.created = old.created; n.userCreated = old.userCreated;
    if (n.source.empty()) n.source = old.source.empty() ? L"jopxp" : old.source;
    if (n.sourceApplication.empty()) n.sourceApplication = L"net.jopxp";
    Stmt s(db_, "UPDATE notes SET parent_id=?, title=?, body=?, updated_time=?, user_updated_time=?, is_conflict=?, is_todo=?, todo_due=?, todo_completed=?, markup_language=?, deleted_time=?, favorite=?, source=?, source_application=? WHERE id=?");
    if (!s.ok()) { setError(L"updateNote"); return false; }
    s.bindText(1, n.parentId); s.bindText(2, n.title); s.bindText(3, n.body);
    s.bindInt(4, n.updated); s.bindInt(5, n.userUpdated);
    s.bindInt(6, n.isConflict ? 1 : 0); s.bindInt(7, n.isTodo ? 1 : 0);
    s.bindInt(8, n.todoDue); s.bindInt(9, n.todoCompleted); s.bindInt(10, n.markupLanguage);
    s.bindInt(11, n.deletedTime); s.bindInt(12, n.favorite ? 1 : 0);
    s.bindText(13, n.source); s.bindText(14, n.sourceApplication); s.bindText(15, n.id);
    if (!s.done()) { setError(L"updateNote"); return false; }
    if (contentChanged) syncNoteResources(n.id);
    return true;
}

bool Store::updateNoteFields(const std::wstring& id, const std::wstring& title, const std::wstring& body, bool snapshot) {
    Note n = note(id);
    if (n.id.empty()) return false;
    n.title = title; n.body = body;
    return updateNote(n, snapshot);
}

bool Store::renameNote(const std::wstring& id, const std::wstring& title) {
    Note n = note(id);
    if (n.id.empty()) return false;
    n.title = title;
    return updateNote(n, true);
}

bool Store::moveNote(const std::wstring& id, const std::wstring& parentId) {
    if (folder(parentId).id.empty()) return false;
    Note n = note(id);
    if (n.id.empty()) return false;
    n.parentId = parentId;
    return updateNote(n, false);
}

bool Store::setNoteBody(const std::wstring& id, const std::wstring& body, bool snapshot) {
    Note n = note(id);
    if (n.id.empty()) return false;
    n.body = body;
    return updateNote(n, snapshot);
}

bool Store::setFavorite(const std::wstring& id, bool fav) {
    Note n = note(id);
    if (n.id.empty()) return false;
    n.favorite = fav;
    return updateNote(n, false);
}

bool Store::setTodo(const std::wstring& id, bool todo) {
    Note n = note(id);
    if (n.id.empty()) return false;
    n.isTodo = todo;
    if (!todo) n.todoCompleted = 0;
    return updateNote(n, false);
}

bool Store::setTodoCompleted(const std::wstring& id, bool completed) {
    Note n = note(id);
    if (n.id.empty()) return false;
    if (!n.isTodo) n.isTodo = true;
    n.todoCompleted = completed ? util::nowMs() : 0;
    return updateNote(n, false);
}

bool Store::deleteNote(const std::wstring& id) {
    Note n = note(id);
    if (n.id.empty() || n.deletedTime > 0) return false;
    n.deletedTime = util::nowMs();
    return updateNote(n, true);
}

bool Store::restoreNote(const std::wstring& id) {
    Note n = note(id);
    if (n.id.empty() || n.deletedTime == 0) return false;
    n.deletedTime = 0;
    if (n.parentId.empty() || folder(n.parentId).id.empty()) {
        auto fs = folders();
        if (fs.empty()) n.parentId = addFolder(L"Notes", L"");
        else n.parentId = fs.front().id;
    }
    return updateNote(n, false);
}

bool Store::deleteNotePermanently(const std::wstring& id) {
    if (!db_) return false;
    Note n = note(id);
    if (n.id.empty()) return false;
    int64_t now = util::nowMs();
    // Remember resources that this note used before its links are removed.
    std::vector<std::wstring> resIds;
    {
        Stmt s(db_, "SELECT resource_id FROM note_resources WHERE note_id=?");
        if (!s.ok()) { setError(L"deleteNotePermanently"); return false; }
        s.bindText(1, id);
        while (s.row()) resIds.push_back(s.text(0));
    }
    std::vector<std::wstring> ntIds;
    {
        Stmt s(db_, "SELECT id FROM note_tags WHERE note_id=?");
        if (!s.ok()) { setError(L"deleteNotePermanently"); return false; }
        s.bindText(1, id);
        while (s.row()) ntIds.push_back(s.text(0));
    }
    if (!exec(L"BEGIN;")) return false;
    bool ok = true;
    for (const auto& nt : ntIds) {
        if (!removeItemRaw(6, nt) || !recordDeletion(6, nt, now)) { ok = false; break; }
    }
    if (ok) {
        Stmt d(db_, "DELETE FROM note_resources WHERE note_id=?");
        if (!d.ok()) ok = false;
        else { d.bindText(1, id); ok = d.done(); }
    }
    if (ok) {
        Stmt dr(db_, "DELETE FROM revisions WHERE note_id=?");
        if (!dr.ok()) ok = false;
        else { dr.bindText(1, id); ok = dr.done(); }
    }
    if (ok) {
        Stmt dn(db_, "DELETE FROM notes WHERE id=?");
        if (!dn.ok()) ok = false;
        else { dn.bindText(1, id); ok = dn.done(); }
    }
    if (ok) ok = recordDeletion(1, id, now);
    if (!ok || !exec(L"COMMIT;")) {
        if (!ok) setError(L"deleteNotePermanently");
        exec(L"ROLLBACK;");
        return false;
    }
    // Resource files are removed only after the database transaction succeeds.
    for (const auto& rid : resIds) {
        Stmt c(db_, "SELECT COUNT(*) FROM note_resources WHERE resource_id=?");
        int refs = 0;
        if (c.ok()) { c.bindText(1, rid); if (c.row()) refs = c.integer(0); }
        if (refs == 0) deleteResource(rid);
    }
    return true;
}

int Store::emptyTrash() {
    std::vector<Note> trash;
    if (!db_) return 0;
    Stmt s(db_, "SELECT id FROM notes WHERE deleted_time > 0 ORDER BY deleted_time DESC");
    if (!s.ok()) return 0;
    while (s.row()) { Note n; n.id = s.text(0); trash.push_back(n); }
    int count = 0;
    for (const Note& n : trash) if (deleteNotePermanently(n.id)) ++count;
    return count;
}

bool Store::duplicateNote(const std::wstring& id, std::wstring* outNewId) {
    Note src = note(id);
    if (src.id.empty()) return false;
    Note copy = src;
    copy.id = newId();
    copy.title = src.title.empty() ? L"Untitled (copy)" : src.title + L" (copy)";
    int64_t now = util::nowMs();
    copy.created = copy.updated = copy.userCreated = copy.userUpdated = now;
    copy.deletedTime = 0;
    if (!importNote(copy)) return false;
    syncNoteResources(copy.id);
    std::vector<std::wstring> tagIds;
    for (const auto& tag : tagsForNote(src.id)) tagIds.push_back(tag.id);
    if (!tagIds.empty()) setNoteTags(copy.id, tagIds);
    if (outNewId) *outNewId = copy.id;
    return true;
}

int Store::noteCountInFolder(const std::wstring& folderId, bool includeTrash) const {
    if (!db_) return 0;
    Stmt s(db_, includeTrash ? "SELECT COUNT(*) FROM notes WHERE parent_id=?" : "SELECT COUNT(*) FROM notes WHERE parent_id=? AND deleted_time=0");
    if (!s.ok()) return 0;
    s.bindText(1, folderId);
    return s.row() ? s.integer(0) : 0;
}

// --------------------------------------------------------------------- Tags

std::vector<Tag> Store::tags() const {
    std::vector<Tag> out;
    if (!db_) return out;
    Stmt s(db_, std::string("SELECT ") + kTagCols + " FROM tags ORDER BY title COLLATE NOCASE ASC");
    if (!s.ok()) return out;
    while (s.row()) out.push_back(tagFromRow(s));
    return out;
}

Tag Store::tag(const std::wstring& id) const {
    Tag t;
    if (!db_ || id.empty()) return t;
    Stmt s(db_, std::string("SELECT ") + kTagCols + " FROM tags WHERE id=?");
    if (!s.ok()) return t;
    s.bindText(1, id);
    if (s.row()) return tagFromRow(s);
    return t;
}

std::wstring Store::addTag(const std::wstring& title) {
    std::wstring t = util::trim(title);
    if (t.empty()) return L"";
    Stmt e(db_, "SELECT id FROM tags WHERE title=? COLLATE NOCASE");
    if (e.ok()) { e.bindText(1, t); if (e.row()) return e.text(0); }
    Tag tag;
    tag.id = newId(); tag.title = t;
    int64_t now = util::nowMs();
    tag.created = tag.updated = tag.userCreated = tag.userUpdated = now;
    if (!importTag(tag)) return L"";
    return tag.id;
}

bool Store::renameTag(const std::wstring& id, const std::wstring& title) {
    std::wstring t = util::trim(title);
    if (t.empty() || !db_) return false;
    Stmt s(db_, "UPDATE tags SET title=?, updated_time=?, user_updated_time=? WHERE id=?");
    if (!s.ok()) return false;
    int64_t now = util::nowMs();
    s.bindText(1, t); s.bindInt(2, now); s.bindInt(3, now); s.bindText(4, id);
    if (!s.done()) { setError(L"renameTag"); return false; }
    return true;
}

bool Store::deleteTag(const std::wstring& id) {
    if (!db_) return false;
    int64_t now = util::nowMs();
    std::vector<std::wstring> ntIds;
    {
        Stmt s(db_, "SELECT id FROM note_tags WHERE tag_id=?");
        if (s.ok()) { s.bindText(1, id); while (s.row()) ntIds.push_back(s.text(0)); }
    }
    for (const auto& nt : ntIds) { removeItemRaw(6, nt); recordDeletion(6, nt, now); }
    Stmt d(db_, "DELETE FROM tags WHERE id=?");
    if (!d.ok()) return false;
    d.bindText(1, id);
    if (!d.done()) return false;
    recordDeletion(5, id, now);
    return true;
}

std::vector<Tag> Store::tagsForNote(const std::wstring& noteId) const {
    std::vector<Tag> out;
    if (!db_ || noteId.empty()) return out;
    Stmt s(db_, "SELECT t.id,t.title,t.created_time,t.updated_time,t.user_created_time,t.user_updated_time FROM tags t JOIN note_tags nt ON nt.tag_id=t.id WHERE nt.note_id=? ORDER BY t.title COLLATE NOCASE");
    if (!s.ok()) return out;
    s.bindText(1, noteId);
    while (s.row()) out.push_back(tagFromRow(s));
    return out;
}

std::vector<std::wstring> Store::tagIdsForNote(const std::wstring& noteId) const {
    std::vector<std::wstring> out;
    for (const Tag& t : tagsForNote(noteId)) out.push_back(t.id);
    return out;
}

void Store::setNoteTags(const std::wstring& noteId, const std::vector<std::wstring>& tagIds) {
    if (!db_ || noteId.empty()) return;
    std::vector<std::wstring> existing;
    {
        Stmt s(db_, "SELECT tag_id FROM note_tags WHERE note_id=?");
        if (s.ok()) { s.bindText(1, noteId); while (s.row()) existing.push_back(s.text(0)); }
    }
    int64_t now = util::nowMs();
    for (const auto& old : existing) {
        if (std::find(tagIds.begin(), tagIds.end(), old) == tagIds.end()) {
            std::wstring ntId;
            Stmt f(db_, "SELECT id FROM note_tags WHERE note_id=? AND tag_id=?");
            if (f.ok()) { f.bindText(1, noteId); f.bindText(2, old); if (f.row()) ntId = f.text(0); }
            if (!ntId.empty()) {
                removeItemRaw(6, ntId);
                recordDeletion(6, ntId, now);
            }
        }
    }
    for (const auto& tid : tagIds) {
        if (tid.empty() || tag(tid).id.empty()) continue;
        if (std::find(existing.begin(), existing.end(), tid) != existing.end()) continue;
        Stmt ins(db_, "INSERT OR IGNORE INTO note_tags(id,note_id,tag_id,created_time,updated_time) VALUES(?,?,?,?,?)");
        if (ins.ok()) {
            ins.bindText(1, newId()); ins.bindText(2, noteId); ins.bindText(3, tid); ins.bindInt(4, now); ins.bindInt(5, now);
            ins.done();
        }
    }
}

int Store::countNotesWithTag(const std::wstring& tagId) const {
    if (!db_) return 0;
    Stmt s(db_, "SELECT COUNT(*) FROM note_tags nt JOIN notes n ON n.id=nt.note_id WHERE nt.tag_id=? AND n.deleted_time=0");
    if (!s.ok()) return 0;
    s.bindText(1, tagId);
    return s.row() ? s.integer(0) : 0;
}

std::vector<std::pair<std::wstring, int>> Store::tagCounts() const {
    std::vector<std::pair<std::wstring, int>> out;
    if (!db_) return out;
    Stmt s(db_, "SELECT t.id, COUNT(n.id) FROM tags t LEFT JOIN note_tags nt ON nt.tag_id=t.id LEFT JOIN notes n ON n.id=nt.note_id AND n.deleted_time=0 GROUP BY t.id ORDER BY t.title COLLATE NOCASE");
    if (!s.ok()) return out;
    while (s.row()) out.emplace_back(s.text(0), s.integer(1));
    return out;
}

// ---------------------------------------------------------------- Resources

std::vector<Resource> Store::resources() const {
    std::vector<Resource> out;
    if (!db_) return out;
    Stmt s(db_, std::string("SELECT ") + kResourceCols + " FROM resources ORDER BY title COLLATE NOCASE");
    if (!s.ok()) return out;
    while (s.row()) out.push_back(resourceFromRow(s));
    return out;
}

Resource Store::resource(const std::wstring& id) const {
    Resource r;
    if (!db_ || id.empty()) return r;
    Stmt s(db_, std::string("SELECT ") + kResourceCols + " FROM resources WHERE id=?");
    if (!s.ok()) return r;
    s.bindText(1, id);
    if (s.row()) return resourceFromRow(s);
    return r;
}

std::wstring Store::resourcePath(const Resource& r) const {
    if (r.id.empty()) return L"";
    std::wstring name = r.id;
    if (!r.fileExtension.empty()) name += L"." + r.fileExtension;
    return util::joinPath(resourceDir(), name);
}

std::wstring Store::resourcePath(const std::wstring& id) const {
    return resourcePath(resource(id));
}

std::wstring Store::addResourceFromFile(const std::wstring& noteId, const std::wstring& filePath, std::wstring* err) {
    std::string data;
    if (!util::readFile(filePath, data)) {
        if (err) *err = L"Cannot read file: " + filePath;
        return L"";
    }
    return addResourceFromData(noteId, util::baseName(filePath), data, err);
}

std::wstring Store::addResourceFromData(const std::wstring& noteId, const std::wstring& fileName, const std::string& data, std::wstring* err) {
    if (!db_) { if (err) *err = L"Database is not open."; return L""; }
    int64_t now = util::nowMs();
    Resource r;
    r.id = newId();
    r.title = util::baseName(fileName);
    if (r.title.empty()) r.title = L"attachment";
    r.mime = util::mimeForFile(r.title);
    r.filename = L"";
    r.fileExtension = util::extName(r.title);
    r.size = (int64_t)data.size();
    r.created = r.updated = r.userCreated = r.userUpdated = r.blobUpdated = now;
    if (!util::writeFile(resourcePath(r), data)) {
        if (err) *err = L"Cannot write attachment: " + r.title;
        return L"";
    }
    if (!importResource(r)) {
        util::deleteFile(resourcePath(r));
        if (err) *err = L"Cannot save the attachment record.";
        return L"";
    }
    if (!noteId.empty()) {
        Stmt ins(db_, "INSERT OR IGNORE INTO note_resources(id,note_id,resource_id,is_associated) VALUES(?,?,?,1)");
        if (ins.ok()) { ins.bindText(1, newId()); ins.bindText(2, noteId); ins.bindText(3, r.id); ins.done(); }
    }
    return r.id;
}

std::vector<Resource> Store::resourcesForNote(const std::wstring& noteId) const {
    std::vector<Resource> out;
    if (!db_ || noteId.empty()) return out;
    Stmt s(db_, "SELECT r.id,r.title,r.mime,r.filename,r.file_extension,r.size,r.created_time,r.updated_time,r.user_created_time,r.user_updated_time,r.blob_updated_time "
                "FROM resources r JOIN note_resources nr ON nr.resource_id=r.id WHERE nr.note_id=? ORDER BY r.title COLLATE NOCASE");
    if (!s.ok()) return out;
    s.bindText(1, noteId);
    while (s.row()) out.push_back(resourceFromRow(s));
    return out;
}

bool Store::deleteResource(const std::wstring& id) {
    if (!db_ || id.empty()) return false;
    Resource r = resource(id);
    if (r.id.empty()) return false;
    std::wstring path = resourcePath(r);
    bool ok = true;
    {
        Stmt o(db_, "DELETE FROM resource_ocr WHERE resource_id=?");
        if (o.ok()) { o.bindText(1, id); o.done(); }
        Stmt s(db_, "DELETE FROM note_resources WHERE resource_id=?");
        if (s.ok()) { s.bindText(1, id); s.done(); }
        Stmt d(db_, "DELETE FROM resources WHERE id=?");
        if (d.ok()) { d.bindText(1, id); ok = d.done(); }
        else ok = false;
    }
    if (!ok) { setError(L"deleteResource"); return false; }
    util::deleteFile(path);
    recordDeletion(4, id, util::nowMs());
    return true;
}

void Store::syncNoteResources(const std::wstring& noteId) {
    if (!db_ || noteId.empty()) return;
    Note n = note(noteId);
    if (n.id.empty()) return;
    std::vector<std::wstring> want = resourceIdsInBody(n.body);
    std::vector<std::wstring> have;
    {
        Stmt s(db_, "SELECT resource_id FROM note_resources WHERE note_id=?");
        if (s.ok()) { s.bindText(1, noteId); while (s.row()) have.push_back(s.text(0)); }
    }
    for (const auto& h : have) {
        if (std::find(want.begin(), want.end(), h) == want.end()) {
            Stmt d(db_, "DELETE FROM note_resources WHERE note_id=? AND resource_id=?");
            if (d.ok()) { d.bindText(1, noteId); d.bindText(2, h); d.done(); }
        }
    }
    for (const auto& w : want) {
        if (resource(w).id.empty()) continue;
        if (std::find(have.begin(), have.end(), w) != have.end()) continue;
        Stmt ins(db_, "INSERT OR IGNORE INTO note_resources(id,note_id,resource_id,is_associated) VALUES(?,?,?,1)");
        if (ins.ok()) { ins.bindText(1, newId()); ins.bindText(2, noteId); ins.bindText(3, w); ins.done(); }
    }
}

void Store::setResourceOcr(const std::wstring& resourceId, const std::wstring& text) {
    if (!db_ || resourceId.empty()) return;
    Stmt s(db_, "INSERT OR REPLACE INTO resource_ocr(resource_id,text) VALUES(?,?)");
    if (!s.ok()) { setError(L"setResourceOcr"); return; }
    s.bindText(1, resourceId);
    s.bindText(2, text);
    if (!s.done()) setError(L"setResourceOcr");
}

std::wstring Store::resourceOcr(const std::wstring& resourceId) const {
    if (!db_ || resourceId.empty()) return L"";
    Stmt s(db_, "SELECT text FROM resource_ocr WHERE resource_id=?");
    if (!s.ok()) return L"";
    s.bindText(1, resourceId);
    return s.row() ? s.text(0) : L"";
}

bool Store::setCustomOrder(const std::vector<std::wstring>& noteIds) {
    if (!db_) return false;
    if (!exec(L"BEGIN;")) return false;
    bool ok = exec(L"DELETE FROM note_order;");
    if (ok) {
        Stmt s(db_, "INSERT OR REPLACE INTO note_order(note_id,position) VALUES(?,?)");
        if (!s.ok()) { setError(L"setCustomOrder"); ok = false; }
        else {
            for (size_t i = 0; i < noteIds.size() && ok; ++i) {
                if (noteIds[i].empty()) continue;
                s.reset();
                s.bindText(1, noteIds[i]);
                s.bindInt(2, (int64_t)i);
                if (!s.done()) { setError(L"setCustomOrder"); ok = false; }
            }
        }
    }
    if (!ok) { exec(L"ROLLBACK;"); return false; }
    return exec(L"COMMIT;");
}

// ---------------------------------------------------------------- Backups

static std::wstring backupResourcesDir(const std::wstring& backupFile) {
    return backupFile + L".resources";
}

static bool copyDirTree(const std::wstring& from, const std::wstring& to) {
    if (!util::ensureDir(to)) return false;
    for (const auto& name : util::listDir(from, false)) {
        if (!util::copyFile(util::joinPath(from, name), util::joinPath(to, name))) return false;
    }
    for (const auto& name : util::listDir(from, true)) {
        if (!copyDirTree(util::joinPath(from, name), util::joinPath(to, name))) return false;
    }
    return true;
}

std::vector<BackupInfo> Store::listBackups() const {
    std::vector<BackupInfo> out;
    std::wstring dir = backupDir();
    if (dir.empty() || !util::dirExists(dir)) return out;
    for (const auto& f : util::listFileInfo(dir)) {
        if (!util::endsWith(util::lower(f.name), L".sqlite")) continue;
        if (!util::startsWith(f.name, L"jopxp-")) continue;
        BackupInfo b;
        b.name = f.name;
        b.path = util::joinPath(dir, b.name);
        b.size = f.size;
        b.modified = f.modified;
        out.push_back(b);
    }
    std::sort(out.begin(), out.end(), [](const BackupInfo& a, const BackupInfo& b) {
        if (a.modified != b.modified) return a.modified > b.modified;
        return a.name > b.name;
    });
    return out;
}

bool Store::backupNow(const std::wstring& prefix, int keep, std::wstring* err) {
    if (!db_) { if (err) *err = L"The database is not open."; return false; }
    std::wstring dir = backupDir();
    if (dir.empty() || !util::ensureDir(dir)) {
        if (err) *err = L"Cannot create the backup folder.";
        return false;
    }
    std::wstring base = prefix + util::timestampForExport();
    std::wstring dest = util::joinPath(dir, base + L".sqlite");
    for (int n = 1; util::fileExists(dest) && n < 1000; ++n) {
        dest = util::joinPath(dir, base + util::format(L"-%d", n) + L".sqlite");
    }
    sqlite3* out = nullptr;
    if (sqlite3_open(util::narrow(dest).c_str(), &out) != SQLITE_OK) {
        if (out) sqlite3_close(out);
        if (err) *err = L"Cannot create the backup file.";
        return false;
    }
    bool ok = false;
    sqlite3_backup* bk = sqlite3_backup_init(out, "main", db_, "main");
    if (bk) {
        int rc = sqlite3_backup_step(bk, -1);
        int frc = sqlite3_backup_finish(bk);
        ok = (rc == SQLITE_DONE && frc == SQLITE_OK);
        if (!ok && err) *err = L"SQLite backup failed: " + util::widen(sqlite3_errmsg(out));
    } else if (err) {
        *err = L"Cannot start the SQLite backup.";
    }
    sqlite3_close(out);
    if (!ok) {
        util::deleteFile(dest);
        return false;
    }
    std::wstring resDest = backupResourcesDir(dest);
    util::deleteDirRecursive(resDest);
    if (!copyDirTree(resourceDir(), resDest)) {
        util::deleteDirRecursive(resDest);
        util::deleteFile(dest);
        if (err) *err = L"Cannot copy attachments into the backup.";
        return false;
    }
    if (keep > 0) {
        keep = std::max(1, std::min(50, keep));
        auto all = listBackups();
        int seen = 0;
        for (const auto& b : all) {
            if (!util::startsWith(b.name, prefix)) continue;
            ++seen;
            if (seen > keep) {
                util::deleteFile(b.path);
                util::deleteDirRecursive(backupResourcesDir(b.path));
            }
        }
    }
    if (err) err->clear();
    return true;
}

bool Store::restoreBackup(const std::wstring& path, std::wstring* err) {
    if (!db_) { if (err) *err = L"The database is not open."; return false; }
    if (path.empty() || !util::fileExists(path)) { if (err) *err = L"The backup file does not exist."; return false; }
    if (!util::isPathInside(backupDir(), path)) { if (err) *err = L"Choose a backup from the backups folder."; return false; }
    std::wstring backupRes = backupResourcesDir(path);
    bool hasBackupRes = util::dirExists(backupRes);
    std::wstring stageRes = util::joinPath(dataDir_, L"resources.restore-tmp");
    util::deleteDirRecursive(stageRes);
    if (hasBackupRes && !copyDirTree(backupRes, stageRes)) {
        util::deleteDirRecursive(stageRes);
        if (err) *err = L"Cannot copy attachments from the backup.";
        return false;
    }
    std::wstring preErr;
    if (!backupNow(L"jopxp-pre-restore-", 0, &preErr)) {
        util::deleteDirRecursive(stageRes);
        if (err) *err = L"Cannot save the current profile before restoring: " + preErr;
        return false;
    }
    std::wstring current = util::joinPath(dataDir_, L"database.sqlite");
    close();
    if (!util::copyFile(path, current)) {
        util::deleteDirRecursive(stageRes);
        std::wstring reopenErr;
        open(dataDir_, &reopenErr);
        if (err) *err = L"Cannot replace the database with the backup.";
        return false;
    }
    util::deleteFile(current + L"-wal");
    util::deleteFile(current + L"-journal");
    if (hasBackupRes) {
        std::wstring resDir = resourceDir();
        if (!util::deleteDirRecursive(resDir) || !copyDirTree(stageRes, resDir)) {
            util::deleteDirRecursive(stageRes);
            std::wstring reopenErr;
            open(dataDir_, &reopenErr);
            if (err) *err = L"Cannot replace the attachments with the backup contents.";
            return false;
        }
        util::deleteDirRecursive(stageRes);
    }
    std::wstring openErr;
    if (!open(dataDir_, &openErr)) {
        if (err) *err = L"The restored database could not be opened: " + openErr;
        return false;
    }
    if (err) err->clear();
    return true;
}

bool Store::checkAppVersion(const std::wstring& currentVersion) {
    if (currentVersion.empty()) return false;
    std::wstring last = getSetting(L"app.version", L"");
    bool pending = getIntSetting(L"backup.updatePending", 0) != 0;
    if (last == currentVersion) return pending;
    bool existing = !last.empty();
    if (!existing) {
        Stats st = stats();
        existing = (st.notes + st.folders + st.tags + st.resources) > 0;
    }
    if (existing) {
        setIntSetting(L"backup.updatePending", 1);
        pending = true;
    }
    setSetting(L"app.version", currentVersion);
    return pending;
}

bool Store::syncUpdateBackupPending() const {
    return getIntSetting(L"backup.updatePending", 0) != 0;
}

bool Store::backupBeforeSyncIfPending(int keep, std::wstring* err) {
    if (!syncUpdateBackupPending()) {
        if (err) err->clear();
        return true;
    }
    if (!backupNow(L"jopxp-pre-sync-", keep, err)) return false;
    setIntSetting(L"backup.updatePending", 0);
    if (err) err->clear();
    return true;
}

// ------------------------------------------------------------------ History

std::vector<Revision> Store::revisions(const std::wstring& noteId) const {
    std::vector<Revision> out;
    if (!db_) return out;
    Stmt s(db_, std::string("SELECT ") + kRevisionCols + " FROM revisions WHERE note_id=? ORDER BY created_time DESC");
    if (!s.ok()) return out;
    s.bindText(1, noteId);
    while (s.row()) out.push_back(revisionFromRow(s));
    return out;
}

Revision Store::revision(const std::wstring& id) const {
    Revision r;
    if (!db_) return r;
    Stmt s(db_, std::string("SELECT ") + kRevisionCols + " FROM revisions WHERE id=?");
    if (!s.ok()) return r;
    s.bindText(1, id);
    if (s.row()) return revisionFromRow(s);
    return r;
}

bool Store::restoreRevision(const std::wstring& revisionId) {
    Revision r = revision(revisionId);
    if (r.id.empty()) return false;
    Note n = note(r.noteId);
    if (n.id.empty()) return false;
    // Keep the current text as a revision before restoring the old one.
    saveRevision(n.id, n.title, n.body);
    n.title = r.title; n.body = r.body;
    int64_t now = util::nowMs();
    n.updated = std::max(now, n.updated + 1);
    n.userUpdated = n.updated;
    // Bypass updateNote to avoid another automatic snapshot.
    Stmt s(db_, "UPDATE notes SET title=?, body=?, updated_time=?, user_updated_time=?, created_time=? WHERE id=?");
    if (!s.ok()) return false;
    s.bindText(1, n.title); s.bindText(2, n.body); s.bindInt(3, n.updated); s.bindInt(4, n.updated); s.bindInt(5, n.created); s.bindText(6, n.id);
    bool ok = s.done();
    if (ok) syncNoteResources(n.id);
    return ok;
}

int Store::pruneRevisions(const std::wstring& noteId) {
    if (!db_) return 0;
    int removed = 0;
    std::vector<std::wstring> ids;
    {
        Stmt s(db_, "SELECT id FROM revisions WHERE note_id=? ORDER BY created_time DESC LIMIT -1 OFFSET 50");
        if (s.ok()) { s.bindText(1, noteId); while (s.row()) ids.push_back(s.text(0)); }
    }
    for (const auto& id : ids) {
        Stmt d(db_, "DELETE FROM revisions WHERE id=?");
        if (d.ok()) { d.bindText(1, id); if (d.done()) ++removed; }
    }
    return removed;
}

Stats Store::stats() const {
    Stats st;
    if (!db_) return st;
    // One statement avoids preparing and stepping eight separate count queries.
    Stmt s(db_, "SELECT "
                 "(SELECT COUNT(*) FROM notes WHERE deleted_time=0),"
                 "(SELECT COUNT(*) FROM folders),"
                 "(SELECT COUNT(*) FROM tags),"
                 "(SELECT COUNT(*) FROM resources),"
                 "(SELECT COUNT(*) FROM notes WHERE deleted_time>0),"
                 "(SELECT COUNT(*) FROM notes WHERE favorite=1 AND deleted_time=0),"
                 "(SELECT COUNT(*) FROM notes WHERE is_conflict=1 AND deleted_time=0),"
                 "(SELECT COUNT(*) FROM notes WHERE is_todo=1 AND deleted_time=0)");
    if (!s.ok() || !s.row()) return st;
    st.notes = s.integer(0);
    st.folders = s.integer(1);
    st.tags = s.integer(2);
    st.resources = s.integer(3);
    st.trash = s.integer(4);
    st.favorites = s.integer(5);
    st.conflicts = s.integer(6);
    st.todos = s.integer(7);
    return st;
}

// ---------------------------------------------------- Import / raw operations

bool Store::importFolder(const Folder& f) {
    if (!db_) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO folders(id,title,parent_id,created_time,updated_time,user_created_time,user_updated_time) VALUES(?,?,?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, f.id); s.bindText(2, f.title); s.bindText(3, f.parentId);
    s.bindInt(4, f.created); s.bindInt(5, f.updated); s.bindInt(6, f.userCreated); s.bindInt(7, f.userUpdated);
    if (!s.done()) { setError(L"importFolder"); return false; }
    return true;
}

bool Store::importNote(const Note& n) {
    if (!db_ || n.id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO notes(id,parent_id,title,body,created_time,updated_time,user_created_time,user_updated_time,is_conflict,is_todo,todo_due,todo_completed,markup_language,deleted_time,favorite,source,source_application) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, n.id); s.bindText(2, n.parentId); s.bindText(3, n.title); s.bindText(4, n.body);
    s.bindInt(5, n.created); s.bindInt(6, n.updated); s.bindInt(7, n.userCreated); s.bindInt(8, n.userUpdated);
    s.bindInt(9, n.isConflict ? 1 : 0); s.bindInt(10, n.isTodo ? 1 : 0); s.bindInt(11, n.todoDue); s.bindInt(12, n.todoCompleted);
    s.bindInt(13, n.markupLanguage); s.bindInt(14, n.deletedTime); s.bindInt(15, n.favorite ? 1 : 0);
    s.bindText(16, n.source.empty() ? L"jopxp" : n.source); s.bindText(17, n.sourceApplication.empty() ? L"net.jopxp" : n.sourceApplication);
    if (!s.done()) { setError(L"importNote"); return false; }
    return true;
}

bool Store::importTag(const Tag& t) {
    if (!db_ || t.id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO tags(id,title,created_time,updated_time,user_created_time,user_updated_time) VALUES(?,?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, t.id); s.bindText(2, t.title); s.bindInt(3, t.created); s.bindInt(4, t.updated); s.bindInt(5, t.userCreated); s.bindInt(6, t.userUpdated);
    if (!s.done()) { setError(L"importTag"); return false; }
    return true;
}

bool Store::importNoteTag(const NoteTag& nt) {
    if (!db_ || nt.id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO note_tags(id,note_id,tag_id,created_time,updated_time) VALUES(?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, nt.id); s.bindText(2, nt.noteId); s.bindText(3, nt.tagId); s.bindInt(4, nt.created); s.bindInt(5, nt.updated);
    if (!s.done()) { setError(L"importNoteTag"); return false; }
    return true;
}

bool Store::importResource(const Resource& r) {
    if (!db_ || r.id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO resources(id,title,mime,filename,file_extension,size,created_time,updated_time,user_created_time,user_updated_time,blob_updated_time) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, r.id); s.bindText(2, r.title); s.bindText(3, r.mime); s.bindText(4, r.filename); s.bindText(5, r.fileExtension);
    s.bindInt(6, r.size); s.bindInt(7, r.created); s.bindInt(8, r.updated); s.bindInt(9, r.userCreated); s.bindInt(10, r.userUpdated); s.bindInt(11, r.blobUpdated);
    if (!s.done()) { setError(L"importResource"); return false; }
    // Link any notes whose body references this resource (useful after sync/import).
    Stmt q(db_, "SELECT id FROM notes WHERE instr(body, ?) > 0");
    Stmt ins(db_, "INSERT OR IGNORE INTO note_resources(id,note_id,resource_id,is_associated) VALUES(?,?,?,1)");
    if (q.ok() && ins.ok()) {
        q.bindText(1, L":/" + r.id);
        while (q.row()) {
            ins.reset();
            ins.bindText(1, newId());
            ins.bindText(2, q.text(0));
            ins.bindText(3, r.id);
            ins.done();
        }
    }
    return true;
}

bool Store::importRevision(const Revision& r) {
    if (!db_ || r.id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO revisions(id,note_id,parent_id,title,body,created_time,updated_time) VALUES(?,?,?,?,?,?,?)");
    if (!s.ok()) return false;
    s.bindText(1, r.id); s.bindText(2, r.noteId); s.bindText(3, r.parentId); s.bindText(4, r.title); s.bindText(5, r.body);
    s.bindInt(6, r.created); s.bindInt(7, r.updated);
    return s.done();
}

bool Store::removeItemRaw(int type, const std::wstring& id) {
    if (!db_ || id.empty()) return false;
    bool ok = true;
    switch (type) {
        case 1: {
            Stmt a(db_, "DELETE FROM note_tags WHERE note_id=?"); if (a.ok()) { a.bindText(1, id); a.done(); }
            Stmt b(db_, "DELETE FROM note_resources WHERE note_id=?"); if (b.ok()) { b.bindText(1, id); b.done(); }
            Stmt c(db_, "DELETE FROM revisions WHERE note_id=?"); if (c.ok()) { c.bindText(1, id); c.done(); }
            Stmt d(db_, "DELETE FROM notes WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            break;
        }
        case 2: {
            Stmt d(db_, "DELETE FROM folders WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            break;
        }
        case 4: {
            std::wstring path = resourcePath(id);
            Stmt o(db_, "DELETE FROM resource_ocr WHERE resource_id=?"); if (o.ok()) { o.bindText(1, id); o.done(); }
            Stmt a(db_, "DELETE FROM note_resources WHERE resource_id=?"); if (a.ok()) { a.bindText(1, id); a.done(); }
            Stmt d(db_, "DELETE FROM resources WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            if (ok) util::deleteFile(path);
            break;
        }
        case 5: {
            Stmt a(db_, "DELETE FROM note_tags WHERE tag_id=?"); if (a.ok()) { a.bindText(1, id); a.done(); }
            Stmt d(db_, "DELETE FROM tags WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            break;
        }
        case 6: {
            Stmt d(db_, "DELETE FROM note_tags WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            break;
        }
        case 13: {
            Stmt d(db_, "DELETE FROM revisions WHERE id=?"); if (d.ok()) { d.bindText(1, id); ok = d.done(); }
            break;
        }
        default: ok = false;
    }
    return ok;
}

std::vector<NoteTag> Store::noteTags() const {
    std::vector<NoteTag> out;
    if (!db_) return out;
    Stmt s(db_, "SELECT id,note_id,tag_id,created_time,updated_time FROM note_tags ORDER BY note_id,tag_id");
    if (!s.ok()) return out;
    while (s.row()) {
        NoteTag nt;
        nt.id = s.text(0); nt.noteId = s.text(1); nt.tagId = s.text(2); nt.created = s.i64(3); nt.updated = s.i64(4);
        out.push_back(nt);
    }
    return out;
}

// ---------------------------------------------------------- Sync bookkeeping

int64_t Store::syncTime(int type, const std::wstring& id) const {
    if (!db_) return 0;
    Stmt s(db_, "SELECT sync_time FROM sync_items WHERE item_type=? AND item_id=?");
    if (!s.ok()) return 0;
    s.bindInt(1, type); s.bindText(2, id);
    return s.row() ? s.i64(0) : 0;
}

void Store::setSyncTime(int type, const std::wstring& id, int64_t t) {
    if (!db_) return;
    Stmt s(db_, "INSERT OR REPLACE INTO sync_items(item_type,item_id,sync_time) VALUES(?,?,?)");
    if (!s.ok()) return;
    s.bindInt(1, type); s.bindText(2, id); s.bindInt(3, t); s.done();
}

void Store::clearSyncTimes() {
    exec(L"DELETE FROM sync_items;");
}

bool Store::recordDeletion(int type, const std::wstring& id, int64_t t) {
    if (!db_ || id.empty()) return false;
    Stmt s(db_, "INSERT OR REPLACE INTO sync_deleted(item_type,item_id,deleted_time) VALUES(?,?,?)");
    if (!s.ok()) { setError(L"recordDeletion"); return false; }
    s.bindInt(1, type); s.bindText(2, id); s.bindInt(3, t);
    if (!s.done()) { setError(L"recordDeletion"); return false; }
    return true;
}

void Store::clearDeletion(int type, const std::wstring& id) {
    if (!db_) return;
    Stmt s(db_, "DELETE FROM sync_deleted WHERE item_type=? AND item_id=?");
    if (!s.ok()) return;
    s.bindInt(1, type); s.bindText(2, id); s.done();
}

std::vector<Deletion> Store::deletions() const {
    std::vector<Deletion> out;
    if (!db_) return out;
    Stmt s(db_, "SELECT item_type,item_id,deleted_time FROM sync_deleted ORDER BY deleted_time ASC");
    if (!s.ok()) return out;
    while (s.row()) { Deletion d; d.type = s.integer(0); d.id = s.text(1); d.deletedTime = s.i64(2); out.push_back(d); }
    return out;
}

// ------------------------------------------------------------------- Seeding

bool Store::seedIfEmpty() {
    if (!db_) return false;
    if (countNotes(NoteQuery{}) > 0 || !folders().empty()) return false;

    std::wstring welcome = addFolder(L"Welcome", L"");
    std::wstring projects = addFolder(L"Projects", L"");
    std::wstring tagStart = addTag(L"getting-started");
    std::wstring tagWork = addTag(L"work");
    std::wstring tagPersonal = addTag(L"personal");
    std::wstring tagIdeas = addTag(L"ideas");

    // Projects notes first, so the Welcome note is at the top of "All notes".
    {
        std::wstring body =
            L"# Release checklist\n\n"
            L"Use this note to plan the next release. Tick items off in the editor or mark the note as a to-do.\n\n"
            L"- [x] Freeze the feature list\n"
            L"- [x] Write the release notes\n"
            L"- [ ] Run the Windows XP compatibility pass\n"
            L"- [ ] Tag the build and upload the installer\n"
            L"- [ ] Send the announcement\n\n"
            L"## Known issues\n\n"
            L"| Area | Status | Owner |\n"
            L"| --- | --- | --- |\n"
            L"| Printing | Open | Sam |\n"
            L"| WebDAV sync | Ready | Alex |\n\n"
            L"See the [Joplin website](https://joplinapp.org) for the open note format.\n";
        std::wstring id = createNote(projects, L"Release checklist", body);
        setNoteTags(id, { tagWork });
        setTodo(id, true);
    }
    {
        std::wstring body =
            L"## Sprint 14\n\n"
            L"**Goal:** make JopXP feel at home on older Windows.\n\n"
            L"### Done\n\n"
            L"- Native 32-bit build\n"
            L"- Notebooks, tags and favourites\n"
            L"- Markdown preview\n\n"
            L"### Next\n\n"
            L"1. Refine the note list\n"
            L"2. Add keyboard shortcuts\n"
            L"3. Test on Windows XP\n\n"
            L"> Small, native and fast beats big and slow.\n";
        std::wstring id = createNote(projects, L"Sprint notes", body);
        setNoteTags(id, { tagWork, tagIdeas });
    }
    {
        std::wstring body =
            L"# Ideas\n\n"
            L"Things to try when there is time:\n\n"
            L"- A reading view that hides the editor\n"
            L"- Notebook colours\n"
            L"- A quick switcher\n\n"
            L"---\n\n"
            L"*Capture every idea, then sort it out later.*\n";
        std::wstring id = createNote(projects, L"Ideas", body);
        setFavorite(id, true);
        setNoteTags(id, { tagIdeas, tagPersonal });
    }
    {
        std::wstring body =
            L"# Cinnamon rolls\n\n"
            L"Makes 12 rolls. Prep time 25 minutes, plus 90 minutes to rise.\n\n"
            L"## Ingredients\n\n"
            L"- 500 g plain flour\n"
            L"- 7 g dry yeast\n"
            L"- 300 ml warm milk\n"
            L"- 60 g butter\n"
            L"- 2 tbsp cinnamon\n"
            L"- 80 g brown sugar\n\n"
            L"## Method\n\n"
            L"1. Mix the flour and yeast. Add the warm milk and butter.\n"
            L"2. Knead for 8 minutes until smooth. Let it rise until doubled.\n"
            L"3. Roll out, spread with butter and cinnamon sugar, then slice.\n"
            L"4. Bake at 190 C for 22 minutes.\n\n"
            L"*Best served warm.*\n";
        std::wstring id = createNote(projects, L"Recipe: cinnamon rolls", body);
        setNoteTags(id, { tagPersonal });
    }

    // Welcome notebook: guide and reference.
    {
        std::wstring body =
            L"# Markdown quick reference\n\n"
            L"JopXP uses GitHub-flavoured Markdown. The preview on the right updates as you type.\n\n"
            L"## Text styles\n\n"
            L"Use **bold**, *italic* and ~~strikethrough~~. Write `inline code` with backticks.\n\n"
            L"## Lists\n\n"
            L"- A simple bullet\n"
            L"- Another item\n"
            L"  - A nested item\n\n"
            L"1. First step\n"
            L"2. Second step\n\n"
            L"- [ ] Open task\n"
            L"- [x] Finished task\n\n"
            L"## Links\n\n"
            L"[Joplin](https://joplinapp.org) - the project that defines the open note format.\n\n"
            L"## Code\n\n"
            L"```c\n"
            L"int main(void) {\n"
            L"    return 0;\n"
            L"}\n"
            L"```\n\n"
            L"## Quotes and tables\n\n"
            L"> A quote can set a thought apart from the rest of the note.\n\n"
            L"| Feature | Shortcut |\n"
            L"| --- | --- |\n"
            L"| New note | Ctrl+N |\n"
            L"| Search | Ctrl+F |\n"
            L"| Sync | Ctrl+Shift+S |\n\n"
            L"---\n\n"
            L"Use the toolbar above the editor to add these styles without typing the Markdown yourself.\n";
        std::wstring id = createNote(welcome, L"Markdown quick reference", body);
        setNoteTags(id, { tagStart });
    }
    {
        std::wstring body =
            L"# Welcome to JopXP\n\n"
            L"JopXP is a fast, native note-taking client for **Windows XP, Vista and 7**. It uses the same open note format as Joplin, so your notes stay portable.\n\n"
            L"## What you can do\n\n"
            L"- Write notes in **Markdown** and see the result as you type\n"
            L"- Organise notes into notebooks and tags\n"
            L"- Keep important notes in **Favorites**\n"
            L"- Turn a note into a to-do with the checkbox button\n"
            L"- Attach files and images with the paperclip button\n"
            L"- Search everything with `Ctrl+F`\n"
            L"- Sync with WebDAV or a shared folder using Joplin's open format\n\n"
            L"> Your notes are stored locally in a SQLite database. Nothing leaves this computer unless you turn on sync.\n\n"
            L"## Try it now\n\n"
            L"1. Press **Ctrl+N** to create a note.\n"
            L"2. Type a title and some Markdown.\n"
            L"3. Switch between **Editor**, **Split** and **Styled** above the editor.\n"
            L"4. Open the menu bar at the top for import, export and settings.\n\n"
            L"All notes, notebooks and tags in this demo can be edited or deleted. Use **Trash** in the sidebar to restore a deleted note.\n";
        std::wstring id = createNote(welcome, L"Welcome to JopXP", body);
        setNoteTags(id, { tagStart });
        setFavorite(id, true);
    }
    return true;
}
