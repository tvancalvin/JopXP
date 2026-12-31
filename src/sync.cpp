// JopXP - sync engine for Joplin sync targets (format version 3, plain or end-to-end encrypted).
//
// Targets:
//   folder       - a local/shared folder that is itself a Joplin sync target
//   webdav       - any WebDAV collection (Nextcloud, ownCloud, Apache, nginx, ...)
//   joplinserver - Joplin Server or Joplin Cloud (REST API with a login session)
//
// Joplin target layout (v3):
//   <32 hex id>.md          serialized items (notes, notebooks, tags, links, resources)
//   .resource/<id>          raw resource blobs
//   info.json               {"version":3,"e2ee":{"value":false,...},...}
//   .sync/version.txt
//
// End-to-end encryption follows Joplin's JED01 format: master keys live in
// info.json, items and resource blobs are encrypted while they are on the target.
// This file deliberately does not implement import/export (see interop.cpp).

#include "sync.h"
#include "crypto.h"
#include "json.h"
#include <winhttp.h>
#include <algorithm>
#include <cstdlib>
#include <cwctype>
#include <map>
#include <memory>
#include <set>

namespace {

// ---------------------------------------------------------------- small helpers

std::wstring i64w(int64_t v) { return std::to_wstring(v); }

std::wstring statusText(DWORD status) {
    switch (status) {
        case 400: return L"HTTP 400 (bad request)";
        case 401: return L"HTTP 401 (authentication failed; check user name and password)";
        case 403: return L"HTTP 403 (access denied)";
        case 404: return L"HTTP 404 (not found)";
        case 405: return L"HTTP 405 (method not allowed)";
        case 409: return L"HTTP 409 (conflict)";
        case 412: return L"HTTP 412 (precondition failed)";
        case 423: return L"HTTP 423 (locked)";
        case 500: return L"HTTP 500 (server error)";
        case 502: return L"HTTP 502 (bad gateway)";
        case 503: return L"HTTP 503 (service unavailable)";
        case 507: return L"HTTP 507 (insufficient storage)";
        default: return util::format(L"HTTP %lu", (unsigned long)status);
    }
}

std::wstring winErr(DWORD code) {
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, (LPWSTR)&buf, 0, nullptr);
    std::wstring msg;
    if (n && buf) { msg.assign(buf, n); while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n' || msg.back() == L' ')) msg.pop_back(); }
    if (buf) LocalFree(buf);
    if (msg.empty()) msg = L"network error";
    return util::format(L"%s (Windows error %lu)", msg.c_str(), (unsigned long)code);
}

bool isHex32(const std::wstring& s) {
    if (s.size() != 32) return false;
    for (wchar_t c : s) {
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) return false;
    }
    return true;
}

std::wstring idFromItemFile(const std::wstring& name) {
    if (name.size() != 35 || !util::endsWith(util::lower(name), L".md")) return L"";
    std::wstring id = util::lower(name.substr(0, 32));
    return isHex32(id) ? id : L"";
}

std::wstring normalizeLf(std::wstring s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') { if (i + 1 < s.size() && s[i + 1] == L'\n') ++i; out += L'\n'; }
        else out += s[i];
    }
    return out;
}

std::wstring singleLine(std::wstring s) {
    for (auto& c : s) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    return s;
}

std::wstring decodeXmlEntities(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'&') { out += s[i]; continue; }
        size_t semi = s.find(L';', i + 1);
        if (semi == std::wstring::npos || semi - i > 12) { out += s[i]; continue; }
        std::wstring ent = s.substr(i + 1, semi - i - 1);
        if (ent == L"amp") out += L'&';
        else if (ent == L"lt") out += L'<';
        else if (ent == L"gt") out += L'>';
        else if (ent == L"quot") out += L'"';
        else if (ent == L"apos") out += L'\'';
        else if (!ent.empty() && ent[0] == L'#') {
            long cp = 0;
            if (ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X')) cp = wcstol(ent.c_str() + 2, nullptr, 16);
            else cp = wcstol(ent.c_str() + 1, nullptr, 10);
            if (cp > 0 && cp <= 0x10FFFF) {
                if (cp <= 0xFFFF) out += (wchar_t)cp;
                else { cp -= 0x10000; out += (wchar_t)(0xD800 + (cp >> 10)); out += (wchar_t)(0xDC00 + (cp & 0x3FF)); }
            }
        } else { out += s[i]; continue; }
        i = semi;
    }
    return out;
}

// ------------------------------------------------------- Joplin item serialization

void addProp(std::wstring& out, const wchar_t* key, const std::wstring& raw) {
    std::wstring v;
    v.reserve(raw.size() + 8);
    for (wchar_t c : raw) {
        if (c == L'\\') v += L"\\\\";
        else if (c == L'\n') v += L"\\n";
        else if (c == L'\r') v += L"\\r";
        else v += c;
    }
    out += key; out += L": "; out += v; out += L'\n';
}

std::wstring unescapeProp(const std::wstring& v) {
    std::wstring out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == L'\\' && i + 1 < v.size()) {
            wchar_t n = v[i + 1];
            if (n == L'n') { out += L'\n'; ++i; continue; }
            if (n == L'r') { out += L'\r'; ++i; continue; }
            if (n == L'\\') { out += L'\\'; ++i; continue; }
        }
        out += v[i];
    }
    return out;
}

std::wstring serializeNote(const Note& n) {
    std::wstring title = singleLine(n.title);
    std::wstring body = normalizeLf(n.body);
    std::wstring out = title;
    if (!body.empty()) out += L"\n\n" + body;
    out += L"\n\n";
    std::wstring p;
    addProp(p, L"id", n.id);
    addProp(p, L"parent_id", n.parentId);
    addProp(p, L"created_time", util::isoTime(n.created));
    addProp(p, L"updated_time", util::isoTime(n.updated));
    addProp(p, L"user_created_time", util::isoTime(n.userCreated ? n.userCreated : n.created));
    addProp(p, L"user_updated_time", util::isoTime(n.userUpdated ? n.userUpdated : n.updated));
    addProp(p, L"is_conflict", n.isConflict ? L"1" : L"0");
    addProp(p, L"is_todo", n.isTodo ? L"1" : L"0");
    addProp(p, L"todo_due", i64w(n.todoDue));
    addProp(p, L"todo_completed", i64w(n.todoCompleted));
    addProp(p, L"markup_language", i64w(n.markupLanguage));
    addProp(p, L"is_shared", L"0");
    addProp(p, L"deleted_time", i64w(n.deletedTime));
    addProp(p, L"encryption_applied", L"0");
    addProp(p, L"favorite", n.favorite ? L"1" : L"0");
    addProp(p, L"source", n.source);
    addProp(p, L"source_application", n.sourceApplication);
    addProp(p, L"type_", L"1");
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    out += p;
    return out;
}

std::wstring serializeFolder(const Folder& f) {
    std::wstring p;
    addProp(p, L"id", f.id);
    addProp(p, L"parent_id", f.parentId);
    addProp(p, L"created_time", util::isoTime(f.created));
    addProp(p, L"updated_time", util::isoTime(f.updated));
    addProp(p, L"user_created_time", util::isoTime(f.userCreated ? f.userCreated : f.created));
    addProp(p, L"user_updated_time", util::isoTime(f.userUpdated ? f.userUpdated : f.updated));
    addProp(p, L"encryption_applied", L"0");
    addProp(p, L"type_", L"2");
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    return singleLine(f.title) + L"\n\n" + p;
}

std::wstring serializeTag(const Tag& t) {
    std::wstring p;
    addProp(p, L"id", t.id);
    addProp(p, L"created_time", util::isoTime(t.created));
    addProp(p, L"updated_time", util::isoTime(t.updated));
    addProp(p, L"user_created_time", util::isoTime(t.userCreated ? t.userCreated : t.created));
    addProp(p, L"user_updated_time", util::isoTime(t.userUpdated ? t.userUpdated : t.updated));
    addProp(p, L"type_", L"5");
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    return singleLine(t.title) + L"\n\n" + p;
}

std::wstring serializeNoteTag(const NoteTag& nt) {
    std::wstring p;
    addProp(p, L"id", nt.id);
    addProp(p, L"note_id", nt.noteId);
    addProp(p, L"tag_id", nt.tagId);
    addProp(p, L"created_time", util::isoTime(nt.created));
    addProp(p, L"updated_time", util::isoTime(nt.updated));
    addProp(p, L"user_created_time", util::isoTime(nt.created));
    addProp(p, L"user_updated_time", util::isoTime(nt.updated));
    addProp(p, L"encryption_applied", L"0");
    addProp(p, L"type_", L"6");
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    return p;
}

std::wstring serializeResourceEx(const Resource& r, bool blobEncrypted) {
    std::wstring p;
    addProp(p, L"id", r.id);
    addProp(p, L"mime", r.mime);
    addProp(p, L"filename", r.filename);
    addProp(p, L"file_extension", r.fileExtension);
    addProp(p, L"size", i64w(r.size));
    addProp(p, L"created_time", util::isoTime(r.created));
    addProp(p, L"updated_time", util::isoTime(r.updated));
    addProp(p, L"user_created_time", util::isoTime(r.userCreated ? r.userCreated : r.created));
    addProp(p, L"user_updated_time", util::isoTime(r.userUpdated ? r.userUpdated : r.updated));
    addProp(p, L"blob_updated_time", util::isoTime(r.blobUpdated ? r.blobUpdated : r.updated));
    addProp(p, L"encryption_blob_encrypted", blobEncrypted ? L"1" : L"0");
    addProp(p, L"encryption_applied", L"0");
    addProp(p, L"type_", L"4");
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    return singleLine(r.title) + L"\n\n" + p;
}

std::wstring serializeResource(const Resource& r) {
    return serializeResourceEx(r, false);
}

struct ParsedItem {
    int type = 0;
    std::wstring id;
    std::wstring title;
    int64_t updated = 0;
    bool encrypted = false; // true when it was stored encrypted on the target
    Note note;
    Folder folder;
    Tag tag;
    NoteTag noteTag;
    Resource resource;
};

std::wstring prop(const std::map<std::wstring, std::wstring>& p, const wchar_t* key, const wchar_t* def = L"") {
    auto it = p.find(key);
    return it == p.end() ? std::wstring(def) : it->second;
}

bool propBool(const std::wstring& v) {
    return v == L"1" || util::lower(v) == L"true";
}

bool parseItem(const std::wstring& text, ParsedItem& out, std::wstring& err, std::map<std::wstring, std::wstring>* propsOut = nullptr) {
    out = ParsedItem();
    std::wstring norm = normalizeLf(text);
    std::vector<std::wstring> lines;
    {
        size_t start = 0;
        for (size_t i = 0; i <= norm.size(); ++i) {
            if (i == norm.size() || norm[i] == L'\n') { lines.push_back(norm.substr(start, i - start)); start = i + 1; }
        }
    }
    while (!lines.empty() && util::trim(lines.back()).empty()) lines.pop_back();
    if (lines.empty()) { err = L"item is empty"; return false; }

    int sep = -1;
    for (int i = (int)lines.size() - 1; i >= 0; --i) {
        if (util::trim(lines[i]).empty()) { sep = i; break; }
    }
    std::map<std::wstring, std::wstring> props;
    size_t propsStart = (sep >= 0) ? (size_t)sep + 1 : 0;
    for (size_t i = propsStart; i < lines.size(); ++i) {
        std::wstring line = util::trim(lines[i]);
        if (line.empty()) continue;
        size_t c = line.find(L':');
        if (c == std::wstring::npos) { err = L"invalid property line: " + line; return false; }
        std::wstring key = util::trim(line.substr(0, c));
        std::wstring val = util::trim(line.substr(c + 1));
        if (!key.empty() && key.back() != L'_') val = unescapeProp(val); // private props stay raw, like Joplin
        props[key] = val;
    }
    std::wstring typeStr = prop(props, L"type_");
    if (typeStr.empty()) { err = L"missing type_ property"; return false; }
    out.type = _wtoi(typeStr.c_str());
    if (out.type <= 0) { err = L"invalid type_ property"; return false; }
    if (propsOut) *propsOut = props;

    std::vector<std::wstring> bodyLines;
    if (sep > 0) bodyLines.assign(lines.begin(), lines.begin() + sep);
    std::wstring title = bodyLines.empty() ? L"" : bodyLines[0];
    std::wstring body;
    if (out.type == 1 && bodyLines.size() > 2) {
        for (size_t i = 2; i < bodyLines.size(); ++i) {
            if (i > 2) body += L'\n';
            body += bodyLines[i];
        }
    }
    out.title = title;

    std::wstring id = util::lower(util::trim(prop(props, L"id")));
    if (id.empty()) {
        if (out.type == 13 || (out.type != 1 && out.type != 2 && out.type != 4 && out.type != 5 && out.type != 6)) return true; // unknown type without id: skip later
        err = L"missing id property"; return false;
    }
    if (!isHex32(id)) { err = L"invalid item id: " + id; return false; }
    out.id = id;

    auto ts = [&](const wchar_t* key) -> int64_t { return util::parseIsoTime(prop(props, key)); };
    int64_t created = ts(L"created_time");
    int64_t updated = ts(L"updated_time");
    int64_t uc = ts(L"user_created_time");
    int64_t uu = ts(L"user_updated_time");
    if (!uc) uc = created;
    if (!uu) uu = updated;
    out.updated = updated;

    switch (out.type) {
        case 1: {
            Note& n = out.note;
            n.id = id; n.title = title; n.body = body;
            n.parentId = util::trim(prop(props, L"parent_id"));
            n.created = created; n.updated = updated; n.userCreated = uc; n.userUpdated = uu;
            n.isConflict = propBool(prop(props, L"is_conflict"));
            n.isTodo = propBool(prop(props, L"is_todo"));
            n.todoDue = _wtoi64(prop(props, L"todo_due", L"0").c_str());
            n.todoCompleted = _wtoi64(prop(props, L"todo_completed", L"0").c_str());
            n.markupLanguage = _wtoi(prop(props, L"markup_language", L"1").c_str());
            n.deletedTime = _wtoi64(prop(props, L"deleted_time", L"0").c_str());
            n.favorite = propBool(prop(props, L"favorite"));
            n.source = prop(props, L"source", L"");
            n.sourceApplication = prop(props, L"source_application", L"");
            if (n.source.empty()) n.source = L"jopxp";
            if (n.sourceApplication.empty()) n.sourceApplication = L"net.jopxp";
            break;
        }
        case 2: {
            Folder& f = out.folder;
            f.id = id; f.title = title.empty() ? L"Untitled notebook" : title;
            f.parentId = util::trim(prop(props, L"parent_id"));
            f.created = created; f.updated = updated; f.userCreated = uc; f.userUpdated = uu;
            break;
        }
        case 5: {
            Tag& t = out.tag;
            t.id = id; t.title = title.empty() ? L"tag" : title;
            t.created = created; t.updated = updated; t.userCreated = uc; t.userUpdated = uu;
            break;
        }
        case 6: {
            NoteTag& nt = out.noteTag;
            nt.id = id; nt.noteId = util::lower(util::trim(prop(props, L"note_id")));
            nt.tagId = util::lower(util::trim(prop(props, L"tag_id")));
            nt.created = created; nt.updated = updated;
            if (!isHex32(nt.noteId) || !isHex32(nt.tagId)) { err = L"note_tag has an invalid note_id or tag_id"; return false; }
            break;
        }
        case 4: {
            Resource& r = out.resource;
            r.id = id; r.title = title.empty() ? L"attachment" : title;
            r.mime = prop(props, L"mime");
            r.filename = prop(props, L"filename");
            r.fileExtension = util::lower(util::trim(prop(props, L"file_extension")));
            if (r.fileExtension.find(L'/') != std::wstring::npos || r.fileExtension.find(L'\\') != std::wstring::npos || r.fileExtension.find(L"..") != std::wstring::npos) {
                err = L"resource has an invalid file extension"; return false;
            }
            r.size = _wtoi64(prop(props, L"size", L"0").c_str());
            r.created = created; r.updated = updated; r.userCreated = uc; r.userUpdated = uu;
            r.blobUpdated = ts(L"blob_updated_time");
            if (!r.blobUpdated) r.blobUpdated = updated;
            break;
        }
        default:
            // Type 13 (revision) and future/unknown types are ignored by this client.
            break;
    }
    return true;
}

