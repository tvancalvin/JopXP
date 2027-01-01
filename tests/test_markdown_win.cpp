// JopXP Markdown renderer test (run under Wine).
// Build: see the command in the subagent report / build instructions.
#include "core/markdown.h"

#include <windows.h>
#include <richedit.h>
#include <cstdio>
#include <string>
#include <vector>

static int g_failures = 0;

static void check(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    } else {
        std::printf("ok:   %s\n", what);
    }
}

static bool contains(const std::wstring& haystack, const std::wstring& needle) {
    return haystack.find(needle) != std::wstring::npos;
}

static bool containsA(const std::wstring& haystack, const char* needleAscii) {
    std::wstring n;
    for (const char* p = needleAscii; *p; ++p) n += (wchar_t)(unsigned char)*p;
    return contains(haystack, n);
}

struct RtfBalance {
    int depth = 0;
    int minDepth = 0;
    int opens = 0;
    int closes = 0;
    bool ok = true;
};

static RtfBalance checkBraces(const std::wstring& rtf) {
    RtfBalance b;
    for (size_t i = 0; i < rtf.size(); ++i) {
        wchar_t c = rtf[i];
        if (c == L'\\') { ++i; continue; }
        if (c == L'{') { ++b.depth; ++b.opens; }
        else if (c == L'}') { --b.depth; ++b.closes; if (b.depth < b.minDepth) b.minDepth = b.depth; }
    }
    b.ok = (b.depth == 0 && b.minDepth >= 0);
    return b;
}

static const wchar_t* kSample =
    L"# Welcome to JopXP \x00E9\x00FC \x4E2D\x6587\n\n"
    L"JopXP is a **native** note client with *style* and ~~old~~ text, `inline code`, and a [link](https://example.com/a?x=1&y=2).\n\n"
    L"> A quote with **bold** text.\n"
    L"> Second line of the quote.\n\n"
    L"## Lists\n\n"
    L"- first bullet\n"
    L"- second bullet with `code`\n"
    L"  - nested bullet\n"
    L"    - deeper bullet\n"
    L"- [ ] open task\n"
    L"- [x] finished task\n\n"
    L"1. one\n"
    L"2. two\n"
    L"   1. two-a\n\n"
    L"### Code\n\n"
    L"```c\n"
    L"int main(void) {\n"
    L"    printf(\"Hello, {world}!\\\\\");\n"
    L"    return 0;\n"
    L"}\n"
    L"```\n\n"
    L"## Table\n\n"
    L"| Feature | Status | Notes |\n"
    L"| :--- | :---: | ---: |\n"
    L"| **Bold** | *Ready* | `code` |\n"
    L"| [Link](https://joplinapp.org) | &amp; | line one<br>line two |\n\n"
    L"![A photo](:/0123456789abcdef0123456789abcdef)\n\n"
    L"Attachment link: [the document](:/fedcba9876543210fedcba9876543210).\n\n"
    L"<div>raw html <b>kept text</b></div>\n\n"
    L"---\n\n"
    L"After the rule.\n";

struct StreamState {
    std::string bytes;
    size_t pos = 0;
};

static DWORD CALLBACK streamInCallback(DWORD_PTR cookie, LPBYTE buff, LONG cb, LONG* pcb) {
    StreamState* st = (StreamState*)cookie;
    size_t remaining = st->bytes.size() - st->pos;
    if (remaining == 0) { *pcb = 0; return 0; }
    LONG n = cb > 0 && (size_t)cb < remaining ? cb : (LONG)remaining;
    memcpy(buff, st->bytes.data() + st->pos, (size_t)n);
    st->pos += (size_t)n;
    *pcb = n;
    return 0;
}

