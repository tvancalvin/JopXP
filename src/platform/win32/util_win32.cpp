// JopXP - Win32 implementation of the platform services used by the core.
#include "core/util.h"
#include "core/i18n.h"
#include <windows.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <algorithm>
#include <cstring>
#include <cwchar>

namespace util {

static std::wstring g_logPath;

// ---------------------------------------------------------------- time

int64_t nowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000ULL) - 11644473600000LL;
}

int64_t monotonicMs() {
    return (int64_t)(DWORD)GetTickCount();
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
    // Parse the whole-seconds part only. Fraction digits are handled below so
    // values such as .5 and .123456 convert to the correct milliseconds.
    int n = swscanf(s.c_str(), L"%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec);
    if (n < 6) {
        n = swscanf(s.c_str(), L"%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec);
        if (n < 6) return 0;
    }
    if (M < 1 || M > 12 || D < 1 || D > 31 || h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 59) return 0;
    size_t dot = s.find(L'.');
    if (dot != std::wstring::npos) {
        int frac = 0, digits = 0;
        for (size_t i = dot + 1; i < s.size() && s[i] >= L'0' && s[i] <= L'9' && digits < 3; ++i, ++digits)
            frac = frac * 10 + (s[i] - L'0');
        while (digits < 3) { frac *= 10; ++digits; }
        ms = frac;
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
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st)) GetLocalTime(&st);
}

static std::wstring monthName(int month) {
    switch (month) {
        case 1: return i18n::tr(L"Jan");
        case 2: return i18n::tr(L"Feb");
        case 3: return i18n::tr(L"Mar");
        case 4: return i18n::tr(L"Apr");
        case 5: return i18n::tr(L"May");
        case 6: return i18n::tr(L"Jun");
        case 7: return i18n::tr(L"Jul");
        case 8: return i18n::tr(L"Aug");
        case 9: return i18n::tr(L"Sep");
        case 10: return i18n::tr(L"Oct");
        case 11: return i18n::tr(L"Nov");
        case 12: return i18n::tr(L"Dec");
        default: return L"???";
    }
}

std::wstring formatDateTime(int64_t ms, bool withTime, bool withYear) {
    if (ms <= 0) return L"";
    SYSTEMTIME st;
    msToLocalSystemTime(ms, st);
    std::wstring mon = monthName(st.wMonth);
    std::wstring lang = i18n::current();
    bool dayFirst = lang == L"es" || lang == L"fr";
    std::wstring out;
    if (dayFirst) out = withYear ? format(L"%d %s %d", st.wDay, mon.c_str(), st.wYear)
                                 : format(L"%d %s", st.wDay, mon.c_str());
    else out = withYear ? format(L"%s %d, %d", mon.c_str(), st.wDay, st.wYear)
                        : format(L"%s %d", mon.c_str(), st.wDay);
    if (withTime) out += format(L", %02d:%02d", st.wHour, st.wMinute);
    return out;
}

std::wstring relativeTime(int64_t ms) {
    if (ms <= 0) return L"";
    int64_t diff = nowMs() - ms;
    if (diff < 0) diff = 0;
    const int64_t minute = 60000, hour = 3600000, day = 86400000;
    if (diff < minute) return i18n::tr(L"Just now");
    if (diff < hour) return i18n::trf(L"%d min ago", (int)(diff / minute));
    if (diff < day) return i18n::trf(L"%d h ago", (int)(diff / hour));
    if (diff < 2 * day) return i18n::tr(L"Yesterday");
    if (diff < 7 * day) return i18n::trf(L"%d days ago", (int)(diff / day));
    SYSTEMTIME now, st;
    GetLocalTime(&now);
    msToLocalSystemTime(ms, st);
    if (now.wYear == st.wYear) return formatDateTime(ms, false, false);
    return formatDateTime(ms, false, true);
}

std::wstring timestampForExport() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return format(L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// ---------------------------------------------------------------- random / encoding

std::string randomBytes(size_t n) {
    std::string out(n, '\0');
    if (!n) return out;
    HCRYPTPROV prov = 0;
    bool ok = false;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        ok = CryptGenRandom(prov, (DWORD)n, (BYTE*)&out[0]) != FALSE;
        CryptReleaseContext(prov, 0);
    }
    if (!ok) {
        static volatile LONG counter = 0;
        LARGE_INTEGER perf;
        QueryPerformanceCounter(&perf);
        DWORD t = GetTickCount();
        LONG k = InterlockedIncrement(&counter);
        unsigned state = (unsigned)(perf.LowPart ^ t ^ (DWORD)k * 2654435761u);
        for (size_t i = 0; i < n; ++i) {
            state = state * 1664525u + 1013904223u;
            out[i] = (char)(state >> 24);
        }
    }
    return out;
}

std::wstring decodeTextBytes(const std::string& bytes) {
    if (bytes.empty()) return L"";
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
        return util::widen(bytes.substr(3));
    if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
        std::wstring out((bytes.size() - 2) / 2, L'\0');
        memcpy(&out[0], bytes.data() + 2, out.size() * 2);
        return out;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), nullptr, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) {
        cp = 1252;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, bytes.data(), (int)bytes.size(), nullptr, 0);
    }
    if (n <= 0) return L"";
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(cp, flags, bytes.data(), (int)bytes.size(), &out[0], n);
    return out;
}

