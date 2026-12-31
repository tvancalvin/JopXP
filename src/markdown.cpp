// JopXP - Markdown helpers built on md4c (GFM parsing).
// HTML: md4c's HTML renderer. RTF: a native md4c callback renderer aimed at
// RichEdit 4.1 (Msftedit.dll) and Windows XP-compatible RTF.
#include "markdown.h"

#include "../third_party/md4c/md4c.h"
#include "../third_party/md4c/md4c-html.h"
extern "C" {
#include "../third_party/md4c/entity.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// --------------------------------------------------------------- UTF helpers

void appendCodepoint(std::wstring& out, unsigned cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp <= 0xFFFF) {
        out += (wchar_t)cp;
    } else if (sizeof(wchar_t) == 2) {
        cp -= 0x10000;
        out += (wchar_t)(0xD800 + (cp >> 10));
        out += (wchar_t)(0xDC00 + (cp & 0x3FF));
    } else {
        out += (wchar_t)cp;
    }
}

// Decode UTF-8. Malformed bytes become U+FFFD; we never read past the input.
std::wstring utf8ToWide(const char* p, size_t n) {
    std::wstring out;
    out.reserve(n);
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x80) {
            if (c == 0) out += (wchar_t)0xFFFD; else out += (wchar_t)c;
            ++i;
            continue;
        }
        unsigned cp = 0;
        size_t need = 0;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 3; }
        else { out += (wchar_t)0xFFFD; ++i; continue; }
        if (i + need >= n) { out += (wchar_t)0xFFFD; ++i; continue; }
        bool ok = true;
        for (size_t k = 1; k <= need; ++k) {
            unsigned char cc = (unsigned char)p[i + k];
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) { out += (wchar_t)0xFFFD; ++i; continue; }
        // Reject overlong encodings, surrogates and out-of-range values.
        if ((need == 1 && cp < 0x80) || (need == 2 && cp < 0x800) || (need == 3 && cp < 0x10000) ||
            cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            out += (wchar_t)0xFFFD;
        } else {
            appendCodepoint(out, cp);
        }
        i += need + 1;
    }
    return out;
}

std::wstring utf8ToWide(const std::string& s) { return utf8ToWide(s.data(), s.size()); }

std::string wideToUtf8(const std::wstring& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned cp = (unsigned)s[i];
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size()) {
            unsigned lo = (unsigned)s[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            } else cp = 0xFFFD;
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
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
    return out;
}

std::wstring normalizeNewlines(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        wchar_t c = in[i];
        if (c == L'\r') {
            if (i + 1 < in.size() && in[i + 1] == L'\n') ++i;
            out += L'\n';
        } else if (c == 0xFEFF || c == 0) {
            if (c == 0) out += (wchar_t)0xFFFD;
        } else {
            out += c;
        }
    }
    return out;
}

// --------------------------------------------------------------- Entity helpers

std::wstring decodeEntity(const char* text, size_t size) {
    std::wstring out;
    if (size < 3 || text[0] != '&' || text[size - 1] != ';') {
        return utf8ToWide(text, size);
    }
    if (text[1] == '#') {
        unsigned cp = 0;
        bool ok = true;
        size_t i = 2;
        if (i < size - 1 && (text[i] == 'x' || text[i] == 'X')) {
            ++i;
            if (i >= size - 1) ok = false;
            for (; i < size - 1 && ok; ++i) {
                char c = text[i];
                unsigned d;
                if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
                else { ok = false; break; }
                if (cp > 0x10FFFF) { ok = false; break; }
                cp = cp * 16 + d;
            }
        } else {
            if (i >= size - 1) ok = false;
            for (; i < size - 1 && ok; ++i) {
                char c = text[i];
                if (c < '0' || c > '9') { ok = false; break; }
                cp = cp * 10 + (unsigned)(c - '0');
                if (cp > 0x10FFFF) { ok = false; break; }
            }
        }
        if (ok) {
            if (cp == 0) cp = 0xFFFD;
            appendCodepoint(out, cp);
            return out;
        }
        return utf8ToWide(text, size);
    }
    // entity_lookup takes the full entity text, including '&' and ';'.
    const ENTITY* e = entity_lookup(text, size);
    if (e) {
        appendCodepoint(out, e->codepoints[0]);
        if (e->codepoints[1]) appendCodepoint(out, e->codepoints[1]);
        return out;
    }
    return utf8ToWide(text, size);
}

std::wstring stripHtmlTags(const std::string& raw) {
    std::wstring out;
    std::string text;
    std::string skipTag;
    auto flush = [&]() {
        if (!text.empty()) { out += utf8ToWide(text); text.clear(); }
    };
    size_t i = 0;
    while (i < raw.size()) {
        char c = raw[i];
        if (c == '<') {
            size_t end = raw.find('>', i + 1);
            if (end != std::string::npos) {
                std::string tag = raw.substr(i + 1, end - i - 1);
                size_t a = 0, b = tag.size();
                while (a < b && (tag[a] == ' ' || tag[a] == '\t')) ++a;
                bool closing = (a < b && tag[a] == '/');
                if (closing) ++a;
                std::string name;
                while (a < b && ((tag[a] >= 'a' && tag[a] <= 'z') || (tag[a] >= 'A' && tag[a] <= 'Z') || (tag[a] >= '0' && tag[a] <= '9'))) {
                    char ch = tag[a++];
                    if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
                    name += ch;
                }
                if (name == "script" || name == "style") {
                    if (closing) {
                        if (skipTag == name) skipTag.clear();
                    } else {
                        skipTag = name;
                    }
                    i = end + 1;
                    continue;
                }
                if (!skipTag.empty()) { i = end + 1; continue; }
                // Line-ish tags become line breaks; other tags are dropped.
                if (name == "br" || name == "hr" || (closing && (name == "p" || name == "div" || name == "li" ||
                    name == "tr" || name == "table" || name == "blockquote" || name == "pre" || name == "ul" || name == "ol" ||
                    (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6')))) {
                    flush();
                    out += L'\n';
                } else if (name == "td" || name == "th") {
                    flush();
                    out += L'\t';
                }
                i = end + 1;
                continue;
            }
        }
        if (!skipTag.empty()) { ++i; continue; }
        if (c == '&') {
            size_t semi = raw.find(';', i);
            if (semi != std::string::npos && semi - i <= 12) {
                flush();
                out += decodeEntity(raw.data() + i, semi - i + 1);
                i = semi + 1;
                continue;
            }
        }
        text += c;
        ++i;
    }
    flush();
    return out;
}

std::wstring trimWs(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\n' || s[a] == L'\r')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\n' || s[b - 1] == L'\r')) --b;
    return s.substr(a, b - a);
}

std::wstring cutWithDots(const std::wstring& text, size_t maxChars) {
    if (maxChars == 0 || text.size() <= maxChars) return text;
    if (maxChars <= 3) return text.substr(0, maxChars);
    size_t keep = maxChars - 3;
    size_t cut = keep;
    // Prefer a word boundary if one exists in the final third of the kept text.
    size_t minPos = keep * 2 / 3;
    for (size_t i = keep; i > minPos; --i) {
        if (text[i - 1] == L' ' || text[i - 1] == L'\t' || text[i - 1] == L'\n') { cut = i - 1; break; }
    }
    std::wstring out = text.substr(0, cut);
    while (!out.empty() && (out.back() == L' ' || out.back() == L'\t' || out.back() == L'\n')) out.pop_back();
    out += L"...";
    return out;
}

// ------------------------------------------------------------ Math pre-pass
// md4c has no math support. Convert inline `$...$` to a raw HTML span with the
// LaTeX source encoded as character references (so Markdown syntax inside the
// formula cannot break it), and display `$$...$$` to a fenced `math` block.
// A tiny state machine keeps fenced code blocks, inline code spans and escaped
// dollars untouched.
std::wstring preprocessMath(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size() + 64);
    size_t i = 0;
    bool atLineStart = true;
    bool inFence = false;
    wchar_t fenceCh = 0;
    int fenceLen = 0;
    while (i < in.size()) {
        if (atLineStart) {
            size_t j = i;
            int sp = 0;
            while (j < in.size() && in[j] == L' ' && sp < 3) { ++j; ++sp; }
            if (j + 2 < in.size() && (in[j] == L'`' || in[j] == L'~')) {
                wchar_t fc = in[j];
                size_t k = j;
                while (k < in.size() && in[k] == fc) ++k;
                size_t eol = in.find(L'\n', k);
                if (eol == std::wstring::npos) eol = in.size();
                if (!inFence) {
                    if (k - j >= 3) { inFence = true; fenceCh = fc; fenceLen = (int)(k - j); }
                } else if (fc == fenceCh && (int)(k - j) >= fenceLen) {
                    bool restWs = true;
                    for (size_t t = k; t < eol; ++t) {
                        if (in[t] != L' ' && in[t] != L'\t' && in[t] != L'\r') { restWs = false; break; }
                    }
                    if (restWs) inFence = false;
                }
                out.append(in, i, eol - i);
                i = eol;
                atLineStart = false;
                continue;
            }
        }
        if (inFence) {
            wchar_t c = in[i++];
            out += c;
            if (c == L'\n') atLineStart = true;
            continue;
        }
        // Inline code span: copy verbatim and do not look for math inside it.
        if (in[i] == L'`') {
            size_t k = i;
            while (k < in.size() && in[k] == L'`') ++k;
            int n = (int)(k - i);
            size_t close = std::wstring::npos;
            size_t pos = k;
            while (pos < in.size() && in[pos] != L'\n') {
                if (in[pos] == L'`') {
                    size_t q = pos;
                    while (q < in.size() && in[q] == L'`') ++q;
                    if ((int)(q - pos) == n) { close = pos; break; }
                    pos = q;
                } else {
                    ++pos;
                }
            }
            if (close != std::wstring::npos) {
                size_t end = close + (size_t)n;
                out.append(in, i, end - i);
                i = end;
                atLineStart = false;
                continue;
            }
            out.append(in, i, k - i);
            i = k;
            atLineStart = false;
            continue;
        }
        if (in[i] == L'\\' && i + 1 < in.size() && in[i + 1] != L'\n') {
            out += in[i];
            out += in[i + 1];
            i += 2;
            atLineStart = false;
            continue;
        }
        if (in[i] == L'$') {
            if (i + 1 < in.size() && in[i + 1] == L'$') {
                size_t close = in.find(L"$$", i + 2);
                if (close != std::wstring::npos && close > i + 2) {
                    std::wstring inner = in.substr(i + 2, close - (i + 2));
                    while (!inner.empty() && (inner.front() == L'\n' || inner.front() == L'\r')) inner.erase(inner.begin());
                    while (!inner.empty() && (inner.back() == L'\n' || inner.back() == L'\r')) inner.pop_back();
                    if (!inner.empty()) {
                        while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
                        if (!out.empty() && out.back() != L'\n') out += L'\n';
                        out += L"```math\n";
                        out += inner;
                        out += L"\n```\n";
                        i = close + 2;
                        atLineStart = false;
                        continue;
                    }
                }
            } else if (i + 1 < in.size()) {
                wchar_t nx = in[i + 1];
                bool okOpen = (nx != L' ' && nx != L'\t' && nx != L'\n' && nx != L'$' &&
                               !(nx >= L'0' && nx <= L'9'));
                if (okOpen) {
                    size_t j = i + 1;
                    size_t close = std::wstring::npos;
                    while (j < in.size() && in[j] != L'\n') {
                        if (in[j] == L'\\' && j + 1 < in.size() && in[j + 1] != L'\n') { j += 2; continue; }
                        if (in[j] == L'$') {
                            bool okClose = (j > i + 1 && in[j - 1] != L' ' && in[j - 1] != L'\t' &&
                                            !(j + 1 < in.size() && in[j + 1] >= L'0' && in[j + 1] <= L'9'));
                            if (okClose) close = j;
                            break;
                        }
                        ++j;
                    }
                    if (close != std::wstring::npos) {
                        std::wstring inner = in.substr(i + 1, close - (i + 1));
                        out += L"<span class=\"math\">";
                        for (wchar_t c : inner) {
                            if (c == L'\r') continue;
                            wchar_t b[16];
                            _snwprintf(b, 15, L"&#%d;", (int)c);
                            b[15] = 0;
                            out += b;
                        }
                        out += L"</span>";
                        i = close + 1;
                        atLineStart = false;
                        continue;
                    }
                }
            }
        }
        wchar_t c = in[i++];
        out += c;
        if (c == L'\n') atLineStart = true;
    }
    return out;
}

