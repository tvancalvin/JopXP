// JopXP UI automation helper for Wine testing (32-bit Win32).
// Sends window messages to the running JopXP window; coordinates are client
// coordinates of the main window.
#include <windows.h>
#include <windowsx.h>
#include <richedit.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)std::max(n, 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring getText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)(n > 0 ? n : 0) + 1, L'\0');
    int got = GetWindowTextW(h, &s[0], n + 1);
    s.resize((size_t)std::max(got, 0));
    return s;
}

static std::wstring className(HWND h) {
    wchar_t buf[256] = {};
    GetClassNameW(h, buf, 255);
    return buf;
}

struct EnumCtx { std::vector<HWND> wins; };

static BOOL CALLBACK enumTop(HWND h, LPARAM lp) {
    if (!IsWindowVisible(h)) return TRUE;
    if (className(h) == L"JopXPMain") {
        ((EnumCtx*)lp)->wins.push_back(h);
    }
    return TRUE;
}

static HWND findMain() {
    EnumCtx ctx;
    EnumWindows(enumTop, (LPARAM)&ctx);
    if (ctx.wins.empty()) return nullptr;
    return ctx.wins[0];
}

struct ChildCtx { HWND h; std::vector<HWND> wins; };
static BOOL CALLBACK enumChild(HWND h, LPARAM lp) {
    ((ChildCtx*)lp)->wins.push_back(h);
    return TRUE;
}

struct DialogCtx { const std::wstring* sub; std::vector<HWND> wins; };

static BOOL CALLBACK enumDialogCb(HWND h, LPARAM lp) {
    DialogCtx* c = (DialogCtx*)lp;
    if (!IsWindowVisible(h)) return TRUE;
    std::wstring cls = className(h);
    if (cls == L"JopXPMain") return TRUE;
    std::wstring t = getText(h);
    if (t.find(*c->sub) != std::wstring::npos) c->wins.push_back(h);
    return TRUE;
}

static HWND findDialog(const std::wstring& titleSub) {
    DialogCtx ctx = { &titleSub, {} };
    EnumWindows(enumDialogCb, (LPARAM)&ctx);
    return ctx.wins.empty() ? nullptr : ctx.wins[0];
}

static BOOL CALLBACK listTopCb(HWND h, LPARAM) {
    if (!IsWindowVisible(h)) return TRUE;
    std::wstring cls = className(h);
    std::wstring t = getText(h);
    if (cls != L"JopXPMain" && !t.empty()) printf("  top %p class=%ls title=%ls\n", (void*)h, cls.c_str(), t.c_str());
    return TRUE;
}

static void getFocusInfo(DWORD pid, HWND* focus, HWND* top) {
    (void)pid;
    *focus = nullptr; *top = nullptr;
    HWND main = findMain();
    if (!main) return;
    DWORD appTid = GetWindowThreadProcessId(main, nullptr);
    DWORD myTid = GetCurrentThreadId();
    AttachThreadInput(myTid, appTid, TRUE);
    *focus = GetFocus();
    *top = GetActiveWindow();
    AttachThreadInput(myTid, appTid, FALSE);
    if (!*focus) {
        GUITHREADINFO gi = { sizeof(gi) };
        if (GetGUIThreadInfo(appTid, &gi)) {
            if (gi.hwndFocus) *focus = gi.hwndFocus;
            if (gi.hwndActive) *top = gi.hwndActive;
        }
    }
}

static void focusWindow(HWND main, HWND target) {
    DWORD appTid = GetWindowThreadProcessId(main, nullptr);
    DWORD myTid = GetCurrentThreadId();
    ShowWindow(main, SW_RESTORE);
    SetForegroundWindow(main);
    AttachThreadInput(myTid, appTid, TRUE);
    SetFocus(target);
    AttachThreadInput(myTid, appTid, FALSE);
    (void)appTid;
}

static HWND findEditor(HWND main) {
    return main ? GetDlgItem(main, 201) : nullptr;
}

static HWND findChildByClass(HWND main, const wchar_t* cls) {
    if (!main) return nullptr;
    ChildCtx ctx; ctx.h = main;
    EnumChildWindows(main, enumChild, (LPARAM)&ctx);
    for (HWND c : ctx.wins) if (className(c) == cls) return c;
    return nullptr;
}

static std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static bool readFileUtf8(const wchar_t* path, std::wstring& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return false; }
    std::string bytes((size_t)n, '\0');
    if (n > 0 && fread(&bytes[0], 1, (size_t)n, f) != (size_t)n) { fclose(f); return false; }
    fclose(f);
    out = fromUtf8(bytes);
    return true;
}

static bool writeFileUtf8(const wchar_t* path, const std::wstring& w) {
    std::string s = narrow(w);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    fclose(f);
    return ok;
}

static std::wstring editorDocText(HWND h) {
    int total = (int)SendMessageW(h, WM_GETTEXTLENGTH, 0, 0);
    if (total <= 0) return L"";
    std::wstring s((size_t)total + 1, L'\0');
    int got = (int)SendMessageW(h, WM_GETTEXT, (WPARAM)(total + 1), (LPARAM)&s[0]);
    s.resize((size_t)std::max(got, 0));
    return s;
}

