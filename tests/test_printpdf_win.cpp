// JopXP PDF export test. Runs under Wine.
//   test_printpdf.exe <output.pdf> [long]
#include "../src/platform/printpdf.h"
#include "../src/core/markdown.h"
#include "../src/core/util.h"
#include <windows.h>
#include <gdiplus.h>
#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_printpdf.exe <output.pdf> [long]\n"); return 2; }
    setlocale(LC_ALL, ".UTF-8");
    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &gsi, nullptr);
    std::wstring cls;
    if (LoadLibraryW(L"Riched20.dll")) cls = L"RichEdit20W";
    else { std::printf("no RichEdit library\n"); return 2; }

    std::wstring body = L"# PDF export test\n\n";
    body += L"This is a **bold** and *italic* paragraph with unicode: caf\u00e9, \u4e2d\u6587, \u65e5\u672c\u8a9e.\n\n";
    body += L"## A list\n\n- First item\n- Second item with `inline code`\n- Third item\n\n";
    body += L"```\nint main() {\n    return 0;\n}\n```\n\n";
    body += L"> A quote block for the PDF test.\n\n";
    int paragraphs = 0;
    if (argc >= 3) paragraphs = std::strcmp(argv[2], "huge") == 0 ? 420 : 70;
    if (paragraphs > 0) {
        for (int i = 0; i < paragraphs; ++i) {
            body += util::format(L"Paragraph %d: The quick brown fox jumps over the lazy dog. "
                                 L"JopXP exports notes to PDF as paged A4 pages so that layout, images and "
                                 L"unicode text look the same as in the preview.\n\n", i + 1);
        }
    }
    body += L"End of the note.\n";
    std::wstring rtf = md::renderRtf(body, 20);
    std::wstring err;
    std::wstring out = util::widen(argv[1]);
    bool ok = printpdf::rtfToPdf(cls, rtf, out, L"PDF export test caf\u00e9", err);
    Gdiplus::GdiplusShutdown(token);
    if (!ok) { std::printf("PDF failed: %ls\n", err.c_str()); return 1; }
    std::printf("PDF OK: %ls\n", out.c_str());
    return 0;
}
