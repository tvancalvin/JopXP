// JopXP - main window, custom drawing and editor logic
#include "ui.h"
#include "markdown.h"
#include "printpdf.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <richole.h>
#include <objbase.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>

using namespace Gdiplus;

namespace {

struct WaitCursor {
    HCURSOR old = nullptr;
    WaitCursor() { old = SetCursor(LoadCursorW(nullptr, IDC_WAIT)); }
    ~WaitCursor() { if (old) SetCursor(old); }
};

inline COLORREF CREF(int r, int g, int b) { return RGB(r, g, b); }
inline Color GC(COLORREF c, int a = 255) { return Color((BYTE)a, GetRValue(c), GetGValue(c), GetBValue(c)); }

bool g_darkMode = false;
#define CL_WHITE (g_darkMode ? CREF(27, 29, 34) : CREF(255, 255, 255))
#define CL_SIDEBAR (g_darkMode ? CREF(24, 26, 31) : CREF(245, 246, 248))
#define CL_BORDER (g_darkMode ? CREF(55, 60, 70) : CREF(225, 228, 232))
#define CL_TEXT (g_darkMode ? CREF(230, 234, 240) : CREF(31, 35, 40))
#define CL_MUTED (g_darkMode ? CREF(156, 163, 175) : CREF(107, 114, 128))
#define CL_FAINT (g_darkMode ? CREF(112, 122, 140) : CREF(148, 163, 184))
#define CL_ACCENT (g_darkMode ? CREF(96, 165, 250) : CREF(37, 99, 235))
#define CL_ACCENT_DARK (g_darkMode ? CREF(59, 130, 246) : CREF(29, 78, 216))
#define CL_ACCENT_SOFT (g_darkMode ? CREF(30, 45, 70) : CREF(232, 240, 254))
#define CL_HOVER (g_darkMode ? CREF(40, 44, 52) : CREF(240, 244, 249))
#define CL_SELECT (g_darkMode ? CREF(31, 50, 78) : CREF(232, 241, 253))
#define CL_INPUT (g_darkMode ? CREF(38, 41, 48) : CREF(241, 243, 245))
#define CL_DANGER (g_darkMode ? CREF(248, 113, 113) : CREF(220, 38, 38))
#define CL_DANGER_SOFT (g_darkMode ? CREF(70, 30, 32) : CREF(254, 236, 236))
#define CL_GREEN (g_darkMode ? CREF(74, 222, 128) : CREF(22, 163, 74))
#define CL_AMBER (g_darkMode ? CREF(251, 191, 36) : CREF(217, 119, 6))
#define CL_FAV (g_darkMode ? CREF(251, 191, 36) : CREF(234, 148, 12))
#define CL_CHIP (g_darkMode ? CREF(38, 50, 72) : CREF(232, 238, 249))
#define CL_SEP (g_darkMode ? CREF(45, 49, 57) : CREF(238, 240, 243))
#define CL_SELECT_TEXT (g_darkMode ? CREF(219, 234, 254) : CREF(20, 51, 95))

struct DfColorOption {
    const wchar_t* name;
    COLORREF rgb;
};
static const DfColorOption kDfColors[] = {
    { L"Theme default", RGB(0, 0, 0) },
    { L"Soft gray", RGB(232, 235, 239) },
    { L"Warm paper", RGB(244, 236, 220) },
    { L"Sage green", RGB(226, 236, 226) },
    { L"Sky blue", RGB(223, 235, 246) },
    { L"Lavender", RGB(235, 231, 245) },
    { L"Soft rose", RGB(246, 233, 235) },
    { L"Dark slate", RGB(45, 49, 56) }
};
const int kDfColorCount = (int)(sizeof(kDfColors) / sizeof(kDfColors[0]));

const int FMT_BTN = 28;
const int FMT_GAP = 1;
const int DF_BAR_H = 34;
const int DF_BAR_PAD = 8;
const int DF_FMT_COUNT = 11;

RECT formatIconRect(int x, int y, int index) {
    int left = x + index * (FMT_BTN + FMT_GAP);
    return { left, y, left + FMT_BTN, y + FMT_BTN };
}

RECT dfToolbarBarRect(const Layout& L) {
    int barW = DF_FMT_COUNT * (FMT_BTN + FMT_GAP) - FMT_GAP + DF_BAR_PAD * 2;
    int barX = L.toolbar.left + ((L.toolbar.right - L.toolbar.left) - barW) / 2;
    return { barX, L.toolbar.top, barX + barW, L.toolbar.top + DF_BAR_H };
}

const int ID_EDITOR = 201;
const int ID_TITLE = 202;
const int ID_SEARCH = 203;
const int ID_NOTELIST = 204;

const UINT_PTR TIMER_SAVE = 1;
const UINT_PTR TIMER_SEARCH = 2;
const UINT_PTR TIMER_TOAST = 3;
const UINT_PTR TIMER_MINUTE = 4;

WNDPROC g_origEditorProc = nullptr;
WNDPROC g_origPreviewProc = nullptr;
WNDPROC g_origTitleProc = nullptr;
WNDPROC g_origSearchProc = nullptr;
WNDPROC g_origListProc = nullptr;

JopApp* AppFrom(HWND h) { return (JopApp*)GetPropW(h, L"jopxp.app"); }

void fillRound(Graphics& g, const RectF& r, float rad, const Color& c) {
    if (r.Width <= 0 || r.Height <= 0) return;
    GraphicsPath p;
    float d = std::min(rad * 2.0f, std::min(r.Width, r.Height));
    SolidBrush br(c);
    if (d <= 0.1f) { g.FillRectangle(&br, r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
    g.FillPath(&br, &p);
}

void strokeRound(Graphics& g, const RectF& r, float rad, const Color& c, float width = 1.0f) {
    if (r.Width <= 0 || r.Height <= 0) return;
    GraphicsPath p;
    float d = std::min(rad * 2.0f, std::min(r.Width, r.Height));
    Pen pen(c, width);
    if (d <= 0.1f) { g.DrawRectangle(&pen, r.X, r.Y, r.Width, r.Height); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
    g.DrawPath(&pen, &p);
}

// align: 0 left, 1 center, 2 right
void txt(Graphics& g, const std::wstring& s, Font* f, const RectF& r, const Color& c, int align = 0,
         bool ellipsis = true, bool vcenter = true, bool wrap = false, int lineLimit = 0) {
    if (s.empty() || !f) return;
    StringFormat sf;
    sf.SetHotkeyPrefix(HotkeyPrefixNone);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetAlignment(align == 0 ? StringAlignmentNear : (align == 1 ? StringAlignmentCenter : StringAlignmentFar));
    sf.SetLineAlignment(vcenter ? StringAlignmentCenter : StringAlignmentNear);
    if (wrap && lineLimit > 0) sf.SetFormatFlags(StringFormatFlagsLineLimit);
    if (wrap) sf.SetTrimming(StringTrimmingEllipsisWord);
    SolidBrush br(c);
    g.DrawString(s.c_str(), (INT)s.size(), f, r, &sf, &br);
}

float textW(Graphics& g, const std::wstring& s, Font* f) {
    if (!f || s.empty()) return 0;
    RectF lay;
    g.MeasureString(s.c_str(), (INT)s.size(), f, PointF(0, 0), &lay);
    return lay.Width;
}

void iconStar(Graphics& g, float cx, float cy, float rad, const Color& col, bool filled) {
    PointF pts[10];
    for (int i = 0; i < 10; ++i) {
        double a = -3.14159265358979 / 2.0 + i * 3.14159265358979 / 5.0;
        float rr = (i % 2 == 0) ? rad : rad * 0.44f;
        pts[i] = PointF(cx + (float)cos(a) * rr, cy + (float)sin(a) * rr);
    }
    if (filled) { SolidBrush br(col); g.FillPolygon(&br, pts, 10); }
    else { Pen pen(col, 1.4f); g.DrawPolygon(&pen, pts, 10); }
}

void iconNotebook(Graphics& g, const RectF& r, const Color& c, bool filled) {
    if (filled) fillRound(g, r, 2.5f, c);
    else strokeRound(g, r, 2.5f, c, 1.4f);
    Color inner = filled ? Color(235, 255, 255, 255) : c;
    SolidBrush br(inner);
    g.FillRectangle(&br, r.X + r.Width * 0.27f, r.Y + 2.0f, 1.5f, r.Height - 4.0f);
}

void iconTrash(Graphics& g, float cx, float cy, float s, const Color& c) {
    Pen pen(c, 1.4f);
    g.DrawLine(&pen, cx - s * 0.42f, cy - s * 0.32f, cx + s * 0.42f, cy - s * 0.32f);
    g.DrawLine(&pen, cx - s * 0.14f, cy - s * 0.46f, cx + s * 0.14f, cy - s * 0.46f);
    g.DrawRectangle(&pen, cx - s * 0.32f, cy - s * 0.32f, s * 0.64f, s * 0.8f);
    g.DrawLine(&pen, cx - s * 0.10f, cy - s * 0.14f, cx - s * 0.10f, cy + s * 0.34f);
    g.DrawLine(&pen, cx + s * 0.10f, cy - s * 0.14f, cx + s * 0.10f, cy + s * 0.34f);
}

void iconPlus(Graphics& g, float cx, float cy, float s, const Color& c, float w = 1.5f) {
    Pen pen(c, w);
    g.DrawLine(&pen, cx - s, cy, cx + s, cy);
    g.DrawLine(&pen, cx, cy - s, cx, cy + s);
}

void iconChevron(Graphics& g, float cx, float cy, float s, bool down, const Color& c) {
    Pen pen(c, 1.4f);
    if (down) { g.DrawLine(&pen, cx - s, cy - s * 0.45f, cx, cy + s * 0.45f); g.DrawLine(&pen, cx + s, cy - s * 0.45f, cx, cy + s * 0.45f); }
    else { g.DrawLine(&pen, cx - s * 0.45f, cy - s, cx + s * 0.45f, cy); g.DrawLine(&pen, cx - s * 0.45f, cy + s, cx + s * 0.45f, cy); }
}

void iconChevronSide(Graphics& g, float cx, float cy, float s, bool pointLeft, const Color& c) {
    Pen pen(c, 1.5f);
    if (pointLeft) {
        g.DrawLine(&pen, cx + s * 0.45f, cy - s, cx - s * 0.45f, cy);
        g.DrawLine(&pen, cx - s * 0.45f, cy, cx + s * 0.45f, cy + s);
    } else {
        g.DrawLine(&pen, cx - s * 0.45f, cy - s, cx + s * 0.45f, cy);
        g.DrawLine(&pen, cx + s * 0.45f, cy, cx - s * 0.45f, cy + s);
    }
}

void iconSearch(Graphics& g, float cx, float cy, float s, const Color& c) {
    Pen pen(c, 1.5f);
    g.DrawEllipse(&pen, cx - s * 0.7f, cy - s * 0.7f, s * 1.15f, s * 1.15f);
    g.DrawLine(&pen, cx + s * 0.25f, cy + s * 0.25f, cx + s * 0.8f, cy + s * 0.8f);
}

void iconSync(Graphics& g, float cx, float cy, float s, const Color& c, bool active) {
    Pen pen(c, 1.6f);
    float d = s * 1.5f;
    if (active) {
        g.DrawArc(&pen, cx - d / 2, cy - d / 2, d, d, 20, 140);
        g.DrawArc(&pen, cx - d / 2, cy - d / 2, d, d, 200, 140);
    } else {
        g.DrawArc(&pen, cx - d / 2, cy - d / 2, d, d, 25, 130);
        g.DrawArc(&pen, cx - d / 2, cy - d / 2, d, d, 205, 130);
    }
    // Arrow heads.
    SolidBrush br(c);
    PointF a[3] = { PointF(cx + s * 0.95f, cy - s * 0.20f), PointF(cx + s * 0.95f, cy - s * 0.85f), PointF(cx + s * 0.38f, cy - s * 0.50f) };
    PointF b[3] = { PointF(cx - s * 0.95f, cy + s * 0.20f), PointF(cx - s * 0.95f, cy + s * 0.85f), PointF(cx - s * 0.38f, cy + s * 0.50f) };
    g.FillPolygon(&br, a, 3);
    g.FillPolygon(&br, b, 3);
}

void iconMore(Graphics& g, float cx, float cy, const Color& c) {
    SolidBrush br(c);
    for (int i = -1; i <= 1; ++i) g.FillEllipse(&br, cx + i * 5.0f - 1.6f, cy - 1.6f, 3.2f, 3.2f);
}

void iconX(Graphics& g, float cx, float cy, float s, const Color& c) {
    Pen pen(c, 1.5f);
    g.DrawLine(&pen, cx - s, cy - s, cx + s, cy + s);
    g.DrawLine(&pen, cx + s, cy - s, cx - s, cy + s);
}

void iconCheckSquare(Graphics& g, float x, float y, float s, bool checked, bool todo, COLORREF accent, COLORREF outline) {
    RectF r(x, y, s, s);
    if (checked) {
        fillRound(g, r, 3.0f, GC(accent));
        Pen pen(Color(255, 255, 255), 1.7f);
        g.DrawLine(&pen, x + s * 0.23f, y + s * 0.52f, x + s * 0.43f, y + s * 0.72f);
        g.DrawLine(&pen, x + s * 0.43f, y + s * 0.72f, x + s * 0.78f, y + s * 0.30f);
    } else {
        Color oc = todo ? GC(outline) : Color(130, GetRValue(outline), GetGValue(outline), GetBValue(outline));
        strokeRound(g, r, 3.0f, oc, 1.4f);
    }
}

void iconLink(Graphics& g, float cx, float cy, const Color& c) {
    Pen pen(c, 1.5f);
    g.DrawArc(&pen, cx - 8.0f, cy - 5.5f, 10.0f, 11.0f, 40, 230);
    g.DrawArc(&pen, cx - 2.0f, cy - 5.5f, 10.0f, 11.0f, 220, 230);
    g.DrawLine(&pen, cx - 4.0f, cy + 3.0f, cx + 4.0f, cy - 3.0f);
}

void iconPaperclip(Graphics& g, float cx, float cy, const Color& c) {
    Pen pen(c, 1.5f);
    g.DrawArc(&pen, cx - 5.0f, cy - 8.0f, 10.0f, 7.0f, 180, 180);
    g.DrawLine(&pen, cx + 5.0f, cy - 4.5f, cx + 5.0f, cy + 5.5f);
    g.DrawArc(&pen, cx - 5.0f, cy + 1.0f, 10.0f, 8.0f, 0, 180);
    g.DrawLine(&pen, cx - 5.0f, cy - 4.5f, cx - 5.0f, cy + 5.0f);
    g.DrawLine(&pen, cx - 1.8f, cy - 3.5f, cx - 1.8f, cy + 3.6f);
}

void iconBulletList(Graphics& g, float cx, float cy, const Color& c) {
    SolidBrush br(c);
    Pen pen(c, 1.4f);
    for (int i = -1; i <= 1; ++i) {
        g.FillEllipse(&br, cx - 7.0f, cy + i * 4.6f - 1.2f, 2.6f, 2.6f);
        g.DrawLine(&pen, cx - 1.0f, cy + i * 4.6f, cx + 7.0f, cy + i * 4.6f);
    }
}

void iconNumberList(Graphics& g, float cx, float cy, const Color& c, Font* fTiny) {
    Pen pen(c, 1.4f);
    for (int i = -1; i <= 1; ++i) g.DrawLine(&pen, cx - 1.5f, cy + i * 4.6f, cx + 7.0f, cy + i * 4.6f);
    if (fTiny) {
        txt(g, L"1", fTiny, RectF(cx - 9.0f, cy - 6.0f, 8.0f, 8.0f), c, 0, false, true);
        txt(g, L"2", fTiny, RectF(cx - 9.0f, cy - 1.5f, 8.0f, 8.0f), c, 0, false, true);
        txt(g, L"3", fTiny, RectF(cx - 9.0f, cy + 3.0f, 8.0f, 8.0f), c, 0, false, true);
    }
}

void iconSimpleDoc(Graphics& g, float cx, float cy, const Color& c) {
    Pen pen(c, 1.4f);
    g.DrawRectangle(&pen, cx - 6.0f, cy - 8.0f, 12.0f, 16.0f);
    g.DrawLine(&pen, cx - 3.0f, cy - 4.0f, cx + 3.0f, cy - 4.0f);
    g.DrawLine(&pen, cx - 3.0f, cy, cx + 3.0f, cy);
    g.DrawLine(&pen, cx - 3.0f, cy + 4.0f, cx + 1.0f, cy + 4.0f);
}

std::wstring normalizeLf(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') { if (i + 1 < s.size() && s[i + 1] == L'\n') continue; out += L'\n'; }
        else out += s[i];
    }
    return out;
}

std::wstring toCrlf(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 64);
    for (wchar_t c : s) { if (c == L'\n') out += L"\r\n"; else if (c != L'\r') out += c; }
    return out;
}

std::wstring getWindowTextStr(HWND h) {
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s((size_t)n + 1, L'\0');
    int got = GetWindowTextW(h, &s[0], n + 1);
    s.resize((size_t)std::max(got, 0));
    return s;
}

std::wstring getRichText(HWND h) {
    int n = (int)SendMessageW(h, WM_GETTEXTLENGTH, 0, 0);
    if (n <= 0) return L"";
    std::wstring s((size_t)n + 2, L'\0');
    // WM_GETTEXT returns CRLF line endings.
    SendMessageW(h, WM_GETTEXT, (WPARAM)(n + 1), (LPARAM)&s[0]);
    s.resize((size_t)std::max((int)wcslen(s.c_str()), 0));
    return s;
}

struct RtfCookie {
    std::string bytes;
    size_t pos = 0;
};

DWORD CALLBACK rtfStreamIn2(DWORD_PTR dwCookie, LPBYTE pbBuff, LONG cb, LONG* pcb) {
    RtfCookie* c = (RtfCookie*)dwCookie;
    size_t remaining = c->bytes.size() - std::min(c->bytes.size(), c->pos);
    size_t take = std::min(remaining, (size_t)cb);
    if (take > 0) {
        memcpy(pbBuff, c->bytes.data() + c->pos, take);
        c->pos += take;
    }
    *pcb = (LONG)take;
    return 0;
}

bool loadRtf(HWND hwnd, const std::wstring& rtf, bool readOnly) {
    // EDITSTREAM without SF_UNICODE expects a byte stream. The RTF is ASCII (non-ASCII
    // characters use \uN escapes), so UTF-8 bytes are safe here.
    SendMessageW(hwnd, EM_SETREADONLY, FALSE, 0);
    RtfCookie cookie;
    cookie.bytes = util::narrow(rtf);
    EDITSTREAM es = {};
    es.dwCookie = (DWORD_PTR)&cookie;
    es.pfnCallback = rtfStreamIn2;
    LRESULT res = SendMessageW(hwnd, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    SendMessageW(hwnd, EM_SETREADONLY, readOnly ? TRUE : FALSE, 0);
    (void)res; // 0 characters is a valid result for an empty document
    return es.dwError == 0;
}

// Plain text from a rich edit control, with one code point per character offset.
std::wstring getRichDocText(HWND h) {
    int total = (int)SendMessageW(h, WM_GETTEXTLENGTH, 0, 0);
    if (total <= 0) return L"";
    std::wstring s((size_t)total + 2, L'\0');
    TEXTRANGE tr = {};
    tr.chrg.cpMin = 0; tr.chrg.cpMax = total; tr.lpstrText = &s[0];
    int got = (int)SendMessageW(h, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
    s.resize((size_t)std::max(got, 0));
    return s;
}


void addMenuItem(HMENU menu, UINT id, const wchar_t* text) {
    AppendMenuW(menu, MF_STRING, id, text);
}

LRESULT CALLBACK EditorSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (msg == WM_RBUTTONDOWN && app && app->distractionFree) {
        app->toggleDistractionFreeToolbar();
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_TAB && app) {
        app->insertAtSelection(L"  ");
        return 0;
    }
    if (msg == WM_MOUSEWHEEL && app && (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL)) {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta > 0) app->zoomView(1);
        else if (delta < 0) app->zoomView(-1);
        return 0;
    }
    return CallWindowProcW(g_origEditorProc, h, msg, wp, lp);
}

LRESULT CALLBACK PreviewSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (msg == WM_RBUTTONDOWN && app && app->distractionFree) {
        app->toggleDistractionFreeToolbar();
        return 0;
    }
    if (msg == WM_MOUSEWHEEL && app && (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL)) {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta > 0) app->zoomView(1);
        else if (delta < 0) app->zoomView(-1);
        return 0;
    }
    return CallWindowProcW(g_origPreviewProc, h, msg, wp, lp);
}

void drawEditPlaceholder(HWND h, const wchar_t* text) {
    if (!g_darkMode || GetWindowTextLengthW(h) != 0 || GetFocus() == h) return;
    HDC dc = GetDC(h);
    RECT rc;
    GetClientRect(h, &rc);
    HFONT font = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    HFONT old = font ? (HFONT)SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(156, 163, 175));
    rc.left += 2;
    rc.right -= 2;
    DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (old) SelectObject(dc, old);
    ReleaseDC(h, dc);
}

LRESULT CALLBACK TitleSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (msg == WM_RBUTTONDOWN && app && app->distractionFree) {
        app->toggleDistractionFreeToolbar();
        return 0;
    }
    if (msg == WM_KEYDOWN && app) {
        if (wp == VK_RETURN) { app->commitEditor(true); SetFocus(app->editor); return 0; }
        if (wp == VK_ESCAPE) { SetFocus(app->editor); return 0; }
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        LRESULT r = CallWindowProcW(g_origTitleProc, h, msg, wp, lp);
        InvalidateRect(h, nullptr, TRUE);
        return r;
    }
    if (msg == WM_PAINT) {
        LRESULT r = CallWindowProcW(g_origTitleProc, h, msg, wp, lp);
        drawEditPlaceholder(h, L"Untitled");
        return r;
    }
    return CallWindowProcW(g_origTitleProc, h, msg, wp, lp);
}

LRESULT CALLBACK SearchSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (msg == WM_KEYDOWN && app) {
        if (wp == VK_ESCAPE) {
            app->searchText.clear();
            SetWindowTextW(app->searchEdit, L"");
            app->applySearchFromEdit();
            SetFocus(app->noteList);
            return 0;
        }
        if (wp == VK_DOWN || wp == VK_RETURN) { SetFocus(app->noteList); return 0; }
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        LRESULT r = CallWindowProcW(g_origSearchProc, h, msg, wp, lp);
        InvalidateRect(h, nullptr, TRUE);
        return r;
    }
    if (msg == WM_PAINT) {
        LRESULT r = CallWindowProcW(g_origSearchProc, h, msg, wp, lp);
        drawEditPlaceholder(h, L"Search notes... (Ctrl+F)");
        return r;
    }
    return CallWindowProcW(g_origSearchProc, h, msg, wp, lp);
}

LRESULT CALLBACK NoteListSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (!app) return DefWindowProcW(h, msg, wp, lp);
    auto nearRight = [&]() {
        if (app->listCollapsed) return false;
        POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
        RECT rc; GetClientRect(h, &rc);
        return p.x >= rc.right - 6;
    };
    switch (msg) {
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (app->draggingList || nearRight())) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            RECT crc; GetClientRect(h, &crc);
            if (!app->listCollapsed && pt.x >= crc.right - 6) {
                app->draggingList = true;
                app->listHover = -1;
                SetCapture(h);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            LRESULT idx = SendMessageW(h, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y));
            if (!HIWORD(idx)) {
                int i = (int)LOWORD(idx);
                if (i >= 0 && i < (int)app->items.size()) {
                    if (pt.x < 36 && app->items[i].isTodo && app->items[i].deletedTime == 0) {
                        app->commitEditor(false);
                        app->toggleTodoCompleted(app->items[i].id);
                        return 0;
                    }
                }
            }
            return CallWindowProcW(g_origListProc, h, msg, wp, lp);
        }
        case WM_MOUSEMOVE: {
            if (app->draggingList) {
                POINT sp; GetCursorPos(&sp); ScreenToClient(app->hwnd, &sp);
                Layout L = app->getLayout();
                app->setListWidth((int)sp.x - L.sidebarW);
                return 0;
            }
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            BOOL outside = FALSE;
            LRESULT idx = SendMessageW(h, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y));
            int item = HIWORD(idx) ? -1 : (int)LOWORD(idx);
            if (item != app->listHover) { app->listHover = item; InvalidateRect(h, nullptr, FALSE); }
            if (!app->mouseTracking) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
                TrackMouseEvent(&tme);
                app->mouseTracking = true;
            }
            (void)outside;
            break;
        }
        case WM_MOUSELEAVE:
            app->mouseTracking = false;
            if (app->listHover != -1) { app->listHover = -1; InvalidateRect(h, nullptr, FALSE); }
            break;
        case WM_LBUTTONUP:
            if (app->draggingList) {
                app->draggingList = false;
                ReleaseCapture();
                app->store.setIntSetting(L"ui.listWidth", app->customListWidth);
                InvalidateRect(app->hwnd, nullptr, FALSE);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            if (app->draggingList && (HWND)lp != h) {
                app->draggingList = false;
                app->store.setIntSetting(L"ui.listWidth", app->customListWidth);
                InvalidateRect(app->hwnd, nullptr, FALSE);
            }
            break;
        case WM_RBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            LRESULT idx = SendMessageW(h, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y));
            if (!HIWORD(idx)) {
                int i = (int)LOWORD(idx);
                if (i >= 0 && i < (int)app->items.size()) {
                    app->commitEditor(false);
                    app->currentNoteId = app->items[i].id;
                    SendMessageW(h, LB_SETCURSEL, i, 0);
                    app->loadNote(app->items[i].id);
                    POINT sp; GetCursorPos(&sp);
                    app->openNoteMenu(sp);
                    return 0;
                }
            }
            break;
        }
        case WM_KEYDOWN:
            if (wp == VK_DELETE && app->hasNote) { app->deleteCurrentNote(false); return 0; }
            if (wp == VK_RETURN && app->hasNote) {
                app->commitEditor(false);
                if (app->layoutMode == 3) SetFocus(app->preview);
                else SetFocus(app->editor);
                return 0;
            }
            break;
        case WM_PAINT: {
            LRESULT r = CallWindowProcW(g_origListProc, h, msg, wp, lp);
            if (app->items.empty()) {
                HDC dc = GetDC(h);
                RECT rc; GetClientRect(h, &rc);
                app->paintEmptyList(dc, rc);
                ReleaseDC(h, dc);
            }
            app->maybeLoadMoreNotes();
            return r;
        }
        case WM_ERASEBKGND: {
            // The list is owner-drawn; when the number of rows shrinks, clear the
            // whole client area so rows from the previous view do not stay visible.
            HDC dc = (HDC)wp;
            RECT rc;
            GetClientRect(h, &rc);
            FillRect(dc, &rc, app->brushWhite ? app->brushWhite : (HBRUSH)GetStockObject(WHITE_BRUSH));
            return 1;
        }
    }
    LRESULT r = CallWindowProcW(g_origListProc, h, msg, wp, lp);
    if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN) app->maybeLoadMoreNotes();
    return r;
}

LRESULT CALLBACK SidebarSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = AppFrom(h);
    if (!app) return DefWindowProcW(h, msg, wp, lp);
    auto nearRight = [&]() {
        if (app->sidebarCollapsed) return false;
        POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
        RECT rc; GetClientRect(h, &rc);
        return p.x >= rc.right - 6;
    };
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            app->paintSidebar(h, dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (app->draggingSidebar || nearRight())) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            RECT crc; GetClientRect(h, &crc);
            if (!app->sidebarCollapsed && pt.x >= crc.right - 6) {
                app->draggingSidebar = true;
                app->sidebarHover = -1;
                app->sidebarToggleHover = false;
                SetCapture(h);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return 0;
            }
            app->onSidebarClick(pt.x, pt.y, false);
            return 0;
        }
        case WM_LBUTTONUP:
            if (app->draggingSidebar) {
                app->draggingSidebar = false;
                ReleaseCapture();
                app->store.setIntSetting(L"ui.sidebarWidth", app->customSidebarWidth);
                InvalidateRect(app->hwnd, nullptr, FALSE);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            if (app->draggingSidebar && (HWND)lp != h) {
                app->draggingSidebar = false;
                app->store.setIntSetting(L"ui.sidebarWidth", app->customSidebarWidth);
                InvalidateRect(app->hwnd, nullptr, FALSE);
            }
            break;
        case WM_RBUTTONDOWN:
            app->onSidebarClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), true);
            return 0;
        case WM_MOUSEWHEEL:
            app->onSidebarWheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        case WM_MOUSEMOVE: {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (app->draggingSidebar) {
                POINT sp; GetCursorPos(&sp); ScreenToClient(app->hwnd, &sp);
                app->setSidebarWidth((int)sp.x);
                return 0;
            }
            RECT crc; GetClientRect(h, &crc);
            bool overToggle = app->sidebarCollapsed ||
                (pt.x >= crc.right - 36 && pt.x <= crc.right - 8 && pt.y >= 4 && pt.y <= 34);
            if (overToggle != app->sidebarToggleHover) {
                app->sidebarToggleHover = overToggle;
                InvalidateRect(h, nullptr, FALSE);
            }
            int hit = -1;
            if (!app->sidebarCollapsed) {
                std::vector<SideItem> list;
                app->buildSideItems(list);
                for (size_t i = 0; i < list.size(); ++i) {
                    int y = list[i].y - app->sidebarScroll;
                    if (list[i].kind != SideItem::HeaderOnly && pt.y >= y && pt.y < y + list[i].h) { hit = (int)i; break; }
                }
            }
            if (hit != app->sidebarHover) { app->sidebarHover = hit; InvalidateRect(h, nullptr, FALSE); }
            if (!app->mouseTracking) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
                TrackMouseEvent(&tme);
                app->mouseTracking = true;
            }
            break;
        }
        case WM_MOUSELEAVE:
            app->mouseTracking = false;
            if (app->sidebarHover != -1 || app->sidebarToggleHover) {
                app->sidebarHover = -1;
                app->sidebarToggleHover = false;
                InvalidateRect(h, nullptr, FALSE);
            }
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