static void focusEditor(HWND main) {
    HWND ed = findEditor(main);
    if (!ed) return;
    focusWindow(main, ed);
}

static void sendUnicodeText(const std::wstring& text) {
    for (wchar_t c : text) {
        if (c == L'\n') {
            INPUT in[2] = {};
            in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_RETURN;
            in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_RETURN; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
        } else {
            INPUT in[2] = {};
            in[0].type = INPUT_KEYBOARD; in[0].ki.wScan = (WORD)c; in[0].ki.dwFlags = KEYEVENTF_UNICODE;
            in[1].type = INPUT_KEYBOARD; in[1].ki.wScan = (WORD)c; in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
        }
        Sleep(8);
    }
}

static bool clipboardUnicodeText(HWND owner, std::wstring& out) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (OpenClipboard(owner)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                SIZE_T bytes = GlobalSize(h);
                const wchar_t* p = (const wchar_t*)GlobalLock(h);
                if (p) {
                    // Stop at the clipboard string terminator; the allocation
                    // can be larger and contain trailing padding bytes.
                    size_t chars = bytes / sizeof(wchar_t);
                    size_t len = 0;
                    while (len < chars && p[len] != 0) ++len;
                    out.assign(p, len);
                    GlobalUnlock(h);
                    CloseClipboard();
                    return true;
                }
            }
            CloseClipboard();
        }
        Sleep(25);
    }
    return false;
}

static bool setClipboardText(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    void* p = GlobalLock(mem);
    if (!p) { GlobalFree(mem); CloseClipboard(); return false; }
    memcpy(p, text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!SetClipboardData(CF_UNICODETEXT, mem)) { GlobalFree(mem); CloseClipboard(); return false; }
    CloseClipboard();
    return true;
}

static void sendClick(HWND main, int x, int y, bool right, bool dbl) {
    POINT sp = { x, y };
    ClientToScreen(main, &sp);
    POINT cp = sp;
    HWND child = WindowFromPoint(cp);
    HWND target = child ? child : main;
    HWND root = GetAncestor(target, GA_ROOT);
    if (root != main) target = main;
    POINT p = sp;
    ScreenToClient(target, &p);
    focusWindow(main, target);
    LPARAM lp = MAKELPARAM(p.x, p.y);
    UINT down = right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN;
    UINT up = right ? WM_RBUTTONUP : WM_LBUTTONUP;
    WPARAM mk = right ? MK_RBUTTON : MK_LBUTTON;
    SendMessageW(target, WM_MOUSEMOVE, 0, lp);
    int count = dbl ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        SendMessageW(target, down, mk, lp);
        SendMessageW(target, up, 0, lp);
        Sleep(40);
    }
    printf("click target=%p class=%ls x=%ld y=%ld\n", (void*)target, className(target).c_str(), p.x, p.y);
}

static int vkFrom(const std::wstring& s) {
    if (s.size() == 1) {
        wchar_t c = s[0];
        if (c >= L'a' && c <= L'z') return c - L'a' + 'A';
        if (c >= L'A' && c <= L'Z') return c;
        if (c >= L'0' && c <= L'9') return c;
    }
    if (s == L"enter" || s == L"return") return VK_RETURN;
    if (s == L"esc" || s == L"escape") return VK_ESCAPE;
    if (s == L"tab") return VK_TAB;
    if (s == L"space") return VK_SPACE;
    if (s == L"back") return VK_BACK;
    if (s == L"del") return VK_DELETE;
    if (s == L"up") return VK_UP;
    if (s == L"down") return VK_DOWN;
    if (s == L"left") return VK_LEFT;
    if (s == L"right") return VK_RIGHT;
    if (s == L"home") return VK_HOME;
    if (s == L"end") return VK_END;
    if (s == L"f2") return VK_F2;
    if (s.size() > 1 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) return (int)wcstol(s.c_str() + 2, nullptr, 16);
    return 0;
}

static BOOL CALLBACK enumAllTop(HWND h, LPARAM) {
    if (!IsWindowVisible(h)) return TRUE;
    std::wstring cls = className(h);
    std::wstring t = getText(h);
    if (cls == L"JopXPMain" || cls == L"IME" || cls == L"MSCTFIME UI") return TRUE;
    printf("  win %p class=%ls title=\"%ls\"\n", (void*)h, cls.c_str(), t.c_str());
    return TRUE;
}

