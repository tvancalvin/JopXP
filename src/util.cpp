// JopXP - utility helpers
#include "util.h"
#include <shlobj.h>
#include <wincrypt.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <algorithm>
#include <ctime>

namespace util {

static std::wstring g_logPath;

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) {
        n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), nullptr, 0);
        if (n <= 0) return std::wstring();
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), &out[0], n);
        return out;
    }
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring format(const wchar_t* fmt, ...) {
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(buf, 2047, fmt, ap);
    va_end(ap);
    if (n < 0) n = 2047;
    if (n > 2047) n = 2047;
    buf[n] = 0;
    return std::wstring(buf, (size_t)n);
}

std::string formatA(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)sizeof(buf) - 1;
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
    return std::string(buf, (size_t)n);
}

std::wstring trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n' || s[a] == 0xFEFF)) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

std::wstring lower(std::wstring s) {
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
    return s;
}

std::wstring upper(std::wstring s) {
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = (wchar_t)(c - 32);
    return s;
}

bool startsWith(const std::wstring& s, const std::wstring& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

bool endsWith(const std::wstring& s, const std::wstring& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

bool contains(const std::wstring& s, const std::wstring& part) {
    return s.find(part) != std::wstring::npos;
}

std::wstring replaceAll(std::wstring s, const std::wstring& from, const std::wstring& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::wstring::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

std::vector<std::wstring> split(const std::wstring& s, wchar_t sep, bool keepEmpty) {
    std::vector<std::wstring> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == sep) {
            std::wstring p = s.substr(start, i - start);
            if (keepEmpty || !p.empty()) out.push_back(p);
            start = i + 1;
        }
    }
    return out;
}

std::wstring join(const std::vector<std::wstring>& parts, const std::wstring& sep) {
    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

int64_t nowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000ULL) - 11644473600000LL;
}

std::wstring isoTime(int64_t ms) {
    if (ms <= 0) return L"";
    ULARGE_INTEGER u;
    u.QuadPart = (ULONGLONG)(ms + 11644473600000LL) * 10000ULL;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    return format(L"%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

int64_t parseIsoTime(const std::wstring& iso) {
    std::wstring s = trim(iso);
    if (s.empty()) return 0;
    // Already numeric (some exports use raw milliseconds).
    bool allDigits = true;
    for (wchar_t c : s) if (c < L'0' || c > L'9') { allDigits = false; break; }
    if (allDigits) {
        if (s.size() >= 12) return _wtoi64(s.c_str());
        return 0;
    }
    int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0, ms = 0;
    int n = swscanf(s.c_str(), L"%d-%d-%dT%d:%d:%d.%d", &Y, &M, &D, &h, &m, &sec, &ms);
    if (n < 6) {
        n = swscanf(s.c_str(), L"%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec);
        if (n < 6) return 0;
        ms = 0;
    }
    if (n == 6) {
        // Fraction may have 3 digits; handle milliseconds separately.
        size_t dot = s.find(L'.');
        if (dot != std::wstring::npos) {
            int frac = 0; int digits = 0;
            for (size_t i = dot + 1; i < s.size() && s[i] >= L'0' && s[i] <= L'9' && digits < 3; ++i, ++digits)
                frac = frac * 10 + (s[i] - L'0');
            while (digits < 3) { frac *= 10; ++digits; }
            ms = frac;
        }
    }
    SYSTEMTIME st = {};
    st.wYear = (WORD)Y; st.wMonth = (WORD)M; st.wDay = (WORD)D;
    st.wHour = (WORD)h; st.wMinute = (WORD)m; st.wSecond = (WORD)sec; st.wMilliseconds = (WORD)ms;
    // The Joplin serialization format is UTC ("Z"). Anything else is still treated as UTC.
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000ULL) - 11644473600000LL;
}

static void msToLocalSystemTime(int64_t ms, SYSTEMTIME& st) {
    ULARGE_INTEGER u;
    u.QuadPart = (ULONGLONG)(ms + 11644473600000LL) * 10000ULL;
    FILETIME ft, lft;
    ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToLocalFileTime(&ft, &lft)) { GetLocalTime(&st); return; }
    FileTimeToSystemTime(&lft, &st);
}

static const wchar_t* kMonths[12] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };

std::wstring formatDateTime(int64_t ms, bool withTime, bool withYear) {
    if (ms <= 0) return L"";
    SYSTEMTIME st;
    msToLocalSystemTime(ms, st);
    const wchar_t* mon = (st.wMonth >= 1 && st.wMonth <= 12) ? kMonths[st.wMonth - 1] : L"???";
    std::wstring out = format(withYear ? L"%s %d, %d" : L"%s %d", mon, st.wDay, st.wYear);
    if (!withYear) out = format(L"%s %d", mon, st.wDay);
    if (withTime) out += format(L", %02d:%02d", st.wHour, st.wMinute);
    return out;
}

std::wstring formatTime(int64_t ms) {
    if (ms <= 0) return L"";
    SYSTEMTIME st;
    msToLocalSystemTime(ms, st);
    return format(L"%02d:%02d", st.wHour, st.wMinute);
}

std::wstring formatDateShort(int64_t ms) {
    if (ms <= 0) return L"";
    SYSTEMTIME st;
    msToLocalSystemTime(ms, st);
    const wchar_t* mon = (st.wMonth >= 1 && st.wMonth <= 12) ? kMonths[st.wMonth - 1] : L"???";
    return format(L"%s %d", mon, st.wDay);
}

std::wstring relativeTime(int64_t ms) {
    if (ms <= 0) return L"";
    int64_t diff = nowMs() - ms;
    if (diff < 0) diff = 0;
    const int64_t minute = 60000, hour = 3600000, day = 86400000;
    if (diff < minute) return L"Just now";
    if (diff < hour) return format(L"%d min ago", (int)(diff / minute));
    if (diff < day) return format(L"%d h ago", (int)(diff / hour));
    if (diff < 2 * day) return L"Yesterday";
    if (diff < 7 * day) return format(L"%d days ago", (int)(diff / day));
    SYSTEMTIME now, st;
    GetLocalTime(&now);
    msToLocalSystemTime(ms, st);
    if (now.wYear == st.wYear) return formatDateTime(ms, false, false);
    return formatDateTime(ms, false, true);
}

std::wstring humanSize(int64_t bytes) {
    if (bytes < 1024) return format(L"%d B", (int)bytes);
    if (bytes < 1024 * 1024) return format(L"%.1f KB", bytes / 1024.0);
    if (bytes < 1024LL * 1024 * 1024) return format(L"%.1f MB", bytes / (1024.0 * 1024.0));
    return format(L"%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0));
}

std::wstring timestampForExport() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return format(L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

std::wstring htmlEscape(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::wstring jsonEscape(const std::wstring& s) {
    return widen(jsonEscapeA(narrow(s)));
}

std::string jsonEscapeA(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) out += formatA("\\u%04x", c);
                else out += (char)c;
        }
    }
    return out;
}

std::wstring uuid32() {
    unsigned char b[16] = {};
    HCRYPTPROV prov = 0;
    bool ok = false;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        ok = CryptGenRandom(prov, 16, b) != FALSE;
        CryptReleaseContext(prov, 0);
    }
    if (!ok) {
        static volatile LONG counter = 0;
        LARGE_INTEGER perf;
        QueryPerformanceCounter(&perf);
        DWORD t = GetTickCount();
        LONG n = InterlockedIncrement(&counter);
        srand((unsigned)(perf.LowPart ^ t ^ (DWORD)n * 2654435761u));
        for (int i = 0; i < 16; ++i) b[i] = (unsigned char)(rand() & 0xFF);
    }
    static const wchar_t* hex = L"0123456789abcdef";
    std::wstring out;
    out.reserve(32);
    for (int i = 0; i < 16; ++i) {
        out += hex[b[i] >> 4];
        out += hex[b[i] & 15];
    }
    return out;
}

