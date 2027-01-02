// JopXP - Joplin JEX / RAW / Markdown / HTML import and export.
// This file implements the import/export half of sync.h. The sync engine lives in sync.cpp.
#include "sync.h"
#include "markdown.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>

namespace {

struct RawFile {
    std::wstring name;
    std::string data;
};

struct RawItem {
    int type = 0;
    std::wstring title;
    std::wstring body;
    std::map<std::wstring, std::wstring> props;
};

struct IdMaps {
    std::unordered_map<std::wstring, std::wstring> folders, tags, notes, resources;
};

const std::wstring kExportMarker = L"<!-- jopxp-export-index -->";

// ---------------------------------------------------------------- text utils

std::wstring normalizeNewlines(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        wchar_t c = in[i];
        if (c == L'\r') {
            if (i + 1 < in.size() && in[i + 1] == L'\n') ++i;
            out += L'\n';
        } else out += c;
    }
    return out;
}

std::wstring unescapeProp(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t n = s[i + 1];
            if (n == L'n') { out += L'\n'; ++i; continue; }
            if (n == L'r') { out += L'\r'; ++i; continue; }
            if (n == L'\\') { out += L'\\'; ++i; continue; }
            out += L'\\';
            out += n;
            ++i;
            continue;
        }
        out += s[i];
    }
    return out;
}

std::wstring escapeProp(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') out += L"\\r";
        else out += c;
    }
    return out;
}

bool endsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    if (suffix.size() > s.size()) return false;
    const size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        wchar_t a = s[off + i], b = suffix[i];
        if (a >= L'A' && a <= L'Z') a = (wchar_t)(a + 32);
        if (b >= L'A' && b <= L'Z') b = (wchar_t)(b + 32);
        if (a != b) return false;
    }
    return true;
}

std::wstring trimQuotes(const std::wstring& in) {
    std::wstring s = util::trim(in);
    if (s.size() >= 2 && ((s.front() == L'"' && s.back() == L'"') || (s.front() == L'\'' && s.back() == L'\''))) {
        wchar_t q = s.front();
        std::wstring out;
        for (size_t i = 1; i + 1 < s.size(); ++i) {
            wchar_t c = s[i];
            if (q == L'\'' && c == L'\'' && i + 2 < s.size() && s[i + 1] == L'\'') { out += L'\''; ++i; continue; }
            if (q == L'"' && c == L'\\' && i + 2 < s.size()) {
                wchar_t n = s[i + 1];
                if (n == L'n') { out += L'\n'; ++i; continue; }
                if (n == L'r') { out += L'\r'; ++i; continue; }
                if (n == L't') { out += L'\t'; ++i; continue; }
                if (n == L'\\' || n == L'"') { out += n; ++i; continue; }
                if (n == L'u' && i + 5 < s.size()) {
                    unsigned v = 0;
                    bool hex = true;
                    for (size_t j = 2; j <= 5; ++j) {
                        wchar_t h = s[i + j];
                        int d = (h >= L'0' && h <= L'9') ? h - L'0' :
                                (h >= L'a' && h <= L'f') ? h - L'a' + 10 :
                                (h >= L'A' && h <= L'F') ? h - L'A' + 10 : -1;
                        if (d < 0) { hex = false; break; }
                        v = v * 16u + (unsigned)d;
                    }
                    if (hex) { out += (wchar_t)v; i += 5; continue; }
                }
            }
            out += c;
        }
        return out;
    }
    return s;
}

std::wstring yamlQuote(const std::wstring& s) {
    std::wstring out = L"\"";
    for (wchar_t c : s) {
        switch (c) {
            case L'"': out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': out += L"\\r"; break;
            case L'\t': out += L"\\t"; break;
            default:
                if (c < 0x20) out += util::format(L"\\u%04x", (unsigned)c);
                else out += c;
        }
    }
    out += L"\"";
    return out;
}

std::wstring sanitizeFileBase(const std::wstring& in, size_t maxLen = 64) {
    size_t start = 0;
    while (start < in.size() && in[start] == L' ') ++start;
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = start; i < in.size(); ++i) {
        wchar_t c = in[i];
        if (c < 0x20 || c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*')
            out += L'_';
        else out += c;
    }
    // Trim trailing spaces and dots (Windows does not allow them).
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    if (out.size() > maxLen) {
        out.resize(maxLen);
        if (!out.empty() && out.back() >= 0xD800 && out.back() <= 0xDBFF) out.pop_back();
        while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    }
    if (out.empty()) out = L"Untitled";
    std::wstring stem = util::upper(out.substr(0, out.find(L'.')));
    static const wchar_t* reserved[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
                                         L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9" };
    for (const wchar_t* r : reserved) if (stem == r) { out = L"_" + out; break; }
    return out;
}

std::wstring asciiSlug(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size());
    for (wchar_t c : in) {
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_') out += c;
        else if (c == L' ' || c == L'.') out += L'_';
        else if (c > 127) out += L'_';
    }
    size_t first = 0;
    while (first < out.size() && out[first] == L'_') ++first;
    if (first) out.erase(0, first);
    while (!out.empty() && out.back() == L'_') out.pop_back();
    if (out.empty()) out = L"file";
    if (out.size() > 40) out.resize(40);
    return out;
}

std::wstring uniqueFileName(std::set<std::wstring>& usedLower, const std::wstring& base, const std::wstring& ext) {
    std::wstring candidate = base + ext;
    int n = 2;
    while (usedLower.count(util::lower(candidate))) {
        candidate = base + util::format(L" (%d)", n++) + ext;
    }
    usedLower.insert(util::lower(candidate));
    return candidate;
}

std::wstring fullPathOf(const std::wstring& path) {
    return util::absolutePath(path);
}

std::wstring resourceExportName(const Resource& r) {
    std::wstring ext = util::lower(r.fileExtension);
    if (!ext.empty() && ext[0] == L'.') ext.erase(0, 1);
    std::wstring title = r.title.empty() ? L"file" : r.title;
    if (ext.empty()) ext = util::extName(title);
    std::wstring stem = util::fileNameNoExt(title);
    std::wstring base = asciiSlug(stem) + L"-" + util::lower(r.id.substr(0, std::min<size_t>(8, r.id.size())));
    return ext.empty() ? base : base + L"." + ext;
}

// Replace every ":/<32 hex>" in body. The replacer returns an empty string when
// it does not want to rewrite that id.
std::wstring rewriteResourceLinks(const std::wstring& body, const std::function<std::wstring(const std::wstring&)>& replacer) {
    std::wstring out;
    out.reserve(body.size() + 32);
    size_t i = 0;
    while (i < body.size()) {
        if (body[i] == L':' && i + 35 <= body.size() && body[i + 1] == L'/') {
            bool hex = true;
            for (size_t j = 0; j < 32; ++j) {
                wchar_t c = body[i + 2 + j];
                if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) { hex = false; break; }
            }
            if (hex) {
                std::wstring id;
                id.reserve(32);
                for (size_t j = 0; j < 32; ++j) {
                    wchar_t c = body[i + 2 + j];
                    if (c >= L'A' && c <= L'F') c = (wchar_t)(c + 32);
                    id += c;
                }
                std::wstring rep = replacer(id);
                if (!rep.empty()) {
                    out += rep;
                    i += 34;
                    continue;
                }
            }
        }
        out += body[i++];
    }
    return out;
}

std::wstring replaceAllLiteral(std::wstring s, const std::wstring& from, const std::wstring& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::wstring::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// ------------------------------------------------------------ USTAR archive

// USTAR sizes are octal text; old GNU tar can also store a base-256 value
// with the high bit of the first byte set.
long long parseTarSize(const unsigned char* p, size_t n) {
    if (n == 0) return 0;
    if (p[0] & 0x80) {
        long long v = 0;
        for (size_t i = 1; i < n; ++i) v = (v << 8) | p[i];
        return v;
    }
    long long v = 0;
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0)) ++i;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; ++i) v = v * 8 + (p[i] - '0');
    return v;
}

std::wstring tarString(const unsigned char* p, size_t n) {
    size_t len = 0;
    while (len < n && p[len] != 0) ++len;
    return util::widen(std::string((const char*)p, len));
}

bool safeTarName(const std::wstring& raw, std::wstring& out) {
    std::wstring s = raw;
    for (auto& c : s) if (c == L'\\') c = L'/';
    while (util::startsWith(s, L"./")) s.erase(0, 2);
    while (!s.empty() && s.front() == L'/') s.erase(0, 1);
    if (s.empty()) return false;
    for (const auto& part : util::split(s, L'/', true)) {
        if (part == L"..") return false;
    }
    out = s;
    return true;
}

// Read the small USTAR subset used by JEX (regular files and GNU long names).
// PAX extended headers are skipped; JEX item names are short ASCII names.
bool readTar(const std::string& tar, std::vector<RawFile>& out, std::wstring& err) {
    size_t pos = 0;
    std::wstring longName;
    bool haveLongName = false;
    while (pos + 512 <= tar.size()) {
        const unsigned char* h = (const unsigned char*)tar.data() + pos;
        bool allZero = true;
        for (int i = 0; i < 512; ++i) if (h[i] != 0) { allZero = false; break; }
        if (allZero) break;
        long long size = parseTarSize(h + 124, 12);
        if (size < 0 || (unsigned long long)size > tar.size() || pos + 512 + (size_t)size > tar.size()) {
            err = L"The archive is damaged or incomplete.";
            return false;
        }
        char type = (char)h[156];
        std::wstring name = tarString(h, 100);
        if (memcmp(h + 257, "ustar", 5) == 0) {
            std::wstring prefix = tarString(h + 345, 155);
            if (!prefix.empty()) name = prefix + L"/" + name;
        }
        const char* data = tar.data() + pos + 512;
        size_t padded = ((size_t)size + 511) & ~(size_t)511;
        if (type == 'L') {
            size_t len = (size_t)size;
            while (len > 0 && data[len - 1] == 0) --len;
            longName = util::widen(std::string(data, len));
            haveLongName = true;
        } else if (type == 'x' || type == 'g' || type == 'K') {
            // PAX headers / long link names are not needed for JEX item names.
        } else if (type == '0' || type == 0) {
            std::wstring raw = haveLongName ? longName : name;
            haveLongName = false;
            longName.clear();
            std::wstring clean;
            if (safeTarName(raw, clean)) out.push_back({ clean, std::string(data, (size_t)size) });
        } else {
            haveLongName = false;
            longName.clear();
        }
        pos += 512 + padded;
    }
    return true;
}

void tarPutField(char* dst, size_t n, const char* value) {
    size_t len = strlen(value);
    if (len > n) len = n;
    memcpy(dst, value, len);
}

// Write a minimal USTAR archive. Header fields are zero-padded and the
// checksum is computed with the checksum field itself set to spaces.
std::string makeTar(const std::vector<RawFile>& entries) {
    std::string tar;
    tar.reserve(entries.size() * 1024);
    for (const RawFile& e : entries) {
        std::string name = util::narrow(e.name);
        for (auto& c : name) if (c == '\\') c = '/';
        char h[512];
        memset(h, 0, sizeof(h));
        if (name.size() <= 100) {
            memcpy(h, name.data(), name.size());
        } else {
            size_t slash = name.rfind('/');
            if (slash == std::string::npos || slash > 155 || name.size() - slash - 1 > 100) continue;
            memcpy(h + 345, name.data(), slash);
            memcpy(h, name.data() + slash + 1, name.size() - slash - 1);
        }
        tarPutField(h + 100, 8, "0000644");
        tarPutField(h + 108, 8, "0001750");
        tarPutField(h + 116, 8, "0001750");
        char num[32];
        snprintf(num, sizeof(num), "%011llo", (unsigned long long)e.data.size());
        tarPutField(h + 124, 12, num);
        snprintf(num, sizeof(num), "%011llo", (unsigned long long)util::nowMs() / 1000);
        tarPutField(h + 136, 12, num);
        memset(h + 148, ' ', 8);
        h[156] = '0';
        memcpy(h + 257, "ustar", 5);
        memcpy(h + 263, "00", 2);
        tarPutField(h + 265, 32, "jopxp");
        tarPutField(h + 297, 32, "jopxp");
        unsigned sum = 0;
        for (int i = 0; i < 512; ++i) sum += (unsigned char)h[i];
        snprintf(num, sizeof(num), "%06o", sum);
        memcpy(h + 148, num, 6);
        h[154] = 0;
        h[155] = ' ';
        tar.append(h, 512);
        tar.append(e.data);
        size_t pad = (512 - (e.data.size() % 512)) % 512;
        tar.append(pad, '\0');
    }
    tar.append(1024, '\0');
    return tar;
}

// ------------------------------------------------------- Joplin item format