// ------------------------------------------------------------------ HTML

struct HtmlBuffer {
    std::string out;
};

void htmlProcessOutput(const MD_CHAR* text, MD_SIZE size, void* userdata) {
    HtmlBuffer* b = (HtmlBuffer*)userdata;
    b->out.append(text, size);
}

unsigned parserFlags() {
    return MD_DIALECT_GITHUB | MD_FLAG_PERMISSIVEATXHEADERS;
}

// Turn the fenced blocks with language `math` or `mermaid` into styled HTML
// containers. md4c-html writes them as <pre><code class="language-X">...</code></pre>.
std::wstring rewriteSpecialBlocks(const std::wstring& html) {
    std::wstring out;
    out.reserve(html.size());
    const std::wstring openTag = L"<pre><code class=\"language-";
    const std::wstring closeTag = L"</code></pre>";
    size_t i = 0;
    while (i < html.size()) {
        size_t p = html.find(openTag, i);
        if (p == std::wstring::npos) { out.append(html, i, std::wstring::npos); break; }
        out.append(html, i, p - i);
        size_t langStart = p + openTag.size();
        size_t langEnd = html.find(L'"', langStart);
        if (langEnd == std::wstring::npos) { out.append(html, p, std::wstring::npos); break; }
        std::wstring lang = html.substr(langStart, langEnd - langStart);
        size_t contentStart = langEnd + 1;
        if (contentStart < html.size() && html[contentStart] == L'>') ++contentStart;
        size_t contentEnd = html.find(closeTag, contentStart);
        if ((lang != L"math" && lang != L"mermaid") || contentEnd == std::wstring::npos) {
            out.append(html, p, (contentEnd == std::wstring::npos ? html.size() : contentEnd + closeTag.size()) - p);
            i = (contentEnd == std::wstring::npos ? html.size() : contentEnd + closeTag.size());
            continue;
        }
        std::wstring content = html.substr(contentStart, contentEnd - contentStart);
        std::wstring cls = (lang == L"math") ? L"math block" : L"mermaid";
        out += L"<div class=\"" + cls + L"\">" + content + L"</div>";
        i = contentEnd + closeTag.size();
    }
    return out;
}

bool dangerousHtmlUrl(const std::wstring& value) {
    std::wstring v;
    for (wchar_t c : value) if (c > L' ') v += (wchar_t)towlower(c);
    return v.rfind(L"javascript:", 0) == 0 || v.rfind(L"vbscript:", 0) == 0 || v.rfind(L"data:text/html", 0) == 0;
}

std::wstring sanitizeTag(const std::wstring& tag) {
    size_t n = tag.size();
    if (n < 2) return tag;
    std::wstring out = L"<";
    size_t i = 1;
    if (i < n && tag[i] == L'/') { out += L'/'; ++i; }
    while (i < n && (iswspace(tag[i]) || tag[i] == L'!')) { out += tag[i]; ++i; }
    while (i < n && (iswalnum(tag[i]) || tag[i] == L'-' || tag[i] == L':' || tag[i] == L'_')) { out += tag[i]; ++i; }
    bool closing = out.size() > 1 && out[1] == L'/';
    while (i < n) {
        wchar_t c = tag[i];
        if (c == L'>') { out += c; ++i; break; }
        if (iswspace(c)) { ++i; continue; }
        if (c == L'/') { out += c; ++i; continue; }
        size_t start = i;
        std::wstring name;
        while (i < n && tag[i] != L'=' && tag[i] != L'>' && tag[i] != L'/' && !iswspace(tag[i])) { name += (wchar_t)towlower(tag[i]); ++i; }
        size_t nameEnd = i;
        while (i < n && iswspace(tag[i])) ++i;
        if (i < n && tag[i] == L'=') {
            ++i;
            while (i < n && iswspace(tag[i])) ++i;
            size_t valStart = i;
            if (i < n && (tag[i] == L'"' || tag[i] == L'\'')) {
                wchar_t q = tag[i++];
                while (i < n && tag[i] != q) ++i;
                if (i < n) ++i;
            } else {
                while (i < n && tag[i] != L'>' && !iswspace(tag[i])) ++i;
            }
            size_t valEnd = i;
            std::wstring value = tag.substr(valStart, valEnd - valStart);
            if (!closing && !name.empty()) {
                bool event = name.rfind(L"on", 0) == 0;
                std::wstring unquoted = value;
                if (unquoted.size() >= 2 && (unquoted.front() == L'"' || unquoted.front() == L'\'') && unquoted.back() == unquoted.front())
                    unquoted = unquoted.substr(1, unquoted.size() - 2);
                if (!event && !dangerousHtmlUrl(unquoted)) {
                    out += L" ";
                    out.append(tag, start, nameEnd - start);
                    out.append(tag, nameEnd, valEnd - nameEnd);
                }
            }
        } else {
            if (!closing && !name.empty() && name.rfind(L"on", 0) != 0) {
                out += L" ";
                out.append(tag, start, nameEnd - start);
            }
        }
    }
    return out;
}

std::wstring sanitizeHtml(const std::wstring& html) {
    std::wstring out;
    out.reserve(html.size());
    size_t i = 0;
    while (i < html.size()) {
        if (html[i] != L'<') { out += html[i++]; continue; }
        if (html.compare(i, 4, L"<!--") == 0) {
            size_t e = html.find(L"-->", i + 4);
            if (e == std::wstring::npos) break;
            out.append(html, i, e + 3 - i);
            i = e + 3;
            continue;
        }
        size_t e = i + 1;
        wchar_t quote = 0;
        while (e < html.size()) {
            wchar_t c = html[e];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == L'"' || c == L'\'') quote = c;
            else if (c == L'>') break;
            ++e;
        }
        if (e >= html.size()) { out.append(html, i, std::wstring::npos); break; }
        std::wstring tag = html.substr(i, e + 1 - i);
        size_t p = 1;
        if (p < tag.size() && tag[p] == L'/') ++p;
        std::wstring name;
        while (p < tag.size() && (iswalnum(tag[p]) || tag[p] == L'-')) { name += (wchar_t)towlower(tag[p]); ++p; }
        bool closing = tag.size() > 1 && tag[1] == L'/';
        bool dropTag = name == L"script" || name == L"style" || name == L"iframe" || name == L"object" || name == L"embed" || name == L"form";
        if (dropTag) {
            bool dropContent = !closing && (name == L"script" || name == L"style");
            i = e + 1;
            if (dropContent) {
                std::wstring closeNeedle = L"</" + name;
                std::wstring lowerRest = html.substr(i);
                for (wchar_t& ch : lowerRest) if (ch >= L'A' && ch <= L'Z') ch = (wchar_t)(ch + 32);
                size_t c = lowerRest.find(closeNeedle);
                if (c == std::wstring::npos) { i = html.size(); }
                else {
                    size_t gt = html.find(L'>', i + c);
                    i = (gt == std::wstring::npos) ? html.size() : gt + 1;
                }
            }
            continue;
        }
        out += sanitizeTag(tag);
        i = e + 1;
    }
    return out;
}

std::wstring htmlFragment(const std::wstring& markdown) {
    std::wstring norm = normalizeNewlines(markdown);
    std::string input = wideToUtf8(preprocessMath(norm));
    HtmlBuffer buf;
    int rc = md_html(input.data(), (MD_SIZE)input.size(), htmlProcessOutput, &buf,
                    parserFlags(), MD_HTML_FLAG_SKIP_UTF8_BOM);
    if (rc != 0) {
        // Parsing failed: show escaped text instead of nothing.
        std::wstring esc;
        for (wchar_t c : norm) {
            if (c == L'&') esc += L"&amp;";
            else if (c == L'<') esc += L"&lt;";
            else if (c == L'>') esc += L"&gt;";
            else esc += c;
        }
        return L"<p>" + esc + L"</p>";
    }
    return sanitizeHtml(rewriteSpecialBlocks(utf8ToWide(buf.out)));
}

std::wstring escapeHtml(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 8);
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

