// JopXP - WinMain, main window procedure and message loop
#include "ui.h"
#include "core/i18n.h"
#include "core/markdown.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <richedit.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <memory>
#include <string>
#include <algorithm>

using namespace Gdiplus;

namespace {

const UINT_PTR TIMER_SAVE = 1;
const UINT_PTR TIMER_SEARCH = 2;
const UINT_PTR TIMER_TOAST = 3;
const UINT_PTR TIMER_MINUTE = 4;
const UINT_PTR TIMER_STYLE = 5;
const int ID_EDITOR = 201;
const int ID_TITLE = 202;
const int ID_SEARCH = 203;
const int ID_NOTELIST = 204;

bool isExecutableExt(const std::wstring& ext) {
    static const wchar_t* list[] = { L"exe", L"bat", L"cmd", L"com", L"scr", L"msi", L"vbs", L"vbe", L"js", L"jse", L"wsf", L"ps1", L"lnk", L"reg", L"hta", L"pif" };
    for (const wchar_t* e : list) if (ext == e) return true;
    return false;
}

void openPreviewLink(JopApp* app, LPARAM lp) {
    if (!app || !app->preview) return;
    ENLINK* link = (ENLINK*)lp;
    if (!link) return;
    if (link->msg != WM_LBUTTONUP) return;
    std::wstring target;
    for (const auto& l : app->previewLinks) {
        if (link->chrg.cpMin >= l.cpMin && link->chrg.cpMin < l.cpMax) { target = l.target; break; }
    }
    if (target.empty()) return;
    std::wstring low = util::lower(util::trim(target));
    if (util::startsWith(low, L"http://") || util::startsWith(low, L"https://") || util::startsWith(low, L"mailto:")) {
        ShellExecuteW(app->hwnd, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (util::startsWith(target, L":/")) {
        std::wstring id = target.substr(2);
        size_t cut = id.find_first_of(L"?#");
        if (cut != std::wstring::npos) id = id.substr(0, cut);
        std::wstring path = app->store.resourcePath(id);
        if (path.empty() || !util::fileExists(path)) return;
        std::wstring ext = util::extName(path);
        if (isExecutableExt(ext)) {
            std::wstring msg = i18n::trf(L"This attachment can run a program on your computer.\n\nOpen \"%s\" anyway?", util::baseName(path).c_str());
            if (MessageBoxW(app->hwnd, msg.c_str(), i18n::tr(L"Open attachment").c_str(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        }
        ShellExecuteW(app->hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

static void logMenuItems(HWND h, HMENU menu, int depth) {
    if (!menu || depth > 4) return;
    // Let the main window refresh dynamic check marks as it does when a menu opens.
    SendMessageW(h, WM_INITMENUPOPUP, (WPARAM)menu, 0);
    int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        wchar_t buf[256] = {};
        GetMenuStringW(menu, (UINT)i, buf, 255, MF_BYPOSITION);
        UINT st = GetMenuState(menu, (UINT)i, MF_BYPOSITION);
        UINT id = GetMenuItemID(menu, (UINT)i);
        util::logLine(util::format(L"MENUSTATE depth=%d id=%u checked=%d disabled=%d text=%s",
            depth, (unsigned)id, (st & MF_CHECKED) ? 1 : 0, (st & MF_GRAYED) ? 1 : 0, buf));
        HMENU sub = GetSubMenu(menu, i);
        if (sub) logMenuItems(h, sub, depth + 1);
    }
}

LRESULT CALLBACK MainWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    JopApp* app = (JopApp*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_COPYDATA: {
            COPYDATASTRUCT* cds = (COPYDATASTRUCT*)lp;
            if (cds && cds->dwData == 0x4A58504D && app) {
                util::logLine(L"MENUSTATE BEGIN");
                logMenuItems(h, GetMenu(h), 0);
                util::logLine(L"MENUSTATE END");
                return TRUE;
            }
            break;
        }
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
            app = (JopApp*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)app);
            if (app) app->hwnd = h;
            return TRUE;
        }
        case WM_CREATE:
            return 0;
        case WM_SIZE:
            if (app) { app->layoutChildren(); InvalidateRect(h, nullptr, FALSE); }
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lp;
            mmi->ptMinTrackSize.x = 720;
            mmi->ptMinTrackSize.y = 500;
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            if (!app) break;
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            app->paint(dc, ps.rcPaint);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_INITMENUPOPUP: {
            if (app) {
                HMENU menu = (HMENU)wp;
                CheckMenuItem(menu, CMD_LAYOUT_EDITOR, MF_BYCOMMAND | (app->layoutMode == 0 ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_LAYOUT_SPLIT, MF_BYCOMMAND | (app->layoutMode == 1 ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_LAYOUT_STYLED, MF_BYCOMMAND | (app->layoutMode == 2 ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_DISTRACTION_FREE, MF_BYCOMMAND | (app->distractionFree ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_DARK_MODE, MF_BYCOMMAND | (app->darkMode ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_LINE_NUMBERS, MF_BYCOMMAND | (app->showLineNumbers ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_STATUS_POSITION, MF_BYCOMMAND | (app->showStatusPosition ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_STATUS_COUNTS, MF_BYCOMMAND | (app->showStatusCounts ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_SIDEBAR, MF_BYCOMMAND | (!app->sidebarCollapsed ? MF_CHECKED : MF_UNCHECKED));
                CheckMenuItem(menu, CMD_TOGGLE_LIST, MF_BYCOMMAND | (!app->listCollapsed ? MF_CHECKED : MF_UNCHECKED));
                for (int i = 0; i <= CMD_DF_COLOR_DARK - CMD_DF_COLOR_DEFAULT; ++i) {
                    CheckMenuItem(menu, CMD_DF_COLOR_DEFAULT + i, MF_BYCOMMAND | (app->distractionFreeColor == i ? MF_CHECKED : MF_UNCHECKED));
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            if (!app) break;
            int id = LOWORD(wp), code = HIWORD(wp);
            if (id == ID_EDITOR && code == EN_CHANGE) { app->handleEditorChange(); return 0; }
            if (id == ID_TITLE && code == EN_CHANGE) { app->handleTitleChange(); return 0; }
            if (id == ID_SEARCH && code == EN_CHANGE) {
                KillTimer(h, TIMER_SEARCH);
                SetTimer(h, TIMER_SEARCH, 180, nullptr);
                return 0;
            }
            if (id == ID_NOTELIST && code == LBN_SELCHANGE) {
                if (app->loading) return 0;
                int sel = (int)SendMessageW(app->noteList, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < (int)app->items.size()) {
                    std::wstring nid = app->items[sel].id;
                    if (nid != app->currentNoteId) {
                        app->commitEditor(false);
                        app->currentNoteId = nid;
                        app->loadNote(nid);
                    }
                }
                return 0;
            }
            if (code == 0 || code == 1 || code == BN_CLICKED) {
                if ((id >= CMD_NEW_NOTE && id <= CMD_TOGGLE_GIRL_MODE) || (id >= 9000 && id < 9200)) { app->executeCommand(id); return 0; }
            }
            return 0;
        }
        case WM_DRAWITEM: {
            if (!app) break;
            DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lp;
            if (dis && dis->CtlID == ID_NOTELIST) { app->paintNoteRow(h, dis); return TRUE; }
            return 0;
        }
        case WM_NOTIFY: {
            if (!app) break;
            NMHDR* nh = (NMHDR*)lp;
            if (nh && nh->hwndFrom == app->preview && nh->code == EN_LINK) { openPreviewLink(app, lp); return 0; }
            break;
        }
        case WM_RBUTTONDOWN:
            if (app && app->distractionFree) { app->toggleDistractionFreeToolbar(); return 0; }
            break;
        case WM_MOUSEMOVE: {
            if (!app) break;
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            app->mouse = pt;
            if (app->draggingSidebar) {
                app->setSidebarWidth((int)pt.x);
            } else if (app->draggingList) {
                Layout L = app->getLayout();
                app->setListWidth((int)pt.x - L.sidebarW);
            } else if (app->draggingSplit) {
                Layout L = app->getLayout();
                if (L.paneW > 0) {
                    double ratio = (double)(pt.x - L.editorX) / (double)L.paneW;
                    ratio = std::max(0.28, std::min(0.72, ratio));
                    app->splitRatio = ratio;
                    app->layoutChildren();
                }
            }
            if (!app->mainMouseTracking) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
                TrackMouseEvent(&tme);
                app->mainMouseTracking = true;
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (app && !app->draggingSplit && !app->draggingSidebar && !app->draggingList) { app->mouse.x = app->mouse.y = -1; app->mainMouseTracking = false; InvalidateRect(h, nullptr, FALSE); }
            return 0;
        case WM_SETCURSOR: {
            if (app && LOWORD(lp) == HTCLIENT) {
                Layout L = app->getLayout();
                POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt);
                if (!app->distractionFree && L.sidebarDivider.right > L.sidebarDivider.left) {
                    RECT r = L.sidebarDivider; InflateRect(&r, 2, 0);
                    if (PtInRect(&r, pt) || app->draggingSidebar) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                }
                if (!app->distractionFree && L.listDivider.right > L.listDivider.left) {
                    RECT r = L.listDivider; InflateRect(&r, 2, 0);
                    if (PtInRect(&r, pt) || app->draggingList) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                }
                if (app->hasNote && app->layoutMode == 1) {
                    RECT r = L.splitter; InflateRect(&r, 3, 0);
                    if (PtInRect(&r, pt) || app->draggingSplit) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                }
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            if (!app) break;
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            Layout L = app->getLayout();
            auto hit = [&](const RECT& r) { return PtInRect(&r, pt) != FALSE; };
            if (app->handleFormatBarClick(pt.x, pt.y)) return 0;
            // Drag handles for the left panels.
            if (!app->distractionFree && L.sidebarDivider.right > L.sidebarDivider.left && hit(L.sidebarDivider)) {
                app->draggingSidebar = true;
                SetCapture(h);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return 0;
            }
            if (!app->distractionFree && L.listDivider.right > L.listDivider.left && hit(L.listDivider)) {
                app->draggingList = true;
                SetCapture(h);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return 0;
            }
            // Top bar.
            if (hit(L.searchBox)) {
                if (hit(L.searchClear) && !app->searchText.empty()) {
                    SetWindowTextW(app->searchEdit, L"");
                    app->applySearchFromEdit();
                }
                app->focusSearch();
                return 0;
            }
            if (hit(L.btnNew)) { app->newNote(); return 0; }
            if (hit(L.btnSync)) { app->syncNow(); return 0; }
            if (hit(L.listToggle)) { app->toggleNoteList(); return 0; }
            if (L.listCollapsed && pt.x >= L.listHeader.left && pt.x <= L.listHeader.right && pt.y >= L.listHeader.top && pt.y <= L.list.bottom) {
                app->toggleNoteList();
                return 0;
            }
            if (hit(L.sortButton)) { app->openSortMenu(); return 0; }

            if (app->hasNote) {
                if (app->currentNote.deletedTime > 0) {
                    if (hit(L.trashRestore)) { app->restoreCurrentNote(); return 0; }
                    if (hit(L.trashDelete)) { app->deleteCurrentNote(true); return 0; }
                } else {
                    if (hit(L.starButton)) { app->toggleFavorite(); return 0; }
                    if (hit(L.todoButton)) { app->toggleTodo(); return 0; }
                    if (hit(L.moreButton)) { POINT sp = { L.moreButton.left, L.moreButton.bottom + 4 }; ClientToScreen(h, &sp); app->openNoteMenu(sp); return 0; }
                }
                // Tag chips.
                RECT addRect = {};
                auto chips = app->tagChipRects(L, &addRect);
                for (const auto& ch : chips) {
                    if (hit(ch.first)) { app->selectView(ViewKind::Tag, ch.second); return 0; }
                }
                if (addRect.right > addRect.left && hit(addRect)) { app->openTagMenu(); return 0; }

                // View switch in the formatting toolbar.
                if (app->currentNote.deletedTime == 0) {
                    int segW = 56, segX = L.editorX + L.paneW - 16 - segW * 3, segY = L.toolbar.top + 7;
                    if (segX > L.editorX + 16 + 12 * 29 + 8) {
                        static const int layoutCmds[3] = { CMD_LAYOUT_EDITOR, CMD_LAYOUT_SPLIT, CMD_LAYOUT_STYLED };
                        for (int i = 0; i < 3; ++i) {
                            RECT r = { segX + i * segW, segY, segX + (i + 1) * segW, segY + 28 };
                            if (hit(r)) {
                                app->executeCommand(layoutCmds[i]);
                                return 0;
                            }
                        }
                    }
                }
                // Splitter drag.
                if (app->layoutMode == 1) {
                    RECT sr = L.splitter; InflateRect(&sr, 3, 0);
                    if (hit(sr)) { app->draggingSplit = true; SetCapture(h); SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return 0; }
                }
            } else {
                if (L.emptyButton.right > L.emptyButton.left && hit(L.emptyButton)) { app->newNote(); return 0; }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (app && (app->draggingSplit || app->draggingSidebar || app->draggingList)) {
                bool wasSplit = app->draggingSplit;
                bool wasSidebar = app->draggingSidebar;
                bool wasList = app->draggingList;
                app->draggingSplit = false;
                app->draggingSidebar = false;
                app->draggingList = false;
                ReleaseCapture();
                if (wasSplit) {
                    int pct = (int)(app->splitRatio * 100.0 + 0.5);
                    pct = std::max(28, std::min(72, pct));
                    app->store.setIntSetting(L"editor.splitRatio", pct);
                }
                if (wasSidebar) app->store.setIntSetting(L"ui.sidebarWidth", app->customSidebarWidth);
                if (wasList) app->store.setIntSetting(L"ui.listWidth", app->customListWidth);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (app) {
                app->draggingSplit = false;
                app->draggingSidebar = false;
                app->draggingList = false;
            }
            return 0;
        case WM_TIMER: {
            if (!app) break;
            if (wp == TIMER_SAVE) {
                KillTimer(h, TIMER_SAVE);
                app->commitEditor(true);
                return 0;
            }
            if (wp == TIMER_STYLE) {
                KillTimer(h, TIMER_STYLE);
                app->applyMarkdownStyles(false);
                return 0;
            }
            if (wp == TIMER_SEARCH) {
                KillTimer(h, TIMER_SEARCH);
                app->applySearchFromEdit();
                return 0;
            }
            if (wp == TIMER_TOAST) {
                KillTimer(h, TIMER_TOAST);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (wp == TIMER_MINUTE) {
                app->checkReminders();
                app->backupTick();
                if (app->noteList) InvalidateRect(app->noteList, nullptr, FALSE);
                if (app->sidebar) InvalidateRect(app->sidebar, nullptr, FALSE);
                InvalidateRect(h, nullptr, FALSE);
                if (!app->syncing) {
                    SyncConfig cfg = app->syncConfig();
                    if (syncTargetConfigured(cfg) && app->store.getIntSetting(L"sync.auto", 0) != 0) {
                        int mins = std::max(1, app->store.getIntSetting(L"sync.interval", 5));
                        int64_t last = std::max(app->lastAutoTry, _wtoi64(app->store.getSetting(L"sync.lastAttempt", L"0").c_str()));
                        int64_t now = util::nowMs();
                        if (now - last >= (int64_t)mins * 60000) {
                            app->lastAutoTry = now;
                            app->syncNow();
                        }
                    }
                }
                return 0;
            }
            break;
        }
        case WM_CTLCOLOREDIT: {
            if (!app) break;
            HDC dc = (HDC)wp;
            HWND ctl = (HWND)lp;
            if (ctl == app->searchEdit) {
                SetBkColor(dc, app->themeInput);
                SetTextColor(dc, app->themeText);
                return (LRESULT)app->brushSearch;
            }
            if (ctl == app->titleEdit) {
                SetBkColor(dc, app->themeBg);
                SetTextColor(dc, app->themeText);
                return (LRESULT)app->brushWhite;
            }
            break;
        }
        case WM_CTLCOLORLISTBOX:
            if (app && app->brushWhite) return (LRESULT)app->brushWhite;
            break;
        case WM_APP_SYNC_PROGRESS: {
            if (!app) break;
            std::wstring* line = (std::wstring*)lp;
            if (line) {
                if (!line->empty()) app->syncProgress = *line;
                delete line;
            }
            app->setSyncStatusFromStore();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_APP_SYNC_DONE: {
            if (!app) break;
            SyncResult* res = (SyncResult*)lp;
            app->finishSync(res);
            return 0;
        }
        case WM_CLOSE: {
            if (app) {
                if (app->dirty && app->hasNote) app->commitEditor(false);
                if (app->distractionFree) app->setDistractionFree(false);
                app->saveWindowPlacement();
                if (app->syncing && app->syncCancel) app->syncCancel->store(true);
            }
            DestroyWindow(h);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(h, TIMER_SAVE);
            KillTimer(h, TIMER_SEARCH);
            KillTimer(h, TIMER_TOAST);
            KillTimer(h, TIMER_MINUTE);
            KillTimer(h, TIMER_STYLE);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

std::wstring chooseDataDir() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring dir;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--data-dir" && i + 1 < argc) { dir = argv[++i]; }
            else if (util::startsWith(a, L"--data-dir=")) { dir = a.substr(11); }
        }
        LocalFree(argv);
    }
    if (dir.empty()) {
        wchar_t env[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"JOPXP_DATA_DIR", env, MAX_PATH);
        if (n > 0 && n < MAX_PATH) dir = std::wstring(env, n);
    }
    if (dir.empty()) {
        std::wstring exe = util::exeDir();
        if (util::fileExists(util::joinPath(exe, L"portable.txt"))) dir = util::joinPath(exe, L"JopXP-data");
        else dir = util::joinPath(util::appDataDir(), L"JopXP");
    }
    dir = util::absolutePath(dir);
    return dir;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // Enable visual styles for common controls (manifest also requests them).
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);
    OleInitialize(nullptr);

    // Opt in to DPI awareness on Vista and later, without importing the API on XP.
    typedef BOOL (WINAPI *SetProcessDPIAwareFn)(void);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        SetProcessDPIAwareFn fn = (SetProcessDPIAwareFn)GetProcAddress(user32, "SetProcessDPIAware");
        if (fn) fn();
    }

    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR gdiToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiToken, &gsi, nullptr) != Gdiplus::Ok) {
        MessageBoxW(nullptr, i18n::tr(L"Could not start the graphics library.").c_str(), L"JopXP", MB_OK | MB_ICONERROR);
        OleUninitialize();
        return 1;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    wc.hbrBackground = nullptr;
    wc.lpfnWndProc = MainWndProc;
    wc.lpszClassName = L"JopXPMain";
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, i18n::tr(L"Could not register the JopXP window class.").c_str(), L"JopXP", MB_OK | MB_ICONERROR);
        Gdiplus::GdiplusShutdown(gdiToken);
        OleUninitialize();
        return 1;
    }

    std::wstring profileRoot = chooseDataDir();
    std::wstring profileName = L"Default";
    {
        std::wstring ptext;
        if (util::readFileText(util::joinPath(profileRoot, L"profile.txt"), ptext)) {
            std::wstring n = util::trim(ptext);
            if (!n.empty()) profileName = n;
        }
    }
    std::wstring dataDir = profileRoot;
    if (util::lower(profileName) != L"default") dataDir = util::joinPath(util::joinPath(profileRoot, L"profiles"), profileName);
    JopApp app;
    app.profileRoot = profileRoot;
    app.profileName = profileName;
    std::wstring err;
    if (!app.init(hInst, dataDir, &err)) {
        std::wstring msg = i18n::trf(L"JopXP could not start.\n\n%s\n\nData folder: %s", err.c_str(), dataDir.c_str());
        MessageBoxW(nullptr, msg.c_str(), L"JopXP", MB_OK | MB_ICONERROR);
        app.shutdown();
        Gdiplus::GdiplusShutdown(gdiToken);
        OleUninitialize();
        return 1;
    }
    ShowWindow(app.hwnd, SW_SHOW);
    UpdateWindow(app.hwnd);
    if (app.noteList) SetFocus(app.noteList);
    app.checkReminders();
    app.backupTick();

    ACCEL accels[] = {
        { FVIRTKEY | FCONTROL, 'N', CMD_NEW_NOTE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'N', CMD_NEW_NOTEBOOK },
        { FVIRTKEY | FCONTROL, 'T', CMD_NEW_TAG },
        { FVIRTKEY | FCONTROL, 'F', CMD_FOCUS_SEARCH },
        { FVIRTKEY | FCONTROL, 'P', CMD_FOCUS_SEARCH },
        { FVIRTKEY | FCONTROL, 'S', CMD_SAVE },
        { FVIRTKEY | FCONTROL, 'E', CMD_FOCUS_EDITOR },
        { FVIRTKEY | FCONTROL, 'Q', CMD_EXIT },
        { FVIRTKEY | FCONTROL, VK_OEM_COMMA, CMD_SETTINGS },
        { FVIRTKEY | FCONTROL | FSHIFT, 'S', CMD_SYNC },
        { FVIRTKEY | FCONTROL | FSHIFT, 'P', CMD_PRINT },
        { FVIRTKEY | FCONTROL | FSHIFT, 'A', CMD_ATTACH_FILE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'D', CMD_DUPLICATE_NOTE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'F', CMD_TOGGLE_FAVORITE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'G', CMD_TOGGLE_TODO },
        { FVIRTKEY | FCONTROL | FSHIFT, 'H', CMD_HISTORY },
        { FVIRTKEY | FCONTROL | FSHIFT, 'I', CMD_NOTE_PROPERTIES },
        { FVIRTKEY | FCONTROL | FSHIFT, 'X', CMD_FORMAT_STRIKE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'C', CMD_FORMAT_CODE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'Q', CMD_FORMAT_QUOTE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'U', CMD_FORMAT_BULLETS },
        { FVIRTKEY | FCONTROL | FSHIFT, 'O', CMD_FORMAT_NUMBERS },
        { FVIRTKEY | FCONTROL | FSHIFT, 'T', CMD_FORMAT_TODO },
        { FVIRTKEY | FCONTROL, 'B', CMD_FORMAT_BOLD },
        { FVIRTKEY | FCONTROL, 'I', CMD_FORMAT_ITALIC },
        { FVIRTKEY | FCONTROL, 'K', CMD_FORMAT_LINK },
        { FVIRTKEY | FCONTROL, '1', CMD_LAYOUT_EDITOR },
        { FVIRTKEY | FCONTROL, '2', CMD_LAYOUT_SPLIT },
        { FVIRTKEY | FCONTROL, '3', CMD_LAYOUT_STYLED },
        { FVIRTKEY | FCONTROL, VK_OEM_PLUS, CMD_ZOOM_IN },
        { FVIRTKEY | FCONTROL | FSHIFT, VK_OEM_PLUS, CMD_ZOOM_IN },
        { FVIRTKEY | FCONTROL, VK_ADD, CMD_ZOOM_IN },
        { FVIRTKEY | FCONTROL, VK_OEM_MINUS, CMD_ZOOM_OUT },
        { FVIRTKEY | FCONTROL, VK_SUBTRACT, CMD_ZOOM_OUT },
        { FVIRTKEY | FCONTROL, '0', CMD_ZOOM_RESET },
        { FVIRTKEY | FCONTROL | FSHIFT, 'M', CMD_TOGGLE_DARK_MODE },
        { FVIRTKEY | FCONTROL | FALT, 'G', CMD_TOGGLE_GIRL_MODE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'B', CMD_TOGGLE_SIDEBAR },
        { FVIRTKEY | FCONTROL | FSHIFT, 'L', CMD_TOGGLE_LIST },
        { FVIRTKEY | FALT, VK_UP, CMD_NOTE_PREV },
        { FVIRTKEY | FALT, VK_DOWN, CMD_NOTE_NEXT },
        { FVIRTKEY | FALT | FSHIFT, VK_UP, CMD_MOVE_UP },
        { FVIRTKEY | FALT | FSHIFT, VK_DOWN, CMD_MOVE_DOWN },
        { FVIRTKEY, VK_F11, CMD_DISTRACTION_FREE },
        { FVIRTKEY, VK_F2, CMD_DF_TOOLBAR },
        { FVIRTKEY, VK_F1, CMD_HELP_CONTENTS },
        { FVIRTKEY | FCONTROL, VK_F1, CMD_HELP_SHORTCUTS },
    };
    HACCEL accel = CreateAcceleratorTableW(accels, (int)(sizeof(accels) / sizeof(accels[0])));

    MSG msg = {};
    BOOL getResult = 0;
    while ((getResult = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (app.distractionFree && msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            app.setDistractionFree(false);
            continue;
        }
        if (accel && app.hwnd && TranslateAcceleratorW(app.hwnd, accel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (accel) DestroyAcceleratorTable(accel);
    app.shutdown();
    Gdiplus::GdiplusShutdown(gdiToken);
    OleUninitialize();
    return getResult < 0 ? 1 : (int)msg.wParam;
}