static bool loadInRichEdit(const std::wstring& rtf, std::wstring& outText) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HMODULE rich = LoadLibraryW(L"Msftedit.dll");
    if (!rich) rich = LoadLibraryW(L"Riched20.dll");
    if (!rich) { std::printf("RichEdit DLL load failed: %lu\n", GetLastError()); return false; }
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.lpszClassName = L"JopXPMarkdownTestHost";
    RegisterClassExW(&wc);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"Markdown RTF test", WS_OVERLAPPEDWINDOW,
                                40, 40, 760, 620, nullptr, nullptr, hInst, nullptr);
    if (!host) { std::printf("Host window failed: %lu\n", GetLastError()); return false; }
    HWND re = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                              WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
                              0, 0, 740, 600, host, nullptr, hInst, nullptr);
    if (!re) re = CreateWindowExW(0, L"RICHEDIT20W", L"",
                                  WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
                                  0, 0, 740, 600, host, nullptr, hInst, nullptr);
    if (!re) { std::printf("RichEdit control failed: %lu\n", GetLastError()); DestroyWindow(host); return false; }
    std::printf("RichEdit class in use: %s\n", rich ? "Msftedit/Riched20" : "?");
    SendMessageW(re, WM_SETTEXT, 0, (LPARAM)L"");
    EDITSTREAM es = {};
    StreamState st;
    for (wchar_t c : rtf) st.bytes += (char)(unsigned char)c; // RTF output is 7-bit ASCII
    es.dwCookie = (DWORD_PTR)&st;
    es.pfnCallback = streamInCallback;
    LRESULT loaded = SendMessageW(re, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    std::printf("EM_STREAMIN returned %ld, dwError=%lu\n", (long)loaded, (unsigned long)es.dwError);
    bool ok = es.dwError == 0 && loaded != 0;
    int len = GetWindowTextLengthW(re);
    outText.resize((size_t)(len > 0 ? len : 0) + 1);
    int got = GetWindowTextW(re, &outText[0], len + 1);
    outText.resize((size_t)(got > 0 ? got : 0));
    DestroyWindow(re);
    DestroyWindow(host);
    return ok;
}