const wchar_t* kHtmlCss =
    L"*{box-sizing:border-box}"
    L"html{background:#f4f6f9}"
    L"body{margin:0;padding:32px 20px 64px;font-family:Tahoma,'Segoe UI',Verdana,sans-serif;font-size:15px;line-height:1.65;color:#202124}"
    L"main.note{max-width:820px;margin:0 auto;background:#fff;border:1px solid #e3e6eb;border-radius:8px;padding:40px 48px;box-shadow:0 2px 10px rgba(30,40,60,.06)}"
    L"h1,h2,h3,h4,h5,h6{color:#1f2937;line-height:1.25;margin:1.5em 0 .55em;font-weight:700}"
    L"h1{font-size:2em;border-bottom:1px solid #e5e7eb;padding-bottom:.3em;margin-top:0}"
    L"h2{font-size:1.5em;border-bottom:1px solid #eef0f3;padding-bottom:.25em}"
    L"h3{font-size:1.22em}h4{font-size:1.05em}h5{font-size:.95em}h6{font-size:.9em;color:#5f6368}"
    L"p{margin:0 0 1em}"
    L"a{color:#2563eb;text-decoration:none}a:hover{text-decoration:underline}"
    L"strong{font-weight:700}del{color:#6b7280}"
    L"code{font-family:'Courier New',Consolas,monospace;font-size:.9em;background:#f1f3f5;color:#b42318;padding:2px 5px;border-radius:3px}"
    L"pre{background:#f5f7fa;border:1px solid #e5e7eb;border-radius:6px;padding:14px 16px;overflow-x:auto;line-height:1.5;margin:0 0 1.2em}"
    L"pre code{background:none;color:#202124;padding:0;font-size:.92em;white-space:pre}"
    L"blockquote{margin:0 0 1.2em;padding:2px 0 2px 16px;border-left:4px solid #c7d2e3;color:#4b5563;font-style:italic}"
    L"ul,ol{padding-left:1.7em;margin:0 0 1em}li{margin:.22em 0}"
    L"li.task-list-item{list-style:none;margin-left:-1.35em}"
    L"input.task-list-item-checkbox{margin:0 7px 0 0;vertical-align:middle;accent-color:#2563eb}"
    L"hr{border:0;border-top:1px solid #e5e7eb;margin:1.6em 0}"
    L"table{border-collapse:collapse;width:100%;margin:0 0 1.2em;font-size:.94em}"
    L"th,td{border:1px solid #dfe3e8;padding:8px 11px;text-align:left;vertical-align:top}"
    L"th{background:#f3f4f6;font-weight:700;color:#1f2937}"
    L"tr:nth-child(even) td{background:#fafbfc}"
    L"img{max-width:100%;height:auto;border-radius:4px}"
    L"span.math{font-family:'Courier New',Consolas,monospace;font-style:italic;color:#1d4ed8;background:#f5f7fa;padding:1px 4px;border-radius:3px}"
    L"div.math.block{font-family:'Courier New',Consolas,monospace;font-style:italic;color:#1d4ed8;background:#f5f7fa;border:1px solid #e5e7eb;border-radius:6px;padding:12px 14px;margin:0 0 1.2em;white-space:pre-wrap}"
    L"div.mermaid{font-family:'Courier New',Consolas,monospace;font-size:.92em;color:#1f2937;background:#f5f7fa;border:1px solid #e5e7eb;border-radius:6px;padding:12px 14px;margin:0 0 1.2em;white-space:pre-wrap}"
    L"@media (max-width:700px){body{padding:12px}main.note{padding:22px 18px}}"
    L"@media print{html{background:#fff}body{padding:0}main.note{border:0;box-shadow:none;max-width:none;padding:0}}";

// ------------------------------------------------------------------- Plain text

struct PlainCollector {
    std::wstring out;
    std::vector<int> orderedNext; // 0 for bullet lists, next number for ordered
    bool codeBlock = false;
    bool atLineStart = true;
    int cellsInRow = 0;

    void stripTrailingSpaces() {
        while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
    }
    void ensureNewlines(int count) {
        stripTrailingSpaces();
        int have = 0;
        for (size_t i = out.size(); i > 0 && out[i - 1] == L'\n'; --i) ++have;
        while (have < count) { out += L'\n'; ++have; }
    }
    void ensureLineStart() {
        if (!out.empty() && out.back() != L'\n') ensureNewlines(1);
    }
    void emitText(const std::wstring& s) {
        if (s.empty()) return;
        if (out.empty()) {
            // Avoid leading newlines, but keep intentional indentation of code blocks.
            size_t i = 0;
            if (!codeBlock) while (i < s.size() && (s[i] == L'\n' || s[i] == L' ' || s[i] == L'\t')) ++i;
            out += s.substr(i);
        } else {
            out += s;
        }
    }

    void onEnterBlock(MD_BLOCKTYPE t, void* detail) {
        switch (t) {
            case MD_BLOCK_UL: orderedNext.push_back(0); break;
            case MD_BLOCK_OL: {
                const MD_BLOCK_OL_DETAIL* d = (const MD_BLOCK_OL_DETAIL*)detail;
                orderedNext.push_back((int)(d ? d->start : 1));
                break;
            }
            case MD_BLOCK_LI: {
                if (!atLineStart) ensureNewlines(1);
                const MD_BLOCK_LI_DETAIL* d = (const MD_BLOCK_LI_DETAIL*)detail;
                if (d && d->is_task) {
                    out += (d->task_mark == 'x' || d->task_mark == 'X') ? L"[x] " : L"[ ] ";
                }
                atLineStart = false;
                break;
            }
            case MD_BLOCK_CODE:
                ensureNewlines(out.empty() ? 0 : 1);
                codeBlock = true;
                break;
            case MD_BLOCK_HR:
                ensureNewlines(out.empty() ? 0 : 2);
                out += L"---";
                ensureNewlines(2);
                break;
            case MD_BLOCK_TR:
                cellsInRow = 0;
                break;
            case MD_BLOCK_TH:
            case MD_BLOCK_TD:
                if (cellsInRow > 0) out += L" | ";
                ++cellsInRow;
                break;
            default: break;
        }
    }

    void onLeaveBlock(MD_BLOCKTYPE t, void* detail) {
        (void)detail;
        switch (t) {
            case MD_BLOCK_P:
            case MD_BLOCK_H:
                ensureNewlines(2);
                atLineStart = true;
                break;
            case MD_BLOCK_CODE:
                codeBlock = false;
                ensureNewlines(out.empty() ? 0 : 2);
                atLineStart = true;
                break;
            case MD_BLOCK_LI:
                ensureNewlines(1);
                atLineStart = true;
                break;
            case MD_BLOCK_UL:
            case MD_BLOCK_OL:
                if (!orderedNext.empty()) orderedNext.pop_back();
                ensureNewlines(out.empty() ? 0 : 2);
                atLineStart = true;
                break;
            case MD_BLOCK_QUOTE:
                ensureNewlines(out.empty() ? 0 : 2);
                atLineStart = true;
                break;
            case MD_BLOCK_TR:
                ensureNewlines(out.empty() ? 0 : 2);
                atLineStart = true;
                break;
            default: break;
        }
    }

    void onText(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size) {
        if (codeBlock) {
            out.append(utf8ToWide(text, size));
            if (!out.empty()) atLineStart = (out.back() == L'\n');
            return;
        }
        switch (type) {
            case MD_TEXT_NULLCHAR: out += (wchar_t)0xFFFD; break;
            case MD_TEXT_BR: out += L'\n'; atLineStart = true; break;
            case MD_TEXT_SOFTBR: out += L' '; atLineStart = false; break;
            case MD_TEXT_ENTITY: out += decodeEntity(text, size); atLineStart = false; break;
            case MD_TEXT_HTML: out += stripHtmlTags(std::string(text, size)); atLineStart = false; break;
            default:
                if (size > 0) {
                    std::wstring s = utf8ToWide(text, size);
                    if (!atLineStart) { out += s; }
                    else {
                        // Drop a single leading space generated at a paragraph start,
                        // but keep spaces inside code spans or text after list markers.
                        size_t i = 0;
                        while (i < s.size() && (s[i] == L' ' || s[i] == L'\n')) ++i;
                        out += s.substr(i);
                        if (!out.empty()) atLineStart = false;
                    }
                }
                break;
        }
    }
};

int plainEnterBlock(MD_BLOCKTYPE t, void* detail, void* ud) {
    ((PlainCollector*)ud)->onEnterBlock(t, detail); return 0;
}
int plainLeaveBlock(MD_BLOCKTYPE t, void* detail, void* ud) {
    ((PlainCollector*)ud)->onLeaveBlock(t, detail); return 0;
}
int plainEnterSpan(MD_SPANTYPE, void*, void*) { return 0; }
int plainLeaveSpan(MD_SPANTYPE, void*, void*) { return 0; }
int plainTextCb(MD_TEXTTYPE t, const MD_CHAR* text, MD_SIZE size, void* ud) {
    ((PlainCollector*)ud)->onText(t, text, size); return 0;
}

std::wstring plainFromMarkdown(const std::wstring& markdown) {
    std::wstring norm = normalizeNewlines(markdown);
    std::string input = wideToUtf8(preprocessMath(norm));
    PlainCollector c;
    MD_PARSER p = {};
    p.flags = parserFlags();
    p.enter_block = plainEnterBlock;
    p.leave_block = plainLeaveBlock;
    p.enter_span = plainEnterSpan;
    p.leave_span = plainLeaveSpan;
    p.text = plainTextCb;
    md_parse(input.data(), (MD_SIZE)input.size(), &p, &c);
    std::wstring out = c.out;
    // Trim leading blank lines and trailing whitespace.
    size_t a = 0;
    while (a < out.size() && (out[a] == L'\n' || out[a] == L' ')) ++a;
    out = out.substr(a);
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ' || out.back() == L'\t')) out.pop_back();
    // Collapse runs of three or more newlines into two.
    std::wstring clean;
    int nl = 0;
    for (wchar_t ch : out) {
        if (ch == L'\n') {
            ++nl;
            if (nl <= 2) clean += ch;
        } else {
            nl = 0;
            clean += ch;
        }
    }
    return clean;
}

// ------------------------------------------------------- HTML tag and code helpers

std::string lowerAscii(std::string s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] + 32);
    }
    return s;
}

std::wstring lowerWide(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] >= L'A' && s[i] <= L'Z') s[i] = (wchar_t)(s[i] + 32);
    }
    return s;
}

