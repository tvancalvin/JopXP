// JopXP - modal dialogs: text prompt, settings, note history
#include "ui.h"
#include "core/i18n.h"
#include "core/markdown.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <gdiplus.h>
#include <mmsystem.h>
#include <algorithm>
#include <ctime>
#include <memory>

using namespace Gdiplus;

namespace {

struct WaitCursor {
    HCURSOR old = nullptr;
    WaitCursor() { old = SetCursor(LoadCursorW(nullptr, IDC_WAIT)); }
    ~WaitCursor() { if (old) SetCursor(old); }
};

inline Color DGC(COLORREF c, int a = 255) { return Color((BYTE)a, GetRValue(c), GetGValue(c), GetBValue(c)); }
const COLORREF D_BG = RGB(247, 248, 250);
const COLORREF D_WHITE = RGB(255, 255, 255);
const COLORREF D_BORDER = RGB(225, 228, 232);
const COLORREF D_TEXT = RGB(31, 35, 40);
const COLORREF D_MUTED = RGB(107, 114, 128);
const COLORREF D_FAINT = RGB(148, 163, 184);
const COLORREF D_ACCENT = RGB(37, 99, 235);
const COLORREF D_ACCENT_DARK = RGB(29, 78, 216);
const COLORREF D_ACCENT_SOFT = RGB(232, 240, 254);
const COLORREF D_DANGER = RGB(220, 38, 38);
const COLORREF D_AMBER = RGB(217, 119, 6);

void dFillRound(Graphics& g, const RectF& r, float rad, const Color& c) {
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

void dTxt(Graphics& g, const std::wstring& s, Font* f, const RectF& r, const Color& c, int align = 0,
          bool ellipsis = true, bool vcenter = true, bool wrap = false, int lineLimit = 0) {
    if (s.empty() || !f) return;
    StringFormat sf;
    sf.SetHotkeyPrefix(HotkeyPrefixNone);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetAlignment(align == 0 ? StringAlignmentNear : (align == 1 ? StringAlignmentCenter : StringAlignmentFar));
    sf.SetLineAlignment(vcenter ? StringAlignmentCenter : StringAlignmentNear);
    if (wrap) { sf.SetFormatFlags(lineLimit > 0 ? StringFormatFlagsLineLimit : (StringFormatFlags)0); sf.SetTrimming(StringTrimmingEllipsisWord); }
    SolidBrush br(c);
    g.DrawString(s.c_str(), (INT)s.size(), f, r, &sf, &br);
}

bool runModal(HWND dlg, HWND owner) {
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    MSG msg;
    while (IsWindow(dlg)) {
        BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) { if (r == 0) PostQuitMessage((int)msg.wParam); break; }
        if (IsDialogMessageW(dlg, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    return true;
}

HFONT makeUiFont(int pt, bool bold = false) { return ui::makeFont(pt, bold); }

std::wstring getText(HWND h) {
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s((size_t)n + 1, L'\0');
    int got = GetWindowTextW(h, &s[0], n + 1);
    s.resize((size_t)std::max(got, 0));
    return s;
}

struct HistoryRtfCookie { std::string bytes; size_t pos = 0; };

DWORD CALLBACK RtfInCallback2(DWORD_PTR dwCookie, LPBYTE pbBuff, LONG cb, LONG* pcb) {
    HistoryRtfCookie* c = (HistoryRtfCookie*)dwCookie;
    size_t remaining = c->bytes.size() - std::min(c->bytes.size(), c->pos);
    size_t take = std::min(remaining, (size_t)cb);
    if (take > 0) { memcpy(pbBuff, c->bytes.data() + c->pos, take); c->pos += take; }
    *pcb = (LONG)take;
    return 0;
}

void loadRtfPreview(HWND hwnd, const std::wstring& rtf) {
    bool readOnly = (GetWindowLongW(hwnd, GWL_STYLE) & ES_READONLY) != 0;
    if (readOnly) SendMessageW(hwnd, EM_SETREADONLY, FALSE, 0);
    HistoryRtfCookie cookie;
    cookie.bytes = util::narrow(rtf);
    EDITSTREAM es = {};
    es.dwCookie = (DWORD_PTR)&cookie;
    es.pfnCallback = RtfInCallback2;
    SendMessageW(hwnd, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    if (readOnly) SendMessageW(hwnd, EM_SETREADONLY, TRUE, 0);
    CHARRANGE cr = { 0, 0 };
    SendMessageW(hwnd, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0);
}

// ============================================================================
// Text prompt
// ============================================================================

struct PromptState {
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HFONT font = nullptr;
    HBRUSH bg = nullptr;
    std::wstring label, initial, value;
    bool result = false;
    bool built = false;
};

LRESULT CALLBACK PromptProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    PromptState* st = (PromptState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (PromptState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            st->font = makeUiFont(10, false);
            st->bg = CreateSolidBrush(D_BG);
            HWND lab = CreateWindowExW(0, L"STATIC", st->label.c_str(), WS_CHILD | WS_VISIBLE, 20, 18, 400, 22, h, nullptr, nullptr, nullptr);
            st->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->initial.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 20, 48, 400, 26, h, (HMENU)3101, nullptr, nullptr);
            HWND ok = CreateWindowExW(0, L"BUTTON", i18n::tr(L"OK").c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 244, 96, 84, 28, h, (HMENU)IDOK, nullptr, nullptr);
            HWND cancel = CreateWindowExW(0, L"BUTTON", i18n::tr(L"Cancel").c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP, 336, 96, 84, 28, h, (HMENU)IDCANCEL, nullptr, nullptr);
            SendMessageW(lab, WM_SETFONT, (WPARAM)st->font, TRUE);
            SendMessageW(st->edit, WM_SETFONT, (WPARAM)st->font, TRUE);
            SendMessageW(ok, WM_SETFONT, (WPARAM)st->font, TRUE);
            SendMessageW(cancel, WM_SETFONT, (WPARAM)st->font, TRUE);
            st->built = true;
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp);
            if (id == IDOK) {
                std::wstring v = util::trim(getText(st->edit));
                if (v.empty()) { MessageBeep(MB_ICONWARNING); SetFocus(st->edit); return 0; }
                st->value = v; st->result = true; DestroyWindow(h); return 0;
            }
            if (id == IDCANCEL) { st->result = false; DestroyWindow(h); return 0; }
            break;
        }
        case WM_CLOSE:
            if (st) st->result = false;
            DestroyWindow(h);
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            SetTextColor((HDC)wp, D_TEXT);
            return (LRESULT)(st ? st->bg : GetStockObject(WHITE_BRUSH));
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc; GetClientRect(h, &rc);
            FillRect(dc, &rc, st && st->bg ? st->bg : (HBRUSH)GetStockObject(WHITE_BRUSH));
            EndPaint(h, &ps);
            return 0;
        }
        case WM_NCDESTROY:
            if (st) { if (st->font) DeleteObject(st->font); if (st->bg) DeleteObject(st->bg); st->font = nullptr; st->bg = nullptr; st->hwnd = nullptr; }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void registerOnce(const wchar_t* name, WNDPROC proc) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

// ============================================================================
// Settings dialog
// ============================================================================

enum { PAGE_GENERAL = SETTINGS_GENERAL, PAGE_SYNC = SETTINGS_SYNC, PAGE_APPEARANCE = SETTINGS_APPEARANCE, PAGE_BACKUP = SETTINGS_BACKUP, PAGE_ABOUT = SETTINGS_ABOUT };

struct SettingsState {
    JopApp* app = nullptr;
    HWND hwnd = nullptr;
    int page = PAGE_GENERAL;
    bool saved = false;
    bool requestSync = false;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HBRUSH bg = nullptr;
    HBRUSH white = nullptr;
    Gdiplus::FontFamily* family = nullptr;
    Gdiplus::Font* fH1 = nullptr;
    Gdiplus::Font* fBody = nullptr;
    Gdiplus::Font* fBold = nullptr;
    Gdiplus::Font* fSmall = nullptr;
    Gdiplus::Font* fNav = nullptr;
    Gdiplus::Font* fNavBold = nullptr;
    Gdiplus::Font* fTiny = nullptr;

    HWND target = nullptr, url = nullptr, user = nullptr, pass = nullptr, folder = nullptr, interval = nullptr, autoSync = nullptr,
         allowSelf = nullptr, testBtn = nullptr, browseBtn = nullptr, syncNowBtn = nullptr;
    HWND extra1 = nullptr, extra2 = nullptr, pathStyle = nullptr;
    HWND e2eeCheck = nullptr, e2eePass = nullptr;
    HWND confirm = nullptr, restore = nullptr, language = nullptr;
    HWND editorSize = nullptr, previewSize = nullptr, counts = nullptr, lineNumbers = nullptr;
    HWND statusPosition = nullptr, statusCounts = nullptr, resetAppearance = nullptr;
    HWND backupAuto = nullptr, backupInterval = nullptr, backupKeep = nullptr, backupNowBtn = nullptr, backupRestoreBtn = nullptr, backupOpenBtn = nullptr, backupList = nullptr;
    std::vector<std::wstring> backupListPaths;
    HWND openData = nullptr;
    bool built = false;
    // Values for each sync target so switching the combo box does not lose edits.
    // Indices: 0 url, 1 user, 2 pass, 3 extra1, 4 extra2.
    // 1 WebDAV: url, user, pass
    // 3 Joplin Server: url, user, pass
    // 4 S3: url=endpoint, user=access key, pass=secret key, extra1=bucket, extra2=region
    // 5 Dropbox: user=app key, pass=app secret, extra1=refresh token
    // 6 OneDrive: user=client ID, pass=client secret, extra1=refresh token
    std::wstring vals[7][5];
    std::wstring folderPath;
    int fieldsTarget = 0;
};

std::wstring targetKey(int sel) {
    switch (sel) {
        case 1: return L"webdav";
        case 2: return L"folder";
        case 3: return L"joplinserver";
        case 4: return L"s3";
        case 5: return L"dropbox";
        case 6: return L"onedrive";
        default: return L"none";
    }
}
int targetIndex(const std::wstring& key) {
    std::wstring k = util::lower(util::trim(key));
    if (k == L"webdav") return 1;
    if (k == L"folder") return 2;
    if (k == L"joplinserver" || k == L"joplincloud") return 3;
    if (k == L"s3" || k == L"amazon_s3") return 4;
    if (k == L"dropbox") return 5;
    if (k == L"onedrive") return 6;
    return 0;
}

const int ID_TARGET = 3001, ID_URL = 3002, ID_USER = 3003, ID_PASS = 3004, ID_FOLDER = 3005, ID_INTERVAL = 3006,
          ID_AUTOSYNC = 3007, ID_TEST = 3008, ID_BROWSE = 3009, ID_SYNCNOW = 3010, ID_ALLOWSELF = 3011,
          ID_E2EE = 3012, ID_E2EEPASS = 3013, ID_EXTRA1 = 3014, ID_EXTRA2 = 3015, ID_PATHSYLE = 3016,
          ID_CONFIRM = 3021, ID_RESTORE = 3022, ID_EDITORSIZE = 3031, ID_PREVIEWSIZE = 3032, ID_COUNTS = 3033,
          ID_RESETAPPEAR = 3034, ID_LINENUMBERS = 3035, ID_STATPOS = 3036, ID_STATCOUNTS = 3037,
          ID_OPENDATA = 3041, ID_LANGUAGE = 3042, ID_BACKUPAUTO = 3051, ID_BACKUPINTERVAL = 3052,
          ID_BACKUPKEEP = 3053, ID_BACKUPNOW = 3054, ID_BACKUPRESTORE = 3055, ID_BACKUPOPEN = 3056,
          ID_BACKUPLIST = 3057, ID_NAV_BASE = 3060;

struct SyncFieldDef { HWND ctrl; std::wstring label; };
const int SYNC_FIELD_Y = 154, SYNC_FIELD_PITCH = 38;
struct SyncFieldPos { int x, y, w; }; // y is the edit control top; label sits 15 px above it
SyncFieldPos syncFieldPos(int tg, int i, int x0, int rw) {
    if (tg == 4) {
        // S3 has five fields; place them in two columns so the page fits 800x600.
        int colW = (rw - 12) / 2;
        int col = i % 2;
        int row = i / 2;
        return { x0 + col * (colW + 12), SYNC_FIELD_Y + row * SYNC_FIELD_PITCH + 15, colW };
    }
    return { x0, SYNC_FIELD_Y + i * SYNC_FIELD_PITCH + 15, rw };
}

std::vector<SyncFieldDef> syncFieldsFor(SettingsState* st, int tg) {
    std::vector<SyncFieldDef> f;
    if (tg == 1) {
        f.push_back({ st->url, i18n::tr(L"WebDAV URL") });
        f.push_back({ st->user, i18n::tr(L"Username") });
        f.push_back({ st->pass, i18n::tr(L"Password or app password") });
    } else if (tg == 2) {
        f.push_back({ st->folder, i18n::tr(L"Sync folder") });
    } else if (tg == 3) {
        f.push_back({ st->url, i18n::tr(L"Server URL") });
        f.push_back({ st->user, i18n::tr(L"Email") });
        f.push_back({ st->pass, i18n::tr(L"Password") });
    } else if (tg == 4) {
        f.push_back({ st->extra1, i18n::tr(L"Bucket") });
        f.push_back({ st->extra2, i18n::tr(L"Region (e.g. us-east-1)") });
        f.push_back({ st->url, i18n::tr(L"Endpoint URL (optional)") });
        f.push_back({ st->user, i18n::tr(L"Access key") });
        f.push_back({ st->pass, i18n::tr(L"Secret key") });
    } else if (tg == 5) {
        f.push_back({ st->user, i18n::tr(L"App key") });
        f.push_back({ st->pass, i18n::tr(L"App secret") });
        f.push_back({ st->extra1, i18n::tr(L"Refresh token") });
    } else if (tg == 6) {
        f.push_back({ st->user, i18n::tr(L"Client ID") });
        f.push_back({ st->pass, i18n::tr(L"Client secret (optional)") });
        f.push_back({ st->extra1, i18n::tr(L"Refresh token") });
    }
    return f;
}

void captureSettingsFields(SettingsState* st) {
    if (!st || !st->built) return;
    int t = st->fieldsTarget;
    if (t < 1 || t > 6) return;
    if (t == 2) { st->folderPath = util::trim(getText(st->folder)); return; }
    st->vals[t][0] = util::trim(getText(st->url));
    st->vals[t][1] = util::trim(getText(st->user));
    st->vals[t][2] = (t == 1 || t == 3) ? getText(st->pass) : util::trim(getText(st->pass));
    st->vals[t][3] = util::trim(getText(st->extra1));
    st->vals[t][4] = util::trim(getText(st->extra2));
}

void loadSettingsFields(SettingsState* st, int tg) {
    if (tg >= 1 && tg <= 6) {
        if (tg == 2) SetWindowTextW(st->folder, st->folderPath.c_str());
        else {
            SetWindowTextW(st->url, st->vals[tg][0].c_str());
            SetWindowTextW(st->user, st->vals[tg][1].c_str());
            SetWindowTextW(st->pass, st->vals[tg][2].c_str());
            SetWindowTextW(st->extra1, st->vals[tg][3].c_str());
            SetWindowTextW(st->extra2, st->vals[tg][4].c_str());
        }
        st->fieldsTarget = tg;
    } else {
        st->fieldsTarget = 0;
    }
}

void settingsLayoutPage(SettingsState* st) {
    if (!st || !st->built) return;
    RECT rc; GetClientRect(st->hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    int x0 = 184, rw = w - x0 - 28;
    auto show = [](HWND h, bool s) { if (h) ShowWindow(h, s ? SW_SHOW : SW_HIDE); };
    int tg = (int)SendMessageW(st->target, CB_GETCURSEL, 0, 0);
    bool syncPage = st->page == PAGE_SYNC;
    bool folder = syncPage && tg == 2;
    bool remote = syncPage && tg >= 1 && tg != 2;

    show(st->target, syncPage);
    show(st->url, false); show(st->user, false); show(st->pass, false);
    show(st->extra1, false); show(st->extra2, false);
    show(st->folder, false); show(st->browseBtn, false);
    if (syncPage) {
        std::vector<SyncFieldDef> fields = syncFieldsFor(st, tg);
        for (size_t i = 0; i < fields.size(); ++i) {
            SyncFieldPos pos = syncFieldPos(tg, (int)i, x0, rw);
            int width = pos.w;
            if (fields[i].ctrl == st->folder && width > 96) width -= 96;
            show(fields[i].ctrl, true);
            MoveWindow(fields[i].ctrl, pos.x, pos.y, width, 22, TRUE);
        }
        if (folder) {
            show(st->browseBtn, true);
            SyncFieldPos p0 = syncFieldPos(tg, 0, x0, rw);
            MoveWindow(st->browseBtn, p0.x + rw - 88, p0.y - 1, 88, 24, TRUE);
        }
    }
    show(st->pathStyle, syncPage && tg == 4);
    show(st->allowSelf, remote);
    show(st->interval, syncPage && tg != 0); show(st->autoSync, syncPage && tg != 0);
    show(st->testBtn, syncPage && tg != 0); show(st->syncNowBtn, syncPage && tg != 0);
    show(st->e2eeCheck, syncPage && tg != 0); show(st->e2eePass, syncPage && tg != 0);
    show(st->confirm, st->page == PAGE_GENERAL); show(st->restore, st->page == PAGE_GENERAL);
    show(st->language, st->page == PAGE_GENERAL);
    if (st->page == PAGE_GENERAL) {
        MoveWindow(st->language, x0 + 230, 78, 200, 120, TRUE);
        MoveWindow(st->confirm, x0, 150, rw, 22, TRUE);
        MoveWindow(st->restore, x0, 180, rw, 22, TRUE);
    }
    bool appearancePage = st->page == PAGE_APPEARANCE;
    show(st->editorSize, appearancePage); show(st->previewSize, appearancePage);
    show(st->counts, appearancePage); show(st->lineNumbers, appearancePage);
    show(st->statusPosition, appearancePage); show(st->statusCounts, appearancePage);
    show(st->resetAppearance, appearancePage);
    bool backupPage = st->page == PAGE_BACKUP;
    show(st->backupAuto, backupPage); show(st->backupInterval, backupPage); show(st->backupKeep, backupPage);
    show(st->backupNowBtn, backupPage); show(st->backupRestoreBtn, backupPage); show(st->backupOpenBtn, backupPage);
    show(st->backupList, backupPage);
    show(st->openData, st->page == PAGE_ABOUT);

    if (syncPage) {
        if (tg == 4) {
            SyncFieldPos last = syncFieldPos(tg, 4, x0, rw);
            int colW = (rw - 12) / 2;
            MoveWindow(st->pathStyle, x0 + colW + 12, last.y, colW, 20, TRUE);
        }
        MoveWindow(st->allowSelf, x0, 276, rw, 20, TRUE);
        MoveWindow(st->interval, x0 + 230, 300, 60, 22, TRUE);
        MoveWindow(st->autoSync, x0, 326, rw, 20, TRUE);
        MoveWindow(st->e2eeCheck, x0, 350, rw, 20, TRUE);
        MoveWindow(st->e2eePass, x0 + 230, 374, rw - 230, 22, TRUE);
        MoveWindow(st->testBtn, x0, 404, 132, 26, TRUE);
        MoveWindow(st->syncNowBtn, x0 + 142, 404, 112, 26, TRUE);
    }
    if (st->page == PAGE_APPEARANCE) {
        MoveWindow(st->editorSize, x0 + 230, 108, 60, 24, TRUE);
        MoveWindow(st->previewSize, x0 + 230, 154, 60, 24, TRUE);
        MoveWindow(st->counts, x0, 198, rw, 22, TRUE);
        MoveWindow(st->lineNumbers, x0, 226, rw, 22, TRUE);
        MoveWindow(st->statusPosition, x0, 254, rw, 22, TRUE);
        MoveWindow(st->statusCounts, x0, 282, rw, 22, TRUE);
        MoveWindow(st->resetAppearance, x0, 324, 150, 28, TRUE);
    }
    if (st->page == PAGE_BACKUP) {
        MoveWindow(st->backupAuto, x0, 112, rw, 22, TRUE);
        MoveWindow(st->backupInterval, x0 + 230, 144, 60, 22, TRUE);
        MoveWindow(st->backupKeep, x0 + 230, 176, 60, 22, TRUE);
        MoveWindow(st->backupNowBtn, x0, 214, 112, 28, TRUE);
        MoveWindow(st->backupRestoreBtn, x0 + 122, 214, 150, 28, TRUE);
        MoveWindow(st->backupOpenBtn, x0 + 282, 214, 150, 28, TRUE);
        MoveWindow(st->backupList, x0, 256, rw, 170, TRUE);
    }
    if (st->page == PAGE_ABOUT) {
        MoveWindow(st->openData, x0, h - 148, 150, 28, TRUE);
    }
}

void refreshBackupList(SettingsState* st) {
    if (!st || !st->backupList) return;
    st->backupListPaths.clear();
    SendMessageW(st->backupList, LB_RESETCONTENT, 0, 0);
    auto list = st->app->store.listBackups();
    for (const auto& b : list) {
        st->backupListPaths.push_back(b.path);
        std::wstring line = b.name + L"    " + util::humanSize(b.size) + L"    " + util::formatDateTime(b.modified, true, true);
        SendMessageW(st->backupList, LB_ADDSTRING, 0, (LPARAM)line.c_str());
    }
    if (!list.empty()) SendMessageW(st->backupList, LB_SETCURSEL, 0, 0);
}

void saveBackupSettings(SettingsState* st) {
    if (!st || !st->app || !st->backupAuto) return;
    Store& S = st->app->store;
    S.setIntSetting(L"backup.auto", SendMessageW(st->backupAuto, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    int hours = _wtoi(util::trim(getText(st->backupInterval)).c_str());
    if (hours < 1) hours = 1;
    if (hours > 720) hours = 720;
    int keep = _wtoi(util::trim(getText(st->backupKeep)).c_str());
    if (keep < 1) keep = 1;
    if (keep > 50) keep = 50;
    S.setIntSetting(L"backup.intervalHours", hours);
    S.setIntSetting(L"backup.keep", keep);
}

void settingsPageFromNav(SettingsState* st, int page) {
    st->page = page;
    settingsLayoutPage(st);
    if (page == PAGE_BACKUP) refreshBackupList(st);
    InvalidateRect(st->hwnd, nullptr, FALSE);
}

std::wstring activeTargetSignature(SettingsState* st, int tg, SyncConfig* cfgOut = nullptr) {
    std::wstring t = targetKey(tg);
    std::wstring sig = t;
    SyncConfig tmp;
    SyncConfig& c = cfgOut ? *cfgOut : tmp;
    c.target = t;
    c.allowSelfSigned = SendMessageW(st->allowSelf, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (tg == 1) {
        c.url = st->vals[1][0]; c.username = st->vals[1][1]; c.password = st->vals[1][2];
        sig += L"|" + c.url + L"|" + c.username + L"|" + c.password;
    } else if (tg == 2) {
        c.folderPath = st->folderPath;
        sig += L"|" + c.folderPath;
    } else if (tg == 3) {
        c.url = st->vals[3][0]; c.username = st->vals[3][1]; c.password = st->vals[3][2];
        sig += L"|" + c.url + L"|" + c.username + L"|" + c.password;
    } else if (tg == 4) {
        c.s3Endpoint = st->vals[4][0]; c.s3AccessKey = st->vals[4][1]; c.s3SecretKey = st->vals[4][2];
        c.s3Bucket = st->vals[4][3]; c.s3Region = st->vals[4][4];
        c.s3ForcePathStyle = SendMessageW(st->pathStyle, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (c.s3Region.empty()) c.s3Region = L"us-east-1";
        sig += L"|" + c.s3Endpoint + L"|" + c.s3AccessKey + L"|" + c.s3SecretKey + L"|" + c.s3Bucket + L"|" + c.s3Region + (c.s3ForcePathStyle ? L"|1" : L"|0");
    } else if (tg == 5) {
        c.dropboxAppKey = st->vals[5][1]; c.dropboxAppSecret = st->vals[5][2]; c.dropboxRefreshToken = st->vals[5][3];
        sig += L"|" + c.dropboxAppKey + L"|" + c.dropboxAppSecret + L"|" + c.dropboxRefreshToken;
    } else if (tg == 6) {
        c.oneDriveClientId = st->vals[6][1]; c.oneDriveClientSecret = st->vals[6][2]; c.oneDriveRefreshToken = st->vals[6][3];
        sig += L"|" + c.oneDriveClientId + L"|" + c.oneDriveClientSecret + L"|" + c.oneDriveRefreshToken;
    }
    return sig;
}

bool saveSettingsFromUi(SettingsState* st, bool requestSync) {
    JopApp* app = st->app;
    Store& S = app->store;
    int tg = (int)SendMessageW(st->target, CB_GETCURSEL, 0, 0);
    std::wstring newTarget = targetKey(tg);
    captureSettingsFields(st);
    auto fail = [&](const std::wstring& msg, HWND focus) {
        MessageBoxW(st->hwnd, msg.c_str(), i18n::tr(L"Settings").c_str(), MB_OK | MB_ICONINFORMATION);
        settingsPageFromNav(st, PAGE_SYNC);
        if (focus) SetFocus(focus);
        return false;
    };
    if (tg == 1 && st->vals[1][0].empty()) return fail(i18n::tr(L"Enter the WebDAV URL, for example https://example.com/joplin"), st->url);
    if (tg == 2 && st->folderPath.empty()) return fail(i18n::tr(L"Choose a folder for the local sync target."), st->folder);
    if (tg == 3) {
        if (st->vals[3][0].empty()) return fail(i18n::tr(L"Enter the Joplin Server URL, for example https://joplin.example.com"), st->url);
        if (st->vals[3][1].empty()) return fail(i18n::tr(L"Enter the email address for your Joplin Server account."), st->user);
        if (st->vals[3][2].empty()) return fail(i18n::tr(L"Enter the password for your Joplin Server account."), st->pass);
    }
    if (tg == 4) {
        if (st->vals[4][3].empty()) return fail(i18n::tr(L"Enter the S3 bucket name."), st->extra1);
        if (st->vals[4][1].empty()) return fail(i18n::tr(L"Enter the S3 access key."), st->user);
        if (st->vals[4][2].empty()) return fail(i18n::tr(L"Enter the S3 secret key."), st->pass);
        if (st->vals[4][4].empty()) st->vals[4][4] = L"us-east-1";
    }
    if (tg == 5) {
        if (st->vals[5][1].empty()) return fail(i18n::tr(L"Enter the Dropbox app key."), st->user);
        if (st->vals[5][2].empty()) return fail(i18n::tr(L"Enter the Dropbox app secret."), st->pass);
        if (st->vals[5][3].empty()) return fail(i18n::tr(L"Enter the Dropbox refresh token."), st->extra1);
    }
    if (tg == 6) {
        if (st->vals[6][1].empty()) return fail(i18n::tr(L"Enter the OneDrive client ID."), st->user);
        if (st->vals[6][3].empty()) return fail(i18n::tr(L"Enter the OneDrive refresh token."), st->extra1);
    }

    // Validate the encryption password before writing any settings, so a failed
    // Save does not leave the sync configuration partly changed.
    bool e2eeOn = SendMessageW(st->e2eeCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::wstring e2eePass = getText(st->e2eePass);
    if (e2eePass.empty() && e2eeOn && S.getIntSetting(L"sync.e2ee.enabled", 0) != 0) {
        e2eePass = util::unprotectSecret(S.getSetting(L"sync.e2ee.password", L""));
    }
    if (e2eeOn && util::trim(e2eePass).empty()) return fail(i18n::tr(L"Enter an encryption password. JopXP needs it to encrypt and decrypt your notes on the sync target."), st->e2eePass);

    // Compare the selected target's old settings with the new ones before saving.
    std::wstring oldTarget = util::lower(S.getSetting(L"sync.target", L"none"));
    int oldTg = targetIndex(oldTarget);
    std::wstring oldSig = oldTarget;
    auto oldSecret = [&](const wchar_t* key) { return util::unprotectSecret(S.getSetting(key, L"")); };
    if (oldTg == 1) oldSig += L"|" + S.getSetting(L"sync.webdav.url", L"") + L"|" + S.getSetting(L"sync.webdav.username", L"") + L"|" + oldSecret(L"sync.webdav.password");
    else if (oldTg == 2) oldSig += L"|" + S.getSetting(L"sync.folder.path", L"");
    else if (oldTg == 3) oldSig += L"|" + S.getSetting(L"sync.joplinserver.url", L"") + L"|" + S.getSetting(L"sync.joplinserver.username", L"") + L"|" + oldSecret(L"sync.joplinserver.password");
    else if (oldTg == 4) oldSig += L"|" + S.getSetting(L"sync.s3.endpoint", L"") + L"|" + S.getSetting(L"sync.s3.accessKey", L"") + L"|" + oldSecret(L"sync.s3.secretKey") + L"|" + S.getSetting(L"sync.s3.bucket", L"") + L"|" + S.getSetting(L"sync.s3.region", L"us-east-1") + (S.getIntSetting(L"sync.s3.forcePathStyle", 1) ? L"|1" : L"|0");
    else if (oldTg == 5) oldSig += L"|" + S.getSetting(L"sync.dropbox.appKey", L"") + L"|" + oldSecret(L"sync.dropbox.appSecret") + L"|" + oldSecret(L"sync.dropbox.refreshToken");
    else if (oldTg == 6) oldSig += L"|" + S.getSetting(L"sync.onedrive.clientId", L"") + L"|" + oldSecret(L"sync.onedrive.clientSecret") + L"|" + oldSecret(L"sync.onedrive.refreshToken");
    std::wstring newSig = activeTargetSignature(st, tg);

    S.setSetting(L"sync.target", newTarget);
    S.setSetting(L"sync.webdav.url", st->vals[1][0]);
    S.setSetting(L"sync.webdav.username", st->vals[1][1]);
    S.setSetting(L"sync.webdav.password", util::protectSecret(st->vals[1][2]));
    S.setSetting(L"sync.joplinserver.url", st->vals[3][0]);
    S.setSetting(L"sync.joplinserver.username", st->vals[3][1]);
    S.setSetting(L"sync.joplinserver.password", util::protectSecret(st->vals[3][2]));
    S.setSetting(L"sync.folder.path", st->folderPath);
    S.setSetting(L"sync.s3.endpoint", st->vals[4][0]);
    S.setSetting(L"sync.s3.accessKey", st->vals[4][1]);
    S.setSetting(L"sync.s3.secretKey", util::protectSecret(st->vals[4][2]));
    S.setSetting(L"sync.s3.bucket", st->vals[4][3]);
    S.setSetting(L"sync.s3.region", st->vals[4][4].empty() ? L"us-east-1" : st->vals[4][4]);
    S.setIntSetting(L"sync.s3.forcePathStyle", SendMessageW(st->pathStyle, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setSetting(L"sync.dropbox.appKey", st->vals[5][1]);
    S.setSetting(L"sync.dropbox.appSecret", util::protectSecret(st->vals[5][2]));
    S.setSetting(L"sync.dropbox.refreshToken", util::protectSecret(st->vals[5][3]));
    S.setSetting(L"sync.onedrive.clientId", st->vals[6][1]);
    S.setSetting(L"sync.onedrive.clientSecret", util::protectSecret(st->vals[6][2]));
    S.setSetting(L"sync.onedrive.refreshToken", util::protectSecret(st->vals[6][3]));
    S.setIntSetting(L"sync.auto", SendMessageW(st->autoSync, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    int mins = _wtoi(util::trim(getText(st->interval)).c_str());
    if (mins < 1) mins = 5;
    if (mins > 1440) mins = 1440;
    S.setIntSetting(L"sync.interval", mins);
    S.setIntSetting(L"sync.allowSelfSigned", SendMessageW(st->allowSelf, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setIntSetting(L"sync.e2ee.enabled", e2eeOn ? 1 : 0);
    S.setSetting(L"sync.e2ee.password", util::protectSecret(e2eePass));

    S.setIntSetting(L"ui.confirmDelete", SendMessageW(st->confirm, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setIntSetting(L"ui.restoreSelection", SendMessageW(st->restore, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    int langSel = (int)SendMessageW(st->language, CB_GETCURSEL, 0, 0);
    const auto& langs = i18n::languages();
    std::wstring langCode = L"en";
    if (langSel >= 0 && langSel < (int)langs.size()) langCode = langs[(size_t)langSel].code;
    S.setSetting(L"ui.language", langCode);
    S.setIntSetting(L"ui.showCounts", SendMessageW(st->counts, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setIntSetting(L"editor.lineNumbers", SendMessageW(st->lineNumbers, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setIntSetting(L"ui.statusPosition", SendMessageW(st->statusPosition, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    S.setIntSetting(L"ui.statusCounts", SendMessageW(st->statusCounts, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    saveBackupSettings(st);

    int es = _wtoi(util::trim(getText(st->editorSize)).c_str());
    if (es < 8) es = 8;
    if (es > 24) es = 24;
    int ps = _wtoi(util::trim(getText(st->previewSize)).c_str());
    if (ps < 8) ps = 8;
    if (ps > 20) ps = 20;
    S.setIntSetting(L"editor.fontSize", es);
    S.setIntSetting(L"editor.previewFontSize", ps);

    if (oldTarget != newTarget || oldSig != newSig) {
        S.clearSyncTimes();
        S.setSetting(L"sync.last", L"");
        S.setSetting(L"sync.lastStatus", L"");
        S.setSetting(L"sync.lastError", L"");
    }
    st->saved = true;
    st->requestSync = requestSync;
    util::logLine(L"Settings saved (sync target: " + newTarget + L")");
    return true;
}

void settingsTestConnection(SettingsState* st) {
    int tg = (int)SendMessageW(st->target, CB_GETCURSEL, 0, 0);
    std::wstring title = i18n::tr(L"Test connection");
    if (tg == 0) { MessageBoxW(st->hwnd, i18n::tr(L"Choose a sync target first.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
    captureSettingsFields(st);
    std::wstring err;
    if (tg == 2) {
        std::wstring p = st->folderPath;
        if (p.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Choose a folder first.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        if (util::ensureDir(p)) MessageBoxW(st->hwnd, i18n::tr(L"Folder OK. JopXP can write to this sync folder.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
        else MessageBoxW(st->hwnd, i18n::tr(L"JopXP cannot create or open this folder.").c_str(), title.c_str(), MB_OK | MB_ICONERROR);
        return;
    }
    SyncConfig cfg;
    activeTargetSignature(st, tg, &cfg);
    WaitCursor wait;
    bool ok = false;
    std::wstring okMsg = i18n::tr(L"Connection OK.");
    if (tg == 1) {
        if (cfg.url.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the WebDAV URL first.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        ok = testWebDav(cfg, err);
        okMsg = i18n::tr(L"Connection OK. The WebDAV folder is reachable.");
    } else if (tg == 3) {
        if (cfg.url.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the Joplin Server URL first.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        if (cfg.username.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the email address for your Joplin Server account.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        if (cfg.password.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the password for your Joplin Server account.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        ok = testJoplinServer(cfg, err);
        okMsg = i18n::tr(L"Connection OK. Logged in to Joplin Server.");
    } else if (tg == 4) {
        if (cfg.s3Bucket.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the S3 bucket name first.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        if (cfg.s3AccessKey.empty() || cfg.s3SecretKey.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the S3 access key and secret key.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        ok = testS3(cfg, err);
        okMsg = i18n::tr(L"Connection OK. The S3 bucket is reachable.");
    } else if (tg == 5) {
        if (cfg.dropboxAppKey.empty() || cfg.dropboxAppSecret.empty() || cfg.dropboxRefreshToken.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the Dropbox app key, app secret and refresh token.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        ok = testDropbox(cfg, err);
        okMsg = i18n::tr(L"Connection OK. Signed in to Dropbox.");
    } else if (tg == 6) {
        if (cfg.oneDriveClientId.empty() || cfg.oneDriveRefreshToken.empty()) { MessageBoxW(st->hwnd, i18n::tr(L"Enter the OneDrive client ID and refresh token.").c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
        ok = testOneDrive(cfg, err);
        okMsg = i18n::tr(L"Connection OK. Signed in to OneDrive.");
    }
    if (ok) MessageBoxW(st->hwnd, okMsg.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
    else MessageBoxW(st->hwnd, i18n::trf(L"Could not connect.\n\n%s", err.c_str()).c_str(), title.c_str(), MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsState* st = (SettingsState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (SettingsState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            HINSTANCE inst = GetModuleHandleW(nullptr);
            st->font = makeUiFont(9, false);
            st->fontBold = makeUiFont(9, true);
            st->bg = CreateSolidBrush(D_BG);
            st->white = CreateSolidBrush(D_WHITE);
            Gdiplus::FontFamily probe(L"Segoe UI");
            st->family = new Gdiplus::FontFamily(probe.IsAvailable() ? L"Segoe UI" : L"Tahoma");
            st->fH1 = new Font(st->family, 20.0f, FontStyleBold, UnitPixel);
            st->fBody = new Font(st->family, 13.0f, FontStyleRegular, UnitPixel);
            st->fBold = new Font(st->family, 13.0f, FontStyleBold, UnitPixel);
            st->fSmall = new Font(st->family, 12.0f, FontStyleRegular, UnitPixel);
            st->fNav = new Font(st->family, 13.5f, FontStyleRegular, UnitPixel);
            st->fNavBold = new Font(st->family, 13.5f, FontStyleBold, UnitPixel);
            st->fTiny = new Font(st->family, 10.5f, FontStyleRegular, UnitPixel);

            auto mk = [&](const wchar_t* cls, const std::wstring& text, DWORD style, int x, int y, int w, int hh, int id, DWORD ex = 0) -> HWND {
                HWND c = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | style, x, y, w, hh, h, (HMENU)(INT_PTR)id, inst, nullptr);
                if (c) SendMessageW(c, WM_SETFONT, (WPARAM)st->font, TRUE);
                return c;
            };
            Store& S = st->app->store;

            st->vals[1][0] = S.getSetting(L"sync.webdav.url", L"");
            st->vals[1][1] = S.getSetting(L"sync.webdav.username", L"");
            st->vals[1][2] = util::unprotectSecret(S.getSetting(L"sync.webdav.password", L""));
            st->folderPath = S.getSetting(L"sync.folder.path", L"");
            st->vals[3][0] = S.getSetting(L"sync.joplinserver.url", L"");
            st->vals[3][1] = S.getSetting(L"sync.joplinserver.username", L"");
            st->vals[3][2] = util::unprotectSecret(S.getSetting(L"sync.joplinserver.password", L""));
            st->vals[4][0] = S.getSetting(L"sync.s3.endpoint", L"");
            st->vals[4][1] = S.getSetting(L"sync.s3.accessKey", L"");
            st->vals[4][2] = util::unprotectSecret(S.getSetting(L"sync.s3.secretKey", L""));
            st->vals[4][3] = S.getSetting(L"sync.s3.bucket", L"");
            st->vals[4][4] = S.getSetting(L"sync.s3.region", L"");
            st->vals[5][1] = S.getSetting(L"sync.dropbox.appKey", L"");
            st->vals[5][2] = util::unprotectSecret(S.getSetting(L"sync.dropbox.appSecret", L""));
            st->vals[5][3] = util::unprotectSecret(S.getSetting(L"sync.dropbox.refreshToken", L""));
            st->vals[6][1] = S.getSetting(L"sync.onedrive.clientId", L"");
            st->vals[6][2] = util::unprotectSecret(S.getSetting(L"sync.onedrive.clientSecret", L""));
            st->vals[6][3] = util::unprotectSecret(S.getSetting(L"sync.onedrive.refreshToken", L""));
            int initTg = targetIndex(S.getSetting(L"sync.target", L"none"));
            st->target = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 184, 100, 300, 180, ID_TARGET);
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"None (sync is off)").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"WebDAV (Nextcloud, ownCloud, Apache, nginx)").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"Local folder (Joplin format)").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"Joplin Server / Joplin Cloud").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"S3-compatible storage (AWS S3, MinIO, Wasabi)").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"Dropbox (own app key and refresh token)").c_str());
            SendMessageW(st->target, CB_ADDSTRING, 0, (LPARAM)i18n::tr(L"OneDrive (own app registration and refresh token)").c_str());
            SendMessageW(st->target, CB_SETCURSEL, initTg, 0);
            st->language = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 184, 78, 200, 120, ID_LANGUAGE);
            int langSel = 0;
            const auto& langs = i18n::languages();
            for (size_t i = 0; i < langs.size(); ++i) {
                SendMessageW(st->language, CB_ADDSTRING, 0, (LPARAM)langs[i].name);
                if (i18n::current() == langs[i].code) langSel = (int)i;
            }
            SendMessageW(st->language, CB_SETCURSEL, langSel, 0);
            st->url = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, 184, 168, 300, 24, ID_URL);
            st->folder = mk(L"EDIT", st->folderPath, WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, 184, 168, 300, 24, ID_FOLDER);
            st->browseBtn = mk(L"BUTTON", i18n::tr(L"Browse..."), WS_TABSTOP | BS_PUSHBUTTON, 492, 167, 88, 26, ID_BROWSE);
            st->user = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, 184, 218, 300, 24, ID_USER);
            st->pass = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD | WS_BORDER, 184, 268, 300, 24, ID_PASS);
            st->extra1 = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, 184, 318, 300, 24, ID_EXTRA1);
            st->extra2 = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, 184, 368, 300, 24, ID_EXTRA2);
            loadSettingsFields(st, initTg);
            st->allowSelf = mk(L"BUTTON", i18n::tr(L"Allow self-signed HTTPS certificates"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 370, 380, 20, ID_ALLOWSELF);
            SendMessageW(st->allowSelf, BM_SETCHECK, S.getIntSetting(L"sync.allowSelfSigned", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->pathStyle = mk(L"BUTTON", i18n::tr(L"Path-style URLs (MinIO, some S3)"), WS_TABSTOP | BS_AUTOCHECKBOX, 420, 245, 232, 20, ID_PATHSYLE);
            SendMessageW(st->pathStyle, BM_SETCHECK, S.getIntSetting(L"sync.s3.forcePathStyle", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->interval = mk(L"EDIT", util::format(L"%d", std::max(1, S.getIntSetting(L"sync.interval", 5))), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, 414, 322, 60, 22, ID_INTERVAL);
            st->autoSync = mk(L"BUTTON", i18n::tr(L"Sync automatically in the background (at most once per interval)"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 342, 420, 20, ID_AUTOSYNC);
            SendMessageW(st->autoSync, BM_SETCHECK, S.getIntSetting(L"sync.auto", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->e2eeCheck = mk(L"BUTTON", i18n::tr(L"Encrypt notes on the sync target (end-to-end encryption)"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 360, 420, 20, ID_E2EE);
            SendMessageW(st->e2eeCheck, BM_SETCHECK, S.getIntSetting(L"sync.e2ee.enabled", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->e2eePass = mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD | WS_BORDER, 414, 380, 238, 22, ID_E2EEPASS);
            st->testBtn = mk(L"BUTTON", i18n::tr(L"Test connection"), WS_TABSTOP | BS_PUSHBUTTON, 184, 406, 132, 26, ID_TEST);
            st->syncNowBtn = mk(L"BUTTON", i18n::tr(L"Sync now"), WS_TABSTOP | BS_PUSHBUTTON, 326, 406, 112, 26, ID_SYNCNOW);

            st->confirm = mk(L"BUTTON", i18n::tr(L"Ask before deleting a note, notebook or tag"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 150, 420, 22, ID_CONFIRM);
            SendMessageW(st->confirm, BM_SETCHECK, S.getIntSetting(L"ui.confirmDelete", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->restore = mk(L"BUTTON", i18n::tr(L"Remember the last selected note and restore it at startup"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 180, 420, 22, ID_RESTORE);
            SendMessageW(st->restore, BM_SETCHECK, S.getIntSetting(L"ui.restoreSelection", 1) ? BST_CHECKED : BST_UNCHECKED, 0);

            st->editorSize = mk(L"EDIT", util::format(L"%d", st->app->editorFontSize), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, 414, 108, 60, 24, ID_EDITORSIZE);
            st->previewSize = mk(L"EDIT", util::format(L"%d", st->app->previewFontSize), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, 414, 154, 60, 24, ID_PREVIEWSIZE);
            st->counts = mk(L"BUTTON", i18n::tr(L"Show note counts next to notebooks and tags"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 198, 420, 22, ID_COUNTS);
            SendMessageW(st->counts, BM_SETCHECK, S.getIntSetting(L"ui.showCounts", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->lineNumbers = mk(L"BUTTON", i18n::tr(L"Show line numbers in the editor"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 226, 420, 22, ID_LINENUMBERS);
            SendMessageW(st->lineNumbers, BM_SETCHECK, S.getIntSetting(L"editor.lineNumbers", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->statusPosition = mk(L"BUTTON", i18n::tr(L"Show line and column position in the status bar"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 254, 420, 22, ID_STATPOS);
            SendMessageW(st->statusPosition, BM_SETCHECK, S.getIntSetting(L"ui.statusPosition", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->statusCounts = mk(L"BUTTON", i18n::tr(L"Show word and character counts in the status bar"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 282, 420, 22, ID_STATCOUNTS);
            SendMessageW(st->statusCounts, BM_SETCHECK, S.getIntSetting(L"ui.statusCounts", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->resetAppearance = mk(L"BUTTON", i18n::tr(L"Reset to defaults"), WS_TABSTOP | BS_PUSHBUTTON, 184, 324, 150, 28, ID_RESETAPPEAR);

            st->backupAuto = mk(L"BUTTON", i18n::tr(L"Back up automatically"), WS_TABSTOP | BS_AUTOCHECKBOX, 184, 112, 420, 22, ID_BACKUPAUTO);
            SendMessageW(st->backupAuto, BM_SETCHECK, S.getIntSetting(L"backup.auto", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
            st->backupInterval = mk(L"EDIT", util::format(L"%d", std::max(1, S.getIntSetting(L"backup.intervalHours", 24))), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, 414, 144, 60, 22, ID_BACKUPINTERVAL);
            st->backupKeep = mk(L"EDIT", util::format(L"%d", std::max(1, S.getIntSetting(L"backup.keep", 10))), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, 414, 176, 60, 22, ID_BACKUPKEEP);
            st->backupNowBtn = mk(L"BUTTON", i18n::tr(L"Back up now"), WS_TABSTOP | BS_PUSHBUTTON, 184, 214, 112, 28, ID_BACKUPNOW);
            st->backupRestoreBtn = mk(L"BUTTON", i18n::tr(L"Restore selected..."), WS_TABSTOP | BS_PUSHBUTTON, 306, 214, 150, 28, ID_BACKUPRESTORE);
            st->backupOpenBtn = mk(L"BUTTON", i18n::tr(L"Open backups folder"), WS_TABSTOP | BS_PUSHBUTTON, 466, 214, 150, 28, ID_BACKUPOPEN);
            st->backupList = mk(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 184, 256, 460, 170, ID_BACKUPLIST);

            st->openData = mk(L"BUTTON", i18n::tr(L"Open data folder"), WS_TABSTOP | BS_PUSHBUTTON, 184, 300, 150, 28, ID_OPENDATA);

            RECT rc; GetClientRect(h, &rc);
            int fw = rc.right, fh = rc.bottom;
            HWND save = mk(L"BUTTON", i18n::tr(L"Save"), WS_TABSTOP | BS_DEFPUSHBUTTON, fw - 28 - 88, fh - 44, 88, 28, IDOK);
            HWND cancel = mk(L"BUTTON", i18n::tr(L"Cancel"), WS_TABSTOP | BS_PUSHBUTTON, fw - 28 - 88 - 8 - 88, fh - 44, 88, 28, IDCANCEL);
            (void)save; (void)cancel;
            st->built = true;
            st->page = PAGE_GENERAL;
            settingsLayoutPage(st);
            refreshBackupList(st);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp), code = HIWORD(wp);
            if (id == IDOK) {
                if (saveSettingsFromUi(st, false)) DestroyWindow(h);
                return 0;
            }
            if (id == IDCANCEL) { st->saved = false; DestroyWindow(h); return 0; }
            if (id == ID_TARGET && code == CBN_SELCHANGE) {
                captureSettingsFields(st);
                int tg = (int)SendMessageW(st->target, CB_GETCURSEL, 0, 0);
                loadSettingsFields(st, tg);
                settingsLayoutPage(st);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (id == ID_BROWSE) {
                std::wstring dir = getText(st->folder);
                if (ui::folderDialog(h, i18n::tr(L"Choose a folder for the local sync target"), dir)) {
                    if (dir.empty()) dir = L"";
                    SetWindowTextW(st->folder, dir.c_str());
                }
                return 0;
            }
            if (id == ID_TEST) { settingsTestConnection(st); return 0; }
            if (id == ID_SYNCNOW) {
                if (saveSettingsFromUi(st, true)) DestroyWindow(h);
                return 0;
            }
            if (id == ID_RESETAPPEAR) {
                SetWindowTextW(st->editorSize, L"11");
                SetWindowTextW(st->previewSize, L"10");
                SendMessageW(st->counts, BM_SETCHECK, BST_CHECKED, 0);
                SendMessageW(st->lineNumbers, BM_SETCHECK, BST_CHECKED, 0);
                SendMessageW(st->statusPosition, BM_SETCHECK, BST_CHECKED, 0);
                SendMessageW(st->statusCounts, BM_SETCHECK, BST_CHECKED, 0);
                return 0;
            }
            if (id == ID_OPENDATA) {
                ShellExecuteW(h, L"open", st->app->dataDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            if (id == ID_BACKUPNOW) {
                saveBackupSettings(st);
                std::wstring err;
                bool ok = false;
                {
                    WaitCursor wait;
                    ok = st->app->backupNow(&err);
                }
                if (ok) {
                    refreshBackupList(st);
                    InvalidateRect(h, nullptr, FALSE);
                    MessageBoxW(h, i18n::tr(L"Backup created.").c_str(), i18n::tr(L"Backups").c_str(), MB_OK | MB_ICONINFORMATION);
                } else {
                    MessageBoxW(h, i18n::trf(L"Could not create the backup.\n\n%s", err.c_str()).c_str(), i18n::tr(L"Backups").c_str(), MB_OK | MB_ICONERROR);
                }
                return 0;
            }
            if (id == ID_BACKUPRESTORE || (id == ID_BACKUPLIST && code == LBN_DBLCLK)) {
                int sel = (int)SendMessageW(st->backupList, LB_GETCURSEL, 0, 0);
                if (sel < 0 || sel >= (int)st->backupListPaths.size()) {
                    MessageBoxW(h, i18n::tr(L"Choose a backup from the list first.").c_str(), i18n::tr(L"Backups").c_str(), MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                std::wstring path = st->backupListPaths[sel];
                std::wstring msg = i18n::trf(L"Restore \"%s\"?\n\nJopXP saves a copy of the current profile in the backups folder first. Notes, notebooks, tags and settings become the same as in the backup. Attachments stored in the backup replace the current attachments.", util::baseName(path).c_str());
                if (MessageBoxW(h, msg.c_str(), i18n::tr(L"Restore backup").c_str(), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
                std::wstring err;
                bool ok = false;
                {
                    WaitCursor wait;
                    ok = st->app->restoreBackupFrom(path, &err);
                }
                if (!ok) {
                    MessageBoxW(h, i18n::trf(L"Could not restore the backup.\n\n%s", err.c_str()).c_str(), i18n::tr(L"Restore backup").c_str(), MB_OK | MB_ICONERROR);
                    return 0;
                }
                st->saved = false;
                HWND owner = st->app->hwnd;
                DestroyWindow(h);
                MessageBoxW(owner, i18n::tr(L"Backup restored. JopXP reloaded your notes.").c_str(), i18n::tr(L"Restore backup").c_str(), MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (id == ID_BACKUPOPEN) {
                std::wstring dir = st->app->store.backupDir();
                util::ensureDir(dir);
                ShellExecuteW(h, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (st) st->saved = false;
            DestroyWindow(h);
            return 0;
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLORBTN:
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, D_WHITE);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->white ? st->white : GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLORLISTBOX:
            return (LRESULT)(st && st->white ? st->white : GetStockObject(WHITE_BRUSH));
        case WM_PAINT: {
            if (!st) break;
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc; GetClientRect(h, &rc);
            int w = rc.right, hh = rc.bottom;
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1, (int)w), std::max(1, (int)hh));
            HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
            {
                Graphics g(mem);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                g.Clear(DGC(D_BG));
                // Left navigation panel.
                SolidBrush navBrush(DGC(D_WHITE));
                Pen navPen(DGC(D_BORDER), 1.0f);
                g.FillRectangle(&navBrush, 0, 0, 156, hh);
                g.DrawLine(&navPen, 156.0f, 0.0f, 156.0f, (float)hh);
                dTxt(g, L"JopXP", st->fH1, RectF(20, 16, 120, 28), DGC(D_TEXT), 0, false, true);
                dTxt(g, i18n::tr(L"Settings"), st->fSmall, RectF(20, 42, 120, 18), DGC(D_MUTED), 0, false, true);
                std::wstring nav[5] = { i18n::tr(L"General"), i18n::tr(L"Synchronisation"), i18n::tr(L"Appearance"), i18n::tr(L"Backups"), i18n::tr(L"About") };
                for (int i = 0; i < 5; ++i) {
                    int ny = 78 + i * 38;
                    bool active = st->page == i;
                    bool hover = (st->app && st->app->mouse.x >= 8 && st->app->mouse.x < 148 && st->app->mouse.y >= ny && st->app->mouse.y < ny + 32);
                    if (active) dFillRound(g, RectF(8, (float)ny, 140, 32), 6.0f, DGC(D_ACCENT_SOFT));
                    else if (hover) dFillRound(g, RectF(8, (float)ny, 140, 32), 6.0f, DGC(RGB(243, 245, 248)));
                    dTxt(g, nav[i], active ? st->fNavBold : st->fNav, RectF(16, (float)ny, 134, 32), active ? DGC(D_ACCENT_DARK) : DGC(D_TEXT), 0, true, true);
                }
                int x0 = 184, rw = w - x0 - 28;
                if (st->page == PAGE_GENERAL) {
                    dTxt(g, i18n::tr(L"General"), st->fH1, RectF((float)x0, 22, (float)rw, 30), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Choose how JopXP behaves while you write and organise notes."), st->fSmall, RectF((float)x0, 54, (float)rw, 20), DGC(D_MUTED), 0, false, true);
                    dTxt(g, i18n::tr(L"Language"), st->fBody, RectF((float)x0, 78, 230, 22), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"BEHAVIOUR"), st->fTiny, RectF((float)x0, 122, (float)rw, 16), DGC(D_FAINT), 0, false, true);
                    dTxt(g, i18n::tr(L"KEYBOARD SHORTCUTS"), st->fTiny, RectF((float)x0, 218, (float)rw, 16), DGC(D_FAINT), 0, false, true);
                    std::wstring lines[8][2] = {
                        { i18n::tr(L"New note"), L"Ctrl+N" }, { i18n::tr(L"New notebook"), L"Ctrl+Shift+N" }, { i18n::tr(L"Search notes"), L"Ctrl+F" },
                        { i18n::tr(L"Save now"), L"Ctrl+S" }, { i18n::tr(L"Synchronise now"), L"Ctrl+Shift+S" }, { i18n::tr(L"Bold / Italic / Link"), L"Ctrl+B / Ctrl+I / Ctrl+K" },
                        { i18n::tr(L"Editor, Split, Styled"), i18n::tr(L"Buttons above the editor") }, { i18n::tr(L"Open selected note"), i18n::tr(L"Enter in the note list") }
                    };
                    for (int i = 0; i < 8; ++i) {
                        float ly = 244.0f + i * 25.0f;
                        dTxt(g, lines[i][0], st->fBody, RectF((float)x0, ly, 220, 22), DGC(D_TEXT), 0, false, true);
                        dTxt(g, lines[i][1], st->fSmall, RectF((float)x0 + 220, ly, (float)rw - 220, 22), DGC(D_MUTED), 2, false, true);
                    }
                } else if (st->page == PAGE_SYNC) {
                    dTxt(g, i18n::tr(L"Synchronisation"), st->fH1, RectF((float)x0, 22, (float)rw, 30), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Keep notes in step with Joplin's open sync format. Optional end-to-end encryption protects your notes on the target."), st->fSmall, RectF((float)x0, 52, (float)rw, 30), DGC(D_MUTED), 0, true, false, true, 2);
                    int tg = (int)SendMessageW(st->target, CB_GETCURSEL, 0, 0);
                    dTxt(g, i18n::tr(L"SYNC TARGET"), st->fTiny, RectF((float)x0, 86, (float)rw, 16), DGC(D_FAINT), 0, false, true);
                    std::vector<SyncFieldDef> fields = syncFieldsFor(st, tg);
                    for (size_t i = 0; i < fields.size(); ++i) {
                        SyncFieldPos pos = syncFieldPos(tg, (int)i, x0, rw);
                        dTxt(g, fields[i].label, st->fSmall, RectF((float)pos.x, (float)(pos.y - 15), (float)pos.w, 15), DGC(D_TEXT), 0, false, true);
                    }
                    if (tg == 1) {
                        dTxt(g, i18n::tr(L"Use the folder URL, for example https://example.com/remote.php/dav/files/you/Joplin"), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else if (tg == 2) {
                        dTxt(g, i18n::tr(L"Use a local or network folder. Joplin can sync with the same folder as a file-system target."), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else if (tg == 3) {
                        dTxt(g, i18n::tr(L"For example https://joplin.example.com or your Joplin Cloud address"), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else if (tg == 4) {
                        dTxt(g, i18n::tr(L"AWS S3, MinIO, Wasabi, Cloudflare R2 and other S3-compatible storage. Leave the endpoint empty for AWS."), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else if (tg == 5) {
                        dTxt(g, i18n::tr(L"Create an app in the Dropbox App Console. Paste its App key, App secret and a refresh token for that app."), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else if (tg == 6) {
                        dTxt(g, i18n::tr(L"Use your own Microsoft app registration. Paste its Client ID, optional client secret and a refresh token."), st->fTiny, RectF((float)x0, 126, (float)rw, 26), DGC(D_MUTED), 0, true, false, true, 2);
                    } else {
                        dTxt(g, i18n::tr(L"Sync is off. Pick Joplin Server, WebDAV, a local folder, S3, Dropbox or OneDrive to keep a copy of your notes on another device."), st->fBody, RectF((float)x0, 140, (float)rw, 44), DGC(D_MUTED), 0, false, false, true, 2);
                    }
                    if (tg != 0) {
                        dTxt(g, i18n::tr(L"Automatic sync interval (minutes)"), st->fSmall, RectF((float)x0, 302, 220, 18), DGC(D_TEXT), 0, false, true);
                        dTxt(g, i18n::tr(L"Encryption password"), st->fSmall, RectF((float)x0, 376, 220, 18), DGC(D_TEXT), 0, false, true);
                        dTxt(g, i18n::tr(L"Joplin sync format version 3. End-to-end encryption protects notes and attachments on the target; the first device creates the master key. Passwords are protected with Windows DPAPI."), st->fTiny, RectF((float)x0, 435, (float)rw, 26), DGC(D_MUTED), 0, false, false, true, 2);
                    }
                    // Show status line.
                    Store& S = st->app->store;
                    std::wstring last = S.getSetting(L"sync.last", L"");
                    std::wstring status = S.getSetting(L"sync.lastStatus", L"");
                    if (tg != 0) {
                        std::wstring info = status == L"error" ? i18n::trf(L"Last sync failed: %s", S.getSetting(L"sync.lastError", L"").c_str()) : (last.empty() ? i18n::tr(L"Not synced yet.") : i18n::trf(L"Last sync: %s", util::formatDateTime(_wtoi64(last.c_str()), true, true).c_str()));
                        if (info.size() > 100) info = info.substr(0, 97) + L"...";
                        dTxt(g, info, st->fTiny, RectF((float)x0, 466, (float)rw, 16), status == L"error" ? DGC(D_DANGER) : DGC(D_MUTED), 0, true, true);
                    }
                } else if (st->page == PAGE_APPEARANCE) {
                    dTxt(g, i18n::tr(L"Appearance"), st->fH1, RectF((float)x0, 22, (float)rw, 30), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Tune the editor and preview for your screen."), st->fSmall, RectF((float)x0, 54, (float)rw, 20), DGC(D_MUTED), 0, false, true);
                    dTxt(g, i18n::tr(L"Editor font size (points, 8-24)"), st->fBody, RectF((float)x0, 110, 230, 22), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Preview font size (points, 8-20)"), st->fBody, RectF((float)x0, 156, 230, 22), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Font changes apply when you click Save. The editor uses Consolas or Courier New; the preview uses Tahoma."), st->fTiny, RectF((float)x0, 376, (float)rw, 32), DGC(D_MUTED), 0, false, false, true, 2);
                } else if (st->page == PAGE_BACKUP) {
                    dTxt(g, i18n::tr(L"Backups"), st->fH1, RectF((float)x0, 22, (float)rw, 30), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Keep local copies of your profile and restore one when you need it."), st->fSmall, RectF((float)x0, 54, (float)rw, 20), DGC(D_MUTED), 0, false, true);
                    dTxt(g, i18n::tr(L"Back up every (hours, 1-720)"), st->fBody, RectF((float)x0, 144, 230, 22), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Keep the last backups (1-50)"), st->fBody, RectF((float)x0, 176, 230, 22), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::tr(L"Choose a backup from the list and click Restore selected. The backup contains notes, notebooks, tags, settings and attachments."), st->fTiny, RectF((float)x0, 438, (float)rw, 30), DGC(D_MUTED), 0, true, false, true, 2);
                } else {
                    dTxt(g, i18n::tr(L"About JopXP"), st->fH1, RectF((float)x0, 22, (float)rw, 30), DGC(D_TEXT), 0, false, true);
                    dTxt(g, i18n::trf(L"Version %s  -  native notes for Windows XP, Vista and 7", ui::kAppVersion), st->fBold, RectF((float)x0, 64, (float)rw, 22), DGC(D_ACCENT_DARK), 0, false, true);
                    std::wstring about = i18n::tr(L"JopXP is a fast, native note-taking client. It stores notes in a local SQLite database, reads and writes GitHub-flavoured Markdown, and exchanges data with Joplin through JEX, RAW, Markdown, HTML and the Joplin sync format (version 3, plain or end-to-end encrypted).\n\nBuilt as a 32-bit Windows program for Windows XP, Vista and 7. It uses the RichEdit control for the editor and preview, so it needs no browser engine.\n\nOpen source parts: SQLite (public domain), md4c (MIT) and the Joplin file formats (AGPL-3.0 project; these format descriptions are independent).\n\nJoplin is a trademark of its respective owners. JopXP is not affiliated with the Joplin project.");
                    dTxt(g, about, st->fBody, RectF((float)x0, 104, (float)rw, 230), DGC(D_TEXT), 0, false, false, true, 20);
                    dTxt(g, i18n::tr(L"DATA FOLDER"), st->fTiny, RectF((float)x0, hh - 190, (float)rw, 16), DGC(D_FAINT), 0, false, true);
                    dTxt(g, st->app->dataDir, st->fSmall, RectF((float)x0, hh - 170, (float)rw, 20), DGC(D_TEXT), 0, true, true);
                }
            }
            BitBlt(dc, 0, 0, w, hh, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!st) break;
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (st->app) { st->app->mouse = pt; }
            InvalidateRect(h, nullptr, FALSE);
            break;
        }
        case WM_LBUTTONDOWN: {
            if (!st) break;
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            if (x < 156) {
                for (int i = 0; i < 5; ++i) {
                    int ny = 78 + i * 38;
                    if (y >= ny && y < ny + 32) { settingsPageFromNav(st, i); return 0; }
                }
            }
            break;
        }
        case WM_NCDESTROY: {
            if (st) {
                if (st->font) DeleteObject(st->font);
                if (st->fontBold) DeleteObject(st->fontBold);
                if (st->bg) DeleteObject(st->bg);
                if (st->white) DeleteObject(st->white);
                delete st->fH1; delete st->fBody; delete st->fBold; delete st->fSmall; delete st->fNav; delete st->fNavBold; delete st->fTiny;
                delete st->family;
                st->font = nullptr; st->fontBold = nullptr; st->bg = nullptr; st->white = nullptr; st->family = nullptr;
                st->fH1 = st->fBody = st->fBold = st->fSmall = st->fNav = st->fNavBold = st->fTiny = nullptr;
                st->hwnd = nullptr;
            }
            return 0;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ============================================================================
// History dialog
// ============================================================================

struct HistoryState {
    JopApp* app = nullptr;
    HWND hwnd = nullptr;
    HWND list = nullptr;
    HWND preview = nullptr;
    HFONT font = nullptr;
    HBRUSH bg = nullptr;
    HBRUSH white = nullptr;
    std::vector<Revision> revs;
    int selected = -1;
    bool restored = false;
    std::wstring noteTitle;
    Gdiplus::FontFamily* family = nullptr;
    Gdiplus::Font* fH1 = nullptr;
    Gdiplus::Font* fSmall = nullptr;
    Gdiplus::Font* fSmallBold = nullptr;
    Gdiplus::Font* fTiny = nullptr;
    bool built = false;
};

void historyShowRevision(HistoryState* st, int idx) {
    if (!st || !st->preview) return;
    if (idx < 0 || idx >= (int)st->revs.size()) return;
    st->selected = idx;
    const Revision& r = st->revs[idx];
    std::wstring body = r.body.empty() ? i18n::tr(L"*This version has an empty note body.*") : r.body;
    RECT prc = {};
    GetClientRect(st->preview, &prc);
    int maxImageW = std::max(120, (int)prc.right - 24);
    std::wstring rtf = md::renderRtf(body, st->app->previewFontSize,
        [st](const std::wstring& src, int maxW) { return ui::rtfImageForUrl(st->app->store, src, maxW); }, maxImageW);
    loadRtfPreview(st->preview, rtf);
}

LRESULT CALLBACK HistoryProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    HistoryState* st = (HistoryState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (HistoryState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            HINSTANCE inst = GetModuleHandleW(nullptr);
            st->font = makeUiFont(9, false);
            st->bg = CreateSolidBrush(D_BG);
            st->white = CreateSolidBrush(D_WHITE);
            Gdiplus::FontFamily probe(L"Segoe UI");
            st->family = new Gdiplus::FontFamily(probe.IsAvailable() ? L"Segoe UI" : L"Tahoma");
            st->fH1 = new Font(st->family, 19.0f, FontStyleBold, UnitPixel);
            st->fSmall = new Font(st->family, 12.0f, FontStyleRegular, UnitPixel);
            st->fSmallBold = new Font(st->family, 12.0f, FontStyleBold, UnitPixel);
            st->fTiny = new Font(st->family, 10.5f, FontStyleRegular, UnitPixel);

            RECT rc; GetClientRect(h, &rc);
            if (st->revs.empty()) st->revs = st->app->store.revisions(st->app->currentNoteId);
            st->list = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_HASSTRINGS,
                                       24, 84, 260, rc.bottom - 84 - 62, h, (HMENU)(INT_PTR)3201, inst, nullptr);
            SendMessageW(st->list, LB_SETITEMHEIGHT, 0, 56);
            for (size_t i = 0; i < st->revs.size(); ++i) SendMessageW(st->list, LB_ADDSTRING, 0, (LPARAM)L"");
            SendMessageW(st->list, LB_SETCURSEL, 0, 0);
            HWND prev = CreateWindowExW(WS_EX_CLIENTEDGE, st->app->richEditClass.c_str(), L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                        300, 84, rc.right - 300 - 24, rc.bottom - 84 - 62, h, (HMENU)999, inst, nullptr);
            st->preview = prev;
            if (st->preview) {
                ui::attachRichEditImageStorage(st->preview);
                SendMessageW(st->preview, EM_SETBKGNDCOLOR, 0, (LPARAM)D_WHITE);
                SendMessageW(st->preview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(10, 10));
                SendMessageW(st->preview, WM_SETFONT, (WPARAM)st->font, TRUE);
            }
            HWND restore = CreateWindowExW(0, L"BUTTON", i18n::tr(L"Restore this version").c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, rc.right - 24 - 150, rc.bottom - 46, 150, 28, h, (HMENU)3050, inst, nullptr);
            HWND close = CreateWindowExW(0, L"BUTTON", i18n::tr(L"Close").c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP, rc.right - 24 - 150 - 8 - 86, rc.bottom - 46, 86, 28, h, (HMENU)IDCANCEL, inst, nullptr);
            SendMessageW(restore, WM_SETFONT, (WPARAM)st->font, TRUE);
            SendMessageW(close, WM_SETFONT, (WPARAM)st->font, TRUE);
            SendMessageW(st->list, WM_SETFONT, (WPARAM)st->font, TRUE);
            st->built = true;
            if (!st->revs.empty()) historyShowRevision(st, 0);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp), code = HIWORD(wp);
            if (id == IDCANCEL) { st->restored = false; DestroyWindow(h); return 0; }
            if (id == 3201 && code == LBN_SELCHANGE) {
                int sel = (int)SendMessageW(st->list, LB_GETCURSEL, 0, 0);
                historyShowRevision(st, sel);
                return 0;
            }
            if (id == 3201 && code == LBN_DBLCLK) {
                int sel = (int)SendMessageW(st->list, LB_GETCURSEL, 0, 0);
                historyShowRevision(st, sel);
                SendMessageW(h, WM_COMMAND, MAKEWPARAM(3050, BN_CLICKED), 0);
                return 0;
            }
            if (id == 3050) {
                int sel = st->selected >= 0 ? st->selected : (int)SendMessageW(st->list, LB_GETCURSEL, 0, 0);
                if (sel < 0 || sel >= (int)st->revs.size()) return 0;
                if (MessageBoxW(h, i18n::tr(L"Restore this version?\n\nThe current text is first saved as a new history version, so you can go back.").c_str(), i18n::tr(L"Restore version").c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
                if (st->app->store.restoreRevision(st->revs[sel].id)) {
                    st->restored = true;
                    DestroyWindow(h);
                } else {
                    MessageBoxW(h, i18n::tr(L"Could not restore this version.").c_str(), i18n::tr(L"Restore version").c_str(), MB_OK | MB_ICONERROR);
                }
                return 0;
            }
            break;
        }
        case WM_DRAWITEM: {
            if (!st) break;
            DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lp;
            if (dis->CtlID != 3201 || dis->itemID == (UINT)-1) break;
            int idx = (int)dis->itemID;
            if (idx < 0 || idx >= (int)st->revs.size()) break;
            const Revision& r = st->revs[idx];
            bool sel = (dis->itemState & ODS_SELECTED) != 0;
            Graphics g(dis->hDC);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            RectF rr((float)dis->rcItem.left, (float)dis->rcItem.top, (float)(dis->rcItem.right - dis->rcItem.left), (float)(dis->rcItem.bottom - dis->rcItem.top));
            SolidBrush rowBrush(sel ? DGC(D_ACCENT_SOFT) : DGC(D_WHITE));
            g.FillRectangle(&rowBrush, rr);
            if (sel) {
                SolidBrush accentBrush(DGC(D_ACCENT));
                g.FillRectangle(&accentBrush, rr.X, rr.Y, 3.0f, rr.Height);
            }
            Pen rowPen(DGC(RGB(238, 240, 243)), 1.0f);
            g.DrawLine(&rowPen, rr.X + 10.0f, rr.GetBottom() - 0.5f, rr.GetRight() - 10.0f, rr.GetBottom() - 0.5f);
            dTxt(g, util::formatDateTime(r.created, true, true), sel ? st->fSmallBold : st->fSmall, RectF(rr.X + 12.0f, rr.Y + 8.0f, rr.Width - 24.0f, 20.0f), sel ? DGC(D_ACCENT_DARK) : DGC(D_TEXT), 0, true, true);
            std::wstring title = util::trim(r.title);
            if (title.empty()) title = md::defaultTitle(r.body);
            if (title.empty()) title = i18n::tr(L"(Untitled)");
            dTxt(g, title, st->fSmall, RectF(rr.X + 12.0f, rr.Y + 29.0f, rr.Width - 24.0f, 20.0f), sel ? DGC(RGB(71, 93, 122)) : DGC(D_MUTED), 0, true, true);
            return TRUE;
        }
        case WM_CLOSE:
            if (st) st->restored = false;
            DestroyWindow(h);
            return 0;
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLORLISTBOX:
            return (LRESULT)(st && st->white ? st->white : GetStockObject(WHITE_BRUSH));
        case WM_PAINT: {
            if (!st) break;
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc; GetClientRect(h, &rc);
            int w = rc.right, hh = rc.bottom;
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1, (int)w), std::max(1, (int)hh));
            HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
            {
                Graphics g(mem);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                g.Clear(DGC(D_BG));
                dTxt(g, i18n::tr(L"Note history"), st->fH1, RectF(24, 14, (float)w - 48, 28), DGC(D_TEXT), 0, false, true);
                dTxt(g, st->noteTitle.empty() ? i18n::tr(L"(Untitled)") : st->noteTitle, st->fSmall, RectF(24, 44, (float)w - 48, 20), DGC(D_MUTED), 0, true, true);
                dTxt(g, i18n::tr(L"CHOOSE A VERSION"), st->fTiny, RectF(24, 68, 250, 14), DGC(D_FAINT), 0, false, true);
                dTxt(g, i18n::tr(L"PREVIEW"), st->fTiny, RectF(300, 68, 250, 14), DGC(D_FAINT), 0, false, true);
                dTxt(g, i18n::tr(L"JopXP keeps up to 50 earlier versions per note. Restoring a version saves the current text first."), st->fTiny, RectF(24, (float)hh - 40.0f, 480, 28), DGC(D_MUTED), 0, true, true);
            }
            BitBlt(dc, 0, 0, w, hh, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_NCDESTROY: {
            if (st) {
                if (st->font) DeleteObject(st->font);
                if (st->bg) DeleteObject(st->bg);
                if (st->white) DeleteObject(st->white);
                delete st->fH1; delete st->fSmall; delete st->fSmallBold; delete st->fTiny; delete st->family;
                st->font = nullptr; st->bg = nullptr; st->white = nullptr; st->family = nullptr;
                st->fH1 = st->fSmall = st->fSmallBold = st->fTiny = nullptr;
                st->hwnd = nullptr;
            }
            return 0;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ============================================================================
// Note properties dialog
// ============================================================================

std::wstring fmtLocalMs(int64_t ms) {
    if (ms <= 0) return i18n::tr(L"(not set)");
    time_t t = (time_t)(ms / 1000);
    struct tm* lt = localtime(&t);
    if (!lt) return L"";
    wchar_t b[64];
    _snwprintf(b, 63, L"%04d-%02d-%02d %02d:%02d", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min);
    b[63] = 0;
    return b;
}

bool parseLocalDue(const std::wstring& s, int64_t& outMs) {
    std::wstring t = util::trim(s);
    if (t.empty()) { outMs = 0; return true; }
    int Y = 0, M = 0, D = 0, h = 0, m = 0;
    wchar_t trailing = 0;
    // Accept date only or date + time, but reject extra trailing text.
    int n = swscanf(t.c_str(), L"%d-%d-%d %d:%d %c", &Y, &M, &D, &h, &m, &trailing);
    bool hasTime = (n == 5);
    if (!hasTime) {
        trailing = 0;
        n = swscanf(t.c_str(), L"%d-%d-%d %c", &Y, &M, &D, &trailing);
        if (n != 3) return false;
        h = 0; m = 0;
    }
    if (Y < 1970 || Y > 2100 || M < 1 || M > 12 || D < 1 || D > 31 || h < 0 || h > 23 || m < 0 || m > 59) return false;
    struct tm tmv = {};
    tmv.tm_year = Y - 1900; tmv.tm_mon = M - 1; tmv.tm_mday = D;
    tmv.tm_hour = h; tmv.tm_min = m; tmv.tm_sec = 0; tmv.tm_isdst = -1;
    time_t tt = mktime(&tmv);
    if (tt == (time_t)-1) return false;
    // Reject dates that rolled over (for example 2026-02-31).
    if (tmv.tm_mday != D || tmv.tm_mon != M - 1 || tmv.tm_year != Y - 1900) return false;
    outMs = (int64_t)tt * 1000;
    return true;
}

HWND mkCtl(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HFONT font) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    if (c && font) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

struct PropsState {
    JopApp* app = nullptr;
    std::wstring noteId;
    HWND hwnd = nullptr, editId = nullptr, editSource = nullptr, editDue = nullptr;
    HWND chkTodo = nullptr, chkDone = nullptr;
    HFONT font = nullptr;
    HBRUSH bg = nullptr;
    bool saved = false;
};

void propsFill(PropsState* st) {
    Note n = st->app->store.note(st->noteId);
    if (n.id.empty()) return;
    SetWindowTextW(st->editId, n.id.c_str());
    SetWindowTextW(st->editSource, n.source.c_str());
    std::wstring due = n.todoDue > 0 ? fmtLocalMs(n.todoDue) : L"";
    SetWindowTextW(st->editDue, due.c_str());
    SendMessageW(st->chkTodo, BM_SETCHECK, n.isTodo ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkDone, BM_SETCHECK, n.todoCompleted > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
}

LRESULT CALLBACK PropsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    PropsState* st = (PropsState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (PropsState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            st->font = makeUiFont(9);
            st->bg = CreateSolidBrush(D_BG);
            Note n = st->app->store.note(st->noteId);
            const int x = 18, lw = 470;
            mkCtl(h, L"STATIC", i18n::tr(L"Note ID").c_str(), 0, x, 14, 200, 18, 0, st->font);
            st->editId = mkCtl(h, L"EDIT", n.id.c_str(), ES_READONLY | ES_AUTOHSCROLL | WS_BORDER, x, 34, lw, 24, 3301, st->font);
            std::wstring created = i18n::trf(L"Created: %s      Updated: %s", fmtLocalMs(n.created).c_str(), fmtLocalMs(n.updated).c_str());
            mkCtl(h, L"STATIC", created.c_str(), 0, x, 68, lw, 18, 0, st->font);
            std::wstring ucreated = i18n::trf(L"User created: %s      User updated: %s", fmtLocalMs(n.userCreated).c_str(), fmtLocalMs(n.userUpdated).c_str());
            mkCtl(h, L"STATIC", ucreated.c_str(), 0, x, 88, lw, 18, 0, st->font);
            std::wstring lang = n.markupLanguage == 1 ? L"Markdown" : (n.markupLanguage == 2 ? L"HTML" : util::format(L"%d", n.markupLanguage));
            std::wstring deletedText = n.deletedTime > 0 ? i18n::tr(L"yes") : i18n::tr(L"no");
            mkCtl(h, L"STATIC", i18n::trf(L"Markup language: %s      Deleted: %s", lang.c_str(), deletedText.c_str()).c_str(), 0, x, 108, lw, 18, 0, st->font);
            mkCtl(h, L"STATIC", i18n::tr(L"Source").c_str(), 0, x, 136, 200, 18, 0, st->font);
            st->editSource = mkCtl(h, L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER, x, 156, lw, 24, 3302, st->font);
            st->chkTodo = mkCtl(h, L"BUTTON", i18n::tr(L"To-do note").c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, x, 194, 200, 22, 3303, st->font);
            mkCtl(h, L"STATIC", i18n::tr(L"Due date (YYYY-MM-DD HH:MM, local time; leave empty for none)").c_str(), 0, x, 224, lw, 18, 0, st->font);
            st->editDue = mkCtl(h, L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER, x, 244, 220, 24, 3304, st->font);
            st->chkDone = mkCtl(h, L"BUTTON", i18n::tr(L"To-do completed").c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, x, 280, 200, 22, 3305, st->font);
            HWND ok = mkCtl(h, L"BUTTON", i18n::tr(L"OK").c_str(), BS_DEFPUSHBUTTON | WS_TABSTOP, lw - 84 + x - 4, 326, 88, 26, IDOK, st->font);
            mkCtl(h, L"BUTTON", i18n::tr(L"Cancel").c_str(), BS_PUSHBUTTON | WS_TABSTOP, lw - 84 + x - 4 - 96, 326, 88, 26, IDCANCEL, st->font);
            propsFill(st);
            SetFocus(ok);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp);
            if (id == IDCANCEL) { DestroyWindow(h); return 0; }
            if (id == IDOK) {
                int64_t due = 0;
                std::wstring dueText = util::trim(getText(st->editDue));
                if (!parseLocalDue(dueText, due)) {
                    MessageBoxW(h, i18n::tr(L"The due date format is not valid. Use YYYY-MM-DD HH:MM, for example 2026-12-31 09:00.").c_str(), i18n::tr(L"Note properties").c_str(), MB_OK | MB_ICONINFORMATION);
                    SetFocus(st->editDue);
                    return 0;
                }
                Note n = st->app->store.note(st->noteId);
                if (n.id.empty()) { DestroyWindow(h); return 0; }
                bool todo = SendMessageW(st->chkTodo, BM_GETCHECK, 0, 0) == BST_CHECKED;
                bool done = SendMessageW(st->chkDone, BM_GETCHECK, 0, 0) == BST_CHECKED;
                n.isTodo = todo;
                n.todoCompleted = done ? (n.todoCompleted > 0 ? n.todoCompleted : util::nowMs()) : 0;
                n.todoDue = todo ? due : 0;
                std::wstring src = util::trim(getText(st->editSource));
                n.source = src.empty() ? L"jopxp" : src;
                if (st->app->store.updateNote(n, false)) st->saved = true;
                DestroyWindow(h);
                return 0;
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, D_BG);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, D_WHITE);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_NCDESTROY:
            if (st) {
                if (st->font) DeleteObject(st->font);
                if (st->bg) DeleteObject(st->bg);
                st->font = nullptr; st->bg = nullptr; st->hwnd = nullptr;
            }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ============================================================================
// Conflicts dialog
// ============================================================================

std::wstring stripConflictPrefix(const std::wstring& title) {
    std::wstring t = util::trim(title);
    if (util::startsWith(util::lower(t), L"conflict: ")) return util::trim(t.substr(10));
    return t;
}

struct ConflictsState {
    JopApp* app = nullptr;
    HWND hwnd = nullptr, list = nullptr, preview = nullptr, useBtn = nullptr;
    HFONT font = nullptr;
    HBRUSH bg = nullptr;
    std::vector<Note> items;
    int selected = -1;
    bool changed = false;
};

void conflictsShow(ConflictsState* st) {
    st->selected = -1;
    int sel = (int)SendMessageW(st->list, LB_GETCURSEL, 0, 0);
    if (sel >= 0 && sel < (int)st->items.size()) st->selected = sel;
    if (!st->preview) return;
    if (st->selected < 0) {
        SetWindowTextW(st->preview, L"");
        EnableWindow(st->useBtn, FALSE);
        return;
    }
    const Note& n = st->items[st->selected];
    RECT prc = {};
    GetClientRect(st->preview, &prc);
    int maxImageW = std::max(120, (int)prc.right - 24);
    std::wstring body = n.body.empty() ? i18n::tr(L"*This note is empty.*") : n.body;
    std::wstring rtf = md::renderRtf(body, st->app->previewFontSize,
        [st](const std::wstring& src, int maxW) { return ui::rtfImageForUrl(st->app->store, src, maxW); }, maxImageW);
    loadRtfPreview(st->preview, rtf);
    // Enable "Use this version" only when the original note still exists.
    std::wstring base = util::lower(stripConflictPrefix(n.title));
    bool found = false;
    for (const auto& o : st->app->store.allNotes()) {
        if (o.isConflict || o.deletedTime > 0) continue;
        if (util::lower(util::trim(o.title)) == base) { found = true; break; }
    }
    EnableWindow(st->useBtn, found ? TRUE : FALSE);
}

void conflictsReload(ConflictsState* st) {
    NoteQuery q;
    q.scope = NoteQuery::Conflicts;
    q.sort = L"updated";
    q.desc = true;
    st->items = st->app->store.notes(q);
    SendMessageW(st->list, LB_RESETCONTENT, 0, 0);
    for (const auto& n : st->items) {
        std::wstring t = util::trim(n.title);
        if (t.empty()) t = i18n::tr(L"(Untitled)");
        SendMessageW(st->list, LB_ADDSTRING, 0, (LPARAM)t.c_str());
    }
    if (!st->items.empty()) SendMessageW(st->list, LB_SETCURSEL, 0, 0);
    conflictsShow(st);
    InvalidateRect(st->hwnd, nullptr, FALSE);
}

bool conflictsUseVersion(ConflictsState* st) {
    if (st->selected < 0 || st->selected >= (int)st->items.size()) return false;
    Note conflict = st->items[st->selected];
    std::wstring base = util::lower(stripConflictPrefix(conflict.title));
    Note target;
    for (const auto& o : st->app->store.allNotes()) {
        if (o.isConflict || o.deletedTime > 0) continue;
        if (util::lower(util::trim(o.title)) == base) { target = o; break; }
    }
    if (target.id.empty()) {
        MessageBoxW(st->hwnd, i18n::tr(L"No matching original note was found. Only the conflict copy exists.").c_str(), i18n::tr(L"Resolve conflict").c_str(), MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (MessageBoxW(st->hwnd, i18n::tr(L"Replace the original note with this conflict version?\n\nThe conflict copy is then deleted.").c_str(), i18n::tr(L"Use this version").c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
    std::wstring newTitle = util::trim(target.title);
    std::wstring stripped = stripConflictPrefix(conflict.title);
    if (newTitle.empty()) newTitle = stripped;
    target.body = conflict.body;
    target.title = newTitle;
    target.isTodo = conflict.isTodo;
    target.todoDue = conflict.todoDue;
    target.todoCompleted = conflict.todoCompleted;
    if (!st->app->store.updateNote(target, true)) {
        MessageBoxW(st->hwnd, i18n::tr(L"Could not update the original note.").c_str(), i18n::tr(L"Resolve conflict").c_str(), MB_OK | MB_ICONERROR);
        return false;
    }
    st->app->store.deleteNotePermanently(conflict.id);
    st->changed = true;
    conflictsReload(st);
    return true;
}

bool conflictsDeleteCopy(ConflictsState* st) {
    if (st->selected < 0 || st->selected >= (int)st->items.size()) return false;
    Note conflict = st->items[st->selected];
    std::wstring msg = i18n::trf(L"Delete this conflict copy permanently?\n\n%s\n\nThe other version of the note is not changed.", util::trim(conflict.title).c_str());
    if (MessageBoxW(st->hwnd, msg.c_str(), i18n::tr(L"Delete conflict copy").c_str(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
    st->app->store.deleteNotePermanently(conflict.id);
    st->changed = true;
    conflictsReload(st);
    return true;
}

LRESULT CALLBACK ConflictsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    ConflictsState* st = (ConflictsState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (ConflictsState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            st->font = makeUiFont(9);
            st->bg = CreateSolidBrush(D_BG);
            RECT rc; GetClientRect(h, &rc);
            int w = rc.right, hh = rc.bottom;
            int listW = 250;
            st->list = mkCtl(h, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 16, 16, listW, hh - 74, 3251, st->font);
            st->preview = mkCtl(h, st->app->richEditClass.c_str(), L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16 + listW + 12, 16, w - 16 - listW - 12 - 16, hh - 74, 3252, st->font);
            if (st->preview) {
                ui::attachRichEditImageStorage(st->preview);
                SendMessageW(st->preview, EM_SETBKGNDCOLOR, 0, (LPARAM)D_WHITE);
                SendMessageW(st->preview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(10, 10));
            }
            st->useBtn = mkCtl(h, L"BUTTON", i18n::tr(L"Use this version").c_str(), BS_PUSHBUTTON | WS_TABSTOP, 16, hh - 46, 132, 28, 3260, st->font);
            mkCtl(h, L"BUTTON", i18n::tr(L"Delete conflict copy").c_str(), BS_PUSHBUTTON | WS_TABSTOP, 156, hh - 46, 156, 28, 3261, st->font);
            mkCtl(h, L"BUTTON", i18n::tr(L"Close").c_str(), BS_PUSHBUTTON | WS_TABSTOP, w - 16 - 88, hh - 46, 88, 28, IDCANCEL, st->font);
            conflictsReload(st);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp), code = HIWORD(wp);
            if (id == IDCANCEL) { DestroyWindow(h); return 0; }
            if (id == 3251 && code == LBN_SELCHANGE) { st->selected = -1; conflictsShow(st); return 0; }
            if (id == 3260) { conflictsUseVersion(st); return 0; }
            if (id == 3261) { conflictsDeleteCopy(st); return 0; }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, D_BG);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLORLISTBOX: return (LRESULT)GetStockObject(WHITE_BRUSH);
        case WM_CTLCOLOREDIT: return (LRESULT)GetStockObject(WHITE_BRUSH);
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_NCDESTROY:
            if (st) {
                if (st->font) DeleteObject(st->font);
                if (st->bg) DeleteObject(st->bg);
                st->font = nullptr; st->bg = nullptr; st->hwnd = nullptr;
            }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ============================================================================
// Audio recorder dialog (MCI waveaudio)
// ============================================================================

struct AudioRecState {
    HWND hwnd = nullptr;
    HWND label = nullptr;
    HFONT font = nullptr;
    HBRUSH bg = nullptr;
    std::wstring path, err;
    bool opened = false, result = false;
    DWORD startTick = 0;
};

bool audioStop(AudioRecState* st, bool save) {
    bool ok = false;
    if (st->opened) {
        mciSendStringW(L"stop jopxpRec", nullptr, 0, nullptr);
        if (save) {
            std::wstring cmd = L"save jopxpRec \"" + st->path + L"\"";
            MCIERROR e = mciSendStringW(cmd.c_str(), nullptr, 0, nullptr);
            if (e == 0 && util::fileExists(st->path)) {
                HANDLE hf = CreateFileW(st->path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (hf != INVALID_HANDLE_VALUE) { ok = GetFileSize(hf, nullptr) > 44; CloseHandle(hf); }
            }
            else {
                wchar_t msg[256] = {};
                if (!mciGetErrorStringW(e, msg, 255)) _snwprintf(msg, 255, L"MCI error %u", (unsigned)e);
                st->err = i18n::trf(L"Could not save the recording: %s", msg);
            }
        }
        mciSendStringW(L"close jopxpRec", nullptr, 0, nullptr);
        st->opened = false;
    }
    if (!save) {
        DeleteFileW(st->path.c_str());
    } else if (!ok) {
        DeleteFileW(st->path.c_str());
    }
    return ok;
}

void audioUpdateLabel(AudioRecState* st) {
    if (!st->label) return;
    DWORD secs = (GetTickCount() - st->startTick) / 1000;
    SetWindowTextW(st->label, i18n::trf(L"Recording... %u:%02u", (unsigned)(secs / 60), (unsigned)(secs % 60)).c_str());
}

LRESULT CALLBACK AudioRecProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    AudioRecState* st = (AudioRecState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            st = (AudioRecState*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
            st->hwnd = h;
            return TRUE;
        }
        case WM_CREATE: {
            if (!st) return -1;
            st->font = makeUiFont(9);
            st->bg = CreateSolidBrush(D_BG);
            wchar_t tmp[MAX_PATH] = {};
            DWORD n = GetTempPathW(MAX_PATH, tmp);
            std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(tmp, n) : util::appDataDir();
            st->path = util::joinPath(dir, L"jopxp-audio-" + util::uuid32() + L".wav");
            MCIERROR e = mciSendStringW(L"open new type waveaudio alias jopxpRec", nullptr, 0, nullptr);
            if (e == 0) {
                st->opened = true;
                mciSendStringW(L"set jopxpRec time format ms", nullptr, 0, nullptr);
                e = mciSendStringW(L"record jopxpRec", nullptr, 0, nullptr);
            }
            if (e != 0) {
                wchar_t msg[256] = {};
                if (!mciGetErrorStringW(e, msg, 255)) _snwprintf(msg, 255, L"MCI error %u", (unsigned)e);
                st->err = i18n::trf(L"Could not start recording. Check that a microphone or recording device is available.\n\n%s", msg);
                if (st->opened) { mciSendStringW(L"close jopxpRec", nullptr, 0, nullptr); st->opened = false; }
                return -1;
            }
            st->startTick = GetTickCount();
            st->label = mkCtl(h, L"STATIC", i18n::trf(L"Recording... %u:%02u", 0u, 0u).c_str(), 0, 20, 20, 320, 22, 0, st->font);
            mkCtl(h, L"STATIC", i18n::tr(L"Speak into the microphone, then press Stop and attach.").c_str(), 0, 20, 46, 320, 20, 0, st->font);
            HWND ok = mkCtl(h, L"BUTTON", i18n::tr(L"Stop and attach").c_str(), BS_DEFPUSHBUTTON | WS_TABSTOP, 20, 82, 132, 28, IDOK, st->font);
            mkCtl(h, L"BUTTON", i18n::tr(L"Cancel").c_str(), BS_PUSHBUTTON | WS_TABSTOP, 160, 82, 88, 28, IDCANCEL, st->font);
            SetTimer(h, 1, 400, nullptr);
            SetFocus(ok);
            return 0;
        }
        case WM_TIMER: audioUpdateLabel(st); return 0;
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp);
            if (id == IDOK) {
                KillTimer(h, 1);
                st->result = audioStop(st, true);
                DestroyWindow(h);
                return 0;
            }
            if (id == IDCANCEL) {
                KillTimer(h, 1);
                audioStop(st, false);
                st->result = false;
                DestroyWindow(h);
                return 0;
            }
            break;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, D_BG);
            SetTextColor(dc, D_TEXT);
            return (LRESULT)(st && st->bg ? st->bg : GetStockObject(WHITE_BRUSH));
        }
        case WM_CLOSE:
            if (st) { KillTimer(h, 1); audioStop(st, false); st->result = false; }
            DestroyWindow(h);
            return 0;
        case WM_NCDESTROY:
            if (st) {
                // If the window is destroyed without WM_CLOSE, release the MCI device and temp file.
                if (st->opened) audioStop(st, false);
                if (st->font) DeleteObject(st->font);
                if (st->bg) DeleteObject(st->bg);
                st->font = nullptr; st->bg = nullptr; st->hwnd = nullptr;
            }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

// ============================================================================
// Public dialog entry points
// ============================================================================

bool promptText(HWND owner, const std::wstring& title, const std::wstring& label, const std::wstring& initial, std::wstring& value) {
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPPrompt", PromptProc); registered = true; }
    PromptState st;
    st.label = label; st.initial = initial;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 440, 142 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    HWND dlg = CreateWindowExW(ex, L"JopXPPrompt", title.c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) return false;
    ui::centerWindow(dlg, owner ? owner : GetDesktopWindow(), rc.right - rc.left, rc.bottom - rc.top);
    // The client height is 142: footer buttons were created at y=96..124, within the 142 px client area.
    if (st.edit) { SetFocus(st.edit); SendMessageW(st.edit, EM_SETSEL, 0, -1); }
    runModal(dlg, owner);
    if (st.result) value = st.value;
    return st.result;
}

bool showSettingsDialog(JopApp* app, bool syncPage, bool* syncRequested, int page) {
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPSettings", SettingsProc); registered = true; }
    SettingsState st;
    st.app = app;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 680, 530 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    HWND dlg = CreateWindowExW(ex, L"JopXPSettings", i18n::tr(L"Settings - JopXP").c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, app->hwnd, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) return false;
    st.page = page >= 0 ? page : (syncPage ? PAGE_SYNC : PAGE_GENERAL);
    if (st.built) { settingsLayoutPage(&st); InvalidateRect(dlg, nullptr, FALSE); }
    ui::centerWindow(dlg, app->hwnd, rc.right - rc.left, rc.bottom - rc.top);
    runModal(dlg, app->hwnd);
    if (syncRequested) *syncRequested = st.requestSync;
    app->mouse.x = app->mouse.y = -1;
    return st.saved;
}

bool showHistoryDialog(JopApp* app, const std::wstring& noteId) {
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPHistory", HistoryProc); registered = true; }
    Note n = app->store.note(noteId);
    if (n.id.empty()) return false;
    auto revs = app->store.revisions(noteId);
    if (revs.empty()) {
        MessageBoxW(app->hwnd, i18n::tr(L"No earlier versions yet.\n\nJopXP saves a version when you change a note and keeps up to 50 per note. Edit this note once, then open Note history again.").c_str(), i18n::tr(L"Note history").c_str(), MB_OK | MB_ICONINFORMATION);
        return false;
    }
    HistoryState st;
    st.app = app;
    st.noteTitle = util::trim(n.title).empty() ? i18n::tr(L"(Untitled)") : util::trim(n.title);
    st.revs.swap(revs); // Avoid querying the same revision list again in WM_CREATE.
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 840, 560 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    std::wstring title = i18n::trf(L"Note history - %s", st.noteTitle.c_str());
    HWND dlg = CreateWindowExW(ex, L"JopXPHistory", title.c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, app->hwnd, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) return false;
    ui::centerWindow(dlg, app->hwnd, rc.right - rc.left, rc.bottom - rc.top);
    runModal(dlg, app->hwnd);
    return st.restored;
}

bool showNotePropertiesDialog(JopApp* app, const std::wstring& noteId) {
    if (!app) return false;
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPNoteProps", PropsProc); registered = true; }
    Note n = app->store.note(noteId);
    if (n.id.empty()) return false;
    PropsState st;
    st.app = app;
    st.noteId = noteId;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 506, 366 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    HWND dlg = CreateWindowExW(ex, L"JopXPNoteProps", i18n::tr(L"Note properties").c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, app->hwnd, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) return false;
    ui::centerWindow(dlg, app->hwnd, rc.right - rc.left, rc.bottom - rc.top);
    runModal(dlg, app->hwnd);
    return st.saved;
}

bool showConflictsDialog(JopApp* app) {
    if (!app) return false;
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPConflicts", ConflictsProc); registered = true; }
    ConflictsState st;
    st.app = app;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 860, 560 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    HWND dlg = CreateWindowExW(ex, L"JopXPConflicts", i18n::tr(L"Resolve conflicts - JopXP").c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, app->hwnd, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) return false;
    ui::centerWindow(dlg, app->hwnd, rc.right - rc.left, rc.bottom - rc.top);
    runModal(dlg, app->hwnd);
    return st.changed;
}

bool showAudioRecorder(HWND owner, std::wstring& wavPath, std::wstring& err) {
    static bool registered = false;
    if (!registered) { registerOnce(L"JopXPAudioRec", AudioRecProc); registered = true; }
    AudioRecState st;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;
    RECT rc = { 0, 0, 372, 128 };
    AdjustWindowRectEx(&rc, style, FALSE, ex);
    HWND dlg = CreateWindowExW(ex, L"JopXPAudioRec", i18n::tr(L"Record audio note").c_str(), style, 0, 0, rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!dlg) { err = st.err; return false; }
    ui::centerWindow(dlg, owner ? owner : GetDesktopWindow(), rc.right - rc.left, rc.bottom - rc.top);
    runModal(dlg, owner);
    if (!st.result) { err = st.err; return false; }
    wavPath = st.path;
    return true;
}