// Joplin item layout: title line, blank line, optional body, blank line, then
// "key: value" property lines. The last blank line separates body from props.
bool parseJoplinItem(const std::wstring& content, RawItem& out, std::wstring& err) {
    std::wstring text = normalizeNewlines(content);
    std::vector<std::wstring> lines = util::split(text, L'\n', true);
    out = RawItem();
    // Ignore empty lines after the last property (a trailing newline is common
    // in JEX files written by other Joplin clients).
    int last = (int)lines.size() - 1;
    while (last >= 0 && util::trim(lines[(size_t)last]).empty()) --last;
    int sep = -1;
    for (int i = last; i >= 0; --i) {
        std::wstring line = util::trim(lines[(size_t)i]);
        if (line.empty()) { sep = i; break; }
        size_t p = line.find(L':');
        if (p == std::wstring::npos) { err = L"Invalid property line: " + line; return false; }
        std::wstring key = util::trim(line.substr(0, p));
        std::wstring value = util::trim(line.substr(p + 1));
        if (!key.empty()) out.props[key] = unescapeProp(value);
    }
    auto t = out.props.find(L"type_");
    if (t == out.props.end()) { err = L"Missing type_ property."; return false; }
    out.type = util::parseInt(t->second);
    if (out.type == 0) { err = L"Invalid item type."; return false; }
    if (sep > 0) {
        out.title = lines[0];
        if (out.type == 1) {
            std::wstring body;
            for (size_t i = 2; i < (size_t)sep; ++i) {
                if (i > 2) body += L'\n';
                body += lines[i];
            }
            out.body = std::move(body);
        }
    }
    return true;
}

std::wstring propVal(const RawItem& it, const std::wstring& key, const std::wstring& def = L"") {
    auto f = it.props.find(key);
    return f == it.props.end() ? def : f->second;
}

int64_t propTime(const RawItem& it, const std::wstring& key, int64_t def = 0) {
    std::wstring v = propVal(it, key);
    if (v.empty()) return def;
    int64_t t = util::parseIsoTime(v);
    return t > 0 ? t : def;
}

int propInt(const RawItem& it, const std::wstring& key, int def = 0) {
    std::wstring v = propVal(it, key);
    if (v.empty()) return def;
    return util::parseInt(v);
}

std::wstring itemIdOf(const RawItem& it, const std::wstring& fileName) {
    std::wstring id = util::lower(util::trim(propVal(it, L"id")));
    if (id.empty()) {
        std::wstring base = util::fileNameNoExt(util::baseName(fileName));
        if (base.size() == 32) id = util::lower(base);
    }
    return id;
}

std::wstring beginItem(const std::wstring& title, const std::wstring& body, const std::vector<std::pair<std::wstring, std::wstring>>& props, bool hasBody) {
    std::wstring out = title;
    if (hasBody && !body.empty()) {
        out += L"\n\n";
        out += body;
    }
    out += L"\n\n";
    for (size_t i = 0; i < props.size(); ++i) {
        if (i) out += L'\n';
        out += props[i].first + L": " + escapeProp(props[i].second);
    }
    return out;
}

std::wstring serializeFolder(const Folder& f) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", f.id }, { L"parent_id", f.parentId },
        { L"created_time", util::isoTime(f.created) }, { L"updated_time", util::isoTime(f.updated) },
        { L"user_created_time", util::isoTime(f.userCreated ? f.userCreated : f.created) },
        { L"user_updated_time", util::isoTime(f.userUpdated ? f.userUpdated : f.updated) },
        { L"encryption_applied", L"0" }, { L"type_", L"2" }
    };
    return beginItem(f.title, L"", p, false);
}

std::wstring serializeNote(const Note& n) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", n.id }, { L"parent_id", n.parentId },
        { L"created_time", util::isoTime(n.created) }, { L"updated_time", util::isoTime(n.updated) },
        { L"user_created_time", util::isoTime(n.userCreated ? n.userCreated : n.created) },
        { L"user_updated_time", util::isoTime(n.userUpdated ? n.userUpdated : n.updated) },
        { L"is_conflict", n.isConflict ? L"1" : L"0" }, { L"is_todo", n.isTodo ? L"1" : L"0" },
        { L"todo_due", util::format(L"%lld", (long long)n.todoDue) },
        { L"todo_completed", util::format(L"%lld", (long long)n.todoCompleted) },
        { L"markup_language", util::format(L"%d", n.markupLanguage) },
        { L"is_shared", L"0" }, { L"deleted_time", util::format(L"%lld", (long long)n.deletedTime) },
        { L"encryption_applied", L"0" }, { L"favorite", n.favorite ? L"1" : L"0" },
        { L"source", n.source.empty() ? L"jopxp" : n.source },
        { L"source_application", n.sourceApplication.empty() ? L"net.jopxp" : n.sourceApplication },
        { L"order", L"0" }, { L"type_", L"1" }
    };
    return beginItem(n.title, n.body, p, true);
}

std::wstring serializeTag(const Tag& t) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", t.id }, { L"created_time", util::isoTime(t.created) }, { L"updated_time", util::isoTime(t.updated) },
        { L"user_created_time", util::isoTime(t.userCreated ? t.userCreated : t.created) },
        { L"user_updated_time", util::isoTime(t.userUpdated ? t.userUpdated : t.updated) },
        { L"encryption_applied", L"0" }, { L"type_", L"5" }
    };
    return beginItem(t.title, L"", p, false);
}

std::wstring serializeNoteTag(const NoteTag& nt) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", nt.id }, { L"note_id", nt.noteId }, { L"tag_id", nt.tagId },
        { L"created_time", util::isoTime(nt.created) }, { L"updated_time", util::isoTime(nt.updated) },
        { L"user_created_time", util::isoTime(nt.created) }, { L"user_updated_time", util::isoTime(nt.updated) },
        { L"encryption_applied", L"0" }, { L"type_", L"6" }
    };
    return beginItem(L"", L"", p, false);
}

std::wstring resourceBlobRel(const Resource& r) {
    std::wstring n = L"resources/" + r.id;
    if (!r.fileExtension.empty()) n += L"." + r.fileExtension;
    return n;
}

std::wstring serializeResource(const Resource& r) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", r.id }, { L"mime", r.mime }, { L"filename", r.filename }, { L"file_extension", r.fileExtension },
        { L"size", util::format(L"%lld", (long long)r.size) },
        { L"created_time", util::isoTime(r.created) }, { L"updated_time", util::isoTime(r.updated) },
        { L"user_created_time", util::isoTime(r.userCreated ? r.userCreated : r.created) },
        { L"user_updated_time", util::isoTime(r.userUpdated ? r.userUpdated : r.updated) },
        { L"encryption_blob_encrypted", L"0" }, { L"encryption_applied", L"0" },
        { L"type_", L"4" }
    };
    return beginItem(r.title, L"", p, false);
}

std::wstring serializeRevision(const Revision& r) {
    std::vector<std::pair<std::wstring, std::wstring>> p = {
        { L"id", r.id }, { L"parent_id", r.parentId }, { L"item_id", r.noteId }, { L"item_type", L"1" },
        { L"created_time", util::isoTime(r.created) }, { L"updated_time", util::isoTime(r.updated) },
        { L"user_created_time", util::isoTime(r.created) }, { L"user_updated_time", util::isoTime(r.updated) },
        { L"encryption_applied", L"0" }, { L"type_", L"13" }
    };
    return beginItem(r.title, r.body, p, true);
}

// Convert raw entries into Joplin data. Entries use "/" separated relative names.
ImportResult importRawEntries(Store& store, const std::vector<RawFile>& files) {
    ImportResult res = ImportResult::success();
    std::vector<std::pair<std::wstring, RawItem>> items; // file name, parsed item
    std::map<std::wstring, const RawFile*> blobs;
    int malformed = 0;

    for (const RawFile& f : files) {
        std::wstring name = f.name;
        for (auto& c : name) if (c == L'\\') c = L'/';
        if (util::startsWith(name, L"resources/")) {
            // JEX resource file names are case-sensitive on some systems; keep
            // the lookup map lower-case so Windows and Linux imports match.
            if (name.find(L'/', 10) == std::wstring::npos) blobs[util::lower(name)] = &f;
            continue;
        }
        if (name.find(L'/') != std::wstring::npos) continue;
        if (!endsWithNoCase(name, L".md")) continue;
        std::wstring text = util::widen(f.data);
        if (text.size() >= 1 && text[0] == 0xFEFF) text.erase(0, 1);
        RawItem it;
        std::wstring err;
        if (!parseJoplinItem(text, it, err)) {
            ++malformed;
            if (res.warnings.size() < 30) res.warnings.push_back(L"Skipped " + name + L": " + err);
            else ++res.skipped;
            continue;
        }
        if (it.type != 1 && it.type != 2 && it.type != 4 && it.type != 5 && it.type != 6 && it.type != 13) {
            ++res.skipped; // settings, master keys, etc. are not imported
            continue;
        }
        items.emplace_back(name, it);
    }
    if (items.empty()) {
        if (malformed) return ImportResult::fail(L"No valid Joplin items were found in the archive.");
        return ImportResult::fail(L"No Joplin items were found in the archive.");
    }

    auto warn = [&](const std::wstring& w) { if (res.warnings.size() < 60) res.warnings.push_back(w); };
    IdMaps maps;
    int64_t now = util::nowMs();
    std::wstring importedFolderId;

    auto getImportedFolder = [&]() -> std::wstring {
        if (!importedFolderId.empty() && !store.folder(importedFolderId).id.empty()) return importedFolderId;
        importedFolderId = store.addFolder(L"Imported", L"");
        if (!importedFolderId.empty()) ++res.folders;
        return importedFolderId;
    };

    // ---- Notebooks
    std::vector<std::pair<std::wstring, const RawItem*>> folderItems;
    for (const auto& kv : items) {
        if (kv.second.type != 2) continue;
        std::wstring oldId = itemIdOf(kv.second, kv.first);
        if (oldId.empty()) { ++res.skipped; warn(kv.first + L": folder has no id."); continue; }
        maps.folders[oldId] = util::uuid32();
        folderItems.emplace_back(oldId, &kv.second);
    }
    for (const auto& f : folderItems) {
        const RawItem& it = *f.second;
        Folder fo;
        fo.id = maps.folders[f.first];
        fo.title = util::trim(it.title);
        if (fo.title.empty()) fo.title = L"Untitled notebook";
        auto par = maps.folders.find(util::lower(util::trim(propVal(it, L"parent_id"))));
        if (par != maps.folders.end()) fo.parentId = par->second;
        fo.created = propTime(it, L"created_time", now);
        fo.updated = propTime(it, L"updated_time", fo.created);
        fo.userCreated = propTime(it, L"user_created_time", fo.created);
        fo.userUpdated = propTime(it, L"user_updated_time", fo.updated);
        if (store.importFolder(fo)) ++res.folders;
    }

    // ---- Tags (re-use an existing tag when the title matches, like Joplin does).
    std::unordered_map<std::wstring, std::wstring> tagByTitle;
    for (const Tag& t : store.tags()) tagByTitle[util::lower(util::trim(t.title))] = t.id;
    for (const auto& kv : items) {
        if (kv.second.type != 5) continue;
        const RawItem& it = kv.second;
        std::wstring oldId = itemIdOf(it, kv.first);
        if (oldId.empty()) { ++res.skipped; warn(kv.first + L": tag has no id."); continue; }
        std::wstring title = util::trim(it.title);
        if (title.empty()) { ++res.skipped; warn(kv.first + L": tag has no title."); continue; }
        std::wstring key = util::lower(title);
        auto ex = tagByTitle.find(key);
        if (ex != tagByTitle.end()) { maps.tags[oldId] = ex->second; continue; }
        Tag t;
        t.id = util::uuid32(); t.title = title;
        t.created = propTime(it, L"created_time", now);
        t.updated = propTime(it, L"updated_time", t.created);
        t.userCreated = propTime(it, L"user_created_time", t.created);
        t.userUpdated = propTime(it, L"user_updated_time", t.updated);
        if (store.importTag(t)) {
            maps.tags[oldId] = t.id;
            tagByTitle[key] = t.id;
            ++res.tags;
        }
    }

    // ---- Resources
    for (const auto& kv : items) {
        if (kv.second.type != 4) continue;
        const RawItem& it = kv.second;
        std::wstring oldId = itemIdOf(it, kv.first);
        if (oldId.empty()) { ++res.skipped; warn(kv.first + L": resource has no id."); continue; }
        Resource r;
        r.id = util::uuid32();
        r.title = util::trim(it.title);
        if (r.title.empty()) r.title = util::trim(propVal(it, L"title", L"resource"));
        if (r.title.empty()) r.title = L"resource";
        r.mime = propVal(it, L"mime");
        r.filename = propVal(it, L"filename");
        r.fileExtension = util::lower(propVal(it, L"file_extension"));
        while (!r.fileExtension.empty() && r.fileExtension[0] == L'.') r.fileExtension.erase(0, 1);
        if (r.fileExtension.find(L'/') != std::wstring::npos || r.fileExtension.find(L'\\') != std::wstring::npos || r.fileExtension.find(L"..") != std::wstring::npos)
            r.fileExtension.clear();
        if (r.fileExtension.empty()) r.fileExtension = util::extName(r.title);
        if (r.mime.empty()) r.mime = util::mimeForFile(L"x." + r.fileExtension);
        r.created = propTime(it, L"created_time", now);
        r.updated = propTime(it, L"updated_time", r.created);
        r.userCreated = propTime(it, L"user_created_time", r.created);
        r.userUpdated = propTime(it, L"user_updated_time", r.updated);
        r.blobUpdated = r.updated;
        const RawFile* blob = nullptr;
        auto findBlob = [&](const std::wstring& n) -> const RawFile* {
            auto b = blobs.find(util::lower(n));
            return b == blobs.end() ? nullptr : b->second;
        };
        if (!r.fileExtension.empty()) blob = findBlob(L"resources/" + oldId + L"." + r.fileExtension);
        if (!blob) blob = findBlob(L"resources/" + oldId);
        if (!blob) {
            std::wstring prefix = L"resources/" + oldId + L".";
            for (const auto& b : blobs) {
                if (util::startsWith(b.first, prefix)) { blob = b.second; break; }
            }
        }
        if (blob) {
            r.size = (int64_t)blob->data.size();
            if (!util::writeFile(store.resourcePath(r), blob->data)) {
                warn(L"Could not write resource " + r.title + L".");
            }
        } else {
            r.size = (int64_t)std::max(0, propInt(it, L"size"));
            warn(L"Missing file for resource: " + r.title);
        }
        if (store.importResource(r)) {
            maps.resources[oldId] = r.id;
            ++res.resources;
        }
    }

    // ---- Notes. Assign all new IDs first so links between notes can point forward.
    for (const auto& kv : items) {
        if (kv.second.type != 1) continue;
        std::wstring oldId = itemIdOf(kv.second, kv.first);
        if (!oldId.empty()) maps.notes[oldId] = util::uuid32();
    }
    auto remapLinks = [&](const std::wstring& body) -> std::wstring {
        return rewriteResourceLinks(body, [&](const std::wstring& old) -> std::wstring {
            auto r = maps.resources.find(old);
            if (r != maps.resources.end()) return L":/" + r->second;
            auto nn = maps.notes.find(old);
            if (nn != maps.notes.end()) return L":/" + nn->second;
            return L"";
        });
    };
    for (const auto& kv : items) {
        if (kv.second.type != 1) continue;
        const RawItem& it = kv.second;
        std::wstring oldId = itemIdOf(it, kv.first);
        if (oldId.empty()) { ++res.skipped; warn(kv.first + L": note has no id."); continue; }
        Note n;
        n.id = maps.notes[oldId];
        std::wstring oldParent = util::lower(util::trim(propVal(it, L"parent_id")));
        auto par = maps.folders.find(oldParent);
        if (par != maps.folders.end()) n.parentId = par->second;
        n.title = it.title;
        n.body = it.body;
        n.created = propTime(it, L"created_time", now);
        n.updated = propTime(it, L"updated_time", n.created);
        n.userCreated = propTime(it, L"user_created_time", n.created);
        n.userUpdated = propTime(it, L"user_updated_time", n.updated);
        n.isConflict = propInt(it, L"is_conflict") != 0;
        n.isTodo = propInt(it, L"is_todo") != 0;
        n.todoDue = util::parseInt64(propVal(it, L"todo_due", L"0"));
        n.todoCompleted = util::parseInt64(propVal(it, L"todo_completed", L"0"));
        n.markupLanguage = propInt(it, L"markup_language", 1);
        n.deletedTime = util::parseInt64(propVal(it, L"deleted_time", L"0"));
        n.favorite = propInt(it, L"favorite") != 0;
        n.source = propVal(it, L"source", L"jopxp");
        n.sourceApplication = propVal(it, L"source_application", L"net.jopxp");
        if (n.parentId.empty()) n.parentId = getImportedFolder();
        // Re-point links to resources and notes at their new local IDs.
        n.body = remapLinks(n.body);
        if (store.importNote(n)) {
            store.syncNoteResources(n.id);
            ++res.notes;
        }
    }

    // ---- Note <-> tag links
    for (const auto& kv : items) {
        if (kv.second.type != 6) continue;
        const RawItem& it = kv.second;
        auto nn = maps.notes.find(util::lower(util::trim(propVal(it, L"note_id"))));
        auto tg = maps.tags.find(util::lower(util::trim(propVal(it, L"tag_id"))));
        if (nn == maps.notes.end() || tg == maps.tags.end()) {
            ++res.skipped;
            warn(L"Skipped tag link for a missing note or tag.");
            continue;
        }
        NoteTag nt;
        nt.id = util::uuid32(); nt.noteId = nn->second; nt.tagId = tg->second;
        nt.created = propTime(it, L"created_time", now);
        nt.updated = propTime(it, L"updated_time", nt.created);
        store.importNoteTag(nt);
    }

    // ---- Revisions (optional history)
    for (const auto& kv : items) {
        if (kv.second.type != 13) continue;
        const RawItem& it = kv.second;
        std::wstring oldNote = propVal(it, L"item_id");
        if (oldNote.empty()) oldNote = propVal(it, L"note_id");
        auto nn = maps.notes.find(util::lower(util::trim(oldNote)));
        if (nn == maps.notes.end()) { ++res.skipped; continue; }
        Revision rv;
        rv.id = util::uuid32(); rv.noteId = nn->second;
        auto pf = maps.folders.find(util::lower(util::trim(propVal(it, L"parent_id"))));
        if (pf != maps.folders.end()) rv.parentId = pf->second;
        rv.title = it.title; rv.body = remapLinks(it.body);
        rv.created = propTime(it, L"created_time", now);
        rv.updated = propTime(it, L"updated_time", rv.created);
        store.importRevision(rv);
    }

    return res;
}