std::wstring decodeHtmlEntities(const std::string& raw) {
    std::wstring out;
    std::string text;
    auto flush = [&]() {
        if (!text.empty()) { out += utf8ToWide(text); text.clear(); }
    };
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '&') {
            size_t semi = raw.find(';', i);
            if (semi != std::string::npos && semi - i <= 12) {
                flush();
                out += decodeEntity(raw.data() + i, semi - i + 1);
                i = semi + 1;
                continue;
            }
        }
        text += raw[i++];
    }
    flush();
    return out;
}

struct HtmlTag {
    std::string name;
    bool closing = false;
    bool selfClose = false;
    std::vector<std::pair<std::string, std::wstring>> attrs;
    std::wstring attr(const std::string& key) const {
        std::string k = lowerAscii(key);
        for (const auto& a : attrs) if (a.first == k) return a.second;
        return L"";
    }
};

bool parseHtmlTag(const std::string& inner, HtmlTag& t) {
    size_t i = 0, n = inner.size();
    while (i < n && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == '\n' || inner[i] == '\r')) ++i;
    if (i < n && inner[i] == '/') { t.closing = true; ++i; }
    while (i < n && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == '\n' || inner[i] == '\r')) ++i;
    while (i < n) {
        char c = inner[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '_') {
            t.name += (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            ++i;
        } else break;
    }
    if (t.name.empty()) return false;
    if (t.closing) return true;
    while (i < n) {
        while (i < n && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == '\n' || inner[i] == '\r')) ++i;
        if (i >= n) break;
        if (inner[i] == '/') { t.selfClose = true; ++i; continue; }
        std::string key;
        while (i < n && inner[i] != '=' && inner[i] != ' ' && inner[i] != '\t' && inner[i] != '\n' && inner[i] != '/' && inner[i] != '>') {
            char c = inner[i++];
            key += (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        while (i < n && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == '\n' || inner[i] == '\r')) ++i;
        std::string val;
        if (i < n && inner[i] == '=') {
            ++i;
            while (i < n && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == '\n' || inner[i] == '\r')) ++i;
            if (i < n && (inner[i] == '"' || inner[i] == '\'')) {
                char q = inner[i++];
                while (i < n && inner[i] != q) val += inner[i++];
                if (i < n) ++i;
            } else {
                while (i < n && inner[i] != ' ' && inner[i] != '\t' && inner[i] != '\n' && inner[i] != '\r' && inner[i] != '>') val += inner[i++];
            }
        }
        if (!key.empty()) t.attrs.push_back(std::make_pair(key, decodeHtmlEntities(val)));
    }
    return true;
}

// Code block language classes: 0 plain, 1 c/c++, 2 js/ts, 3 python, 4 json,
// 5 sql, 6 shell, 7 css, 8 html/xml, 9 mermaid, 10 math.
int codeLangKind(const std::wstring& lang) {
    if (lang == L"mermaid") return 9;
    if (lang == L"math" || lang == L"latex") return 10;
    if (lang == L"c" || lang == L"cpp" || lang == L"c++" || lang == L"cc" || lang == L"cxx" ||
        lang == L"h" || lang == L"hpp" || lang == L"hh" || lang == L"java" || lang == L"cs" || lang == L"csharp" || lang == L"go" || lang == L"rust") return 1;
    if (lang == L"js" || lang == L"javascript" || lang == L"jsx" || lang == L"ts" || lang == L"typescript" || lang == L"tsx") return 2;
    if (lang == L"py" || lang == L"python") return 3;
    if (lang == L"json" || lang == L"jsonc") return 4;
    if (lang == L"sql" || lang == L"mysql" || lang == L"sqlite" || lang == L"postgres" || lang == L"pgsql") return 5;
    if (lang == L"sh" || lang == L"bash" || lang == L"shell" || lang == L"zsh" || lang == L"console") return 6;
    if (lang == L"css") return 7;
    if (lang == L"html" || lang == L"xml" || lang == L"xhtml" || lang == L"svg") return 8;
    return 0;
}

std::wstring intToW(int v) {
    wchar_t b[24];
    _snwprintf(b, 23, L"%d", v);
    b[23] = 0;
    return std::wstring(b);
}

std::wstring codeEscape(const std::wstring& s) {
    std::wstring r;
    r.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'\n') r += L"\\line ";
        else if (c == L'\t') r += L"\\tab ";
        else if (c == L'\r') {}
        else if (c == L'\\') r += L"\\\\";
        else if (c == L'{') r += L"\\{";
        else if (c == L'}') r += L"\\}";
        else if (c < 0x20) {}
        else if (c < 0x7F) r += c;
        else {
            wchar_t b[24];
            short sv = (short)(unsigned short)c;
            _snwprintf(b, 23, L"\\u%d?", (int)sv);
            b[23] = 0;
            r += b;
        }
    }
    return r;
}

bool isIdentChar(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_';
}

const wchar_t* const* keywordList(int kind, size_t& count) {
    static const wchar_t* kC[] = { L"auto", L"bool", L"break", L"case", L"catch", L"char", L"class", L"const", L"continue",
        L"default", L"delete", L"do", L"double", L"else", L"enum", L"extern", L"false", L"float", L"for", L"friend",
        L"goto", L"if", L"inline", L"int", L"long", L"namespace", L"new", L"nullptr", L"operator", L"private",
        L"protected", L"public", L"register", L"return", L"short", L"signed", L"sizeof", L"static", L"struct",
        L"switch", L"template", L"this", L"throw", L"true", L"try", L"typedef", L"typename", L"union", L"unsigned",
        L"using", L"virtual", L"void", L"volatile", L"while", L"func", L"var", L"package", L"import", L"interface",
        L"map", L"range", L"defer", L"chan", L"type", L"fn", L"let", L"mut", L"impl", L"trait", L"pub", L"use", L"match" };
    static const wchar_t* kJs[] = { L"async", L"await", L"break", L"case", L"catch", L"class", L"const", L"continue", L"debugger",
        L"default", L"delete", L"do", L"else", L"export", L"extends", L"false", L"finally", L"for", L"from", L"function",
        L"if", L"import", L"in", L"instanceof", L"let", L"new", L"null", L"of", L"return", L"static", L"super",
        L"switch", L"this", L"throw", L"true", L"try", L"typeof", L"undefined", L"var", L"void", L"while", L"with",
        L"yield", L"interface", L"type", L"enum", L"implements", L"public", L"private", L"protected", L"readonly",
        L"as", L"any", L"number", L"string", L"boolean" };
    static const wchar_t* kPy[] = { L"and", L"as", L"assert", L"async", L"await", L"break", L"class", L"continue", L"def",
        L"del", L"elif", L"else", L"except", L"False", L"finally", L"for", L"from", L"global", L"if", L"import", L"in",
        L"is", L"lambda", L"None", L"nonlocal", L"not", L"or", L"pass", L"raise", L"return", L"True", L"try", L"while",
        L"with", L"yield", L"self", L"print" };
    static const wchar_t* kJson[] = { L"true", L"false", L"null" };
    static const wchar_t* kSql[] = { L"select", L"from", L"where", L"and", L"or", L"not", L"insert", L"into", L"values",
        L"update", L"set", L"delete", L"create", L"table", L"drop", L"alter", L"join", L"inner", L"left", L"right",
        L"outer", L"on", L"group", L"by", L"order", L"having", L"limit", L"offset", L"as", L"distinct", L"union",
        L"all", L"null", L"is", L"like", L"in", L"exists", L"primary", L"key", L"foreign", L"references", L"index",
        L"default", L"int", L"integer", L"text", L"varchar", L"char", L"date", L"datetime", L"count", L"sum", L"avg",
        L"case", L"when", L"then", L"else", L"end", L"asc", L"desc", L"true", L"false", L"begin", L"commit", L"rollback" };
    static const wchar_t* kSh[] = { L"if", L"then", L"else", L"elif", L"fi", L"for", L"while", L"until", L"do", L"done",
        L"case", L"esac", L"function", L"return", L"echo", L"export", L"local", L"readonly", L"in", L"true", L"false",
        L"exit", L"set", L"unset", L"shift", L"break", L"continue", L"sudo", L"cd", L"test" };
    static const wchar_t* kCss[] = { L"color", L"background", L"background-color", L"margin", L"padding", L"border",
        L"font", L"font-size", L"font-family", L"font-weight", L"font-style", L"display", L"width", L"height",
        L"position", L"top", L"left", L"right", L"bottom", L"flex", L"grid", L"align-items", L"justify-content",
        L"text-align", L"text-decoration", L"line-height", L"content", L"important", L"none", L"block", L"inline", L"auto" };
    static const wchar_t* kHtml[] = { L"html", L"head", L"body", L"div", L"span", L"script", L"style", L"class", L"id" };
    switch (kind) {
        case 1: count = sizeof(kC) / sizeof(kC[0]); return kC;
        case 2: count = sizeof(kJs) / sizeof(kJs[0]); return kJs;
        case 3: count = sizeof(kPy) / sizeof(kPy[0]); return kPy;
        case 4: count = sizeof(kJson) / sizeof(kJson[0]); return kJson;
        case 5: count = sizeof(kSql) / sizeof(kSql[0]); return kSql;
        case 6: count = sizeof(kSh) / sizeof(kSh[0]); return kSh;
        case 7: count = sizeof(kCss) / sizeof(kCss[0]); return kCss;
        case 8: count = sizeof(kHtml) / sizeof(kHtml[0]); return kHtml;
        default: count = 0; return nullptr;
    }
}