// ============================================================================
// Shared UI helpers
// ============================================================================

namespace ui {
const wchar_t* kAppName = L"JopXP";
const wchar_t* kAppVersion = L"0.1.0-alpha";

std::wstring formatCount(int n, const wchar_t* one, const wchar_t* many) {
    return util::format(L"%d %s", n, n == 1 ? one : many);
}

std::wstring defaultExportName(const wchar_t* prefix, const wchar_t* ext) {
    return std::wstring(prefix) + L"-" + util::timestampForExport() + L"." + ext;
}

std::wstring sanitizeFileName(const std::wstring& name) {
    std::wstring out;
    for (wchar_t c : name) {
        if (c < 32 || c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*') out += L'_';
        else out += c;
    }
    out = util::trim(out);
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) out.pop_back();
    if (out.empty()) out = L"Untitled";
    if (out.size() > 80) out.resize(80);
    return out;
}

void centerWindow(HWND hwnd, HWND owner, int w, int h) {
    RECT orc = { 0, 0, 900, 650 };
    if (owner && IsWindow(owner)) GetWindowRect(owner, &orc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    if (x + w > wa.right) x = std::max((int)wa.left, (int)wa.right - w);
    if (y + h > wa.bottom) y = std::max((int)wa.top, (int)wa.bottom - h);
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

HFONT makeFont(int pt, bool bold) {
    HDC dc = GetDC(nullptr);
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(pt, dpi, 72);
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Tahoma");
    return CreateFontIndirectW(&lf);
}

void setControlFont(HWND h, HFONT f) {
    if (h && f) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
}

// RichEdit stores each RTF picture in a COM storage supplied by this callback.
// Windows XP RichEdit drops pictures when no callback is set.
class RichEditStorageCb : public IRichEditOleCallback {
    IStorage* root = nullptr;
    unsigned long serial = 0;
public:
    RichEditStorageCb() {
        ILockBytes* lb = nullptr;
        if (SUCCEEDED(CreateILockBytesOnHGlobal(nullptr, TRUE, &lb)) && lb) {
            StgCreateDocfileOnILockBytes(lb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &root);
            lb->Release();
        }
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IRichEditOleCallback) { *ppv = this; return S_OK; }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetNewStorage(LPSTORAGE* ppstg) override {
        if (!ppstg) return E_POINTER;
        *ppstg = nullptr;
        if (!root) return E_OUTOFMEMORY;
        wchar_t name[32];
        _snwprintf(name, 31, L"JopXPic%lu", ++serial);
        name[31] = 0;
        return root->CreateStorage(name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, ppstg);
    }
    HRESULT STDMETHODCALLTYPE GetInPlaceContext(LPOLEINPLACEFRAME*, LPOLEINPLACEUIWINDOW*, LPOLEINPLACEFRAMEINFO) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ShowContainerUI(BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE QueryInsertObject(LPCLSID, LPSTORAGE, LONG) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DeleteObject(LPOLEOBJECT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE QueryAcceptData(LPDATAOBJECT, CLIPFORMAT*, DWORD, BOOL, HGLOBAL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetClipboardData(CHARRANGE*, DWORD, LPDATAOBJECT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDragDropEffect(BOOL, DWORD, LPDWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetContextMenu(WORD, LPOLEOBJECT, CHARRANGE*, HMENU*) override { return E_NOTIMPL; }
};

IRichEditOleCallback* richEditStorageCb() {
    static RichEditStorageCb cb;
    return &cb;
}

void attachRichEditImageStorage(HWND richEdit) {
    if (richEdit) SendMessageW(richEdit, EM_SETOLECALLBACK, 0, (LPARAM)richEditStorageCb());
}

std::wstring rtfImageForUrl(const Store& store, const std::wstring& url, int maxWidthPx) {
    std::wstring src = util::trim(url);
    if (!util::startsWith(src, L":/")) return L"";
    std::wstring id = src.substr(2);
    size_t cut = id.find_first_of(L"?#");
    if (cut != std::wstring::npos) id.resize(cut);
    if (id.empty()) return L"";
    std::wstring path = store.resourcePath(id);
    if (path.empty() || !util::fileExists(path)) return L"";
    std::unique_ptr<Bitmap> image(Bitmap::FromFile(path.c_str()));
    if (!image || image->GetLastStatus() != Ok) return L"";
    UINT ow = image->GetWidth(), oh = image->GetHeight();
    if (ow == 0 || oh == 0) return L"";
    int maxW = maxWidthPx > 0 ? maxWidthPx : 480;
    if (maxW < 64) maxW = 64;
    double scale = 1.0;
    if ((double)ow > maxW) scale = (double)maxW / (double)ow;
    if ((double)oh * scale > 1200.0) scale = 1200.0 / (double)oh;
    int w = std::max(1, (int)(ow * scale + 0.5));
    int h = std::max(1, (int)(oh * scale + 0.5));
    Bitmap* source = image.get();
    std::unique_ptr<Bitmap> scaled;
    if (w != (int)ow || h != (int)oh) {
        scaled.reset(new Bitmap(w, h, PixelFormat24bppRGB));
        if (scaled->GetLastStatus() != Ok) return L"";
        Graphics gr(scaled.get());
        gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        gr.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        gr.Clear(Color(255, 255, 255));
        gr.DrawImage(image.get(), 0, 0, w, h);
        source = scaled.get();
    }
    HBITMAP hbm = nullptr;
    if (source->GetHBITMAP(Color(255, 255, 255), &hbm) != Ok || !hbm) return L"";
    BITMAP bm = {};
    GetObjectW(hbm, sizeof(bm), &bm);
    int bw = bm.bmWidth, bh = bm.bmHeight;
    if (bw <= 0 || bh <= 0) { DeleteObject(hbm); return L""; }
    int rowBytes = ((bw * 3 + 3) & ~3);
    BITMAPINFOHEADER bih = {};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = bw;
    bih.biHeight = bh; // positive = bottom-up DIB
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = (DWORD)(rowBytes * bh);
    std::vector<BYTE> bits((size_t)rowBytes * (size_t)bh, 0);
    BITMAPINFO bi = {};
    bi.bmiHeader = bih;
    HDC dc = GetDC(nullptr);
    int lines = dc ? GetDIBits(dc, hbm, 0, (UINT)bh, bits.data(), &bi, DIB_RGB_COLORS) : 0;
    if (dc) ReleaseDC(nullptr, dc);
    DeleteObject(hbm);
    if (lines != bh) return L"";
    std::vector<BYTE> dib;
    dib.reserve(sizeof(BITMAPINFOHEADER) + bits.size());
    const BYTE* hdr = (const BYTE*)&bi.bmiHeader;
    dib.insert(dib.end(), hdr, hdr + sizeof(BITMAPINFOHEADER));
    dib.insert(dib.end(), bits.begin(), bits.end());
    static const wchar_t* hexDigits = L"0123456789ABCDEF";
    std::wstring rtf;
    rtf.reserve(dib.size() * 2 + 160);
    rtf += L"{\\pict\\dibitmap0\\wbmbitspixel24\\wbmplanes1\\wbmwidthbytes" + std::to_wstring(rowBytes);
    rtf += L"\\picw" + std::to_wstring(bw) + L"\\pich" + std::to_wstring(bh);
    rtf += L"\\picwgoal" + std::to_wstring(bw * 15) + L"\\pichgoal" + std::to_wstring(bh * 15) + L" ";
    // RTF lines should stay under 255 characters. Break the hex every 60 bytes.
    for (size_t i = 0; i < dib.size(); ++i) {
        if (i > 0 && (i % 60) == 0) rtf += L"\r\n";
        BYTE b = dib[i];
        rtf += hexDigits[b >> 4];
        rtf += hexDigits[b & 15];
    }
    rtf += L"}";
    return rtf;
}

bool folderDialog(HWND owner, const std::wstring& title, std::wstring& path) {
    return util::pickFolder(owner, title, path);
}
} // namespace ui

// ============================================================================
// JopApp lifecycle
// ============================================================================

JopApp::JopApp() {}
JopApp::~JopApp() { shutdown(); }

bool JopApp::init(HINSTANCE inst, const std::wstring& dir, std::wstring* err) {
    hInst = inst;
    dataDir = dir;
    util::setLogPath(util::joinPath(dataDir, L"jopxp.log"));
    std::wstring e;
    if (!store.open(dataDir, &e)) { if (err) *err = e; return false; }
    store.seedIfEmpty();
    loadSettings();
    if (!registerClasses()) { if (err) *err = L"Cannot register window classes."; return false; }
    createWindows();
    if (!hwnd) { if (err) *err = L"Cannot create the main window."; return false; }
    loadFonts();
    applyFonts();
    setSyncStatusFromStore();
    if (restoreSelection) {
        std::wstring lv = store.getSetting(L"ui.lastView", L"all");
        std::wstring ln = store.getSetting(L"ui.lastNote", L"");
        if (util::startsWith(lv, L"folder:")) {
            std::wstring id = lv.substr(7);
            if (!store.folder(id).id.empty()) { view = ViewKind::Folder; viewArg = id; }
        } else if (util::startsWith(lv, L"tag:")) {
            std::wstring id = lv.substr(4);
            if (!store.tag(id).id.empty()) { view = ViewKind::Tag; viewArg = id; }
        }
        if (!ln.empty() && !store.note(ln).id.empty()) currentNoteId = ln;
    }
    refreshAll(true, true);
    layoutChildren();
    UpdateWindow(hwnd);
    return true;
}

void JopApp::shutdown() {
    if (syncThread.joinable()) {
        if (syncCancel) syncCancel->store(true);
        syncThread.join();
    }
    unloadFonts();
    if (hfTitle) { DeleteObject(hfTitle); hfTitle = nullptr; }
    if (hfSearch) { DeleteObject(hfSearch); hfSearch = nullptr; }
    if (hfControl) { DeleteObject(hfControl); hfControl = nullptr; }
    if (hfEditor) { DeleteObject(hfEditor); hfEditor = nullptr; }
    if (brushWhite) { DeleteObject(brushWhite); brushWhite = nullptr; }
    if (brushSearch) { DeleteObject(brushSearch); brushSearch = nullptr; }
    if (brushPanel) { DeleteObject(brushPanel); brushPanel = nullptr; }
    store.close();
}

bool JopApp::registerClasses() {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    wc.hbrBackground = nullptr;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"JopXPPlaceholder";
    // Main window class is registered in main.cpp (needs the window procedure).
    wc.lpfnWndProc = SidebarSubclass;
    wc.lpszClassName = L"JopXPSidebar";
    if (!RegisterClassExW(&wc)) { DWORD e = GetLastError(); if (e != ERROR_CLASS_ALREADY_EXISTS) return false; }
    return true;
}

void JopApp::loadSettings() {
    layoutMode = store.getIntSetting(L"editor.layout", 1);
    if (layoutMode == 2) layoutMode = 3; // old Viewer-only setting becomes WYSIWYG
    if (layoutMode != 0 && layoutMode != 1 && layoutMode != 3) layoutMode = 1;
    customSidebarWidth = store.getIntSetting(L"ui.sidebarWidth", 0);
    if (customSidebarWidth > 0) customSidebarWidth = std::max(140, std::min(420, customSidebarWidth));
    customListWidth = store.getIntSetting(L"ui.listWidth", 0);
    if (customListWidth > 0) customListWidth = std::max(180, std::min(520, customListWidth));
    int sr = store.getIntSetting(L"editor.splitRatio", 50);
    splitRatio = std::max(28, std::min(72, sr)) / 100.0;
    editorFontSize = std::max(8, std::min(24, store.getIntSetting(L"editor.fontSize", 11)));
    previewFontSize = std::max(8, std::min(20, store.getIntSetting(L"editor.previewFontSize", 10)));
    confirmDelete = store.getIntSetting(L"ui.confirmDelete", 1) != 0;
    restoreSelection = store.getIntSetting(L"ui.restoreSelection", 1) != 0;
    showCounts = store.getIntSetting(L"ui.showCounts", 1) != 0;
    sortBy = store.getSetting(L"ui.sortBy", L"updated");
    sortDesc = store.getIntSetting(L"ui.sortDesc", 1) != 0;
    sidebarCollapsed = store.getIntSetting(L"ui.sidebarCollapsed", 0) != 0;
    listCollapsed = store.getIntSetting(L"ui.listCollapsed", 0) != 0;
    darkMode = store.getIntSetting(L"ui.darkMode", 0) != 0;
    g_darkMode = darkMode;
    distractionFreeColor = store.getIntSetting(L"ui.distractionFreeColor", 1);
    if (distractionFreeColor < 0 || distractionFreeColor >= kDfColorCount) distractionFreeColor = 1;
}

void JopApp::createWindows() {
    richEditClass.clear();
    if (LoadLibraryW(L"Msftedit.dll")) richEditClass = L"RICHEDIT50W";
    if (richEditClass.empty()) {
        if (LoadLibraryW(L"Riched20.dll")) richEditClass = L"RichEdit20W";
        else richEditClass = L"EDIT";
    }

    int sw = 1280, sh = 820, sx = -1, sy = -1;
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int maxW = wa.right - wa.left, maxH = wa.bottom - wa.top;
    sw = std::min(sw, maxW - 20); sh = std::min(sh, maxH - 30);
    std::wstring place = store.getSetting(L"ui.window", L"");
    if (!place.empty()) {
        int px = 0, py = 0, pw = 0, ph = 0;
        if (swscanf(place.c_str(), L"%d,%d,%d,%d", &px, &py, &pw, &ph) == 4 && pw >= 720 && ph >= 500) {
            if (px >= wa.left - 20 && py >= wa.top - 10 && px + pw <= wa.right + 40 && py + ph <= wa.bottom + 40) {
                sx = px; sy = py; sw = std::min(pw, maxW); sh = std::min(ph, maxH);
            }
        }
    }
    if (sx < 0) { sx = wa.left + (maxW - sw) / 2; sy = wa.top + (maxH - sh) / 2; }
    if (sx < wa.left) sx = wa.left;
    if (sy < wa.top) sy = wa.top;

    hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"JopXPMain", L"JopXP", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           sx, sy, sw, sh, nullptr, nullptr, hInst, this);
    if (!hwnd) return;
    if (HMENU menu = buildMainMenu()) SetMenu(hwnd, menu);

    HICON big = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    HICON small = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);

    sidebar = CreateWindowExW(0, L"JopXPSidebar", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, hwnd, nullptr, hInst, nullptr);
    SetPropW(sidebar, L"jopxp.app", this);

    noteList = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPSIBLINGS | LBS_OWNERDRAWFIXED | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                               0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_NOTELIST, hInst, nullptr);
    SetPropW(noteList, L"jopxp.app", this);
    SendMessageW(noteList, LB_SETITEMHEIGHT, 0, 96);
    g_origListProc = (WNDPROC)SetWindowLongPtrW(noteList, GWLP_WNDPROC, (LONG_PTR)NoteListSubclass);

    titleEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
                                0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_TITLE, hInst, nullptr);
    SetPropW(titleEdit, L"jopxp.app", this);
    SendMessageW(titleEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Untitled");
    g_origTitleProc = (WNDPROC)SetWindowLongPtrW(titleEdit, GWLP_WNDPROC, (LONG_PTR)TitleSubclass);

    searchEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | ES_LEFT | ES_AUTOHSCROLL,
                                 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_SEARCH, hInst, nullptr);
    SetPropW(searchEdit, L"jopxp.app", this);
    SendMessageW(searchEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search notes... (Ctrl+F)");
    g_origSearchProc = (WNDPROC)SetWindowLongPtrW(searchEdit, GWLP_WNDPROC, (LONG_PTR)SearchSubclass);

    DWORD editStyle = WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPSIBLINGS | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL | ES_WANTRETURN | ES_LEFT;
    editor = CreateWindowExW(0, richEditClass.c_str(), L"", editStyle, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_EDITOR, hInst, nullptr);
    if (editor) {
        SendMessageW(editor, EM_SETBKGNDCOLOR, 0, (LPARAM)CL_WHITE);
        SendMessageW(editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
        SendMessageW(editor, EM_SETEVENTMASK, 0, ENM_CHANGE);
        SendMessageW(editor, EM_EXLIMITTEXT, 0, 0x7FFFFFF0);
        SetPropW(editor, L"jopxp.app", this);
        g_origEditorProc = (WNDPROC)SetWindowLongPtrW(editor, GWLP_WNDPROC, (LONG_PTR)EditorSubclass);
    }
    preview = CreateWindowExW(0, richEditClass.c_str(), L"", editStyle, 0, 0, 10, 10, hwnd, (HMENU)999, hInst, nullptr);
    if (preview) {
        ui::attachRichEditImageStorage(preview);
        SendMessageW(preview, EM_SETBKGNDCOLOR, 0, (LPARAM)CL_WHITE);
        SendMessageW(preview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(6, 8));
        SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK | (layoutMode == 3 ? ENM_CHANGE : 0));
        SendMessageW(preview, EM_SETREADONLY, TRUE, 0);
        SetPropW(preview, L"jopxp.app", this);
        g_origPreviewProc = (WNDPROC)SetWindowLongPtrW(preview, GWLP_WNDPROC, (LONG_PTR)PreviewSubclass);
    }

    brushWhite = CreateSolidBrush(CL_WHITE);
    brushSearch = CreateSolidBrush(CL_INPUT);
    brushPanel = CreateSolidBrush(CL_SIDEBAR);

    SetTimer(hwnd, TIMER_MINUTE, 60000, nullptr);
}

// Needed by init/createWindows: definitions placed below include the real header.
// ============================================================================
// Fonts and settings
// ============================================================================

void JopApp::loadFonts() {
    Gdiplus::FontFamily probe(L"Segoe UI");
    if (probe.IsAvailable()) ffUI = new Gdiplus::FontFamily(L"Segoe UI");
    else ffUI = new Gdiplus::FontFamily(L"Tahoma");

    Gdiplus::FontFamily italicFamily(L"Georgia");
    const Gdiplus::FontFamily* ital = italicFamily.IsAvailable() ? &italicFamily : ffUI;
    Gdiplus::FontFamily monoFamily(L"Consolas");
    const Gdiplus::FontFamily* mono = monoFamily.IsAvailable() ? &monoFamily : nullptr;

    fTiny = new Font(ffUI, 10.5f, FontStyleRegular, UnitPixel);
    fSmall = new Font(ffUI, 12.0f, FontStyleRegular, UnitPixel);
    fSmallBold = new Font(ffUI, 12.0f, FontStyleBold, UnitPixel);
    fBody = new Font(ffUI, 13.0f, FontStyleRegular, UnitPixel);
    fBodyBold = new Font(ffUI, 13.0f, FontStyleBold, UnitPixel);
    fTitle = new Font(ffUI, 15.0f, FontStyleBold, UnitPixel);
    fNoteTitle = new Font(ffUI, 14.0f, FontStyleBold, UnitPixel);
    fH1 = new Font(ffUI, 19.0f, FontStyleBold, UnitPixel);
    fH2 = new Font(ffUI, 16.0f, FontStyleBold, UnitPixel);
    fLogo = new Font(ffUI, 18.0f, FontStyleBold, UnitPixel);
    fItalic = new Font(ital, 13.5f, FontStyleItalic, UnitPixel);
    fQuote = new Font(ital, 22.0f, FontStyleBold, UnitPixel);
    if (mono) fMono = new Font(mono, 10.5f, FontStyleRegular, UnitPixel);
    else fMono = new Font(L"Courier New", 10.5f, FontStyleRegular, UnitPixel);

    hfTitle = ui::makeFont(18, true);
    hfSearch = ui::makeFont(10, false);
    hfControl = ui::makeFont(9, false);
    if (titleEdit) SendMessageW(titleEdit, WM_SETFONT, (WPARAM)hfTitle, TRUE);
    if (searchEdit) SendMessageW(searchEdit, WM_SETFONT, (WPARAM)hfSearch, TRUE);
}

void JopApp::unloadFonts() {
    auto del = [](Gdiplus::Font*& f) { delete f; f = nullptr; };
    del(fTiny); del(fSmall); del(fSmallBold); del(fBody); del(fBodyBold); del(fTitle); del(fNoteTitle);
    del(fH1); del(fH2); del(fLogo); del(fItalic); del(fQuote); del(fMono);
    delete ffUI; ffUI = nullptr;
}

void JopApp::applyFonts() {
    if (hfEditor) { DeleteObject(hfEditor); hfEditor = nullptr; }
    if (editor) {
        HDC dc = GetDC(editor);
        int dpi = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(editor, dc);
        LOGFONTW lf = {};
        lf.lfHeight = -MulDiv(editorFontSize, dpi, 72);
        lf.lfWeight = FW_NORMAL;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcscpy(lf.lfFaceName, L"Consolas");
        HFONT test = CreateFontIndirectW(&lf);
        HDC hdc = GetDC(nullptr);
        HFONT old = (HFONT)SelectObject(hdc, test);
        wchar_t face[LF_FACESIZE] = {};
        GetTextFaceW(hdc, LF_FACESIZE, face);
        SelectObject(hdc, old);
        ReleaseDC(nullptr, hdc);
        DeleteObject(test);
        if (_wcsicmp(face, L"Consolas") != 0) wcscpy(lf.lfFaceName, L"Courier New");
        hfEditor = CreateFontIndirectW(&lf);
        SendMessageW(editor, WM_SETFONT, (WPARAM)hfEditor, TRUE);
    }
}

void JopApp::zoomView(int step) {
    bool doEditor = (layoutMode == 0 || layoutMode == 1);
    bool doPreview = (layoutMode == 1 || layoutMode == 3);
    if (dirty && hasNote && !commitEditor(false)) return;
    int newEditor = editorFontSize;
    int newPreview = previewFontSize;
    if (doEditor) newEditor = (step == 0) ? 11 : std::max(8, std::min(24, editorFontSize + step));
    if (doPreview) newPreview = (step == 0) ? 10 : std::max(8, std::min(20, previewFontSize + step));
    if (newEditor != editorFontSize) {
        editorFontSize = newEditor;
        store.setIntSetting(L"editor.fontSize", editorFontSize);
    }
    if (newPreview != previewFontSize) {
        previewFontSize = newPreview;
        store.setIntSetting(L"editor.previewFontSize", previewFontSize);
    }
    if (doEditor) applyFonts();
    if (doPreview && hasNote) {
        lastRenderedRtf.clear();
        previewDirty = true;
        renderPreview();
    }
    layoutChildren();
    if (editor) InvalidateRect(editor, nullptr, FALSE);
    if (preview) InvalidateRect(preview, nullptr, FALSE);
    InvalidateRect(hwnd, nullptr, FALSE);
    std::wstring msg;
    if (layoutMode == 3) msg = util::format(L"WYSIWYG zoom: %d pt", previewFontSize);
    else if (layoutMode == 0) msg = util::format(L"Editor zoom: %d pt", editorFontSize);
    else msg = util::format(L"Split zoom: editor %d pt, preview %d pt", editorFontSize, previewFontSize);
    showToast(msg, 1400);
}

void JopApp::applyEditorColors() {
    if (!editor) return;
    SendMessageW(editor, EM_SETBKGNDCOLOR, 0, (LPARAM)CL_WHITE);
    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    cf.crTextColor = CL_TEXT;
    SendMessageW(editor, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
    SendMessageW(editor, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
}

COLORREF JopApp::distractionFreeBackground() const {
    if (distractionFreeColor > 0 && distractionFreeColor < kDfColorCount) return kDfColors[distractionFreeColor].rgb;
    return darkMode ? RGB(24, 26, 31) : RGB(238, 240, 244);
}

void JopApp::setDistractionFreeColor(int index) {
    if (index < 0 || index >= kDfColorCount) index = 1;
    distractionFreeColor = index;
    store.setIntSetting(L"ui.distractionFreeColor", index);
    if (hwnd) InvalidateRect(hwnd, nullptr, TRUE);
}

void JopApp::applyTheme() {
    g_darkMode = darkMode;
    if (brushWhite) { DeleteObject(brushWhite); brushWhite = nullptr; }
    if (brushSearch) { DeleteObject(brushSearch); brushSearch = nullptr; }
    if (brushPanel) { DeleteObject(brushPanel); brushPanel = nullptr; }
    brushWhite = CreateSolidBrush(CL_WHITE);
    brushSearch = CreateSolidBrush(CL_INPUT);
    brushPanel = CreateSolidBrush(CL_SIDEBAR);
    bool wasLoading = loading;
    loading = true;
    applyEditorColors();
    loading = wasLoading;
    if (preview) SendMessageW(preview, EM_SETBKGNDCOLOR, 0, (LPARAM)CL_WHITE);
    if (searchEdit) {
        SendMessageW(searchEdit, EM_SETCUEBANNER, darkMode ? FALSE : TRUE, (LPARAM)L"Search notes... (Ctrl+F)");
        RedrawWindow(searchEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }
    if (titleEdit) {
        SendMessageW(titleEdit, EM_SETCUEBANNER, darkMode ? FALSE : TRUE, (LPARAM)L"Untitled");
        RedrawWindow(titleEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }
    if (sidebar) RedrawWindow(sidebar, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    if (noteList) RedrawWindow(noteList, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::toggleDarkMode() {
    darkMode = !darkMode;
    store.setIntSetting(L"ui.darkMode", darkMode ? 1 : 0);
    applyTheme();
    previewDirty = true;
    lastRenderedRtf.clear();
    if (hasNote && layoutMode != 0) renderPreview();
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
    showToast(darkMode ? L"Dark mode is on." : L"Light mode is on.", 1800);
}

void JopApp::applySettings() {
    loadSettings();
    applyTheme();
    applyFonts();
    if (hasNote) { lastRenderedRtf.clear(); previewDirty = true; renderPreview(); }
    refreshSidebar();
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::saveWindowPlacement() {
    if (!hwnd) return;
    WINDOWPLACEMENT wp = { sizeof(wp) };
    if (GetWindowPlacement(hwnd, &wp)) {
        RECT r = wp.rcNormalPosition;
        store.setSetting(L"ui.window", util::format(L"%d,%d,%d,%d", r.left, r.top, r.right - r.left, r.bottom - r.top));
    }
    if (hasNote) store.setSetting(L"ui.lastNote", currentNoteId);
    store.setSetting(L"ui.lastView", view == ViewKind::Folder ? L"folder:" + viewArg : (view == ViewKind::Tag ? L"tag:" + viewArg : L"all"));
}

// ============================================================================
// Layout
// ============================================================================

Layout JopApp::getLayout() const {
    Layout L;
    GetClientRect(hwnd, &L.client);
    int w = L.client.right, h = L.client.bottom;
    L.sidebarCollapsed = sidebarCollapsed;
    L.listCollapsed = listCollapsed;
    L.splitVisible = (layoutMode == 1);

    if (distractionFree) {
        L.topH = 0; L.statusH = 0; L.contentTop = 0; L.contentBottom = h;
        L.sidebarW = 0; L.listW = 0; L.editorX = 0; L.paneW = w;
        L.listHeaderH = 0; L.toolbarH = 0; L.noteHeaderH = 0;
        int outerX = std::max(24, std::min(64, w / 16));
        int outerY = 28;
        int pageW = std::min(std::max(240, w - 2 * outerX), 1040);
        if (pageW > w - 2 * outerX) pageW = std::max(0, w - 2 * outerX);
        int pageX = (w - pageW) / 2;
        int pageBottom = std::max(outerY + 160, h - outerY);
        L.editArea = { pageX, outerY, pageX + pageW, pageBottom };
        const int padX = 32, padTop = 20, padBottom = 20;
        int contentTop = outerY + padTop;
        if (dfToolbarActive()) {
            L.toolbar = { pageX + padX, contentTop, pageX + pageW - padX, contentTop + DF_BAR_H };
            contentTop = L.toolbar.bottom + 8;
        }
        L.titleEdit = { pageX + padX, contentTop, pageX + pageW - padX, contentTop + 34 };
        int surfaceTop = L.titleEdit.bottom + 10;
        int surfaceBottom = std::max(surfaceTop + 60, pageBottom - padBottom);
        int innerL = pageX + padX, innerR = pageX + pageW - padX;
        bool showWarn = (layoutMode == 3 && wysiwygUnsafe);
        if (showWarn) {
            L.wysiwygBanner = { innerL, surfaceTop, innerR, surfaceTop + 46 };
            surfaceTop += 54;
        }
        if (layoutMode == 0) {
            L.editor = { innerL, surfaceTop, innerR, surfaceBottom };
        } else if (layoutMode == 3) {
            L.preview = { innerL, surfaceTop, innerR, surfaceBottom };
        } else {
            int splitX = innerL + (int)((innerR - innerL) * splitRatio);
            int minPane = std::min(160, std::max(40, (innerR - innerL) / 2 - 6));
            splitX = std::max(innerL + minPane, std::min(innerR - minPane, splitX));
            L.splitter = { splitX - 4, surfaceTop, splitX + 4, surfaceBottom };
            L.editor = { innerL, surfaceTop, splitX - 5, surfaceBottom };
            L.preview = { splitX + 5, surfaceTop, innerR, surfaceBottom };
        }
        return L;
    }

    L.topH = 56; L.statusH = 26;
    L.contentTop = L.topH; L.contentBottom = h - L.statusH;
    int defaultSidebar = w >= 1150 ? 210 : (w >= 1024 ? 190 : 180);
    int defaultList = w >= 1150 ? 290 : (w >= 1024 ? 255 : 240);
    int sw = customSidebarWidth > 0 ? customSidebarWidth : defaultSidebar;
    int lw = customListWidth > 0 ? customListWidth : defaultList;
    sw = std::max(140, std::min(420, sw));
    lw = std::max(180, std::min(520, lw));
    const int railW = 34;
    if (L.sidebarCollapsed) sw = railW;
    if (L.listCollapsed) lw = railW;
    if (!L.sidebarCollapsed && !L.listCollapsed) {
        int maxTotal = std::max(320, w - 300);
        if (sw + lw > maxTotal) {
            int over = sw + lw - maxTotal;
            int cut = std::min(over, lw - 180);
            lw -= cut; over -= cut;
            if (over > 0) sw = std::max(140, sw - over);
        }
    } else if (!L.sidebarCollapsed) {
        sw = std::min(sw, std::max(140, w - lw - 300));
    } else {
        lw = std::min(lw, std::max(180, w - sw - 300));
    }
    L.sidebarW = sw;
    L.listW = lw;
    L.editorX = L.sidebarW + L.listW;
    L.paneW = std::max(0, w - L.editorX);
    L.listHeaderH = 54; L.toolbarH = 42; L.noteHeaderH = 86 + L.toolbarH;

    L.topbar = { 0, 0, w, L.topH };
    int searchX = 160;
    int searchW = std::min(440, std::max(170, w - searchX - 300));
    L.searchBox = { searchX, 12, searchX + searchW, 44 };
    L.searchClear = { L.searchBox.right - 30, 17, L.searchBox.right - 8, 39 };
    L.btnNew = { w - 16 - 110, 12, w - 16, 44 };
    L.btnSync = { L.btnNew.left - 42, 12, L.btnNew.left - 10, 44 };

    if (!L.sidebarCollapsed) L.sidebarDivider = { L.sidebarW - 5, L.contentTop, L.sidebarW + 1, L.contentBottom };
    if (!L.listCollapsed) L.listDivider = { L.sidebarW + L.listW - 5, L.contentTop, L.sidebarW + L.listW + 2, L.contentBottom };
    L.sidebar = { 0, L.contentTop, L.sidebarW - 1, L.contentBottom };
    L.listHeader = { L.sidebarW, L.contentTop, L.sidebarW + L.listW - 1, L.contentTop + L.listHeaderH };
    L.listToggle = L.listCollapsed
        ? RECT{ L.sidebarW + 5, L.contentTop + 6, L.sidebarW + 29, L.contentTop + 30 }
        : RECT{ L.sidebarW + L.listW - 36, L.contentTop + 14, L.sidebarW + L.listW - 10, L.contentTop + 40 };
    L.sortButton = { L.sidebarW + L.listW - 142, L.contentTop + 14, L.sidebarW + L.listW - 42, L.contentTop + 42 };
    L.list = { L.sidebarW, L.contentTop + L.listHeaderH, L.sidebarW + L.listW - 1, L.contentBottom };
    L.editorPane = { L.editorX, L.contentTop, w, L.contentBottom };
    L.titleEdit = { L.editorX + 24, L.contentTop + 12, L.editorX + L.paneW - 24 - 112, L.contentTop + 48 };
    L.moreButton = { L.editorX + L.paneW - 24 - 30, L.contentTop + 17, L.editorX + L.paneW - 24, L.contentTop + 45 };
    L.todoButton = { L.moreButton.left - 34, L.contentTop + 17, L.moreButton.left - 4, L.contentTop + 45 };
    L.starButton = { L.todoButton.left - 34, L.contentTop + 17, L.todoButton.left - 4, L.contentTop + 45 };
    L.trashRestore = { L.editorX + L.paneW - 24 - 190, L.contentTop + 17, L.editorX + L.paneW - 24 - 98, L.contentTop + 45 };
    L.trashDelete = { L.editorX + L.paneW - 24 - 90, L.contentTop + 17, L.editorX + L.paneW - 24, L.contentTop + 45 };
    L.tagRow = { L.editorX + 24, L.contentTop + 52, L.editorX + L.paneW - 24, L.contentTop + 78 };
    L.toolbar = { L.editorX, L.contentTop + 86, L.editorX + L.paneW, L.contentTop + L.noteHeaderH };
    L.editArea = { L.editorX, L.contentTop + L.noteHeaderH, L.editorX + L.paneW, L.contentBottom };
    L.status = { 0, L.contentBottom, w, h };
    bool showWarn = (layoutMode == 3 && wysiwygUnsafe);
    if (showWarn) L.wysiwygBanner = { L.editorX, L.editArea.top, L.editorX + L.paneW, L.editArea.top + 46 };

    if (layoutMode == 3) {
        int inset = std::max(20, (L.paneW - 860) / 2);
        int topOff = showWarn ? 58 : 12;
        L.preview = { L.editorX + inset, L.editArea.top + topOff, L.editorX + L.paneW - inset, L.editArea.bottom - 12 };
    } else if (layoutMode == 0) {
        L.editor = { L.editorX + 15, L.editArea.top + 10, L.editorX + L.paneW - 15, L.editArea.bottom - 10 };
    } else {
        int splitX = L.editorX + (int)(L.paneW * splitRatio);
        splitX = std::max(L.editorX + 160, std::min(L.editorX + L.paneW - 160, splitX));
        L.splitter = { splitX - 4, L.editArea.top, splitX + 4, L.editArea.bottom };
        L.editor = { L.editorX + 15, L.editArea.top + 10, splitX - 5, L.editArea.bottom - 10 };
        L.preview = { splitX + 5, L.editArea.top + 14, L.editorX + L.paneW - 10, L.editArea.bottom - 12 };
    }

    if (hasNote && currentNote.deletedTime == 0) {
        L.emptyButton = {};
    } else if (!hasNote && (view == ViewKind::All || view == ViewKind::Folder || view == ViewKind::Favorites || view == ViewKind::Tag || view == ViewKind::Conflicts) && !items.empty()) {
        int bw = 112, bh = 34;
        int cx = L.editorX + L.paneW / 2, cy = L.editArea.top + (L.editArea.bottom - L.editArea.top) / 2;
        L.emptyButton = { cx - bw / 2, cy + 52, cx + bw / 2, cy + 52 + bh };
    } else if (!hasNote && items.empty() && (view == ViewKind::All || view == ViewKind::Folder || view == ViewKind::Favorites || view == ViewKind::Tag || view == ViewKind::Conflicts)) {
        int bw = 112, bh = 34;
        int cx = L.editorX + L.paneW / 2, cy = L.editArea.top + (L.editArea.bottom - L.editArea.top) / 2;
        L.emptyButton = { cx - bw / 2, cy + 52, cx + bw / 2, cy + 52 + bh };
    } else {
        L.emptyButton = {};
    }
    return L;
}

void JopApp::layoutChildren() {
    if (!hwnd) return;
    Layout L = getLayout();
    HDWP hdwp = BeginDeferWindowPos(6);
    auto place = [&](HWND h, const RECT& r, bool show) {
        if (!h) return;
        if (hdwp) hdwp = DeferWindowPos(hdwp, h, nullptr, r.left, r.top, std::max(0, (int)(r.right - r.left)), std::max(0, (int)(r.bottom - r.top)), SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        else SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    bool chrome = !distractionFree;
    place(sidebar, L.sidebar, chrome && L.sidebarW > 0);
    place(noteList, L.list, chrome && !L.listCollapsed);
    bool noteVisible = hasNote && (chrome || distractionFree);
    place(titleEdit, L.titleEdit, noteVisible);
    bool editorVisible = hasNote && (layoutMode == 0 || layoutMode == 1);
    bool previewVisible = hasNote && layoutMode != 0;
    place(editor, L.editor, editorVisible);
    place(preview, L.preview, previewVisible);

    // Search edit sits inside the painted rounded search field.
    RECT se = { L.searchBox.left + 34, L.searchBox.top + 6, L.searchBox.right - 32, L.searchBox.bottom - 6 };
    if (hdwp) hdwp = DeferWindowPos(hdwp, searchEdit, nullptr, se.left, se.top, se.right - se.left, se.bottom - se.top, SWP_NOZORDER | (chrome ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    else SetWindowPos(searchEdit, nullptr, se.left, se.top, se.right - se.left, se.bottom - se.top, SWP_NOZORDER | (chrome ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (hdwp) EndDeferWindowPos(hdwp);

    int sbMax = sidebarMaxScroll(std::max(0, (int)(L.sidebar.bottom - L.sidebar.top)));
    if (sidebarScroll > sbMax) sidebarScroll = sbMax;
    if (sidebarScroll < 0) sidebarScroll = 0;
}

void JopApp::toggleSidebar() {
    sidebarCollapsed = !sidebarCollapsed;
    store.setIntSetting(L"ui.sidebarCollapsed", sidebarCollapsed ? 1 : 0);
    sidebarHover = -1;
    sidebarToggleHover = false;
    if (sidebarCollapsed) sidebarScroll = 0;
    layoutChildren();
    if (sidebar) InvalidateRect(sidebar, nullptr, FALSE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::toggleNoteList() {
    listCollapsed = !listCollapsed;
    store.setIntSetting(L"ui.listCollapsed", listCollapsed ? 1 : 0);
    listHover = -1;
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::setSidebarWidth(int newW) {
    if (sidebarCollapsed || !hwnd) return;
    RECT rc; GetClientRect(hwnd, &rc);
    int w = rc.right;
    int lw = listCollapsed ? 34 : std::max(180, std::min(520, customListWidth > 0 ? customListWidth : (w >= 1150 ? 290 : (w >= 1024 ? 255 : 240))));
    int maxByWindow = std::max(140, w - lw - 300);
    customSidebarWidth = std::max(140, std::min(std::min(420, maxByWindow), newW));
    sidebarHover = -1;
    sidebarToggleHover = false;
    layoutChildren();
    if (sidebar) InvalidateRect(sidebar, nullptr, FALSE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::setListWidth(int newW) {
    if (listCollapsed || !hwnd) return;
    Layout L = getLayout();
    int maxByWindow = std::max(180, (int)L.client.right - L.sidebarW - 300);
    customListWidth = std::max(180, std::min(std::min(520, maxByWindow), newW));
    listHover = -1;
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::setLayoutMode(int mode) {
    if (mode < 0 || mode > 3) return;
    if (mode == layoutMode) return;
    if (layoutMode == 3 && dirty && hasNote && !commitEditor(false)) return;
    if (mode != 3) {
        wysiwygUnsafe = false;
        wysiwygUnsafeReason.clear();
    }
    if (preview) {
        SendMessageW(preview, EM_SETREADONLY, TRUE, 0);
        SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK);
    }
    layoutMode = mode;
    store.setIntSetting(L"editor.layout", mode);
    if (mode == 3 && preview) {
        SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK | ENM_CHANGE);
    }
    layoutChildren();
    if (mode == 0) {
        previewDirty = true;
    } else {
        previewDirty = true;
        renderPreview();
    }
    if (preview) {
        bool editable = (mode == 3 && hasNote && currentNote.deletedTime == 0 && !wysiwygUnsafe);
        SendMessageW(preview, EM_SETREADONLY, editable ? FALSE : TRUE, 0);
        if (mode == 3) {
            SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK | (editable ? ENM_CHANGE : 0));
            wysiwygLastText = getRichDocText(preview);
            SendMessageW(preview, EM_SETMODIFY, FALSE, 0);
            SendMessageW(preview, EM_EMPTYUNDOBUFFER, 0, 0);
            if (wysiwygUnsafe && hasNote && !distractionFree) showToast(L"WYSIWYG editing is off for this note. Use Editor or Split view.", 4200);
            if (hasNote) SetFocus(preview);
        } else if (hasNote) {
            SetFocus(editor);
        }
    }
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::toggleDistractionFree() { setDistractionFree(!distractionFree); }

bool JopApp::dfToolbarActive() const {
    return distractionFree && dfToolbarVisible && hasNote && currentNote.deletedTime == 0;
}

void JopApp::toggleDistractionFreeToolbar() {
    if (!distractionFree || !hasNote || currentNote.deletedTime > 0) return;
    dfToolbarVisible = !dfToolbarVisible;
    layoutChildren();
    InvalidateRect(hwnd, nullptr, TRUE);
}

void JopApp::setDistractionFree(bool on) {
    if (!hwnd || distractionFree == on) return;
    dfToolbarVisible = false;
    if (on) {
        if (dirty && hasNote) commitEditor(false);
        savedPlacement.length = sizeof(savedPlacement);
        hasSavedPlacement = GetWindowPlacement(hwnd, &savedPlacement) != FALSE;
        distractionFree = true;
        SetMenu(hwnd, nullptr);
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(LONG_PTR)WS_OVERLAPPEDWINDOW;
        style |= WS_POPUP | WS_CLIPCHILDREN;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        RECT wa = {};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        SetWindowPos(hwnd, HWND_TOP, wa.left, wa.top, wa.right - wa.left, wa.bottom - wa.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        layoutChildren();
        if (hasNote && layoutMode != 0) renderPreview();
        InvalidateRect(hwnd, nullptr, TRUE);
        if (hasNote) {
            if (layoutMode == 3) SetFocus(preview);
            else SetFocus(editor);
        }
    } else {
        distractionFree = false;
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(LONG_PTR)WS_POPUP;
        style |= WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        if (HMENU menu = buildMainMenu()) SetMenu(hwnd, menu);
        DrawMenuBar(hwnd);
        if (hasSavedPlacement) {
            savedPlacement.length = sizeof(savedPlacement);
            SetWindowPlacement(hwnd, &savedPlacement);
            hasSavedPlacement = false;
        } else {
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        layoutChildren();
        InvalidateRect(hwnd, nullptr, TRUE);
        if (hasNote) {
            if (layoutMode == 3) SetFocus(preview);
            else SetFocus(editor);
        }
    }
}

bool JopApp::backupNow(std::wstring* err) {
    int keep = std::max(1, std::min(50, store.getIntSetting(L"backup.keep", 10)));
    if (!store.backupNow(L"jopxp-backup-", keep, err)) return false;
    store.setSetting(L"backup.last", util::format(L"%lld", (long long)util::nowMs()));
    return true;
}

bool JopApp::backupTick() {
    if (store.getIntSetting(L"backup.auto", 1) == 0) return false;
    int hours = std::max(1, std::min(720, store.getIntSetting(L"backup.intervalHours", 24)));
    int64_t now = util::nowMs();
    int64_t last = _wtoi64(store.getSetting(L"backup.last", L"0").c_str());
    if (last > 0 && now >= last && now - last < (int64_t)hours * 3600000LL) return false;
    int64_t attempt = _wtoi64(store.getSetting(L"backup.lastAttempt", L"0").c_str());
    if (attempt > 0 && now >= attempt && now - attempt < 600000LL) return false;
    store.setSetting(L"backup.lastAttempt", util::format(L"%lld", (long long)now));
    std::wstring err;
    if (!backupNow(&err)) {
        util::logLine(L"Automatic backup failed: " + err);
        return false;
    }
    util::logLine(L"Automatic backup created.");
    return true;
}

bool JopApp::restoreBackupFrom(const std::wstring& path, std::wstring* err) {
    if (dirty && hasNote) commitEditor(false);
    if (!store.restoreBackup(path, err)) return false;
    applySettings();
    refreshAll(true, true);
    layoutChildren();
    updateWindowTitle();
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

// ============================================================================
// Painting helpers / top bar / status
// ============================================================================

void JopApp::paint(HDC hdc) {
    RECT rc; GetClientRect(hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1, w), std::max(1, h));
    HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
    {
        Graphics g(mem);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        if (distractionFree) {
            COLORREF bg = distractionFreeBackground();
            g.Clear(Color(255, GetRValue(bg), GetGValue(bg), GetBValue(bg)));
        } else {
            g.Clear(GC(CL_WHITE));
        }
        Layout L = getLayout();
        if (distractionFree) {
            SolidBrush pageBrush(GC(CL_WHITE));
            g.FillRectangle(&pageBrush, (float)L.editArea.left, (float)L.editArea.top,
                (float)(L.editArea.right - L.editArea.left), (float)(L.editArea.bottom - L.editArea.top));
            paintDfToolbar(g, L);
        } else {
            // Content background and separators.
            SolidBrush sidebarBrush(GC(CL_SIDEBAR));
            SolidBrush borderBrush(GC(CL_BORDER));
            Pen borderPen(GC(CL_BORDER), 1.0f);
            g.FillRectangle(&sidebarBrush, 0, L.contentTop, L.sidebarW, L.contentBottom - L.contentTop);
            g.FillRectangle(&borderBrush, L.sidebarW - 1, L.contentTop, 1, L.contentBottom - L.contentTop);
            g.FillRectangle(&sidebarBrush, L.status.left, L.status.top, w, L.status.bottom - L.status.top);
            g.DrawLine(&borderPen, 0.0f, (float)L.status.top + 0.5f, (float)w, (float)L.status.top + 0.5f);
            // Right border of the note list.
            g.FillRectangle(&borderBrush, L.sidebarW + L.listW - 1, L.contentTop, 1, L.contentBottom - L.contentTop);
            // Small grips show that the left panels can be dragged wider.
            SolidBrush grip(GC(CL_FAINT));
            auto gripDots = [&](int x) {
                int cy = (L.contentTop + L.contentBottom) / 2;
                for (int i = -3; i <= 3; ++i) g.FillRectangle(&grip, x - 1, cy + i * 4 - 1, 2, 2);
            };
            if (!L.sidebarCollapsed) gripDots(L.sidebarW - 1);
            if (!L.listCollapsed) gripDots(L.sidebarW + L.listW - 1);

            paintTopbar(g, L);
            paintListHeader(g, L);
            paintNoteHeader(g, L);
            paintToolbar(g, L);
        }
        if (L.wysiwygBanner.right > L.wysiwygBanner.left) {
            float bx = (float)L.wysiwygBanner.left, by = (float)L.wysiwygBanner.top;
            float bw = (float)(L.wysiwygBanner.right - L.wysiwygBanner.left);
            float bh = (float)(L.wysiwygBanner.bottom - L.wysiwygBanner.top);
            Color warnBgColor = g_darkMode ? Color(255, 92, 66, 20) : Color(255, 255, 243, 205);
            Color warnLineColor = g_darkMode ? Color(255, 180, 120, 30) : Color(255, 235, 196, 120);
            Color warnTextColor = g_darkMode ? Color(255, 253, 230, 138) : Color(255, 122, 79, 0);
            SolidBrush warnBg(warnBgColor);
            Pen warnLine(warnLineColor, 1.0f);
            g.FillRectangle(&warnBg, bx, by, bw, bh);
            g.DrawLine(&warnLine, bx, by + bh - 0.5f, bx + bw, by + bh - 0.5f);
            std::wstring reason = wysiwygUnsafeReason.empty() ? L"complex Markdown" : wysiwygUnsafeReason;
            std::wstring msg = L"WYSIWYG editing is off: this note has " + reason + L".\nUse Editor (Ctrl+1) or Split (Ctrl+2) to edit this note.";
            txt(g, msg, fSmall, RectF(bx + 14.0f, by + 2.0f, bw - 28.0f, bh - 4.0f), warnTextColor, 0, true, true, true, 2);
        }
        if (!hasNote) {
            if (!distractionFree) paintEmpty(g, L);
        } else if (layoutMode == 1) {
            // Splitter line and grip.
            int sx = (L.splitter.left + L.splitter.right) / 2;
            Pen splitPen(GC(CL_BORDER), 1.0f);
            SolidBrush splitBrush(GC(CL_SEP));
            g.DrawLine(&splitPen, (float)sx, (float)L.splitter.top + 6, (float)sx, (float)L.splitter.bottom - 6);
            g.FillRectangle(&splitBrush, sx - 1, L.splitter.top + (L.splitter.bottom - L.splitter.top) / 2 - 14, 2, 28);
        }
        if (!distractionFree) {
            paintStatus(g, L);
            if (!toast.empty() && util::nowMs() < toastUntil) paintToast(g, L);
        }
    }
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void JopApp::paintTopbar(Graphics& g, const Layout& L) {
    int w = L.client.right;
    // Logo tile.
    RectF tile(16, 12, 32, 32);
    fillRound(g, tile, 8.0f, GC(CL_ACCENT));
    // White notebook mark.
    RectF nb(24, 20, 16, 16);
    Pen whiteThick(Color(255, 255, 255), 1.8f);
    Pen whiteThin(Color(255, 255, 255), 1.6f);
    g.DrawRectangle(&whiteThick, nb.X, nb.Y, nb.Width, nb.Height);
    g.DrawLine(&whiteThick, 28.0f, 20.0f, 28.0f, 36.0f);
    g.DrawLine(&whiteThin, 31.0f, 25.0f, 37.0f, 25.0f);
    g.DrawLine(&whiteThin, 31.0f, 29.0f, 37.0f, 29.0f);
    txt(g, L"JopXP", fLogo, RectF(56, 9, 110, 24), GC(CL_TEXT), 0, false, true);
    txt(g, L"JOPLIN-COMPATIBLE NOTES", fTiny, RectF(57, 31, 190, 14), GC(CL_FAINT), 0, true, true);

    // Search field.
    bool searchFocus = (GetFocus() == searchEdit);
    fillRound(g, RectF((float)L.searchBox.left, (float)L.searchBox.top, (float)(L.searchBox.right - L.searchBox.left), 32.0f), 8.0f, GC(CL_INPUT));
    if (searchFocus) strokeRound(g, RectF((float)L.searchBox.left + 0.5f, (float)L.searchBox.top + 0.5f, (float)(L.searchBox.right - L.searchBox.left) - 1.0f, 31.0f), 8.0f, GC(CL_ACCENT, 180), 1.2f);
    iconSearch(g, (float)L.searchBox.left + 17.0f, 28.0f, 6.2f, GC(searchFocus ? CL_ACCENT : CL_MUTED));
    if (!searchText.empty()) {
        RectF cr((float)L.searchClear.left, (float)L.searchClear.top, 22, 22);
        bool hov = mouse.x >= L.searchClear.left && mouse.x < L.searchClear.right && mouse.y >= L.searchClear.top && mouse.y < L.searchClear.bottom;
        if (hov) fillRound(g, cr, 11.0f, GC(CL_BORDER));
        iconX(g, (float)(L.searchClear.left + L.searchClear.right) / 2.0f, 28.0f, 3.6f, GC(CL_MUTED));
    }

    // New note button.
    bool hovNew = PtInRect(&L.btnNew, mouse) != FALSE;
    fillRound(g, RectF((float)L.btnNew.left, (float)L.btnNew.top, 110.0f, 32.0f), 8.0f, GC(hovNew ? CL_ACCENT_DARK : CL_ACCENT));
    iconPlus(g, (float)L.btnNew.left + 17.0f, 28.0f, 4.8f, Color(255, 255, 255), 1.7f);
    txt(g, L"New note", fBodyBold, RectF((float)L.btnNew.left + 29.0f, (float)L.btnNew.top, 74.0f, 32.0f), Color(255, 255, 255), 0, false, true);

    // Sync button.
    RectF syncR((float)L.btnSync.left, (float)L.btnSync.top, 32, 32);
    bool hovSync = PtInRect(&L.btnSync, mouse) != FALSE;
    if (hovSync) fillRound(g, syncR, 8.0f, GC(CL_HOVER));
    iconSync(g, (float)(L.btnSync.left + L.btnSync.right) / 2.0f, 28.0f, 6.5f, GC(syncing ? CL_ACCENT : CL_MUTED), syncing);
    std::wstring target = store.getSetting(L"sync.target", L"none");
    if (target != L"none" && !target.empty()) {
        Color dot = syncing ? GC(CL_ACCENT) : (store.getSetting(L"sync.lastStatus", L"") == L"error" ? GC(CL_DANGER) : (store.getSetting(L"sync.last", L"").empty() ? GC(CL_AMBER) : GC(CL_GREEN)));
        SolidBrush dotBrush(dot);
        g.FillEllipse(&dotBrush, (float)L.btnSync.right - 10.0f, (float)L.btnSync.top + 5.0f, 6.0f, 6.0f);
    }

    // Top bar bottom border.
    Pen topBorder(GC(CL_BORDER), 1.0f);
    g.DrawLine(&topBorder, 0.0f, (float)L.topH - 0.5f, (float)w, (float)L.topH - 0.5f);
}

void JopApp::paintListHeader(Graphics& g, const Layout& L) {
    if (L.listCollapsed) {
        bool hov = PtInRect(&L.listToggle, mouse) != FALSE;
        if (hov) fillRound(g, RectF((float)L.listToggle.left, (float)L.listToggle.top, (float)(L.listToggle.right - L.listToggle.left), (float)(L.listToggle.bottom - L.listToggle.top)), 6.0f, GC(CL_HOVER));
        float cx = (L.listToggle.left + L.listToggle.right) / 2.0f;
        float cy = (L.listToggle.top + L.listToggle.bottom) / 2.0f;
        iconChevronSide(g, cx, cy, 4.0f, false, GC(hov ? CL_ACCENT_DARK : CL_MUTED));
        // Small list icon below the expand button.
        float lx = (L.listHeader.left + L.listHeader.right) / 2.0f;
        float ly = (float)L.listHeader.bottom + 18.0f;
        Pen lp(GC(CL_FAINT), 1.4f);
        g.DrawLine(&lp, lx - 7.0f, ly - 5.0f, lx + 7.0f, ly - 5.0f);
        g.DrawLine(&lp, lx - 7.0f, ly, lx + 7.0f, ly);
        g.DrawLine(&lp, lx - 7.0f, ly + 5.0f, lx + 3.0f, ly + 5.0f);
        return;
    }
    int x = L.sidebarW + 16;
    int y = L.listHeader.top;
    std::wstring title = currentViewTitle();
    txt(g, title, fH2, RectF((float)x, (float)y + 9.0f, (float)std::max(40, L.listW - 170), 24.0f), GC(CL_TEXT), 0, true, true);
    int count = totalNotes;
    std::wstring sub;
    if (view == ViewKind::Search) sub = util::format(L"%d %s for \"%s\"", count, count == 1 ? L"result" : L"results", searchText.c_str());
    else sub = ui::formatCount(count, L"note", L"notes");
    if (view == ViewKind::Trash && count > 0) sub += L"  |  Right-click Trash to empty";
    txt(g, sub, fTiny, RectF((float)x, (float)y + 32.0f, (float)(L.listW - 32), 16.0f), GC(CL_MUTED), 0, true, true);

    // Sort button.
    bool hov = PtInRect(&L.sortButton, mouse) != FALSE;
    if (hov) fillRound(g, RectF((float)L.sortButton.left, (float)L.sortButton.top, (float)(L.sortButton.right - L.sortButton.left), 26.0f), 6.0f, GC(CL_HOVER));
    std::wstring sortLabel = sortBy == L"title" ? L"Title" : (sortBy == L"created" ? L"Created" : L"Updated");
    txt(g, L"Sort: " + sortLabel, fTiny, RectF((float)L.sortButton.left + 6.0f, (float)L.sortButton.top, 80.0f, 26.0f), GC(CL_MUTED), 2, true, true);
    iconChevron(g, (float)L.sortButton.right - 10.0f, (float)L.sortButton.top + 13.0f, 3.2f, true, GC(CL_MUTED));

    // Collapse note list button.
    bool hovToggle = PtInRect(&L.listToggle, mouse) != FALSE;
    if (hovToggle) fillRound(g, RectF((float)L.listToggle.left, (float)L.listToggle.top, (float)(L.listToggle.right - L.listToggle.left), (float)(L.listToggle.bottom - L.listToggle.top)), 6.0f, GC(CL_HOVER));
    float tcx = (L.listToggle.left + L.listToggle.right) / 2.0f;
    float tcy = (L.listToggle.top + L.listToggle.bottom) / 2.0f;
    iconChevronSide(g, tcx, tcy, 4.0f, true, GC(hovToggle ? CL_ACCENT_DARK : CL_MUTED));
}

void JopApp::paintStatus(Graphics& g, const Layout& L) {
    int cy = (L.status.top + L.status.bottom) / 2;
    if (!(toast.empty() || util::nowMs() >= toastUntil)) return; // toast covers the left status area
    std::wstring target = store.getSetting(L"sync.target", L"none");
    std::wstring text = syncStatusText;
    Color dot = GC(CL_FAINT);
    if (syncing) { dot = GC(CL_ACCENT); text = syncProgress.empty() ? L"Syncing..." : syncProgress; }
    else if (target.empty() || target == L"none") { dot = GC(CL_FAINT); text = L"Sync is off"; }
    else if (!text.empty()) {
        std::wstring ls = store.getSetting(L"sync.lastStatus", L"");
        if (ls == L"error") dot = GC(CL_DANGER);
        else if (ls == L"ok") dot = GC(CL_GREEN);
        else dot = GC(CL_AMBER);
    }
    SolidBrush br(dot);
    g.FillEllipse(&br, 12.0f, (float)cy - 3.5f, 7.0f, 7.0f);
    txt(g, text, fTiny, RectF(25, (float)L.status.top, (float)(L.client.right - 280), 26.0f), GC(CL_MUTED), 0, true, true);

    Stats st = store.stats();
    std::wstring right = util::format(L"%d %s  |  %d %s", st.notes, st.notes == 1 ? L"note" : L"notes", st.folders, st.folders == 1 ? L"notebook" : L"notebooks");
    int words = 0;
    if (hasNote) {
        bool inWord = false;
        for (wchar_t c : currentNote.body) {
            bool ws = (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r');
            if (!ws && !inWord) { ++words; inWord = true; }
            else if (ws) inWord = false;
        }
        right += util::format(L"  |  %d %s", words, words == 1 ? L"word" : L"words");
    }
    txt(g, right, fTiny, RectF((float)L.client.right - 330.0f, (float)L.status.top, 318.0f, 26.0f), GC(CL_MUTED), 2, true, true);
}

void JopApp::paintToast(Graphics& g, const Layout& L) {
    if (toast.empty()) return;
    float tw = textW(g, toast, fSmall);
    float maxW = (float)L.client.right - 40.0f;
    float bw = std::min(maxW, tw + 26.0f);
    RectF r(10, (float)L.status.top + 2.0f, bw, 22.0f);
    fillRound(g, r, 6.0f, Color(245, 31, 41, 55));
    txt(g, toast, fSmall, RectF(r.X + 12.0f, r.Y, r.Width - 24.0f, r.Height), Color(255, 255, 255), 0, true, true);
}

// ============================================================================
// Empty states
// ============================================================================

void JopApp::paintEmpty(Graphics& g, const Layout& L) {
    float cx = (float)(L.editorX + L.paneW / 2);
    float cy = (float)(L.editArea.top + (L.editArea.bottom - L.editArea.top) / 2);
    std::wstring head, sub;
    bool showButton = L.emptyButton.right > L.emptyButton.left;
    if (view == ViewKind::Trash) { head = L"Trash is empty"; sub = L"Notes you delete will appear here. You can restore them at any time."; }
    else if (view == ViewKind::Search) { head = L"No notes found"; sub = L"Try different words, or clear the search to see all notes."; }
    else if (view == ViewKind::Conflicts) { head = L"No conflicts"; sub = L"Conflict copies appear here when two devices edit the same note."; }
    else if (view == ViewKind::Favorites) { head = L"No favorites yet"; sub = L"Open a note and click the star to keep it close at hand."; }
    else if (view == ViewKind::Tag) { head = L"No notes with this tag"; sub = L"Open a note and add this tag from the note header."; }
    else { head = L"No notes here yet"; sub = L"Create a note to start writing. Markdown works as you type."; }

    // Soft illustration.
    SolidBrush soft(GC(CL_ACCENT_SOFT));
    g.FillEllipse(&soft, cx - 42.0f, cy - 128.0f, 84.0f, 84.0f);
    iconNotebook(g, RectF(cx - 16.0f, cy - 108.0f, 32.0f, 38.0f), GC(CL_ACCENT), false);
    txt(g, head, fH1, RectF(cx - 280.0f, cy - 28.0f, 560.0f, 32.0f), GC(CL_TEXT), 1, true, true);
    txt(g, sub, fBody, RectF(cx - 270.0f, cy + 6.0f, 540.0f, 40.0f), GC(CL_MUTED), 1, true, false, true, 2);
    if (showButton) {
        bool hov = PtInRect(&L.emptyButton, mouse) != FALSE;
        RectF br((float)L.emptyButton.left, (float)L.emptyButton.top, (float)(L.emptyButton.right - L.emptyButton.left), (float)(L.emptyButton.bottom - L.emptyButton.top));
        fillRound(g, br, 8.0f, GC(hov ? CL_ACCENT_DARK : CL_ACCENT));
        iconPlus(g, br.X + 18.0f, br.Y + br.Height / 2.0f, 4.8f, Color(255, 255, 255), 1.7f);
        txt(g, L"New note", fBodyBold, RectF(br.X + 30.0f, br.Y, br.Width - 38.0f, br.Height), Color(255, 255, 255), 0, false, true);
    }
}

void JopApp::paintEmptyList(HDC dc, const RECT& rc) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(GC(CL_WHITE));
    float cx = (float)(rc.left + (rc.right - rc.left) / 2);
    float cy = (float)(rc.top + (rc.bottom - rc.top) / 2) - 30.0f;
    SolidBrush circleBrush(GC(CL_HOVER));
    g.FillEllipse(&circleBrush, cx - 30.0f, cy - 36.0f, 60.0f, 60.0f);
    iconSimpleDoc(g, cx, cy - 6.0f, GC(CL_FAINT));
    std::wstring head = view == ViewKind::Search ? L"No results" : (view == ViewKind::Trash ? L"Trash is empty" : L"No notes");
    std::wstring sub = view == ViewKind::Search ? L"Check the spelling or try fewer words." : L"Nothing to show in this view.";
    txt(g, head, fTitle, RectF(cx - 120.0f, cy + 32.0f, 240.0f, 24.0f), GC(CL_TEXT), 1, true, true);
    txt(g, sub, fSmall, RectF(cx - 120.0f, cy + 55.0f, 240.0f, 32.0f), GC(CL_MUTED), 1, true, false, true, 2);
}

// ============================================================================
// Sidebar model, painting and events
// ============================================================================

void JopApp::buildSideItems(std::vector<SideItem>& out) const {
    out.clear();
    int y = 8;
    auto header = [&](const std::wstring& t) {
        SideItem h; h.kind = SideItem::HeaderOnly; h.title = t; h.y = y; h.h = 32; out.push_back(h); y += 32;
    };
    auto row = [&](SideItem::Kind k, const std::wstring& id, const std::wstring& t, int count) {
        SideItem r; r.kind = k; r.id = id; r.title = t; r.count = count; r.y = y; r.h = 30; out.push_back(r); y += 30;
    };
    Stats st = store.stats();
    header(L"NOTEBOOKS");
    row(SideItem::All, L"", L"All notes", st.notes);
    row(SideItem::Favorites, L"", L"Favorites", st.favorites);
    if (st.conflicts > 0) row(SideItem::Conflicts, L"", L"Conflicts", st.conflicts);
    row(SideItem::Trash, L"", L"Trash", st.trash);
    y += 6;

    std::map<std::wstring, std::vector<Folder>> children;
    for (const Folder& f : folders) children[f.parentId].push_back(f);
    for (auto& kv : children) std::sort(kv.second.begin(), kv.second.end(), [](const Folder& a, const Folder& b) { return _wcsicmp(a.title.c_str(), b.title.c_str()) < 0; });
    std::set<std::wstring> known;
    for (const Folder& f : folders) known.insert(f.id);
    auto kids = [&](const std::wstring& id) { auto it = children.find(id); return it == children.end() ? std::vector<Folder>() : it->second; };
    std::function<void(const Folder&, int)> walk = [&](const Folder& f, int depth) {
        SideItem r;
        r.kind = SideItem::FolderItem; r.id = f.id; r.title = f.title; r.depth = depth;
        r.count = store.noteCountInFolder(f.id, false);
        r.hasChildren = !kids(f.id).empty();
        r.expanded = collapsed.find(f.id) == collapsed.end();
        r.y = y; r.h = 30; out.push_back(r); y += 30;
        if (r.hasChildren && r.expanded) for (const Folder& c : kids(f.id)) walk(c, depth + 1);
    };
    auto roots = kids(L"");
    for (const Folder& f : folders) if (!f.parentId.empty() && known.find(f.parentId) == known.end()) roots.push_back(f);
    std::sort(roots.begin(), roots.end(), [](const Folder& a, const Folder& b) { return _wcsicmp(a.title.c_str(), b.title.c_str()) < 0; });
    if (roots.empty()) {
        SideItem h; h.kind = SideItem::HeaderOnly; h.id = L"hint"; h.title = L"No notebooks yet"; h.y = y; h.h = 28; out.push_back(h); y += 28;
    } else {
        for (const Folder& f : roots) walk(f, 0);
    }

    y += 8;
    header(L"TAGS");
    auto counts = store.tagCounts();
    std::map<std::wstring, int> cm;
    for (const auto& p : counts) cm[p.first] = p.second;
    if (tags.empty()) {
        SideItem h; h.kind = SideItem::HeaderOnly; h.id = L"hint"; h.title = L"No tags yet"; h.y = y; h.h = 28; out.push_back(h); y += 28;
    } else {
        for (const Tag& t : tags) row(SideItem::TagItem, t.id, t.title, cm[t.id]);
    }
    y += 10;
    SideItem end; end.kind = SideItem::HeaderOnly; end.id = L"end"; end.y = y; end.h = 0; out.push_back(end);
}

int JopApp::sidebarContentHeight() const {
    std::vector<SideItem> list;
    buildSideItems(list);
    if (list.empty()) return 0;
    const SideItem& last = list.back();
    return last.y + last.h + 10;
}

int JopApp::sidebarMaxScroll(int viewH) const {
    return std::max(0, sidebarContentHeight() - viewH);
}

static bool sideItemSelected(const JopApp* app, const SideItem& it) {
    switch (it.kind) {
        case SideItem::All: return app->view == ViewKind::All;
        case SideItem::Favorites: return app->view == ViewKind::Favorites;
        case SideItem::Conflicts: return app->view == ViewKind::Conflicts;
        case SideItem::Trash: return app->view == ViewKind::Trash;
        case SideItem::FolderItem: return app->view == ViewKind::Folder && app->viewArg == it.id;
        case SideItem::TagItem: return app->view == ViewKind::Tag && app->viewArg == it.id;
        default: return false;
    }
}

void JopApp::paintSidebar(HWND h, HDC hdc) {
    RECT rc; GetClientRect(h, &rc);
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1, (int)rc.right), std::max(1, (int)rc.bottom));
    HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
    {
        Graphics g(mem);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(GC(CL_SIDEBAR));
        if (sidebarCollapsed) {
            int rw = rc.right;
            if (sidebarToggleHover) fillRound(g, RectF(4.0f, 6.0f, (float)rw - 8.0f, 26.0f), 6.0f, GC(CL_HOVER));
            iconChevronSide(g, rw / 2.0f, 19.0f, 4.0f, false, GC(sidebarToggleHover ? CL_ACCENT_DARK : CL_MUTED));
            iconNotebook(g, RectF(((float)rw - 16.0f) / 2.0f, 44.0f, 16.0f, 15.0f), GC(CL_MUTED), false);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            return;
        }
        std::vector<SideItem> list;
        buildSideItems(list);
        int w = rc.right, vh = rc.bottom;
        for (size_t i = 0; i < list.size(); ++i) {
            const SideItem& it = list[i];
            int y = it.y - sidebarScroll;
            if (y + it.h < 0) continue;
            if (y > vh) break;
            if (it.kind == SideItem::HeaderOnly) {
                if (it.id == L"hint") {
                    txt(g, it.title, fSmall, RectF(24.0f, (float)y, (float)w - 40.0f, (float)it.h), GC(CL_FAINT), 0, true, true);
                } else {
                    txt(g, it.title, fTiny, RectF(16.0f, (float)y + 6.0f, (float)w - 30.0f, 20.0f), GC(CL_FAINT), 0, true, true);
                }
                continue;
            }
            bool selected = sideItemSelected(this, it);
            bool hover = ((int)i == sidebarHover) && !selected;
            if (selected) fillRound(g, RectF(4, (float)y + 1.0f, (float)w - 8.0f, (float)it.h - 2.0f), 6.0f, GC(CL_ACCENT_SOFT));
            else if (hover) fillRound(g, RectF(4, (float)y + 1.0f, (float)w - 8.0f, (float)it.h - 2.0f), 6.0f, GC(CL_HOVER));
            Color fg = selected ? GC(CL_ACCENT_DARK) : GC(CL_TEXT);
            Color muted = selected ? GC(CL_ACCENT) : GC(CL_MUTED);
            int base = 10;
            if (it.kind == SideItem::FolderItem) {
                base = 10 + it.depth * 14;
                if (it.hasChildren) {
                    bool exp = collapsed.find(it.id) == collapsed.end();
                    iconChevron(g, (float)base + 7.0f, (float)y + 15.0f, 3.4f, exp, muted);
                }
                RectF ib((float)base + 16.0f, (float)y + 8.0f, 16.0f, 15.0f);
                iconNotebook(g, ib, selected ? GC(CL_ACCENT) : (g_darkMode ? Color(255, 120, 150, 190) : Color(255, 96, 125, 170)), true);
                txt(g, it.title, selected ? fBodyBold : fBody, RectF((float)base + 38.0f, (float)y, (float)w - (base + 76), (float)it.h), fg, 0, true, true);
            } else if (it.kind == SideItem::TagItem) {
                txt(g, L"#", fBodyBold, RectF(13.0f, (float)y, 16.0f, (float)it.h), muted, 1, false, true);
                txt(g, it.title, selected ? fBodyBold : fBody, RectF(34.0f, (float)y, (float)w - 72.0f, (float)it.h), fg, 0, true, true);
            } else {
                Color ic = selected ? GC(CL_ACCENT) : GC(CL_MUTED);
                if (it.kind == SideItem::All) iconNotebook(g, RectF(13.0f, (float)y + 8.0f, 17.0f, 15.0f), ic, selected);
                else if (it.kind == SideItem::Favorites) iconStar(g, 22.0f, (float)y + 15.0f, 7.2f, ic, selected);
                else if (it.kind == SideItem::Conflicts) { Pen ringPen(ic, 1.4f); g.DrawEllipse(&ringPen, 15.0f, (float)y + 8.0f, 13.0f, 13.0f); txt(g, L"!", fTiny, RectF(15.0f, (float)y + 8.0f, 13.0f, 13.0f), ic, 1, false, true); }
                else if (it.kind == SideItem::Trash) iconTrash(g, 22.0f, (float)y + 15.0f, 13.0f, ic);
                txt(g, it.title, selected ? fBodyBold : fBody, RectF(38.0f, (float)y, (float)w - 76.0f, (float)it.h), fg, 0, true, true);
            }
            if (showCounts) {
                txt(g, util::format(L"%d", it.count), fTiny, RectF((float)w - 40.0f, (float)y, 26.0f, (float)it.h), selected ? GC(CL_ACCENT_DARK) : GC(CL_FAINT), 2, false, true);
            }
        }
        // Custom scrollbar.
        int contentH = sidebarContentHeight();
        if (contentH > vh) {
            float trackY = 6.0f, trackH = (float)vh - 12.0f;
            SolidBrush trackBrush(g_darkMode ? Color(255, 52, 57, 66) : Color(255, 230, 233, 238));
            g.FillRectangle(&trackBrush, (float)w - 7.0f, trackY, 3.0f, trackH);
            float thumbH = std::max(24.0f, trackH * (float)vh / (float)contentH);
            float maxScroll = (float)std::max(1, contentH - vh);
            float thumbY = trackY + (trackH - thumbH) * (float)sidebarScroll / maxScroll;
            fillRound(g, RectF((float)w - 8.0f, thumbY, 5.0f, thumbH), 2.5f, GC(CL_FAINT));
        }
        // Collapse sidebar button in the header corner.
        RECT tb = { w - 36, 4, w - 8, 34 };
        if (sidebarToggleHover) fillRound(g, RectF((float)tb.left, (float)tb.top, (float)(tb.right - tb.left), (float)(tb.bottom - tb.top)), 6.0f, GC(CL_HOVER));
        iconChevronSide(g, (tb.left + tb.right) / 2.0f, (tb.top + tb.bottom) / 2.0f, 4.0f, true, GC(sidebarToggleHover ? CL_ACCENT_DARK : CL_MUTED));
    }
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void JopApp::onSidebarClick(int x, int y, bool rightButton) {
    RECT wrc; GetClientRect(sidebar, &wrc);
    if (!rightButton) {
        if (sidebarCollapsed || (x >= wrc.right - 36 && x <= wrc.right - 8 && y >= 4 && y <= 34)) {
            toggleSidebar();
            return;
        }
    }
    if (sidebarCollapsed) return;
    std::vector<SideItem> list;
    buildSideItems(list);
    int cy = y + sidebarScroll;
    const SideItem* hit = nullptr;
    for (const auto& it : list) {
        if (it.kind == SideItem::HeaderOnly) continue;
        if (cy >= it.y && cy < it.y + it.h) { hit = &it; break; }
    }
    if (!hit) {
        if (rightButton) return;
        return;
    }
    if (rightButton) {
        SideItem copy = *hit;
        POINT sp; GetCursorPos(&sp);
        showSidebarContextMenu(copy, sp);
        return;
    }
    if (hit->kind == SideItem::FolderItem && hit->hasChildren) {
        int base = 10 + hit->depth * 14;
        if (x >= base - 2 && x <= base + 18) {
            if (collapsed.count(hit->id)) collapsed.erase(hit->id);
            else collapsed.insert(hit->id);
            InvalidateRect(sidebar, nullptr, FALSE);
            return;
        }
    }
    SideItem copy = *hit;
    switch (copy.kind) {
        case SideItem::All: selectView(ViewKind::All); break;
        case SideItem::Favorites: selectView(ViewKind::Favorites); break;
        case SideItem::Conflicts: selectView(ViewKind::Conflicts); break;
        case SideItem::Trash: selectView(ViewKind::Trash); break;
        case SideItem::FolderItem: selectView(ViewKind::Folder, copy.id); break;
        case SideItem::TagItem: selectView(ViewKind::Tag, copy.id); break;
        default: break;
    }
}

void JopApp::onSidebarWheel(int delta) {
    if (sidebarCollapsed) return;
    RECT rc; GetClientRect(sidebar, &rc);
    int maxS = sidebarMaxScroll(rc.bottom);
    sidebarScroll -= (delta / 120) * 60;
    if (sidebarScroll < 0) sidebarScroll = 0;
    if (sidebarScroll > maxS) sidebarScroll = maxS;
    InvalidateRect(sidebar, nullptr, FALSE);
}

void JopApp::showSidebarContextMenu(const SideItem& item, POINT screenPt) {
    HMENU menu = CreatePopupMenu();
    if (item.kind == SideItem::Trash) {
        addMenuItem(menu, CMD_EMPTY_TRASH, L"Empty Trash");
    } else if (item.kind == SideItem::FolderItem) {
        addMenuItem(menu, 8001, L"Open notebook");
        addMenuItem(menu, 8002, L"New subnotebook...");
        addMenuItem(menu, 8003, L"Rename notebook...");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        addMenuItem(menu, 8004, L"Delete notebook");
    } else if (item.kind == SideItem::TagItem) {
        addMenuItem(menu, 8011, L"Open tag");
        addMenuItem(menu, 8012, L"Rename tag...");
        addMenuItem(menu, 8013, L"Delete tag");
    } else {
        addMenuItem(menu, CMD_NEW_NOTE, L"New note");
        addMenuItem(menu, CMD_NEW_NOTEBOOK, L"New notebook...");
        addMenuItem(menu, CMD_NEW_TAG, L"New tag...");
    }
    SetForegroundWindow(hwnd);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd == 0) return;
    if (cmd == 8001) { selectView(ViewKind::Folder, item.id); return; }
    if (cmd == 8002) {
        std::wstring title;
        if (promptText(hwnd, L"New subnotebook", L"Notebook title:", L"", title)) {
            std::wstring id = store.addFolder(title, item.id);
            if (!id.empty()) { collapsed.erase(item.id); refreshSidebar(); selectView(ViewKind::Folder, id); }
        }
        return;
    }
    if (cmd == 8003) {
        std::wstring title = item.title;
        if (promptText(hwnd, L"Rename notebook", L"Notebook title:", item.title, title)) {
            if (store.renameFolder(item.id, title)) { refreshSidebar(); InvalidateRect(hwnd, nullptr, FALSE); if (view == ViewKind::Folder && viewArg == item.id) refreshNoteList(false); }
        }
        return;
    }
    if (cmd == 8004) {
        Folder f = store.folder(item.id);
        if (f.id.empty()) return;
        std::wstring msg = L"Delete notebook \"" + f.title + L"\"?\n\nIts notes will be moved to Trash. Subnotebooks will also be deleted.";
        if (confirmDelete && MessageBoxW(hwnd, msg.c_str(), L"Delete notebook", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        int trashed = 0;
        std::vector<std::wstring> descendants = store.descendantFolders(item.id);
        bool wasInsideFolder = (view == ViewKind::Folder) && (viewArg == item.id);
        if (!wasInsideFolder && view == ViewKind::Folder) {
            for (const auto& d : descendants) if (viewArg == d) { wasInsideFolder = true; break; }
        }
        if (store.deleteFolder(item.id, &trashed)) {
            collapsed.erase(item.id);
            for (const auto& d : descendants) collapsed.erase(d);
            if (wasInsideFolder) { view = ViewKind::All; viewArg.clear(); }
            refreshAll(true, true);
            showToast(trashed > 0 ? L"Notebook deleted. Notes moved to Trash." : L"Notebook deleted.");
        }
        return;
    }
    if (cmd == 8011) { selectView(ViewKind::Tag, item.id); return; }
    if (cmd == 8012) {
        std::wstring title = item.title;
        if (promptText(hwnd, L"Rename tag", L"Tag name:", item.title, title)) {
            if (store.renameTag(item.id, title)) { refreshSidebar(); if (view == ViewKind::Tag && viewArg == item.id) refreshNoteList(false); InvalidateRect(hwnd, nullptr, FALSE); }
        }
        return;
    }
    if (cmd == 8013) {
        std::wstring msg = L"Delete tag \"" + item.title + L"\"?\n\nThe notes stay. They only lose this tag.";
        if (confirmDelete && MessageBoxW(hwnd, msg.c_str(), L"Delete tag", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        if (store.deleteTag(item.id)) {
            if (view == ViewKind::Tag && viewArg == item.id) view = ViewKind::All;
            refreshAll(true, true);
            showToast(L"Tag deleted.");
        }
        return;
    }
    executeCommand(cmd);
}

// ============================================================================
// Note list painting
// ============================================================================

void JopApp::paintNoteRow(HWND h, const DRAWITEMSTRUCT* dis) {
    (void)h;
    if (!dis || dis->itemID == (UINT)-1) return;
    int idx = (int)dis->itemData;
    if (idx < 0 || idx >= (int)items.size()) return;
    const Note& n = items[idx];
    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    bool hover = (idx == listHover) && !selected;
    Graphics g(dis->hDC);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    RectF r((float)dis->rcItem.left, (float)dis->rcItem.top, (float)(dis->rcItem.right - dis->rcItem.left), (float)(dis->rcItem.bottom - dis->rcItem.top));
    SolidBrush whiteBrush(GC(CL_WHITE));
    g.FillRectangle(&whiteBrush, r);
    if (selected) {
        SolidBrush selectBrush(GC(CL_SELECT));
        SolidBrush accentBrush(GC(CL_ACCENT));
        g.FillRectangle(&selectBrush, r);
        g.FillRectangle(&accentBrush, r.X, r.Y, 3.0f, r.Height);
    } else if (hover) {
        SolidBrush hoverBrush(GC(CL_HOVER));
        g.FillRectangle(&hoverBrush, r);
    }
    Pen sepPen(GC(CL_SEP), 1.0f);
    g.DrawLine(&sepPen, r.X + 12.0f, r.GetBottom() - 0.5f, r.GetRight() - 12.0f, r.GetBottom() - 0.5f);

    float x = r.X + 14.0f;
    float right = r.GetRight() - 14.0f;
    float titleX = x;
    if (n.isTodo) {
        iconCheckSquare(g, x, r.Y + 12.0f, 15.0f, n.todoCompleted > 0, true, CL_ACCENT, CL_FAINT);
        titleX = x + 22.0f;
    }
    std::wstring title = util::trim(n.title);
    if (title.empty()) title = L"Untitled";
    Color titleCol = selected ? GC(CL_SELECT_TEXT) : GC(CL_TEXT);
    txt(g, title, fNoteTitle, RectF(titleX, r.Y + 9.0f, right - titleX - 16.0f, 22.0f), titleCol, 0, true, true);

    std::wstring ex = n.body.empty() ? L"No additional text" : md::excerpt(n.body, 240);
    Color selSub = g_darkMode ? Color(255, 203, 213, 225) : Color(255, 71, 93, 122);
    Color exCol = selected ? selSub : GC(CL_MUTED);
    txt(g, ex, fSmall, RectF(x, r.Y + 32.0f, right - x, 34.0f), exCol, 0, true, false, true, 2);

    // Bottom row: time, tags, favorite star.
    std::wstring when = util::relativeTime(n.deletedTime > 0 ? n.deletedTime : n.updated).c_str();
    txt(g, when, fTiny, RectF(x, r.Y + 72.0f, 86.0f, 16.0f), selected ? selSub : GC(CL_FAINT), 0, true, true);
    auto tagsFor = store.tagsForNote(n.id);
    float tagX = x + 90.0f;
    for (size_t i = 0; i < tagsFor.size() && i < 2; ++i) {
        std::wstring t = L"#" + tagsFor[i].title;
        int maxW = (int)(right - tagX - 16.0f);
        if (maxW < 24) break;
        txt(g, t, fTiny, RectF(tagX, r.Y + 72.0f, (float)maxW, 16.0f), selected ? GC(CL_ACCENT_DARK) : GC(CL_ACCENT), 0, true, true);
        float tw = textW(g, t, fTiny);
        if (tw > maxW) break;
        tagX += tw + 8.0f;
        if (i == 0 && tagsFor.size() > 1) {
            // Keep room for the second tag and the star.
            if (right - tagX < 56.0f) break;
        }
    }
    if (n.favorite) iconStar(g, right - 7.0f, r.Y + 79.5f, 6.0f, GC(CL_FAV), true);
}

// ============================================================================
// Note header, toolbar and tag chips
// ============================================================================

std::vector<std::pair<RECT, std::wstring>> JopApp::tagChipRects(const Layout& L, RECT* addRect) const {
    std::vector<std::pair<RECT, std::wstring>> out;
    if (addRect) *addRect = {};
    if (!hasNote) return out;
    HDC dc = GetDC(hwnd);
    Graphics g(dc);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    int x = L.tagRow.left;
    int y = L.tagRow.top - 2;
    int maxX = L.tagRow.right - 20;
    auto tagsFor = store.tagsForNote(currentNote.id);
    for (size_t i = 0; i < tagsFor.size(); ++i) {
        std::wstring label = L"#" + tagsFor[i].title;
        int w = (int)textW(g, label, fTiny) + 18;
        if (w > 130) w = 130;
        if (x + w > maxX) {
            int moreW = 38;
            if (x + moreW <= maxX) { RECT r = { x, y, x + moreW, y + 24 }; if (addRect) *addRect = r; }
            break;
        }
        RECT r = { x, y, x + w, y + 24 };
        out.push_back({ r, tagsFor[i].id });
        x += w + 6;
        if (i + 1 == tagsFor.size()) {
            std::wstring plus = L"+ Add tag";
            int aw = (int)textW(g, plus, fTiny) + 20;
            if (x + aw <= maxX) { RECT ar = { x, y, x + aw, y + 24 }; if (addRect) *addRect = ar; }
        }
    }
    if (tagsFor.empty()) {
        std::wstring plus = L"+ Add tag";
        int aw = (int)textW(g, plus, fTiny) + 20;
        RECT ar = { x, y, x + aw, y + 24 };
        if (addRect) *addRect = ar;
    }
    ReleaseDC(hwnd, dc);
    return out;
}

void JopApp::paintNoteHeader(Graphics& g, const Layout& L) {
    if (!hasNote) return;
    bool trashed = currentNote.deletedTime > 0;
    if (trashed) {
        auto drawBtn = [&](const RECT& r, const std::wstring& label, bool primary) {
            bool hov = PtInRect(&r, mouse) != FALSE;
            RectF rf((float)r.left, (float)r.top, (float)(r.right - r.left), 28.0f);
            if (primary) fillRound(g, rf, 6.0f, GC(hov ? CL_ACCENT_DARK : CL_ACCENT));
            else { fillRound(g, rf, 6.0f, GC(hov ? CL_DANGER_SOFT : CL_WHITE)); strokeRound(g, rf, 6.0f, GC(CL_DANGER, 150), 1.0f); }
            txt(g, label, fSmall, rf, primary ? Color(255, 255, 255) : GC(CL_DANGER), 1, true, true);
        };
        drawBtn(L.trashRestore, L"Restore", true);
        drawBtn(L.trashDelete, L"Delete forever", false);
    } else {
        bool fav = currentNote.favorite;
        bool hovStar = PtInRect(&L.starButton, mouse) != FALSE;
        if (hovStar) fillRound(g, RectF((float)L.starButton.left, (float)L.starButton.top, 30, 28), 6.0f, GC(CL_HOVER));
        iconStar(g, (float)(L.starButton.left + L.starButton.right) / 2.0f, (float)(L.starButton.top + L.starButton.bottom) / 2.0f, 7.6f, fav ? GC(CL_FAV) : GC(fav ? CL_FAV : CL_MUTED), fav);

        bool hovTodo = PtInRect(&L.todoButton, mouse) != FALSE;
        if (hovTodo) fillRound(g, RectF((float)L.todoButton.left, (float)L.todoButton.top, 30, 28), 6.0f, GC(CL_HOVER));
        bool isTodo = currentNote.isTodo;
        bool done = currentNote.todoCompleted > 0;
        Color todoCol = isTodo ? GC(CL_ACCENT) : GC(CL_FAINT);
        iconCheckSquare(g, (float)(L.todoButton.left + L.todoButton.right) / 2.0f - 8.0f, (float)(L.todoButton.top + L.todoButton.bottom) / 2.0f - 8.0f, 16.0f, done, isTodo, CL_ACCENT, CL_FAINT);
        (void)todoCol;

        bool hovMore = PtInRect(&L.moreButton, mouse) != FALSE;
        if (hovMore) fillRound(g, RectF((float)L.moreButton.left, (float)L.moreButton.top, 30, 28), 6.0f, GC(CL_HOVER));
        iconMore(g, (float)(L.moreButton.left + L.moreButton.right) / 2.0f, (float)(L.moreButton.top + L.moreButton.bottom) / 2.0f, GC(CL_MUTED));
    }

    // Tag chips.
    RECT addRect = {};
    auto chips = tagChipRects(L, &addRect);
    for (const auto& ch : chips) {
        RectF cr((float)ch.first.left, (float)ch.first.top, (float)(ch.first.right - ch.first.left), 24.0f);
        bool hov = PtInRect(&ch.first, mouse) != FALSE;
        fillRound(g, cr, 12.0f, GC(hov ? CL_ACCENT_SOFT : CL_CHIP));
        std::wstring tagTitle;
        Tag t = store.tag(ch.second);
        tagTitle = L"#" + t.title;
        txt(g, tagTitle, fTiny, RectF(cr.X + 9.0f, cr.Y, cr.Width - 16.0f, cr.Height), GC(CL_ACCENT_DARK), 0, true, true);
    }
    if (addRect.right > addRect.left) {
        int aw = (int)(addRect.right - addRect.left);
        RectF ar((float)addRect.left, (float)addRect.top, (float)aw, 24.0f);
        bool hov = PtInRect(&addRect, mouse) != FALSE;
        strokeRound(g, ar, 12.0f, GC(hov ? CL_ACCENT : CL_BORDER, 255), 1.0f);
        txt(g, aw >= 54 ? L"+ Add tag" : L"+", fTiny, ar, GC(hov ? CL_ACCENT_DARK : CL_MUTED), 1, true, true);
    }
    if (trashed) {
        txt(g, L"In Trash - read only", fTiny, RectF((float)L.tagRow.right - 180.0f, (float)L.tagRow.top, 180.0f, 24.0f), GC(CL_AMBER), 2, true, true);
    }
    // Divider above toolbar.
    Pen headerSep(GC(CL_SEP), 1.0f);
    g.DrawLine(&headerSep, (float)L.editorX, (float)(L.toolbar.top - 0.5f), (float)(L.editorX + L.paneW), (float)(L.toolbar.top - 0.5f));
}

void JopApp::paintFormatIcons(Graphics& g, int x, int y, int count, bool enabled) {
    for (int i = 0; i < count; ++i) {
        RECT r = formatIconRect(x, y, i);
        bool hov = enabled && PtInRect(&r, mouse) != FALSE;
        if (hov) fillRound(g, RectF((float)r.left, (float)r.top, (float)FMT_BTN, (float)FMT_BTN), 6.0f, GC(CL_HOVER));
        Color c = !enabled ? GC(CL_FAINT, 150) : GC(hov ? CL_ACCENT_DARK : CL_TEXT);
        float cx = (float)r.left + FMT_BTN / 2.0f, cy = (float)r.top + FMT_BTN / 2.0f;
        switch (i) {
            case 0: txt(g, L"B", fBodyBold, RectF((float)r.left, (float)r.top, (float)FMT_BTN, (float)FMT_BTN), c, 1, false, true); break;
            case 1: txt(g, L"I", fItalic, RectF((float)r.left, (float)r.top, (float)FMT_BTN, (float)FMT_BTN), c, 1, false, true); break;
            case 2: {
                txt(g, L"S", fBodyBold, RectF((float)r.left, (float)r.top - 1.0f, (float)FMT_BTN, (float)FMT_BTN), c, 1, false, true);
                Pen strikePen(c, 1.4f);
                g.DrawLine(&strikePen, cx - 5.0f, cy + 1.0f, cx + 5.0f, cy + 1.0f);
                break;
            }
            case 3: txt(g, L"</>", fMono, RectF((float)r.left, (float)r.top, (float)FMT_BTN, (float)FMT_BTN), c, 1, false, true); break;
            case 4: {
                Pen bp(c, 1.3f);
                g.DrawRectangle(&bp, cx - 9.0f, cy - 8.0f, 18.0f, 16.0f);
                Pen lp(c, 1.2f);
                g.DrawLine(&lp, cx - 5.0f, cy - 3.0f, cx + 5.0f, cy - 3.0f);
                g.DrawLine(&lp, cx - 5.0f, cy + 1.0f, cx + 2.0f, cy + 1.0f);
                g.DrawLine(&lp, cx - 5.0f, cy + 5.0f, cx + 5.0f, cy + 5.0f);
                break;
            }
            case 5: txt(g, L"\u201C", fQuote, RectF((float)r.left + 1.0f, (float)r.top - 6.0f, (float)FMT_BTN, (float)FMT_BTN), c, 1, false, true); break;
            case 6: iconBulletList(g, cx, cy, c); break;
            case 7: iconNumberList(g, cx + 1.0f, cy, c, fTiny); break;
            case 8: iconCheckSquare(g, cx - 7.5f, cy - 7.5f, 15.0f, false, true, CL_ACCENT, CL_MUTED); break;
            case 9: iconLink(g, cx, cy, c); break;
            case 10: iconPaperclip(g, cx, cy, c); break;
            case 11: iconStar(g, cx, cy, 7.2f, c, false); break;
        }
    }
}

void JopApp::paintDfToolbar(Graphics& g, const Layout& L) {
    if (!dfToolbarActive() || L.toolbar.right <= L.toolbar.left) return;
    RECT bar = dfToolbarBarRect(L);
    RectF barF((float)bar.left, (float)bar.top, (float)(bar.right - bar.left), (float)(bar.bottom - bar.top));
    fillRound(g, barF, 8.0f, GC(CL_SIDEBAR));
    strokeRound(g, barF, 8.0f, GC(CL_BORDER), 1.0f);
    paintFormatIcons(g, bar.left + DF_BAR_PAD, bar.top + (DF_BAR_H - FMT_BTN) / 2, DF_FMT_COUNT, true);
}

bool JopApp::handleFormatBarClick(int x, int y) {
    if (!hasNote || currentNote.deletedTime > 0) return false;
    Layout L = getLayout();
    if (L.toolbar.right <= L.toolbar.left) return false;
    POINT pt = { x, y };
    int bx, by, count;
    if (distractionFree) {
        if (!dfToolbarActive()) return false;
        RECT bar = dfToolbarBarRect(L);
        if (!PtInRect(&bar, pt)) return false;
        bx = bar.left + DF_BAR_PAD;
        by = bar.top + (DF_BAR_H - FMT_BTN) / 2;
        count = DF_FMT_COUNT;
    } else {
        bx = L.editorX + 16;
        by = L.toolbar.top + 7;
        count = 12;
    }
    static const int cmds[12] = { CMD_FORMAT_BOLD, CMD_FORMAT_ITALIC, CMD_FORMAT_STRIKE, CMD_FORMAT_CODE, CMD_FORMAT_CODE_BLOCK,
                                  CMD_FORMAT_QUOTE, CMD_FORMAT_BULLETS, CMD_FORMAT_NUMBERS, CMD_FORMAT_TODO, CMD_FORMAT_LINK, CMD_ATTACH_FILE, CMD_TOGGLE_FAVORITE };
    for (int i = 0; i < count; ++i) {
        RECT r = formatIconRect(bx, by, i);
        if (PtInRect(&r, pt)) { executeCommand(cmds[i]); return true; }
    }
    return distractionFree;
}

void JopApp::paintToolbar(Graphics& g, const Layout& L) {
    if (!hasNote) return;
    bool trashed = currentNote.deletedTime > 0;
    int y = L.toolbar.top + 7;
    int x = L.editorX + 16;
    int count = 12;
    paintFormatIcons(g, x, y, count, !trashed);
    // Segmented layout switch on the right.
    int segW = 56, segH = 28;
    int segX = L.editorX + L.paneW - 16 - segW * 3;
    int segY = y;
    if (segX > x + count * (FMT_BTN + FMT_GAP) + 8) {
        fillRound(g, RectF((float)segX, (float)segY, (float)(segW * 3), (float)segH), 7.0f, GC(CL_INPUT));
        const wchar_t* labels[3] = { L"Editor", L"Split", L"WYSIWYG" };
        static const int modes[3] = { 0, 1, 3 };
        for (int i = 0; i < 3; ++i) {
            RECT r = { segX + i * segW, segY, segX + (i + 1) * segW, segY + segH };
            bool active = layoutMode == modes[i];
            bool hov = PtInRect(&r, mouse) != FALSE;
            if (active) fillRound(g, RectF((float)r.left + 2.0f, (float)r.top + 2.0f, (float)segW - 4.0f, (float)segH - 4.0f), 5.5f, g_darkMode ? Color(255, 52, 58, 70) : Color(255, 255, 255));
            else if (hov) fillRound(g, RectF((float)r.left + 2.0f, (float)r.top + 2.0f, (float)segW - 4.0f, (float)segH - 4.0f), 5.5f, GC(CL_HOVER));
            txt(g, labels[i], fTiny, RectF((float)r.left, (float)r.top, (float)segW, (float)segH), active ? GC(CL_ACCENT_DARK) : GC(CL_MUTED), 1, true, true);
        }
    }
}

// ============================================================================
// Query and view management
// ============================================================================

NoteQuery JopApp::currentQuery() const {
    NoteQuery q;
    switch (view) {
        case ViewKind::All: q.scope = NoteQuery::All; break;
        case ViewKind::Folder: q.scope = NoteQuery::Folder; q.arg = viewArg; break;
        case ViewKind::Tag: q.scope = NoteQuery::Tag; q.arg = viewArg; break;
        case ViewKind::Favorites: q.scope = NoteQuery::Favorites; break;
        case ViewKind::Conflicts: q.scope = NoteQuery::Conflicts; break;
        case ViewKind::Trash: q.scope = NoteQuery::Trash; break;
        case ViewKind::Search: q.scope = NoteQuery::Search; q.arg = searchText; break;
    }
    q.sort = sortBy;
    q.desc = sortDesc;
    return q;
}

std::wstring JopApp::currentViewTitle() const {
    switch (view) {
        case ViewKind::All: return L"All notes";
        case ViewKind::Favorites: return L"Favorites";
        case ViewKind::Conflicts: return L"Conflicts";
        case ViewKind::Trash: return L"Trash";
        case ViewKind::Search: return L"Search";
        case ViewKind::Folder: { Folder f = store.folder(viewArg); return f.id.empty() ? L"Notebook" : f.title; }
        case ViewKind::Tag: { Tag t = store.tag(viewArg); return t.id.empty() ? L"Tag" : L"#" + t.title; }
    }
    return L"Notes";
}

void JopApp::refreshSidebar() {
    folders = store.folders();
    tags = store.tags();
    if (sidebar) InvalidateRect(sidebar, nullptr, FALSE);
}

void JopApp::refreshAll(bool keepNote, bool reloadCurrent) {
    if (dirty && hasNote) commitEditor(false);
    if (!keepNote) currentNoteId.clear();
    refreshSidebar();
    refreshNoteList(reloadCurrent);
}

void JopApp::refreshNoteList(bool reloadCurrent) {
    if (!noteList) return;
    const int pageSize = 100;
    items = store.notes(currentQuery(), pageSize, 0);
    totalNotes = store.countNotes(currentQuery());
    SendMessageW(noteList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(noteList, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < items.size(); ++i) {
        SendMessageW(noteList, LB_ADDSTRING, 0, (LPARAM)(INT_PTR)i);
    }
    int select = -1;
    for (size_t i = 0; i < items.size(); ++i) if (items[i].id == currentNoteId) { select = (int)i; break; }
    if (select < 0 && !items.empty()) select = 0;
    if (select >= 0) {
        SendMessageW(noteList, LB_SETCURSEL, select, 0);
        if (select > 0) SendMessageW(noteList, LB_SETTOPINDEX, select - 1, 0);
    } else {
        SendMessageW(noteList, LB_SETCURSEL, (WPARAM)-1, 0);
    }
    SendMessageW(noteList, WM_SETREDRAW, TRUE, 0);
    listHover = -1;
    InvalidateRect(noteList, nullptr, TRUE);

    if (select >= 0) {
        const Note& n = items[select];
        if (n.id != currentNoteId || reloadCurrent || !hasNote) loadNote(n.id);
        else { updateWindowTitle(); InvalidateRect(hwnd, nullptr, FALSE); }
    } else {
        clearSelectedNote();
    }
    updateWindowTitle();
}

void JopApp::loadMoreNotes() {
    if (!noteList) return;
    if ((int)items.size() >= totalNotes || items.empty()) return;
    const int pageSize = 100;
    std::vector<Note> more = store.notes(currentQuery(), pageSize, (int)items.size());
    if (more.empty()) {
        totalNotes = (int)items.size();
        return;
    }
    SendMessageW(noteList, WM_SETREDRAW, FALSE, 0);
    for (const Note& n : more) {
        int index = (int)items.size();
        items.push_back(n);
        SendMessageW(noteList, LB_ADDSTRING, 0, (LPARAM)(INT_PTR)index);
    }
    SendMessageW(noteList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(noteList, nullptr, FALSE);
}

void JopApp::maybeLoadMoreNotes() {
    if (!noteList || listCollapsed) return;
    if ((int)items.size() >= totalNotes || items.empty()) return;
    int top = (int)SendMessageW(noteList, LB_GETTOPINDEX, 0, 0);
    RECT rc; GetClientRect(noteList, &rc);
    int rowH = 96;
    int visible = std::max(1, (int)(rc.bottom - rc.top) / rowH);
    if (top + visible + 5 >= (int)items.size()) loadMoreNotes();
}

void JopApp::selectView(ViewKind kind, const std::wstring& arg) {
    if (dirty && hasNote) commitEditor(false);
    view = kind;
    viewArg = arg;
    if (kind != ViewKind::Search && !searchText.empty()) {
        searchText.clear();
        if (searchEdit) {
            SetWindowTextW(searchEdit, L"");
        }
    }
    sidebarScroll = 0;
    if (view == ViewKind::Folder) {
        // Expand ancestors of the selected notebook.
        Folder f = store.folder(viewArg);
        while (!f.id.empty() && !f.parentId.empty()) { collapsed.erase(f.parentId); f = store.folder(f.parentId); }
    }
    refreshAll(true, false);
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::clearSelectedNote() {
    if (loading) return;
    loading = true;
    currentNoteId.clear();
    currentNote = Note();
    hasNote = false;
    dirty = false;
    previewDirty = true;
    previewLinks.clear();
    wysiwygLineBreaks.clear();
    wysiwygBreaksRemoved = 0;
    wysiwygLossWarned = false;

    wysiwygUnsafe = false;
    wysiwygUnsafeReason.clear();
    if (titleEdit) SetWindowTextW(titleEdit, L"");
    if (editor) SetWindowTextW(editor, L"");
    loading = false;
    layoutChildren();
    updateWindowTitle();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void JopApp::updateWindowTitle() {
    std::wstring t = L"JopXP";
    if (hasNote) {
        std::wstring title = util::trim(currentNote.title);
        if (!title.empty()) t = title + L" - JopXP";
    }
    SetWindowTextW(hwnd, t.c_str());
}

void JopApp::updateNoteListItem() {
    if (!noteList || !hasNote) return;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].id == currentNote.id) {
            items[i] = currentNote;
            RECT r;
            if (SendMessageW(noteList, LB_GETITEMRECT, i, (LPARAM)&r) != LB_ERR) InvalidateRect(noteList, &r, FALSE);
            break;
        }
    }
}

// ============================================================================
// Loading, editing and preview
// ============================================================================

std::vector<PreviewLink> applyPreviewLinks(HWND hwnd, const std::vector<md::RtfLink>& links) {
    std::vector<PreviewLink> ranges;
    int n = (int)SendMessageW(hwnd, WM_GETTEXTLENGTH, 0, 0);
    if (n <= 0 || links.empty()) return ranges;
    std::wstring text((size_t)n + 2, L'\0');
    TEXTRANGE tr = {};
    tr.chrg.cpMin = 0; tr.chrg.cpMax = n;
    tr.lpstrText = &text[0];
    LRESULT got = SendMessageW(hwnd, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
    text.resize((size_t)std::max((int)got, 0));
    size_t pos = 0;
    for (const auto& l : links) {
        if (l.label.empty()) continue;
        size_t at = text.find(l.label, pos);
        if (at == std::wstring::npos && pos > 0) at = text.find(l.label, 0);
        if (at == std::wstring::npos) continue;
        long cpMin = (long)at, cpMax = (long)(at + l.label.size());
        CHARRANGE cr = { cpMin, cpMax };
        SendMessageW(hwnd, EM_EXSETSEL, 0, (LPARAM)&cr);
        CHARFORMAT2W cf = {};
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_LINK;
        cf.dwEffects = CFE_LINK;
        SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        ranges.push_back({ cpMin, cpMax, l.target });
        pos = at + l.label.size();
    }
    CHARRANGE cr = { 0, 0 };
    SendMessageW(hwnd, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0);
    return ranges;
}

static bool isMonoFace(const wchar_t* face) {
    return _wcsicmp(face, L"Courier New") == 0 || _wcsicmp(face, L"Consolas") == 0 || _wcsicmp(face, L"Lucida Console") == 0;
}

static int countInlineLineBreaks(std::wstring s) {
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    int n = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'\n') continue;
        if ((i > 0 && s[i - 1] == L'\n') || (i + 1 < s.size() && s[i + 1] == L'\n')) continue;
        ++n;
    }
    return n;
}

static std::wstring detectWysiwygUnsafeFeatures(const std::wstring& markdown) {
    std::vector<std::wstring> feats;
    auto add = [&](const wchar_t* s) {
        for (const auto& f : feats) if (f == s) return;
        feats.push_back(s);
    };
    auto lines = util::split(normalizeLf(markdown), L'\n', true);
    auto isSimpleBrTag = [](const std::wstring& t) {
        size_t gt = t.find(L'>');
        if (gt == std::wstring::npos || gt < 3) return false;
        if (t[0] != L'<' || towlower(t[1]) != L'b' || towlower(t[2]) != L'r') return false;
        for (size_t k = 3; k < gt; ++k) {
            if (t[k] != L' ' && t[k] != L'/') return false;
        }
        return true;
    };
    bool inFence = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::wstring line = lines[i];
        std::wstring tr = util::trim(line);
        if (util::startsWith(tr, L"```") || util::startsWith(tr, L"~~~")) {
            std::wstring rest = util::trim(tr.substr(3));
            if (!inFence) {
                inFence = true;
                if (!rest.empty()) add(L"code block languages");
            } else {
                inFence = false;
            }
            continue;
        }
        if (inFence || tr.empty()) continue;
        if (tr.find(L'|') != std::wstring::npos) {
            bool likely = tr.front() == L'|' || tr.back() == L'|';
            if (i + 1 < lines.size()) {
                std::wstring next = util::trim(lines[i + 1]);
                if (next.find(L'|') != std::wstring::npos && next.find(L"---") != std::wstring::npos) likely = true;
            }
            if (likely) add(L"tables");
        }
        wchar_t c0 = tr[0];
        if (c0 == L'-' || c0 == L'*' || c0 == L'_') {
            bool all = true;
            int cnt = 0;
            for (wchar_t c : tr) {
                if (c == c0) ++cnt;
                else if (c != L' ' && c != L'\t') { all = false; break; }
            }
            if (all && cnt >= 3) add(L"horizontal rules");
        }
        size_t lead = line.find_first_not_of(L" \t");
        if (lead != std::wstring::npos && lead >= 2 && lead < line.size()) {
            wchar_t lc = line[lead];
            bool marker = (lc == L'-' || lc == L'*' || lc == L'+');
            if (!marker && lc >= L'0' && lc <= L'9') {
                size_t d = lead;
                while (d < line.size() && line[d] >= L'0' && line[d] <= L'9') ++d;
                marker = (d < line.size() && line[d] == L'.');
            }
            if (marker) add(L"nested lists");
        }
        if (line.find(L"![") != std::wstring::npos || tr.find(L"<img") != std::wstring::npos) add(L"images");
        if (tr[0] == L'<' && tr.find(L'>') != std::wstring::npos && !isSimpleBrTag(tr)) add(L"HTML blocks");
        if (tr.size() >= 6 && tr[0] == L'#') {
            size_t h = 0;
            while (h < tr.size() && tr[h] == L'#') ++h;
            if (h >= 5 && h < tr.size() && tr[h] == L' ') add(L"level 5-6 headings");
        }
        if (tr.find(L"$$") != std::wstring::npos || tr.find(L"\\[") != std::wstring::npos) add(L"math");
        if (tr.size() > 2 && tr[0] == L'[' && tr.find(L"]:") != std::wstring::npos) add(L"reference links");
        if (tr.find(L"[^") != std::wstring::npos) add(L"footnotes");
    }
    if (feats.empty()) return L"complex Markdown";
    std::wstring out;
    for (size_t i = 0; i < feats.size() && i < 3; ++i) {
        if (i) out += L", ";
        out += feats[i];
    }
    if (feats.size() > 3) out += L" and other blocks";
    return out;
}

std::wstring JopApp::richTextToMarkdown() {
    if (!preview) return L"";
    CHARRANGE savedSel = {};
    SendMessageW(preview, EM_EXGETSEL, 0, (LPARAM)&savedSel);
    std::wstring text = getRichDocText(preview);
    if (text.empty()) {
        SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&savedSel);
        return L"";
    }
    int baseY = previewFontSize * 20;
    auto cfAt = [&](int cp, CHARFORMAT2W& cf) {
        CHARRANGE cr = { cp, cp + 1 };
        SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&cr);
        cf = CHARFORMAT2W();
        cf.cbSize = sizeof(cf);
        SendMessageW(preview, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    };
    auto pfAt = [&](int cp, PARAFORMAT2& pf) {
        CHARRANGE cr = { cp, cp + 1 };
        SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&cr);
        pf = PARAFORMAT2();
        pf.cbSize = sizeof(pf);
        SendMessageW(preview, EM_GETPARAFORMAT, 0, (LPARAM)&pf);
    };
    auto escapeMd = [](const std::wstring& in) {
        std::wstring out;
        out.reserve(in.size() + 8);
        for (wchar_t c : in) {
            if (c == L'\\' || c == L'*' || c == L'_' || c == L'`' || c == L'[' || c == L']' || c == L'~' || c == L'#')
                out += L'\\';
            out += c;
        }
        return out;
    };
    auto linkTargetAt = [&](int cp) {
        for (const auto& l : previewLinks) {
            if (cp >= l.cpMin && cp < l.cpMax) return l.target;
        }
        return std::wstring();
    };
    auto breakKindAt = [&](int cp) {
        auto it = std::lower_bound(wysiwygLineBreaks.begin(), wysiwygLineBreaks.end(), (long)cp,
            [](const WysiwygLineBreak& a, long v) { return a.pos < v; });
        if (it != wysiwygLineBreaks.end() && it->pos == cp) return it->kind;
        return 0;
    };

    std::wstring out;
    bool inCode = false;
    int prevKind = -1;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t cr = text.find(L'\r', pos);
        size_t end = cr == std::wstring::npos ? text.size() : cr;
        std::wstring line = text.substr(pos, end - pos);
        int paraStart = (int)pos;
        int len = (int)line.size();
        pos = cr == std::wstring::npos ? text.size() + 1 : cr + 1;
        size_t te = line.size();
        while (te > 0 && (line[te - 1] == L' ' || line[te - 1] == L'\t')) --te;
        if (te == 0) continue;

        PARAFORMAT2 pf = {};
        pfAt(paraStart, pf);
        int first = 0;
        while (first < len && (line[first] == L' ' || line[first] == L'\t')) ++first;
        if (first >= len) continue;
        CHARFORMAT2W firstCf = {};
        cfAt(paraStart + first, firstCf);

        bool codeLine = isMonoFace(firstCf.szFaceName) && pf.dxRightIndent >= 40;
        if (codeLine) {
            for (int ci = first; ci < len; ++ci) {
                if (line[ci] == L' ' || line[ci] == L'\t') continue;
                CHARFORMAT2W ccf = {};
                cfAt(paraStart + ci, ccf);
                if (!isMonoFace(ccf.szFaceName)) { codeLine = false; break; }
            }
        }
        if (codeLine) {
            if (!inCode) {
                if (!out.empty()) out += L"\n\n";
                out += L"```\n";
                inCode = true;
            }
            std::wstring raw;
            for (int ci = 0; ci < len; ++ci) {
                if (breakKindAt(paraStart + ci)) {
                    raw += L'\n';
                    bool markerChar = (wysiwygSoftMarker && line[ci] == wysiwygSoftMarker) || (wysiwygHardMarker && line[ci] == wysiwygHardMarker) || (wysiwygBrMarker && line[ci] == wysiwygBrMarker);
                    if (markerChar && ci + 1 < len && line[ci + 1] == L' ') ++ci;
                } else if (ci < (int)te || line[ci] != L' ') {
                    raw += line[ci];
                }
            }
            for (auto& ch : raw) if (ch == L'\v') ch = L'\n';
            out += raw;
            out += L"\n";
            prevKind = 2;
            continue;
        }
        if (inCode) {
            out += L"```";
            inCode = false;
            prevKind = 2;
        }

        bool isList = false;
        std::wstring listPrefix;
        int contentStart = 0;
        int depth = std::max(1, (int)(pf.dxStartIndent / 340));
        std::wstring indent((size_t)std::max(0, depth - 1) * 2, L' ');
        if (line[0] == 0x2022 || line[0] == 0x00B7) {
            isList = true;
            contentStart = 1;
            while (contentStart < len && (line[contentStart] == L' ' || line[contentStart] == L'\t')) ++contentStart;
            listPrefix = indent + L"- ";
        } else if (len >= 3 && line[0] == L'[' && (line[1] == L' ' || line[1] == L'x' || line[1] == L'X') && line[2] == L']') {
            isList = true;
            bool checked = (line[1] == L'x' || line[1] == L'X');
            contentStart = 3;
            while (contentStart < len && (line[contentStart] == L' ' || line[contentStart] == L'\t')) ++contentStart;
            listPrefix = indent + (checked ? L"- [x] " : L"- [ ] ");
        } else {
            int j = 0;
            while (j < len && line[j] >= L'0' && line[j] <= L'9') ++j;
            if (j > 0 && j + 1 < len && line[j] == L'.' && (line[j + 1] == L' ' || line[j + 1] == L'\t')) {
                isList = true;
                contentStart = j + 1;
                while (contentStart < len && (line[contentStart] == L' ' || line[contentStart] == L'\t')) ++contentStart;
                listPrefix = indent + line.substr(0, (size_t)j + 1) + L" ";
            }
        }

        int quoteDepth = 0;
        int headingLevel = 0;
        if (!isList && pf.dxStartIndent >= 250 && (firstCf.dwEffects & CFE_ITALIC)) {
            quoteDepth = std::max(1, (int)(pf.dxStartIndent / 280));
        }
        if (!isList && quoteDepth == 0 && (firstCf.dwEffects & CFE_BOLD)) {
            int diff = (int)firstCf.yHeight - baseY;
            if (diff >= 140) headingLevel = 1;
            else if (diff >= 70) headingLevel = 2;
            else if (diff >= 30) headingLevel = 3;
            else if (diff >= 10) headingLevel = 4;
        }

        struct RunStyle {
            bool bold = false, italic = false, strike = false, link = false, mono = false;
            std::wstring target;
        };
        std::vector<RunStyle> st((size_t)len);
        for (int i = contentStart; i < len; ++i) {
            CHARFORMAT2W cf = {};
            cfAt(paraStart + i, cf);
            RunStyle s;
            s.bold = (cf.dwEffects & CFE_BOLD) != 0;
            s.italic = (cf.dwEffects & CFE_ITALIC) != 0;
            s.strike = (cf.dwEffects & CFE_STRIKEOUT) != 0;
            s.mono = isMonoFace(cf.szFaceName);
            s.link = (cf.dwEffects & CFE_LINK) != 0;
            if (s.link) s.target = linkTargetAt(paraStart + i);
            st[(size_t)i] = s;
        }
        bool suppressBold = headingLevel > 0;
        bool suppressItalic = quoteDepth > 0;
        std::wstring inlineMd;
        int i = contentStart;
        while (i < len) {
            int brk = breakKindAt(paraStart + i);
            if (brk) {
                if (brk == 1) inlineMd += L"\n";
                else if (brk == 2) inlineMd += L"  \n";
                else inlineMd += L"<br/>";
                bool markerChar = (wysiwygSoftMarker && line[i] == wysiwygSoftMarker) || (wysiwygHardMarker && line[i] == wysiwygHardMarker) || (wysiwygBrMarker && line[i] == wysiwygBrMarker);
                ++i;
                if (markerChar && i < len && line[i] == L' ') ++i;
                continue;
            }
            RunStyle s = st[(size_t)i];
            int j = i + 1;
            while (j < len) {
                if (breakKindAt(paraStart + j)) break;
                const RunStyle& t = st[(size_t)j];
                if (t.bold != s.bold || t.italic != s.italic || t.strike != s.strike || t.mono != s.mono || t.link != s.link || t.target != s.target) break;
                ++j;
            }
            std::wstring chunk = line.substr((size_t)i, (size_t)(j - i));
            size_t lead = 0, trail = 0;
            while (lead < chunk.size() && (chunk[lead] == L' ' || chunk[lead] == L'\t')) ++lead;
            while (trail < chunk.size() - lead && (chunk[chunk.size() - 1 - trail] == L' ' || chunk[chunk.size() - 1 - trail] == L'\t')) ++trail;
            std::wstring spacesBefore = chunk.substr(0, lead);
            std::wstring spacesAfter = trail ? chunk.substr(chunk.size() - trail) : L"";
            std::wstring core = chunk.substr(lead, chunk.size() - lead - trail);
            if (!core.empty()) {
                std::wstring piece;
                if (s.mono) {
                    if (core.find(L'`') != std::wstring::npos) piece = L"`` " + core + L" ``";
                    else piece = L"`" + core + L"`";
                } else {
                    bool ital = s.italic && !suppressItalic;
                    piece = escapeMd(core);
                    if (s.link && !s.target.empty()) piece = L"[" + piece + L"](" + s.target + L")";
                    std::wstring open, close;
                    if (s.strike) open += L"~~";
                    if (s.bold && !suppressBold && ital) open += L"***";
                    else if (s.bold && !suppressBold) open += L"**";
                    else if (ital) open += L"*";
                    if (ital) close = L"*" + close;
                    if (s.bold && !suppressBold) close = (ital ? L"***" : L"**") + close;
                    if (s.strike) close += L"~~";
                    piece = open + piece + close;
                }
                inlineMd += spacesBefore + piece + spacesAfter;
            } else {
                inlineMd += spacesBefore;
            }
            i = j;
        }
        std::wstring mdLine;
        int kind = 0;
        if (isList) {
            mdLine = listPrefix + inlineMd;
            kind = 1;
        } else if (headingLevel > 0) {
            mdLine = std::wstring((size_t)headingLevel, L'#') + L" " + inlineMd;
        } else if (quoteDepth > 0) {
            for (int q = 0; q < quoteDepth; ++q) mdLine += L"> ";
            mdLine += inlineMd;
        } else {
            mdLine = inlineMd;
        }
        for (size_t k = 0; k < mdLine.size(); ++k) {
            if (mdLine[k] == L'\v') mdLine.replace(k, 1, L"  \n");
        }
        if (mdLine.empty()) continue;
        if (!out.empty()) {
            if (prevKind == 1 && kind == 1) out += L"\n";
            else out += L"\n\n";
        }
        out += mdLine;
        prevKind = kind;
    }
    if (inCode) out += L"```";
    SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&savedSel);
    return out;
}

void JopApp::handleWysiwygChange() {
    if (loading || layoutMode != 3 || wysiwygUnsafe || !hasNote || currentNote.deletedTime > 0) return;
    std::wstring cur = getRichDocText(preview);
    std::wstring old = wysiwygLastText;
    size_t oldLen = old.size(), newLen = cur.size();
    size_t p = 0;
    while (p < oldLen && p < newLen && old[p] == cur[p]) ++p;
    size_t s = 0;
    while (s < oldLen - p && s < newLen - p && old[oldLen - 1 - s] == cur[newLen - 1 - s]) ++s;
    long oldTail = (long)(oldLen - s);
    long delta = (long)newLen - (long)oldLen;
    for (auto it = wysiwygLineBreaks.begin(); it != wysiwygLineBreaks.end();) {
        if (it->pos >= oldTail) { it->pos += delta; ++it; }
        else if (it->pos >= (long)p) { it = wysiwygLineBreaks.erase(it); ++wysiwygBreaksRemoved; }
        else ++it;
    }
    for (auto& l : previewLinks) {
        if (l.cpMax <= (long)p) continue;
        if (l.cpMin >= oldTail) { l.cpMin += delta; l.cpMax += delta; continue; }
        long a0 = l.cpMin, a1 = l.cpMax;
        long n0 = a0 <= (long)p ? a0 : (a0 >= oldTail ? a0 + delta : (long)p);
        long n1 = a1 <= (long)p ? a1 : (a1 >= oldTail ? a1 + delta : (long)(newLen - s));
        if (n1 < n0) n1 = n0;
        l.cpMin = n0; l.cpMax = n1;
    }
    wysiwygLastText = cur;
    dirty = true;
    KillTimer(hwnd, TIMER_SAVE);
    SetTimer(hwnd, TIMER_SAVE, 450, nullptr);
}

void JopApp::renderPreview() {
    if (!preview || !hasNote) return;
    RECT prc = {};
    GetClientRect(preview, &prc);
    int maxImageW = std::max(120, (int)prc.right - 24);
    bool isWys = (layoutMode == 3);
    static const wchar_t kMarkerPool[] = { 0x200B, 0x200C, 0x200D, 0x2060, 0xFEFF, 0x034F };
    std::wstring normBody = normalizeLf(currentNote.body);
    std::vector<wchar_t> avail;
    for (wchar_t c : kMarkerPool) {
        if (normBody.find(c) == std::wstring::npos) avail.push_back(c);
    }
    std::vector<md::RtfLink> links;
    std::wstring rtf;
    bool ok = true;
    bool markerUnavailable = false;
    auto renderWith = [&](md::RtfLineMarkers* lm, std::vector<md::RtfLink>* l) {
        return md::renderRtf(currentNote.body, previewFontSize,
            [this](const std::wstring& src, int maxW) { return ui::rtfImageForUrl(store, src, maxW); }, maxImageW, l, darkMode, lm);
    };
    if (isWys) {
        bool loaded = false;
        if (avail.size() >= 3) {
            for (size_t a = 0; a < avail.size() && !loaded; ++a) {
                for (size_t b = 0; b < avail.size() && !loaded; ++b) {
                    if (b == a) continue;
                    for (size_t c = 0; c < avail.size() && !loaded; ++c) {
                        if (c == a || c == b) continue;
                        md::RtfLineMarkers lm;
                        lm.soft = avail[a];
                        lm.hard = avail[b];
                        lm.br = avail[c];
                        std::vector<md::RtfLink> tryLinks;
                        std::wstring tryRtf = renderWith(&lm, &tryLinks);
                        if (!previewDirty && tryRtf == lastRenderedRtf) return;
                        loading = true;
                        bool okTry = loadRtf(preview, tryRtf, false);
                        std::wstring t = getRichDocText(preview);
                        int softFound = 0, hardFound = 0, brFound = 0;
                        for (wchar_t ch : t) {
                            if (ch == lm.soft) ++softFound;
                            else if (ch == lm.hard) ++hardFound;
                            else if (ch == lm.br) ++brFound;
                        }
                        if (okTry && softFound == lm.softCount && hardFound == lm.hardCount && brFound == lm.brCount) {
                            rtf = tryRtf;
                            links = tryLinks;
                            ok = okTry;
                            wysiwygSoftMarker = lm.soft;
                            wysiwygHardMarker = lm.hard;
                            wysiwygBrMarker = lm.br;
                            loaded = true;
                        } else {
                            loading = false;
                        }
                    }
                }
            }
        }
        if (!loaded) {
            markerUnavailable = true;
            wysiwygSoftMarker = 0;
            wysiwygHardMarker = 0;
            wysiwygBrMarker = 0;
            rtf = renderWith(nullptr, &links);
            loading = true;
            ok = loadRtf(preview, rtf, true);
        }
    } else {
        rtf = renderWith(nullptr, &links);
        if (!previewDirty && rtf == lastRenderedRtf) return;
        loading = true;
        ok = loadRtf(preview, rtf, true);
    }
    wysiwygLineBreaks.clear();
    wysiwygBreaksRemoved = 0;
    wysiwygLossWarned = false;
    if (isWys && !markerUnavailable) {
        std::wstring t = getRichDocText(preview);
        std::vector<WysiwygLineBreak> found;
        for (size_t i = 0; i < t.size(); ++i) {
            int kind = 0;
            if (wysiwygSoftMarker && t[i] == wysiwygSoftMarker) kind = 1;
            else if (wysiwygHardMarker && t[i] == wysiwygHardMarker) kind = 2;
            else if (wysiwygBrMarker && t[i] == wysiwygBrMarker) kind = 3;
            if (kind) found.push_back({ (long)i, kind });
        }
        std::vector<bool> removed(found.size(), false);
        for (size_t k = found.size(); k > 0; --k) {
            CHARRANGE cr = { found[k - 1].pos, found[k - 1].pos + 1 };
            SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&cr);
            int before = (int)SendMessageW(preview, WM_GETTEXTLENGTH, 0, 0);
            SendMessageW(preview, EM_REPLACESEL, FALSE, (LPARAM)L"");
            int after = (int)SendMessageW(preview, WM_GETTEXTLENGTH, 0, 0);
            removed[k - 1] = after < before;
        }
        long removedBefore = 0;
        for (size_t k = 0; k < found.size(); ++k) {
            long pos = found[k].pos - removedBefore;
            wysiwygLineBreaks.push_back({ pos, found[k].kind });
            if (removed[k]) ++removedBefore;
        }
    }
    previewLinks = applyPreviewLinks(preview, links);
    if (!ok) util::logLine(util::format(L"renderPreview: RTF load failed (rtfLen=%d, chars=%d)", (int)rtf.size(), (int)SendMessageW(preview, WM_GETTEXTLENGTH, 0, 0)));
    lastRenderedRtf = rtf;
    previewDirty = false;
    if (isWys) {
        std::wstring rt = richTextToMarkdown();
        std::wstring orig = normalizeLf(currentNote.body);
        auto compareForm = [](std::wstring s) {
            while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
            std::wstring out;
            for (size_t i = 0; i < s.size(); ++i) {
                wchar_t c = s[i];
                if (c == L'\r') continue;
                if (c == L'\n') {
                    bool prevNl = (i > 0 && s[i - 1] == L'\n');
                    bool nextNl = (i + 1 < s.size() && s[i + 1] == L'\n');
                    if (prevNl || nextNl) out += L'\n';
                    else {
                        while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
                        out += L' ';
                    }
                } else out += c;
            }
            return out;
        };
        auto normSimpleBr = [](std::wstring s) {
            std::wstring r;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == L'<') {
                    size_t gt = s.find(L'>', i);
                    if (gt != std::wstring::npos && gt >= i + 3 &&
                        towlower(s[i + 1]) == L'b' && towlower(s[i + 2]) == L'r') {
                        bool br = true;
                        for (size_t k = i + 3; k < gt; ++k) {
                            if (s[k] != L' ' && s[k] != L'/') { br = false; break; }
                        }
                        if (br) {
                            r += L"<br/>";
                            i = gt;
                            continue;
                        }
                    }
                }
                r += s[i];
            }
            return r;
        };
        bool same = (compareForm(normSimpleBr(rt)) == compareForm(normSimpleBr(orig)));
        wysiwygUnsafe = (currentNote.deletedTime == 0) && (markerUnavailable || !same);
        if (wysiwygUnsafe) wysiwygUnsafeReason = markerUnavailable ? std::wstring(L"line breaks") : detectWysiwygUnsafeFeatures(orig);
        else wysiwygUnsafeReason.clear();
        bool canEdit = (currentNote.deletedTime == 0) && !wysiwygUnsafe;
        SendMessageW(preview, EM_SETREADONLY, canEdit ? FALSE : TRUE, 0);
        SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK | (canEdit ? ENM_CHANGE : 0));
        wysiwygLastText = getRichDocText(preview);
        SendMessageW(preview, EM_SETMODIFY, FALSE, 0);
        SendMessageW(preview, EM_EMPTYUNDOBUFFER, 0, 0);
    } else {
        wysiwygUnsafe = false;
        wysiwygUnsafeReason.clear();
    }
    loading = false;
}

void JopApp::loadNote(const std::wstring& id) {
    Note n = store.note(id);
    if (n.id.empty()) { clearSelectedNote(); return; }
    loading = true;
    currentNoteId = n.id;
    currentNote = n;
    hasNote = true;
    dirty = false;
    KillTimer(hwnd, TIMER_SAVE);
    if (titleEdit) {
        SetWindowTextW(titleEdit, n.title.c_str());
        SendMessageW(titleEdit, EM_SETREADONLY, n.deletedTime > 0 ? TRUE : FALSE, 0);
    }
    if (editor) {
        std::wstring text = toCrlf(n.body);
        SetWindowTextW(editor, text.c_str());
        SendMessageW(editor, EM_SETREADONLY, n.deletedTime > 0 ? TRUE : FALSE, 0);
        applyEditorColors();
        SendMessageW(editor, EM_EMPTYUNDOBUFFER, 0, 0);
        SendMessageW(editor, EM_SETMODIFY, FALSE, 0);
        CHARRANGE cr = { 0, 0 };
        SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(editor, WM_VSCROLL, SB_TOP, 0);
    }
    previewDirty = true;
    lastRenderedRtf.clear();
    loading = false;
    if (layoutMode != 0) renderPreview();
    else previewDirty = true;
    if (preview) {
        bool editable = (layoutMode == 3 && n.deletedTime == 0 && !wysiwygUnsafe);
        SendMessageW(preview, EM_SETREADONLY, editable ? FALSE : TRUE, 0);
        SendMessageW(preview, EM_SETEVENTMASK, 0, ENM_LINK | (editable ? ENM_CHANGE : 0));
    }
    layoutChildren();
    updateWindowTitle();
    InvalidateRect(hwnd, nullptr, FALSE);
}

bool JopApp::commitEditor(bool renderNow) {
    if (loading || !hasNote) return false;
    if (currentNote.deletedTime > 0) { dirty = false; return false; }
    std::wstring title = getWindowTextStr(titleEdit);
    std::wstring body = (layoutMode == 3)
        ? (wysiwygUnsafe ? normalizeLf(currentNote.body) : normalizeLf(richTextToMarkdown()))
        : normalizeLf(getRichText(editor));
    if (layoutMode == 3 && !wysiwygUnsafe) {
        int lost = countInlineLineBreaks(normalizeLf(currentNote.body)) - countInlineLineBreaks(body);
        if (lost > wysiwygBreaksRemoved) {
            KillTimer(hwnd, TIMER_SAVE);
            if (renderNow || !wysiwygLossWarned) {
                showToast(L"Not saved: WYSIWYG would remove a line break. Use Editor or Split view.", 5000);
                wysiwygLossWarned = true;
            }
            return false;
        }
    }
    if (title == currentNote.title && body == currentNote.body) {
        if (dirty) dirty = false;
        if (renderNow && previewDirty) renderPreview();
        return true;
    }
    bool bodyChanged = body != currentNote.body;
    currentNote.title = title;
    currentNote.body = body;
    if (!store.updateNote(currentNote, true)) {
        showToast(L"Could not save the note. Check the log for details.", 5000);
        return false;
    }
    dirty = false;
    updateNoteListItem();
    if (layoutMode == 3) {
        previewDirty = false;
        updateWindowTitle();
        InvalidateRect(hwnd, nullptr, FALSE);
        if (sidebar) InvalidateRect(sidebar, nullptr, FALSE);
        return true;
    }
    if (bodyChanged) previewDirty = true;
    if (renderNow || layoutMode != 0) renderPreview();
    updateWindowTitle();
    InvalidateRect(hwnd, nullptr, FALSE);
    if (sidebar) InvalidateRect(sidebar, nullptr, FALSE);
    return true;
}

void JopApp::handleEditorChange() {
    if (loading || !hasNote || currentNote.deletedTime > 0) return;
    dirty = true;
    KillTimer(hwnd, TIMER_SAVE);
    SetTimer(hwnd, TIMER_SAVE, 450, nullptr);
}

void JopApp::handleTitleChange() {
    if (loading || !hasNote || currentNote.deletedTime > 0) return;
    dirty = true;
    KillTimer(hwnd, TIMER_SAVE);
    SetTimer(hwnd, TIMER_SAVE, 450, nullptr);
}

bool JopApp::ensureActiveNote() {
    if (!hasNote || currentNote.id.empty()) return false;
    if (currentNote.deletedTime > 0) return false;
    return true;
}

void JopApp::showToast(const std::wstring& text, int ms) {
    toast = text;
    toastUntil = util::nowMs() + ms;
    KillTimer(hwnd, TIMER_TOAST);
    SetTimer(hwnd, TIMER_TOAST, (UINT)ms + 100, nullptr);
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

// ============================================================================
// Note and notebook actions
// ============================================================================

void JopApp::newNote() {
    if (dirty && hasNote) commitEditor(false);
    std::wstring folderId;
    if (view == ViewKind::Folder && !store.folder(viewArg).id.empty()) folderId = viewArg;
    else {
        folderId = store.getSetting(L"ui.lastFolder", L"");
        if (folderId.empty() || store.folder(folderId).id.empty()) {
            auto fs = store.folders();
            if (fs.empty()) folderId = store.addFolder(L"Notes", L"");
            else folderId = fs.front().id;
        }
    }
    std::wstring id = store.createNote(folderId, L"", L"");
    if (id.empty()) { showToast(L"Could not create the note.", 5000); return; }
    store.setSetting(L"ui.lastFolder", folderId);
    collapsed.erase(folderId);
    // If the current view would hide the new note, switch to its notebook.
    if (view == ViewKind::Tag || view == ViewKind::Search || view == ViewKind::Trash || view == ViewKind::Favorites || view == ViewKind::Conflicts || (view == ViewKind::Folder && viewArg != folderId)) {
        view = ViewKind::Folder;
        viewArg = folderId;
        searchText.clear();
        if (searchEdit) SetWindowTextW(searchEdit, L"");
    }
    currentNoteId = id;
    refreshAll(true, true);
    if (titleEdit) { SetFocus(titleEdit); SendMessageW(titleEdit, EM_SETSEL, 0, -1); }
}

void JopApp::newNotebook() {
    std::wstring title;
    if (!promptText(hwnd, L"New notebook", L"Notebook title:", L"", title)) return;
    if (dirty && hasNote) commitEditor(false);
    std::wstring id = store.addFolder(title, L"");
    if (!id.empty()) { collapsed.clear(); refreshSidebar(); selectView(ViewKind::Folder, id); showToast(L"Notebook created."); }
}

void JopApp::newTag() {
    std::wstring title;
    if (!promptText(hwnd, L"New tag", L"Tag name:", L"", title)) return;
    if (dirty && hasNote) commitEditor(false);
    std::wstring id = store.addTag(title);
    if (!id.empty()) { refreshSidebar(); showToast(L"Tag created."); }
}

void JopApp::duplicateCurrentNote() {
    if (!hasNote) return;
    if (dirty) commitEditor(false);
    std::wstring newId;
    if (store.duplicateNote(currentNoteId, &newId)) {
        if (view == ViewKind::Trash) { view = ViewKind::All; }
        currentNoteId = newId;
        refreshAll(true, true);
        showToast(L"Note duplicated.");
    } else showToast(L"Could not duplicate the note.", 4000);
}

void JopApp::deleteCurrentNote(bool permanent) {
    if (!hasNote) return;
    if (dirty) commitEditor(false);
    std::wstring title = util::trim(currentNote.title);
    if (title.empty()) title = L"Untitled";
    if (permanent) {
        std::wstring msg = L"Permanently delete \"" + title + L"\"?\n\nThis cannot be undone.";
        if (MessageBoxW(hwnd, msg.c_str(), L"Delete forever", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        if (!store.deleteNotePermanently(currentNoteId)) { showToast(L"Could not delete the note.", 4000); return; }
        hasNote = false;
        currentNoteId.clear();
        refreshAll(false, true);
        showToast(L"Note deleted forever.");
    } else {
        if (currentNote.deletedTime > 0) return;
        if (confirmDelete) {
            std::wstring msg = L"Move \"" + title + L"\" to Trash?";
            if (MessageBoxW(hwnd, msg.c_str(), L"Move to Trash", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        }
        if (!store.deleteNote(currentNoteId)) { showToast(L"Could not move the note to Trash.", 4000); return; }
        hasNote = false;
        currentNoteId.clear();
        refreshAll(false, true);
        showToast(L"Note moved to Trash.");
    }
}

void JopApp::restoreCurrentNote() {
    if (!hasNote || currentNote.deletedTime == 0) return;
    if (store.restoreNote(currentNoteId)) {
        // If we are viewing Trash, the note leaves this view; otherwise reload it.
        if (view == ViewKind::Trash) {
            hasNote = false;
            refreshAll(false, true);
        } else {
            refreshAll(true, true);
        }
        showToast(L"Note restored.");
    } else showToast(L"Could not restore the note.", 4000);
}

void JopApp::emptyTrash() {
    Stats st = store.stats();
    if (st.trash == 0) { showToast(L"Trash is already empty."); return; }
    std::wstring msg = util::format(L"Permanently delete all %d %s in Trash?\n\nThis cannot be undone.", st.trash, st.trash == 1 ? L"note" : L"notes");
    if (MessageBoxW(hwnd, msg.c_str(), L"Empty Trash", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    int n = store.emptyTrash();
    hasNote = false;
    currentNoteId.clear();
    refreshAll(false, true);
    showToast(util::format(L"Trash emptied. %d %s deleted.", n, n == 1 ? L"note" : L"notes"));
}

void JopApp::toggleFavorite() {
    if (!hasNote || currentNote.deletedTime > 0) return;
    if (dirty) commitEditor(false);
    store.setFavorite(currentNote.id, !currentNote.favorite);
    currentNote = store.note(currentNote.id);
    if (view == ViewKind::Favorites) refreshAll(true, false);
    else { updateNoteListItem(); refreshSidebar(); InvalidateRect(hwnd, nullptr, FALSE); }
    showToast(currentNote.favorite ? L"Added to Favorites." : L"Removed from Favorites.");
}

void JopApp::toggleTodo() {
    if (!hasNote || currentNote.deletedTime > 0) return;
    if (dirty) commitEditor(false);
    store.setTodo(currentNote.id, !currentNote.isTodo);
    currentNote = store.note(currentNote.id);
    updateNoteListItem();
    refreshSidebar();
    updateWindowTitle();
    InvalidateRect(hwnd, nullptr, FALSE);
    showToast(currentNote.isTodo ? L"Note marked as to-do." : L"To-do mark removed.");
}

void JopApp::toggleTodoCompleted(const std::wstring& noteId) {
    Note n = store.note(noteId);
    if (n.id.empty() || !n.isTodo || n.deletedTime > 0) return;
    store.setTodoCompleted(noteId, n.todoCompleted == 0);
    if (currentNote.id == noteId) {
        currentNote = store.note(noteId);
        updateNoteListItem();
        InvalidateRect(hwnd, nullptr, FALSE);
    } else {
        // The note was clicked in the list; its row is the selected one.
        currentNoteId = noteId;
        loadNote(noteId);
    }
}

void JopApp::moveCurrentNoteTo(const std::wstring& folderId) {
    if (!hasNote || currentNote.deletedTime > 0) return;
    if (store.folder(folderId).id.empty()) return;
    if (dirty) commitEditor(false);
    if (!store.moveNote(currentNoteId, folderId)) { showToast(L"Could not move the note.", 4000); return; }
    currentNote.parentId = folderId;
    collapsed.erase(folderId);
    refreshAll(true, false);
    showToast(L"Moved to " + store.folder(folderId).title + L".");
}

// ============================================================================
// Tag and note popup menus
// ============================================================================

void JopApp::openTagMenu() {
    if (!ensureActiveNote()) return;
    Layout L = getLayout();
    RECT addRect = {};
    auto chips = tagChipRects(L, &addRect);
    if (addRect.right <= addRect.left) return;
    auto current = store.tagIdsForNote(currentNote.id);
    std::set<std::wstring> cur(current.begin(), current.end());
    HMENU menu = CreatePopupMenu();
    auto allTags = store.tags();
    for (size_t i = 0; i < allTags.size() && i < 200; ++i) {
        UINT flags = MF_STRING | (cur.count(allTags[i].id) ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, 5000 + (UINT)i, allTags[i].title.c_str());
    }
    if (!allTags.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    addMenuItem(menu, 5999, L"New tag...");
    POINT pt = { addRect.left, addRect.bottom + 2 };
    ClientToScreen(hwnd, &pt);
    SetForegroundWindow(hwnd);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd == 0) return;
    std::wstring tagId;
    if (cmd == 5999) {
        std::wstring title;
        if (!promptText(hwnd, L"New tag", L"Tag name:", L"", title)) return;
        tagId = store.addTag(title);
        if (tagId.empty()) return;
    } else if (cmd >= 5000 && cmd < 5200) {
        size_t i = (size_t)(cmd - 5000);
        if (i >= allTags.size()) return;
        tagId = allTags[i].id;
    }
    if (tagId.empty()) return;
    auto ids = store.tagIdsForNote(currentNote.id);
    auto it = std::find(ids.begin(), ids.end(), tagId);
    if (it == ids.end()) ids.push_back(tagId);
    else ids.erase(it);
    store.setNoteTags(currentNote.id, ids);
    refreshSidebar();
    InvalidateRect(hwnd, nullptr, FALSE);
    if (view == ViewKind::Tag || view == ViewKind::Search) refreshAll(true, false);
}

void JopApp::openNoteMenu(POINT screenPt) {
    if (!hasNote) return;
    HMENU menu = CreatePopupMenu();
    if (currentNote.deletedTime > 0) {
        addMenuItem(menu, CMD_RESTORE_NOTE, L"Restore note");
        addMenuItem(menu, CMD_DELETE_PERMANENT, L"Delete forever...");
    } else {
        addMenuItem(menu, CMD_DUPLICATE_NOTE, L"Duplicate note");
        addMenuItem(menu, CMD_TOGGLE_FAVORITE, currentNote.favorite ? L"Remove from Favorites" : L"Add to Favorites");
        addMenuItem(menu, CMD_TOGGLE_TODO, currentNote.isTodo ? L"Remove to-do mark" : L"Mark as to-do");
        addMenuItem(menu, CMD_HISTORY, L"Note history...");
        if (currentNote.isConflict) addMenuItem(menu, CMD_RESOLVE_CONFLICTS, L"Resolve conflict...");
        addMenuItem(menu, CMD_NOTE_PROPERTIES, L"Note properties...");
        addMenuItem(menu, CMD_RECORD_AUDIO, L"Record audio note...");
        addMenuItem(menu, CMD_OCR_NOTE, L"OCR images in note");
        HMENU moveMenu = CreatePopupMenu();
        auto fs = store.folders();
        for (size_t i = 0; i < fs.size() && i < 300; ++i) {
            UINT flags = MF_STRING | (fs[i].id == currentNote.parentId ? MF_CHECKED : 0);
            std::wstring label = fs[i].title;
            if (!fs[i].parentId.empty()) {
                Folder p = store.folder(fs[i].parentId);
                if (!p.id.empty()) label = p.title + L" / " + label;
            }
            AppendMenuW(moveMenu, flags, 7000 + (UINT)i, label.c_str());
        }
        if (fs.empty()) addMenuItem(moveMenu, 7998, L"No notebooks");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)moveMenu, L"Move to notebook");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        addMenuItem(menu, CMD_DELETE_NOTE, L"Move to Trash");
    }
    SetForegroundWindow(hwnd);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd >= 7000 && cmd < 7300) {
        auto fs = store.folders();
        size_t i = (size_t)(cmd - 7000);
        if (i < fs.size()) moveCurrentNoteTo(fs[i].id);
    } else if (cmd != 0) executeCommand(cmd);
}

void JopApp::openSortMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (sortBy == L"updated" ? MF_CHECKED : 0), CMD_SORT_UPDATED, L"Updated");
    AppendMenuW(menu, MF_STRING | (sortBy == L"created" ? MF_CHECKED : 0), CMD_SORT_CREATED, L"Created");
    AppendMenuW(menu, MF_STRING | (sortBy == L"title" ? MF_CHECKED : 0), CMD_SORT_TITLE, L"Title (A-Z)");
    AppendMenuW(menu, MF_STRING | (sortBy == L"custom" ? MF_CHECKED : 0), CMD_SORT_CUSTOM, L"Custom order");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (sortDesc ? MF_CHECKED : 0), CMD_SORT_REVERSE, L"Reverse sort order");
    POINT pt = { (getLayout().sortButton.right - 130), getLayout().sortButton.bottom + 2 };
    ClientToScreen(hwnd, &pt);
    SetForegroundWindow(hwnd);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd) executeCommand(cmd);
}

static std::vector<std::wstring> listProfiles(const std::wstring& root) {
    std::vector<std::wstring> out;
    out.push_back(L"Default");
    if (root.empty()) return out;
    std::wstring dir = util::joinPath(root, L"profiles");
    std::wstring pat = util::joinPath(dir, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0)
                out.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return out;
}

HMENU JopApp::buildMainMenu() const {
    HMENU menu = CreateMenu();
    if (!menu) return nullptr;
    HMENU file = CreatePopupMenu();
    addMenuItem(file, CMD_NEW_NOTE, L"New note\tCtrl+N");
    addMenuItem(file, CMD_NEW_NOTEBOOK, L"New notebook...\tCtrl+Shift+N");
    addMenuItem(file, CMD_NEW_TAG, L"New tag...");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    HMENU imp = CreatePopupMenu();
    addMenuItem(imp, CMD_IMPORT_JEX, L"Joplin export (*.jex)...");
    addMenuItem(imp, CMD_IMPORT_MD, L"Markdown files and folders...");
    addMenuItem(imp, CMD_IMPORT_RAW, L"Joplin RAW directory...");
    addMenuItem(imp, CMD_IMPORT_ENEX, L"Evernote export (*.enex)...");
    addMenuItem(imp, CMD_IMPORT_HTML, L"HTML files folder...");
    addMenuItem(imp, CMD_IMPORT_TXT, L"Plain text files folder...");
    addMenuItem(imp, CMD_IMPORT_NOTION, L"Notion export folder (unzipped)...");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)imp, L"Import");
    HMENU exp = CreatePopupMenu();
    addMenuItem(exp, CMD_EXPORT_JEX, L"Joplin export (*.jex)...");
    addMenuItem(exp, CMD_EXPORT_MD, L"Markdown files...");
    addMenuItem(exp, CMD_EXPORT_HTML, L"HTML pages...");
    addMenuItem(exp, CMD_EXPORT_PDF, L"Current note as PDF...");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)exp, L"Export");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    addMenuItem(file, CMD_PRINT, L"Print...\tCtrl+Shift+P");
    addMenuItem(file, CMD_SYNC, L"Synchronise now\tCtrl+Shift+S");
    addMenuItem(file, CMD_SETTINGS, L"Settings...\tCtrl+,");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    HMENU prof = CreatePopupMenu();
    auto profs = listProfiles(profileRoot);
    for (size_t i = 0; i < profs.size(); ++i) {
        UINT flags = MF_STRING | (util::lower(profs[i]) == util::lower(profileName) ? MF_CHECKED : 0);
        AppendMenuW(prof, flags, 9000 + (UINT)i, profs[i].c_str());
    }
    AppendMenuW(prof, MF_SEPARATOR, 0, nullptr);
    addMenuItem(prof, CMD_PROFILE_NEW, L"New profile...");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)prof, L"Profile");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    addMenuItem(file, CMD_EXIT, L"Exit\tCtrl+Q");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)file, L"&File");

    HMENU edit = CreatePopupMenu();
    addMenuItem(edit, CMD_FORMAT_BOLD, L"Bold\tCtrl+B");
    addMenuItem(edit, CMD_FORMAT_ITALIC, L"Italic\tCtrl+I");
    addMenuItem(edit, CMD_FORMAT_STRIKE, L"Strikethrough\tCtrl+Shift+X");
    addMenuItem(edit, CMD_FORMAT_CODE, L"Inline code snippet\tCtrl+Shift+C");
    addMenuItem(edit, CMD_FORMAT_CODE_BLOCK, L"Code block");
    addMenuItem(edit, CMD_FORMAT_QUOTE, L"Quote\tCtrl+Shift+Q");
    addMenuItem(edit, CMD_FORMAT_BULLETS, L"Bulleted list\tCtrl+Shift+U");
    addMenuItem(edit, CMD_FORMAT_NUMBERS, L"Numbered list\tCtrl+Shift+O");
    addMenuItem(edit, CMD_FORMAT_TODO, L"To-do checkbox\tCtrl+Shift+T");
    addMenuItem(edit, CMD_FORMAT_LINK, L"Link\tCtrl+K");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    addMenuItem(edit, CMD_ATTACH_FILE, L"Attach file...\tCtrl+Shift+A");
    addMenuItem(edit, CMD_DUPLICATE_NOTE, L"Duplicate note\tCtrl+Shift+D");
    addMenuItem(edit, CMD_TOGGLE_FAVORITE, L"Favorite note\tCtrl+Shift+F");
    addMenuItem(edit, CMD_TOGGLE_TODO, L"To-do note\tCtrl+Shift+G");
    addMenuItem(edit, CMD_HISTORY, L"Note history...\tCtrl+Shift+H");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    addMenuItem(edit, CMD_RECORD_AUDIO, L"Record audio note...");
    addMenuItem(edit, CMD_OCR_NOTE, L"OCR images in note");
    addMenuItem(edit, CMD_NOTE_PROPERTIES, L"Note properties...\tCtrl+Shift+I");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)edit, L"&Edit");

    HMENU viewM = CreatePopupMenu();
    AppendMenuW(viewM, MF_STRING | (layoutMode == 0 ? MF_CHECKED : 0), CMD_LAYOUT_EDITOR, L"Editor only\tCtrl+1");
    AppendMenuW(viewM, MF_STRING | (layoutMode == 1 ? MF_CHECKED : 0), CMD_LAYOUT_SPLIT, L"Split\tCtrl+2");
    AppendMenuW(viewM, MF_STRING | (layoutMode == 3 ? MF_CHECKED : 0), CMD_LAYOUT_WYSIWYG, L"WYSIWYG\tCtrl+4");
    AppendMenuW(viewM, MF_STRING | (distractionFree ? MF_CHECKED : 0), CMD_DISTRACTION_FREE, L"Distraction-free mode\tF11");
    AppendMenuW(viewM, MF_STRING | (darkMode ? MF_CHECKED : 0), CMD_TOGGLE_DARK_MODE, L"Dark mode\tCtrl+Shift+M");
    HMENU dfColorMenu = CreatePopupMenu();
    for (int i = 0; i < kDfColorCount; ++i) {
        AppendMenuW(dfColorMenu, MF_STRING | (distractionFreeColor == i ? MF_CHECKED : 0), CMD_DF_COLOR_DEFAULT + i, kDfColors[i].name);
    }
    AppendMenuW(viewM, MF_POPUP, (UINT_PTR)dfColorMenu, L"Distraction-free background");
    AppendMenuW(viewM, MF_SEPARATOR, 0, nullptr);
    addMenuItem(viewM, CMD_ZOOM_IN, L"Zoom in\tCtrl++");
    addMenuItem(viewM, CMD_ZOOM_OUT, L"Zoom out\tCtrl+-");
    addMenuItem(viewM, CMD_ZOOM_RESET, L"Reset zoom\tCtrl+0");
    AppendMenuW(viewM, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(viewM, MF_STRING | (!sidebarCollapsed ? MF_CHECKED : 0), CMD_TOGGLE_SIDEBAR, L"Show sidebar\tCtrl+Shift+B");
    AppendMenuW(viewM, MF_STRING | (!listCollapsed ? MF_CHECKED : 0), CMD_TOGGLE_LIST, L"Show note list\tCtrl+Shift+L");
    AppendMenuW(viewM, MF_SEPARATOR, 0, nullptr);
    addMenuItem(viewM, CMD_FOCUS_SEARCH, L"Search notes\tCtrl+F");
    addMenuItem(viewM, CMD_FOCUS_EDITOR, L"Focus editor\tCtrl+E");
    addMenuItem(viewM, CMD_NOTE_PREV, L"Previous note\tAlt+Up");
    addMenuItem(viewM, CMD_NOTE_NEXT, L"Next note\tAlt+Down");
    AppendMenuW(viewM, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(viewM, MF_STRING | (sortDesc ? MF_CHECKED : 0), CMD_SORT_REVERSE, L"Reverse sort order");
    addMenuItem(viewM, CMD_MOVE_UP, L"Move note up (custom order)");
    addMenuItem(viewM, CMD_MOVE_DOWN, L"Move note down (custom order)");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)viewM, L"&View");

    HMENU nb = CreatePopupMenu();
    addMenuItem(nb, CMD_NEW_NOTEBOOK, L"New notebook...");
    addMenuItem(nb, CMD_NEW_TAG, L"New tag...");
    AppendMenuW(nb, MF_SEPARATOR, 0, nullptr);
    addMenuItem(nb, CMD_EMPTY_TRASH, L"Empty Trash...");
    addMenuItem(nb, CMD_RESOLVE_CONFLICTS, L"Resolve conflicts...");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)nb, L"&Notebook");

    HMENU help = CreatePopupMenu();
    addMenuItem(help, CMD_HELP_CONTENTS, L"JopXP Help\tF1");
    addMenuItem(help, CMD_HELP_SHORTCUTS, L"Keyboard shortcuts\tCtrl+F1");
    addMenuItem(help, CMD_ABOUT, L"About JopXP");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"&Help");
    return menu;
}

void JopApp::showHistory() {
    if (!hasNote) return;
    if (dirty) commitEditor(false);
    if (showHistoryDialog(this, currentNoteId)) {
        refreshAll(true, true);
        showToast(L"Version restored.");
    }
}

void JopApp::openHelp() {
    std::wstring exe = util::exeDir();
    std::wstring path = util::joinPath(exe, L"JopXP.chm");
    if (!util::fileExists(path)) path = util::joinPath(util::joinPath(exe, L"help"), L"JopXP.chm");
    if (!util::fileExists(path)) {
        showShortcuts();
        return;
    }
    typedef HWND (WINAPI *HtmlHelpFn)(HWND, LPCWSTR, UINT, DWORD_PTR);
    if (HMODULE hh = LoadLibraryW(L"hhctrl.ocx")) {
        FARPROC proc = GetProcAddress(hh, "HtmlHelpW");
        if (proc) {
            HtmlHelpFn fn = nullptr;
            memcpy(&fn, &proc, sizeof(fn));
            fn(hwnd, path.c_str(), 0, 0);
            return;
        }
    }
    ShellExecuteW(hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void JopApp::selectAdjacentNote(int delta) {
    if (items.empty()) return;
    int idx = -1;
    for (size_t i = 0; i < items.size(); ++i) if (items[i].id == currentNoteId) { idx = (int)i; break; }
    if (idx < 0) idx = 0;
    else idx += delta;
    if (idx < 0) idx = 0;
    if (idx >= (int)items.size()) idx = (int)items.size() - 1;
    if (items[idx].id == currentNoteId) return;
    if (dirty && hasNote) commitEditor(false);
    currentNoteId = items[idx].id;
    if (noteList) SendMessageW(noteList, LB_SETCURSEL, idx, 0);
    loadNote(currentNoteId);
}

void JopApp::showShortcuts() {
    const wchar_t* text =
        L"Keyboard shortcuts\n\n"
        L"Notes and files\n"
        L"  Ctrl+N            New note\n"
        L"  Ctrl+Shift+N      New notebook\n"
        L"  Ctrl+T            New tag\n"
        L"  Ctrl+S            Save the active note\n"
        L"  Ctrl+Shift+S      Synchronise now\n"
        L"  Ctrl+Shift+P      Print the active note\n"
        L"  Ctrl+Shift+D      Duplicate note\n"
        L"  Ctrl+Shift+F      Toggle favorite\n"
        L"  Ctrl+Shift+G      Toggle to-do note\n"
        L"  Ctrl+Shift+H      Note history\n"
        L"  Ctrl+Shift+I      Note properties\n"
        L"  Ctrl+,            Settings\n"
        L"  Ctrl+Q            Exit JopXP\n\n"
        L"Views\n"
        L"  Ctrl+1            Editor only\n"
        L"  Ctrl+2            Split\n"
        L"  Ctrl+4            WYSIWYG\n"
        L"  Ctrl++ / Ctrl+=   Zoom in\n"
        L"  Ctrl+-            Zoom out\n"
        L"  Ctrl+0            Reset zoom\n"
        L"  Ctrl+Mouse wheel  Zoom the active view\n"
        L"  F11               Distraction-free mode\n"
        L"  F2                Show or hide formatting icons in distraction-free mode\n"
        L"  Ctrl+Shift+M      Toggle dark mode\n"
        L"  Esc               Leave distraction-free mode\n"
        L"  Ctrl+Shift+B      Show or hide the sidebar\n"
        L"  Ctrl+Shift+L      Show or hide the note list\n"
        L"  Ctrl+E            Focus the editor or WYSIWYG view\n"
        L"  Ctrl+F / Ctrl+P   Search notes\n"
        L"  Alt+Up / Alt+Down Previous or next note\n"
        L"  Alt+Shift+Up/Down Move note in custom order\n\n"
        L"Formatting\n"
        L"  Ctrl+B            Bold\n"
        L"  Ctrl+I            Italic\n"
        L"  Ctrl+Shift+X      Strikethrough\n"
        L"  Ctrl+Shift+C      Inline code snippet\n"
        L"  Ctrl+Shift+Q      Quote\n"
        L"  Ctrl+Shift+U      Bulleted list\n"
        L"  Ctrl+Shift+O      Numbered list\n"
        L"  Ctrl+Shift+T      To-do checkbox\n"
        L"  Ctrl+K            Link\n"
        L"  Ctrl+Shift+A      Attach file\n\n"
        L"In the editor\n"
        L"  Tab               Insert two spaces\n"
        L"  Enter             Open the selected note from the list\n"
        L"  Delete            Move the selected note to Trash\n"
        L"  Esc               In search: clear the search\n"
        L"  F1                Open JopXP Help\n"
        L"  Ctrl+F1           This list\n\n"
        L"Tip: right-click a notebook, tag or note for more actions.";
    MessageBoxW(hwnd, text, L"Keyboard shortcuts", MB_OK | MB_ICONINFORMATION);
}

// ============================================================================
// Formatting
// ============================================================================

void JopApp::insertAtSelection(const std::wstring& text, int selectStartOffset, int selectLength) {
    if (!editor) return;
    CHARRANGE old = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&old);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)text.c_str());
    if (selectStartOffset >= 0) {
        CHARRANGE cr = { old.cpMin + selectStartOffset, old.cpMin + selectStartOffset + selectLength };
        SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(editor, EM_SCROLLCARET, 0, 0);
    }
}

void JopApp::formatWrap(const std::wstring& prefix, const std::wstring& suffix, const std::wstring& placeholder) {
    if (!ensureActiveNote()) return;
    SetFocus(editor);
    CHARRANGE cr = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    int len = std::max(0, (int)(cr.cpMax - cr.cpMin));
    std::wstring sel;
    if (len > 0) {
        sel.resize((size_t)len + 2, L'\0');
        TEXTRANGE tr;
        tr.chrg = cr;
        tr.lpstrText = &sel[0];
        int got = (int)SendMessageW(editor, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
        sel.resize((size_t)std::max(got, 0));
    }
    bool empty = sel.empty();
    std::wstring inner = empty ? placeholder : sel;
    std::wstring all = prefix + inner + suffix;
    // Use the editor's actual line ending style for the inserted text.
    all = toCrlf(all);
    insertAtSelection(all, empty ? (int)prefix.size() : -1, empty ? (int)inner.size() : 0);
    if (empty) {
        // The first inserted line starts at the old caret position; compensate if the
        // caret was not at a selection end.
    }
    handleEditorChange();
}

void JopApp::formatLinePrefix(const std::wstring& prefix) {
    if (!ensureActiveNote()) return;
    SetFocus(editor);
    CHARRANGE cr = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    int pos1 = (int)cr.cpMin, pos2 = (int)cr.cpMax;
    int firstLine = (int)SendMessageW(editor, EM_LINEFROMCHAR, pos1, 0);
    int lastPos = pos2 > pos1 ? pos2 - 1 : pos1;
    int lastLine = (int)SendMessageW(editor, EM_LINEFROMCHAR, lastPos, 0);
    int start = (int)SendMessageW(editor, EM_LINEINDEX, firstLine, 0);
    int end;
    if (lastLine > firstLine) {
        int li = (int)SendMessageW(editor, EM_LINEINDEX, lastLine, 0);
        end = li + (int)SendMessageW(editor, EM_LINELENGTH, li, 0);
    } else {
        end = start + (int)SendMessageW(editor, EM_LINELENGTH, start, 0);
    }
    if (start < 0 || end < start) return;
    std::wstring text((size_t)(end - start) + 2, L'\0');
    TEXTRANGE tr;
    tr.chrg.cpMin = start; tr.chrg.cpMax = end; tr.lpstrText = &text[0];
    int got = (int)SendMessageW(editor, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
    text.resize((size_t)std::max(got, 0));
    auto lines = util::split(text, L'\n', true);
    std::wstring joined;
    int n = 1;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::wstring line = lines[i];
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        std::wstring p = prefix;
        if (prefix == L"1. ") p = util::format(L"%d. ", n++);
        if (i) joined += L"\r\n";
        joined += p + line;
    }
    CHARRANGE sel = { start, end };
    SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&sel);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)joined.c_str());
    CHARRANGE after = { start, start + (int)joined.size() };
    SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&after);
    handleEditorChange();
}

void JopApp::formatCodeBlock() {
    if (!ensureActiveNote()) return;
    SetFocus(editor);
    CHARRANGE cr = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    int len = std::max(0, (int)(cr.cpMax - cr.cpMin));
    std::wstring sel = L"code";
    if (len > 0) {
        sel.resize((size_t)len + 2, L'\0');
        TEXTRANGE tr; tr.chrg = cr; tr.lpstrText = &sel[0];
        int got = (int)SendMessageW(editor, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
        sel.resize((size_t)std::max(got, 0));
    }
    bool needLead = false;
    if (cr.cpMin > 0) {
        wchar_t prev[4] = {};
        TEXTRANGE ptr = {};
        ptr.chrg.cpMin = cr.cpMin - 1;
        ptr.chrg.cpMax = cr.cpMin;
        ptr.lpstrText = prev;
        int got = (int)SendMessageW(editor, EM_GETTEXTRANGE, 0, (LPARAM)&ptr);
        if (got > 0 && prev[0] != L'\n' && prev[0] != L'\r') needLead = true;
    }
    std::wstring all = needLead ? L"\r\n```\r\n" : L"```\r\n";
    all += sel + L"\r\n```\r\n";
    insertAtSelection(all, -1, 0);
    handleEditorChange();
}

void JopApp::formatLink() {
    if (!ensureActiveNote()) return;
    SetFocus(editor);
    CHARRANGE cr = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    int len = std::max(0, (int)(cr.cpMax - cr.cpMin));
    std::wstring sel;
    if (len > 0) {
        sel.resize((size_t)len + 2, L'\0');
        TEXTRANGE tr; tr.chrg = cr; tr.lpstrText = &sel[0];
        int got = (int)SendMessageW(editor, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
        sel.resize((size_t)std::max(got, 0));
    }
    if (sel.empty()) {
        std::wstring all = L"[link text](https://)";
        // Select "link text".
        insertAtSelection(all, 1, 9);
    } else {
        std::wstring all = L"[" + sel + L"](https://)";
        int urlStart = 1 + (int)sel.size() + 3;
        insertAtSelection(all, urlStart, 8);
    }
    handleEditorChange();
}

void JopApp::attachFile() {
    if (!ensureActiveNote()) return;
    if (layoutMode == 3) { showToast(L"Switch to Editor or Split view to attach a file.", 3200); return; }
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Attach a file to this note";
    ofn.lpstrFilter = L"All files (*.*)\0*.*\0Images (*.png;*.jpg;*.jpeg;*.gif;*.bmp)\0*.png;*.jpg;*.jpeg;*.gif;*.bmp\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring err;
    std::wstring id = store.addResourceFromFile(currentNoteId, file, &err);
    if (id.empty()) { MessageBoxW(hwnd, err.c_str(), L"Attach file", MB_OK | MB_ICONERROR); return; }
    std::wstring name = util::baseName(file);
    std::wstring ext = util::extName(file);
    bool image = (ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"gif" || ext == L"bmp" || ext == L"webp" || ext == L"svg");
    std::wstring md = image ? L"![" + name + L"](:/" + id + L")" : L"[" + name + L"](:/" + id + L")";
    SetFocus(editor);
    CHARRANGE cr = {};
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    std::wstring ins = md + L"\r\n";
    insertAtSelection(ins, -1, 0);
    handleEditorChange();
    commitEditor(true);
    showToast(L"Attached " + name);
}

void JopApp::applyToolbarCommand(int cmd) {
    if (layoutMode == 3) {
        if (!ensureActiveNote()) return;
        if (wysiwygUnsafe) {
            showToast(L"WYSIWYG editing is off for this note. Use Editor or Split view.", 3200);
            return;
        }
        if (cmd == CMD_FORMAT_CODE) {
            if (!preview) return;
            SetFocus(preview);
            CHARRANGE cr = {};
            SendMessageW(preview, EM_EXGETSEL, 0, (LPARAM)&cr);
            if (cr.cpMax <= cr.cpMin) {
                SendMessageW(preview, EM_REPLACESEL, TRUE, (LPARAM)L"code");
                cr.cpMax = cr.cpMin + 4;
                SendMessageW(preview, EM_EXSETSEL, 0, (LPARAM)&cr);
            }
            CHARFORMAT2W cur = {};
            cur.cbSize = sizeof(cur);
            SendMessageW(preview, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cur);
            bool on = isMonoFace(cur.szFaceName);
            CHARFORMAT2W set = {};
            set.cbSize = sizeof(set);
            set.dwMask = CFM_FACE;
            wcscpy(set.szFaceName, on ? L"Tahoma" : L"Courier New");
            SendMessageW(preview, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&set);
            handleWysiwygChange();
            return;
        }
        if (cmd == CMD_FORMAT_CODE_BLOCK) {
            showToast(L"Switch to Editor or Split view for code blocks.", 3000);
            return;
        }
        DWORD mask = 0, effect = 0;
        if (cmd == CMD_FORMAT_BOLD) { mask = CFM_BOLD; effect = CFE_BOLD; }
        else if (cmd == CMD_FORMAT_ITALIC) { mask = CFM_ITALIC; effect = CFE_ITALIC; }
        else if (cmd == CMD_FORMAT_STRIKE) { mask = CFM_STRIKEOUT; effect = CFE_STRIKEOUT; }
        if (mask && preview) {
            SetFocus(preview);
            CHARFORMAT2W cf = {};
            cf.cbSize = sizeof(cf);
            cf.dwMask = mask;
            SendMessageW(preview, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
            bool on = (cf.dwEffects & effect) != 0;
            cf.dwMask = mask;
            cf.dwEffects = on ? 0 : effect;
            SendMessageW(preview, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
            handleWysiwygChange();
            return;
        }
        showToast(L"Switch to Editor or Split view for this formatting.", 3000);
        return;
    }
    switch (cmd) {
        case CMD_FORMAT_BOLD: formatWrap(L"**", L"**", L"bold text"); break;
        case CMD_FORMAT_ITALIC: formatWrap(L"*", L"*", L"italic text"); break;
        case CMD_FORMAT_STRIKE: formatWrap(L"~~", L"~~", L"struck text"); break;
        case CMD_FORMAT_CODE: formatWrap(L"`", L"`", L"code"); break;
        case CMD_FORMAT_CODE_BLOCK: formatCodeBlock(); break;
        case CMD_FORMAT_QUOTE: formatLinePrefix(L"> "); break;
        case CMD_FORMAT_BULLETS: formatLinePrefix(L"- "); break;
        case CMD_FORMAT_NUMBERS: formatLinePrefix(L"1. "); break;
        case CMD_FORMAT_TODO: formatLinePrefix(L"- [ ] "); break;
        case CMD_FORMAT_LINK: formatLink(); break;
        case CMD_ATTACH_FILE: attachFile(); break;
        default: break;
    }
}

// ============================================================================
// Search
// ============================================================================

void JopApp::focusSearch() {
    if (!searchEdit || distractionFree) return;
    SetFocus(searchEdit);
    SendMessageW(searchEdit, EM_SETSEL, 0, -1);
}

void JopApp::applySearchFromEdit() {
    if (loading) return;
    std::wstring q = util::trim(getWindowTextStr(searchEdit));
    KillTimer(hwnd, TIMER_SEARCH);
    if (q == searchText && view == ViewKind::Search) return;
    if (dirty && hasNote) commitEditor(false);
    searchText = q;
    if (q.empty()) {
        if (view == ViewKind::Search) { view = ViewKind::All; viewArg.clear(); }
    } else {
        view = ViewKind::Search;
        viewArg.clear();
    }
    refreshAll(true, false);
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}

// ============================================================================
// Commands
// ============================================================================

void JopApp::executeCommand(int cmd) {
    switch (cmd) {
        case CMD_NEW_NOTE: newNote(); break;
        case CMD_NEW_NOTEBOOK: newNotebook(); break;
        case CMD_NEW_TAG: newTag(); break;
        case CMD_SAVE: if (commitEditor(true)) showToast(L"Saved.", 1400); break;
        case CMD_SYNC: syncNow(); break;
        case CMD_FOCUS_SEARCH: focusSearch(); break;
        case CMD_FOCUS_EDITOR: if (hasNote && currentNote.deletedTime == 0) { if (layoutMode == 3) SetFocus(preview); else SetFocus(editor); } break;
        case CMD_SETTINGS: openSettings(false); break;
        case CMD_EXIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case CMD_IMPORT_JEX: importJexFile(); break;
        case CMD_IMPORT_MD: importMarkdownFolder(); break;
        case CMD_IMPORT_RAW: importRawFolder(); break;
        case CMD_IMPORT_ENEX: importEnexFile(); break;
        case CMD_IMPORT_HTML: importHtmlFolder(); break;
        case CMD_IMPORT_TXT: importTextFolder(); break;
        case CMD_IMPORT_NOTION: importNotionFolder(); break;
        case CMD_EXPORT_JEX: exportJexFile(); break;
        case CMD_EXPORT_MD: exportMarkdownFolder(); break;
        case CMD_EXPORT_HTML: exportHtmlFolder(); break;
        case CMD_PRINT: printCurrentNote(); break;
        case CMD_EXPORT_PDF: exportPdfCurrentNote(); break;
        case CMD_LAYOUT_EDITOR: setLayoutMode(0); break;
        case CMD_LAYOUT_SPLIT: setLayoutMode(1); break;
        case CMD_LAYOUT_WYSIWYG: setLayoutMode(3); break;
        case CMD_DISTRACTION_FREE: toggleDistractionFree(); break;
        case CMD_TOGGLE_DARK_MODE: toggleDarkMode(); break;
        case CMD_ZOOM_IN: zoomView(1); break;
        case CMD_ZOOM_OUT: zoomView(-1); break;
        case CMD_ZOOM_RESET: zoomView(0); break;
        case CMD_DF_COLOR_DEFAULT: setDistractionFreeColor(0); break;
        case CMD_DF_COLOR_GRAY: setDistractionFreeColor(1); break;
        case CMD_DF_COLOR_WARM: setDistractionFreeColor(2); break;
        case CMD_DF_COLOR_GREEN: setDistractionFreeColor(3); break;
        case CMD_DF_COLOR_BLUE: setDistractionFreeColor(4); break;
        case CMD_DF_COLOR_LAVENDER: setDistractionFreeColor(5); break;
        case CMD_DF_COLOR_ROSE: setDistractionFreeColor(6); break;
        case CMD_DF_COLOR_DARK: setDistractionFreeColor(7); break;
        case CMD_DF_TOOLBAR: if (distractionFree) toggleDistractionFreeToolbar(); break;
        case CMD_TOGGLE_SIDEBAR: if (!distractionFree) toggleSidebar(); break;
        case CMD_TOGGLE_LIST: if (!distractionFree) toggleNoteList(); break;
        case CMD_NOTE_PREV: selectAdjacentNote(-1); break;
        case CMD_NOTE_NEXT: selectAdjacentNote(1); break;
        case CMD_FORMAT_BOLD: applyToolbarCommand(CMD_FORMAT_BOLD); break;
        case CMD_FORMAT_ITALIC: applyToolbarCommand(CMD_FORMAT_ITALIC); break;
        case CMD_FORMAT_STRIKE: applyToolbarCommand(CMD_FORMAT_STRIKE); break;
        case CMD_FORMAT_CODE: applyToolbarCommand(CMD_FORMAT_CODE); break;
        case CMD_FORMAT_CODE_BLOCK: applyToolbarCommand(CMD_FORMAT_CODE_BLOCK); break;
        case CMD_FORMAT_QUOTE: applyToolbarCommand(CMD_FORMAT_QUOTE); break;
        case CMD_FORMAT_BULLETS: applyToolbarCommand(CMD_FORMAT_BULLETS); break;
        case CMD_FORMAT_NUMBERS: applyToolbarCommand(CMD_FORMAT_NUMBERS); break;
        case CMD_FORMAT_TODO: applyToolbarCommand(CMD_FORMAT_TODO); break;
        case CMD_FORMAT_LINK: applyToolbarCommand(CMD_FORMAT_LINK); break;
        case CMD_ATTACH_FILE: attachFile(); break;
        case CMD_TOGGLE_FAVORITE: toggleFavorite(); break;
        case CMD_TOGGLE_TODO: toggleTodo(); break;
        case CMD_SORT_UPDATED: sortBy = L"updated"; sortDesc = true; store.setSetting(L"ui.sortBy", sortBy); refreshNoteList(false); break;
        case CMD_SORT_CREATED: sortBy = L"created"; sortDesc = true; store.setSetting(L"ui.sortBy", sortBy); refreshNoteList(false); break;
        case CMD_SORT_TITLE: sortBy = L"title"; sortDesc = false; store.setSetting(L"ui.sortBy", sortBy); store.setIntSetting(L"ui.sortDesc", 0); refreshNoteList(false); break;
        case CMD_SORT_CUSTOM: sortBy = L"custom"; sortDesc = false; store.setSetting(L"ui.sortBy", sortBy); store.setIntSetting(L"ui.sortDesc", 0); refreshNoteList(false); break;
        case CMD_SORT_REVERSE: sortDesc = !sortDesc; store.setIntSetting(L"ui.sortDesc", sortDesc ? 1 : 0); refreshNoteList(false); break;
        case CMD_MOVE_UP: moveCurrentNote(-1); break;
        case CMD_MOVE_DOWN: moveCurrentNote(1); break;
        case CMD_NOTE_PROPERTIES: showNoteProperties(); break;
        case CMD_RESOLVE_CONFLICTS: resolveConflicts(); break;
        case CMD_RECORD_AUDIO: recordAudioNote(); break;
        case CMD_OCR_NOTE: ocrCurrentNote(); break;
        case CMD_PROFILE_NEW: newProfile(); break;
        case CMD_HISTORY: showHistory(); break;
        case CMD_DUPLICATE_NOTE: duplicateCurrentNote(); break;
        case CMD_DELETE_NOTE: deleteCurrentNote(false); break;
        case CMD_RESTORE_NOTE: restoreCurrentNote(); break;
        case CMD_DELETE_PERMANENT: deleteCurrentNote(true); break;
        case CMD_EMPTY_TRASH: emptyTrash(); break;
        case CMD_HELP_SHORTCUTS: showShortcuts(); break;
        case CMD_HELP_CONTENTS: openHelp(); break;
        case CMD_ABOUT: openSettings(false, nullptr, SETTINGS_ABOUT); break;
        case CMD_OPEN_DATA_FOLDER: ShellExecuteW(hwnd, L"open", dataDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        default:
            if (cmd >= 9000 && cmd < 9200) {
                auto ps = listProfiles(profileRoot);
                size_t i = (size_t)(cmd - 9000);
                if (i < ps.size()) switchProfile(ps[i]);
            }
            break;
    }
}

// ============================================================================
// Profiles, note properties, reminders, conflicts, audio, OCR, custom order
// ============================================================================

void JopApp::switchProfile(const std::wstring& name) {
    std::wstring n = util::trim(name);
    if (n.empty()) return;
    if (util::lower(n) == util::lower(profileName)) return;
    if (profileRoot.empty()) { showToast(L"No profile folder is set.", 4000); return; }
    if (dirty && hasNote) commitEditor(false);
    std::wstring target = profileRoot;
    if (util::lower(n) != L"default") {
        target = util::joinPath(util::joinPath(profileRoot, L"profiles"), n);
        if (!util::ensureDir(target)) { MessageBoxW(hwnd, L"Could not create the profile folder.", L"Profiles", MB_OK | MB_ICONERROR); return; }
    }
    util::writeFileText(util::joinPath(profileRoot, L"profile.txt"), n);
    std::wstring exe = util::joinPath(util::exeDir(), L"JopXP.exe");
    std::wstring cmd = L"\"" + exe + L"\" --data-dir \"" + profileRoot + L"\"";
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        MessageBoxW(hwnd, L"Could not start JopXP with the new profile.", L"Profiles", MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void JopApp::newProfile() {
    std::wstring name;
    if (!promptText(hwnd, L"New profile", L"Profile name (letters, numbers, spaces, - and _):", L"", name)) return;
    name = util::trim(name);
    if (name.empty()) return;
    if (util::lower(name) == L"default") { MessageBoxW(hwnd, L"\"Default\" is the name of the main profile.", L"New profile", MB_OK | MB_ICONINFORMATION); return; }
    for (wchar_t c : name) {
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L' ' || c == L'-' || c == L'_')) {
            MessageBoxW(hwnd, L"Use only letters, numbers, spaces, - and _ in a profile name.", L"New profile", MB_OK | MB_ICONINFORMATION);
            return;
        }
    }
    switchProfile(name);
}

void JopApp::showNoteProperties() {
    if (!hasNote) return;
    if (dirty) commitEditor(false);
    if (showNotePropertiesDialog(this, currentNoteId)) {
        currentNote = store.note(currentNoteId);
        updateNoteListItem();
        refreshSidebar();
        InvalidateRect(hwnd, nullptr, FALSE);
        showToast(L"Note properties saved.");
    }
}

void JopApp::resolveConflicts() {
    if (dirty && hasNote) commitEditor(false);
    if (showConflictsDialog(this)) {
        refreshAll(true, true);
        showToast(L"Conflicts updated.");
    }
}

static std::wstring fmtLocalDateTime(int64_t ms) {
    if (ms <= 0) return L"";
    time_t t = (time_t)(ms / 1000);
    struct tm* lt = localtime(&t);
    if (!lt) return L"";
    wchar_t b[64];
    _snwprintf(b, 63, L"%04d-%02d-%02d %02d:%02d", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min);
    b[63] = 0;
    return b;
}

void JopApp::checkReminders() {
    if (syncing) return;
    std::vector<Note> notes = store.allNotes();
    int64_t now = util::nowMs();
    std::wstring shown = store.getSetting(L"reminder.shown", L"");
    std::wstring keys = L"," + shown + L",";
    std::wstring add, msg;
    int count = 0;
    for (const auto& n : notes) {
        if (!n.isTodo || n.todoDue <= 0 || n.todoCompleted > 0 || n.deletedTime > 0) continue;
        if (n.todoDue > now) continue;
        std::wstring key = n.id + L":" + std::to_wstring((long long)n.todoDue);
        if (keys.find(L"," + key + L",") != std::wstring::npos) continue;
        add += L"," + key;
        ++count;
        if (count <= 6) {
            std::wstring t = util::trim(n.title);
            if (t.empty()) t = L"(Untitled)";
            msg += L"- " + t + L"  (due " + fmtLocalDateTime(n.todoDue) + L")\n";
        }
    }
    if (count == 0) return;
    std::wstring saved = shown + add;
    if (saved.size() > 4000) saved = saved.substr(saved.size() - 3000);
    store.setSetting(L"reminder.shown", saved);
    std::wstring text = L"To-do reminder\n\n" + msg;
    if (count > 6) text += util::format(L"... and %d more.\n", count - 6);
    text += L"\nOpen the note and choose Edit > Note properties to change the due date.";
    MessageBoxW(hwnd, text.c_str(), L"JopXP reminder", MB_OK | MB_ICONINFORMATION);
}

void JopApp::moveCurrentNote(int delta) {
    if (!hasNote || items.empty()) return;
    int idx = -1;
    for (size_t i = 0; i < items.size(); ++i) if (items[i].id == currentNoteId) { idx = (int)i; break; }
    if (idx < 0) return;
    int to = idx + delta;
    if (to < 0 || to >= (int)items.size()) { showToast(delta < 0 ? L"Note is already first." : L"Note is already last.", 1800); return; }
    std::vector<std::wstring> ids;
    ids.reserve(items.size());
    for (const auto& n : items) ids.push_back(n.id);
    std::swap(ids[idx], ids[to]);
    if (sortBy != L"custom") {
        sortBy = L"custom"; sortDesc = false;
        if (dirty) commitEditor(false);
        store.setSetting(L"ui.sortBy", sortBy);
        store.setIntSetting(L"ui.sortDesc", 0);
    }
    if (!store.setCustomOrder(ids)) { showToast(L"Could not save the note order.", 4000); return; }
    refreshNoteList(false);
    showToast(L"Custom order saved.");
}

void JopApp::recordAudioNote() {
    if (!ensureActiveNote()) return;
    if (currentNote.deletedTime > 0) { showToast(L"Restore the note before editing it.", 3000); return; }
    if (dirty) commitEditor(false);
    std::wstring wav, err;
    if (!showAudioRecorder(hwnd, wav, err)) {
        if (!err.empty()) MessageBoxW(hwnd, err.c_str(), L"Record audio note", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring addErr;
    std::wstring id = store.addResourceFromFile(currentNoteId, wav, &addErr);
    DeleteFileW(wav.c_str());
    if (id.empty()) { MessageBoxW(hwnd, addErr.c_str(), L"Record audio note", MB_OK | MB_ICONERROR); return; }
    SetFocus(editor);
    std::wstring ins = L"[Audio](:/" + id + L")\r\n";
    insertAtSelection(ins, -1, 0);
    handleEditorChange();
    commitEditor(true);
    showToast(L"Audio note attached.");
}

void JopApp::ocrCurrentNote() {
    if (!ensureActiveNote()) return;
    if (dirty) commitEditor(false);
    auto res = store.resourcesForNote(currentNoteId);
    std::vector<Resource> images;
    for (const auto& r : res) {
        std::wstring ext = util::lower(r.fileExtension);
        std::wstring mime = util::lower(r.mime);
        if (util::startsWith(mime, L"image/") || ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"gif" || ext == L"bmp" || ext == L"tif" || ext == L"tiff")
            images.push_back(r);
    }
    if (images.empty()) { showToast(L"No image attachments in this note.", 3000); return; }
    wchar_t tpath[MAX_PATH] = {};
    if (!SearchPathW(nullptr, L"tesseract.exe", nullptr, MAX_PATH, tpath, nullptr)) {
        std::wstring local = util::joinPath(util::exeDir(), L"tesseract.exe");
        if (!util::fileExists(local)) {
            MessageBoxW(hwnd, L"OCR needs Tesseract. Put tesseract.exe next to JopXP.exe or in the PATH, then try again.", L"OCR", MB_OK | MB_ICONINFORMATION);
            return;
        }
        wcscpy(tpath, local.c_str());
    }
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    int done = 0;
    std::wstring lastErr;
    {
        WaitCursor wait;
        for (size_t i = 0; i < images.size(); ++i) {
            std::wstring img = store.resourcePath(images[i]);
            if (img.empty() || !util::fileExists(img)) continue;
            std::wstring base = util::joinPath(tmpDir, L"jopxp-ocr-" + util::uuid32());
            std::wstring outTxt = base + L".txt";
            std::wstring cmd = L"\"" + std::wstring(tpath) + L"\" \"" + img + L"\" \"" + base + L"\"";
            STARTUPINFOW si = {};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = {};
            std::vector<wchar_t> cmdbuf(cmd.begin(), cmd.end());
            cmdbuf.push_back(0);
            if (!CreateProcessW(nullptr, cmdbuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                lastErr = L"Could not start tesseract.exe.";
                continue;
            }
            DWORD w = WaitForSingleObject(pi.hProcess, 60000);
            if (w == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            std::wstring text;
            if (util::readFileText(outTxt, text) && !util::trim(text).empty()) {
                store.setResourceOcr(images[i].id, util::trim(text));
                ++done;
            } else {
                lastErr = L"Tesseract returned no text.";
            }
            DeleteFileW(outTxt.c_str());
        }
    }
    if (done > 0) {
        refreshNoteList(false);
        showToast(util::format(L"OCR added text for %d %s.", done, done == 1 ? L"image" : L"images"), 4000);
    } else {
        showToast(lastErr.empty() ? L"OCR found no text." : lastErr, 4500);
    }
}

// ============================================================================
// Import and export commands
// ============================================================================

void JopApp::importJexFile() {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Import Joplin export";
    ofn.lpstrFilter = L"Joplin export (*.jex)\0*.jex\0All files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importJex(store, file);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import JEX", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s, %d %s, %d %s and %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes", r.folders, r.folders == 1 ? L"notebook" : L"notebooks", r.tags, r.tags == 1 ? L"tag" : L"tags", r.resources, r.resources == 1 ? L"attachment" : L"attachments");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5500);
}

void JopApp::importMarkdownFolder() {
    std::wstring dir;
    if (!ui::folderDialog(hwnd, L"Choose a folder of Markdown files to import", dir)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importMarkdownDir(store, dir, util::baseName(dir));
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import Markdown", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s and %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes", r.folders, r.folders == 1 ? L"notebook" : L"notebooks");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5000);
}

void JopApp::importRawFolder() {
    std::wstring dir;
    if (!ui::folderDialog(hwnd, L"Choose a Joplin RAW export folder to import", dir)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importRawDir(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import RAW", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s, %d %s and %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes", r.folders, r.folders == 1 ? L"notebook" : L"notebooks", r.tags, r.tags == 1 ? L"tag" : L"tags");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5000);
}

void JopApp::importEnexFile() {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Import Evernote export";
    ofn.lpstrFilter = L"Evernote export (*.enex)\0*.enex\0All files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importEnex(store, file);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import Evernote", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s and %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes", r.resources, r.resources == 1 ? L"attachment" : L"attachments");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5500);
}

void JopApp::importHtmlFolder() {
    std::wstring dir;
    if (!ui::folderDialog(hwnd, L"Choose a folder of HTML files to import", dir)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importHtmlFiles(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import HTML", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5000);
}

void JopApp::importTextFolder() {
    std::wstring dir;
    if (!ui::folderDialog(hwnd, L"Choose a folder of plain text files to import", dir)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importTextFiles(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import text", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5000);
}

void JopApp::importNotionFolder() {
    std::wstring dir;
    if (!ui::folderDialog(hwnd, L"Choose an unzipped Notion export folder", dir)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ImportResult r = importNotionFiles(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Import failed.\n\n" + r.error).c_str(), L"Import Notion", MB_OK | MB_ICONERROR); return; }
    refreshAll(true, false);
    std::wstring msg = util::format(L"Imported %d %s and %d %s.", r.notes, r.notes == 1 ? L"note" : L"notes", r.folders, r.folders == 1 ? L"notebook" : L"notebooks");
    if (!r.warnings.empty()) msg += util::format(L"\n%d items were skipped.", (int)r.warnings.size());
    showToast(msg, 5500);
}

void JopApp::exportJexFile() {
    std::wstring def = ui::defaultExportName(L"JopXP-export", L"jex");
    wchar_t file[MAX_PATH] = {};
    wcsncpy(file, def.c_str(), MAX_PATH - 1);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Export Joplin archive";
    ofn.lpstrFilter = L"Joplin export (*.jex)\0*.jex\0All files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"jex";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&ofn)) return;
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ExportResult r = exportJex(store, file);
    if (!r.ok) { MessageBoxW(hwnd, (L"Export failed.\n\n" + r.error).c_str(), L"Export JEX", MB_OK | MB_ICONERROR); return; }
    showToast(util::format(L"Exported %d %s and %d %s to JEX.", r.notes, r.notes == 1 ? L"note" : L"notes", r.resources, r.resources == 1 ? L"attachment" : L"attachments"), 5000);
}

void JopApp::exportMarkdownFolder() {
    std::wstring base;
    if (!ui::folderDialog(hwnd, L"Choose where to create the Markdown export folder", base)) return;
    std::wstring dir = util::joinPath(base, L"JopXP-Markdown-" + util::timestampForExport());
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ExportResult r = exportMarkdownDir(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Export failed.\n\n" + r.error).c_str(), L"Export Markdown", MB_OK | MB_ICONERROR); return; }
    showToast(util::format(L"Exported %d %s to %s", r.notes, r.notes == 1 ? L"note" : L"notes", dir.c_str()), 6000);
}

void JopApp::exportHtmlFolder() {
    std::wstring base;
    if (!ui::folderDialog(hwnd, L"Choose where to create the HTML export folder", base)) return;
    std::wstring dir = util::joinPath(base, L"JopXP-HTML-" + util::timestampForExport());
    if (dirty && hasNote) commitEditor(false);
    WaitCursor wait;
    ExportResult r = exportHtmlDir(store, dir);
    if (!r.ok) { MessageBoxW(hwnd, (L"Export failed.\n\n" + r.error).c_str(), L"Export HTML", MB_OK | MB_ICONERROR); return; }
    showToast(util::format(L"Exported %d %s to %s", r.notes, r.notes == 1 ? L"note" : L"notes", dir.c_str()), 6000);
}

// ============================================================================
// Settings / dialogs entry
// ============================================================================

bool JopApp::noteRtfForPage(int contentWidthPx, int fontPt, std::wstring& rtfOut) {
    if (!hasNote) return false;
    if (dirty) commitEditor(false);
    Note n = store.note(currentNoteId);
    if (n.id.empty()) return false;
    int maxImageW = std::max(120, contentWidthPx - 24);
    rtfOut = md::renderRtf(n.body, fontPt,
        [this](const std::wstring& src, int maxW) { return ui::rtfImageForUrl(store, src, maxW); }, maxImageW);
    return true;
}

void JopApp::printCurrentNote() {
    if (!hasNote) { showToast(L"Open a note first.", 2500); return; }
    if (currentNote.deletedTime > 0) { showToast(L"Restore the note before printing.", 2500); return; }
    std::wstring rtf;
    if (!noteRtfForPage(1300, previewFontSize * 2, rtf)) { MessageBoxW(hwnd, L"Cannot prepare this note for printing.", L"Print", MB_OK | MB_ICONERROR); return; }
    std::wstring title = util::trim(currentNote.title);
    if (title.empty()) title = L"Untitled";
    std::wstring err;
    bool done = printpdf::printRtf(hwnd, richEditClass, rtf, title, err,
        [](void* h) { ui::attachRichEditImageStorage((HWND)h); });
    if (!done && !err.empty()) MessageBoxW(hwnd, (L"Printing failed.\n\n" + err).c_str(), L"Print", MB_OK | MB_ICONERROR);
}

void JopApp::exportPdfCurrentNote() {
    if (!hasNote) { showToast(L"Open a note first.", 2500); return; }
    if (currentNote.deletedTime > 0) { showToast(L"Restore the note before exporting.", 2500); return; }
    if (dirty) commitEditor(false);
    std::wstring title = util::trim(currentNote.title);
    if (title.empty()) title = L"Untitled";
    std::wstring def = ui::sanitizeFileName(title) + L".pdf";
    wchar_t file[MAX_PATH] = {};
    wcsncpy(file, def.c_str(), MAX_PATH - 1);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Export note as PDF";
    ofn.lpstrFilter = L"PDF document (*.pdf)\0*.pdf\0All files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"pdf";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&ofn)) return;
    WaitCursor wait;
    std::wstring rtf;
    if (!noteRtfForPage(1300, previewFontSize * 2, rtf)) {
        MessageBoxW(hwnd, L"Cannot prepare this note for PDF export.", L"Export PDF", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring err;
    if (!printpdf::rtfToPdf(richEditClass, rtf, file, title, err,
        [](void* h) { ui::attachRichEditImageStorage((HWND)h); })) {
        MessageBoxW(hwnd, (L"PDF export failed.\n\n" + err).c_str(), L"Export PDF", MB_OK | MB_ICONERROR);
        return;
    }
    showToast(L"Exported the note to PDF.", 3000);
}

void JopApp::openSettings(bool syncPage, bool* syncRequested, int page) {
    if (dirty && hasNote) commitEditor(false);
    bool requestSync = false;
    showSettingsDialog(this, syncPage, &requestSync, page);
    applySettings();
    if (syncRequested) *syncRequested = requestSync;
    else if (requestSync) syncNow();
}

// ============================================================================
// Sync
// ============================================================================

SyncConfig JopApp::syncConfig() const {
    SyncConfig c;
    c.target = store.getSetting(L"sync.target", L"none");
    c.folderPath = store.getSetting(L"sync.folder.path", L"");
    std::wstring target = util::lower(util::trim(c.target));
    if (target == L"joplinserver" || target == L"joplincloud") {
        c.url = store.getSetting(L"sync.joplinserver.url", L"");
        c.username = store.getSetting(L"sync.joplinserver.username", L"");
        c.password = util::unprotectSecret(store.getSetting(L"sync.joplinserver.password", L""));
    } else if (target == L"s3" || target == L"amazon_s3") {
        c.s3Endpoint = store.getSetting(L"sync.s3.endpoint", L"");
        c.s3AccessKey = store.getSetting(L"sync.s3.accessKey", L"");
        c.s3SecretKey = util::unprotectSecret(store.getSetting(L"sync.s3.secretKey", L""));
        c.s3Bucket = store.getSetting(L"sync.s3.bucket", L"");
        c.s3Region = store.getSetting(L"sync.s3.region", L"us-east-1");
        c.s3ForcePathStyle = store.getIntSetting(L"sync.s3.forcePathStyle", 1) != 0;
    } else if (target == L"dropbox") {
        c.dropboxAppKey = store.getSetting(L"sync.dropbox.appKey", L"");
        c.dropboxAppSecret = util::unprotectSecret(store.getSetting(L"sync.dropbox.appSecret", L""));
        c.dropboxRefreshToken = util::unprotectSecret(store.getSetting(L"sync.dropbox.refreshToken", L""));
    } else if (target == L"onedrive") {
        c.oneDriveClientId = store.getSetting(L"sync.onedrive.clientId", L"");
        c.oneDriveClientSecret = util::unprotectSecret(store.getSetting(L"sync.onedrive.clientSecret", L""));
        c.oneDriveRefreshToken = util::unprotectSecret(store.getSetting(L"sync.onedrive.refreshToken", L""));
    } else {
        c.url = store.getSetting(L"sync.webdav.url", L"");
        c.username = store.getSetting(L"sync.webdav.username", L"");
        c.password = util::unprotectSecret(store.getSetting(L"sync.webdav.password", L""));
    }
    c.allowSelfSigned = store.getIntSetting(L"sync.allowSelfSigned", 0) != 0;
    c.e2eeEnabled = store.getIntSetting(L"sync.e2ee.enabled", 0) != 0;
    c.e2eePassword = util::unprotectSecret(store.getSetting(L"sync.e2ee.password", L""));
    return c;
}

void JopApp::setSyncStatusFromStore() {
    std::wstring target = store.getSetting(L"sync.target", L"none");
    if (syncing) { syncStatusText = syncProgress.empty() ? L"Syncing..." : syncProgress; return; }
    if (target.empty() || target == L"none") { syncStatusText = L"Sync is off - open Settings to set it up"; return; }
    std::wstring last = store.getSetting(L"sync.last", L"");
    std::wstring status = store.getSetting(L"sync.lastStatus", L"");
    if (status == L"error") {
        std::wstring err = store.getSetting(L"sync.lastError", L"unknown error");
        if (err.size() > 90) err = err.substr(0, 87) + L"...";
        syncStatusText = L"Sync failed: " + err;
    } else if (last.empty()) syncStatusText = L"Not synced yet";
    else syncStatusText = L"Synced " + util::relativeTime(_wtoi64(last.c_str()));
}

void JopApp::syncNow() {
    if (syncing) {
        if (syncCancel) syncCancel->store(true);
        syncProgress = L"Cancelling sync...";
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }
    if (dirty && hasNote) commitEditor(true);
    SyncConfig cfg = syncConfig();
    if (cfg.target.empty() || cfg.target == L"none") {
        bool req = false;
        showSettingsDialog(this, true, &req);
        applySettings();
        cfg = syncConfig();
        if (cfg.target.empty() || cfg.target == L"none") return;
        if (!req) { /* user saved settings; continue with sync below if target is set */ }
    }
    std::wstring target = util::lower(util::trim(cfg.target));
    if (target == L"webdav" && cfg.url.empty()) {
        MessageBoxW(hwnd, L"Enter the WebDAV URL in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if ((target == L"joplinserver" || target == L"joplincloud") && (cfg.url.empty() || cfg.username.empty())) {
        MessageBoxW(hwnd, L"Enter the Joplin Server URL and email in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (target == L"folder" && cfg.folderPath.empty()) {
        MessageBoxW(hwnd, L"Choose a sync folder in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if ((target == L"s3" || target == L"amazon_s3") && (cfg.s3Bucket.empty() || cfg.s3AccessKey.empty() || cfg.s3SecretKey.empty())) {
        MessageBoxW(hwnd, L"Enter the S3 bucket, access key and secret key in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (target == L"dropbox" && (cfg.dropboxAppKey.empty() || cfg.dropboxAppSecret.empty() || cfg.dropboxRefreshToken.empty())) {
        MessageBoxW(hwnd, L"Enter the Dropbox app key, app secret and refresh token in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (target == L"onedrive" && (cfg.oneDriveClientId.empty() || cfg.oneDriveRefreshToken.empty())) {
        MessageBoxW(hwnd, L"Enter the OneDrive client ID and refresh token in Settings before syncing.", L"Sync", MB_OK | MB_ICONINFORMATION);
        return;
    }
    startSyncThread(cfg);
}

void JopApp::startSyncThread(const SyncConfig& cfg) {
    if (syncing) return;
    if (syncThread.joinable()) syncThread.join();
    syncing = true;
    syncProgress = L"Starting sync...";
    syncCancel = std::make_shared<std::atomic<bool>>(false);
    setSyncStatusFromStore();
    InvalidateRect(hwnd, nullptr, FALSE);
    util::logLine(L"Sync started (" + cfg.target + L")");
    HWND target = hwnd;
    auto cancel = syncCancel;
    std::wstring dataDir = store.dataDir();
    syncThread = std::thread([cfg, target, cancel, dataDir]() {
        SyncCallbacks cb;
        cb.cancelled = [cancel]() { return cancel->load(); };
        cb.progress = [target](const std::wstring& line) {
            std::wstring* copy = new std::wstring(line);
            if (!PostMessageW(target, WM_APP_SYNC_PROGRESS, 0, (LPARAM)copy)) delete copy;
        };
        SyncResult* res = new SyncResult();
        try {
            // Use a separate SQLite connection on the worker thread. The UI thread
            // keeps its own connection, so neither thread shares mutable Store state.
            Store syncStore;
            std::wstring openErr;
            if (!syncStore.open(dataDir, &openErr)) {
                res->ok = false;
                res->error = L"Cannot open the note database for sync: " + openErr;
            } else {
                *res = syncWithTarget(syncStore, cfg, cb);
                syncStore.close();
            }
        } catch (...) {
            res->ok = false;
            res->error = L"Unexpected error during sync.";
        }
        if (!PostMessageW(target, WM_APP_SYNC_DONE, 0, (LPARAM)res)) delete res;
    });
}

void JopApp::finishSync(SyncResult* res) {
    if (syncThread.joinable()) syncThread.join();
    syncing = false;
    syncProgress.clear();
    syncCancel.reset();
    std::unique_ptr<SyncResult> result(res);
    int64_t now = util::nowMs();
    store.setSetting(L"sync.lastAttempt", util::format(L"%I64d", now));
    if (result) {
        if (!result->rotatedRefreshToken.empty()) {
            store.setSetting(L"sync.onedrive.refreshToken", util::protectSecret(result->rotatedRefreshToken));
        }
        if (result->ok) {
            store.setSetting(L"sync.last", util::format(L"%I64d", now));
            store.setSetting(L"sync.lastStatus", L"ok");
            store.setSetting(L"sync.lastError", L"");
            util::logLine(L"Sync done: " + result->summary());
            refreshAll(true, false);
            showToast(L"Sync complete. " + result->summary(), 5000);
        } else if (result->cancelled) {
            store.setSetting(L"sync.lastStatus", store.getSetting(L"sync.last", L"").empty() ? L"" : L"ok");
            showToast(L"Sync cancelled.", 3000);
        } else {
            store.setSetting(L"sync.lastStatus", L"error");
            store.setSetting(L"sync.lastError", result->error);
            util::logLine(L"Sync failed: " + result->error);
            setSyncStatusFromStore();
            InvalidateRect(hwnd, nullptr, FALSE);
            std::wstring msg = L"Synchronisation failed.\n\n" + result->error;
            if (result->summary().size() > 0) msg += L"\n\n" + result->summary();
            MessageBoxW(hwnd, msg.c_str(), L"Sync", MB_OK | MB_ICONERROR);
            return;
        }
    }
    setSyncStatusFromStore();
    if (layoutMode != 0 && hasNote) renderPreview();
    layoutChildren();
    InvalidateRect(hwnd, nullptr, FALSE);
}
