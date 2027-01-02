// JopXP - portable utility helpers (no OS or UI APIs).
#include "util.h"
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <algorithm>
#include <limits>

namespace util {

static void appendUtf8(std::string& out, unsigned cp) {
    if (cp <= 0x7F) out += (char)cp;
    else if (cp <= 0x7FF) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

std::wstring widen(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = c;
        size_t n = 1;
        if (c < 0x80) {
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size() && ((unsigned char)s[i + 1] & 0xC0) == 0x80) {
            cp = ((unsigned)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
            n = 2;
            if (cp < 0x80) cp = 0xFFFD;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size() && ((unsigned char)s[i + 1] & 0xC0) == 0x80 && ((unsigned char)s[i + 2] & 0xC0) == 0x80) {
            cp = ((unsigned)(c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) | ((unsigned char)s[i + 2] & 0x3F);
            n = 3;
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size() && ((unsigned char)s[i + 1] & 0xC0) == 0x80 && ((unsigned char)s[i + 2] & 0xC0) == 0x80 && ((unsigned char)s[i + 3] & 0xC0) == 0x80) {
            cp = ((unsigned)(c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) | (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F);
            n = 4;
            if (cp < 0x10000 || cp > 0x10FFFF) cp = 0xFFFD;
        }
        if (cp <= 0xFFFF) {
            out += (wchar_t)cp;
        } else if (sizeof(wchar_t) == 2) {
            cp -= 0x10000;
            out += (wchar_t)(0xD800 + (cp >> 10));
            out += (wchar_t)(0xDC00 + (cp & 0x3FF));
        } else {
            out += (wchar_t)cp;
        }
        i += n;
    }
    return out;
}

std::string narrow(const std::wstring& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned cp = (unsigned)s[i];
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size()) {
            unsigned lo = (unsigned)s[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        appendUtf8(out, cp);
    }
    return out;
}

std::wstring vformat(const wchar_t* fmt, va_list args) {
    wchar_t buf[2048];
#ifdef _WIN32
    int n = _vsnwprintf(buf, 2047, fmt, args);
#else
    int n = vswprintf(buf, 2047, fmt, args);
#endif
    if (n < 0) n = 2047;
    if (n > 2047) n = 2047;
    buf[n] = 0;
    return std::wstring(buf, (size_t)n);
}

std::wstring format(const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::wstring out = vformat(fmt, ap);
    va_end(ap);
    return out;
}

std::string formatA(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
#ifdef _WIN32
    int n = _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
#else
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
#endif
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

std::wstring humanSize(int64_t bytes) {
    if (bytes < 1024) return format(L"%d B", (int)bytes);
    if (bytes < 1024 * 1024) return format(L"%.1f KB", bytes / 1024.0);
    if (bytes < 1024LL * 1024 * 1024) return format(L"%.1f MB", bytes / (1024.0 * 1024.0));
    return format(L"%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0));
}

int64_t parseInt64(const std::wstring& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\r' || s[i] == L'\n')) ++i;
    bool negative = false;
    if (i < s.size() && (s[i] == L'-' || s[i] == L'+')) {
        negative = s[i] == L'-';
        ++i;
    }
    const uint64_t maxPos = (uint64_t)std::numeric_limits<int64_t>::max();
    const uint64_t limit = negative ? maxPos + 1 : maxPos;
    uint64_t value = 0;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') {
        uint64_t digit = (uint64_t)(s[i] - L'0');
        if (value > (limit - digit) / 10) {
            // Clamp instead of wrapping on very long numbers.
            value = limit;
            while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') ++i;
            break;
        }
        value = value * 10 + digit;
        ++i;
    }
    if (!negative) return (int64_t)value;
    if (value == maxPos + 1) return std::numeric_limits<int64_t>::min();
    return -(int64_t)value;
}

int parseInt(const std::wstring& s) {
    return (int)parseInt64(s);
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
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else {
                    out += (char)c;
                }
        }
    }
    return out;
}

std::wstring uuid32() {
    std::string b = randomBytes(16);
    static const wchar_t* hex = L"0123456789abcdef";
    std::wstring out;
    out.reserve(32);
    for (unsigned char c : b) {
        out += hex[c >> 4];
        out += hex[c & 15];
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

std::wstring joinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (b.size() >= 2 && b[1] == L':') return b;
    wchar_t last = a.back();
    if (last == L'\\' || last == L'/') return a + b;
#ifdef _WIN32
    return a + L"\\" + b;
#else
    return a + L"/" + b;
#endif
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

} // namespace util
