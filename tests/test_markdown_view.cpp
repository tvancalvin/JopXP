// Visual harness: show an RTF file in a Wine RichEdit 4.1 window for inspection.
// Usage: wine build/test_markdown_view.exe 'Z:\tmp\mdtest\sample.rtf'
#include <windows.h>
#include <richedit.h>
#include <cstdio>
#include <string>

struct FileStreamState {
    std::string bytes;
    size_t pos = 0;
};

static DWORD CALLBACK streamIn(DWORD_PTR cookie, LPBYTE buff, LONG cb, LONG* pcb) {
    FileStreamState* st = (FileStreamState*)cookie;
    size_t remaining = st->bytes.size() - st->pos;
    if (remaining == 0) { *pcb = 0; return 0; }
    LONG n = cb > 0 && (size_t)cb < remaining ? cb : (LONG)remaining;
    memcpy(buff, st->bytes.data() + st->pos, (size_t)n);
    st->pos += (size_t)n;
    *pcb = n;
    return 0;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    std::string bytes;
    FILE* f = nullptr;
    if (_wfopen_s(&f, argv[1], L"rb") != 0 || !f) return 3;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    bytes.resize((size_t)(n > 0 ? n : 0));
    if (n > 0) fread(&bytes[0], 1, (size_t)n, f);
    fclose(f);

    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!LoadLibraryW(L"Msftedit.dll")) LoadLibraryW(L"Riched20.dll");
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = L"JopXPMarkdownView";
    RegisterClassExW(&wc);
    int W = 820, H = 1000;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"JopXP Markdown preview test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                60, 30, W, H, nullptr, nullptr, hi, nullptr);
    HWND re = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
                              0, 0, W, H, hwnd, nullptr, hi, nullptr);
    RECT rc; GetClientRect(hwnd, &rc);
    MoveWindow(re, 0, 0, rc.right, rc.bottom, TRUE);
    SendMessageW(re, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
    FileStreamState st; st.bytes = bytes;
    EDITSTREAM es = {}; es.dwCookie = (DWORD_PTR)&st; es.pfnCallback = streamIn;
    SendMessageW(re, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    // Give the window a moment to settle and stay on screen.
    SetTimer(hwnd, 1, 15000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (msg.message == WM_TIMER) break; TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