// ------------------------------------------------------------------ targets

struct RootEntry {
    std::wstring name;
    bool isDir = false;
};

class Target {
public:
    virtual ~Target() {}
    virtual bool checkBase(std::wstring& err) = 0;
    // get returns true on success (including notFound). Returns false on transport error.
    virtual bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) = 0;
    virtual bool put(const std::wstring& rel, const std::string& data, std::wstring& err) = 0;
    virtual bool del(const std::wstring& rel, bool& notFound, std::wstring& err) = 0;
    virtual bool mkcol(const std::wstring& rel, std::wstring& err) = 0;
    virtual bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) = 0;
    // Refresh token changed by the service (OneDrive rotation), or empty.
    virtual std::wstring rotatedRefreshToken() const { return L""; }
};

class FolderTarget : public Target {
public:
    explicit FolderTarget(const std::wstring& root) : root_(root) {}
    bool checkBase(std::wstring& err) override {
        if (root_.empty()) { err = L"No sync folder is configured."; return false; }
        if (!util::ensureDir(root_)) { err = L"Cannot create or open sync folder: " + root_; return false; }
        if (!util::dirExists(root_)) { err = L"Sync folder is not a directory: " + root_; return false; }
        return true;
    }
    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false;
        std::wstring path = util::joinPath(root_, rel);
        if (!util::fileExists(path)) { notFound = true; return true; }
        if (!util::readFile(path, out)) { err = L"Cannot read file: " + path; return false; }
        return true;
    }
    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        std::wstring path = util::joinPath(root_, rel);
        if (!util::writeFile(path, data)) { err = L"Cannot write file: " + path; return false; }
        return true;
    }
    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        std::wstring path = util::joinPath(root_, rel);
        if (!util::fileExists(path)) { notFound = true; return true; }
        if (!util::deleteFile(path)) { err = L"Cannot delete file: " + path; return false; }
        return true;
    }
    bool mkcol(const std::wstring& rel, std::wstring& err) override {
        std::wstring path = rel.empty() ? root_ : util::joinPath(root_, rel);
        if (!util::ensureDir(path)) { err = L"Cannot create folder: " + path; return false; }
        return true;
    }
    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        (void)err;
        for (const auto& d : util::listDir(root_, true)) entries.push_back({ d, true });
        for (const auto& f : util::listDir(root_, false)) entries.push_back({ f, false });
        return true;
    }
private:
    std::wstring root_;
};

struct HttpResp {
    DWORD status = 0;
    std::string body;
};
using DavResponse = HttpResp;

struct HttpUrl {
    std::wstring host, prefix;
    bool secure = false;
    INTERNET_PORT port = 80;
};

bool parseHttpUrl(const std::wstring& rawUrl, const wchar_t* label, HttpUrl& out, std::wstring& err) {
    std::wstring url = util::trim(rawUrl);
    std::wstring name = label;
    if (url.empty()) { err = L"No " + name + L" URL is configured."; return false; }
    size_t sep = url.find(L"://");
    std::wstring scheme = sep == std::wstring::npos ? L"" : util::lower(url.substr(0, sep));
    if (scheme != L"http" && scheme != L"https") { err = name + L" URL must start with http:// or https://"; return false; }
    out.secure = (scheme == L"https");
    out.port = out.secure ? 443 : 80;
    std::wstring rest = url.substr(sep + 3);
    size_t authEnd = rest.find_first_of(L"/?#");
    std::wstring authority = (authEnd == std::wstring::npos) ? rest : rest.substr(0, authEnd);
    if (authority.empty()) { err = name + L" URL has no host name."; return false; }
    if (authority[0] == L'[') {
        size_t close = authority.find(L']');
        if (close == std::wstring::npos) { err = name + L" URL has an invalid host."; return false; }
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == L':') out.port = (INTERNET_PORT)wcstol(authority.c_str() + close + 2, nullptr, 10);
    } else {
        size_t colon = authority.rfind(L':');
        if (colon != std::wstring::npos && authority.find(L':') == colon) {
            out.host = authority.substr(0, colon);
            out.port = (INTERNET_PORT)wcstol(authority.c_str() + colon + 1, nullptr, 10);
        } else {
            out.host = authority;
        }
    }
    if (out.host.empty()) { err = name + L" URL has no host name."; return false; }
    if (out.port == 0) { err = name + L" URL has an invalid port."; return false; }
    std::wstring path;
    if (authEnd != std::wstring::npos) {
        path = rest.substr(authEnd);
        size_t cut = path.find_first_of(L"?#");
        if (cut != std::wstring::npos) path.resize(cut);
    }
    if (path.empty()) path = L"/";
    if (path[0] != L'/') path = L"/" + path;
    while (path.size() > 1 && path.back() == L'/') path.pop_back();
    out.prefix = (path == L"/") ? L"" : path;
    return true;
}

bool httpExchange(const std::wstring& method, const std::wstring& path, const std::wstring& host, INTERNET_PORT port,
                  bool secure, bool allowSelfSigned, const std::wstring& headers, const std::string* body,
                  const std::wstring* serverUser, const std::wstring* serverPass, HttpResp& out, DWORD& lastErr) {
    out = HttpResp();
    lastErr = 0;
    HINTERNET hSession = WinHttpOpen(L"JopXP/0.1.0-alpha", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { lastErr = GetLastError(); return false; }
    WinHttpSetTimeouts(hSession, 15000, 15000, 20000, 30000);
    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) { lastErr = GetLastError(); WinHttpCloseHandle(hSession); return false; }
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) { lastErr = GetLastError(); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return false; }
    if (secure && allowSelfSigned) {
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                      SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    }
    if (serverUser && !serverUser->empty()) {
        WinHttpSetCredentials(hRequest, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC,
                              serverUser->c_str(), serverPass ? serverPass->c_str() : L"", nullptr);
    }
    DWORD bodyLen = body ? (DWORD)body->size() : 0;
    LPVOID bodyPtr = (body && !body->empty()) ? (LPVOID)body->data() : nullptr;
    BOOL ok = WinHttpSendRequest(hRequest, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                 headers.empty() ? 0 : (DWORD)-1L, bodyPtr, bodyLen, bodyLen, 0);
    if (ok) ok = WinHttpReceiveResponse(hRequest, nullptr);
    DWORD status = 0;
    if (ok) {
        DWORD statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            ok = FALSE;
        }
    }
    if (ok) {
        std::string data;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail)) { ok = FALSE; break; }
            if (avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(hRequest, &chunk[0], avail, &got)) { ok = FALSE; break; }
            if (got == 0) break;
            data.append(chunk.data(), got);
            if (data.size() > 512u * 1024u * 1024u) { ok = FALSE; SetLastError(ERROR_NOT_ENOUGH_MEMORY); break; }
        }
        if (ok) {
            out.status = status;
            out.body.swap(data);
        }
    }
    if (!ok) lastErr = GetLastError();
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok != FALSE;
}

class WebDavTarget : public Target {
public:
    WebDavTarget(const std::wstring& url, const std::wstring& user, const std::wstring& pass, bool allowSelfSigned)
        : username_(user), password_(pass), allowSelfSigned_(allowSelfSigned) {
        ok_ = parseUrl(url, error_);
    }
    bool valid() const { return ok_; }
    const std::wstring& configError() const { return error_; }

    bool checkBase(std::wstring& err) override {
        DavResponse r;
        if (!propfind(L"", 0, r, err)) return false;
        if (r.status == 404) { err = L"WebDAV folder not found: " + url_; return false; }
        if (r.status < 200 || r.status >= 300) { err = L"Cannot open WebDAV folder: " + statusText(r.status); return false; }
        return true;
    }

    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false; out.clear();
        DavResponse r;
        if (!request(L"GET", rel, L"", nullptr, nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = L"WebDAV GET failed for " + rel + L": " + statusText(r.status); return false; }
        out.swap(r.body);
        return true;
    }

    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        DavResponse r;
        if (!request(L"PUT", rel, L"Content-Type: application/octet-stream\r\n", &data, nullptr, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = L"WebDAV upload failed for " + rel + L": " + statusText(r.status); return false; }
        return true;
    }

    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        DavResponse r;
        if (!request(L"DELETE", rel, L"", nullptr, nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = L"WebDAV delete failed for " + rel + L": " + statusText(r.status); return false; }
        return true;
    }

    bool mkcol(const std::wstring& rel, std::wstring& err) override {
        DavResponse r;
        if (!request(L"MKCOL", rel, L"", nullptr, nullptr, r, err)) return false;
        if (r.status >= 200 && r.status < 300) return true;
        if (r.status == 405 || r.status == 301 || r.status == 302) return true; // collection already exists
        if (r.status == 409) {
            // Some servers report 409 for an existing collection. Verify.
            DavResponse v;
            std::wstring e2;
            if (propfind(rel, 0, v, e2) && v.status >= 200 && v.status < 300) return true;
        }
        err = L"WebDAV MKCOL failed for " + rel + L": " + statusText(r.status);
        return false;
    }

    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        DavResponse r;
        if (!propfind(L"", 1, r, err)) return false;
        if (r.status == 404) { err = L"WebDAV folder not found: " + url_; return false; }
        if (r.status < 200 || r.status >= 300) { err = L"Cannot list WebDAV folder: " + statusText(r.status); return false; }
        parsePropfind(util::widen(r.body), entries);
        return true;
    }

private:
    bool parseUrl(const std::wstring& url, std::wstring& err) {
        HttpUrl u;
        if (!parseHttpUrl(url, L"WebDAV", u, err)) return false;
        url_ = util::trim(url);
        host_ = u.host;
        prefix_ = u.prefix;
        secure_ = u.secure;
        port_ = u.port;
        decodedPrefix_ = util::urlDecode(prefix_);
        while (decodedPrefix_.size() > 1 && decodedPrefix_.back() == L'/') decodedPrefix_.pop_back();
        return true;
    }

    std::wstring requestPath(const std::wstring& rel) const {
        if (rel.empty()) return prefix_.empty() ? L"/" : prefix_ + L"/";
        std::wstring r = util::urlEncode(rel);
        return prefix_ + L"/" + r;
    }

    bool request(const std::wstring& method, const std::wstring& rel, const std::wstring& extraHeaders,
                 const std::string* body, const wchar_t* depthHeader, DavResponse& out, std::wstring& err) {
        std::wstring path = requestPath(rel);
        bool useServerCreds = false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            std::wstring headers = extraHeaders;
            if (depthHeader) { headers += L"Depth: "; headers += depthHeader; headers += L"\r\n"; }
            if (!username_.empty() && !useServerCreds) {
                std::string cred = util::narrow(username_) + ":" + util::narrow(password_);
                headers += L"Authorization: Basic " + util::widen(util::base64Encode(cred)) + L"\r\n";
            }
            DWORD lastErr = 0;
            bool ok = httpExchange(method, path, host_, port_, secure_, allowSelfSigned_, headers, body,
                                   useServerCreds ? &username_ : nullptr, useServerCreds ? &password_ : nullptr, out, lastErr);
            if (ok) {
                // Some servers ignore a pre-emptive Basic header and still send a challenge.
                if (out.status == 401 && !username_.empty() && !useServerCreds) { useServerCreds = true; continue; }
                return true;
            }
            if (lastErr == ERROR_WINHTTP_LOGIN_FAILURE) err = L"WebDAV authentication failed. Check user name and password.";
            else if (lastErr == ERROR_WINHTTP_NAME_NOT_RESOLVED) err = L"Cannot resolve WebDAV host " + host_ + L". Check the URL.";
            else if (lastErr == ERROR_WINHTTP_CANNOT_CONNECT || lastErr == ERROR_WINHTTP_TIMEOUT) err = L"Cannot connect to WebDAV server " + host_ + L": " + winErr(lastErr);
            else err = L"WebDAV request failed (" + method + L" " + rel + L"): " + winErr(lastErr);
            return false;
        }
        err = L"WebDAV authentication failed. Check user name and password.";
        return false;
    }

    bool propfind(const std::wstring& rel, int depth, DavResponse& out, std::wstring& err) {
        std::wstring xml = L"<?xml version=\"1.0\" encoding=\"utf-8\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getlastmodified/></d:prop></d:propfind>";
        std::string body = util::narrow(xml);
        std::wstring headers = L"Content-Type: application/xml; charset=utf-8\r\n";
        // Depth header is built by request() from depthHeader.
        if (!request(L"PROPFIND", rel, headers, &body, depth == 0 ? L"0" : L"1", out, err)) return false;
        return true;
    }

    struct XmlTag {
        bool valid = false, closing = false, selfClosing = false;
        std::wstring name;
        size_t start = 0, end = 0;
    };

    static XmlTag nextTag(const std::wstring& s, size_t pos) {
        XmlTag t;
        size_t lt = s.find(L'<', pos);
        if (lt == std::wstring::npos) return t;
        t.start = lt;
        if (lt + 1 >= s.size()) return t;
        if (s[lt + 1] == L'!' || s[lt + 1] == L'?') {
            size_t gt = s.find(L'>', lt + 2);
            if (gt == std::wstring::npos) return t;
            t.valid = true; t.end = gt + 1; t.closing = true; t.name = L"";
            return t;
        }
        size_t i = lt + 1;
        if (i < s.size() && s[i] == L'/') { t.closing = true; ++i; }
        size_t ns = i;
        while (i < s.size() && !iswspace(s[i]) && s[i] != L'>' && s[i] != L'/') ++i;
        std::wstring name = util::lower(s.substr(ns, i - ns));
        size_t colon = name.rfind(L':');
        if (colon != std::wstring::npos) name = name.substr(colon + 1);
        t.name = name;
        wchar_t quote = 0;
        while (i < s.size()) {
            wchar_t c = s[i];
            if (quote) { if (c == quote) quote = 0; ++i; continue; }
            if (c == L'"' || c == L'\'') { quote = c; ++i; continue; }
            if (c == L'>') break;
            ++i;
        }
        if (i >= s.size()) return t;
        size_t beforeGt = i;
        while (beforeGt > lt && iswspace(s[beforeGt - 1])) --beforeGt;
        t.selfClosing = beforeGt > lt && s[beforeGt - 1] == L'/';
        t.end = i + 1;
        t.valid = true;
        return t;
    }

    std::wstring normalizeHref(const std::wstring& rawHref, bool& outside) const {
        outside = false;
        std::wstring s = util::trim(rawHref);
        size_t scheme = s.find(L"://");
        if (scheme != std::wstring::npos) {
            size_t slash = s.find(L'/', scheme + 3);
            s = (slash == std::wstring::npos) ? L"/" : s.substr(slash);
        }
        s = util::urlDecode(s);
        bool relative = false;
        if (!s.empty() && s[0] != L'/') {
            relative = true;
        } else {
            std::wstring bp = decodedPrefix_;
            if (!bp.empty()) {
                if (s.size() >= bp.size() && s.compare(0, bp.size(), bp) == 0 &&
                    (s.size() == bp.size() || s[bp.size()] == L'/')) {
                    s = s.substr(bp.size());
                } else if (s + L"/" == bp) {
                    s.clear();
                } else if (s == L"/" && bp == L"/") {
                    s.clear();
                } else {
                    outside = true; return L"";
                }
            }
        }
        if (!relative) {
            while (!s.empty() && s[0] == L'/') s.erase(0, 1);
        }
        while (!s.empty() && s.back() == L'/') s.pop_back();
        return s;
    }

    void parsePropfind(const std::wstring& xml, std::vector<RootEntry>& entries) const {
        size_t pos = 0;
        bool inResp = false;
        size_t respStart = 0;
        while (pos < xml.size()) {
            XmlTag t = nextTag(xml, pos);
            if (!t.valid) break;
            pos = t.end;
            if (t.name.empty()) continue;
            if (t.name == L"response") {
                if (!t.closing && !t.selfClosing) { inResp = true; respStart = t.end; }
                else if (t.closing && inResp) {
                    std::wstring block = xml.substr(respStart, t.start - respStart);
                    inResp = false;
                    std::wstring href;
                    bool collection = false;
                    size_t bp = 0;
                    while (bp < block.size()) {
                        XmlTag bt = nextTag(block, bp);
                        if (!bt.valid) break;
                        bp = bt.end;
                        if (bt.name.empty()) continue;
                        if (bt.name == L"href" && !bt.closing) {
                            size_t gt = block.find(L'>', bt.start);
                            size_t lt = (gt == std::wstring::npos) ? std::wstring::npos : block.find(L'<', gt + 1);
                            if (gt != std::wstring::npos && lt != std::wstring::npos) href = decodeXmlEntities(block.substr(gt + 1, lt - gt - 1));
                        } else if (bt.name == L"collection" && !bt.closing) {
                            collection = true;
                        }
                    }
                    if (href.empty()) continue;
                    bool dirBySlash = util::endsWith(util::trim(href), L"/");
                    bool outside = false;
                    std::wstring rel = normalizeHref(href, outside);
                    if (outside || rel.empty()) continue;
                    if (rel.find(L'/') != std::wstring::npos) continue; // only direct children of the root
                    entries.push_back({ rel, collection || dirBySlash });
                }
            }
        }
    }

    std::wstring url_, host_, prefix_, decodedPrefix_;
    std::wstring username_, password_;
    bool allowSelfSigned_ = true, secure_ = false, ok_ = false;
    INTERNET_PORT port_ = 80;
    std::wstring error_;
};