// Tokenise code and return an RTF fragment with colors. Visible text is unchanged.
std::wstring highlightCodeRtf(const std::wstring& body, int kind) {
    if (kind <= 0 || kind >= 9) return codeEscape(body);
    std::wstring out;
    out.reserve(body.size() * 2);
    std::wstring plain;
    auto flush = [&]() { if (!plain.empty()) { out += codeEscape(plain); plain.clear(); } };
    auto emit = [&](const std::wstring& t, int color, bool italic) {
        if (t.empty()) return;
        flush();
        out += L"{\\cf" + intToW(color) + (italic ? L"\\i " : L" ") + codeEscape(t) + L"}";
    };
    size_t kwCount = 0;
    const wchar_t* const* kws = keywordList(kind, kwCount);
    bool js = (kind == 2), py = (kind == 3), sh = (kind == 6), sql = (kind == 5), css = (kind == 7), html = (kind == 8);
    bool slashComment = (kind == 1 || js);
    bool blockComment = (kind == 1 || js || py || sql || css);
    size_t i = 0;
    while (i < body.size()) {
        wchar_t c = body[i];
        if (slashComment && c == L'/' && i + 1 < body.size() && body[i + 1] == L'/') {
            size_t j = i;
            while (j < body.size() && body[j] != L'\n') ++j;
            emit(body.substr(i, j - i), 10, true);
            i = j;
            continue;
        }
        if ((py || sh) && c == L'#') {
            size_t j = i;
            while (j < body.size() && body[j] != L'\n') ++j;
            emit(body.substr(i, j - i), 10, true);
            i = j;
            continue;
        }
        if (sql && c == L'-' && i + 1 < body.size() && body[i + 1] == L'-') {
            size_t j = i;
            while (j < body.size() && body[j] != L'\n') ++j;
            emit(body.substr(i, j - i), 10, true);
            i = j;
            continue;
        }
        if (blockComment && c == L'/' && i + 1 < body.size() && body[i + 1] == L'*') {
            size_t j = i + 2;
            while (j + 1 < body.size() && !(body[j] == L'*' && body[j + 1] == L'/')) ++j;
            j = (j + 1 < body.size()) ? j + 2 : body.size();
            emit(body.substr(i, j - i), 10, true);
            i = j;
            continue;
        }
        if (html && c == L'<' && i + 3 < body.size() && body[i + 1] == L'!' && body[i + 2] == L'-' && body[i + 3] == L'-') {
            size_t p = body.find(L"-->", i + 4);
            size_t j = (p == std::wstring::npos) ? body.size() : p + 3;
            emit(body.substr(i, j - i), 10, true);
            i = j;
            continue;
        }
        if (c == L'"' || c == L'\'' || (js && c == L'`')) {
            wchar_t q = c;
            size_t j = i + 1;
            while (j < body.size()) {
                if (body[j] == L'\\' && j + 1 < body.size()) { j += 2; continue; }
                if (body[j] == q) { ++j; break; }
                if (body[j] == L'\n' && q != L'`') break;
                ++j;
            }
            emit(body.substr(i, j - i), 7, false);
            i = j;
            continue;
        }
        if (html && c == L'<' && i + 1 < body.size()) {
            size_t j = i + 1;
            if (j < body.size() && (body[j] == L'/' || body[j] == L'!' || body[j] == L'?')) ++j;
            size_t k = j;
            while (k < body.size() && ((body[k] >= L'a' && body[k] <= L'z') || (body[k] >= L'A' && body[k] <= L'Z') || body[k] == L'-' || body[k] == L':')) ++k;
            if (k > j) {
                emit(body.substr(i, k - i), 2, false);
                i = k;
                continue;
            }
        }
        if (c >= L'0' && c <= L'9') {
            size_t j = i;
            while (j < body.size() && (isIdentChar(body[j]) || body[j] == L'.')) ++j;
            emit(body.substr(i, j - i), 4, false);
            i = j;
            continue;
        }
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || (js && c == L'$')) {
            size_t j = i + 1;
            while (j < body.size() && (isIdentChar(body[j]) || (js && body[j] == L'$'))) ++j;
            std::wstring w = body.substr(i, j - i);
            std::wstring lw = lowerWide(w);
            bool kw = false;
            for (size_t x = 0; x < kwCount; ++x) {
                if (lw == kws[x]) { kw = true; break; }
            }
            if (kw) emit(w, 2, false);
            else plain += w;
            i = j;
            continue;
        }
        plain += c;
        ++i;
    }
    flush();
    return out;
}

// ------------------------------------------------------------------------- RTF

struct TableCell {
    std::wstring content;
    MD_ALIGN align = MD_ALIGN_DEFAULT;
    bool header = false;
};

struct RtfRenderer {
    std::wstring out;
    std::wstring* capture = nullptr; // non-null while collecting a table cell
    std::wstring codeBuf;
    bool codeBlock = false;

    int basePt = 10;
    int quoteDepth = 0;
    bool openPara = false;

    struct ListState { bool ordered; int next; };
    std::vector<ListState> lists;
    struct LiState { bool justOpened; };
    std::vector<LiState> liStack;

    bool inTable = false;
    bool inHtmlBlock = false;
    bool skipImage = false;
    int tableCols = 1;
    std::vector<TableCell> cells;
    const md::ImageResolver* imageResolver = nullptr;
    int maxImageWidthPx = 0;

    std::string codeLang;
    struct HtmlFrame { std::string tag; bool group = false; bool paragraphOnClose = false; bool isLink = false; int orderedNext = 1; };
    std::vector<HtmlFrame> htmlFrames;
    bool htmlSkip = false;
    std::string htmlSkipTag;
    size_t captureHtmlDepth = 0;
    md::RtfLineMarkers* lineMarkers = nullptr;
    std::vector<md::RtfLink>* links = nullptr;
    struct ActiveLink { std::wstring target, label; };
    std::vector<ActiveLink> activeLinks;

    explicit RtfRenderer(int pt, const md::ImageResolver* resolver, int maxWidthPx, std::vector<md::RtfLink>* outLinks, md::RtfLineMarkers* markers)
        : basePt(pt < 7 ? 7 : (pt > 24 ? 24 : pt)), imageResolver(resolver), maxImageWidthPx(maxWidthPx), lineMarkers(markers), links(outLinks) {}

    std::wstring markerWord(wchar_t c) {
        return L"\\u" + num((int)(short)(unsigned short)c) + L"?";
    }

    std::wstring markCodeLines(const std::wstring& text) {
        if (!lineMarkers || !lineMarkers->hard) return text;
        std::wstring r;
        r.reserve(text.size() + 64);
        for (size_t i = 0; i < text.size();) {
            if (text.compare(i, 6, L"\\line ") == 0) {
                r += markerWord(lineMarkers->hard) + L"\\line ";
                ++lineMarkers->hardCount;
                i += 6;
            } else {
                r += text[i++];
            }
        }
        return r;
    }
    void finishLink() {
        if (activeLinks.empty()) return;
        ActiveLink a = activeLinks.back();
        activeLinks.pop_back();
        if (!links || a.target.empty()) return;
        std::wstring label = a.label;
        if (label.empty()) label = a.target;
        links->push_back({ label, a.target });
    }

    static std::wstring num(int n) {
        wchar_t b[24];
        _snwprintf(b, 23, L"%d", n);
        b[23] = 0;
        return std::wstring(b);
    }

    int baseHalf() const { return basePt * 2; }

    void write(const std::wstring& s) {
        if (capture) *capture += s;
        else out += s;
    }
    void write(const wchar_t* s) {
        if (capture) *capture += s;
        else out += s;
    }

    // Escape plain text for RTF. lineMode: 0 = leave newlines out, 1 = \line, 2 = \par.
    std::wstring escaped(const std::wstring& text, int lineMode) const {
        std::wstring r;
        r.reserve(text.size() + 16);
        for (size_t i = 0; i < text.size(); ++i) {
            wchar_t c = text[i];
            if (c == L'\\') r += L"\\\\";
            else if (c == L'{') r += L"\\{";
            else if (c == L'}') r += L"\\}";
            else if (c == L'\n') {
                if (lineMode == 1) r += L"\\line ";
                else if (lineMode == 2) r += L"\\par ";
                else r += L" ";
            } else if (c == L'\r') {
                // ignore; input is normalized
            } else if (c == L'\t') r += L"\\tab ";
            else if (c < 0x20) {
                // skip other control characters
            } else if (c < 0x7F) r += c;
            else {
                // \uN? takes a signed 16-bit value. Surrogate pairs are sent as
                // two units, which RichEdit reassembles.
                short sv = (short)(unsigned short)c;
                r += L"\\u";
                r += num((int)sv);
                r += L"?";
            }
        }
        return r;
    }

    void closePara() {
        if (openPara) {
            write(L"\\par ");
            openPara = false;
        }
    }

    std::wstring normalStyle(int left, int first, int right, int before, int after) {
        std::wstring s = L"\\pard\\ql\\li" + num(left) + L"\\fi" + num(first) + L"\\ri" + num(right) +
                         L"\\sb" + num(before) + L"\\sa" + num(after) + L"\\f0\\fs" + num(baseHalf());
        if (quoteDepth > 0) s += L"\\i\\cf13";
        else s += L"\\i0\\cf1";
        s += L"\\b0\\ulnone\\strike0 ";
        return s;
    }

    void ensureParagraph() {
        if (capture || openPara) return;
        if (!liStack.empty() && liStack.back().justOpened) {
            liStack.back().justOpened = false;
            openPara = true;
            return;
        }
        int left = quoteDepth * 280 + (!lists.empty() ? (int)lists.size() * 340 : 0);
        write(normalStyle(left, 0, 0, 0, 140));
        openPara = true;
    }

    // ---- block handlers -----------------------------------------------------

    void onEnterBlock(MD_BLOCKTYPE t, void* detail) {
        switch (t) {
            case MD_BLOCK_DOC:
                break;
            case MD_BLOCK_QUOTE:
                if (!capture) ++quoteDepth;
                break;
            case MD_BLOCK_UL: {
                const MD_BLOCK_UL_DETAIL* d = (const MD_BLOCK_UL_DETAIL*)detail;
                (void)d;
                lists.push_back({false, 0});
                break;
            }
            case MD_BLOCK_OL: {
                const MD_BLOCK_OL_DETAIL* d = (const MD_BLOCK_OL_DETAIL*)detail;
                lists.push_back({true, d ? (int)d->start : 1});
                break;
            }
            case MD_BLOCK_LI:
                onEnterLi((const MD_BLOCK_LI_DETAIL*)detail);
                break;
            case MD_BLOCK_HR:
                if (capture) break;
                closePara();
                write(L"\\pard\\ql\\li" + num(quoteDepth * 280) + L"\\fi0\\ri0\\sb120\\sa180\\brdrb\\brdrs\\brdrw10\\brdrcf6\\brsp20\\f0\\fs" +
                      num(baseHalf()) + L"\\cf6 \\~ ");
                openPara = true;
                break;
            case MD_BLOCK_H:
                onEnterHeading((const MD_BLOCK_H_DETAIL*)detail);
                break;
            case MD_BLOCK_CODE:
                onEnterCode((const MD_BLOCK_CODE_DETAIL*)detail);
                break;
            case MD_BLOCK_HTML:
                if (!capture) {
                    closePara();
                    inHtmlBlock = true;
                }
                break;
            case MD_BLOCK_P:
                if (capture) break;
                if (!liStack.empty() && liStack.back().justOpened) {
                    liStack.back().justOpened = false;
                    openPara = true;
                    break;
                }
                if (openPara) write(L"\\par ");
                {
                    int left = quoteDepth * 280 + (!lists.empty() ? (int)lists.size() * 340 : 0);
                    write(normalStyle(left, 0, 0, 0, 150));
                }
                openPara = true;
                break;
            case MD_BLOCK_TABLE:
                onEnterTable((const MD_BLOCK_TABLE_DETAIL*)detail);
                break;
            case MD_BLOCK_THEAD:
            case MD_BLOCK_TBODY:
                break;
            case MD_BLOCK_TR:
                cells.clear();
                break;
            case MD_BLOCK_TH:
            case MD_BLOCK_TD: {
                const MD_BLOCK_TD_DETAIL* d = (const MD_BLOCK_TD_DETAIL*)detail;
                TableCell c;
                c.header = (t == MD_BLOCK_TH);
                c.align = d ? d->align : MD_ALIGN_DEFAULT;
                cells.push_back(c);
                capture = &cells.back().content;
                captureHtmlDepth = htmlFrames.size();
                break;
            }
            default:
                break;
        }
    }