static HWND parseHwnd(const wchar_t* s) {
    return (HWND)(uintptr_t)wcstoul(s, nullptr, 16);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { printf("usage: uiauto <command> ...\n"); return 2; }
    std::wstring cmd = argv[1];
    if (cmd == L"wins") { EnumWindows(enumAllTop, 0); return 0; }
    if (cmd == L"wctl" && argc >= 3) {
        HWND dlg = parseHwnd(argv[2]);
        printf("window %p class=%ls title=\"%ls\"\n", (void*)dlg, className(dlg).c_str(), getText(dlg).c_str());
        ChildCtx ctx; ctx.h = dlg;
        EnumChildWindows(dlg, enumChild, (LPARAM)&ctx);
        for (HWND c : ctx.wins) {
            RECT rc; GetWindowRect(c, &rc);
            printf("  child %p id=%d class=%ls text=\"%ls\" rect=%ld,%ld,%ld,%ld\n", (void*)c, GetDlgCtrlID(c), className(c).c_str(), getText(c).c_str(), rc.left, rc.top, rc.right, rc.bottom);
        }
        return 0;
    }
    if (cmd == L"wset" && argc >= 5) {
        HWND dlg = parseHwnd(argv[2]);
        HWND c = GetDlgItem(dlg, _wtoi(argv[3]));
        if (!c) { printf("control not found\n"); return 1; }
        SendMessageW(c, WM_SETTEXT, 0, (LPARAM)argv[4]);
        printf("wset ok\n");
        return 0;
    }
    if (cmd == L"wcombosel" && argc >= 5) {
        HWND dlg = parseHwnd(argv[2]);
        HWND c = GetDlgItem(dlg, _wtoi(argv[3]));
        if (!c) { printf("control not found\n"); return 1; }
        int idx = _wtoi(argv[4]);
        SendMessageW(c, CB_SETCURSEL, idx, 0);
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(c), CBN_SELCHANGE), (LPARAM)c);
        printf("wcombosel ok\n");
        return 0;
    }
    if (cmd == L"wcomboget" && argc >= 4) {
        HWND dlg = parseHwnd(argv[2]);
        HWND c = GetDlgItem(dlg, _wtoi(argv[3]));
        if (!c) { printf("control not found\n"); return 1; }
        int count = (int)SendMessageW(c, CB_GETCOUNT, 0, 0);
        int sel = (int)SendMessageW(c, CB_GETCURSEL, 0, 0);
        printf("count=%d sel=%d\n", count, sel);
        return 0;
    }
    if (cmd == L"wmsg" && argc >= 4) {
        HWND dlg = parseHwnd(argv[2]);
        int id = _wtoi(argv[3]);
        HWND c = id == 0 ? dlg : GetDlgItem(dlg, id);
        if (!c) { printf("control not found\n"); return 1; }
        PostMessageW(c, BM_CLICK, 0, 0);
        printf("wmsg ok\n");
        return 0;
    }
    if (cmd == L"wclick" && argc >= 5) {
        POINT sp = { _wtoi(argv[3]), _wtoi(argv[4]) };
        HWND target = WindowFromPoint(sp);
        if (!target) { printf("no window at point\n"); return 1; }
        POINT p = sp;
        ScreenToClient(target, &p);
        LPARAM lp = MAKELPARAM(p.x, p.y);
        SendMessageW(target, WM_MOUSEMOVE, 0, lp);
        SendMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, lp);
        SendMessageW(target, WM_LBUTTONUP, 0, lp);
        printf("wclick target=%p class=%ls\n", (void*)target, className(target).c_str());
        return 0;
    }
    HWND main = findMain();
    if (cmd == L"list") {
        EnumCtx ctx;
        EnumWindows(enumTop, (LPARAM)&ctx);
        printf("main windows: %zu\n", ctx.wins.size());
        for (HWND w : ctx.wins) printf("  %p title=%ls geom=%ldx%ld\n", (void*)w, getText(w).c_str(), 0L, 0L);
        EnumWindows(listTopCb, 0);
        return 0;
    }
    if (!main) { printf("JopXP main window not found\n"); return 1; }
    if (cmd == L"title") {
        printf("%ls\n", getText(main).c_str());
        return 0;
    }
    if (cmd == L"cmd") {
        int id = _wtoi(argv[2]);
        PostMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(id, 0), 0);
        printf("posted WM_COMMAND %d\n", id);
        return 0;
    }
    if (cmd == L"cmdsync") {
        int id = argc > 2 ? _wtoi(argv[2]) : 0;
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(id, 0), 0);
        printf("sent WM_COMMAND %d\n", id);
        return 0;
    }
    if (cmd == L"cmdtimed" || cmd == L"cmdpaint") {
        int id = argc > 2 ? _wtoi(argv[2]) : 0;
        bool withPaint = cmd == L"cmdpaint";
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(id, 0), 0);
        if (withPaint) RedrawWindow(main, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("cmd %d %s_ms=%.3f\n", id, withPaint ? "paint" : "action", ms);
        return 0;
    }
    if (cmd == L"cmdpaintreal" && argc >= 3) {
        int id = _wtoi(argv[2]);
        LARGE_INTEGER f = {}, a = {}, b = {}, c = {}, d = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(id, 0), 0);
        QueryPerformanceCounter(&b);
        // Flush only windows that the command actually invalidated.
        UpdateWindow(main);
        QueryPerformanceCounter(&c);
        ChildCtx ctx; ctx.h = main;
        EnumChildWindows(main, enumChild, (LPARAM)&ctx);
        for (HWND win : ctx.wins) UpdateWindow(win);
        QueryPerformanceCounter(&d);
        auto ms = [&](LARGE_INTEGER& x, LARGE_INTEGER& y) {
            return f.QuadPart ? (double)(y.QuadPart - x.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        };
        printf("cmd %d action_ms=%.3f main_ms=%.3f children_ms=%.3f paint_ms=%.3f total_ms=%.3f\n",
               id, ms(a, b), ms(b, c), ms(c, d), ms(b, d), ms(a, d));
        return 0;
    }
    if (cmd == L"paintpart" && argc >= 3) {
        std::wstring part = argv[2];
        HWND target = nullptr;
        if (part == L"main") target = main;
        else if (part == L"editor") target = findEditor(main);
        else if (part == L"sidebar") target = findChildByClass(main, L"JopXPSidebar");
        else if (part == L"line") target = findChildByClass(main, L"JopXPLineNumbers");
        else if (part == L"list") target = GetDlgItem(main, 204);
        if (!target) { printf("part not found\n"); return 1; }
        InvalidateRect(target, nullptr, FALSE);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        UpdateWindow(target);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("part %ls paint_ms=%.3f\n", part.c_str(), ms);
        return 0;
    }
    if (cmd == L"menustate") {
        // The app logs its own menu state, because Wine menu handles are not
        // readable from another process.
        COPYDATASTRUCT cds = {};
        cds.dwData = 0x4A58504D;
        SendMessageW(main, WM_COPYDATA, 0, (LPARAM)&cds);
        printf("menustate logged\n");
        return 0;
    }
    if (cmd == L"pixelhash" && argc >= 3) {
        std::wstring part = argv[2];
        HWND target = nullptr;
        if (part == L"main") target = main;
        else if (part == L"editor") target = findEditor(main);
        else if (part == L"preview") target = GetDlgItem(main, 999);
        else if (part == L"sidebar") target = findChildByClass(main, L"JopXPSidebar");
        else if (part == L"line") target = findChildByClass(main, L"JopXPLineNumbers");
        else if (part == L"list") target = GetDlgItem(main, 204);
        if (!target) { printf("part not found\n"); return 1; }
        UpdateWindow(target);
        RECT rc; GetClientRect(target, &rc);
        int x = argc >= 7 ? _wtoi(argv[3]) : 0;
        int y = argc >= 7 ? _wtoi(argv[4]) : 0;
        int w = argc >= 7 ? _wtoi(argv[5]) : rc.right;
        int h = argc >= 7 ? _wtoi(argv[6]) : rc.bottom;
        if (w <= 0 || h <= 0) { printf("empty rect\n"); return 1; }
        HDC src = GetDC(target);
        HDC mem = CreateCompatibleDC(src);
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(src, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) { printf("dib failed\n"); DeleteDC(mem); ReleaseDC(target, src); return 1; }
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, w, h, src, x, y, SRCCOPY);
        unsigned long long hash = 1469598103934665603ULL;
        const unsigned char* p = (const unsigned char*)bits;
        for (int i = 0; i < w * h * 4; ++i) { hash ^= p[i]; hash *= 1099511628211ULL; }
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(target, src);
        printf("pixelhash %ls hash=%016llx\n", part.c_str(), hash);
        return 0;
    }
    if (cmd == L"ping") {
        UINT timeout = argc > 2 ? (UINT)_wtoi(argv[2]) : 1000;
        DWORD_PTR res = 0;
        SetLastError(0);
        LRESULT r = SendMessageTimeoutW(main, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, timeout, &res);
        printf("ping ok=%d err=%lu\n", r != 0 ? 1 : 0, (unsigned long)GetLastError());
        return 0;
    }
    if (cmd == L"editor") {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        printf("%p\n", (void*)ed);
        return 0;
    }
    if (cmd == L"gutter") {
        HWND g = findChildByClass(main, L"JopXPLineNumbers");
        if (!g) { printf("gutter missing\n"); return 1; }
        HWND ed = findEditor(main);
        RECT gr = {}, er = {};
        GetWindowRect(g, &gr); MapWindowPoints(nullptr, main, (LPPOINT)&gr, 2);
        if (ed) { GetWindowRect(ed, &er); MapWindowPoints(nullptr, main, (LPPOINT)&er, 2); }
        long lines = ed ? (long)SendMessageW(ed, EM_GETLINECOUNT, 0, 0) : 0;
        long first = ed ? (long)SendMessageW(ed, EM_GETFIRSTVISIBLELINE, 0, 0) : 0;
        printf("gutter=%p visible=%d x=%ld y=%ld w=%ld h=%ld editor_x=%ld editor_y=%ld editor_w=%ld editor_h=%ld lines=%ld first=%ld\n",
               (void*)g, IsWindowVisible(g) ? 1 : 0, gr.left, gr.top, gr.right - gr.left, gr.bottom - gr.top,
               er.left, er.top, er.right - er.left, er.bottom - er.top, lines, first);
        return 0;
    }
    if (cmd == L"focuseditor") {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        focusEditor(main);
        printf("focused editor %p\n", (void*)ed);
        return 0;
    }
    if (cmd == L"editortext" || cmd == L"previewtext") {
        HWND ed = cmd == L"editortext" ? findEditor(main) : GetDlgItem(main, 999);
        if (!ed) { printf("text control not found\n"); return 1; }
        std::wstring text;
        int total = (int)SendMessageW(ed, WM_GETTEXTLENGTH, 0, 0);
        if (total > 30000) {
            // WM_GETTEXT on a large cross-process RichEdit can stall under Wine.
            SendMessageW(ed, EM_SETSEL, 0, -1);
            SendMessageW(ed, WM_COPY, 0, 0);
            if (!clipboardUnicodeText(main, text)) { printf("text copy failed\n"); return 1; }
            SendMessageW(ed, EM_SETSEL, 0, 0);
        } else {
            text = editorDocText(ed);
        }
        if (argc > 2) {
            if (!writeFileUtf8(argv[2], text)) { printf("write failed\n"); return 1; }
            printf("wrote %zu chars\n", text.size());
        } else {
            std::string s = narrow(text);
            fwrite(s.data(), 1, s.size(), stdout);
            printf("\n");
        }
        return 0;
    }
    if (cmd == L"seteditorfile" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        std::wstring text;
        if (!readFileUtf8(argv[2], text)) { printf("read failed\n"); return 1; }
        SendMessageW(ed, WM_SETTEXT, 0, (LPARAM)text.c_str());
        SendMessageW(main, WM_COMMAND, MAKEWPARAM(201, EN_CHANGE), (LPARAM)ed);
        printf("set editor %zu chars\n", text.size());
        return 0;
    }
    if (cmd == L"seteditor" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        SendMessageW(ed, WM_SETTEXT, 0, (LPARAM)argv[2]);
        SendMessageW(main, WM_COMMAND, MAKEWPARAM(201, EN_CHANGE), (LPARAM)ed);
        printf("set editor %zu chars\n", wcslen(argv[2]));
        return 0;
    }
    if (cmd == L"sel" && argc >= 4) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        int a = _wtoi(argv[2]), b = _wtoi(argv[3]);
        SendMessageW(ed, EM_SETSEL, (WPARAM)a, (LPARAM)b);
        printf("sel %d..%d\n", a, b);
        return 0;
    }
    if (cmd == L"selall") {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        SendMessageW(ed, EM_SETSEL, 0, -1);
        printf("selected all\n");
        return 0;
    }
    if (cmd == L"replace" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        if (!setClipboardText(main, argv[2])) { printf("clipboard failed\n"); return 1; }
        SendMessageW(ed, WM_PASTE, 0, 0);
        printf("pasted %zu chars\n", wcslen(argv[2]));
        return 0;
    }
    if (cmd == L"typefocus" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        focusEditor(main);
        Sleep(60);
        std::wstring text = argv[2];
        sendUnicodeText(text);
        printf("typed %zu chars with SendInput\n", text.size());
        return 0;
    }
    if (cmd == L"setclip" && argc >= 3) {
        if (!setClipboardText(main, argv[2])) { printf("clipboard failed\n"); return 1; }
        printf("clipboard set\n");
        return 0;
    }
    if (cmd == L"rtfclip" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        SendMessageW(ed, EM_SETSEL, 0, -1);
        SendMessageW(ed, WM_COPY, 0, 0);
        if (!OpenClipboard(main)) { printf("clipboard open failed\n"); return 1; }
        UINT fmt = RegisterClipboardFormatW(L"Rich Text Format");
        HANDLE h = fmt ? GetClipboardData(fmt) : nullptr;
        if (!h) { CloseClipboard(); printf("no RTF clipboard data\n"); return 1; }
        SIZE_T n = GlobalSize(h);
        void* p = GlobalLock(h);
        bool ok = p != nullptr;
        FILE* f = nullptr;
        if (ok && _wfopen_s(&f, argv[2], L"wb") == 0 && f) {
            ok = fwrite(p, 1, n, f) == n;
            fclose(f);
        } else ok = false;
        if (p) GlobalUnlock(h);
        CloseClipboard();
        SendMessageW(ed, EM_SETSEL, 0, 0);
        if (!ok) { printf("write failed\n"); return 1; }
        printf("rtf bytes=%zu\n", (size_t)n);
        return 0;
    }
    if (cmd == L"rtfrange" && argc >= 5) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        int start = _wtoi(argv[2]), len = _wtoi(argv[3]);
        SendMessageW(ed, EM_SETSEL, (WPARAM)start, (LPARAM)(start + len));
        SendMessageW(ed, WM_COPY, 0, 0);
        if (!OpenClipboard(main)) { printf("clipboard open failed\n"); return 1; }
        UINT fmt = RegisterClipboardFormatW(L"Rich Text Format");
        HANDLE h = fmt ? GetClipboardData(fmt) : nullptr;
        if (!h) { CloseClipboard(); printf("no RTF clipboard data\n"); return 1; }
        SIZE_T n = GlobalSize(h);
        void* p = GlobalLock(h);
        bool ok = p != nullptr;
        FILE* f = nullptr;
        if (ok && _wfopen_s(&f, argv[4], L"wb") == 0 && f) {
            ok = fwrite(p, 1, n, f) == n;
            fclose(f);
        } else ok = false;
        if (p) GlobalUnlock(h);
        CloseClipboard();
        SendMessageW(ed, EM_SETSEL, 0, 0);
        if (!ok) { printf("write failed\n"); return 1; }
        printf("rtf bytes=%zu\n", (size_t)n);
        return 0;
    }
    if (cmd == L"fmtat" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        int pos = _wtoi(argv[2]);
        CHARRANGE old = {};
        SendMessageW(ed, EM_EXGETSEL, 0, (LPARAM)&old);
        CHARRANGE cr = { pos, pos + 1 };
        SendMessageW(ed, EM_EXSETSEL, 0, (LPARAM)&cr);
        CHARFORMAT2W cf = {};
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_BOLD | CFM_ITALIC | CFM_STRIKEOUT | CFM_SIZE | CFM_COLOR | CFM_FACE;
        SendMessageW(ed, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        SendMessageW(ed, EM_EXSETSEL, 0, (LPARAM)&old);
        printf("pos=%d bold=%d italic=%d strike=%d size=%ld color=%lu face=%ls mask=0x%lx effects=0x%lx\n",
               pos, (cf.dwEffects & CFE_BOLD) ? 1 : 0, (cf.dwEffects & CFE_ITALIC) ? 1 : 0,
               (cf.dwEffects & CFE_STRIKEOUT) ? 1 : 0, (long)cf.yHeight, (unsigned long)cf.crTextColor,
               cf.szFaceName, (unsigned long)cf.dwMask, (unsigned long)cf.dwEffects);
        return 0;
    }
    if (cmd == L"clearundo") {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        SendMessageW(ed, EM_EMPTYUNDOBUFFER, 0, 0);
        SendMessageW(ed, EM_SETMODIFY, FALSE, 0);
        printf("undo cleared\n");
        return 0;
    }
    if (cmd == L"styletime") {
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_TIMER, 5, 0);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("style_ms=%.3f\n", ms);
        return 0;
    }
    if (cmd == L"typestyle" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        focusEditor(main);
        Sleep(40);
        std::wstring text = argv[2];
        sendUnicodeText(text);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_TIMER, 5, 0);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("typed %zu chars style_ms=%.3f\n", text.size(), ms);
        return 0;
    }
    if (cmd == L"typesave" && argc >= 3) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        focusEditor(main);
        Sleep(40);
        std::wstring text = argv[2];
        sendUnicodeText(text);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_TIMER, 5, 0);
        QueryPerformanceCounter(&b);
        double styleMs = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(1004, 0), 0);
        QueryPerformanceCounter(&b);
        double saveMs = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("typed %zu chars style_ms=%.3f save_ms=%.3f\n", text.size(), styleMs, saveMs);
        return 0;
    }
    if (cmd == L"typestyleat" && argc >= 5) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        int a0 = _wtoi(argv[2]), b0 = _wtoi(argv[3]);
        SendMessageW(ed, EM_SETSEL, (WPARAM)a0, (LPARAM)b0);
        focusEditor(main);
        Sleep(40);
        std::wstring text = argv[4];
        sendUnicodeText(text);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_TIMER, 5, 0);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("typed %zu chars style_ms=%.3f\n", text.size(), ms);
        return 0;
    }
    if (cmd == L"delselstyle" && argc >= 4) {
        HWND ed = findEditor(main);
        if (!ed) { printf("editor not found\n"); return 1; }
        int a0 = _wtoi(argv[2]), b0 = _wtoi(argv[3]);
        SendMessageW(ed, EM_SETSEL, (WPARAM)a0, (LPARAM)b0);
        focusEditor(main);
        Sleep(40);
        INPUT in[2] = {};
        in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_DELETE;
        in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_DELETE; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
        Sleep(10);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_TIMER, 5, 0);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("deleted %d..%d style_ms=%.3f\n", a0, b0, ms);
        return 0;
    }
    if (cmd == L"fullstyle") {
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(1021, 0), 0);
        LARGE_INTEGER f = {}, a = {}, b = {};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        SendMessageW(main, WM_COMMAND, (WPARAM)MAKELONG(1023, 0), 0);
        QueryPerformanceCounter(&b);
        double ms = f.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart : 0.0;
        printf("full_style_ms=%.3f\n", ms);
        return 0;
    }
    if (cmd == L"click" || cmd == L"rclick" || cmd == L"dblclick") {
        int x = argc > 2 ? _wtoi(argv[2]) : 0;
        int y = argc > 3 ? _wtoi(argv[3]) : 0;
        sendClick(main, x, y, cmd == L"rclick", cmd == L"dblclick");
        return 0;
    }
    if (cmd == L"move") {
        int x = argc > 2 ? _wtoi(argv[2]) : 0;
        int y = argc > 3 ? _wtoi(argv[3]) : 0;
        SendMessageW(main, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
        return 0;
    }
    if (cmd == L"focusinfo") {
        HWND f = nullptr, a = nullptr;
        getFocusInfo(0, &f, &a);
        printf("focus=%p class=%ls text=\"%ls\" active=%p\n", (void*)f, f ? className(f).c_str() : L"", f ? getText(f).c_str() : L"", (void*)a);
        return 0;
    }
    if (cmd == L"type" || cmd == L"typeto") {
        HWND f = nullptr;
        std::wstring text;
        if (cmd == L"typeto") {
            POINT sp = { argc > 2 ? _wtoi(argv[2]) : 0, argc > 3 ? _wtoi(argv[3]) : 0 };
            ClientToScreen(main, &sp);
            f = WindowFromPoint(sp);
            if (f && GetAncestor(f, GA_ROOT) != main) f = nullptr;
            text = argc > 4 ? argv[4] : L"";
        } else {
            HWND a = nullptr;
            getFocusInfo(0, &f, &a);
            text = argc > 2 ? argv[2] : L"";
        }
        if (!f) { printf("no target\n"); return 1; }
        for (wchar_t c : text) {
            if (c == L'\n') c = L'\r';
            SendMessageW(f, WM_CHAR, (WPARAM)c, 0);
        }
        printf("typed %zu chars into %p class=%ls\n", text.size(), (void*)f, className(f).c_str());
        return 0;
    }
    if (cmd == L"itype") {
        // Real keyboard input through SendInput: click the point first, then type.
        int x = argc > 2 ? _wtoi(argv[2]) : 0;
        int y = argc > 3 ? _wtoi(argv[3]) : 0;
        std::wstring text = argc > 4 ? argv[4] : L"";
        sendClick(main, x, y, false, false);
        Sleep(120);
        auto sendKey = [](WORD vk) {
            INPUT in[2] = {};
            in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = vk;
            in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vk; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
        };
        for (wchar_t c : text) {
            if (c == L'\n') { sendKey(VK_RETURN); }
            else {
                INPUT in[2] = {};
                in[0].type = INPUT_KEYBOARD; in[0].ki.wScan = (WORD)c; in[0].ki.dwFlags = KEYEVENTF_UNICODE;
                in[1].type = INPUT_KEYBOARD; in[1].ki.wScan = (WORD)c; in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                SendInput(2, in, sizeof(INPUT));
            }
            Sleep(8);
        }
        printf("itype %zu chars at %d,%d\n", text.size(), x, y);
        return 0;
    }
    if (cmd == L"ikey") {
        // Send a real key combination: ikey ctrl+a | ikey enter | ikey back | ikey tab
        std::wstring spec = argc > 2 ? argv[2] : L"";
        size_t plus = spec.rfind(L'+');
        std::vector<WORD> vks;
        if (plus != std::wstring::npos) {
            std::wstring mod = spec.substr(0, plus);
            if (mod.find(L"ctrl") != std::wstring::npos) vks.push_back(VK_CONTROL);
            if (mod.find(L"shift") != std::wstring::npos) vks.push_back(VK_SHIFT);
            if (mod.find(L"alt") != std::wstring::npos) vks.push_back(VK_MENU);
            spec = spec.substr(plus + 1);
        }
        int vk = vkFrom(spec);
        INPUT in[8] = {};
        int n = 0;
        for (WORD m : vks) { in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = m; ++n; }
        in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = (WORD)vk;
        in[n].ki.wScan = (WORD)MapVirtualKeyW((UINT)vk, 0);
        in[n].ki.dwFlags = 0; ++n;
        in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = (WORD)vk; in[n].ki.dwFlags = KEYEVENTF_KEYUP; ++n;
        for (int i = (int)vks.size() - 1; i >= 0; --i) {
            in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = vks[(size_t)i]; in[n].ki.dwFlags = KEYEVENTF_KEYUP; ++n;
        }
        SendInput((UINT)n, in, sizeof(INPUT));
        printf("ikey %ls -> vk=0x%x mods=%zu\n", spec.c_str(), vk, vks.size());
        return 0;
    }
    if (cmd == L"keyto") {
        POINT sp = { argc > 2 ? _wtoi(argv[2]) : 0, argc > 3 ? _wtoi(argv[3]) : 0 };
        ClientToScreen(main, &sp);
        HWND f = WindowFromPoint(sp);
        int vk = argc > 4 ? vkFrom(argv[4]) : 0;
        if (!f) { printf("no target\n"); return 1; }
        SendMessageW(f, WM_KEYDOWN, (WPARAM)vk, 0);
        SendMessageW(f, WM_KEYUP, (WPARAM)vk, 0);
        printf("key vk=0x%x to %p class=%ls\n", vk, (void*)f, className(f).c_str());
        return 0;
    }
    if (cmd == L"settextto") {
        POINT sp = { argc > 2 ? _wtoi(argv[2]) : 0, argc > 3 ? _wtoi(argv[3]) : 0 };
        ClientToScreen(main, &sp);
        HWND f = WindowFromPoint(sp);
        std::wstring text = argc > 4 ? argv[4] : L"";
        if (!f || GetAncestor(f, GA_ROOT) != main) { printf("no target\n"); return 1; }
        SendMessageW(f, WM_SETTEXT, 0, (LPARAM)text.c_str());
        printf("settext into %p class=%ls len=%zu\n", (void*)f, className(f).c_str(), text.size());
        return 0;
    }
    if (cmd == L"settext") {
        HWND f = nullptr, a = nullptr;
        getFocusInfo(0, &f, &a);
        if (!f) { printf("no focus\n"); return 1; }
        std::wstring text = argc > 2 ? argv[2] : L"";
        SendMessageW(f, WM_SETTEXT, 0, (LPARAM)text.c_str());
        printf("set text into %p class=%ls len=%zu\n", (void*)f, className(f).c_str(), text.size());
        return 0;
    }
    if (cmd == L"key") {
        int vk = argc > 2 ? vkFrom(argv[2]) : 0;
        HWND f = nullptr, a = nullptr;
        getFocusInfo(0, &f, &a);
        if (!f) f = main;
        PostMessageW(f, WM_KEYDOWN, (WPARAM)vk, 0);
        PostMessageW(f, WM_KEYUP, (WPARAM)vk, 0);
        printf("key vk=0x%x to %p class=%ls\n", vk, (void*)f, className(f).c_str());
        return 0;
    }
    if (cmd == L"controls") {
        std::wstring sub = argc > 2 ? argv[2] : L"";
        HWND dlg = sub.empty() ? main : findDialog(sub);
        if (!dlg) { printf("dialog not found\n"); return 1; }
        printf("window %p class=%ls title=\"%ls\"\n", (void*)dlg, className(dlg).c_str(), getText(dlg).c_str());
        ChildCtx ctx; ctx.h = dlg;
        EnumChildWindows(dlg, enumChild, (LPARAM)&ctx);
        for (HWND c : ctx.wins) {
            wchar_t buf[64] = {};
            int id = GetDlgCtrlID(c);
            RECT rc; GetWindowRect(c, &rc);
            printf("  child %p id=%d class=%ls text=\"%ls\" rect=%ld,%ld,%ld,%ld style=0x%08lx\n",
                   (void*)c, id, className(c).c_str(), getText(c).c_str(), rc.left, rc.top, rc.right, rc.bottom,
                   (unsigned long)GetWindowLongW(c, GWL_STYLE));
        }
        return 0;
    }
    if (cmd == L"clicktext") {
        std::wstring sub = argv[2];
        HWND dlg = argc > 3 ? findDialog(argv[3]) : main;
        if (!dlg) { printf("window not found\n"); return 1; }
        ChildCtx ctx; ctx.h = dlg;
        EnumChildWindows(dlg, enumChild, (LPARAM)&ctx);
        for (HWND c : ctx.wins) {
            std::wstring t = getText(c);
            if (t.find(sub) != std::wstring::npos) {
                SendMessageW(c, BM_CLICK, 0, 0);
                printf("clicked %p class=%ls text=\"%ls\"\n", (void*)c, className(c).c_str(), t.c_str());
                return 0;
            }
        }
        printf("no control with text\n");
        return 1;
    }
    if (cmd == L"settextid") {
        int id = _wtoi(argv[2]);
        std::wstring text = argc > 3 ? argv[3] : L"";
        HWND dlg = argc > 4 ? findDialog(argv[4]) : main;
        HWND c = GetDlgItem(dlg, id);
        if (!c) { printf("control id %d not found\n", id); return 1; }
        SendMessageW(c, WM_SETTEXT, 0, (LPARAM)text.c_str());
        printf("settext id=%d\n", id);
        return 0;
    }
    if (cmd == L"bmclick") {
        int id = _wtoi(argv[2]);
        HWND dlg = argc > 3 ? findDialog(argv[3]) : main;
        HWND c = GetDlgItem(dlg, id);
        if (!c) { printf("control id %d not found\n", id); return 1; }
        PostMessageW(c, BM_CLICK, 0, 0);
        printf("BM_CLICK id=%d\n", id);
        return 0;
    }
    if (cmd == L"close") {
        std::wstring sub = argc > 2 ? argv[2] : L"";
        HWND w = sub.empty() ? main : findDialog(sub);
        if (!w) { printf("window not found\n"); return 1; }
        PostMessageW(w, WM_CLOSE, 0, 0);
        printf("WM_CLOSE posted\n");
        return 0;
    }
    if (cmd == L"wclose") {
        // close whatever top-level window is found by title substring, via WM_COMMAND IDCANCEL
        std::wstring sub = argc > 2 ? argv[2] : L"";
        HWND w = findDialog(sub);
        if (!w) { printf("window not found\n"); return 1; }
        PostMessageW(w, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        printf("IDCANCEL posted to %ls\n", getText(w).c_str());
        return 0;
    }
    printf("unknown command\n");
    return 2;
}
