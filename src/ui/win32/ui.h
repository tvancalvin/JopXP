// JopXP - main window and application controller
#pragma once
#include <windows.h>
#include "core/db.h"
#include "core/sync.h"
#include <atomic>
#include <memory>
#include <thread>
#include <set>

namespace Gdiplus { class FontFamily; class Font; class Graphics; }

enum class ViewKind { All, Folder, Tag, Favorites, Conflicts, Trash, Search };

enum SettingsPage { SETTINGS_GENERAL = 0, SETTINGS_SYNC = 1, SETTINGS_APPEARANCE = 2, SETTINGS_BACKUP = 3, SETTINGS_ABOUT = 4 };

enum CommandId {
    CMD_NONE = 0,
    CMD_NEW_NOTE = 1001,
    CMD_NEW_NOTEBOOK,
    CMD_NEW_TAG,
    CMD_SAVE,
    CMD_SYNC,
    CMD_FOCUS_SEARCH,
    CMD_SETTINGS,
    CMD_EXIT,
    CMD_IMPORT_JEX,
    CMD_IMPORT_MD,
    CMD_IMPORT_RAW,
    CMD_IMPORT_ENEX,
    CMD_IMPORT_HTML,
    CMD_IMPORT_TXT,
    CMD_IMPORT_NOTION,
    CMD_EXPORT_JEX,
    CMD_EXPORT_MD,
    CMD_EXPORT_HTML,
    CMD_PRINT,
    CMD_EXPORT_PDF,
    CMD_LAYOUT_EDITOR,
    CMD_LAYOUT_SPLIT,
    CMD_LAYOUT_STYLED,
    CMD_DISTRACTION_FREE,
    CMD_TOGGLE_DARK_MODE,
    CMD_FORMAT_BOLD,
    CMD_FORMAT_ITALIC,
    CMD_FORMAT_STRIKE,
    CMD_FORMAT_CODE,
    CMD_FORMAT_CODE_BLOCK,
    CMD_FORMAT_QUOTE,
    CMD_FORMAT_BULLETS,
    CMD_FORMAT_NUMBERS,
    CMD_FORMAT_TODO,
    CMD_FORMAT_LINK,
    CMD_ATTACH_FILE,
    CMD_TOGGLE_FAVORITE,
    CMD_TOGGLE_TODO,
    CMD_NOTE_MENU,
    CMD_MENU,
    CMD_SORT_UPDATED,
    CMD_SORT_CREATED,
    CMD_SORT_TITLE,
    CMD_SORT_CUSTOM,
    CMD_SORT_REVERSE,
    CMD_MOVE_UP,
    CMD_MOVE_DOWN,
    CMD_SORT_MENU,
    CMD_NOTE_PROPERTIES,
    CMD_RESOLVE_CONFLICTS,
    CMD_RECORD_AUDIO,
    CMD_OCR_NOTE,
    CMD_PROFILE_NEW,
    CMD_HISTORY,
    CMD_DUPLICATE_NOTE,
    CMD_DELETE_NOTE,
    CMD_RESTORE_NOTE,
    CMD_DELETE_PERMANENT,
    CMD_EMPTY_TRASH,
    CMD_HELP_SHORTCUTS,
    CMD_HELP_CONTENTS,
    CMD_ABOUT,
    CMD_FOCUS_EDITOR,
    CMD_TOGGLE_SIDEBAR,
    CMD_TOGGLE_LIST,
    CMD_NOTE_PREV,
    CMD_NOTE_NEXT,
    CMD_OPEN_DATA_FOLDER,
    CMD_ZOOM_IN,
    CMD_ZOOM_OUT,
    CMD_ZOOM_RESET,
    CMD_DF_COLOR_DEFAULT,
    CMD_DF_COLOR_GRAY,
    CMD_DF_COLOR_WARM,
    CMD_DF_COLOR_GREEN,
    CMD_DF_COLOR_BLUE,
    CMD_DF_COLOR_LAVENDER,
    CMD_DF_COLOR_ROSE,
    CMD_DF_COLOR_DARK,
    CMD_DF_TOOLBAR,
    CMD_TOGGLE_LINE_NUMBERS,
    CMD_TOGGLE_STATUS_POSITION,
    CMD_TOGGLE_STATUS_COUNTS,
    CMD_TOGGLE_GIRL_MODE
};

struct SideItem {
    enum Kind { All, Favorites, Conflicts, Trash, FolderItem, TagItem, HeaderOnly } kind = All;
    std::wstring id;
    std::wstring title;
    int count = 0;
    int depth = 0;
    bool hasChildren = false;
    bool expanded = true;
    int y = 0, h = 30;
};