// ------------------------------------------------------------------- info.json

struct TargetInfo {
    bool exists = false;
    int version = 0;
    bool e2ee = false;
};

static bool infoSetValue(JsonValue& info, const char* key, const JsonValue& value, bool& changed) {
    JsonValue* field = info.find(key);
    if (!field || !field->isObject()) {
        JsonValue o = JsonValue::object();
        o.set("value", value);
        o.set("updatedTime", JsonValue::number((double)util::nowMs()));
        info.set(key, o);
        changed = true;
        return true;
    }
    const JsonValue* cur = field->find("value");
    std::string curDump = cur ? cur->dump() : std::string("null");
    if (curDump != value.dump()) {
        field->set("value", value);
        field->set("updatedTime", JsonValue::number((double)util::nowMs()));
        changed = true;
    }
    return true;
}

bool skipWs(const std::wstring& s, size_t& p) { while (p < s.size() && (s[p] == L' ' || s[p] == L'\t' || s[p] == L'\n' || s[p] == L'\r')) ++p; return p < s.size(); }

bool jsonFindKey(const std::wstring& s, const wchar_t* key, size_t from, size_t& valuePos) {
    std::wstring pat = L"\"" + std::wstring(key) + L"\"";
    size_t p = s.find(pat, from);
    if (p == std::wstring::npos) return false;
    p += pat.size();
    skipWs(s, p);
    if (p >= s.size() || s[p] != L':') return false;
    ++p;
    skipWs(s, p);
    valuePos = p;
    return p < s.size();
}

bool parseInfoJson(const std::wstring& raw, TargetInfo& info, JsonValue& outJson, std::wstring& err) {
    std::string perr;
    JsonValue j = JsonValue::parse(util::narrow(raw), &perr);
    if (!j.isObject()) { err = L"info.json is not valid JSON"; return false; }
    const JsonValue* v = j.find("version");
    if (!v || !v->isNumber()) { err = L"info.json has no version field"; return false; }
    info.version = (int)v->num;
    info.e2ee = false;
    const JsonValue* e = j.find("e2ee");
    if (e) {
        if (e->isObject()) {
            const JsonValue* val = e->find("value");
            if (val && val->isBool()) info.e2ee = val->b;
        } else if (e->isBool()) {
            info.e2ee = e->b;
        }
    }
    outJson = j;
    return true;
}

// ------------------------------------------------------- Joplin Server target

bool jsonReadString(const std::wstring& s, size_t& p, std::wstring& out) {
    while (p < s.size() && iswspace(s[p])) ++p;
    if (p >= s.size() || s[p] != L'"') return false;
    ++p;
    out.clear();
    while (p < s.size()) {
        wchar_t c = s[p++];
        if (c == L'"') return true;
        if (c != L'\\') { out += c; continue; }
        if (p >= s.size()) return false;
        wchar_t e = s[p++];
        if (e == L'n') out += L'\n';
        else if (e == L'r') out += L'\r';
        else if (e == L't') out += L'\t';
        else out += e;
    }
    return false;
}

std::wstring jsonStringField(const std::wstring& raw, const wchar_t* key) {
    size_t vp = 0;
    if (!jsonFindKey(raw, key, 0, vp)) return L"";
    size_t p = vp;
    std::wstring value;
    jsonReadString(raw, p, value);
    return value;
}

std::wstring apiErrorMessage(const std::string& body) {
    return jsonStringField(util::widen(body), L"error");
}

std::wstring httpFailure(const std::wstring& prefix, DWORD status, const std::string& body) {
    std::wstring msg = apiErrorMessage(body);
    if (msg.empty()) return prefix + L": " + statusText(status);
    return prefix + L": " + msg + L" (" + util::format(L"HTTP %lu", (unsigned long)status) + L")";
}

bool parseChildrenPage(const std::string& body, std::vector<std::wstring>& names, std::wstring& cursor) {
    std::wstring raw = util::widen(body);
    names.clear();
    cursor.clear();
    size_t i = 0;
    while (i < raw.size() && iswspace(raw[i])) ++i;
    if (i >= raw.size() || raw[i] != L'{') return false;
    size_t pos = 0, vp = 0;
    while (jsonFindKey(raw, L"name", pos, vp)) {
        size_t p = vp;
        std::wstring name;
        if (jsonReadString(raw, p, name)) names.push_back(name);
        pos = vp + 1;
    }
    size_t cp = 0;
    if (jsonFindKey(raw, L"cursor", cp, vp)) {
        size_t p = vp;
        jsonReadString(raw, p, cursor);
    }
    return true;
}

class JoplinServerTarget : public Target {
public:
    JoplinServerTarget(const std::wstring& url, const std::wstring& user, const std::wstring& pass, bool allowSelfSigned)
        : username_(util::trim(user)), password_(pass), allowSelfSigned_(allowSelfSigned) {
        ok_ = parseUrl(url, error_);
    }
    bool valid() const { return ok_; }
    const std::wstring& configError() const { return error_; }

    bool checkBase(std::wstring& err) override {
        if (!ok_) { err = error_; return false; }
        return !sessionId_.empty() || login(err);
    }

    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false;
        out.clear();
        Resp r;
        if (!api(L"GET", itemPath(rel) + L"/content", nullptr, L"", r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) {
            err = httpFailure(L"Joplin Server download failed for " + rel, r.status, r.body);
            return false;
        }
        out.swap(r.body);
        return true;
    }

    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        Resp r;
        if (!api(L"PUT", itemPath(rel) + L"/content", &data, L"application/octet-stream", r, err)) return false;
        if (r.status < 200 || r.status >= 300) {
            err = httpFailure(L"Joplin Server upload failed for " + rel, r.status, r.body);
            return false;
        }
        return true;
    }

    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        Resp r;
        if (!api(L"DELETE", itemPath(rel), nullptr, L"", r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) {
            err = httpFailure(L"Joplin Server delete failed for " + rel, r.status, r.body);
            return false;
        }
        return true;
    }

    bool mkcol(const std::wstring& rel, std::wstring& err) override {
        // Joplin Server has a flat item store. Names such as .resource/<id> need no folders.
        (void)rel;
        err.clear();
        return true;
    }

    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        std::wstring cursor;
        for (int page = 0; ; ++page) {
            if (page >= 100000) { err = L"Joplin Server item list is too long."; return false; }
            std::wstring path = L"api/items/root:/:/children?limit=100";
            if (!cursor.empty()) path += L"&cursor=" + util::urlEncode(cursor);
            Resp r;
            if (!api(L"GET", path, nullptr, L"", r, err)) return false;
            if (r.status < 200 || r.status >= 300) {
                err = httpFailure(L"Cannot list Joplin Server items", r.status, r.body);
                return false;
            }
            std::vector<std::wstring> names;
            std::wstring nextCursor;
            if (!parseChildrenPage(r.body, names, nextCursor)) {
                err = L"Cannot read the Joplin Server item list. Check that the URL points to a Joplin Server.";
                return false;
            }
            for (const auto& name : names) {
                if (name.empty() || util::startsWith(name, L"locks/") || util::startsWith(name, L"temp/") || util::startsWith(name, L".resource/")) continue;
                entries.push_back({ name, false });
            }
            if (nextCursor.empty()) return true;
            if (nextCursor == cursor) { err = L"Joplin Server returned the same list cursor twice."; return false; }
            cursor = nextCursor;
        }
    }

private:
    using Resp = HttpResp;

    std::wstring itemPath(const std::wstring& rel) const {
        return L"api/items/root:/" + rel + L":";
    }

    bool parseUrl(const std::wstring& raw, std::wstring& err) {
        HttpUrl u;
        if (!parseHttpUrl(raw, L"Joplin Server", u, err)) return false;
        host_ = u.host;
        prefix_ = u.prefix;
        secure_ = u.secure;
        port_ = u.port;
        return true;
    }

    bool rawRequest(const std::wstring& method, const std::wstring& path, const std::wstring& headers,
                    const std::string* body, Resp& out, std::wstring& err) {
        std::wstring fullPath = prefix_.empty() ? (L"/" + path) : (prefix_ + L"/" + path);
        DWORD lastErr = 0;
        if (httpExchange(method, fullPath, host_, port_, secure_, allowSelfSigned_, headers, body, nullptr, nullptr, out, lastErr)) return true;
        if (lastErr == ERROR_WINHTTP_NAME_NOT_RESOLVED) err = L"Cannot resolve Joplin Server host " + host_ + L". Check the URL.";
        else if (lastErr == ERROR_WINHTTP_CANNOT_CONNECT || lastErr == ERROR_WINHTTP_TIMEOUT) err = L"Cannot connect to Joplin Server " + host_ + L": " + winErr(lastErr);
        else err = L"Joplin Server request failed (" + method + L" " + path + L"): " + winErr(lastErr);
        return false;
    }

    bool login(std::wstring& err) {
        sessionId_.clear();
        if (username_.empty()) { err = L"Enter your Joplin Server email address."; return false; }
        if (password_.empty()) { err = L"Enter your Joplin Server password."; return false; }
        std::wstring json = L"{\"email\":\"" + util::jsonEscape(username_) + L"\",\"password\":\"" + util::jsonEscape(password_) + L"\"}";
        std::string body = util::narrow(json);
        Resp r;
        if (!rawRequest(L"POST", L"api/sessions", L"Content-Type: application/json\r\n", &body, r, err)) return false;
        if (r.status < 200 || r.status >= 300) {
            err = httpFailure(L"Joplin Server login failed", r.status, r.body);
            return false;
        }
        std::wstring id = jsonStringField(util::widen(r.body), L"id");
        if (id.empty()) { err = L"Joplin Server login failed: the server did not return a session."; return false; }
        sessionId_ = id;
        return true;
    }

    bool api(const std::wstring& method, const std::wstring& path, const std::string* body, const std::wstring& contentType,
             Resp& out, std::wstring& err) {
        bool retried = false;
        for (;;) {
            if (sessionId_.empty() && !login(err)) return false;
            std::wstring headers = L"X-API-MIN-VERSION: 2.6.0\r\nX-API-AUTH: " + sessionId_ + L"\r\n";
            if (!contentType.empty()) headers += L"Content-Type: " + contentType + L"\r\n";
            if (!rawRequest(method, path, headers, body, out, err)) return false;
            if ((out.status == 401 || out.status == 403) && !retried) {
                // The session may have expired. Log in again and retry once.
                retried = true;
                sessionId_.clear();
                continue;
            }
            return true;
        }
    }

    std::wstring host_, prefix_, username_, password_;
    bool allowSelfSigned_ = true, secure_ = false, ok_ = false;
    INTERNET_PORT port_ = 80;
    std::wstring error_, sessionId_;
};

// ------------------------------------------------------- shared HTTP helpers

std::wstring pctEncode(const std::wstring& s, bool keepSlash = false) {
    std::string u = util::narrow(s);
    std::wstring out;
    out.reserve(u.size() * 3);
    for (unsigned char c : u) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' || (keepSlash && c == '/')) {
            out += (wchar_t)c;
        } else {
            wchar_t b[8];
            _snwprintf(b, 7, L"%%%02X", (unsigned)c);
            out += b;
        }
    }
    return out;
}

std::string shortBody(const std::string& body, size_t maxLen = 200) {
    std::string s = body;
    for (char& c : s) if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    if (s.size() > maxLen) s = s.substr(0, maxLen) + "...";
    return s;
}