    void onLeaveBlock(MD_BLOCKTYPE t, void* detail) {
        (void)detail;
        switch (t) {
            case MD_BLOCK_QUOTE:
                if (!capture) { if (quoteDepth > 0) --quoteDepth; }
                break;
            case MD_BLOCK_UL:
            case MD_BLOCK_OL:
                if (!capture) closePara();
                if (!lists.empty()) lists.pop_back();
                break;
            case MD_BLOCK_LI:
                closeHtmlAll();
                if (!liStack.empty()) liStack.pop_back();
                break;
            case MD_BLOCK_HR:
                break;
            case MD_BLOCK_H:
                closeHtmlAll();
                write(L"}");
                break;
            case MD_BLOCK_CODE:
                onLeaveCode();
                break;
            case MD_BLOCK_P:
                closeHtmlAll();
                break;
            case MD_BLOCK_HTML:
                closeHtmlAll();
                if (!capture && inHtmlBlock) {
                    closePara();
                    inHtmlBlock = false;
                }
                break;
            case MD_BLOCK_TABLE:
                onLeaveTable();
                break;
            case MD_BLOCK_TR:
                finishRow();
                break;
            case MD_BLOCK_TH:
            case MD_BLOCK_TD:
                closeHtmlTo(captureHtmlDepth, false);
                capture = nullptr;
                break;
            default:
                break;
        }
    }

    void onEnterLi(const MD_BLOCK_LI_DETAIL* d) {
        if (capture) return;
        if (openPara) {
            write(L"\\par ");
            openPara = false;
        }
        int depth = lists.empty() ? 1 : (int)lists.size();
        bool ordered = !lists.empty() && lists.back().ordered;
        std::wstring marker;
        bool isTask = d && d->is_task;
        if (isTask) {
            bool checked = (d->task_mark == 'x' || d->task_mark == 'X');
            marker = checked ? L"{\\b\\cf7 [x]}" : L"{\\b\\cf2 [ ]}";
        } else if (ordered) {
            int n = lists.back().next++;
            marker = num(n) + L".";
        } else {
            marker = L"\\bullet";
        }
        int left = quoteDepth * 280 + depth * 340;
        int first = -280;
        // Task markers are wider than bullets; give them more room so the tab
        // lands on the text column in RichEdit instead of the next default tab.
        if (isTask) { left += 120; first = -400; }
        write(L"\\pard\\ql\\li" + num(left) + L"\\fi" + num(first) + L"\\ri60\\sb20\\sa70\\tx" + num(left) +
              L"\\f0\\fs" + num(baseHalf()) + L"\\i0\\cf1\\b0\\ulnone\\strike0 ");
        write(marker);
        write(L"\\tab ");
        openPara = true;
        liStack.push_back({true});
    }

    void onEnterHeading(const MD_BLOCK_H_DETAIL* d) {
        int level = d ? (int)d->level : 1;
        if (level < 1) level = 1;
        if (level > 6) level = 6;
        static const int addPt[7] = { 0, 8, 4, 2, 1, 0, 0 };
        int pt = basePt + addPt[level];
        int fs = pt * 2;
        std::wstring style = L"{\\b\\cf" + num(level >= 5 ? 10 : 12) + L"\\f0\\fs" + num(fs) + L"\\i0\\ulnone\\strike0 ";
        if (capture) {
            write(style);
            return;
        }
        closePara();
        int left = quoteDepth * 280;
        int before = (level == 1) ? 80 : (level == 2 ? 260 : 200);
        int after = (level <= 2) ? 120 : 90;
        write(L"\\pard\\ql\\li" + num(left) + L"\\fi0\\ri0\\sb" + num(before) + L"\\sa" + num(after) + L"\\keepn\\f0\\fs" +
              num(fs) + L"\\b0\\cf1\\i0\\ulnone\\strike0 ");
        write(style);
        openPara = true;
    }

    void onEnterCode(const MD_BLOCK_CODE_DETAIL* d) {
        codeLang.clear();
        if (d && d->lang.size > 0) {
            std::string l = lowerAscii(std::string(d->lang.text, d->lang.size));
            size_t e = l.find_first_of(" \t,;");
            if (e != std::string::npos) l.resize(e);
            codeLang = l;
        }
        int kind = codeLangKind(utf8ToWide(codeLang));
        if (capture) {
            // A code block inside a table cell: keep it readable inline.
            write(L"{\\f1\\cf4 ");
            codeBlock = true;
            codeBuf.clear();
            return;
        }
        closePara();
        int left = quoteDepth * 280 + 160;
        int fs = std::max(14, (basePt - 1) * 2);
        if (kind == 10) {
            // Display math: show the LaTeX source in an accented monospace box.
            write(L"\\pard\\ql\\li" + num(left) + L"\\fi0\\ri80\\sb80\\sa150\\cbpat5\\brdrl\\brdrs\\brdrw12\\brdrcf6\\brsp80\\f1\\fs" +
                  num(fs) + L"\\cf2\\i\\b0\\ulnone\\strike0 ");
        } else {
            write(L"\\pard\\ql\\li" + num(left) + L"\\fi0\\ri80\\sb80\\sa150\\cbpat5\\brdrl\\brdrs\\brdrw12\\brdrcf6\\brsp80\\f1\\fs" +
                  num(fs) + L"\\cf1\\i0\\b0\\ulnone\\strike0 ");
        }
        openPara = true;
        codeBlock = true;
        codeBuf.clear();
    }

    void onLeaveCode() {
        if (!codeBlock) return;
        codeBlock = false;
        int kind = codeLangKind(utf8ToWide(codeLang));
        std::wstring body = codeBuf;
        // Drop a single trailing newline: \par will close the paragraph.
        if (!body.empty() && body.back() == L'\n') body.pop_back();
        if (kind == 9 && !capture) {
            // Mermaid source: label it, since the diagram engine is not on XP.
            write(L"{\\b\\cf10 [Mermaid diagram]}\\line ");
        }
        std::wstring text;
        if (kind >= 1 && kind <= 8 && kind != 9 && kind != 10) {
            text = highlightCodeRtf(body, kind);
        } else {
            text = codeEscape(body);
        }
        write(markCodeLines(text));
        if (capture) write(L"}");
        codeBuf.clear();
        codeLang.clear();
    }

    // ---- embedded HTML ------------------------------------------------------

    void htmlEnsurePara() {
        if (!capture && !openPara) ensureParagraph();
    }

    void emitHtmlText(const std::string& raw) {
        std::wstring text = decodeHtmlEntities(raw);
        if (text.empty()) return;
        if (!activeLinks.empty()) activeLinks.back().label += text;
        if (!capture && !openPara) ensureParagraph();
        write(escaped(text, 0));
    }

    void closeHtmlTo(size_t depth, bool addParagraph) {
        while (htmlFrames.size() > depth) {
            HtmlFrame f = htmlFrames.back();
            htmlFrames.pop_back();
            if (f.group) write(L"}");
            if (addParagraph && f.paragraphOnClose && !capture) write(L"\\par ");
        }
    }

    void closeHtmlAll() {
        closeHtmlTo(0, false);
        htmlSkip = false;
        htmlSkipTag.clear();
    }

    void openHtmlGroup(const std::string& tag, const std::wstring& rtf) {
        htmlEnsurePara();
        write(rtf);
        HtmlFrame f;
        f.tag = tag;
        f.group = true;
        htmlFrames.push_back(f);
    }

    void handleHtmlClose(const std::string& name) {
        for (size_t idx = htmlFrames.size(); idx > 0; --idx) {
            if (htmlFrames[idx - 1].tag == name) {
                while (htmlFrames.size() >= idx) {
                    HtmlFrame f = htmlFrames.back();
                    htmlFrames.pop_back();
                    if (f.group) write(L"}");
                    if (f.isLink) finishLink();
                    if (f.paragraphOnClose) {
                        if (capture) write(L" ");
                        else write(L"\\par ");
                    }
                }
                return;
            }
        }
    }