// --------------------------------------------------------------- front matter

struct FrontMatter {
    bool present = false;
    std::wstring title;
    std::vector<std::wstring> tags;
    int64_t created = 0, updated = 0;
};

std::vector<std::wstring> splitInlineList(const std::wstring& inner) {
    std::vector<std::wstring> out;
    std::wstring cur;
    wchar_t quote = 0;
    for (size_t i = 0; i < inner.size(); ++i) {
        wchar_t c = inner[i];
        if (quote) {
            cur += c;
            if (c == L'\\' && quote == L'"' && i + 1 < inner.size()) { cur += inner[++i]; continue; }
            if (c == quote) quote = 0;
            continue;
        }
        if (c == L'"' || c == L'\'') { quote = c; cur += c; continue; }
        if (c == L',') {
            std::wstring t = trimQuotes(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else cur += c;
    }
    std::wstring t = trimQuotes(cur);
    if (!t.empty()) out.push_back(t);
    return out;
}

FrontMatter parseFrontMatter(const std::wstring& text, std::wstring& body) {
    FrontMatter fm;
    std::wstring norm = normalizeNewlines(text);
    if (norm.size() >= 1 && norm[0] == 0xFEFF) norm.erase(0, 1);
    std::vector<std::wstring> lines = util::split(norm, L'\n', true);
    if (lines.empty() || util::trim(lines[0]) != L"---") { body = norm; return fm; }
    size_t end = lines.size();
    for (size_t i = 1; i < lines.size(); ++i) {
        std::wstring t = util::trim(lines[i]);
        if (t == L"---" || t == L"...") { end = i; break; }
    }
    if (end == lines.size()) { body = norm; return fm; }
    fm.present = true;
    bool inTags = false;
    for (size_t i = 1; i < end; ++i) {
        std::wstring raw = lines[i];
        std::wstring t = util::trim(raw);
        if (inTags) {
            if (!t.empty() && (util::startsWith(t, L"- ") || util::startsWith(t, L"-\t"))) {
                std::wstring v = trimQuotes(t.substr(2));
                if (!v.empty()) fm.tags.push_back(v);
                continue;
            }
            if (t.empty() || util::startsWith(t, L"#")) continue;
            inTags = false;
        }
        if (t.empty() || util::startsWith(t, L"#")) continue;
        size_t c = t.find(L':');
        if (c == std::wstring::npos) continue;
        std::wstring key = util::lower(util::trim(t.substr(0, c)));
        std::wstring val = util::trim(t.substr(c + 1));
        if (key == L"title") {
            fm.title = trimQuotes(val);
        } else if (key == L"tags" || key == L"tag") {
            if (val.empty()) { inTags = true; continue; }
            if (val.front() == L'[' && val.back() == L']') {
                for (const auto& s : splitInlineList(val.substr(1, val.size() - 2))) if (!s.empty()) fm.tags.push_back(s);
            } else if (!val.empty() && val.front() != L'[') {
                std::wstring v = trimQuotes(val);
                if (!v.empty()) fm.tags.push_back(v);
            }
        } else if (key == L"created_time" || key == L"created") {
            fm.created = util::parseIsoTime(trimQuotes(val));
        } else if (key == L"updated_time" || key == L"updated") {
            fm.updated = util::parseIsoTime(trimQuotes(val));
        }
    }
    body.clear();
    for (size_t i = end + 1; i < lines.size(); ++i) {
        if (i > end + 1) body += L'\n';
        body += lines[i];
    }
    return fm;
}

// Resolve relative Markdown links/images to files inside the import tree and
// replace them with Joplin resource links (" :/<id>").
std::wstring importLocalLinks(Store& store, const std::wstring& body, const std::wstring& mdDir,
                              const std::wstring& rootFullLower, ImportResult& res, std::vector<std::wstring>& warnings) {
    std::wstring out;
    out.reserve(body.size() + 64);
    std::unordered_map<std::wstring, std::wstring> localMap; // lowercase full path -> resource id
    size_t i = 0;
    while (i < body.size()) {
        if (body[i] == L']' && i + 1 < body.size() && body[i + 1] == L'(') {
            size_t open = i + 1;
            size_t close = body.find(L')', open + 1);
            if (close != std::wstring::npos) {
                std::wstring inside = body.substr(open + 1, close - open - 1);
                std::wstring trimmed = util::trim(inside);
                std::wstring dest, tail;
                if (!trimmed.empty() && trimmed.front() == L'<') {
                    size_t g = trimmed.find(L'>');
                    if (g != std::wstring::npos) {
                        dest = trimmed.substr(1, g - 1);
                        tail = trimmed.substr(g + 1);
                    }
                } else {
                    size_t sp = trimmed.find_first_of(L" \t");
                    if (sp == std::wstring::npos) dest = trimmed;
                    else { dest = trimmed.substr(0, sp); tail = trimmed.substr(sp); }
                }
                std::wstring ld = util::lower(dest);
                bool skip = dest.empty() || ld[0] == L'#' || util::startsWith(ld, L":/") || util::startsWith(ld, L"//") ||
                            util::startsWith(ld, L"http:") || util::startsWith(ld, L"https:") || util::startsWith(ld, L"mailto:") ||
                            util::startsWith(ld, L"ftp:") || util::startsWith(ld, L"data:") || util::startsWith(ld, L"file:") ||
                            util::startsWith(ld, L"javascript:") || util::startsWith(ld, L"tel:");
                if (!skip) {
                    std::wstring pathPart = dest;
                    size_t cut = pathPart.find_first_of(L"#?");
                    if (cut != std::wstring::npos) pathPart = pathPart.substr(0, cut);
                    std::wstring rel = util::urlDecode(pathPart);
                    for (auto& c : rel) if (c == L'/') c = L'\\';
                    bool absolute = (rel.size() >= 2 && rel[1] == L':') || (!rel.empty() && rel[0] == L'\\');
                    if (!absolute && !rel.empty()) {
                        std::wstring ext = util::lower(util::extName(rel));
                        if (ext == L"md" || ext == L"markdown") {
                            skip = true; // a link to another note, leave it alone
                        } else {
                            std::wstring full = fullPathOf(util::joinPath(mdDir, rel));
                            std::wstring fullLower = util::lower(full);
                            bool inside = fullLower.size() > rootFullLower.size() &&
                                          fullLower.compare(0, rootFullLower.size(), rootFullLower) == 0 &&
                                          (fullLower[rootFullLower.size()] == L'\\' || rootFullLower.back() == L'\\');
                            if (inside && util::fileExists(full)) {
                                auto lm = localMap.find(fullLower);
                                if (lm == localMap.end()) {
                                    std::string bytes;
                                    if (util::readFile(full, bytes)) {
                                        std::wstring addErr;
                                        std::wstring rid = store.addResourceFromData(L"", util::baseName(full), bytes, &addErr);
                                        if (!rid.empty()) {
                                            localMap[fullLower] = rid;
                                            ++res.resources;
                                        } else if (warnings.size() < 60) {
                                            warnings.push_back(L"Could not attach " + util::baseName(full) + L": " + addErr);
                                        }
                                    } else if (warnings.size() < 60) {
                                        warnings.push_back(L"Could not read " + util::baseName(full));
                                    }
                                }
                                lm = localMap.find(fullLower);
                                if (lm != localMap.end()) {
                                    // The text before this ']' is already in out. Emit the whole
                                    // replacement link and skip the original "(...)" part.
                                    out += L"](:/" + lm->second + L")";
                                    i = close + 1;
                                    continue;
                                }
                            }
                        }
                    }
                }
            }
        }
        out += body[i++];
    }
    return out;
}

// --------------------------------------------------------------- JEX / RAW

ExportResult exportItems(Store& store, std::vector<RawFile>& entries) {
    ExportResult res;
    auto folders = store.folders();
    auto notes = store.allNotes();
    auto tags = store.tags();
    auto nts = store.noteTags();
    auto resources = store.resources();
    if (folders.empty() && notes.empty() && tags.empty() && resources.empty()) {
        return ExportResult::fail(L"There is no data to export.");
    }
    for (const Folder& f : folders) entries.push_back({ f.id + L".md", util::narrow(serializeFolder(f)) });
    for (const Tag& t : tags) entries.push_back({ t.id + L".md", util::narrow(serializeTag(t)) });
    for (const Resource& r : resources) {
        entries.push_back({ r.id + L".md", util::narrow(serializeResource(r)) });
        std::string blob;
        if (util::readFile(store.resourcePath(r), blob)) entries.push_back({ resourceBlobRel(r), blob });
        res.resources++;
    }
    for (const Note& n : notes) entries.push_back({ n.id + L".md", util::narrow(serializeNote(n)) });
    for (const NoteTag& nt : nts) entries.push_back({ nt.id + L".md", util::narrow(serializeNoteTag(nt)) });
    for (const Note& n : notes) {
        for (const Revision& rv : store.revisions(n.id)) entries.push_back({ rv.id + L".md", util::narrow(serializeRevision(rv)) });
    }
    res.notes = (int)notes.size();
    res.folders = (int)folders.size();
    res.ok = true;
    return res;
}

// ------------------------------------------------------------ Markdown export

std::wstring markdownForNote(Store& store, const Note& n, const std::wstring& noteDir,
                             std::set<std::wstring>& copiedPaths, ExportResult& res) {
    std::wstring body = n.body;
    std::wstring resDir = util::joinPath(noteDir, L"_resources");
    body = rewriteResourceLinks(body, [&](const std::wstring& rid) -> std::wstring {
        Resource r = store.resource(rid);
        if (r.id.empty()) return L"";
        std::wstring name = resourceExportName(r);
        std::wstring dest = util::joinPath(resDir, name);
        std::wstring key = util::lower(dest);
        if (!copiedPaths.count(key)) {
            if (util::copyFile(store.resourcePath(r), dest)) {
                copiedPaths.insert(key);
                ++res.resources;
            } else {
                return L"";
            }
        }
        return L"_resources/" + name;
    });
    std::wstring out = L"---\n";
    out += L"title: " + yamlQuote(n.title) + L"\n";
    std::vector<Tag> tags = store.tagsForNote(n.id);
    out += L"tags: [";
    for (size_t i = 0; i < tags.size(); ++i) {
        if (i) out += L", ";
        out += yamlQuote(tags[i].title);
    }
    out += L"]\n";
    out += L"created_time: " + util::isoTime(n.created) + L"\n";
    out += L"updated_time: " + util::isoTime(n.updated) + L"\n";
    out += L"joplin_id: " + n.id + L"\n";
    out += L"---\n\n";
    out += body;
    if (out.empty() || out.back() != L'\n') out += L'\n';
    return out;
}

// ---------------------------------------------------------- extra importers

std::wstring decodeHtmlEntities(const std::wstring& in) {
    if (in.find(L'&') == std::wstring::npos) return in;
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] != L'&') { out += in[i]; continue; }
        size_t semi = in.find(L';', i + 1);
        if (semi == std::wstring::npos || semi - i > 12) { out += in[i]; continue; }
        std::wstring ent = util::lower(in.substr(i + 1, semi - i - 1));
        if (ent == L"amp") out += L'&';
        else if (ent == L"lt") out += L'<';
        else if (ent == L"gt") out += L'>';
        else if (ent == L"quot") out += L'"';
        else if (ent == L"apos" || ent == L"#39") out += L'\'';
        else if (ent == L"nbsp") out += L' ';
        else if (ent == L"ndash" || ent == L"mdash") out += L'-';
        else if (ent == L"hellip") out += L"...";
        else if (ent == L"copy") out += L"(c)";
        else if (ent == L"reg") out += L"(R)";
        else if (ent == L"trade") out += L"(TM)";
        else if (!ent.empty() && ent[0] == L'#') {
            wchar_t* endp = nullptr;
            long v = (ent.size() > 1 && ent[1] == L'x') ? wcstol(ent.c_str() + 2, &endp, 16) : wcstol(ent.c_str() + 1, &endp, 10);
            if (endp && *endp == 0 && v > 0 && v <= 0x10FFFF && !(v >= 0xD800 && v <= 0xDFFF)) {
                if (v <= 0xFFFF) out += (wchar_t)v;
                else { long u = v - 0x10000; out += (wchar_t)(0xD800 + (u >> 10)); out += (wchar_t)(0xDC00 + (u & 0x3FF)); }
            } else { out += in[i]; continue; }
        } else { out += in[i]; continue; }
        i = semi;
    }
    return out;
}