std::string sha256Hex(const std::string& data) { return util::hexEncode(crypto::sha256(data)); }

std::string jsonStringLit(const std::wstring& s) { return "\"" + util::jsonEscapeA(util::narrow(s)) + "\""; }

struct SplitUrl {
    std::wstring host, path;
    bool secure = false;
    INTERNET_PORT port = 80;
};

bool splitFullUrl(const std::wstring& rawUrl, SplitUrl& out) {
    std::wstring url = util::trim(rawUrl);
    size_t sep = url.find(L"://");
    if (sep == std::wstring::npos) return false;
    std::wstring scheme = util::lower(url.substr(0, sep));
    if (scheme != L"http" && scheme != L"https") return false;
    out.secure = (scheme == L"https");
    out.port = out.secure ? 443 : 80;
    std::wstring rest = url.substr(sep + 3);
    size_t slash = rest.find_first_of(L"/?#");
    std::wstring authority = (slash == std::wstring::npos) ? rest : rest.substr(0, slash);
    std::wstring path = (slash == std::wstring::npos) ? L"/" : rest.substr(slash);
    if (path.empty() || path[0] != L'/') path = L"/" + path;
    if (authority.empty()) return false;
    if (authority[0] == L'[') {
        size_t close = authority.find(L']');
        if (close == std::wstring::npos) return false;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == L':') out.port = (INTERNET_PORT)wcstol(authority.c_str() + close + 2, nullptr, 10);
    } else {
        size_t colon = authority.rfind(L':');
        if (colon != std::wstring::npos && authority.find(L':') == colon) {
            out.host = authority.substr(0, colon);
            out.port = (INTERNET_PORT)wcstol(authority.c_str() + colon + 1, nullptr, 10);
        } else {
            out.host = authority;
        }
    }
    if (out.host.empty() || out.port == 0) return false;
    out.path = path;
    return true;
}

std::wstring transportError(const std::wstring& what, DWORD lastErr) {
    if (lastErr == ERROR_WINHTTP_NAME_NOT_RESOLVED) return L"Cannot resolve " + what + L". Check the URL or network connection.";
    if (lastErr == ERROR_WINHTTP_CANNOT_CONNECT || lastErr == ERROR_WINHTTP_TIMEOUT) return L"Cannot connect to " + what + L": " + winErr(lastErr);
    if (lastErr == ERROR_WINHTTP_SECURE_FAILURE) return L"HTTPS certificate check failed for " + what + L". On Windows XP enable 'Allow self-signed HTTPS certificates' only for your own server.";
    return what + L" request failed: " + winErr(lastErr);
}

bool httpRequestUrl(const std::wstring& method, const std::wstring& url, const std::wstring& headers,
                    const std::string* body, bool allowSelfSigned, HttpResp& out, std::wstring& err) {
    SplitUrl u;
    if (!splitFullUrl(url, u)) { err = L"Invalid URL: " + url; return false; }
    DWORD lastErr = 0;
    if (!httpExchange(method, u.path, u.host, u.port, u.secure, allowSelfSigned, headers, body, nullptr, nullptr, out, lastErr)) {
        err = transportError(u.host, lastErr);
        return false;
    }
    return true;
}

// ------------------------------------------------------- S3-compatible target

std::vector<std::wstring> xmlBlocks(const std::wstring& xml, const std::wstring& tag) {
    std::vector<std::wstring> out;
    std::wstring open1 = L"<" + tag + L">";
    std::wstring open2 = L"<" + tag + L" ";
    size_t pos = 0;
    while (pos < xml.size()) {
        size_t a = xml.find(open1, pos);
        size_t b = xml.find(open2, pos);
        size_t start = std::min(a, b);
        if (start == std::wstring::npos) break;
        size_t gt = xml.find(L'>', start);
        if (gt == std::wstring::npos) break;
        std::wstring close = L"</" + tag + L">";
        size_t end = xml.find(close, gt + 1);
        if (end == std::wstring::npos) break;
        out.push_back(xml.substr(gt + 1, end - gt - 1));
        pos = end + close.size();
    }
    return out;
}

std::wstring xmlField(const std::wstring& block, const std::wstring& tag) {
    auto v = xmlBlocks(block, tag);
    if (v.empty()) return L"";
    return decodeXmlEntities(util::trim(v[0]));
}

class S3Target : public Target {
public:
    S3Target(const SyncConfig& cfg)
        : bucket_(util::trim(cfg.s3Bucket)), region_(util::trim(cfg.s3Region)),
          accessKey_(util::trim(cfg.s3AccessKey)), secretKey_(util::trim(cfg.s3SecretKey)),
          forcePath_(cfg.s3ForcePathStyle), allowSelfSigned_(cfg.allowSelfSigned) {
        if (!bucket_.empty() && region_.empty()) region_ = L"us-east-1";
        std::wstring endpoint = util::trim(cfg.s3Endpoint);
        if (endpoint.empty() && !region_.empty()) endpoint = L"https://s3." + region_ + L".amazonaws.com";
        if (!endpoint.empty()) ok_ = parseHttpUrl(endpoint, L"S3 endpoint", endpoint_, error_);
        if (ok_) {
            if (bucket_.empty()) { ok_ = false; error_ = L"Enter the S3 bucket name."; }
            else if (accessKey_.empty() || secretKey_.empty()) { ok_ = false; error_ = L"Enter the S3 access key and secret key."; }
        }
    }
    bool valid() const { return ok_; }
    const std::wstring& configError() const { return error_; }

    bool checkBase(std::wstring& err) override {
        std::vector<RootEntry> entries;
        return listRoot(entries, err);
    }

    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false; out.clear();
        HttpResp r;
        if (!request(L"GET", rel, {}, L"", nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"S3 download failed for " + rel, r); return false; }
        out.swap(r.body);
        return true;
    }

    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        HttpResp r;
        if (!request(L"PUT", rel, {}, L"Content-Type: application/octet-stream\r\n", &data, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"S3 upload failed for " + rel, r); return false; }
        return true;
    }

    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        HttpResp r;
        if (!request(L"DELETE", rel, {}, L"", nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"S3 delete failed for " + rel, r); return false; }
        return true;
    }

    bool mkcol(const std::wstring&, std::wstring&) override {
        // Object stores have no real folders. Keys such as .resource/<id> work as they are.
        return true;
    }

    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        std::wstring token;
        for (int page = 0; page < 10000; ++page) {
            std::vector<std::pair<std::wstring, std::wstring>> query;
            query.push_back({ L"list-type", L"2" });
            query.push_back({ L"delimiter", L"/" });
            query.push_back({ L"max-keys", L"1000" });
            if (!token.empty()) query.push_back({ L"continuation-token", token });
            HttpResp r;
            if (!request(L"GET", L"", query, L"", nullptr, r, err)) return false;
            if (r.status < 200 || r.status >= 300) { err = failure(L"Cannot list S3 bucket " + bucket_, r); return false; }
            std::wstring xml = util::widen(r.body);
            for (const auto& block : xmlBlocks(xml, L"Contents")) {
                std::wstring key = xmlField(block, L"Key");
                if (key.empty()) continue;
                size_t slash = key.find(L'/');
                if (slash != std::wstring::npos) continue;
                entries.push_back({ key, false });
            }
            for (const auto& block : xmlBlocks(xml, L"CommonPrefixes")) {
                std::wstring prefix = xmlField(block, L"Prefix");
                while (!prefix.empty() && prefix.back() == L'/') prefix.pop_back();
                if (!prefix.empty()) entries.push_back({ prefix, true });
            }
            bool truncated = util::lower(xmlField(xml, L"IsTruncated")) == L"true";
            if (!truncated) break;
            token = xmlField(xml, L"NextContinuationToken");
            if (token.empty()) break;
        }
        return true;
    }

private:
    std::wstring failure(const std::wstring& prefix, const HttpResp& r) const {
        std::wstring msg = xmlField(util::widen(r.body), L"Message");
        if (!msg.empty()) return prefix + L": " + msg + L" (" + statusText(r.status) + L")";
        return prefix + L": " + statusText(r.status);
    }

    bool request(const std::wstring& method, const std::wstring& rel,
                 std::vector<std::pair<std::wstring, std::wstring>> query,
                 const std::wstring& extraHeaders, const std::string* body, HttpResp& out, std::wstring& err) {
        // Resolve the endpoint and host once per request (endpoint_ is fixed).
        std::wstring hostName = endpoint_.host;
        std::wstring basePath = endpoint_.prefix;
        if (forcePath_) {
            basePath += L"/" + pctEncode(bucket_);
        } else {
            hostName = bucket_ + L"." + hostName;
        }
        std::wstring encRel = rel.empty() ? L"" : pctEncode(rel, true);
        std::wstring uri = basePath;
        if (uri.empty()) uri = L"/";
        if (!encRel.empty()) {
            if (uri.back() != L'/') uri += L"/";
            uri += encRel;
        } else if (!forcePath_ && uri.size() > 1 && uri.back() != L'/') {
            // Virtual-host bucket root needs a trailing slash; path-style does not.
            uri += L"/";
        }
        std::sort(query.begin(), query.end());
        std::wstring queryStr;
        for (const auto& kv : query) {
            if (!queryStr.empty()) queryStr += L"&";
            queryStr += pctEncode(kv.first) + L"=" + pctEncode(kv.second);
        }

        SYSTEMTIME st;
        GetSystemTime(&st);
        std::wstring amzDate = util::format(L"%04d%02d%02dT%02d%02d%02dZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring dateStamp = amzDate.substr(0, 8);
        std::string payloadHash = sha256Hex(body ? *body : std::string());
        std::wstring hdrHost = hostName;
        bool defaultPort = (endpoint_.secure && endpoint_.port == 443) || (!endpoint_.secure && endpoint_.port == 80);
        if (!defaultPort) hdrHost += util::format(L":%u", (unsigned)endpoint_.port);
        std::string canonicalHeaders = "host:" + util::narrow(hdrHost) + "\n" +
            "x-amz-content-sha256:" + payloadHash + "\n" +
            "x-amz-date:" + util::narrow(amzDate) + "\n";
        std::string signedHeaders = "host;x-amz-content-sha256;x-amz-date";
        std::string canonicalRequest = util::narrow(method) + "\n" + util::narrow(uri) + "\n" + util::narrow(queryStr) + "\n" +
            canonicalHeaders + "\n" + signedHeaders + "\n" + payloadHash;
        std::string scope = util::narrow(dateStamp + L"/" + region_ + L"/s3/aws4_request");
        std::string stringToSign = "AWS4-HMAC-SHA256\n" + util::narrow(amzDate) + "\n" + scope + "\n" + sha256Hex(canonicalRequest);
        std::string kDate = crypto::hmacSha256("AWS4" + util::narrow(secretKey_), util::narrow(dateStamp));
        std::string kRegion = crypto::hmacSha256(kDate, util::narrow(region_));
        std::string kService = crypto::hmacSha256(kRegion, "s3");
        std::string kSigning = crypto::hmacSha256(kService, "aws4_request");
        std::string signature = util::hexEncode(crypto::hmacSha256(kSigning, stringToSign));
        std::wstring headers = L"x-amz-content-sha256: " + util::widen(payloadHash) + L"\r\n" +
            L"x-amz-date: " + amzDate + L"\r\n" +
            L"Authorization: AWS4-HMAC-SHA256 Credential=" + accessKey_ + L"/" + util::widen(scope) +
            L", SignedHeaders=" + util::widen(signedHeaders) + L", Signature=" + util::widen(signature) + L"\r\n" + extraHeaders;
        std::wstring path = uri;
        if (!queryStr.empty()) path += L"?" + queryStr;
        DWORD lastErr = 0;
        if (!httpExchange(method, path, hostName, endpoint_.port, endpoint_.secure, allowSelfSigned_, headers, body,
                          nullptr, nullptr, out, lastErr)) {
            err = transportError(hostName, lastErr);
            return false;
        }
        return true;
    }

    std::wstring bucket_, region_, accessKey_, secretKey_, error_;
    bool forcePath_ = true, allowSelfSigned_ = true, ok_ = false;
    HttpUrl endpoint_;
};

// ------------------------------------------------------------- Dropbox target

class DropboxTarget : public Target {
public:
    explicit DropboxTarget(const SyncConfig& cfg)
        : appKey_(util::trim(cfg.dropboxAppKey)), appSecret_(util::trim(cfg.dropboxAppSecret)),
          refreshToken_(util::trim(cfg.dropboxRefreshToken)), allowSelfSigned_(cfg.allowSelfSigned) {
        std::wstring api = cfg.dropboxApiBase.empty() ? L"https://api.dropboxapi.com" : cfg.dropboxApiBase;
        std::wstring content = cfg.dropboxContentBase.empty() ? L"https://content.dropboxapi.com" : cfg.dropboxContentBase;
        std::wstring oauth = cfg.dropboxOAuthBase.empty() ? api : cfg.dropboxOAuthBase;
        ok_ = parseHttpUrl(api, L"Dropbox API", api_, error_) &&
              parseHttpUrl(content, L"Dropbox content", content_, error_) &&
              parseHttpUrl(oauth, L"Dropbox OAuth", oauth_, error_);
        if (ok_) {
            if (appKey_.empty() || appSecret_.empty()) { ok_ = false; error_ = L"Enter the Dropbox app key and app secret."; }
            else if (refreshToken_.empty()) { ok_ = false; error_ = L"Enter the Dropbox refresh token."; }
        }
    }
    bool valid() const { return ok_; }
    const std::wstring& configError() const { return error_; }