struct Layout {
    RECT client = {};
    RECT topbar = {};
    RECT searchBox = {};
    RECT searchClear = {};
    RECT btnNew = {};
    RECT btnSync = {};
    RECT sidebar = {};
    RECT listHeader = {};
    RECT sortButton = {};
    RECT listToggle = {};
    RECT list = {};
    RECT sidebarDivider = {};
    RECT listDivider = {};
    RECT editorPane = {};
    RECT titleEdit = {};
    RECT tagRow = {};
    RECT starButton = {};
    RECT todoButton = {};
    RECT moreButton = {};
    RECT trashRestore = {};
    RECT trashDelete = {};
    RECT toolbar = {};
    RECT editArea = {};
    RECT editor = {};
    RECT lineGutter = {};
    RECT preview = {};
    RECT splitter = {};
    RECT status = {};
    RECT emptyButton = {};
    int topH = 56, statusH = 26, contentTop = 56, contentBottom = 0;
    int sidebarW = 210, listW = 285, listHeaderH = 54, noteHeaderH = 126, toolbarH = 42;
    int editorX = 0, paneW = 0;
    bool splitVisible = false;
    bool sidebarCollapsed = false, listCollapsed = false;
};

struct PreviewLink {
    long cpMin = 0;
    long cpMax = 0;
    std::wstring target;
};

struct JopApp {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HWND sidebar = nullptr;
    HWND noteList = nullptr;
    HWND titleEdit = nullptr;
    HWND searchEdit = nullptr;
    HWND editor = nullptr;
    HWND lineNumbers = nullptr;
    HWND preview = nullptr;

    Store store;
    std::wstring dataDir;
    std::wstring profileRoot;
    std::wstring profileName = L"Default";
    std::wstring richEditClass;

    ViewKind view = ViewKind::All;
    std::wstring viewArg;
    std::wstring searchText;
    std::wstring sortBy = L"updated";
    bool sortDesc = true;
    int layoutMode = 1; // 0 editor only, 1 split, 2 styled Markdown editor
    double splitRatio = 0.5;
    int customSidebarWidth = 0;
    int customListWidth = 0;
    bool distractionFree = false;
    bool dfToolbarVisible = false;
    bool dfToolbarActive() const;
    bool darkMode = false;
    bool girlMode = false;
    COLORREF themeBg = RGB(255, 255, 255);
    COLORREF themeText = RGB(31, 35, 40);
    COLORREF themeInput = RGB(241, 243, 245);
    bool showLineNumbers = true;
    int distractionFreeColor = 1;

    std::vector<Folder> folders;
    std::vector<Tag> tags;
    std::vector<Note> items;
    int totalNotes = 0;
    std::set<std::wstring> collapsed;

    std::wstring currentNoteId;
    Note currentNote;
    bool hasNote = false;
    bool loading = false;
    bool dirty = false;
    bool previewDirty = true;
    std::wstring lastRenderedRtf;
    std::vector<PreviewLink> previewLinks;
    std::wstring editorFace = L"Consolas";
    std::wstring uiFace = L"Tahoma";
    bool applyingStyles = false;
    bool styledTextValid = false;
    std::wstring styledText;
    std::vector<std::pair<long, long>> styledRanges;
    bool textCountsValid = false;
    int lineGutterWidth = 0;
    int editorWordCount = 0;
    int editorCharCount = 0;

    int editorFontSize = 11;
    int previewFontSize = 10;
    bool confirmDelete = true;
    bool restoreSelection = true;
    bool showCounts = true;
    bool showStatusPosition = true;
    bool showStatusCounts = true;
    bool sidebarCollapsed = false;
    bool listCollapsed = false;

    int sidebarScroll = 0;
    int sidebarHover = -1;
    bool sidebarToggleHover = false;
    bool sidebarMouseTracking = false;
    bool mainMouseTracking = false;
    int listHover = -1;
    bool listMouseTracking = false;
    int64_t lastAutoTry = 0;

    bool syncing = false;
    std::wstring syncProgress;
    std::wstring syncStatusText;
    bool syncConfigured = false;
    bool syncHasLast = false;
    std::wstring syncLastStatus;
    std::shared_ptr<std::atomic<bool>> syncCancel;
    std::thread syncThread;

    std::wstring toast;
    int64_t toastUntil = 0;

    POINT mouse = { -1, -1 };
    bool draggingSplit = false;
    bool draggingSidebar = false;
    bool draggingList = false;
    WINDOWPLACEMENT savedPlacement = {};
    bool hasSavedPlacement = false;