std::string md5Hex(const std::string& data) {
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
    static const unsigned char S[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
    auto transform = [&](uint32_t state[4], const unsigned char block[64]) {
        uint32_t M[16];
        for (int i = 0; i < 16; ++i) {
            M[i] = (uint32_t)block[i * 4] | ((uint32_t)block[i * 4 + 1] << 8) |
                   ((uint32_t)block[i * 4 + 2] << 16) | ((uint32_t)block[i * 4 + 3] << 24);
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = (7 * i) % 16; }
            uint32_t tmp = d;
            d = c; c = b;
            uint32_t x = a + f + K[i] + M[g];
            b = b + ((x << S[i]) | (x >> (32 - S[i])));
            a = tmp;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    };
    uint32_t state[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    size_t len = data.size();
    size_t full = len / 64;
    for (size_t i = 0; i < full; ++i) transform(state, (const unsigned char*)data.data() + i * 64);
    unsigned char tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - full * 64;
    if (rem) memcpy(tail, data.data() + full * 64, rem);
    tail[rem] = 0x80;
    size_t total = (rem < 56) ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) tail[total - 8 + (size_t)i] = (unsigned char)((bits >> (8 * i)) & 0xFF);
    transform(state, tail);
    if (total == 128) transform(state, tail + 64);
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            unsigned char byte = (unsigned char)((state[i] >> (8 * j)) & 0xFF);
            out += hex[byte >> 4];
            out += hex[byte & 15];
        }
    }
    return out;
}

std::wstring extForMime(const std::wstring& mime) {
    std::wstring m = util::lower(util::trim(mime));
    size_t semi = m.find(L';');
    if (semi != std::wstring::npos) m = util::trim(m.substr(0, semi));
    if (m == L"image/png") return L"png";
    if (m == L"image/jpeg" || m == L"image/jpg") return L"jpg";
    if (m == L"image/gif") return L"gif";
    if (m == L"image/bmp") return L"bmp";
    if (m == L"image/webp") return L"webp";
    if (m == L"image/svg+xml") return L"svg";
    if (m == L"application/pdf") return L"pdf";
    if (m == L"audio/mpeg") return L"mp3";
    if (m == L"audio/wav" || m == L"audio/x-wav") return L"wav";
    if (m == L"audio/ogg") return L"ogg";
    if (m == L"audio/mp4" || m == L"audio/x-m4a") return L"m4a";
    if (m == L"text/plain") return L"txt";
    if (m == L"text/html") return L"html";
    if (m == L"application/zip") return L"zip";
    if (m == L"application/msword") return L"doc";
    if (m == L"application/vnd.openxmlformats-officedocument.wordprocessingml.document") return L"docx";
    if (m == L"application/vnd.ms-excel") return L"xls";
    if (m == L"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet") return L"xlsx";
    return L"";
}

// Parse one attribute from the text after a tag name. This skips quoted
// attribute values, so a name like "href" inside alt="..." is not matched.
std::wstring htmlAttr(const std::wstring& tag, const std::wstring& name) {
    const std::wstring key = util::lower(name);
    auto isSpace = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    auto lowerAscii = [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; };
    auto matchesName = [&](size_t start, size_t end) {
        if (end - start != key.size()) return false;
        for (size_t i = 0; i < key.size(); ++i) {
            if (lowerAscii(tag[start + i]) != key[i]) return false;
        }
        return true;
    };
    size_t i = 0;
    while (i < tag.size()) {
        while (i < tag.size() && isSpace(tag[i])) ++i;
        if (i >= tag.size()) break;
        if (tag[i] == L'/') { ++i; continue; }
        size_t nameStart = i;
        while (i < tag.size() && !isSpace(tag[i]) && tag[i] != L'=' && tag[i] != L'/' && tag[i] != L'>') ++i;
        size_t nameEnd = i;
        while (i < tag.size() && isSpace(tag[i])) ++i;
        bool hasValue = i < tag.size() && tag[i] == L'=';
        size_t valStart = 0, valEnd = 0;
        if (hasValue) {
            ++i;
            while (i < tag.size() && isSpace(tag[i])) ++i;
            if (i < tag.size() && (tag[i] == L'"' || tag[i] == L'\'')) {
                wchar_t q = tag[i++];
                valStart = i;
                while (i < tag.size() && tag[i] != q) ++i;
                valEnd = i;
                if (i < tag.size()) ++i;
            } else {
                valStart = i;
                while (i < tag.size() && !isSpace(tag[i]) && tag[i] != L'>') ++i;
                valEnd = i;
            }
        } else if (nameEnd == nameStart) {
            ++i;
            continue;
        }
        if (matchesName(nameStart, nameEnd)) {
            return hasValue ? decodeHtmlEntities(tag.substr(valStart, valEnd - valStart)) : L"";
        }
    }
    return L"";
}

std::wstring removeHtmlBlock(const std::wstring& html, const std::wstring& tagName) {
    std::wstring low = util::lower(html);
    std::wstring open = L"<" + tagName;
    std::wstring close = L"</" + tagName + L">";
    std::wstring out;
    size_t i = 0;
    while (i < html.size()) {
        size_t s = low.find(open, i);
        if (s == std::wstring::npos) { out += html.substr(i); break; }
        size_t after = s + open.size();
        if (after < html.size() && (iswalnum(low[after]) || low[after] == L'-')) { out += html.substr(i, after - i); i = after; continue; }
        out += html.substr(i, s - i);
        size_t gt = low.find(L'>', after);
        if (gt == std::wstring::npos) { i = html.size(); break; }
        size_t e = low.find(close, gt + 1);
        if (e == std::wstring::npos) { i = html.size(); break; }
        i = e + close.size();
    }
    return out;
}

// Convert common HTML tags to Markdown. Scripts and styles are removed first
// so their text never leaks into the note body.
std::wstring htmlToMarkdown(const std::wstring& htmlIn,
                            const std::function<std::wstring(const std::wstring& hash, const std::wstring& type)>& mediaResolver,
                            const std::function<std::wstring(const std::wstring&)>& srcResolver) {
    std::wstring html = removeHtmlBlock(removeHtmlBlock(htmlIn, L"script"), L"style");
    struct State {
        std::wstring out;
        bool inPre = false;
        bool pendingSpace = false;
        std::vector<std::wstring> linkStack;
        std::vector<std::wstring> lists;
        std::vector<int> listCounts;
        void flushSpace() {
            if (!pendingSpace) return;
            pendingSpace = false;
            if (out.empty()) return;
            wchar_t last = out.back();
            if (last == L'\n' || last == L' ' || last == L'[' || last == L'(') return;
            out += L' ';
        }
        void appendText(const std::wstring& raw) {
            std::wstring t = decodeHtmlEntities(raw);
            if (inPre) { out += t; return; }
            for (wchar_t c : t) {
                if (c == L'\r') continue;
                if (c == L'\n' || c == L'\t' || c == L' ') pendingSpace = true;
                else { flushSpace(); out += c; }
            }
        }
        void breaks(int n) {
            while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
            pendingSpace = false;
            if (out.empty()) return;
            int have = 0;
            for (size_t i = out.size(); i > 0 && out[i - 1] == L'\n'; --i) ++have;
            if (have == 0) { out += L'\n'; ++have; }
            while (have < n) { out += L'\n'; ++have; }
        }
    } st;
    size_t i = 0, n = html.size();
    while (i < n) {
        if (html[i] == L'<') {
            if (i + 3 < n && html.compare(i, 4, L"<!--") == 0) {
                size_t e = html.find(L"-->", i + 4);
                i = (e == std::wstring::npos) ? n : e + 3;
                continue;
            }
            if (i + 8 < n && html.compare(i, 9, L"<![CDATA[") == 0) {
                size_t e = html.find(L"]]>", i + 9);
                std::wstring txt = html.substr(i + 9, e == std::wstring::npos ? n - i - 9 : e - i - 9);
                st.appendText(txt);
                i = (e == std::wstring::npos) ? n : e + 3;
                continue;
            }
            size_t close = html.find(L'>', i + 1);
            if (close == std::wstring::npos) { st.appendText(html.substr(i)); break; }
            std::wstring inside = html.substr(i + 1, close - i - 1);
            i = close + 1;
            std::wstring inner = util::trim(inside);
            if (inner.empty() || inner[0] == L'!' || inner[0] == L'?') continue;
            bool closing = inner[0] == L'/';
            if (closing) inner.erase(0, 1);
            size_t sp = inner.find_first_of(L" \t\r\n/");
            std::wstring name = util::lower(sp == std::wstring::npos ? inner : inner.substr(0, sp));
            std::wstring tagText = sp == std::wstring::npos ? L"" : inner.substr(sp);
            if (name == L"p" || name == L"div" || name == L"section" || name == L"article" || name == L"header" ||
                name == L"footer" || name == L"table" || name == L"tr" || name == L"blockquote") {
                st.breaks(2);
            } else if (name == L"br") {
                st.breaks(1);
            } else if (name == L"hr") {
                st.breaks(2);
                st.out += L"---";
                st.breaks(2);
            } else if (name.size() == 2 && name[0] == L'h' && name[1] >= L'1' && name[1] <= L'6') {
                st.breaks(2);
                if (!closing) { st.out += std::wstring((size_t)(name[1] - L'0'), L'#'); st.out += L' '; }
            } else if (name == L"strong" || name == L"b") {
                st.flushSpace(); st.out += L"**";
            } else if (name == L"em" || name == L"i") {
                st.flushSpace(); st.out += L"*";
            } else if (name == L"u") {
                st.out += closing ? L"</u>" : L"<u>";
            } else if (name == L"s" || name == L"strike" || name == L"del") {
                st.flushSpace(); st.out += L"~~";
            } else if (name == L"code" && !st.inPre) {
                st.flushSpace(); st.out += L"`";
            } else if (name == L"pre") {
                if (!closing) { st.breaks(2); st.out += L"```\n"; st.inPre = true; }
                else { st.inPre = false; if (st.out.empty() || st.out.back() != L'\n') st.out += L'\n'; st.out += L"```"; st.breaks(2); }
            } else if (name == L"ul" || name == L"ol") {
                if (!closing) { st.lists.push_back(name); st.listCounts.push_back(0); st.breaks(1); }
                else if (!st.lists.empty()) { st.lists.pop_back(); st.listCounts.pop_back(); st.breaks(1); }
            } else if (name == L"li") {
                if (!closing && !st.lists.empty()) {
                    st.breaks(1);
                    if (st.lists.back() == L"ol") {
                        int c = ++st.listCounts.back();
                        st.out += util::format(L"%d. ", c);
                    } else st.out += L"- ";
                }
            } else if (name == L"a") {
                if (!closing) {
                    st.flushSpace();
                    st.linkStack.push_back(htmlAttr(tagText, L"href"));
                    st.out += L"[";
                } else if (!st.linkStack.empty()) {
                    std::wstring href = st.linkStack.back();
                    st.linkStack.pop_back();
                    if (!href.empty()) st.out += L"](" + href + L")";
                    else st.out += L"]";
                }
            } else if (name == L"img") {
                std::wstring src = htmlAttr(tagText, L"src");
                std::wstring alt = htmlAttr(tagText, L"alt");
                if (srcResolver && !src.empty()) {
                    std::wstring rep = srcResolver(src);
                    if (!rep.empty()) src = rep;
                }
                if (!src.empty()) { st.flushSpace(); st.out += L"![" + alt + L"](" + src + L")"; }
            } else if (name == L"en-media") {
                if (!closing && mediaResolver) {
                    std::wstring hash = util::lower(htmlAttr(tagText, L"hash"));
                    std::wstring type = util::lower(htmlAttr(tagText, L"type"));
                    std::wstring rep = mediaResolver(hash, type);
                    if (!rep.empty()) { st.flushSpace(); st.out += rep; }
                }
            } else if (name == L"td" || name == L"th") {
                if (!closing) { st.flushSpace(); if (!st.out.empty() && st.out.back() != L'\n') st.out += L" | "; }
            }
        } else {
            size_t next = html.find(L'<', i);
            if (next == std::wstring::npos) next = n;
            st.appendText(html.substr(i, next - i));
            i = next;
        }
    }
    std::wstring out = normalizeNewlines(util::trim(st.out));
    if (!out.empty()) out += L"\n";
    return out;
}