    bool checkBase(std::wstring& err) override {
        std::vector<RootEntry> entries;
        return listRoot(entries, err);
    }

    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false; out.clear();
        std::wstring arg = L"Dropbox-API-Arg: {\"path\":" + util::widen(jsonStringLit(L"/" + rel)) + L"}\r\n";
        HttpResp r;
        if (!apiCall(L"POST", false, L"/2/files/download", arg, nullptr, r, err)) return false;
        if (r.status == 409 && r.body.find("not_found") != std::string::npos) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"Dropbox download failed for " + rel, r); return false; }
        out.swap(r.body);
        return true;
    }

    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        std::wstring arg = L"Dropbox-API-Arg: {\"path\":" + util::widen(jsonStringLit(L"/" + rel)) + L",\"mode\":\"overwrite\",\"mute\":true}\r\n";
        HttpResp r;
        if (!apiCall(L"POST", true, L"/2/files/upload", arg, &data, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"Dropbox upload failed for " + rel, r); return false; }
        return true;
    }

    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        std::string body = "{\"path\":" + jsonStringLit(L"/" + rel) + "}";
        HttpResp r;
        if (!apiCall(L"POST", false, L"/2/files/delete_v2", L"", &body, r, err)) return false;
        if (r.status == 409 && r.body.find("not_found") != std::string::npos) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"Dropbox delete failed for " + rel, r); return false; }
        return true;
    }

    bool mkcol(const std::wstring& rel, std::wstring& err) override {
        std::string body = "{\"path\":" + jsonStringLit(L"/" + rel) + "}";
        HttpResp r;
        if (!apiCall(L"POST", false, L"/2/files/create_folder_v2", L"", &body, r, err)) return false;
        if (r.status >= 200 && r.status < 300) return true;
        if (r.status == 409 && r.body.find("conflict") != std::string::npos) return true;
        err = failure(L"Dropbox folder create failed for " + rel, r);
        return false;
    }

    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        std::wstring cursor;
        bool first = true;
        for (int page = 0; page < 10000; ++page) {
            std::string body = first ? std::string("{\"path\":\"\"}") : ("{\"cursor\":" + jsonStringLit(cursor) + "}");
            std::wstring endpoint = first ? L"/2/files/list_folder" : L"/2/files/list_folder/continue";
            HttpResp r;
            if (!apiCall(L"POST", false, endpoint, L"", &body, r, err)) return false;
            if (r.status < 200 || r.status >= 300) { err = failure(L"Cannot list Dropbox folder", r); return false; }
            std::string perr;
            JsonValue j = JsonValue::parse(r.body, &perr);
            if (!j.isObject()) { err = L"Dropbox list_folder returned invalid JSON."; return false; }
            const JsonValue* arr = j.find("entries");
            if (arr && arr->isArray()) {
                for (const auto& e : arr->arr) {
                    if (!e.isObject()) continue;
                    std::wstring tag = util::widen(e.getString(".tag"));
                    std::wstring name = util::widen(e.getString("name"));
                    if (name.empty() || tag == L"deleted") continue;
                    entries.push_back({ name, tag == L"folder" });
                }
            }
            bool more = j.getBool("has_more", false);
            if (!more) break;
            cursor = util::widen(j.getString("cursor"));
            if (cursor.empty()) break;
            first = false;
        }
        return true;
    }

private:
    std::wstring failure(const std::wstring& prefix, const HttpResp& r) const {
        std::wstring raw = util::widen(r.body);
        std::wstring summary = jsonStringField(raw, L"error_summary");
        if (summary.empty()) summary = util::widen(shortBody(r.body));
        if (summary.empty()) return prefix + L": " + statusText(r.status);
        return prefix + L": " + util::widen(shortBody(util::narrow(summary), 160)) + L" (" + util::format(L"HTTP %lu", (unsigned long)r.status) + L")";
    }

    bool refreshAccess(std::wstring& err) {
        ULONGLONG now = (ULONGLONG)GetTickCount();
        if (!accessToken_.empty() && now < tokenExpiry_) return true;
        if (refreshToken_.empty()) { err = L"Dropbox refresh token is missing."; return false; }
        std::string form = "grant_type=refresh_token&refresh_token=" + util::narrow(pctEncode(refreshToken_)) +
            "&client_id=" + util::narrow(pctEncode(appKey_)) + "&client_secret=" + util::narrow(pctEncode(appSecret_));
        std::wstring path = (oauth_.prefix.empty() ? L"" : oauth_.prefix) + L"/oauth2/token";
        HttpResp r;
        DWORD lastErr = 0;
        std::wstring headers = L"Content-Type: application/x-www-form-urlencoded; charset=utf-8\r\n";
        if (!httpExchange(L"POST", path, oauth_.host, oauth_.port, oauth_.secure, allowSelfSigned_, headers, &form, nullptr, nullptr, r, lastErr)) {
            err = transportError(oauth_.host, lastErr);
            return false;
        }
        if (r.status < 200 || r.status >= 300) {
            err = L"Dropbox sign-in failed: " + util::widen(shortBody(r.body));
            return false;
        }
        JsonValue j = JsonValue::parse(r.body);
        accessToken_ = util::widen(j.getString("access_token"));
        if (accessToken_.empty()) { err = L"Dropbox sign-in did not return an access token."; return false; }
        int expiresIn = (int)j.getNumber("expires_in", 14400);
        tokenExpiry_ = now + (ULONGLONG)std::max(60, expiresIn - 120) * 1000ULL;
        return true;
    }

    bool apiCall(const std::wstring& method, bool content, const std::wstring& endpoint, const std::wstring& extraHeaders,
                 const std::string* body, HttpResp& out, std::wstring& err) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!refreshAccess(err)) return false;
            const HttpUrl& base = content ? content_ : api_;
            std::wstring headers = L"Authorization: Bearer " + accessToken_ + L"\r\n";
            if (content) headers += L"Content-Type: application/octet-stream\r\n";
            else headers += L"Content-Type: application/json\r\n";
            headers += extraHeaders;
            std::wstring path = (base.prefix.empty() ? L"" : base.prefix) + endpoint;
            DWORD lastErr = 0;
            if (!httpExchange(method, path, base.host, base.port, base.secure, allowSelfSigned_, headers, body, nullptr, nullptr, out, lastErr)) {
                err = transportError(base.host, lastErr);
                return false;
            }
            if (out.status == 401 && attempt == 0) { accessToken_.clear(); tokenExpiry_ = 0; continue; }
            return true;
        }
        err = L"Dropbox authentication failed.";
        return false;
    }

    std::wstring appKey_, appSecret_, refreshToken_, accessToken_, error_;
    bool allowSelfSigned_ = true, ok_ = false;
    ULONGLONG tokenExpiry_ = 0;
    HttpUrl api_, content_, oauth_;
};

// ------------------------------------------------------------- OneDrive target

class OneDriveTarget : public Target {
public:
    explicit OneDriveTarget(const SyncConfig& cfg)
        : clientId_(util::trim(cfg.oneDriveClientId)), clientSecret_(util::trim(cfg.oneDriveClientSecret)),
          refreshToken_(util::trim(cfg.oneDriveRefreshToken)), allowSelfSigned_(cfg.allowSelfSigned) {
        std::wstring graph = cfg.oneDriveGraphBase.empty() ? L"https://graph.microsoft.com" : cfg.oneDriveGraphBase;
        std::wstring auth = cfg.oneDriveAuthBase.empty() ? L"https://login.microsoftonline.com" : cfg.oneDriveAuthBase;
        ok_ = parseHttpUrl(graph, L"OneDrive Graph", graph_, error_) && parseHttpUrl(auth, L"OneDrive sign-in", auth_, error_);
        if (ok_) {
            if (clientId_.empty()) { ok_ = false; error_ = L"Enter the OneDrive client ID."; }
            else if (refreshToken_.empty()) { ok_ = false; error_ = L"Enter the OneDrive refresh token."; }
        }
    }
    bool valid() const { return ok_; }
    const std::wstring& configError() const { return error_; }
    std::wstring rotatedRefreshToken() const override { return rotatedToken_; }

    bool checkBase(std::wstring& err) override {
        std::vector<RootEntry> entries;
        return listRoot(entries, err);
    }

    bool get(const std::wstring& rel, std::string& out, bool& notFound, std::wstring& err) override {
        notFound = false; out.clear();
        if (!ensureAppDir(err)) return false;
        HttpResp r;
        if (!graphCall(L"GET", appDir_ + L"/" + pctEncode(rel, true) + L":/content", L"", nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"OneDrive download failed for " + rel, r); return false; }
        out.swap(r.body);
        return true;
    }

    bool put(const std::wstring& rel, const std::string& data, std::wstring& err) override {
        if (!ensureAppDir(err)) return false;
        std::wstring itemPath = appDir_ + L"/" + pctEncode(rel, true);
        HttpResp r;
        if (data.size() < 4u * 1024u * 1024u) {
            if (!graphCall(L"PUT", itemPath + L":/content", L"Content-Type: application/octet-stream\r\n", &data, r, err)) return false;
            if (r.status < 200 || r.status >= 300) { err = failure(L"OneDrive upload failed for " + rel, r); return false; }
            return true;
        }
        // Files of 4 MB or more use an upload session.
        std::string sessBody = "{\"item\":{\"@microsoft.graph.conflictBehavior\":\"replace\"}}";
        if (!graphCall(L"POST", itemPath + L":/createUploadSession", L"Content-Type: application/json\r\n", &sessBody, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"OneDrive upload session failed for " + rel, r); return false; }
        JsonValue sj = JsonValue::parse(r.body);
        std::wstring uploadUrl = util::widen(sj.getString("uploadUrl"));
        if (uploadUrl.empty()) { err = L"OneDrive did not return an upload URL."; return false; }
        std::wstring range = L"Content-Range: bytes 0-" + util::format(L"%d", (int)data.size() - 1) + L"/" + util::format(L"%d", (int)data.size()) + L"\r\nContent-Type: application/octet-stream\r\n";
        if (!httpRequestUrl(L"PUT", uploadUrl, range, &data, allowSelfSigned_, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"OneDrive upload failed for " + rel, r); return false; }
        return true;
    }

    bool del(const std::wstring& rel, bool& notFound, std::wstring& err) override {
        notFound = false;
        if (!ensureAppDir(err)) return false;
        HttpResp r;
        if (!graphCall(L"DELETE", appDir_ + L"/" + pctEncode(rel, true), L"", nullptr, r, err)) return false;
        if (r.status == 404) { notFound = true; return true; }
        if (r.status < 200 || r.status >= 300) { err = failure(L"OneDrive delete failed for " + rel, r); return false; }
        return true;
    }

    bool mkcol(const std::wstring& rel, std::wstring& err) override {
        if (!ensureAppDir(err)) return false;
        std::wstring name = rel, parent = appDir_;
        size_t slash = rel.rfind(L'/');
        if (slash != std::wstring::npos) { parent = appDir_ + L"/" + pctEncode(rel.substr(0, slash), true); name = rel.substr(slash + 1); }
        std::string body = "{\"name\":" + jsonStringLit(name) + ",\"folder\":{},\"@microsoft.graph.conflictBehavior\":\"fail\"}";
        HttpResp r;
        if (!graphCall(L"POST", parent + L":/children", L"Content-Type: application/json\r\n", &body, r, err)) return false;
        if ((r.status >= 200 && r.status < 300) || r.status == 409) return true;
        err = failure(L"OneDrive folder create failed for " + rel, r);
        return false;
    }

    bool listRoot(std::vector<RootEntry>& entries, std::wstring& err) override {
        entries.clear();
        if (!ensureAppDir(err)) return false;
        std::wstring path = appDir_ + L":/children?$top=1000&select=name,file,folder,fileSystemInfo";
        for (int page = 0; page < 10000; ++page) {
            HttpResp r;
            if (!graphCall(L"GET", path, L"", nullptr, r, err)) return false;
            if (r.status < 200 || r.status >= 300) { err = failure(L"Cannot list OneDrive folder", r); return false; }
            JsonValue j = JsonValue::parse(r.body);
            const JsonValue* arr = j.find("value");
            if (arr && arr->isArray()) {
                for (const auto& e : arr->arr) {
                    if (!e.isObject()) continue;
                    if (e.find("deleted")) continue;
                    std::wstring name = util::widen(e.getString("name"));
                    if (name.empty()) continue;
                    const JsonValue* folder = e.find("folder");
                    entries.push_back({ name, folder && folder->type != JsonValue::Null });
                }
            }
            std::wstring next = util::widen(j.getString("@odata.nextLink"));
            if (next.empty()) break;
            SplitUrl u;
            if (!splitFullUrl(next, u)) break;
            path = u.path;
            if (util::startsWith(path, prefixForGraph())) path = path.substr(prefixForGraph().size());
        }
        return true;
    }

private:
    std::wstring prefixForGraph() const {
        return (graph_.prefix.empty() ? L"" : graph_.prefix) + L"/v1.0";
    }

    std::wstring failure(const std::wstring& prefix, const HttpResp& r) const {
        std::wstring detail;
        JsonValue j = JsonValue::parse(r.body);
        const JsonValue* err = j.find("error");
        if (err && err->isObject()) {
            detail = util::widen(err->getString("message"));
            if (detail.empty()) detail = util::widen(err->getString("code"));
        }
        if (detail.empty()) detail = util::widen(shortBody(r.body, 160));
        if (detail.empty()) return prefix + L": " + statusText(r.status);
        return prefix + L": " + detail + L" (" + util::format(L"HTTP %lu", (unsigned long)r.status) + L")";
    }

    bool refreshAccess(std::wstring& err) {
        ULONGLONG now = (ULONGLONG)GetTickCount();
        if (!accessToken_.empty() && now < tokenExpiry_) return true;
        std::string form = "grant_type=refresh_token&refresh_token=" + util::narrow(pctEncode(refreshToken_)) +
            "&client_id=" + util::narrow(pctEncode(clientId_)) +
            "&redirect_uri=" + std::string("http%3A%2F%2Flocalhost%3A1917");
        if (!clientSecret_.empty()) form += "&client_secret=" + util::narrow(pctEncode(clientSecret_));
        std::wstring path = (auth_.prefix.empty() ? L"" : auth_.prefix) + L"/common/oauth2/v2.0/token";
        HttpResp r;
        DWORD lastErr = 0;
        if (!httpExchange(L"POST", path, auth_.host, auth_.port, auth_.secure, allowSelfSigned_,
                          L"Content-Type: application/x-www-form-urlencoded\r\n", &form, nullptr, nullptr, r, lastErr)) {
            err = transportError(auth_.host, lastErr);
            return false;
        }
        if (r.status < 200 || r.status >= 300) {
            JsonValue j = JsonValue::parse(r.body);
            std::wstring msg = util::widen(j.getString("error_description"));
            if (msg.empty()) msg = util::widen(shortBody(r.body, 200));
            err = L"OneDrive sign-in failed: " + msg;
            return false;
        }
        JsonValue j = JsonValue::parse(r.body);
        accessToken_ = util::widen(j.getString("access_token"));
        if (accessToken_.empty()) { err = L"OneDrive sign-in did not return an access token."; return false; }
        int expiresIn = (int)j.getNumber("expires_in", 3600);
        tokenExpiry_ = now + (ULONGLONG)std::max(60, expiresIn - 120) * 1000ULL;
        std::wstring newRefresh = util::widen(j.getString("refresh_token"));
        if (!newRefresh.empty() && newRefresh != refreshToken_) {
            refreshToken_ = newRefresh;
            rotatedToken_ = newRefresh;
        }
        return true;
    }