std::string hexEncode(const std::string& bytes) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) { out += hex[c >> 4]; out += hex[c & 15]; }
    return out;
}

std::string base64Encode(const std::string& bytes) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < bytes.size()) {
        unsigned v = ((unsigned char)bytes[i] << 16) | ((unsigned char)bytes[i + 1] << 8) | (unsigned char)bytes[i + 2];
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += tbl[v & 63];
        i += 3;
    }
    if (i + 1 == bytes.size()) {
        unsigned v = (unsigned char)bytes[i] << 16;
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == bytes.size()) {
        unsigned v = ((unsigned char)bytes[i] << 16) | ((unsigned char)bytes[i + 1] << 8);
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += '=';
    }
    return out;
}

std::string base64Decode(const std::string& text) {
    static const int* T = []() {
        static int t[256];
        for (int i = 0; i < 256; ++i) t[i] = -1;
        const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (unsigned i = 0; i < 64; ++i) t[(unsigned char)tbl[i]] = (int)i;
        return t;
    }();
    std::string out;
    unsigned val = 0;
    int bits = -8;
    for (unsigned char c : text) {
        if (c == '=') break;
        int d = T[c];
        if (d < 0) continue;
        val = (val << 6) | (unsigned)d;
        bits += 6;
        if (bits >= 0) { out += (char)((val >> bits) & 0xFF); bits -= 8; }
    }
    return out;
}

std::wstring urlEncode(const std::wstring& s) {
    std::string utf8 = narrow(s);
    std::wstring out;
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out += (wchar_t)c;
        } else {
            out += format(L"%%%02X", c);
        }
    }
    return out;
}

std::wstring urlDecode(const std::wstring& s) {
    std::string in = narrow(s), out;
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            auto hv = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int a = hv(in[i + 1]), b = hv(in[i + 2]);
            if (a >= 0 && b >= 0) { out += (char)((a << 4) | b); i += 2; continue; }
        }
        out += in[i];
    }
    return widen(out);
}

bool fileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool dirExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ensureDir(const std::wstring& path) {
    if (path.empty()) return true;
    if (dirExists(path)) return true;
    size_t pos = 0;
    std::wstring cur;
    std::wstring p = path;
    for (wchar_t& c : p) if (c == L'/') c = L'\\';
    if (p.rfind(L"\\\\?\\", 0) == 0) {
        // Extended path: keep the prefix and the drive or UNC share.
        if (p.size() >= 6 && p[5] == L':' ) { cur = p.substr(0, 6); pos = 6; }
        else if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) { cur = p.substr(0, 8); pos = 8; }
        else { cur = p.substr(0, 4); pos = 4; }
    } else if (p.rfind(L"\\\\", 0) == 0) {
        // UNC path: keep \\server\share in one piece.
        cur = L"\\\\"; pos = 2;
        for (int part = 0; part < 2; ++part) {
            while (pos < p.size() && p[pos] == L'\\') ++pos;
            size_t end = p.find(L'\\', pos);
            if (end == std::wstring::npos) end = p.size();
            if (end == pos) break;
            cur += p.substr(pos, end - pos);
            pos = end;
            if (part == 0 && pos < p.size()) { cur += L'\\'; ++pos; }
        }
        if (pos < p.size() && p[pos] == L'\\') ++pos;
    } else if (p.size() >= 2 && p[1] == L':') {
        cur = p.substr(0, 2); pos = 2;
    }
    while (pos <= p.size()) {
        size_t next = p.find_first_of(L"\\/", pos);
        if (next == std::wstring::npos) next = p.size();
        std::wstring part = p.substr(pos, next - pos);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/') cur += L"\\";
            cur += part;
            if (!dirExists(cur)) {
                if (!CreateDirectoryW(cur.c_str(), nullptr)) {
                    DWORD e = GetLastError();
                    if (e != ERROR_ALREADY_EXISTS) return false;
                }
            }
        }
        if (next == p.size()) break;
        pos = next + 1;
    }
    return dirExists(p);
}