size_t findTagCI(const std::wstring& low, const std::wstring& tagLower, size_t from, size_t* contentStart) {
    std::wstring pat = L"<" + tagLower;
    size_t pos = from;
    while ((pos = low.find(pat, pos)) != std::wstring::npos) {
        size_t after = pos + pat.size();
        if (after < low.size() && (iswalnum(low[after]) || low[after] == L'-' || low[after] == L'_')) { pos = after; continue; }
        size_t gt = low.find(L'>', after);
        if (gt == std::wstring::npos) return std::wstring::npos;
        if (contentStart) *contentStart = gt + 1;
        return pos;
    }
    return std::wstring::npos;
}

size_t findCloseTagCI(const std::wstring& low, const std::wstring& tagLower, size_t from) {
    std::wstring pat = L"</" + tagLower;
    size_t pos = from;
    while ((pos = low.find(pat, pos)) != std::wstring::npos) {
        size_t after = pos + pat.size();
        if (after >= low.size() || iswalnum(low[after]) || low[after] == L'-' || low[after] == L'_') { pos = after; continue; }
        return pos;
    }
    return std::wstring::npos;
}

std::wstring extractHtmlBody(const std::wstring& html) {
    std::wstring low = util::lower(html);
    size_t b = findTagCI(low, L"body", 0, nullptr);
    if (b == std::wstring::npos) return html;
    size_t gt = low.find(L'>', b);
    if (gt == std::wstring::npos) return html;
    size_t e = findCloseTagCI(low, L"body", gt + 1);
    return html.substr(gt + 1, e == std::wstring::npos ? std::wstring::npos : e - gt - 1);
}

std::wstring extractHtmlTitle(const std::wstring& html) {
    std::wstring low = util::lower(html);
    size_t t = findTagCI(low, L"title", 0, nullptr);
    if (t == std::wstring::npos) return L"";
    size_t gt = low.find(L'>', t);
    if (gt == std::wstring::npos) return L"";
    size_t e = findCloseTagCI(low, L"title", gt + 1);
    if (e == std::wstring::npos) return L"";
    return util::trim(decodeHtmlEntities(html.substr(gt + 1, e - gt - 1)));
}

std::wstring decodeTextBytes(const std::string& bytes) {
    return util::decodeTextBytes(bytes);
}

std::wstring xmlValue(const std::wstring& block, const std::wstring& tag) {
    std::wstring low = util::lower(block);
    std::wstring tl = util::lower(tag);
    size_t cs = 0;
    if (findTagCI(low, tl, 0, &cs) == std::wstring::npos) return L"";
    size_t e = findCloseTagCI(low, tl, cs);
    if (e == std::wstring::npos) return L"";
    std::wstring v = util::trim(block.substr(cs, e - cs));
    if (util::startsWith(v, L"<![CDATA[")) {
        size_t cend = v.rfind(L"]]>");
        if (cend != std::wstring::npos && cend >= 9) v = v.substr(9, cend - 9);
        else v = v.substr(9);
        return v;
    }
    return decodeHtmlEntities(v);
}

int64_t parseEnexTime(const std::wstring& text) {
    std::wstring t = util::trim(text);
    int Y = 0, M = 0, D = 0, h = 0, m = 0, s = 0;
    if (swscanf(t.c_str(), L"%4d%2d%2dT%2d%2d%2d", &Y, &M, &D, &h, &m, &s) < 3) return 0;
    static const int kDays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (Y % 4 == 0 && (Y % 100 != 0 || Y % 400 == 0));
    int maxDay = M == 2 && leap ? 29 : (M >= 1 && M <= 12 ? kDays[M - 1] : 0);
    if (Y < 1 || M < 1 || M > 12 || D < 1 || D > maxDay || h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) return 0;
    // Convert the civil date to days since the Unix epoch (Howard Hinnant's algorithm).
    int y = Y - (M <= 2 ? 1 : 0);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(M + (M > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)D - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    long long days = (long long)era * 146097LL + (long long)doe - 719468LL;
    long long ms = (days * 86400LL + h * 3600LL + m * 60LL + s) * 1000LL;
    return ms > 0 ? (int64_t)ms : 0;
}

// Parse CSV with quoted fields and doubled quotes. CRLF, LF and lone CR
// line endings are accepted.
std::vector<std::vector<std::wstring>> parseCsv(const std::wstring& text) {
    std::vector<std::vector<std::wstring>> rows;
    std::vector<std::wstring> row;
    std::wstring field;
    bool inQ = false;
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (inQ) {
            if (c == L'"') {
                if (i + 1 < text.size() && text[i + 1] == L'"') { field += L'"'; ++i; }
                else inQ = false;
            } else field += c;
        } else if (c == L'"') inQ = true;
        else if (c == L',') { row.push_back(field); field.clear(); }
        else if (c == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') continue;
            row.push_back(field); field.clear(); rows.push_back(row); row.clear();
        } else if (c == L'\n') { row.push_back(field); field.clear(); rows.push_back(row); row.clear(); }
        else field += c;
    }
    if (!field.empty() || !row.empty()) { row.push_back(field); rows.push_back(row); }
    return rows;
}

std::wstring csvToMarkdown(const std::wstring& text, bool& ok) {
    ok = false;
    auto rows = parseCsv(text);
    size_t start = 0;
    while (start < rows.size()) {
        bool any = false;
        for (const auto& c : rows[start]) if (!util::trim(c).empty()) { any = true; break; }
        if (any) break;
        ++start;
    }
    if (start >= rows.size()) return L"";
    size_t cols = 0;
    for (size_t r = start; r < rows.size(); ++r) cols = std::max(cols, rows[r].size());
    if (cols == 0) return L"";
    if (cols > 64) cols = 64;
    auto cell = [](const std::wstring& in) -> std::wstring {
        std::wstring s = in;
        for (auto& c : s) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        s = util::trim(s);
        std::wstring out;
        for (wchar_t c : s) {
            if (c == L'|') out += L"\\|";
            else out += c;
        }
        return out;
    };
    std::wstring out;
    for (size_t r = start; r < rows.size(); ++r) {
        std::vector<std::wstring> cells;
        cells.reserve(cols);
        bool any = false;
        for (size_t c = 0; c < cols; ++c) {
            std::wstring v = c < rows[r].size() ? cell(rows[r][c]) : L"";
            if (!v.empty()) any = true;
            cells.push_back(std::move(v));
        }
        if (!any) continue;
        out += L"|";
        for (size_t c = 0; c < cols; ++c) out += L" " + cells[c] + L" |";
        out += L"\n";
        if (r == start) {
            out += L"|";
            for (size_t c = 0; c < cols; ++c) out += L" --- |";
            out += L"\n";
        }
    }
    ok = !out.empty();
    return out;
}

ImportResult importHtmlSingle(Store& store, const std::wstring& file, const std::wstring& folderId, ImportResult& res) {
    std::string bytes;
    if (!util::readFile(file, bytes)) {
        if (res.warnings.size() < 60) res.warnings.push_back(L"Could not read " + util::baseName(file));
        return res;
    }
    std::wstring html = decodeTextBytes(bytes);
    if (!html.empty() && html[0] == 0xFEFF) html.erase(0, 1);
    std::wstring title = extractHtmlTitle(html);
    if (title.empty()) title = util::fileNameNoExt(util::baseName(file));
    if (title.empty()) title = L"Untitled";
    std::wstring dir = util::parentDir(file);
    std::unordered_map<std::wstring, std::wstring> srcCache;
    auto srcResolver = [&](const std::wstring& src) -> std::wstring {
        std::wstring s = util::trim(src);
        if (s.empty()) return L"";
        std::wstring low = util::lower(s);
        if (util::startsWith(low, L":/") || util::startsWith(low, L"http:") || util::startsWith(low, L"https:") ||
            util::startsWith(low, L"data:") || util::startsWith(low, L"file:") || util::startsWith(low, L"javascript:") ||
            util::startsWith(low, L"//")) return s;
        std::wstring rel = util::urlDecode(s);
        size_t cut = rel.find_first_of(L"#?");
        if (cut != std::wstring::npos) rel.resize(cut);
        for (auto& c : rel) if (c == L'/') c = L'\\';
        if (rel.empty()) return s;
        // Never read files with an absolute path or outside the HTML folder.
        bool absolute = (rel.size() >= 2 && rel[1] == L':') || rel[0] == L'\\';
        if (absolute) return s;
        std::wstring full = util::joinPath(dir, rel);
        if (!util::isPathInside(dir, full)) return s;
        std::wstring key = util::lower(fullPathOf(full));
        auto cached = srcCache.find(key);
        if (cached != srcCache.end()) return cached->second;
        if (!util::fileExists(full)) return s;
        std::string data;
        if (!util::readFile(full, data)) return s;
        std::wstring err;
        std::wstring rid = store.addResourceFromData(L"", util::baseName(full), data, &err);
        if (rid.empty()) return s;
        ++res.resources;
        std::wstring link = L":/" + rid;
        srcCache[key] = link;
        return link;
    };
    std::wstring body = htmlToMarkdown(extractHtmlBody(html), nullptr, srcResolver);
    int64_t now = util::nowMs();
    Note n;
    n.id = util::uuid32(); n.parentId = folderId; n.title = title; n.body = body;
    n.created = n.updated = n.userCreated = n.userUpdated = now;
    n.source = L"jopxp"; n.sourceApplication = L"net.jopxp";
    if (!store.importNote(n)) {
        if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create note: " + title);
        return res;
    }
    store.syncNoteResources(n.id);
    ++res.notes;
    return res;
}

ImportResult importTextSingle(Store& store, const std::wstring& file, const std::wstring& folderId, ImportResult& res) {
    std::string bytes;
    if (!util::readFile(file, bytes)) {
        if (res.warnings.size() < 60) res.warnings.push_back(L"Could not read " + util::baseName(file));
        return res;
    }
    std::wstring text = decodeTextBytes(bytes);
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    text = normalizeNewlines(text);
    std::wstring title = util::fileNameNoExt(util::baseName(file));
    if (title.empty()) title = L"Untitled";
    int64_t now = util::nowMs();
    Note n;
    n.id = util::uuid32(); n.parentId = folderId; n.title = title; n.body = text;
    n.created = n.updated = n.userCreated = n.userUpdated = now;
    n.source = L"jopxp"; n.sourceApplication = L"net.jopxp";
    if (!store.importNote(n)) {
        if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create note: " + title);
        return res;
    }
    store.syncNoteResources(n.id);
    ++res.notes;
    return res;
}