    // GDI+ drawing resources
    Gdiplus::FontFamily* ffUI = nullptr;
    Gdiplus::Font* fTiny = nullptr;
    Gdiplus::Font* fSmall = nullptr;
    Gdiplus::Font* fSmallBold = nullptr;
    Gdiplus::Font* fBody = nullptr;
    Gdiplus::Font* fBodyBold = nullptr;
    Gdiplus::Font* fTitle = nullptr;
    Gdiplus::Font* fNoteTitle = nullptr;
    Gdiplus::Font* fH1 = nullptr;
    Gdiplus::Font* fH2 = nullptr;
    Gdiplus::Font* fLogo = nullptr;
    Gdiplus::Font* fItalic = nullptr;
    Gdiplus::Font* fQuote = nullptr;
    Gdiplus::Font* fMono = nullptr;

    HFONT hfTitle = nullptr;
    HFONT hfSearch = nullptr;
    HFONT hfControl = nullptr;
    HFONT hfEditor = nullptr;
    HBRUSH brushWhite = nullptr;
    HBRUSH brushGutter = nullptr;
    HBRUSH brushSearch = nullptr;
    HBRUSH brushPanel = nullptr;
    HDC mainMemDC = nullptr;
    HBITMAP mainBmp = nullptr;
    HBITMAP mainOldBmp = nullptr;
    int mainBmpW = 0, mainBmpH = 0;
    HDC sideMemDC = nullptr;
    HBITMAP sideBmp = nullptr;
    HBITMAP sideOldBmp = nullptr;
    int sideBmpW = 0, sideBmpH = 0;
    mutable bool sideItemsValid = false;
    mutable std::vector<SideItem> sideItemsCache;
    mutable bool statsValid = false;
    mutable Stats statsCache;

    JopApp();
    ~JopApp();

    bool init(HINSTANCE inst, const std::wstring& dataDir, std::wstring* err);
    void shutdown();
    bool registerClasses();
    void createWindows();
    void loadFonts();
    void unloadFonts();
    void loadSettings();
    void loadLanguage();
    void applyLanguage();
    void applyFonts();
    void zoomView(int step);
    void applySettings();
    void applyTheme();
    void applyEditorColors();
    void applyMarkdownStyles(bool full = true);
    void toggleDarkMode();
    void toggleGirlMode();
    void refreshThemeViews();
    void toggleLineNumbers();
    void toggleStatusPosition();
    void toggleStatusCounts();
    void invalidateStatus();
    void paintLineNumbers(HDC dc);
    void ensureTextCounts();
    int lineNumberGutterWidth() const;
    COLORREF distractionFreeBackground() const;
    void setDistractionFreeColor(int index);
    void saveWindowPlacement();

    Layout getLayout() const;
    void layoutChildren();
    void toggleSidebar();
    void toggleNoteList();
    void setSidebarWidth(int newW);
    void setListWidth(int newW);
    void setLayoutMode(int mode);
    void setDistractionFree(bool on);
    void toggleDistractionFree();
    void toggleDistractionFreeToolbar();
    bool handleFormatBarClick(int x, int y);
    void loadMoreNotes();
    void maybeLoadMoreNotes();
    bool backupNow(std::wstring* err = nullptr);
    bool backupBeforeSync();
    bool backupTick();
    bool restoreBackupFrom(const std::wstring& path, std::wstring* err = nullptr);

    // Painting (ui.cpp)
    void paint(HDC hdc, const RECT& clip);
    void paintTopbar(Gdiplus::Graphics& g, const Layout& L);
    void paintListHeader(Gdiplus::Graphics& g, const Layout& L);
    void paintNoteHeader(Gdiplus::Graphics& g, const Layout& L);
    void paintToolbar(Gdiplus::Graphics& g, const Layout& L);
    void paintFormatIcons(Gdiplus::Graphics& g, int x, int y, int count, bool enabled);
    void paintDfToolbar(Gdiplus::Graphics& g, const Layout& L);
    void paintEmpty(Gdiplus::Graphics& g, const Layout& L);
    void paintStatus(Gdiplus::Graphics& g, const Layout& L);
    void paintToast(Gdiplus::Graphics& g, const Layout& L);
    void paintSidebar(HWND hwnd, HDC hdc);
    void paintNoteRow(HWND hwnd, const DRAWITEMSTRUCT* dis);
    void paintEmptyList(HDC hdc, const RECT& rc);

    // Sidebar model / hit testing
    void buildSideItems(std::vector<SideItem>& out) const;
    int sidebarContentHeight() const;
    int sidebarMaxScroll(int viewH) const;
    void onSidebarClick(int x, int y, bool rightButton);
    void onSidebarWheel(int delta);
    void showSidebarContextMenu(const SideItem& item, POINT screenPt);

    // Tag chips in the note header (screen coords are parent client coords)
    std::vector<std::pair<RECT, std::wstring>> tagChipRects(const Layout& L, RECT* addRect) const;