bool ensureDirForFile(const std::wstring& filePath) {
    std::wstring d = parentDir(filePath);
    return d.empty() || ensureDir(d);
}

bool readFile(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return false; }
    if (sz.QuadPart < 0 || sz.QuadPart > 512LL * 1024 * 1024) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD total = 0;
    while (total < out.size()) {
        DWORD got = 0;
        if (!ReadFile(h, &out[total], (DWORD)std::min<size_t>(out.size() - total, 1 << 20), &got, nullptr) || got == 0) break;
        total += got;
    }
    CloseHandle(h);
    out.resize(total);
    return true;
}

bool readFileText(const std::wstring& path, std::wstring& out) {
    std::string bytes;
    if (!readFile(path, bytes)) return false;
    // Strip UTF-8 BOM if present.
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
        bytes.erase(0, 3);
    // UTF-16 LE BOM support (Joplin exports are UTF-8, but be forgiving).
    if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
        out.assign((const wchar_t*)(bytes.data() + 2), (bytes.size() - 2) / 2);
        return true;
    }
    out = widen(bytes);
    return true;
}

bool writeFile(const std::wstring& path, const std::string& data) {
    if (!ensureDirForFile(path)) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD total = 0;
    while (total < data.size()) {
        DWORD wrote = 0;
        if (!WriteFile(h, data.data() + total, (DWORD)std::min<size_t>(data.size() - total, 1 << 20), &wrote, nullptr)) {
            CloseHandle(h); return false;
        }
        total += wrote;
    }
    CloseHandle(h);
    return true;
}

bool writeFileText(const std::wstring& path, const std::wstring& text) {
    return writeFile(path, narrow(text));
}

bool appendFileText(const std::wstring& path, const std::wstring& text) {
    if (!ensureDirForFile(path)) return false;
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::string bytes = narrow(text);
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr);
    CloseHandle(h);
    return ok != FALSE;
}

bool copyFile(const std::wstring& from, const std::wstring& to) {
    if (!ensureDirForFile(to)) return false;
    return CopyFileW(from.c_str(), to.c_str(), FALSE) != FALSE;
}

bool moveFile(const std::wstring& from, const std::wstring& to) {
    if (!ensureDirForFile(to)) return false;
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return true;
    if (copyFile(from, to)) { deleteFile(from); return true; }
    return false;
}

bool deleteFile(const std::wstring& path) {
    if (!fileExists(path)) return true;
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(path.c_str()) != FALSE;
}

bool deleteDirRecursive(const std::wstring& path) {
    if (!dirExists(path)) return true;
    std::wstring pat = path;
    if (!pat.empty() && pat.back() != L'\\') pat += L'\\';
    pat += L"*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring child = joinPath(path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) deleteDirRecursive(child);
            else { SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(child.c_str()); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(path.c_str()) != FALSE;
}

std::vector<std::wstring> listDir(const std::wstring& dirPath, bool dirs) {
    std::vector<std::wstring> out;
    std::wstring pat = dirPath;
    if (!pat.empty() && pat.back() != L'\\') pat += L'\\';
    pat += L"*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir == dirs) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

std::wstring joinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (b.size() >= 2 && b[1] == L':') return b;
    wchar_t last = a.back();
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}

std::wstring baseName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

std::wstring fileNameNoExt(const std::wstring& path) {
    std::wstring b = baseName(path);
    size_t p = b.find_last_of(L'.');
    return p == std::wstring::npos ? b : b.substr(0, p);
}

std::wstring extName(const std::wstring& path) {
    std::wstring b = baseName(path);
    size_t p = b.find_last_of(L'.');
    if (p == std::wstring::npos) return L"";
    return lower(b.substr(p + 1));
}

std::wstring parentDir(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    if (p == std::wstring::npos) return L"";
    if (p == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, p);
}

std::wstring protectSecret(const std::wstring& plain) {
    if (plain.empty()) return L"";
    std::string bytes = narrow(plain);
    DATA_BLOB in = {};
    in.pbData = (BYTE*)bytes.data();
    in.cbData = (DWORD)bytes.size();
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"JopXP setting", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return plain;
    }
    std::string encoded = base64Encode(std::string((const char*)out.pbData, out.cbData));
    LocalFree(out.pbData);
    return L"dpapi:" + widen(encoded);
}