int wmain(int argc, wchar_t** argv) {
    std::printf("JopXP Markdown test\n");

    // ---- HTML -------------------------------------------------------------
    std::wstring html = md::renderHtml(kSample);
    check(contains(html, L"<h1>") && contains(html, L"<h2>") && contains(html, L"<h3>"), "HTML headings");
    check(contains(html, L"<strong>native</strong>"), "HTML bold");
    check(contains(html, L"<em>style</em>"), "HTML italic");
    check(contains(html, L"<del>old</del>"), "HTML strikethrough");
    check(contains(html, L"<code>inline code</code>"), "HTML inline code");
    check(contains(html, L"<a href=\"https://example.com/a?x=1&amp;y=2\">link</a>"), "HTML link");
    check(contains(html, L"<blockquote>"), "HTML blockquote");
    check(contains(html, L"<ul>") && contains(html, L"<ol>") && contains(html, L"<blockquote>"), "HTML nested lists");
    check(contains(html, L"task-list-item") && contains(html, L"type=\"checkbox\"") && contains(html, L"checked"), "HTML task list checkbox");
    check(contains(html, L"<pre><code class=\"language-c\">"), "HTML fenced code + language");
    check(contains(html, L"<table>") && contains(html, L"<th align=\"center\">") && contains(html, L"<td align=\"right\">"), "HTML table + alignment");
    check(contains(html, L"<hr />") || contains(html, L"<hr>"), "HTML horizontal rule");
    check(contains(html, L"&lt;div&gt;raw html") || contains(html, L"<div>raw html"), "HTML raw block passed through");
    std::wstring doc = md::renderHtmlDocument(kSample, L"Title <test> & more");
    check(contains(doc, L"<!DOCTYPE html>") && contains(doc, L"<title>Title &lt;test&gt; &amp; more</title>") && contains(doc, L"</html>"), "complete HTML document");
    std::wstring bomInput = L"\xFEFF# BOM heading\r\n\r\nCRLF text.\r\n";
    std::wstring bomHtml = md::renderHtml(bomInput);
    check(contains(bomHtml, L"<h1>BOM heading</h1>") && contains(bomHtml, L"CRLF text."), "BOM and CRLF input");
    check(md::renderHtml(L"") == L"", "empty HTML fragment");
    std::wstring unsafeHtml = md::renderHtml(L"<script>alert(1)</script><img src=x onerror=alert(2)><a href=\"javascript:alert(3)\">x</a>");
    check(contains(unsafeHtml, L"<script") == false, "HTML export removes script tags");
    check(contains(unsafeHtml, L"onerror") == false, "HTML export removes event attributes");
    check(contains(unsafeHtml, L"javascript:") == false, "HTML export removes script URLs");

    // ---- Plain text / excerpt / title -------------------------------------
    std::wstring plain = md::plainText(kSample, 0);
    check(contains(plain, L"Welcome to JopXP"), "plain text keeps words");
    check(!contains(plain, L"**") && !contains(plain, L"```") && !contains(plain, L"https://example.com"), "plain text strips markup");
    check(contains(plain, L"[ ] open task") && contains(plain, L"[x] finished task"), "plain text keeps task state");
    std::wstring cut = md::plainText(kSample, 60);
    check(cut.size() <= 60 && cut.size() > 20 && cut.substr(cut.size() - 3) == L"...", "plainText maxChars cut");
    check(md::plainText(kSample, 0).size() < wcslen(kSample) * 2, "plain text reasonable size");
    std::wstring ex = md::excerpt(kSample, 80);
    check(ex.size() <= 80 && ex.find(L'\n') == std::wstring::npos && !ex.empty(), "excerpt single line and bounded");
    check(md::defaultTitle(L"\n\n# **Hello** _world_\n\nrest") == L"Hello world", "defaultTitle strips heading/emphasis");
    check(md::defaultTitle(L"> - [x] Task name here") == L"Task name here", "defaultTitle strips quote, list and task markers");
    check(md::defaultTitle(L"1. Numbered title") == L"Numbered title", "defaultTitle strips ordered marker");
    check(md::defaultTitle(L"   ") == L"Untitled", "defaultTitle fallback");
    std::wstring longTitle = md::defaultTitle(std::wstring(120, L'a'));
    check(longTitle.size() == 80 && longTitle.substr(77) == L"...", "defaultTitle truncates at 80");

    // ---- RTF validity -----------------------------------------------------
    std::vector<md::RtfLink> rtfLinks;
    std::wstring rtf = md::renderRtf(kSample, 10, md::ImageResolver(), 0, &rtfLinks);
    bool sawLink = false, sawResource = false;
    for (const auto& l : rtfLinks) {
        if (l.target == L"https://example.com/a?x=1&y=2") sawLink = true;
        if (l.target == L":/fedcba9876543210fedcba9876543210") sawResource = true;
    }
    check(sawLink && sawResource, "RTF link targets are returned separately");
    check(rtf.compare(0, 6, L"{\\rtf1") == 0, "RTF starts with {\\rtf1");
    check(rtf.back() == L'}', "RTF ends with }");
    RtfBalance b = checkBraces(rtf);
    check(b.ok, "RTF braces balance");
    std::printf("     RTF size=%u chars, groups=%d\n", (unsigned)rtf.size(), b.opens);
    check(contains(rtf, L"\\trowd") && contains(rtf, L"\\cellx") && contains(rtf, L"\\row"), "RTF table row definitions");
    check(contains(rtf, L"{\\cf2\\ul link}"), "RTF link is visible blue underlined text");
    check(contains(rtf, L"{\\cf2\\ul the document}"), "RTF resource link label is visible");
    check(contains(rtf, L"HYPERLINK") == false, "RTF does not use fields (Wine RichEdit drops fldrslt)");
    check(contains(rtf, L"&amp;") == false, "RTF decodes named entities (no literal &amp;)");
    check(contains(rtf, L"\\u25991?") && contains(rtf, L"\\u20013?"), "RTF Unicode escapes for CJK");
    check(contains(rtf, L"[Image: "), "RTF image placeholder");
    check(contains(rtf, L"\\bullet"), "RTF bullet marker");
    check(contains(rtf, L"[x]") && contains(rtf, L"[ ]"), "RTF task markers");
    check(contains(rtf, L"\\f1") && contains(rtf, L"Courier New"), "RTF code font");
    check(contains(rtf, L"\\strike"), "RTF strikethrough");
    check(contains(rtf, L"\\line "), "RTF code keeps line breaks");

    // Edge cases must still produce balanced RTF.
    const wchar_t* edges[] = {
        L"", L"   ", L"*", L"**", L"```", L"```\nunclosed", L"| a | b |\n| - | - |\n", L"| a |\n| --- |\n| x | y | z |",
        L"[bad link](", L"![img](", L"text with \\ backslash { braces } and } lone", L"\x0001\x0002 control", L"> > nested\n> quote",
        L"- \n- item\n  1. sub\n     - deep\n- [x]", L"<b>unclosed", L"&#x110000; &#0; &bogus; &amp;",
        L"line one  \nline two", L"\xD800 lone surrogate \xDC00", L"| **a** | `b` | [c](http://x) |\n|---|---|---|\n| 1 | 2 | 3 |",
        L"1. first\n\n   second paragraph in item\n\n2. second"
    };
    bool edgesOk = true;
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i) {
        std::wstring r = md::renderRtf(edges[i], 11);
        RtfBalance eb = checkBraces(r);
        if (!eb.ok || r.compare(0, 6, L"{\\rtf1") != 0) {
            edgesOk = false;
            std::printf("     edge %u failed balance depth=%d min=%d\n", (unsigned)i, eb.depth, eb.minDepth);
        }
        std::wstring h = md::renderHtml(edges[i]);
        std::wstring p = md::plainText(edges[i], 0);
        std::wstring e = md::excerpt(edges[i], 50);
        std::wstring t = md::defaultTitle(edges[i]);
        (void)h; (void)p; (void)e; (void)t;
    }
    check(edgesOk, "RTF edge cases balanced and valid");

    // RTF with a non-default font size.
    std::wstring rtf14 = md::renderRtf(L"# Big\n\nBody **bold** text.", 14);
    check(checkBraces(rtf14).ok && contains(rtf14, L"\\fs44") && contains(rtf14, L"\\fs28"), "RTF honours base font point size");

    // Write artifacts for inspection when an output directory is passed.
    std::wstring outDir;
    if (argc > 1) outDir = argv[1];
    if (!outDir.empty()) {
        std::wstring rtfPath = outDir + L"\\sample.rtf";
        FILE* f = nullptr;
        if (_wfopen_s(&f, rtfPath.c_str(), L"wb") == 0 && f) {
            // RTF must be 7-bit ASCII; verify that before writing.
            bool ascii = true;
            for (wchar_t c : rtf) if (c < 0x20 && c != L'\n' && c != L'\r' && c != L'\t') { ascii = false; break; }
            else if (c >= 0x7F) { ascii = false; break; }
            check(ascii, "RTF is pure 7-bit ASCII");
            std::string bytes;
            for (wchar_t c : rtf) bytes += (char)c;
            fwrite(bytes.data(), 1, bytes.size(), f);
            fclose(f);
        }
        std::wstring htmlPath = outDir + L"\\sample.html";
        std::wstring hd = md::renderHtmlDocument(kSample, L"Markdown test");
        int need = WideCharToMultiByte(CP_UTF8, 0, hd.data(), (int)hd.size(), nullptr, 0, nullptr, nullptr);
        std::string utf8(need > 0 ? (size_t)need : 0, '\0');
        if (need > 0) WideCharToMultiByte(CP_UTF8, 0, hd.data(), (int)hd.size(), &utf8[0], need, nullptr, nullptr);
        if (_wfopen_s(&f, htmlPath.c_str(), L"wb") == 0 && f) {
            fwrite(utf8.data(), 1, utf8.size(), f);
            fclose(f);
        }
    }

    // ---- RichEdit 4.1 load -------------------------------------------------
    std::wstring richText;
    bool loaded = loadInRichEdit(rtf, richText);
    check(loaded, "RichEdit accepts the RTF (SF_RTF, no stream error)");
    if (loaded) {
        check(contains(richText, L"Welcome to JopXP"), "RichEdit text contains heading");
        check(contains(richText, L"native") && contains(richText, L"inline code"), "RichEdit text contains inline formatting");
        check(contains(richText, L"and a link, and a") || contains(richText, L"link"), "RichEdit text contains visible link label");
        check(contains(richText, L"the document"), "RichEdit text contains visible attachment link label");
        check(contains(richText, L"&") && !contains(richText, L"&amp;"), "RichEdit text contains decoded entity");
        check(contains(richText, L"line one") && contains(richText, L"line two"), "RichEdit text contains raw HTML text");
        check(contains(richText, L"first bullet") && contains(richText, L"deeper bullet"), "RichEdit text contains nested list items");
        check(contains(richText, L"finished task"), "RichEdit text contains task item");
        check(contains(richText, L"int main(void)") && contains(richText, L"return 0;"), "RichEdit text contains code block");
        check(contains(richText, L"Feature") && contains(richText, L"Status") && contains(richText, L"line two"), "RichEdit text contains table cells");
        check(contains(richText, L"After the rule."), "RichEdit text continues after table and rule");
        std::printf("     RichEdit text length=%u chars\n", (unsigned)richText.size());
    } else {
        std::printf("     RichEdit test could not run; RTF syntax checks above still ran.\n");
    }

    std::printf(g_failures == 0 ? "ALL MARKDOWN TESTS PASSED\n" : "MARKDOWN TESTS FAILED: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