    bool graphCall(const std::wstring& method, const std::wstring& apiPath, const std::wstring& extraHeaders,
                   const std::string* body, HttpResp& out, std::wstring& err) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!refreshAccess(err)) return false;
            std::wstring headers = L"Authorization: Bearer " + accessToken_ + L"\r\n" + extraHeaders;
            std::wstring path = prefixForGraph() + apiPath;
            DWORD lastErr = 0;
            if (!httpExchange(method, path, graph_.host, graph_.port, graph_.secure, allowSelfSigned_, headers, body, nullptr, nullptr, out, lastErr)) {
                err = transportError(graph_.host, lastErr);
                return false;
            }
            if (out.status == 401 && attempt == 0) { accessToken_.clear(); tokenExpiry_ = 0; continue; }
            return true;
        }
        err = L"OneDrive authentication failed.";
        return false;
    }

    bool ensureAppDir(std::wstring& err) {
        if (!appDir_.empty()) return true;
        HttpResp r;
        if (!graphCall(L"GET", L"/me/drive", L"", nullptr, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"Cannot read OneDrive account", r); return false; }
        JsonValue dj = JsonValue::parse(r.body);
        std::wstring driveId = util::widen(dj.getString("id"));
        if (driveId.empty()) { err = L"OneDrive did not return a drive ID."; return false; }
        if (!graphCall(L"GET", L"/me/drives/" + pctEncode(driveId) + L"/special/approot", L"", nullptr, r, err)) return false;
        if (r.status < 200 || r.status >= 300) { err = failure(L"Cannot open OneDrive app folder", r); return false; }
        JsonValue aj = JsonValue::parse(r.body);
        const JsonValue* pr = aj.find("parentReference");
        std::wstring parentPath = pr && pr->isObject() ? util::widen(pr->getString("path")) : L"";
        std::wstring name = util::widen(aj.getString("name"));
        if (parentPath.empty() || name.empty()) { err = L"OneDrive did not return the app folder path."; return false; }
        appDir_ = parentPath + L"/" + name;
        return true;
    }

    std::wstring clientId_, clientSecret_, refreshToken_, rotatedToken_, accessToken_, appDir_, error_;
    bool allowSelfSigned_ = true, ok_ = false;
    ULONGLONG tokenExpiry_ = 0;
    HttpUrl graph_, auth_;
};

// ------------------------------------------------------------------- sync engine

struct LocalEntry {
    int type = 0;
    std::wstring id;
    int64_t updated = 0;
    int64_t blobUpdated = 0;
    std::wstring content;
    std::wstring blobPath;
    Note note;
    Folder folder;
    Tag tag;
    NoteTag noteTag;
    Resource resource;
};

class SyncEngine {
public:
    SyncEngine(Store& store, const SyncConfig& cfg, const SyncCallbacks& cb, Target& target)
        : store_(store), cfg_(cfg), cb_(cb), target_(target) {}

    SyncResult run();

private:
    bool cancelled() { return cb_.cancelled && cb_.cancelled(); }
    bool setupE2ee(TargetInfo& info, std::wstring& err);
    bool decryptItemContent(const std::wstring& name, const std::wstring& cipher, const ParsedItem& outer, ParsedItem& out, std::wstring& err);
    bool serializeEncryptedItem(const LocalEntry& e, const std::wstring& plainContent, std::wstring& out, std::wstring& err) const;
    void progress(const std::wstring& text) { if (cb_.progress) cb_.progress(text); }
    SyncResult fail(const std::wstring& msg) { result_.ok = false; result_.error = msg; util::logLine(L"Sync error: " + msg); return result_; }
    SyncResult cancel() { result_.cancelled = true; result_.ok = false; result_.error = L"Sync cancelled."; return result_; }

    bool readInfo(TargetInfo& info, std::wstring& err);
    bool initializeTarget(std::wstring& err);
    bool loadRemote(std::wstring& err);
    void buildLocal();
    void addLocalFromStore();
    void capturePrior();
    bool pushPhase(std::wstring& err);
    bool pushOne(int type, const std::wstring& id, std::wstring& err);
    bool uploadEntry(const LocalEntry& e, bool uploadBlob, std::wstring& err);
    void markUploaded(const LocalEntry& e);
    bool semanticallyEqual(int type, const LocalEntry& e, const ParsedItem& r) const;
    bool createConflictCopy(const Note& remoteNote, std::wstring& err);
    bool deletePhase(std::wstring& err);
    bool pullPhase(std::wstring& err);
    bool importRemoteItem(const ParsedItem& r, std::wstring& err);
    bool localItemExists(int type, const std::wstring& id) const;
    int64_t localItemUpdated(int type, const std::wstring& id) const;
    bool folderNeedsRescue(const std::wstring& id) const;
    static std::wstring itemRel(const std::wstring& id) { return id + L".md"; }

    Store& store_;
    SyncConfig cfg_;
    SyncCallbacks cb_;
    Target& target_;
    SyncResult result_;

    std::map<int, std::map<std::wstring, LocalEntry>> local_;
    std::map<int, std::map<std::wstring, ParsedItem>> remote_;
    std::map<int, std::map<std::wstring, int64_t>> prior_;
    std::map<int, std::set<std::wstring>> uploaded_;
    std::map<int, std::set<std::wstring>> queued_;
    std::vector<std::wstring> qFolder_, qTag_, qNote_, qNoteTag_, qRes_;
    std::wstring conflictsFolderId_;
    bool resourceDirReady_ = false;

    JsonValue infoJson_;
    bool encryptMode_ = false;
    std::wstring activeKeyId_;
    std::string activeKeyHex_;
    std::map<std::wstring, std::string> keyHex_;
    bool needSecondPush_ = false;
};

void SyncEngine::addLocalFromStore() {
    for (const Folder& f : store_.folders()) {
        LocalEntry e; e.type = 2; e.id = f.id; e.updated = f.updated; e.folder = f; e.content = serializeFolder(f);
        local_[2][f.id] = e;
    }
    for (const Tag& t : store_.tags()) {
        LocalEntry e; e.type = 5; e.id = t.id; e.updated = t.updated; e.tag = t; e.content = serializeTag(t);
        local_[5][t.id] = e;
    }
    for (const Note& n : store_.allNotes()) {
        LocalEntry e; e.type = 1; e.id = n.id; e.updated = n.updated; e.note = n; e.content = serializeNote(n);
        local_[1][n.id] = e;
    }
    for (const NoteTag& nt : store_.noteTags()) {
        LocalEntry e; e.type = 6; e.id = nt.id; e.updated = nt.updated; e.noteTag = nt; e.content = serializeNoteTag(nt);
        local_[6][nt.id] = e;
    }
    for (const Resource& r : store_.resources()) {
        LocalEntry e; e.type = 4; e.id = r.id; e.updated = r.updated; e.blobUpdated = r.blobUpdated ? r.blobUpdated : r.updated;
        e.resource = r; e.content = serializeResource(r);
        e.blobPath = store_.resourcePath(r);
        local_[4][r.id] = e;
    }
}

void SyncEngine::buildLocal() {
    local_.clear();
    addLocalFromStore();
}

void SyncEngine::capturePrior() {
    prior_.clear();
    for (const auto& byType : local_) {
        for (const auto& it : byType.second) prior_[byType.first][it.first] = store_.syncTime(byType.first, it.first);
    }
}

bool SyncEngine::readInfo(TargetInfo& info, std::wstring& err) {
    info = TargetInfo();
    std::string raw;
    bool notFound = false;
    if (!target_.get(L"info.json", raw, notFound, err)) return false;
    if (notFound) { info.exists = false; return true; }
    info.exists = true;
    std::wstring perr;
    if (!parseInfoJson(util::widen(raw), info, infoJson_, perr)) { err = perr; return false; }
    return true;
}

bool SyncEngine::setupE2ee(TargetInfo& info, std::wstring& err) {
    bool remote = info.e2ee;
    bool want = cfg_.e2eeEnabled;
    std::wstring pwd = cfg_.e2eePassword;
    if ((want || remote) && pwd.empty()) {
        err = L"This sync target uses end-to-end encryption. Enter the encryption password in Settings > Synchronisation.";
        return false;
    }
    keyHex_.clear();
    JsonValue* mks = infoJson_.find("masterKeys");
    if (mks && mks->isArray() && !pwd.empty()) {
        for (const auto& mk : mks->arr) {
            if (!mk.isObject()) continue;
            std::string id = util::narrow(util::lower(util::widen(mk.getString("id"))));
            int method = (int)mk.getNumber("encryption_method", 0);
            std::string content = mk.getString("content");
            if (id.size() != 32 || content.empty()) continue;
            std::wstring keyHex, derr;
            if (crypto::decryptMasterKey(method, util::narrow(pwd), content, keyHex, derr)) {
                std::string hexAscii = util::narrow(keyHex);
                std::string check = keyHex.size() % 2 == 0 ? hexAscii : std::string();
                if (!check.empty()) keyHex_[util::widen(id)] = std::move(hexAscii);
            } else {
                util::logLine(L"E2EE: cannot decrypt master key " + util::widen(id) + L": " + derr);
            }
        }
    }
    std::string activeId;
    if (const JsonValue* a = infoJson_.find("activeMasterKeyId")) {
        if (a->isObject()) activeId = a->getString("value");
        else if (a->isString()) activeId = a->str;
    }
    activeId = util::narrow(util::lower(util::widen(activeId)));

    bool changed = false;
    if (want) {
        std::wstring chosen;
        if (!activeId.empty() && keyHex_.count(util::widen(activeId))) chosen = util::widen(activeId);
        if (chosen.empty() && !keyHex_.empty()) {
            double best = -1;
            if (mks && mks->isArray()) {
                for (const auto& mk : mks->arr) {
                    std::string id = util::narrow(util::lower(util::widen(mk.getString("id"))));
                    if (!keyHex_.count(util::widen(id))) continue;
                    double t = mk.getNumber("updated_time", 0);
                    if (chosen.empty() || t > best) { best = t; chosen = util::widen(id); }
                }
            }
            if (chosen.empty()) chosen = keyHex_.begin()->first;
        }
        if (chosen.empty()) {
            if (mks && mks->isArray() && !mks->arr.empty()) {
                err = L"Cannot decrypt the encryption keys on the sync target. Check the encryption password in Settings > Synchronisation.";
                return false;
            }
            // No master key yet: create one, encrypted with the password (KeyV1).
            std::string keyBytes = crypto::randomBytes(32);
            std::string keyHex = util::hexEncode(keyBytes);
            std::string content; std::wstring eerr;
            if (!crypto::encryptMasterKey(util::narrow(pwd), keyHex, content, eerr)) {
                err = L"Cannot create an encryption key: " + eerr;
                return false;
            }
            std::wstring newId = util::uuid32();
            double now = (double)util::nowMs();
            JsonValue mk = JsonValue::object();
            mk.set("id", JsonValue::string(util::narrow(newId)));
            mk.set("created_time", JsonValue::number(now));
            mk.set("updated_time", JsonValue::number(now));
            mk.set("source_application", JsonValue::string("net.jopxp"));
            mk.set("encryption_method", JsonValue::number(8));
            mk.set("checksum", JsonValue::string(""));
            mk.set("content", JsonValue::string(content));
            mk.set("hasBeenUsed", JsonValue::boolean(false));
            if (!mks || !mks->isArray()) {
                infoJson_.set("masterKeys", JsonValue::array());
                mks = infoJson_.find("masterKeys");
            }
            mks->arr.push_back(mk);
            keyHex_[newId] = keyHex;
            chosen = newId;
            changed = true;
            util::logLine(L"E2EE: created new master key " + newId);
        }
        activeKeyId_ = chosen;
        activeKeyHex_ = keyHex_[chosen];
        encryptMode_ = true;
        infoSetValue(infoJson_, "e2ee", JsonValue::boolean(true), changed);
        infoSetValue(infoJson_, "activeMasterKeyId", JsonValue::string(util::narrow(chosen)), changed);
        info.e2ee = true;
    } else {
        encryptMode_ = false;
        if (remote) {
            infoSetValue(infoJson_, "e2ee", JsonValue::boolean(false), changed);
            infoSetValue(infoJson_, "activeMasterKeyId", JsonValue::string(""), changed);
            info.e2ee = false;
        }
    }
    if (changed) {
        std::string dumped = infoJson_.dump();
        if (!target_.put(L"info.json", dumped, err)) return false;
    }
    return true;
}

bool SyncEngine::decryptItemContent(const std::wstring& name, const std::wstring& cipher, const ParsedItem& outer, ParsedItem& out, std::wstring& err) {
    int method = 0; std::string keyId; size_t off = 0;
    std::string c = util::narrow(cipher);
    if (!crypto::parseHeader(c, method, keyId, off)) {
        err = L"Remote item " + name + L" has an invalid encryption header.";
        return false;
    }
    std::wstring keyIdW = util::widen(keyId);
    auto kit = keyHex_.find(keyIdW);
    if (kit == keyHex_.end()) {
        err = L"Item " + name + L" is encrypted with master key " + keyIdW + L", but JopXP cannot use that key. Enter the correct end-to-end encryption password in Settings > Synchronisation.";
        return false;
    }
    std::wstring plain, derr; int dm = 0; std::string dkid;
    if (!crypto::decryptText(kit->second, c, plain, dm, dkid, derr)) {
        err = L"Cannot decrypt remote item " + name + L": " + derr;
        return false;
    }
    std::wstring perr;
    if (!parseItem(plain, out, perr)) {
        err = L"Cannot parse decrypted remote item " + name + L": " + perr;
        return false;
    }
    if (out.type != outer.type) {
        err = L"Decrypted remote item " + name + L" has a different type.";
        return false;
    }
    out.updated = outer.updated;
    switch (out.type) {
        case 1: out.note.updated = outer.updated; break;
        case 2: out.folder.updated = outer.updated; break;
        case 4: out.resource.updated = outer.updated; break;
        case 5: out.tag.updated = outer.updated; break;
        case 6: out.noteTag.updated = outer.updated; break;
    }
    return true;
}

bool SyncEngine::serializeEncryptedItem(const LocalEntry& e, const std::wstring& plainContent, std::wstring& out, std::wstring& err) const {
    std::string cipher;
    if (!crypto::encryptText(10, activeKeyHex_, util::narrow(activeKeyId_), plainContent, cipher, err)) {
        err = L"Cannot encrypt item " + e.id + L": " + err;
        return false;
    }
    std::wstring p;
    addProp(p, L"id", e.id);
    if (e.type == 1) addProp(p, L"parent_id", e.note.parentId);
    else if (e.type == 2) addProp(p, L"parent_id", e.folder.parentId);
    else if (e.type == 6) { addProp(p, L"note_id", e.noteTag.noteId); addProp(p, L"tag_id", e.noteTag.tagId); }
    addProp(p, L"updated_time", util::isoTime(e.updated));
    if (e.type == 1) addProp(p, L"deleted_time", i64w(e.note.deletedTime));
    addProp(p, L"type_", i64w(e.type));
    addProp(p, L"encryption_applied", L"1");
    addProp(p, L"encryption_cipher_text", util::widen(cipher));
    while (!p.empty() && p.back() == L'\n') p.pop_back();
    out = p;
    return true;
}