// ---------------------------------------------------------------- secret storage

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

// ---------------------------------------------------------------- files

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
        if (p.size() >= 6 && p[5] == L':') { cur = p.substr(0, 6); pos = 6; }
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

static bool ensureDirForFile(const std::wstring& filePath) {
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
        if (!ReadFile(h, &out[total], (DWORD)std::min<size_t>(out.size() - total, 1 << 20), &got, nullptr)) {
            CloseHandle(h);
            out.clear();
            return false;
        }
        if (got == 0) break; // File became shorter while it was being read.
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
        size_t chars = (bytes.size() - 2) / 2;
        out.resize(chars);
        if (chars) memcpy(&out[0], bytes.data() + 2, chars * sizeof(wchar_t));
        return true;
    }
    out = decodeTextBytes(bytes);
    return true;
}

bool writeFile(const std::wstring& path, const std::string& data) {
    if (!ensureDirForFile(path)) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD total = 0;
    while (total < data.size()) {
        DWORD wrote = 0;
        if (!WriteFile(h, data.data() + total, (DWORD)std::min<size_t>(data.size() - total, 1 << 20), &wrote, nullptr) || wrote == 0) {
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

static bool appendFileText(const std::wstring& path, const std::wstring& text) {
    if (!ensureDirForFile(path)) return false;
    // Share writes so two JopXP instances can both append to the same log.
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::string bytes = narrow(text);
    size_t total = 0;
    bool ok = true;
    while (total < bytes.size()) {
        DWORD wrote = 0;
        if (!WriteFile(h, bytes.data() + total, (DWORD)std::min<size_t>(bytes.size() - total, 1 << 20), &wrote, nullptr) || wrote == 0) {
            ok = false;
            break;
        }
        total += wrote;
    }
    CloseHandle(h);
    return ok;
}

bool copyFile(const std::wstring& from, const std::wstring& to) {
    if (!ensureDirForFile(to)) return false;
    return CopyFileW(from.c_str(), to.c_str(), FALSE) != FALSE;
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
            bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (isDir && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                // Remove the junction/symlink itself without walking into its target.
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                RemoveDirectoryW(child.c_str());
            } else if (isDir) {
                deleteDirRecursive(child);
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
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

std::vector<FileInfo> listFileInfo(const std::wstring& dirPath) {
    std::vector<FileInfo> out;
    std::wstring pat = dirPath;
    if (!pat.empty() && pat.back() != L'\\') pat += L'\\';
    pat += L"*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        FileInfo f;
        f.name = fd.cFileName;
        f.size = ((int64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        ULARGE_INTEGER u;
        u.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        u.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        f.modified = (int64_t)(u.QuadPart / 10000ULL) - 11644473600000LL;
        out.push_back(f);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

std::wstring absolutePath(const std::wstring& path) {
    wchar_t buf[4096];
    DWORD n = GetFullPathNameW(path.c_str(), 4096, buf, nullptr);
    if (n == 0 || n >= 4096) return path;
    return std::wstring(buf, n);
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

void setLogPath(const std::wstring& path) { g_logPath = path; }

void logLine(const std::wstring& text) {
    if (g_logPath.empty()) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring line = format(L"[%04d-%02d-%02d %02d:%02d:%02d] %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, text.c_str());
    appendFileText(g_logPath, line);
}

} // namespace util