    void handleHtmlOpen(const HtmlTag& t) {
        const std::string& n = t.name;
        if (n == "b" || n == "strong") { openHtmlGroup(n, L"{\\b "); return; }
        if (n == "i" || n == "em" || n == "cite" || n == "var") { openHtmlGroup(n, L"{\\i "); return; }
        if (n == "u" || n == "ins") { openHtmlGroup(n, L"{\\ul "); return; }
        if (n == "s" || n == "del" || n == "strike") { openHtmlGroup(n, L"{\\strike "); return; }
        if (n == "code" || n == "tt" || n == "kbd" || n == "samp") { openHtmlGroup(n, L"{\\f1\\cf4\\i0\\b0 "); return; }
        if (n == "mark") { openHtmlGroup(n, L"{\\highlight9 "); return; }
        if (n == "sup") { openHtmlGroup(n, L"{\\super "); return; }
        if (n == "sub") { openHtmlGroup(n, L"{\\sub "); return; }
        if (n == "a") {
            std::wstring href = t.attr("href");
            activeLinks.push_back({ href, L"" });
            openHtmlGroup(n, L"{\\cf2\\ul ");
            if (!htmlFrames.empty()) htmlFrames.back().isLink = true;
            return;
        }
        if (n == "span") {
            std::wstring cls = lowerWide(t.attr("class"));
            if (cls.find(L"math") != std::wstring::npos) { openHtmlGroup(n, L"{\\f1\\i\\cf4 "); return; }
            HtmlFrame f; f.tag = n;
            htmlFrames.push_back(f);
            return;
        }
        if (n == "blockquote") { openHtmlGroup(n, L"{\\i\\cf13 "); return; }
        if (n == "br") {
            if (capture) write(L" ");
            else {
                htmlEnsurePara();
                if (lineMarkers && lineMarkers->br) {
                    ++lineMarkers->brCount;
                    write(markerWord(lineMarkers->br) + L"\\line ");
                } else {
                    write(L"\\line ");
                }
            }
            return;
        }
        if (n == "hr") {
            if (capture) { write(L" "); return; }
            closeHtmlAll();
            closePara();
            write(L"\\pard\\ql\\li" + num(quoteDepth * 280) + L"\\fi0\\ri0\\sb120\\sa180\\brdrb\\brdrs\\brdrw10\\brdrcf6\\brsp20\\f0\\fs" +
                  num(baseHalf()) + L"\\cf6 \\~ ");
            openPara = true;
            return;
        }
        if (n == "p" || n == "div" || n == "section" || n == "article" || n == "header" || n == "footer") {
            if (!capture) {
                if (!openPara) ensureParagraph();
                else write(L"\\par ");
            } else write(L" ");
            HtmlFrame f; f.tag = n; f.paragraphOnClose = true;
            htmlFrames.push_back(f);
            return;
        }
        if (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') {
            int lvl = n[1] - '0';
            int fs = baseHalf() + (lvl == 1 ? 10 : (lvl == 2 ? 6 : (lvl == 3 ? 3 : 1)));
            if (!capture) {
                closeHtmlAll();
                closePara();
                int left = quoteDepth * 280;
                write(L"\\pard\\ql\\li" + num(left) + L"\\fi0\\ri0\\sb120\\sa80\\f0\\fs" + num(fs) + L"\\b0\\cf1\\i0\\ulnone\\strike0 ");
                openPara = true;
            }
            openHtmlGroup(n, L"{\\b\\fs" + num(fs) + L" ");
            if (!htmlFrames.empty()) htmlFrames.back().paragraphOnClose = true;
            return;
        }
        if (n == "ul" || n == "ol") {
            HtmlFrame f; f.tag = n; f.orderedNext = 1;
            htmlFrames.push_back(f);
            return;
        }
        if (n == "li") {
            if (!capture) {
                if (openPara) write(L"\\par ");
                else ensureParagraph();
                bool ordered = false;
                int number = 0;
                for (size_t k = htmlFrames.size(); k > 0; --k) {
                    if (htmlFrames[k - 1].tag == "ol") { ordered = true; number = htmlFrames[k - 1].orderedNext++; break; }
                    if (htmlFrames[k - 1].tag == "ul") break;
                }
                if (ordered) write(num(number) + L".\\tab ");
                else write(L"\\bullet\\tab ");
            } else write(L" ");
            HtmlFrame f; f.tag = n; f.paragraphOnClose = true;
            htmlFrames.push_back(f);
            return;
        }
        if (n == "img") {
            std::wstring src = t.attr("src");
            std::wstring alt = t.attr("alt");
            std::wstring picture;
            if (!capture && imageResolver && *imageResolver && src.size() >= 2 && src[0] == L':' && src[1] == L'/') {
                picture = (*imageResolver)(src, maxImageWidthPx);
            }
            if (!picture.empty()) {
                ensureParagraph();
                write(picture);
            } else {
                htmlEnsurePara();
                std::wstring label = alt.empty() ? (src.empty() ? L"image" : src) : alt;
                write(L"{\\i\\cf3 [Image: " + escaped(label, 0) + L"]}");
            }
            return;
        }
        // Unknown tags are ignored; their text is kept.
    }

    void handleHtml(const std::string& raw) {
        size_t i = 0;
        while (i < raw.size()) {
            if (htmlSkip) {
                std::string lower = lowerAscii(raw.substr(i));
                std::string needle = "</" + htmlSkipTag;
                size_t p = lower.find(needle);
                if (p == std::string::npos) return;
                size_t gt = raw.find('>', i + p);
                if (gt == std::string::npos) return;
                htmlSkip = false;
                htmlSkipTag.clear();
                i = gt + 1;
                continue;
            }
            size_t lt = raw.find('<', i);
            if (lt == std::string::npos) { emitHtmlText(raw.substr(i)); break; }
            if (lt > i) emitHtmlText(raw.substr(i, lt - i));
            if (lt + 3 < raw.size() && raw.compare(lt, 4, "<!--") == 0) {
                size_t ce = raw.find("-->", lt + 4);
                i = (ce == std::string::npos) ? raw.size() : ce + 3;
                continue;
            }
            size_t gt = raw.find('>', lt + 1);
            if (gt == std::string::npos) break;
            std::string inner = raw.substr(lt + 1, gt - lt - 1);
            i = gt + 1;
            HtmlTag t;
            if (!parseHtmlTag(inner, t)) continue;
            if (t.name == "script" || t.name == "style") {
                if (!t.closing) { htmlSkip = true; htmlSkipTag = t.name; }
                continue;
            }
            if (t.closing) handleHtmlClose(t.name);
            else handleHtmlOpen(t);
        }
    }

    void onEnterTable(const MD_BLOCK_TABLE_DETAIL* d) {
        if (capture) return; // nested tables are not supported; content stays inline
        closePara();
        inTable = true;
        tableCols = d && d->col_count > 0 ? (int)d->col_count : 1;
        if (tableCols > 24) tableCols = 24;
        cells.clear();
    }

    void onLeaveTable() {
        if (capture) return;
        if (!inTable) return;
        inTable = false;
        cells.clear();
        // Word/RichEdit need a paragraph after a table; set one up and mark it
        // open so the next block (or the document close) ends it with \par.
        write(L"\\pard\\ql\\li0\\fi0\\ri0\\sb0\\sa140\\f0\\fs" + num(baseHalf()) + L"\\cf1\\i0\\b0\\ulnone\\strike0 ");
        openPara = true;
    }

    void finishRow() {
        if (capture) { capture = nullptr; }
        if (!inTable) { cells.clear(); return; }
        if (cells.empty()) return;
        int cols = std::max(tableCols, (int)cells.size());
        if (cols < 1) cols = 1;
        if (cols > 24) cols = 24;
        // 5400 twips = 3.75 in (about 360 px at 96 dpi). This fits the split
        // preview pane on a 1024-wide screen and still looks right in the viewer.
        const int total = 5400;
        int width = total / cols;
        bool headerRow = false;
        for (const auto& c : cells) if (c.header) { headerRow = true; break; }

        std::wstring row = L"\\trowd\\trgaph100\\trleft0\\trrh260";
        if (headerRow) row += L"\\trhdr";
        for (int i = 0; i < cols; ++i) {
            bool hdr = i < (int)cells.size() && cells[i].header;
            int right = (i == cols - 1) ? total : width * (i + 1);
            row += L"\\clvertalt";
            if (hdr) row += L"\\clcbpat11";
            row += L"\\clbrdrt\\brdrs\\brdrw8\\brdrcf6\\clbrdrl\\brdrs\\brdrw8\\brdrcf6\\clbrdrb\\brdrs\\brdrw8\\brdrcf6\\clbrdrr\\brdrs\\brdrw8\\brdrcf6\\cellx";
            row += num(right);
        }
        write(row);
        write(L"\n");
        int bodyFs = std::max(14, baseHalf() - 1);
        for (int i = 0; i < cols; ++i) {
            const TableCell* c = i < (int)cells.size() ? &cells[i] : nullptr;
            std::wstring align = L"\\ql";
            if (c && c->align == MD_ALIGN_CENTER) align = L"\\qc";
            else if (c && c->align == MD_ALIGN_RIGHT) align = L"\\qr";
            write(L"\\pard\\intbl" + align + L"\\li0\\fi0\\ri70\\sb40\\sa40\\f0\\fs" + num(bodyFs) + L" ");
            if (c && c->header) write(L"\\b\\cf12\\i0 ");
            else write(L"\\b0\\cf1\\i0 ");
            if (c && !c->content.empty()) write(c->content);
            write(L"\\cell ");
        }
        write(L"\\row\n");
        cells.clear();
    }

    // ---- inline handlers ----------------------------------------------------

    void onEnterSpan(MD_SPANTYPE t, void* detail) {
        if (skipImage) return;
        switch (t) {
            case MD_SPAN_EM: write(L"{\\i "); break;
            case MD_SPAN_STRONG: write(L"{\\b "); break;
            case MD_SPAN_DEL: write(L"{\\strike "); break;
            case MD_SPAN_U: write(L"{\\ul "); break;
            case MD_SPAN_CODE: {
                int fs = std::max(14, (basePt - 1) * 2);
                write(L"{\\f1\\cf4\\fs" + num(fs) + L"\\i0\\b0\\strike0 ");
                break;
            }
            case MD_SPAN_A: {
                // NOTE: RTF HYPERLINK fields are not used here. Wine's RichEdit
                // (both Riched20 and Msftedit) silently drops every fldrslt, which
                // makes link labels disappear. Visible styled text works on
                // Windows XP, Vista, 7 and Wine; renderRtf returns link targets
                // separately and the host marks the labels as RichEdit links.
                const MD_SPAN_A_DETAIL* d = (const MD_SPAN_A_DETAIL*)detail;
                std::wstring href = d ? utf8ToWide(d->href.text, d->href.size) : L"";
                activeLinks.push_back({ href, L"" });
                write(L"{\\cf2\\ul ");
                break;
            }
            case MD_SPAN_IMG: {
                const MD_SPAN_IMG_DETAIL* d = (const MD_SPAN_IMG_DETAIL*)detail;
                std::wstring src = d ? utf8ToWide(d->src.text, d->src.size) : L"";
                std::wstring picture;
                if (imageResolver && *imageResolver && !capture && d) picture = (*imageResolver)(src, maxImageWidthPx);
                if (!picture.empty()) {
                    ensureParagraph();
                    write(picture);
                    skipImage = true;
                    break;
                }
                write(L"{\\i\\cf3 [Image: ");
                break;
            }
            default:
                write(L"{");
                break;
        }
    }

