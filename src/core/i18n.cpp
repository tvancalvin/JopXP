// JopXP - localization string tables
#include "i18n.h"
#include "util.h"
#include <cstdarg>
#include <map>
#include <utility>

namespace i18n {

namespace {

std::map<std::wstring, std::wstring> g_strings;
std::wstring g_language = L"en";

std::wstring unescape(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        wchar_t c = raw[i];
        if (c == L'\\' && i + 1 < raw.size()) {
            wchar_t n = raw[++i];
            if (n == L'n') out += L'\n';
            else if (n == L'r') out += L'\r';
            else if (n == L't') out += L'\t';
            else if (n == L'\\') out += L'\\';
            else if (n == L'=') out += L'=';
            else { out += L'\\'; out += n; }
        } else {
            out += c;
        }
    }
    return out;
}

bool readPairs(const std::wstring& path, std::map<std::wstring, std::wstring>& out, std::wstring* err) {
    std::wstring text;
    if (!util::readFileText(path, text)) {
        if (err) *err = L"Cannot read " + path;
        return false;
    }
    std::map<std::wstring, std::wstring> parsed;
    size_t pos = 0;
    int lineNo = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        ++lineNo;
        if (lineNo == 1 && !line.empty() && line[0] == 0xFEFF) line.erase(0, 1);
        std::wstring trimmed = util::trim(line);
        if (!trimmed.empty() && trimmed[0] != L'#') {
            size_t eq = std::wstring::npos;
            for (size_t i = 0; i < line.size(); ++i) {
                if (line[i] == L'\\' && i + 1 < line.size()) { ++i; continue; }
                if (line[i] == L'=') { eq = i; break; }
            }
            if (eq == std::wstring::npos) {
                if (err) *err = util::format(L"%s:%d: missing '='", path.c_str(), lineNo);
                return false;
            }
            std::wstring key = unescape(util::trim(line.substr(0, eq)));
            if (key.empty()) {
                if (err) *err = util::format(L"%s:%d: empty key", path.c_str(), lineNo);
                return false;
            }
            parsed[key] = unescape(util::trim(line.substr(eq + 1)));
        }
        if (end == text.size()) break;
        pos = end + 1;
    }
    out = std::move(parsed);
    return true;
}

std::wstring codeBase(const std::wstring& code) {
    std::wstring c = util::lower(util::trim(code));
    size_t cut = c.find_first_of(L"-_");
    if (cut != std::wstring::npos) c = c.substr(0, cut);
    return c;
}

} // namespace

const std::vector<LanguageInfo>& languages() {
    static const std::vector<LanguageInfo> table = {
        { L"en", L"English" },
        { L"es", L"Espa\u00f1ol" },
        { L"fr", L"Fran\u00e7ais" }
    };
    return table;
}

std::wstring normalizeLanguage(const std::wstring& code) {
    std::wstring c = codeBase(code);
    for (const auto& lang : languages()) {
        if (c == lang.code) return lang.code;
    }
    return L"en";
}

std::wstring current() { return g_language; }

bool loadLanguage(const std::wstring& dir, const std::wstring& code, std::wstring* err) {
    std::wstring lang = normalizeLanguage(code);
    std::map<std::wstring, std::wstring> table;
    std::wstring enErr;
    if (!readPairs(util::joinPath(dir, L"en.ini"), table, &enErr)) {
        g_strings.clear();
        g_language = L"en";
        if (err) *err = enErr;
        return false;
    }
    if (lang != L"en") {
        std::map<std::wstring, std::wstring> local;
        std::wstring localErr;
        if (!readPairs(util::joinPath(dir, lang + L".ini"), local, &localErr)) {
            g_strings.swap(table);
            g_language = L"en";
            if (err) *err = localErr;
            return false;
        }
        for (const auto& item : local) table[item.first] = item.second;
    }
    g_strings.swap(table);
    g_language = lang;
    if (err) err->clear();
    return true;
}

std::wstring tr(const wchar_t* key) {
    if (!key) return L"";
    auto it = g_strings.find(key);
    return it != g_strings.end() ? it->second : std::wstring(key);
}

std::wstring trf(const wchar_t* key, ...) {
    std::wstring fmt = tr(key);
    va_list ap;
    va_start(ap, key);
    std::wstring out = util::vformat(fmt.c_str(), ap);
    va_end(ap);
    return out;
}

} // namespace i18n