// Find folders whose tree contains at least one file matching the predicate.
// Used to skip empty folders and to fail before creating any notebooks.
std::set<std::wstring> foldersWithMatchingFiles(const std::wstring& root,
                                                const std::function<bool(const std::wstring&)>& match) {
    std::set<std::wstring> result;
    std::function<bool(const std::wstring&, int)> scan = [&](const std::wstring& cur, int depth) -> bool {
        if (depth > 32) return false;
        bool any = false;
        for (const auto& name : util::listDir(cur, false)) {
            if (match(name)) { any = true; break; }
        }
        for (const auto& sub : util::listDir(cur, true)) {
            std::wstring low = util::lower(sub);
            if (util::startsWith(low, L".") || low == L"_resources") continue;
            if (scan(util::joinPath(cur, sub), depth + 1)) any = true;
        }
        if (any) result.insert(util::lower(fullPathOf(cur)));
        return any;
    };
    scan(root, 0);
    return result;
}

} // namespace

// ============================================================================
// Public API
// ============================================================================

ImportResult importJex(Store& store, const std::wstring& jexFile) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    std::string bytes;
    if (!util::readFile(jexFile, bytes)) return ImportResult::fail(L"Cannot read the archive: " + jexFile);
    if (bytes.size() < 512) return ImportResult::fail(L"The file is not a valid JEX archive.");
    std::vector<RawFile> entries;
    std::wstring err;
    if (!readTar(bytes, entries, err)) return ImportResult::fail(err);
    if (entries.empty()) return ImportResult::fail(L"The archive is empty or not a valid JEX file.");
    ImportResult r = importRawEntries(store, entries);
    if (!r.ok) return r;
    if (r.notes == 0 && r.folders == 0 && r.tags == 0 && r.resources == 0)
        return ImportResult::fail(L"No Joplin items were found in the archive.");
    return r;
}

ExportResult exportJex(Store& store, const std::wstring& jexFile) {
    if (!store.isOpen()) return ExportResult::fail(L"The note store is not open.");
    std::vector<RawFile> entries;
    ExportResult r = exportItems(store, entries);
    if (!r.ok) return r;
    std::string tar = makeTar(entries);
    if (!util::writeFile(jexFile, tar)) return ExportResult::fail(L"Cannot write the archive: " + jexFile);
    return r;
}

ImportResult importRawDir(Store& store, const std::wstring& dir) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    if (!util::dirExists(dir)) return ImportResult::fail(L"Folder not found: " + dir);
    std::vector<RawFile> entries;
    std::vector<std::wstring> files = util::listDir(dir, false);
    for (const auto& name : files) {
        if (!endsWithNoCase(name, L".md")) continue;
        std::string data;
        if (util::readFile(util::joinPath(dir, name), data)) entries.push_back({ name, data });
    }
    std::wstring rdir = util::joinPath(dir, L"resources");
    if (util::dirExists(rdir)) {
        for (const auto& name : util::listDir(rdir, false)) {
            std::string data;
            if (util::readFile(util::joinPath(rdir, name), data)) entries.push_back({ L"resources/" + name, data });
        }
    }
    if (entries.empty()) return ImportResult::fail(L"No Joplin export items were found in this folder.");
    return importRawEntries(store, entries);
}

ImportResult importEnex(Store& store, const std::wstring& enexFile) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    std::string bytes;
    if (!util::readFile(enexFile, bytes)) return ImportResult::fail(L"Cannot read the file: " + enexFile);
    std::wstring xml = decodeTextBytes(bytes);
    if (!xml.empty() && xml[0] == 0xFEFF) xml.erase(0, 1);
    std::wstring low = util::lower(xml);
    ImportResult res = ImportResult::success();
    std::wstring nbTitle = util::fileNameNoExt(util::baseName(enexFile));
    if (nbTitle.empty()) nbTitle = L"Evernote";
    std::wstring folderId;
    auto etc = [&](const std::wstring& msg) { if (res.warnings.size() < 60) res.warnings.push_back(msg); };
    auto ensureFolder = [&]() -> std::wstring {
        if (!folderId.empty()) return folderId;
        folderId = store.addFolder(nbTitle, L"");
        if (!folderId.empty()) ++res.folders;
        return folderId;
    };
    // Cache existing tags for the whole import instead of reloading them for
    // every <tag> element of every note.
    std::vector<Tag> allTags = store.tags();
    size_t pos = 0;
    while (true) {
        size_t s1 = low.find(L"<note>", pos);
        size_t s2 = low.find(L"<note ", pos);
        size_t ns = s1;
        if (s2 != std::wstring::npos && (ns == std::wstring::npos || s2 < ns)) ns = s2;
        if (ns == std::wstring::npos) break;
        size_t ne = low.find(L"</note>", ns);
        if (ne == std::wstring::npos) break;
        std::wstring block = xml.substr(ns, ne - ns);
        pos = ne + 7;
        std::wstring clean;
        std::map<std::wstring, std::wstring> mediaId, mediaTitle, mediaMime;
        {
            std::wstring bl = util::lower(block);
            size_t rp = 0;
            while (rp <= block.size()) {
                size_t r1 = bl.find(L"<resource>", rp);
                size_t r2 = bl.find(L"<resource ", rp);
                size_t rs = r1;
                if (r2 != std::wstring::npos && (rs == std::wstring::npos || r2 < rs)) rs = r2;
                if (rs == std::wstring::npos) { clean += block.substr(rp); break; }
                clean += block.substr(rp, rs - rp);
                size_t re = bl.find(L"</resource>", rs);
                if (re == std::wstring::npos) break;
                std::wstring rblock = block.substr(rs, re - rs);
                rp = re + 11;
                std::wstring mime = util::trim(xmlValue(rblock, L"mime"));
                std::wstring fileName = util::trim(xmlValue(rblock, L"file-name"));
                if (fileName.empty()) fileName = util::trim(xmlValue(rblock, L"filename"));
                std::wstring b64 = xmlValue(rblock, L"data");
                std::string data = util::base64Decode(util::narrow(b64));
                if (data.empty()) { etc(L"Skipped an empty or unreadable Evernote attachment."); continue; }
                if (fileName.empty()) {
                    std::wstring ext = extForMime(mime);
                    fileName = ext.empty() ? L"attachment" : (L"attachment." + ext);
                }
                std::wstring err;
                std::wstring rid = store.addResourceFromData(L"", fileName, data, &err);
                if (rid.empty()) { etc(L"Could not save attachment " + fileName + L": " + err); continue; }
                ++res.resources;
                std::wstring hash = util::lower(util::widen(md5Hex(data)));
                mediaId[hash] = rid;
                mediaTitle[hash] = fileName;
                mediaMime[hash] = util::lower(util::trim(mime));
            }
        }
        std::wstring title = util::trim(xmlValue(clean, L"title"));
        if (title.empty()) title = L"Untitled";
        std::wstring content = xmlValue(clean, L"content");
        int64_t created = parseEnexTime(xmlValue(clean, L"created"));
        int64_t updated = parseEnexTime(xmlValue(clean, L"updated"));
        int64_t now = util::nowMs();
        if (created <= 0) created = now;
        if (updated <= 0) updated = created;
        if (updated < created) updated = created;
        auto mediaResolver = [&](const std::wstring& hash, const std::wstring& type) -> std::wstring {
            auto it = mediaId.find(hash);
            if (it == mediaId.end()) return L"";
            std::wstring mime = mediaMime[hash];
            bool image = util::startsWith(mime, L"image/") || util::startsWith(type, L"image/");
            return (image ? L"![" : L"[") + mediaTitle[hash] + L"](:/" + it->second + L")";
        };
        std::wstring body = htmlToMarkdown(content, mediaResolver, nullptr);
        std::wstring pid = ensureFolder();
        if (pid.empty()) return ImportResult::fail(L"Cannot create notebook: " + nbTitle);
        Note n;
        n.id = util::uuid32(); n.parentId = pid; n.title = title; n.body = body;
        n.created = created; n.updated = updated;
        n.userCreated = created; n.userUpdated = updated;
        n.source = L"evernote"; n.sourceApplication = L"net.jopxp";
        if (!store.importNote(n)) { etc(L"Could not create note: " + title); continue; }
        store.syncNoteResources(n.id);
        ++res.notes;
        std::vector<std::wstring> tagIds;
        std::wstring clow = util::lower(clean);
        size_t tp = 0;
        while (true) {
            size_t ts = 0;
            if (findTagCI(clow, L"tag", tp, &ts) == std::wstring::npos) break;
            size_t te = findCloseTagCI(clow, L"tag", ts);
            if (te == std::wstring::npos) break;
            std::wstring tname = util::trim(decodeHtmlEntities(clean.substr(ts, te - ts)));
            tp = te + 5;
            if (tname.empty()) continue;
            std::wstring tid;
            for (const Tag& old : allTags) if (util::lower(old.title) == util::lower(tname)) { tid = old.id; break; }
            if (tid.empty()) {
                tid = store.addTag(tname);
                if (!tid.empty()) {
                    ++res.tags;
                    Tag added;
                    added.id = tid; added.title = tname;
                    allTags.push_back(std::move(added));
                }
            }
            if (!tid.empty() && std::find(tagIds.begin(), tagIds.end(), tid) == tagIds.end()) tagIds.push_back(tid);
        }
        if (!tagIds.empty()) store.setNoteTags(n.id, tagIds);
    }
    if (res.notes == 0) return ImportResult::fail(L"No notes were found in the Evernote file.");
    return res;
}

ImportResult importHtmlFiles(Store& store, const std::wstring& path) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    bool isFile = util::fileExists(path);
    bool isDir = util::dirExists(path);
    if (!isFile && !isDir) return ImportResult::fail(L"File or folder not found: " + path);
    std::wstring rootTitle = isFile ? util::fileNameNoExt(util::baseName(path)) : util::baseName(path);
    if (rootTitle.empty()) rootTitle = L"Imported";
    auto isHtmlName = [](const std::wstring& name) -> bool {
        return endsWithNoCase(name, L".html") || endsWithNoCase(name, L".htm");
    };
    ImportResult res = ImportResult::success();
    if (isFile) {
        std::wstring folderId = store.addFolder(rootTitle, L"");
        if (folderId.empty()) return ImportResult::fail(L"Cannot create notebook: " + rootTitle);
        ++res.folders;
        importHtmlSingle(store, path, folderId, res);
    } else {
        std::set<std::wstring> withFiles = foldersWithMatchingFiles(path, isHtmlName);
        if (withFiles.empty()) return ImportResult::fail(L"No HTML files were found.");
        std::function<void(const std::wstring&, const std::wstring&, const std::wstring&, int)> walk;
        walk = [&](const std::wstring& curDir, const std::wstring& nbTitle, const std::wstring& parentNb, int depth) {
            if (depth > 32) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Folder nesting is too deep; skipped " + curDir);
                return;
            }
            std::wstring folderId;
            auto ensureFolder = [&]() -> std::wstring {
                if (!folderId.empty()) return folderId;
                folderId = store.addFolder(nbTitle.empty() ? L"Imported" : nbTitle, parentNb);
                if (!folderId.empty()) ++res.folders;
                return folderId;
            };
            for (const auto& name : util::listDir(curDir, false)) {
                if (!isHtmlName(name)) continue;
                std::wstring fid = ensureFolder();
                if (fid.empty()) continue;
                importHtmlSingle(store, util::joinPath(curDir, name), fid, res);
            }
            for (const auto& sub : util::listDir(curDir, true)) {
                std::wstring low = util::lower(sub);
                if (util::startsWith(low, L".") || low == L"_resources") continue;
                std::wstring fullSub = util::joinPath(curDir, sub);
                if (!withFiles.count(util::lower(fullPathOf(fullSub)))) continue;
                walk(fullSub, sub, ensureFolder(), depth + 1);
            }
        };
        walk(path, rootTitle, L"", 0);
    }
    if (res.notes == 0) {
        ImportResult fail = ImportResult::fail(L"No HTML files were found.");
        return fail;
    }
    return res;
}

ImportResult importTextFiles(Store& store, const std::wstring& path) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    bool isFile = util::fileExists(path);
    bool isDir = util::dirExists(path);
    if (!isFile && !isDir) return ImportResult::fail(L"File or folder not found: " + path);
    auto isTextName = [](const std::wstring& name) -> bool {
        return endsWithNoCase(name, L".txt") || endsWithNoCase(name, L".text") || endsWithNoCase(name, L".log") ||
               endsWithNoCase(name, L".md") || endsWithNoCase(name, L".markdown");
    };
    std::wstring rootTitle = isFile ? util::fileNameNoExt(util::baseName(path)) : util::baseName(path);
    if (rootTitle.empty()) rootTitle = L"Imported";
    ImportResult res = ImportResult::success();
    if (isFile) {
        if (!isTextName(util::baseName(path))) return ImportResult::fail(L"This is not a text file: " + util::baseName(path));
        std::wstring folderId = store.addFolder(rootTitle, L"");
        if (folderId.empty()) return ImportResult::fail(L"Cannot create notebook: " + rootTitle);
        ++res.folders;
        importTextSingle(store, path, folderId, res);
    } else {
        std::set<std::wstring> withFiles = foldersWithMatchingFiles(path, isTextName);
        if (withFiles.empty()) return ImportResult::fail(L"No text files were found.");
        std::function<void(const std::wstring&, const std::wstring&, const std::wstring&, int)> walk;
        walk = [&](const std::wstring& curDir, const std::wstring& nbTitle, const std::wstring& parentNb, int depth) {
            if (depth > 32) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Folder nesting is too deep; skipped " + curDir);
                return;
            }
            std::wstring folderId;
            auto ensureFolder = [&]() -> std::wstring {
                if (!folderId.empty()) return folderId;
                folderId = store.addFolder(nbTitle.empty() ? L"Imported" : nbTitle, parentNb);
                if (!folderId.empty()) ++res.folders;
                return folderId;
            };
            for (const auto& name : util::listDir(curDir, false)) {
                if (!isTextName(name)) continue;
                std::wstring fid = ensureFolder();
                if (fid.empty()) continue;
                importTextSingle(store, util::joinPath(curDir, name), fid, res);
            }
            for (const auto& sub : util::listDir(curDir, true)) {
                std::wstring low = util::lower(sub);
                if (util::startsWith(low, L".") || low == L"_resources") continue;
                std::wstring fullSub = util::joinPath(curDir, sub);
                if (!withFiles.count(util::lower(fullPathOf(fullSub)))) continue;
                walk(fullSub, sub, ensureFolder(), depth + 1);
            }
        };
        walk(path, rootTitle, L"", 0);
    }
    if (res.notes == 0) return ImportResult::fail(L"No text files were found.");
    return res;
}