    void onLeaveSpan(MD_SPANTYPE t, void* detail) {
        (void)detail;
        if (skipImage) {
            if (t == MD_SPAN_IMG) skipImage = false;
            return;
        }
        switch (t) {
            case MD_SPAN_A: write(L"}"); finishLink(); break;
            case MD_SPAN_IMG: write(L"]} "); break;
            default: write(L"}"); break;
        }
    }

    void onText(MD_TEXTTYPE t, const MD_CHAR* text, MD_SIZE size) {
        if (skipImage) return;
        if (codeBlock) {
            if (t != MD_TEXT_HTML && t != MD_TEXT_NULLCHAR) codeBuf += utf8ToWide(text, size);
            return;
        }
        if (t == MD_TEXT_HTML) {
            handleHtml(std::string(text, size));
            return;
        }
        if (t == MD_TEXT_BR) {
            ensureParagraph();
            if (lineMarkers && lineMarkers->hard) {
                ++lineMarkers->hardCount;
                write(markerWord(lineMarkers->hard) + L"\\line ");
            } else {
                write(L"\\line ");
            }
            return;
        }
        if (t == MD_TEXT_SOFTBR) {
            if (!activeLinks.empty()) activeLinks.back().label += L" ";
            ensureParagraph();
            if (lineMarkers && lineMarkers->soft) {
                ++lineMarkers->softCount;
                write(markerWord(lineMarkers->soft) + L" ");
            } else {
                write(L" ");
            }
            return;
        }
        if (t == MD_TEXT_NULLCHAR) {
            if (!activeLinks.empty()) activeLinks.back().label += L"\uFFFD";
            ensureParagraph();
            write(L"\\u65533?");
            return;
        }
        ensureParagraph();
        if (t == MD_TEXT_ENTITY) {
            std::wstring ent = decodeEntity(text, size);
            if (!activeLinks.empty()) activeLinks.back().label += ent;
            write(escaped(ent, 0));
        } else {
            std::wstring plain = utf8ToWide(text, size);
            if (!activeLinks.empty()) activeLinks.back().label += plain;
            write(escaped(plain, 0));
        }
    }
};

int rtfEnterBlock(MD_BLOCKTYPE t, void* detail, void* ud) { ((RtfRenderer*)ud)->onEnterBlock(t, detail); return 0; }
int rtfLeaveBlock(MD_BLOCKTYPE t, void* detail, void* ud) { ((RtfRenderer*)ud)->onLeaveBlock(t, detail); return 0; }
int rtfEnterSpan(MD_SPANTYPE t, void* detail, void* ud) { ((RtfRenderer*)ud)->onEnterSpan(t, detail); return 0; }
int rtfLeaveSpan(MD_SPANTYPE t, void* detail, void* ud) { ((RtfRenderer*)ud)->onLeaveSpan(t, detail); return 0; }
int rtfTextCb(MD_TEXTTYPE t, const MD_CHAR* text, MD_SIZE size, void* ud) { ((RtfRenderer*)ud)->onText(t, text, size); return 0; }

const wchar_t* kRtfHeader =
    L"{\\rtf1\\ansi\\ansicpg1252\\deff0\\uc1\n"
    L"{\\fonttbl{\\f0\\fnil\\fcharset0 Tahoma;}{\\f1\\fmodern\\fcharset0 Courier New;}{\\f2\\froman\\fcharset0 Georgia;}}\n"
    L"{\\colortbl ;\\red32\\green33\\blue36;\\red37\\green99\\blue235;\\red95\\green99\\blue104;"
    L"\\red180\\green35\\blue24;\\red241\\green243\\blue245;\\red229\\green231\\blue235;"
    L"\\red21\\green128\\blue61;\\red255\\green255\\blue255;\\red255\\green244\\blue214;"
    L"\\red107\\green114\\blue128;\\red243\\green244\\blue246;\\red31\\green41\\blue55;"
    L"\\red75\\green85\\blue99;}\n"
    L"\\viewkind4\\pard\\f0\\fs20\\cf1\\i0\\b0\\ulnone\\strike0\n";

const wchar_t* kRtfHeaderDark =
    L"{\\rtf1\\ansi\\ansicpg1252\\deff0\\uc1\n"
    L"{\\fonttbl{\\f0\\fnil\\fcharset0 Tahoma;}{\\f1\\fmodern\\fcharset0 Courier New;}{\\f2\\froman\\fcharset0 Georgia;}}\n"
    L"{\\colortbl ;\\red230\\green234\\blue240;\\red96\\green165\\blue250;\\red148\\green163\\blue184;"
    L"\\red252\\green165\\blue165;\\red38\\green41\\blue48;\\red148\\green163\\blue184;"
    L"\\red74\\green222\\blue128;\\red230\\green234\\blue240;\\red82\\green65\\blue20;"
    L"\\red156\\green163\\blue175;\\red38\\green41\\blue48;\\red241\\green245\\blue249;"
    L"\\red178\\green188\\blue202;}\n"
    L"\\viewkind4\\pard\\f0\\fs20\\cf1\\i0\\b0\\ulnone\\strike0\n";

} // namespace

namespace md {

std::wstring renderHtml(const std::wstring& markdown) {
    return htmlFragment(markdown);
}

std::wstring renderHtmlDocument(const std::wstring& markdown, const std::wstring& title) {
    std::wstring body = htmlFragment(markdown);
    std::wstring t = title.empty() ? L"Note" : title;
    std::wstring doc;
    doc.reserve(body.size() + 4096);
    doc += L"<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n";
    doc += L"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
    doc += L"<title>" + escapeHtml(t) + L"</title>\n<style>\n";
    doc += kHtmlCss;
    doc += L"\n</style>\n</head>\n<body>\n<main class=\"note\">\n";
    doc += body;
    doc += L"\n</main>\n</body>\n</html>\n";
    return doc;
}

std::wstring renderRtf(const std::wstring& markdown, int baseFontPt, const ImageResolver& imageResolver, int maxImageWidthPx, std::vector<RtfLink>* links, bool dark, RtfLineMarkers* lineMarkers) {
    RtfRenderer r(baseFontPt, &imageResolver, maxImageWidthPx, links, lineMarkers);
    r.out.reserve(markdown.size() * 4 + 1200);
    r.out += dark ? kRtfHeaderDark : kRtfHeader;
    std::wstring norm = normalizeNewlines(markdown);
    std::string input = wideToUtf8(preprocessMath(norm));
    MD_PARSER p = {};
    p.flags = parserFlags();
    p.enter_block = rtfEnterBlock;
    p.leave_block = rtfLeaveBlock;
    p.enter_span = rtfEnterSpan;
    p.leave_span = rtfLeaveSpan;
    p.text = rtfTextCb;
    int rc = md_parse(input.data(), (MD_SIZE)input.size(), &p, &r);
    r.closeHtmlAll();
    r.closePara();
    if (rc != 0) {
        // Parsing can only fail on callback errors; our callbacks never fail.
        // Still return a valid document with the escaped source as a fallback.
        r.out += L"\\pard\\f0\\fs" + RtfRenderer::num(r.baseHalf()) + L"\\cf1 " + r.escaped(norm, 2);
    }
    r.out += L"}";
    return r.out;
}

std::wstring plainText(const std::wstring& markdown, size_t maxChars) {
    std::wstring text = plainFromMarkdown(markdown);
    if (maxChars > 0) return cutWithDots(text, maxChars);
    return text;
}

std::wstring excerpt(const std::wstring& markdown, size_t maxChars) {
    std::wstring text = plainFromMarkdown(markdown);
    std::wstring one;
    one.reserve(text.size());
    bool space = false;
    for (wchar_t c : text) {
        if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r') {
            space = !one.empty();
        } else {
            if (space) { one += L' '; space = false; }
            one += c;
        }
    }
    if (one.size() > maxChars) one = cutWithDots(one, maxChars);
    return one;
}

std::wstring defaultTitle(const std::wstring& markdown) {
    std::wstring norm = normalizeNewlines(markdown);
    std::wstring fallback;
    size_t pos = 0;
    while (pos <= norm.size()) {
        size_t end = norm.find(L'\n', pos);
        if (end == std::wstring::npos) end = norm.size();
        std::wstring line = trimWs(norm.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty()) continue;
        if (line.compare(0, 3, L"```") == 0 || line.compare(0, 3, L"~~~") == 0) continue;
        if (line == L"---" || line == L"***" || line == L"___") continue;
        // Strip block quote markers and ATX heading hashes.
        for (;;) {
            if (line.empty()) break;
            if (line[0] == L'>') { line = trimWs(line.substr(1)); continue; }
            if (line[0] == L'#') {
                size_t i = 0;
                while (i < line.size() && line[i] == L'#') ++i;
                line = trimWs(line.substr(i));
                continue;
            }
            break;
        }
        // Strip list markers.
        if (line.size() >= 2 && (line[0] == L'-' || line[0] == L'*' || line[0] == L'+') &&
            (line[1] == L' ' || line[1] == L'\t')) {
            line = trimWs(line.substr(2));
        } else {
            size_t i = 0;
            while (i < line.size() && line[i] >= L'0' && line[i] <= L'9') ++i;
            if (i > 0 && i + 1 < line.size() && (line[i] == L'.' || line[i] == L')') && line[i + 1] == L' ') {
                line = trimWs(line.substr(i + 2));
            }
        }
        // Task list marker.
        if (line.size() >= 3 && line[0] == L'[' && line[2] == L']') {
            wchar_t m = line[1];
            if (m == L' ' || m == L'x' || m == L'X') line = trimWs(line.substr(3));
        }
        if (line.empty()) continue;
        std::wstring plain = plainFromMarkdown(line);
        // plainFromMarkdown may insert blank lines; keep the first line only.
        size_t nl = plain.find(L'\n');
        if (nl != std::wstring::npos) plain = plain.substr(0, nl);
        plain = trimWs(plain);
        if (plain.empty()) continue;
        if (fallback.empty()) fallback = plain;
        if (plain.size() > 80) {
            fallback = plain;
            return cutWithDots(fallback, 80);
        }
        return plain;
    }
    if (!fallback.empty()) return cutWithDots(fallback, 80);
    return L"Untitled";
}

} // namespace md