std::wstring unprotectSecret(const std::wstring& stored) {
    if (!startsWith(stored, L"dpapi:")) return stored;
    std::string decoded = base64Decode(narrow(stored.substr(6)));
    if (decoded.empty()) return L"";
    DATA_BLOB in = {};
    in.pbData = (BYTE*)decoded.data();
    in.cbData = (DWORD)decoded.size();
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    std::wstring plain = widen(std::string((const char*)out.pbData, out.cbData));
    LocalFree(out.pbData);
    return plain;
}

bool isPathInside(const std::wstring& baseDir, const std::wstring& path) {
    if (baseDir.empty() || path.empty()) return false;
    auto full = [](const std::wstring& p, std::wstring& out) -> bool {
        wchar_t buf[4096];
        DWORD n = GetFullPathNameW(p.c_str(), 4096, buf, nullptr);
        if (n == 0 || n >= 4096) return false;
        out.assign(buf, n);
        return true;
    };
    std::wstring base, target;
    if (!full(baseDir, base) || !full(path, target)) return false;
    base = lower(base);
    target = lower(target);
    if (!base.empty() && base.back() != L'\\') base += L'\\';
    if (target.size() <= base.size()) return false;
    return target.compare(0, base.size(), base) == 0;
}

std::wstring appDataDir() {
    wchar_t buf[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, buf))) return buf;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    return tmp;
}

std::wstring exeDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0) return L"";
    return parentDir(std::wstring(buf, n));
}

std::wstring mimeForFile(const std::wstring& path) {
    std::wstring e = extName(path);
    if (e == L"png") return L"image/png";
    if (e == L"jpg" || e == L"jpeg") return L"image/jpeg";
    if (e == L"gif") return L"image/gif";
    if (e == L"bmp") return L"image/bmp";
    if (e == L"webp") return L"image/webp";
    if (e == L"svg") return L"image/svg+xml";
    if (e == L"ico") return L"image/x-icon";
    if (e == L"pdf") return L"application/pdf";
    if (e == L"txt" || e == L"log") return L"text/plain";
    if (e == L"md" || e == L"markdown") return L"text/markdown";
    if (e == L"html" || e == L"htm") return L"text/html";
    if (e == L"css") return L"text/css";
    if (e == L"js") return L"application/javascript";
    if (e == L"json") return L"application/json";
    if (e == L"xml") return L"application/xml";
    if (e == L"csv") return L"text/csv";
    if (e == L"zip") return L"application/zip";
    if (e == L"7z") return L"application/x-7z-compressed";
    if (e == L"rar") return L"application/vnd.rar";
    if (e == L"mp3") return L"audio/mpeg";
    if (e == L"wav") return L"audio/wav";
    if (e == L"ogg") return L"audio/ogg";
    if (e == L"mp4") return L"video/mp4";
    if (e == L"webm") return L"video/webm";
    if (e == L"doc") return L"application/msword";
    if (e == L"docx") return L"application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    if (e == L"xls") return L"application/vnd.ms-excel";
    if (e == L"xlsx") return L"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
    return L"application/octet-stream";
}

bool pickFolder(HWND owner, const std::wstring& title, std::wstring& path) {
    wchar_t buf[MAX_PATH] = {};
    BROWSEINFOW bi = {};
    bi.hwndOwner = owner;
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    bool ok = SHGetPathFromIDListW(pidl, buf) != FALSE;
    CoTaskMemFree(pidl);
    if (ok) path = buf;
    return ok;
}

void setLogPath(const std::wstring& path) { g_logPath = path; }

void logLine(const std::wstring& text) {
    if (g_logPath.empty()) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring line = format(L"[%04d-%02d-%02d %02d:%02d:%02d] %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, text.c_str());
    appendFileText(g_logPath, line);
}

} // namespace util