ImportResult importNotionFiles(Store& store, const std::wstring& dir) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    if (!util::dirExists(dir)) return ImportResult::fail(L"Folder not found: " + dir);
    bool hasMd = false, hasCsv = false;
    std::function<void(const std::wstring&, int)> scan;
    scan = [&](const std::wstring& cur, int depth) {
        if (depth > 32) return;
        for (const auto& name : util::listDir(cur, false)) {
            if (endsWithNoCase(name, L".md") || endsWithNoCase(name, L".markdown")) hasMd = true;
            else if (endsWithNoCase(name, L".csv")) hasCsv = true;
        }
        for (const auto& sub : util::listDir(cur, true)) {
            if (util::startsWith(sub, L".")) continue;
            scan(util::joinPath(cur, sub), depth + 1);
        }
    };
    scan(dir, 0);
    if (!hasMd && !hasCsv) return ImportResult::fail(L"No Notion Markdown or CSV files were found in this folder.");
    std::wstring rootTitle = util::baseName(dir);
    if (rootTitle.empty()) rootTitle = L"Notion";
    ImportResult res = ImportResult::success();
    if (hasMd) {
        ImportResult mdRes = importMarkdownDir(store, dir, rootTitle);
        if (mdRes.ok || mdRes.notes > 0 || mdRes.folders > 0) {
            res = mdRes;
            res.ok = true;
        } else if (!hasCsv) {
            return mdRes;
        }
    }
    bool csvFolderFailed = false;
    if (hasCsv) {
        // Create the CSV notebook only when a valid table is imported, so a
        // failed CSV import does not leave an empty notebook behind.
        std::wstring folderId;
        bool lookedUp = false;
        auto ensureFolder = [&]() -> std::wstring {
            if (!folderId.empty()) return folderId;
            if (csvFolderFailed) return L"";
            if (!lookedUp) {
                lookedUp = true;
                for (const Folder& f : store.folders()) {
                    if (f.parentId.empty() && util::lower(f.title) == util::lower(rootTitle)) { folderId = f.id; break; }
                }
                if (!folderId.empty()) return folderId;
            }
            folderId = store.addFolder(rootTitle, L"");
            if (!folderId.empty()) ++res.folders;
            else csvFolderFailed = true;
            return folderId;
        };
        std::function<void(const std::wstring&, int)> walk;
        walk = [&](const std::wstring& cur, int depth) {
            if (depth > 32) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Folder nesting is too deep; skipped " + cur);
                return;
            }
            for (const auto& name : util::listDir(cur, false)) {
                if (!endsWithNoCase(name, L".csv")) continue;
                std::string bytes;
                if (!util::readFile(util::joinPath(cur, name), bytes)) {
                    if (res.warnings.size() < 60) res.warnings.push_back(L"Could not read " + name);
                    continue;
                }
                bool ok = false;
                std::wstring body = csvToMarkdown(decodeTextBytes(bytes), ok);
                if (!ok) { ++res.skipped; continue; }
                std::wstring title = util::fileNameNoExt(name);
                if (title.empty()) title = L"Table";
                std::wstring fid = ensureFolder();
                if (fid.empty()) {
                    if (res.warnings.size() < 60) res.warnings.push_back(L"Cannot create notebook: " + rootTitle);
                    continue;
                }
                int64_t now = util::nowMs();
                Note n;
                n.id = util::uuid32(); n.parentId = fid; n.title = title; n.body = body;
                n.created = n.updated = n.userCreated = n.userUpdated = now;
                n.source = L"notion"; n.sourceApplication = L"net.jopxp";
                if (!store.importNote(n)) {
                    if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create note: " + title);
                    continue;
                }
                store.syncNoteResources(n.id);
                ++res.notes;
            }
            for (const auto& sub : util::listDir(cur, true)) {
                if (util::startsWith(sub, L".")) continue;
                walk(util::joinPath(cur, sub), depth + 1);
            }
        };
        walk(dir, 0);
    }
    if (res.notes == 0) {
        if (csvFolderFailed) return ImportResult::fail(L"Cannot create notebook: " + rootTitle);
        return ImportResult::fail(L"No Notion Markdown or CSV files were found in this folder.");
    }
    return res;
}

ExportResult exportMarkdownDir(Store& store, const std::wstring& dir) {
    if (!store.isOpen()) return ExportResult::fail(L"The note store is not open.");
    if (!util::ensureDir(dir)) return ExportResult::fail(L"Cannot create folder: " + dir);
    ExportResult res;
    res.ok = true;

    auto folders = store.folders();
    std::vector<Note> active;
    for (Note& n : store.allNotes()) if (n.deletedTime == 0) active.push_back(std::move(n));

    std::map<std::wstring, std::vector<Folder>> children;
    std::set<std::wstring> known;
    for (const Folder& f : folders) known.insert(f.id);
    std::vector<std::wstring> roots;
    for (const Folder& f : folders) {
        if (!f.parentId.empty() && known.count(f.parentId)) children[f.parentId].push_back(f);
        else roots.push_back(f.id);
    }
    std::map<std::wstring, Folder> folderById;
    for (const Folder& f : folders) folderById[f.id] = f;

    std::map<std::wstring, std::vector<Note>> notesByFolder;
    std::vector<Note> orphans;
    for (Note& n : active) {
        if (known.count(n.parentId)) notesByFolder[n.parentId].push_back(std::move(n));
        else orphans.push_back(std::move(n));
    }

    std::map<std::wstring, std::wstring> folderRelDir;
    std::map<std::wstring, std::wstring> noteRelFile;
    std::map<std::wstring, std::set<std::wstring>> usedNames; // parent rel dir -> names
    std::set<std::wstring> copiedPaths;
    std::set<std::wstring> visited;

    std::function<bool(const std::wstring&, const std::wstring&)> exportFolder;
    exportFolder = [&](const std::wstring& folderId, const std::wstring& parentRel) -> bool {
        if (visited.count(folderId)) return true;
        visited.insert(folderId);
        const Folder& f = folderById[folderId];
        std::wstring name = uniqueFileName(usedNames[parentRel], sanitizeFileBase(f.title.empty() ? L"Untitled notebook" : f.title, 48), L"");
        std::wstring rel = parentRel.empty() ? name : parentRel + L"/" + name;
        std::wstring fullDir = util::joinPath(dir, replaceAllLiteral(rel, L"/", L"\\"));
        if (!util::ensureDir(fullDir)) { res.ok = false; res.error = L"Cannot create folder: " + fullDir; return false; }
        folderRelDir[folderId] = rel;
        ++res.folders;
        auto nit = notesByFolder.find(folderId);
        if (nit != notesByFolder.end()) {
            std::set<std::wstring> used;
            for (const Note& n : nit->second) {
                std::wstring title = n.title.empty() ? md::defaultTitle(n.body) : n.title;
                if (title.empty()) title = L"Untitled";
                std::wstring base = sanitizeFileBase(title, 56) + L"-" + util::lower(n.id.substr(0, std::min<size_t>(8, n.id.size())));
                std::wstring file = uniqueFileName(used, base, L".md");
                std::wstring relFile = rel + L"/" + file;
                if (!util::writeFileText(util::joinPath(fullDir, file), markdownForNote(store, n, fullDir, copiedPaths, res))) {
                    res.ok = false; res.error = L"Cannot write note file: " + relFile; return false;
                }
                noteRelFile[n.id] = relFile;
                ++res.notes;
            }
        }
        auto cit = children.find(folderId);
        if (cit != children.end()) {
            for (const Folder& c : cit->second) if (!exportFolder(c.id, rel)) return false;
        }
        return true;
    };

    for (const auto& rid : roots) if (!exportFolder(rid, L"")) return res;
    for (const Folder& f : folders) if (!visited.count(f.id)) if (!exportFolder(f.id, L"")) return res;

    if (!orphans.empty()) {
        std::wstring name = uniqueFileName(usedNames[L""], L"Unsorted", L"");
        std::wstring fullDir = util::joinPath(dir, name);
        if (!util::ensureDir(fullDir)) { res.ok = false; res.error = L"Cannot create folder: " + fullDir; return res; }
        std::set<std::wstring> used;
        for (const Note& n : orphans) {
            std::wstring title = n.title.empty() ? md::defaultTitle(n.body) : n.title;
            if (title.empty()) title = L"Untitled";
            std::wstring base = sanitizeFileBase(title, 56) + L"-" + util::lower(n.id.substr(0, std::min<size_t>(8, n.id.size())));
            std::wstring file = uniqueFileName(used, base, L".md");
            if (!util::writeFileText(util::joinPath(fullDir, file), markdownForNote(store, n, fullDir, copiedPaths, res))) {
                res.ok = false; res.error = L"Cannot write note file: " + file; return res;
            }
            noteRelFile[n.id] = name + L"/" + file;
            ++res.notes;
        }
        ++res.folders;
    }

    // Root index.md with a marker so Markdown import can recognize it and skip it.
    std::wstring index = L"# JopXP export\n\n" + kExportMarker + L"\n\n";
    index += L"Exported " + util::format(L"%d", res.notes) + L" notes in " + util::format(L"%d", res.folders) + L" notebooks.\n\n";
    for (const Folder& f : folders) {
        auto rit = folderRelDir.find(f.id);
        if (rit == folderRelDir.end()) continue;
        std::wstring ftitle = f.title.empty() ? L"Untitled notebook" : f.title;
        index += L"## " + ftitle + L"\n\n";
        bool any = false;
        auto nit = notesByFolder.find(f.id);
        if (nit != notesByFolder.end()) {
            for (const Note& n : nit->second) {
                auto nf = noteRelFile.find(n.id);
                if (nf == noteRelFile.end()) continue;
                std::wstring title = n.title.empty() ? md::defaultTitle(n.body) : n.title;
                if (title.empty()) title = L"Untitled";
                std::wstring link = replaceAllLiteral(nf->second, L"\\", L"/");
                index += L"- [" + title + L"](" + util::urlEncode(link) + L")\n";
                any = true;
            }
        }
        if (!any) {
            index += L"_Notebook: `" + replaceAllLiteral(rit->second, L"/", L"\\") + L"`_\n";
        }
        index += L"\n";
    }
    if (!orphans.empty()) {
        index += L"## Unsorted\n\n";
        for (const Note& n : orphans) {
            auto nf = noteRelFile.find(n.id);
            if (nf == noteRelFile.end()) continue;
            std::wstring title = n.title.empty() ? md::defaultTitle(n.body) : n.title;
            if (title.empty()) title = L"Untitled";
            index += L"- [" + title + L"](" + util::urlEncode(nf->second) + L")\n";
        }
        index += L"\n";
    }
    if (!util::writeFileText(util::joinPath(dir, L"index.md"), index)) {
        res.ok = false; res.error = L"Cannot write index.md.";
    }
    return res;
}