    // Data / view management
    NoteQuery currentQuery() const;
    std::wstring currentViewTitle() const;
    void refreshAll(bool keepNote = true, bool reloadCurrent = false);
    void refreshSidebar();
    void refreshNoteList(bool reloadCurrent);
    void selectView(ViewKind kind, const std::wstring& arg = L"");
    void clearSelectedNote();
    void loadNote(const std::wstring& id);
    void updateNoteListItem();
    void updateWindowTitle();
    void openSettings(bool syncPage = false, bool* syncRequested = nullptr, int page = -1);
    void showToast(const std::wstring& text, int ms = 3200);

    // Editing
    bool commitEditor(bool renderPreview = true);
    void renderPreview();
    bool ensureActiveNote();
    void newNote();
    void newNotebook();
    void newTag();
    void duplicateCurrentNote();
    void deleteCurrentNote(bool permanent = false);
    void restoreCurrentNote();
    void emptyTrash();
    void toggleFavorite();
    void toggleTodo();
    void toggleTodoCompleted(const std::wstring& noteId);
    void moveCurrentNoteTo(const std::wstring& folderId);
    void moveCurrentNote(int delta);
    void showNoteProperties();
    void resolveConflicts();
    void checkReminders();
    void newProfile();
    void switchProfile(const std::wstring& name);
    void recordAudioNote();
    void ocrCurrentNote();
    void openTagMenu();
    void openNoteMenu(POINT screenPt);
    HMENU buildMainMenu() const;
    void openSortMenu();
    void showHistory();
    void showShortcuts();
    void openHelp();
    void selectAdjacentNote(int delta);
    void attachFile();
    void formatWrap(const std::wstring& prefix, const std::wstring& suffix, const std::wstring& placeholder);
    void formatLinePrefix(const std::wstring& prefix);
    void formatCodeBlock();
    void formatLink();
    void insertAtSelection(const std::wstring& text, int selectStartOffset = -1, int selectLength = 0);
    void applyToolbarCommand(int cmd);
    void focusSearch();
    void applySearchFromEdit();
    void handleEditorChange();
    void handleTitleChange();
    void executeCommand(int cmd);

    // Files / import / export
    void importJexFile();
    void importMarkdownFolder();
    void importRawFolder();
    void importEnexFile();
    void importHtmlFolder();
    void importTextFolder();
    void importNotionFolder();
    void exportJexFile();
    void exportMarkdownFolder();
    void exportHtmlFolder();
    void printCurrentNote();
    void exportPdfCurrentNote();
    bool noteRtfForPage(int contentWidthPx, int fontPt, std::wstring& rtfOut);

    // Sync
    SyncConfig syncConfig() const;
    void syncNow();
    void startSyncThread(const SyncConfig& cfg);
    void finishSync(SyncResult* result);
    void setSyncStatusFromStore();
};

// Dialog and helper functions implemented in dialogs.cpp
bool promptText(HWND owner, const std::wstring& title, const std::wstring& label, const std::wstring& initial, std::wstring& value);
bool showSettingsDialog(JopApp* app, bool syncPage, bool* syncRequested, int page = -1);
bool showHistoryDialog(JopApp* app, const std::wstring& noteId);
bool showNotePropertiesDialog(JopApp* app, const std::wstring& noteId);
bool showConflictsDialog(JopApp* app);
bool showAudioRecorder(HWND owner, std::wstring& wavPath, std::wstring& err);
std::wstring pickFolder(HWND owner, const std::wstring& title);

// Window messages used by worker threads
#define WM_APP_SYNC_DONE (WM_APP + 11)
#define WM_APP_SYNC_PROGRESS (WM_APP + 12)

// Shared helpers between ui.cpp and dialogs.cpp
namespace ui {
    extern const wchar_t* kAppName;
    extern const wchar_t* kAppVersion;
    std::wstring formatCount(int n, const wchar_t* one, const wchar_t* many);
    std::wstring defaultExportName(const wchar_t* prefix, const wchar_t* ext);
    std::wstring sanitizeFileName(const std::wstring& name);
    void centerWindow(HWND hwnd, HWND owner, int w, int h);
    bool folderDialog(HWND owner, const std::wstring& title, std::wstring& path);
    HFONT makeFont(int pt, bool bold = false);
    void setControlFont(HWND h, HFONT f);
    // Return an RTF picture group for a Joplin resource image URL (:/id), or an empty string.
    std::wstring rtfImageForUrl(const Store& store, const std::wstring& url, int maxWidthPx);
    // Give a RichEdit control a storage callback so pictures in RTF streams are kept.
    void attachRichEditImageStorage(HWND richEdit);
}