bool SyncEngine::initializeTarget(std::wstring& err) {
    // Refuse to touch a folder that has Joplin items but no info.json (e.g. damaged target or old sync format).
    std::vector<RootEntry> entries;
    if (!target_.listRoot(entries, err)) return false;
    for (const auto& e : entries) {
        if (!e.isDir && !idFromItemFile(e.name).empty()) {
            err = L"The sync target contains Joplin items but no info.json. Refusing to overwrite it. Repair or empty the sync target first.";
            return false;
        }
    }
    std::string versionRaw;
    bool vNotFound = false;
    std::wstring verr;
    if (!target_.get(L".sync/version.txt", versionRaw, vNotFound, verr)) return false;
    if (!vNotFound) {
        std::wstring v = util::trim(util::widen(versionRaw));
        if (!v.empty() && v != L"3" && v != L"2") {
            err = L"This sync target uses an old or unsupported Joplin sync format (version " + v + L"). Upgrade it with Joplin desktop first.";
            return false;
        }
    }
    if (cancelled()) return false;
    if (!target_.mkcol(L".resource", err)) return false;
    if (cancelled()) return false;
    std::wstring ignore;
    target_.mkcol(L".sync", ignore);
    if (!target_.put(L".sync/version.txt", "3", err)) return false;
    if (cancelled()) return false;
    const char* info = "{\"version\":3,\"e2ee\":{\"value\":false,\"updatedTime\":0},\"activeMasterKeyId\":{\"value\":\"\",\"updatedTime\":0},\"masterKeys\":[]}";
    if (!target_.put(L"info.json", info, err)) return false;
    infoJson_ = JsonValue::parse(info);
    resourceDirReady_ = true;
    return true;
}

bool SyncEngine::loadRemote(std::wstring& err) {
    remote_.clear();
    std::vector<RootEntry> entries;
    if (!target_.listRoot(entries, err)) return false;
    int count = 0;
    for (const auto& e : entries) {
        if (e.isDir) continue;
        std::wstring id = idFromItemFile(e.name);
        if (id.empty()) continue;
        if (cancelled()) return false;
        std::string raw;
        bool notFound = false;
        if (!target_.get(e.name, raw, notFound, err)) return false;
        if (notFound) continue;
        std::map<std::wstring, std::wstring> props;
        ParsedItem outer;
        std::wstring perr;
        if (!parseItem(util::widen(raw), outer, perr, &props)) {
            err = L"Cannot parse remote item " + e.name + L": " + perr;
            return false;
        }
        if (outer.type == 13) continue; // revisions are not synchronised by JopXP
        if (outer.type != 1 && outer.type != 2 && outer.type != 4 && outer.type != 5 && outer.type != 6) continue;
        ParsedItem pi = outer;
        std::wstring cipher = prop(props, L"encryption_cipher_text");
        bool isEncrypted = propBool(prop(props, L"encryption_applied")) || !cipher.empty();
        if (isEncrypted) {
            if (cipher.empty()) {
                err = L"Remote item " + e.name + L" is marked as encrypted but has no cipher text.";
                return false;
            }
            ParsedItem dec;
            if (!decryptItemContent(e.name, cipher, outer, dec, err)) return false;
            dec.encrypted = true;
            pi = dec;
        }
        if (pi.id != id) {
            err = L"Remote item " + e.name + L" has mismatched id " + pi.id + L". The sync target may be corrupt.";
            return false;
        }
        remote_[pi.type][pi.id] = pi;
        ++count;
        if ((count % 25) == 0) progress(util::format(L"Reading sync target (%d items)...", count));
    }
    return true;
}

bool SyncEngine::localItemExists(int type, const std::wstring& id) const {
    switch (type) {
        case 1: return !store_.note(id).id.empty();
        case 2: return !store_.folder(id).id.empty();
        case 4: return !store_.resource(id).id.empty();
        case 5: return !store_.tag(id).id.empty();
        case 6: {
            for (const auto& nt : store_.noteTags()) if (nt.id == id) return true;
            return false;
        }
        default: return false;
    }
}

int64_t SyncEngine::localItemUpdated(int type, const std::wstring& id) const {
    switch (type) {
        case 1: { Note n = store_.note(id); return n.updated; }
        case 2: { Folder f = store_.folder(id); return f.updated; }
        case 4: { Resource r = store_.resource(id); return r.updated; }
        case 5: { Tag t = store_.tag(id); return t.updated; }
        case 6: {
            for (const auto& nt : store_.noteTags()) if (nt.id == id) return nt.updated;
            return 0;
        }
        default: return 0;
    }
}

bool SyncEngine::folderNeedsRescue(const std::wstring& id) const {
    // A notebook that disappeared on the target must be uploaded again if it still
    // holds notes or subnotebooks whose current version is only local (not on the
    // target yet). Otherwise those items would be left without a parent notebook.
    for (const Note& n : store_.allNotes()) {
        if (n.parentId != id || n.deletedTime > 0) continue;
        auto up = uploaded_.find(1);
        if (up != uploaded_.end() && up->second.count(n.id)) return true;
        if (n.updated > store_.syncTime(1, n.id)) return true;
    }
    for (const Folder& f : store_.folders()) {
        if (f.parentId != id) continue;
        auto up = uploaded_.find(2);
        if (up != uploaded_.end() && up->second.count(f.id)) return true;
        if (f.updated > store_.syncTime(2, f.id)) return true;
    }
    return false;
}

void SyncEngine::markUploaded(const LocalEntry& e) {
    store_.setSyncTime(e.type, e.id, e.updated);
    store_.clearDeletion(e.type, e.id);
    uploaded_[e.type].insert(e.id);
    auto it = remote_.find(e.type);
    if (it != remote_.end()) {
        auto rit = it->second.find(e.id);
        if (rit != it->second.end()) {
            rit->second.encrypted = encryptMode_;
            rit->second.updated = e.updated;
        } else {
            ParsedItem pi;
            pi.type = e.type; pi.id = e.id; pi.updated = e.updated; pi.encrypted = encryptMode_;
            it->second[e.id] = pi;
        }
    }
}

bool SyncEngine::uploadEntry(const LocalEntry& e, bool uploadBlob, std::wstring& err) {
    std::wstring content = e.content;
    if (e.type == 4 && encryptMode_) content = serializeResourceEx(e.resource, true);
    if (encryptMode_) {
        std::wstring reduced;
        if (!serializeEncryptedItem(e, content, reduced, err)) return false;
        content = reduced;
    }
    if (e.type == 4 && uploadBlob) {
        if (!resourceDirReady_) {
            std::wstring mkErr;
            if (!target_.mkcol(L".resource", mkErr)) { err = mkErr; return false; }
            resourceDirReady_ = true;
        }
        std::string blob;
        if (!util::readFile(e.blobPath, blob)) {
            err = L"Attachment file is missing on disk: " + e.resource.title + L" (" + e.id + L")";
            return false;
        }
        if (encryptMode_) {
            std::string enc; std::wstring cerr;
            if (!crypto::encryptFile(activeKeyHex_, util::narrow(activeKeyId_), blob, enc, cerr)) {
                err = L"Cannot encrypt attachment " + e.resource.title + L": " + cerr;
                return false;
            }
            blob.swap(enc);
        }
        if (!target_.put(L".resource/" + e.id, blob, err)) return false;
    }
    if (!target_.put(itemRel(e.id), util::narrow(content), err)) return false;
    return true;
}

bool SyncEngine::semanticallyEqual(int type, const LocalEntry& e, const ParsedItem& r) const {
    switch (type) {
        case 1: {
            const Note& a = e.note; const Note& b = r.note;
            return singleLine(a.title) == singleLine(b.title) &&
                   normalizeLf(a.body) == normalizeLf(b.body) &&
                   a.parentId == b.parentId && a.isTodo == b.isTodo && a.todoDue == b.todoDue &&
                   (a.todoCompleted > 0) == (b.todoCompleted > 0) && a.favorite == b.favorite &&
                   a.isConflict == b.isConflict && (a.deletedTime > 0) == (b.deletedTime > 0);
        }
        case 2: return e.folder.title == r.folder.title && e.folder.parentId == r.folder.parentId;
        case 5: return e.tag.title == r.tag.title;
        case 6: return e.noteTag.noteId == r.noteTag.noteId && e.noteTag.tagId == r.noteTag.tagId;
        case 4: {
            const Resource& a = e.resource; const Resource& b = r.resource;
            return singleLine(a.title) == singleLine(b.title) && a.mime == b.mime && a.filename == b.filename &&
                   a.fileExtension == b.fileExtension && a.size == b.size &&
                   (a.blobUpdated ? a.blobUpdated : a.updated) == (b.blobUpdated ? b.blobUpdated : b.updated);
        }
        default: return false;
    }
}

bool SyncEngine::createConflictCopy(const Note& remoteNote, std::wstring& err) {
    int64_t now = util::nowMs();
    if (conflictsFolderId_.empty() || store_.folder(conflictsFolderId_).id.empty()) {
        Folder cf;
        for (const auto& f : store_.folders()) {
            if (f.parentId.empty() && util::lower(f.title) == L"conflicts") { cf = f; break; }
        }
        if (cf.id.empty()) {
            cf.id = util::uuid32(); cf.title = L"Conflicts"; cf.parentId = L"";
            cf.created = cf.updated = cf.userCreated = cf.userUpdated = now;
            if (!store_.importFolder(cf)) { err = L"Cannot create the Conflicts notebook: " + store_.lastError(); return false; }
            LocalEntry fe; fe.type = 2; fe.id = cf.id; fe.updated = cf.updated; fe.folder = cf; fe.content = serializeFolder(cf);
            local_[2][cf.id] = fe;
            prior_[2][cf.id] = 0;
            if (!queued_[2].count(cf.id)) { queued_[2].insert(cf.id); qFolder_.push_back(cf.id); }
        }
        conflictsFolderId_ = cf.id;
    }
    Note cn = remoteNote;
    cn.id = util::uuid32();
    std::wstring title = util::trim(remoteNote.title);
    if (title.empty()) title = L"Untitled";
    cn.title = util::startsWith(title, L"Conflict: ") ? title : (L"Conflict: " + title);
    cn.parentId = conflictsFolderId_;
    cn.isConflict = true;
    cn.deletedTime = 0;
    cn.created = cn.updated = cn.userCreated = cn.userUpdated = now;
    cn.source = L"jopxp"; cn.sourceApplication = L"net.jopxp";
    if (!store_.importNote(cn)) { err = L"Cannot create a conflict copy: " + store_.lastError(); return false; }
    store_.syncNoteResources(cn.id);
    LocalEntry ne; ne.type = 1; ne.id = cn.id; ne.updated = cn.updated; ne.note = cn; ne.content = serializeNote(cn);
    local_[1][cn.id] = ne;
    prior_[1][cn.id] = 0;
    if (!queued_[1].count(cn.id)) { queued_[1].insert(cn.id); qNote_.push_back(cn.id); }
    util::logLine(L"Sync conflict: saved remote version of note '" + title + L"' as conflict copy " + cn.id);
    return true;
}

bool SyncEngine::pushOne(int type, const std::wstring& id, std::wstring& err) {
    auto lit = local_[type].find(id);
    if (lit == local_[type].end()) return true;
    LocalEntry e = lit->second;
    int64_t st = 0;
    {
        auto pit = prior_[type].find(id);
        if (pit != prior_[type].end()) st = pit->second;
    }
    auto rit = remote_[type].find(id);
    bool needEncode = (rit != remote_[type].end()) && (rit->second.encrypted != encryptMode_);
    bool localChanged = (st == 0) || e.updated > st;
    if (!localChanged && !needEncode) return true;

    if (rit == remote_[type].end()) {
        if (cancelled()) return false;
        bool uploadBlob = (type == 4) && (st == 0 || e.blobUpdated > st);
        if (!uploadEntry(e, uploadBlob, err)) return false;
        markUploaded(e);
        ++result_.uploaded;
        return true;
    }

    const ParsedItem& ri = rit->second;
    bool remoteChanged = (st == 0) || ri.updated > st;
    if (!remoteChanged) {
        if (cancelled()) return false;
        bool uploadBlob = (type == 4) && (st == 0 || e.blobUpdated > st || needEncode);
        if (!uploadEntry(e, uploadBlob, err)) return false;
        markUploaded(e);
        ++result_.uploaded;
        return true;
    }

    if (semanticallyEqual(type, e, ri)) {
        if (needEncode) {
            if (cancelled()) return false;
            bool uploadBlob = (type == 4);
            if (!uploadEntry(e, uploadBlob, err)) return false;
            int64_t nt = std::max(e.updated, ri.updated);
            markUploaded(e);
            store_.setSyncTime(type, id, nt);
            auto it2 = remote_.find(type);
            if (it2 != remote_.end()) {
                auto r2 = it2->second.find(id);
                if (r2 != it2->second.end()) r2->second.updated = nt;
            }
            ++result_.uploaded;
            return true;
        }
        int64_t nt = std::max(e.updated, ri.updated);
        store_.setSyncTime(type, id, nt);
        store_.clearDeletion(type, id);
        uploaded_[type].insert(id);
        return true;
    }

    // Both sides changed since the last sync.
    if (type == 1) {
        if (!createConflictCopy(ri.note, err)) return false;
        if (cancelled()) return false;
        if (!uploadEntry(e, false, err)) return false;
        markUploaded(e);
        ++result_.uploaded;
        ++result_.conflicts;
        return true;
    }
    if (e.updated >= ri.updated) {
        if (cancelled()) return false;
        bool uploadBlob = (type == 4) && (st == 0 || e.blobUpdated > st || needEncode);
        if (!uploadEntry(e, uploadBlob, err)) return false;
        markUploaded(e);
        ++result_.uploaded;
        ++result_.conflicts;
    } else {
        // The remote version is newer; the pull phase will apply it.
        ++result_.conflicts;
    }
    return true;
}

bool SyncEngine::pushPhase(std::wstring& err) {
    qFolder_.clear(); qTag_.clear(); qNote_.clear(); qNoteTag_.clear(); qRes_.clear();
    queued_.clear();
    for (const auto& it : local_[2]) if (!queued_[2].count(it.first)) { queued_[2].insert(it.first); qFolder_.push_back(it.first); }
    for (const auto& it : local_[5]) if (!queued_[5].count(it.first)) { queued_[5].insert(it.first); qTag_.push_back(it.first); }
    for (const auto& it : local_[1]) if (!queued_[1].count(it.first)) { queued_[1].insert(it.first); qNote_.push_back(it.first); }
    for (const auto& it : local_[6]) if (!queued_[6].count(it.first)) { queued_[6].insert(it.first); qNoteTag_.push_back(it.first); }
    for (const auto& it : local_[4]) if (!queued_[4].count(it.first)) { queued_[4].insert(it.first); qRes_.push_back(it.first); }

    progress(L"Uploading changes...");
    size_t i = 0;
    while (i < qFolder_.size()) { if (cancelled()) return false; if (!pushOne(2, qFolder_[i++], err)) return false; }
    i = 0;
    while (i < qTag_.size()) { if (cancelled()) return false; if (!pushOne(5, qTag_[i++], err)) return false; }
    // Notes may create a "Conflicts" notebook and conflict copies during this loop.
    size_t foldersBeforeNotes = qFolder_.size();
    i = 0;
    while (i < qNote_.size()) { if (cancelled()) return false; if (!pushOne(1, qNote_[i++], err)) return false; }
    // Push only notebooks created by the note pass, not the ones already pushed above.
    i = foldersBeforeNotes;
    while (i < qFolder_.size()) { if (cancelled()) return false; if (!pushOne(2, qFolder_[i++], err)) return false; }
    i = 0;
    while (i < qNoteTag_.size()) { if (cancelled()) return false; if (!pushOne(6, qNoteTag_[i++], err)) return false; }
    i = 0;
    while (i < qRes_.size()) {
        if (cancelled()) return false;
        if (!pushOne(4, qRes_[i++], err)) return false;
    }
    return true;
}