ImportResult importMarkdownDir(Store& store, const std::wstring& dir, const std::wstring& rootNotebookTitle) {
    if (!store.isOpen()) return ImportResult::fail(L"The note store is not open.");
    if (!util::dirExists(dir)) return ImportResult::fail(L"Folder not found: " + dir);
    ImportResult res = ImportResult::success();
    std::wstring rootFull = util::lower(fullPathOf(dir));
    while (rootFull.size() > 3 && (rootFull.back() == L'\\' || rootFull.back() == L'/')) rootFull.pop_back();

    static const int kMaxDepth = 32;
    // Load tags once; new tags are appended to this cache as they are added.
    std::vector<Tag> existingTags = store.tags();
    // Recursive walker where the notebook title is explicit.
    std::function<void(const std::wstring&, const std::wstring&, const std::wstring&, int)> walkDir;
    walkDir = [&](const std::wstring& curDir, const std::wstring& notebookTitle, const std::wstring& parentNotebook, int depth) {
        if (depth > kMaxDepth) { if (res.warnings.size() < 60) res.warnings.push_back(L"Folder nesting is too deep; skipped " + curDir); return; }
        std::vector<std::wstring> files = util::listDir(curDir, false);
        bool skipNotebook = false;
        if (depth == 0) {
            for (const auto& name : files) {
                if (util::lower(name) == L"index.md") {
                    std::wstring txt;
                    if (util::readFileText(util::joinPath(curDir, name), txt) && txt.find(kExportMarker) != std::wstring::npos) skipNotebook = true;
                }
            }
        }
        std::wstring notebookId;
        if (!skipNotebook) {
            notebookId = store.addFolder(notebookTitle.empty() ? L"Imported" : notebookTitle, parentNotebook);
            if (notebookId.empty()) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create notebook: " + notebookTitle);
                return;
            }
            ++res.folders;
        }
        std::wstring childParent = skipNotebook ? parentNotebook : notebookId;
        std::wstring lazyRootId = notebookId;

        for (const auto& name : files) {
            if (!endsWithNoCase(name, L".md") && !endsWithNoCase(name, L".markdown")) continue;
            std::wstring full = util::joinPath(curDir, name);
            std::wstring text;
            if (!util::readFileText(full, text)) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Could not read " + name);
                continue;
            }
            if (depth == 0 && util::lower(name) == L"index.md" && text.find(kExportMarker) != std::wstring::npos) continue;

            std::wstring body;
            FrontMatter fm = parseFrontMatter(text, body);
            std::wstring noteTitle = fm.title;
            if (noteTitle.empty()) noteTitle = md::defaultTitle(body);
            if (noteTitle.empty()) noteTitle = util::fileNameNoExt(name);
            if (noteTitle.empty()) noteTitle = L"Untitled";

            std::vector<std::wstring> warnings;
            body = importLocalLinks(store, body, curDir, rootFull, res, warnings);
            for (const auto& w : warnings) if (res.warnings.size() < 60) res.warnings.push_back(w);

            if (lazyRootId.empty()) {
                lazyRootId = store.addFolder(notebookTitle.empty() ? L"Imported" : notebookTitle, parentNotebook);
                if (lazyRootId.empty()) { if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create notebook for loose notes."); continue; }
                ++res.folders;
            }
            int64_t now = util::nowMs();
            Note n;
            n.id = util::uuid32();
            n.parentId = lazyRootId;
            n.title = noteTitle;
            n.body = body;
            n.created = fm.created > 0 ? fm.created : now;
            n.updated = fm.updated > 0 ? fm.updated : now;
            n.userCreated = n.created;
            n.userUpdated = n.updated;
            n.source = L"jopxp";
            n.sourceApplication = L"net.jopxp";
            if (!store.importNote(n)) {
                if (res.warnings.size() < 60) res.warnings.push_back(L"Could not create note: " + noteTitle);
                continue;
            }
            store.syncNoteResources(n.id);
            std::vector<std::wstring> tagIds;
            for (const auto& tg : fm.tags) {
                std::wstring t = util::trim(tg);
                if (t.empty()) continue;
                std::wstring found;
                for (const Tag& old : existingTags) if (util::lower(old.title) == util::lower(t)) { found = old.id; break; }
                if (!found.empty()) {
                    if (std::find(tagIds.begin(), tagIds.end(), found) == tagIds.end()) tagIds.push_back(found);
                    continue;
                }
                std::wstring tid = store.addTag(t);
                if (!tid.empty()) {
                    Tag added;
                    added.id = tid; added.title = t;
                    existingTags.push_back(std::move(added));
                    if (std::find(tagIds.begin(), tagIds.end(), tid) == tagIds.end()) tagIds.push_back(tid);
                    ++res.tags;
                }
            }
            if (!tagIds.empty()) store.setNoteTags(n.id, tagIds);
            ++res.notes;
        }

        std::vector<std::wstring> subdirs = util::listDir(curDir, true);
        for (const auto& sub : subdirs) {
            std::wstring low = util::lower(sub);
            if (low == L"_resources" || util::startsWith(low, L".")) continue;
            walkDir(util::joinPath(curDir, sub), sub, childParent, depth + 1);
        }
    };

    std::wstring rootTitle = util::trim(rootNotebookTitle);
    if (rootTitle.empty()) rootTitle = util::baseName(dir);
    if (rootTitle.empty()) rootTitle = L"Imported";
    walkDir(dir, rootTitle, L"", 0);
    if (res.notes == 0 && res.folders == 0) {
        res.ok = false;
        res.error = L"No Markdown files were found in this folder.";
    }
    return res;
}

// ---------------------------------------------------------------- HTML export

ExportResult exportHtmlDir(Store& store, const std::wstring& dir) {
    if (!store.isOpen()) return ExportResult::fail(L"The note store is not open.");
    if (!util::ensureDir(dir)) return ExportResult::fail(L"Cannot create folder: " + dir);
    ExportResult res;
    res.ok = true;

    static const wchar_t* kCss =
        L"body{font-family:Verdana,Tahoma,Arial,sans-serif;font-size:14px;line-height:1.6;color:#24292f;background:#f6f8fa;margin:0;padding:0;}\n"
        L".page{max-width:820px;margin:0 auto;padding:28px 36px 56px 36px;background:#ffffff;min-height:100%;}\n"
        L"a{color:#0b5cad;}\n"
        L"h1,h2,h3,h4,h5,h6{font-family:Tahoma,Verdana,Arial,sans-serif;color:#1f2933;line-height:1.25;margin:1.4em 0 0.5em 0;}\n"
        L"h1{font-size:28px;border-bottom:1px solid #e1e4e8;padding-bottom:8px;}\n"
        L"h2{font-size:22px;border-bottom:1px solid #eaecef;padding-bottom:5px;}\n"
        L"h3{font-size:18px;} h4{font-size:16px;} h5,h6{font-size:14px;}\n"
        L"p{margin:0.6em 0;}\n"
        L"code{font-family:'Courier New',Courier,monospace;font-size:13px;background:#f0f2f5;padding:1px 4px;border:1px solid #e1e4e8;}\n"
        L"pre{font-family:'Courier New',Courier,monospace;font-size:13px;line-height:1.45;background:#f0f2f5;border:1px solid #d8dee4;padding:12px 14px;overflow:auto;white-space:pre-wrap;}\n"
        L"pre code{background:transparent;border:0;padding:0;}\n"
        L"blockquote{margin:0.8em 0;padding:4px 16px;border-left:4px solid #c8d1da;color:#57606a;background:#f8fafc;}\n"
        L"table{border-collapse:collapse;margin:12px 0;width:auto;}\n"
        L"th,td{border:1px solid #d0d7de;padding:6px 12px;text-align:left;vertical-align:top;}\n"
        L"th{background:#eef2f6;font-weight:bold;}\n"
        L"img{max-width:100%;height:auto;}\n"
        L"hr{border:0;border-top:1px solid #d8dee4;margin:24px 0;}\n"
        L".meta{color:#6a737d;font-size:12px;margin:6px 0 18px 0;}\n"
        L".nav{font-size:13px;margin-bottom:14px;}\n"
        L"ul.notes{list-style:none;padding-left:0;} ul.notes li{padding:5px 0;border-bottom:1px solid #f0f2f5;}\n"
        L"ul.notes .date{color:#6a737d;font-size:12px;margin-left:8px;}\n"
        L".notebook{margin:26px 0;} .notebook h2{font-size:19px;border-bottom:1px solid #eaecef;}\n"
        L"@media print{body{background:#fff;} .page{padding:0;max-width:none;}}\n";
    if (!util::writeFileText(util::joinPath(dir, L"style.css"), kCss)) return ExportResult::fail(L"Cannot write style.css.");

    auto folders = store.folders();
    std::vector<Note> active;
    for (Note& n : store.allNotes()) if (n.deletedTime == 0) active.push_back(std::move(n));
    std::map<std::wstring, Folder> fmap;
    for (const Folder& f : folders) fmap[f.id] = f;

    std::set<std::wstring> usedPages;
    std::map<std::wstring, std::wstring> pageName;
    std::map<std::wstring, std::vector<Note>> notesByFolder;
    for (Note& n : active) {
        std::wstring title = n.title.empty() ? md::defaultTitle(n.body) : n.title;
        if (title.empty()) title = L"Untitled";
        std::wstring base = sanitizeFileBase(title, 48) + L"-" + util::lower(n.id.substr(0, std::min<size_t>(8, n.id.size())));
        pageName[n.id] = uniqueFileName(usedPages, base, L".html");
        notesByFolder[n.parentId].push_back(std::move(n));
    }

    std::wstring resDir = util::joinPath(dir, L"_resources");
    std::set<std::wstring> copied;
    auto renderPage = [&](const Note& n, const std::wstring& notebookTitle) -> bool {
        std::wstring body = rewriteResourceLinks(n.body, [&](const std::wstring& rid) -> std::wstring {
            Resource r = store.resource(rid);
            if (r.id.empty()) return L"";
            std::wstring name = resourceExportName(r);
            std::wstring dest = util::joinPath(resDir, name);
            if (!copied.count(util::lower(dest))) {
                if (util::copyFile(store.resourcePath(r), dest)) { copied.insert(util::lower(dest)); ++res.resources; }
                else return L"";
            }
            return L"_resources/" + name;
        });
        std::wstring html;
        html += L"<!DOCTYPE html>\n<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\">\n";
        html += L"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
        html += L"<title>" + util::htmlEscape(n.title.empty() ? L"Untitled" : n.title) + L" - JopXP export</title>\n";
        html += L"<link rel=\"stylesheet\" href=\"style.css\">\n</head><body><div class=\"page\">\n";
        html += L"<div class=\"nav\"><a href=\"index.html\">&larr; All notes</a></div>\n";
        html += L"<h1>" + util::htmlEscape(n.title.empty() ? md::defaultTitle(n.body) : n.title) + L"</h1>\n";
        html += L"<div class=\"meta\">" + util::htmlEscape(notebookTitle.empty() ? L"Unsorted" : notebookTitle) + L" &middot; " + util::htmlEscape(util::formatDateTime(n.updated, true, true)) + L"</div>\n";
        html += L"<article>\n" + md::renderHtml(body) + L"\n</article>\n";
        html += L"</div></body></html>\n";
        if (!util::writeFileText(util::joinPath(dir, pageName[n.id]), html)) {
            res.ok = false; res.error = L"Cannot write note page: " + pageName[n.id];
            return false;
        }
        return true;
    };

    for (const auto& kv : notesByFolder) {
        std::wstring nb = fmap.count(kv.first) ? fmap[kv.first].title : L"Unsorted";
        for (const Note& n : kv.second) {
            if (!renderPage(n, nb)) return res;
            ++res.notes;
        }
    }

    // index.html
    std::wstring idx;
    idx += L"<!DOCTYPE html>\n<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\">\n";
    idx += L"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
    idx += L"<title>JopXP export</title>\n<link rel=\"stylesheet\" href=\"style.css\">\n</head><body><div class=\"page\">\n";
    idx += L"<h1>JopXP export</h1>\n";
    idx += L"<div class=\"meta\">" + util::format(L"%d", res.notes) + L" notes in " + util::format(L"%d", (int)folders.size()) + L" notebooks &middot; exported " + util::htmlEscape(util::formatDateTime(util::nowMs(), true, true)) + L"</div>\n";

    auto addNotebook = [&](const Folder& f) {
        std::wstring title = f.title.empty() ? L"Untitled notebook" : f.title;
        idx += L"<div class=\"notebook\"><h2>" + util::htmlEscape(title) + L"</h2>\n";
        auto it = notesByFolder.find(f.id);
        if (it == notesByFolder.end() || it->second.empty()) {
            idx += L"<p class=\"meta\">This notebook has no notes.</p>\n";
        } else {
            idx += L"<ul class=\"notes\">\n";
            for (const Note& n : it->second) {
                std::wstring nt = n.title.empty() ? md::defaultTitle(n.body) : n.title;
                if (nt.empty()) nt = L"Untitled";
                idx += L"<li><a href=\"" + util::htmlEscape(util::urlEncode(pageName[n.id])) + L"\">" + util::htmlEscape(nt) + L"</a><span class=\"date\">" + util::htmlEscape(util::formatDateTime(n.updated, false, true)) + L"</span></li>\n";
            }
            idx += L"</ul>\n";
        }
        idx += L"</div>\n";
    };
    for (const Folder& f : folders) addNotebook(f);
    std::vector<const Note*> orphans;
    auto oit = notesByFolder.find(L"");
    if (oit != notesByFolder.end()) {
        for (const Note& n : oit->second) orphans.push_back(&n);
    }
    for (const auto& kv : notesByFolder) {
        if (fmap.count(kv.first) || kv.first.empty()) continue;
        for (const Note& n : kv.second) orphans.push_back(&n);
    }
    if (!orphans.empty()) {
        idx += L"<div class=\"notebook\"><h2>Unsorted</h2>\n<ul class=\"notes\">\n";
        for (const Note* np : orphans) {
            const Note& n = *np;
            std::wstring nt = n.title.empty() ? md::defaultTitle(n.body) : n.title;
            if (nt.empty()) nt = L"Untitled";
            idx += L"<li><a href=\"" + util::htmlEscape(util::urlEncode(pageName[n.id])) + L"\">" + util::htmlEscape(nt) + L"</a><span class=\"date\">" + util::htmlEscape(util::formatDateTime(n.updated, false, true)) + L"</span></li>\n";
        }
        idx += L"</ul></div>\n";
    }
    idx += L"</div></body></html>\n";
    if (!util::writeFileText(util::joinPath(dir, L"index.html"), idx)) return ExportResult::fail(L"Cannot write index.html.");
    res.folders = (int)folders.size();
    return res;
}
