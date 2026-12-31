// Probe how Wine's Msftedit renders RTF HYPERLINK field variants.
#include <windows.h>
#include <richedit.h>
#include <cstdio>
#include <string>

struct St { std::string b; size_t p = 0; };
static DWORD CALLBACK cb(DWORD_PTR c, LPBYTE buf, LONG n, LONG* out) {
    St* s = (St*)c;
    size_t rem = s->b.size() - s->p;
    if (!rem) { *out = 0; return 0; }
    LONG k = n > 0 && (size_t)n < rem ? n : (LONG)rem;
    memcpy(buf, s->b.data() + s->p, (size_t)k); s->p += (size_t)k; *out = k; return 0;
}
static void test(const char* name, const std::string& field) {
    HINSTANCE hi = GetModuleHandleW(nullptr);
    HWND host = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 500, 200, nullptr, nullptr, hi, nullptr);
    HWND re = NULL;
    if (GetModuleHandleW(L"Riched20.dll") && !GetModuleHandleW(L"Msftedit.dll")) re = CreateWindowExW(0, L"RICHEDIT20W", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY, 0, 0, 500, 200, host, nullptr, hi, nullptr);
    if (!re) re = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY, 0, 0, 500, 200, host, nullptr, hi, nullptr);
    std::string rtf = "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0 Tahoma;}}\\pard Before " + field + " after.\\par}";
    St s; s.b = rtf;
    EDITSTREAM es = {}; es.dwCookie = (DWORD_PTR)&s; es.pfnCallback = cb;
    LRESULT r = SendMessageA(re, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    char text[1000] = {};
    GetWindowTextA(re, text, 999);
    std::printf("%-28s ret=%ld err=%lu text=[%s]\n", name, (long)r, (unsigned long)es.dwError, text);
    DestroyWindow(re); DestroyWindow(host);
}
int main(int argc, char** argv) {
    if (argc > 1) { LoadLibraryW(L"Riched20.dll"); }
    else LoadLibraryW(L"Msftedit.dll");
    test("A nested group", "{\\field{\\*\\fldinst{HYPERLINK \"https://example.com\"}}{\\fldrslt{\\cf2\\ul link text}}}");
    test("B plain fldrslt", "{\\field{\\*\\fldinst{HYPERLINK \"https://example.com\"}}{\\fldrslt link text}}");
    test("C no instr braces", "{\\field{\\fldinst HYPERLINK \"https://example.com\"}{\\fldrslt link text}}");
    test("D standard", "{\\field{\\*\\fldinst HYPERLINK \"https://example.com\"}{\\fldrslt{\\ul\\cf2 link text}}}");
    test("E fldinst group no star", "{\\field{\\fldinst{HYPERLINK \"https://example.com\"}}{\\fldrslt{\\ul link text}}}");
    test("F no field blue ul", "{\\cf2\\ul link text}");
    test("G HYPERLINK one group", "{\\field{\\*\\fldinst{HYPERLINK \"https://example.com\"}}{\\fldrslt{link text}}}");
    test("H url arg no quotes", "{\\field{\\*\\fldinst{HYPERLINK https://example.com}}{\\fldrslt link text}}");
    return 0;
}