bool SyncEngine::deletePhase(std::wstring& err) {
    std::vector<Deletion> dels = store_.deletions();
    if (dels.empty()) return true;
    progress(L"Deleting items removed locally...");
    for (const Deletion& d : dels) {
        if (cancelled()) return false;
        int type = d.type;
        if (type != 1 && type != 2 && type != 4 && type != 5 && type != 6) continue;
        auto& rm = remote_[type];
        auto rit = rm.find(d.id);
        if (rit != rm.end()) {
            if (rit->second.updated <= d.deletedTime) {
                bool nf = false;
                if (!target_.del(itemRel(d.id), nf, err)) return false;
                if (type == 4) {
                    bool nfBlob = false;
                    std::wstring blobErr;
                    if (!target_.del(L".resource/" + d.id, nfBlob, blobErr)) return false;
                }
                rm.erase(rit);
                uploaded_[type].erase(d.id);
                store_.clearDeletion(type, d.id);
                store_.setSyncTime(type, d.id, 0);
                ++result_.deletedRemote;
            } else {
                // Remote changed after the local delete. Let the remote version win.
                store_.clearDeletion(type, d.id);
                uploaded_[type].erase(d.id);
            }
        } else {
            store_.clearDeletion(type, d.id);
            store_.setSyncTime(type, d.id, 0);
        }
    }
    return true;
}

bool SyncEngine::importRemoteItem(const ParsedItem& r, std::wstring& err) {
    switch (r.type) {
        case 2:
            if (!store_.importFolder(r.folder)) { err = L"Cannot import notebook: " + store_.lastError(); return false; }
            return true;
        case 5:
            if (!store_.importTag(r.tag)) { err = L"Cannot import tag: " + store_.lastError(); return false; }
            return true;
        case 1:
            if (!store_.importNote(r.note)) { err = L"Cannot import note: " + store_.lastError(); return false; }
            store_.syncNoteResources(r.note.id);
            return true;
        case 6:
            if (!store_.importNoteTag(r.noteTag)) { err = L"Cannot import tag link: " + store_.lastError(); return false; }
            return true;
        case 4: {
            Resource res = r.resource;
            std::wstring blobPath = store_.resourcePath(res);
            if (res.title.empty()) res.title = L"attachment";
            std::string blob;
            bool notFound = false;
            if (!target_.get(L".resource/" + res.id, blob, notFound, err)) return false;
            if (notFound) {
                err = L"Attachment data is missing on the sync target: " + res.title + L" (" + res.id + L")";
                return false;
            }
            int bm = 0; std::string bkid; size_t boff = 0;
            if (crypto::parseHeader(blob, bm, bkid, boff)) {
                auto kit = keyHex_.find(util::widen(bkid));
                if (kit == keyHex_.end()) {
                    err = L"Attachment " + res.title + L" is encrypted with master key " + util::widen(bkid) + L", but JopXP cannot use that key. Enter the correct end-to-end encryption password in Settings > Synchronisation.";
                    return false;
                }
                std::string bin; int dm = 0; std::string dkid; std::wstring derr;
                if (!crypto::decryptFile(kit->second, blob, bin, dm, dkid, derr)) {
                    err = L"Cannot decrypt attachment " + res.title + L": " + derr;
                    return false;
                }
                blob.swap(bin);
            }
            if (!util::writeFile(blobPath, blob)) {
                err = L"Cannot write attachment: " + blobPath;
                return false;
            }
            if (res.size == 0) res.size = (int64_t)blob.size();
            if (!store_.importResource(res)) { err = L"Cannot import attachment: " + store_.lastError(); return false; }
            return true;
        }
        default:
            return true;
    }
}

bool SyncEngine::pullPhase(std::wstring& err) {
    // Remote deletions: items that were synced before and are now gone from the target.
    progress(L"Checking for items removed from the sync target...");
    const int delOrder[] = { 6, 1, 4, 2, 5 };
    for (int type : delOrder) {
        auto pit = prior_.find(type);
        if (pit == prior_.end()) continue;
        std::vector<std::pair<std::wstring, int64_t>> oldItems(pit->second.begin(), pit->second.end());
        for (const auto& it : oldItems) {
            if (cancelled()) return false;
            const std::wstring& id = it.first;
            int64_t st = it.second;
            if (st <= 0) continue;
            if (remote_[type].count(id)) continue;
            if (uploaded_[type].count(id)) continue;
            if (store_.syncTime(type, id) != st) continue; // already handled
            if (!localItemExists(type, id)) { store_.setSyncTime(type, id, 0); continue; }
            int64_t lu = localItemUpdated(type, id);
            if (lu > st) continue; // local changes are newer; keep them
            if (type == 2 && folderNeedsRescue(id)) {
                // Never leave locally changed notes or subnotebooks in a notebook that no longer exists on the target.
                Folder f = store_.folder(id);
                LocalEntry fe; fe.type = 2; fe.id = f.id; fe.updated = f.updated; fe.folder = f; fe.content = serializeFolder(f);
                if (!uploadEntry(fe, false, err)) return false;
                store_.setSyncTime(2, id, std::max(st, lu));
                uploaded_[2].insert(id);
                ++result_.uploaded;
                continue;
            }
            if (!store_.removeItemRaw(type, id)) { err = L"Cannot remove deleted item locally: " + store_.lastError(); return false; }
            store_.setSyncTime(type, id, 0);
            local_[type].erase(id);
            ++result_.deletedLocal;
        }
    }

    // Remote additions and updates.
    progress(L"Downloading changes...");
    const int pullOrder[] = { 2, 5, 1, 4, 6 };
    int processed = 0;
    for (int type : pullOrder) {
        auto rtype = remote_.find(type);
        if (rtype == remote_.end()) continue;
        std::vector<std::wstring> ids;
        for (const auto& it : rtype->second) ids.push_back(it.first);
        for (const auto& id : ids) {
            if (cancelled()) return false;
            if (uploaded_[type].count(id)) continue;
            auto rit = remote_[type].find(id);
            if (rit == remote_[type].end()) continue;
            const ParsedItem& ri = rit->second;
            int64_t st = store_.syncTime(type, id);
            bool lex = localItemExists(type, id);
            if (lex) {
                int64_t lu = localItemUpdated(type, id);
                if (ri.updated <= st) continue;
                if (lu > st && lu > ri.updated) continue; // an unpushed local version is newer; keep it
            }
            if (type == 6) {
                // Ignore dangling tag links whose note or tag is not present locally.
                if (store_.note(ri.noteTag.noteId).id.empty() || store_.tag(ri.noteTag.tagId).id.empty()) {
                    store_.setSyncTime(6, id, ri.updated);
                    continue;
                }
            }
            if (!importRemoteItem(ri, err)) return false;
            if (ri.encrypted != encryptMode_) needSecondPush_ = true;
            store_.setSyncTime(type, id, ri.updated);
            ++result_.downloaded;
            ++processed;
            if ((processed % 20) == 0) progress(util::format(L"Downloading changes (%d items)...", processed));
        }
    }
    return true;
}

SyncResult SyncEngine::run() {
    result_ = SyncResult();
    encryptMode_ = false;
    needSecondPush_ = false;
    activeKeyId_.clear();
    activeKeyHex_.clear();
    keyHex_.clear();
    if (cancelled()) return cancel();
    progress(L"Checking sync target...");
    std::wstring err;
    if (!target_.checkBase(err)) return fail(err);
    if (cancelled()) return cancel();

    TargetInfo info;
    if (!readInfo(info, err)) return fail(err);
    if (!info.exists) {
        progress(L"Preparing sync target...");
        if (!initializeTarget(err)) return cancelled() ? cancel() : fail(err);
        if (cancelled()) return cancel();
        info.exists = true;
        info.version = 3;
        info.e2ee = false;
    } else {
        if (info.version < 2 || info.version > 3) {
            if (info.version == 1) return fail(L"This sync target uses an old Joplin sync format (version 1). Open it once with Joplin desktop to upgrade it.");
            return fail(util::format(L"This sync target uses unsupported Joplin sync format version %d.", info.version));
        }
    }
    if (!setupE2ee(info, err)) return cancelled() ? cancel() : fail(err);
    if (cancelled()) return cancel();

    progress(L"Reading sync target...");
    if (!loadRemote(err)) return cancelled() ? cancel() : fail(err);
    if (cancelled()) return cancel();
    buildLocal();
    capturePrior();

    if (!pushPhase(err)) return cancelled() ? cancel() : fail(err);
    if (cancelled()) return cancel();
    if (!deletePhase(err)) return cancelled() ? cancel() : fail(err);
    if (cancelled()) return cancel();
    if (!pullPhase(err)) return cancelled() ? cancel() : fail(err);
    if (cancelled()) return cancel();
    if (needSecondPush_) {
        needSecondPush_ = false;
        buildLocal();
        if (!pushPhase(err)) return cancelled() ? cancel() : fail(err);
        if (cancelled()) return cancel();
    }

    result_.ok = true;
    progress(L"Sync complete.");
    util::logLine(util::format(L"Sync complete: uploaded=%d downloaded=%d deletedLocal=%d deletedRemote=%d conflicts=%d",
                               result_.uploaded, result_.downloaded, result_.deletedLocal, result_.deletedRemote, result_.conflicts));
    return result_;
}

} // namespace

// ---------------------------------------------------------------- public API

std::wstring SyncResult::summary() const {
    if (!ok) {
        if (cancelled) return L"Sync cancelled.";
        return error.empty() ? L"Sync failed." : error;
    }
    return util::format(L"Sync complete: %d uploaded, %d downloaded, %d deleted locally, %d deleted on target, %d conflicts.",
                        uploaded, downloaded, deletedLocal, deletedRemote, conflicts);
}

SyncResult syncWithTarget(Store& store, const SyncConfig& cfg, const SyncCallbacks& cb) {
    SyncResult res;
    std::wstring targetName = util::lower(util::trim(cfg.target));
    if (targetName.empty() || targetName == L"none") {
        res.error = L"No sync target is configured. Open Settings > Synchronisation to set one up.";
        return res;
    }
    std::unique_ptr<Target> target;
    if (targetName == L"folder" || targetName == L"localfolder" || targetName == L"filesystem") {
        if (util::trim(cfg.folderPath).empty()) {
            res.error = L"No sync folder is configured.";
            return res;
        }
        target.reset(new FolderTarget(util::trim(cfg.folderPath)));
    } else if (targetName == L"webdav") {
        std::unique_ptr<WebDavTarget> wd(new WebDavTarget(cfg.url, cfg.username, cfg.password, cfg.allowSelfSigned));
        if (!wd->valid()) { res.error = wd->configError(); return res; }
        target = std::move(wd);
    } else if (targetName == L"joplinserver" || targetName == L"joplincloud") {
        std::unique_ptr<JoplinServerTarget> js(new JoplinServerTarget(cfg.url, cfg.username, cfg.password, cfg.allowSelfSigned));
        if (!js->valid()) { res.error = js->configError(); return res; }
        target = std::move(js);
    } else if (targetName == L"s3" || targetName == L"amazon_s3") {
        std::unique_ptr<S3Target> s3(new S3Target(cfg));
        if (!s3->valid()) { res.error = s3->configError(); return res; }
        target = std::move(s3);
    } else if (targetName == L"dropbox") {
        std::unique_ptr<DropboxTarget> dbx(new DropboxTarget(cfg));
        if (!dbx->valid()) { res.error = dbx->configError(); return res; }
        target = std::move(dbx);
    } else if (targetName == L"onedrive") {
        std::unique_ptr<OneDriveTarget> od(new OneDriveTarget(cfg));
        if (!od->valid()) { res.error = od->configError(); return res; }
        target = std::move(od);
    } else {
        res.error = L"Unsupported sync target: " + cfg.target;
        return res;
    }
    if (cb.cancelled && cb.cancelled()) { res.cancelled = true; res.error = L"Sync cancelled."; return res; }
    SyncEngine engine(store, cfg, cb, *target);
    SyncResult out = engine.run();
    out.rotatedRefreshToken = target->rotatedRefreshToken();
    return out;
}

bool syncTargetConfigured(const SyncConfig& cfg) {
    std::wstring t = util::lower(util::trim(cfg.target));
    if (t == L"webdav") return !util::trim(cfg.url).empty();
    if (t == L"joplinserver" || t == L"joplincloud") return !util::trim(cfg.url).empty() && !util::trim(cfg.username).empty();
    if (t == L"folder" || t == L"localfolder" || t == L"filesystem") return !util::trim(cfg.folderPath).empty();
    if (t == L"s3" || t == L"amazon_s3") return !util::trim(cfg.s3Bucket).empty() && !util::trim(cfg.s3AccessKey).empty() && !util::trim(cfg.s3SecretKey).empty();
    if (t == L"dropbox") return !util::trim(cfg.dropboxAppKey).empty() && !util::trim(cfg.dropboxAppSecret).empty() && !util::trim(cfg.dropboxRefreshToken).empty();
    if (t == L"onedrive") return !util::trim(cfg.oneDriveClientId).empty() && !util::trim(cfg.oneDriveRefreshToken).empty();
    return false;
}

bool testWebDav(const SyncConfig& cfg, std::wstring& error) {
    error.clear();
    WebDavTarget wd(cfg.url, cfg.username, cfg.password, cfg.allowSelfSigned);
    if (!wd.valid()) { error = wd.configError(); return false; }
    return wd.checkBase(error);
}

bool testJoplinServer(const SyncConfig& cfg, std::wstring& error) {
    error.clear();
    JoplinServerTarget js(cfg.url, cfg.username, cfg.password, cfg.allowSelfSigned);
    if (!js.valid()) { error = js.configError(); return false; }
    if (!js.checkBase(error)) return false;
    // Also check that the item API works. A new account has no info.json yet.
    std::string raw;
    bool notFound = false;
    return js.get(L"info.json", raw, notFound, error);
}

bool testS3(const SyncConfig& cfg, std::wstring& error) {
    error.clear();
    S3Target s3(cfg);
    if (!s3.valid()) { error = s3.configError(); return false; }
    return s3.checkBase(error);
}

bool testDropbox(const SyncConfig& cfg, std::wstring& error) {
    error.clear();
    DropboxTarget dbx(cfg);
    if (!dbx.valid()) { error = dbx.configError(); return false; }
    return dbx.checkBase(error);
}

bool testOneDrive(const SyncConfig& cfg, std::wstring& error) {
    error.clear();
    OneDriveTarget od(cfg);
    if (!od.valid()) { error = od.configError(); return false; }
    return od.checkBase(error);
}
