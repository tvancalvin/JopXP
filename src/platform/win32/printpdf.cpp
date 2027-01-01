// JopXP - print and PDF export.
// The note is rendered to RTF for the RichEdit preview. For printing and PDF
// export the RTF is laid out in an off-screen RichEdit control (twice the
// normal preview scale, about 192 DPI), painted into a tall bitmap with
// WM_PRINT, and cut into A4 pages at line boundaries. This avoids relying on
// EM_FORMATRANGE, which is not available in every RichEdit implementation.
// Each page is encoded as JPEG and placed in a small PDF file, or stretched
// onto the printer DC as a page image.
#include "platform/printpdf.h"
#include "core/util.h"
#include <windows.h>
#include <commdlg.h>
#include <richedit.h>
#include <objbase.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace printpdf {
namespace {

const int PAGE_W = 1588, PAGE_H = 2246; // A4 at 192 DPI
const int MARGIN = 144;                  // 0.75 inch
const int CONTENT_W = PAGE_W - 2 * MARGIN;
const int CONTENT_H = PAGE_H - 2 * MARGIN;

struct RtfCookie {
    std::string bytes;
    size_t pos = 0;
};

DWORD CALLBACK rtfInCallback(DWORD_PTR cookie, LPBYTE buff, LONG cb, LONG* read) {
    RtfCookie* c = (RtfCookie*)cookie;
    size_t left = c->bytes.size() - std::min(c->bytes.size(), c->pos);
    size_t take = std::min(left, (size_t)cb);
    if (take > 0) {
        std::memcpy(buff, c->bytes.data() + c->pos, take);
        c->pos += take;
    }
    *read = (LONG)take;
    return 0;
}

struct Dib {
    HBITMAP hbm = nullptr;
    void* bits = nullptr;
};

Dib createDib(int w, int h) {
    Dib d;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    d.hbm = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &d.bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    return d;
}

void freeDib(Dib& d) {
    if (d.hbm) { DeleteObject(d.hbm); d.hbm = nullptr; }
    d.bits = nullptr;
}

// Off-screen RichEdit control inside a tiny popup positioned far off screen.
class RichDoc {
public:
    ~RichDoc() { destroy(); }
    bool create(const std::wstring& cls, const std::wstring& rtf, void (*prepare)(void*), int width) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        owner_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, -32000, -32000, 10, 10, nullptr, nullptr, inst, nullptr);
        if (!owner_) return false;
        hwnd_ = CreateWindowExW(0, cls.c_str(), L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_NOHIDESEL,
                                0, 0, width, 400, owner_, nullptr, inst, nullptr);
        if (!hwnd_) return false;
        if (prepare) prepare(hwnd_);
        SendMessageW(hwnd_, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
        RtfCookie cookie;
        cookie.bytes = util::narrow(rtf);
        EDITSTREAM es = {};
        es.dwCookie = (DWORD_PTR)&cookie;
        es.pfnCallback = rtfInCallback;
        SendMessageW(hwnd_, EM_STREAMIN, SF_RTF, (LPARAM)&es);
        if (es.dwError != 0) return false;
        ShowWindow(owner_, SW_SHOWNOACTIVATE);
        return true;
    }
    void destroy() {
        if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
        if (owner_) { DestroyWindow(owner_); owner_ = nullptr; }
    }
    HWND hwnd() const { return hwnd_; }
private:
    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
};

// --------------------------------------------------------------- GDI+ JPEG

bool getJpegClsid(CLSID& clsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<BYTE> buf(size);
    Gdiplus::ImageCodecInfo* info = (Gdiplus::ImageCodecInfo*)buf.data();
    Gdiplus::GetImageEncoders(num, size, info);
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(info[i].MimeType, L"image/jpeg") == 0) {
            clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

bool encodeJpeg(HBITMAP hbm, const CLSID& clsid, std::string& out, std::wstring& err) {
    Gdiplus::Bitmap bmp(hbm, nullptr);
    if (bmp.GetLastStatus() != Gdiplus::Ok) { err = L"Cannot read the page image."; return false; }
    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(nullptr, TRUE, &stream) != S_OK || !stream) {
        err = L"Cannot create an image stream.";
        return false;
    }
    ULONG quality = 88;
    Gdiplus::EncoderParameters ep;
    ep.Count = 1;
    ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
    ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    ep.Parameter[0].NumberOfValues = 1;
    ep.Parameter[0].Value = &quality;
    Gdiplus::Status st = bmp.Save(stream, &clsid, &ep);
    if (st != Gdiplus::Ok) { stream->Release(); err = L"Cannot encode the page as JPEG."; return false; }
    STATSTG stat = {};
    if (stream->Stat(&stat, STATFLAG_NONAME) != S_OK) { stream->Release(); err = L"Cannot measure the JPEG page."; return false; }
    size_t n = (size_t)stat.cbSize.QuadPart;
    HGLOBAL hglob = nullptr;
    if (GetHGlobalFromStream(stream, &hglob) != S_OK || !hglob) { stream->Release(); err = L"Cannot access the JPEG page."; return false; }
    void* p = GlobalLock(hglob);
    if (!p) { stream->Release(); err = L"Cannot lock the JPEG page."; return false; }
    out.assign((const char*)p, n);
    GlobalUnlock(hglob);
    stream->Release();
    return true;
}

// ------------------------------------------------------------------ PDF file

struct PdfPage {
    int width = 0, height = 0;
    std::string jpeg;
};

std::string pdfNum(double v) {
    char b[64];
    _snprintf(b, sizeof(b) - 1, "%.2f", v);
    b[sizeof(b) - 1] = 0;
    return std::string(b);
}

std::string titlePdfHex(const std::wstring& title) {
    static const char* hex = "0123456789ABCDEF";
    std::string out = "<FEFF";
    for (wchar_t c : title) {
        unsigned v = (unsigned)(c & 0xFFFF);
        out += hex[(v >> 12) & 15]; out += hex[(v >> 8) & 15];
        out += hex[(v >> 4) & 15]; out += hex[v & 15];
    }
    out += ">";
    return out;
}

bool writePdf(const std::wstring& path, const std::vector<PdfPage>& pages, const std::wstring& title, std::wstring& err) {
    if (pages.empty()) { err = L"The note has no pages to export."; return false; }
    // Object numbers: 1 catalog, 2 pages, 3 info, then 3 per page (page, content, image).
    std::vector<std::string> objects;
    objects.resize(3);
    objects[0] = "<< /Type /Catalog /Pages 2 0 R >>";
    objects[1] = "<< /Type /Pages /Kids [";
    objects[2] = "<< /Title " + titlePdfHex(title) + " /Producer (JopXP) >>";
    for (size_t i = 0; i < pages.size(); ++i) {
        if (i) objects[1] += " ";
        objects[1] += util::formatA("%d 0 R", 4 + (int)i * 3);
    }
    objects[1] += "] /Count " + util::formatA("%d", (int)pages.size()) + " >>";
    const double pageW = 595.28, pageH = 841.89; // A4 in points
    for (size_t i = 0; i < pages.size(); ++i) {
        int pageObj = 4 + (int)i * 3;
        int contentObj = pageObj + 1;
        int imageObj = pageObj + 2;
        const PdfPage& pg = pages[i];
        std::string page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + pdfNum(pageW) + " " + pdfNum(pageH) +
            "] /Resources << /XObject << /Im0 " + util::formatA("%d 0 R", imageObj) +
            " >> >> /Contents " + util::formatA("%d 0 R", contentObj) + " >>";
        std::string content = "q " + pdfNum(pageW) + " 0 0 " + pdfNum(pageH) + " 0 0 cm /Im0 Do Q\n";
        std::string contentObjStr = "<< /Length " + util::formatA("%d", (int)content.size()) + " >>\nstream\n" + content + "endstream";
        std::string image = "<< /Type /XObject /Subtype /Image /Width " + util::formatA("%d", pg.width) +
            " /Height " + util::formatA("%d", pg.height) + " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length " +
            util::formatA("%d", (int)pg.jpeg.size()) + " >>\nstream\n" + pg.jpeg + "\nendstream";
        objects.push_back(page);
        objects.push_back(contentObjStr);
        objects.push_back(image);
    }
    std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> offsets(objects.size() + 1, 0);
    for (size_t i = 0; i < objects.size(); ++i) {
        offsets[i + 1] = out.size();
        out += util::formatA("%d 0 obj\n", (int)i + 1);
        out += objects[i];
        out += "\nendobj\n";
    }
    size_t xrefPos = out.size();
    out += util::formatA("xref\n0 %d\n", (int)objects.size() + 1);
    out += "0000000000 65535 f \n";
    for (size_t i = 1; i <= objects.size(); ++i) {
        char line[32];
        _snprintf(line, sizeof(line) - 1, "%010d 00000 n \n", (int)offsets[i]);
        line[sizeof(line) - 1] = 0;
        out += line;
    }
    out += "trailer\n<< /Size " + util::formatA("%d", (int)objects.size() + 1) + " /Root 1 0 R /Info 3 0 R >>\nstartxref\n" +
        util::formatA("%d", (int)xrefPos) + "\n%%EOF\n";
    if (!util::writeFile(path, out)) { err = L"Cannot write the PDF file: " + path; return false; }
    return true;
}

// ------------------------------------------------------------- page rendering

std::wstring cleanTitle(const std::wstring& title) {
    std::wstring t = util::trim(title);
    if (t.empty()) t = L"JopXP note";
    return t;
}

void drawHeaderFooter(HDC dc, const std::wstring& title, int pageNo) {
    HFONT hf = CreateFontW(-27, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    HFONT old = hf ? (HFONT)SelectObject(dc, hf) : nullptr;
    int saved = SaveDC(dc);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(105, 112, 122));
    RECT head = { MARGIN, 54, PAGE_W - MARGIN, 54 + 46 };
    DrawTextW(dc, title.c_str(), -1, &head, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    std::wstring foot = util::format(L"Page %d", pageNo);
    RECT fr = { MARGIN, PAGE_H - 100, PAGE_W - MARGIN, PAGE_H - 54 };
    DrawTextW(dc, foot.c_str(), -1, &fr, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    RestoreDC(dc, saved);
    if (old) SelectObject(dc, old);
    if (hf) DeleteObject(hf);
}

struct PageOutput {
    std::vector<HBITMAP> bitmaps;  // for printing
    std::vector<PdfPage> pdfPages; // for PDF
};

// Renders all pages as bitmaps for printing or as JPEG pages for PDF export.
// The RichEdit control is the size of one page. For each page we scroll to the
// next line that did not fit, paint the visible page with WM_PRINT and cut the
// bottom at the line boundary. This has no 32,000-pixel height limit.
bool renderPages(const std::wstring& richEditClass, const std::wstring& rtf, const std::wstring& title,
                 bool wantBitmap, PageOutput& out, std::wstring& err,
                 void (*prepareControl)(void*)) {
    RichDoc doc;
    if (!doc.create(richEditClass, rtf, prepareControl, CONTENT_W)) {
        err = L"Cannot prepare the note for printing or PDF export.";
        return false;
    }
    HWND hre = doc.hwnd();
    SetWindowPos(hre, nullptr, 0, 0, CONTENT_W, CONTENT_H, SWP_NOZORDER | SWP_NOMOVE);
    CHARRANGE cr = { 0, 0 };
    SendMessageW(hre, EM_EXSETSEL, 0, (LPARAM)&cr);
    int lineCount = (int)SendMessageW(hre, EM_GETLINECOUNT, 0, 0);
    if (lineCount < 1) lineCount = 1;

    CLSID jpegClsid = {};
    if (!wantBitmap && !getJpegClsid(jpegClsid)) {
        err = L"The JPEG encoder is not available.";
        return false;
    }

    Dib content = createDib(CONTENT_W, CONTENT_H);
    if (!content.hbm) { err = L"Cannot allocate a page bitmap."; return false; }
    HDC contentDc = CreateCompatibleDC(nullptr);
    HGDIOBJ oldContent = contentDc ? SelectObject(contentDc, content.hbm) : nullptr;
    Dib page = createDib(PAGE_W, PAGE_H);
    HDC pageDc = page.hbm ? CreateCompatibleDC(nullptr) : nullptr;
    HGDIOBJ oldPage = pageDc ? SelectObject(pageDc, page.hbm) : nullptr;
    if (!contentDc || !oldContent || !page.hbm || !pageDc || !oldPage) {
        if (oldContent && contentDc) SelectObject(contentDc, oldContent);
        if (contentDc) DeleteDC(contentDc);
        freeDib(content);
        if (oldPage && pageDc) SelectObject(pageDc, oldPage);
        if (pageDc) DeleteDC(pageDc);
        freeDib(page);
        err = L"Cannot allocate a page bitmap.";
        return false;
    }
    HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    RECT contentRect = { 0, 0, CONTENT_W, CONTENT_H };
    RECT pageRect = { 0, 0, PAGE_W, PAGE_H };

    auto scrollToY = [&](int y) {
        POINT pt = { 0, y };
        SendMessageW(hre, EM_SETSCROLLPOS, 0, (LPARAM)&pt);
    };
    auto lineTop = [&](int line) -> int {
        int idx = (int)SendMessageW(hre, EM_LINEINDEX, line, 0);
        if (idx < 0) return -1;
        LONG pos = (LONG)SendMessageW(hre, EM_POSFROMCHAR, (WPARAM)idx, 0);
        if (pos == -1) return -1;
        return (int)(short)HIWORD(pos);
    };
    auto lineEmpty = [&](int line) -> bool {
        int idx = (int)SendMessageW(hre, EM_LINEINDEX, line, 0);
        if (idx < 0) return true;
        return SendMessageW(hre, EM_LINELENGTH, (WPARAM)idx, 0) == 0;
    };

    std::wstring docTitle = cleanTitle(title);
    int pageNo = 1;
    int pageStart = 0;
    int scrollY = 0;
    bool failed = false;
    for (int guard = 0; guard < 10000 && pageStart < lineCount; ++guard) {
        // Do not create an empty page from RichEdit's trailing final line.
        if (pageStart == lineCount - 1 && pageNo > 1 && lineEmpty(pageStart)) break;
        scrollToY(scrollY);
        std::vector<int> tops;
        int nextLine = lineCount;
        for (int i = pageStart; i < lineCount; ++i) {
            int y = lineTop(i);
            if (y < 0) continue;
            if (i == pageStart) tops.push_back(std::max(0, y));
            else if (y >= CONTENT_H) { tops.push_back(y); nextLine = i; break; }
            else tops.push_back(y);
        }
        if (tops.empty()) tops.push_back(0);
        if (nextLine == lineCount) {
            int lh = 34;
            if (tops.size() >= 2) {
                int d = tops.back() - tops[tops.size() - 2];
                if (d > 4 && d < 400) lh = d;
            }
            tops.push_back(tops.back() + lh);
        }
        // tops[m] is the bottom of the last line that fits on this page.
        int m = 1;
        while (m < (int)tops.size() && tops[m] <= CONTENT_H) ++m;
        if (m > lineCount - pageStart) m = lineCount - pageStart;
        if (m < 1) m = 1;
        int breakOffset = tops[std::min(m, (int)tops.size() - 1)];
        int usedH = std::min(CONTENT_H, breakOffset);

        FillRect(contentDc, &contentRect, whiteBrush);
        SendMessageW(hre, WM_PRINT, (WPARAM)contentDc, PRF_CLIENT | PRF_ERASEBKGND);
        if (usedH < CONTENT_H) {
            RECT clearRect = { 0, usedH, CONTENT_W, CONTENT_H };
            FillRect(contentDc, &clearRect, whiteBrush);
        }
        GdiFlush();
        FillRect(pageDc, &pageRect, whiteBrush);
        BitBlt(pageDc, MARGIN, MARGIN, CONTENT_W, CONTENT_H, contentDc, 0, 0, SRCCOPY);
        drawHeaderFooter(pageDc, docTitle, pageNo);
        GdiFlush();
        if (wantBitmap) {
            // Give the printer a private copy of this page.
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = PAGE_W;
            bi.bmiHeader.biHeight = -PAGE_H;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 24;
            bi.bmiHeader.biCompression = BI_RGB;
            HDC screen2 = GetDC(nullptr);
            void* bits = nullptr;
            HBITMAP copy = CreateDIBSection(screen2, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            ReleaseDC(nullptr, screen2);
            if (!copy || !bits) { failed = true; break; }
            int rowBytes = ((PAGE_W * 3 + 3) & ~3);
            for (int y = 0; y < PAGE_H; ++y) {
                std::memcpy((BYTE*)bits + (size_t)y * rowBytes, (const BYTE*)page.bits + (size_t)y * rowBytes, (size_t)rowBytes);
            }
            GdiFlush();
            out.bitmaps.push_back(copy);
        } else {
            PdfPage pp;
            pp.width = PAGE_W;
            pp.height = PAGE_H;
            if (!encodeJpeg(page.hbm, jpegClsid, pp.jpeg, err)) { failed = true; break; }
            out.pdfPages.push_back(std::move(pp));
        }
        pageStart += m;
        scrollY += breakOffset;
        ++pageNo;
    }
    SelectObject(pageDc, oldPage);
    DeleteDC(pageDc);
    freeDib(page);
    SelectObject(contentDc, oldContent);
    DeleteDC(contentDc);
    freeDib(content);
    DeleteObject(whiteBrush);
    if (failed) {
        for (HBITMAP b : out.bitmaps) DeleteObject(b);
        out.bitmaps.clear();
        out.pdfPages.clear();
        return false;
    }
    return true;
}

} // namespace

// ------------------------------------------------------------------- printing

bool printRtf(void* ownerHwnd, const std::wstring& richEditClass, const std::wstring& rtf,
              const std::wstring& title, std::wstring& error, void (*prepareControl)(void*)) {
    error.clear();
    HWND owner = (HWND)ownerHwnd;
    PRINTDLGW pd = {};
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = owner;
    pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS | PD_HIDEPRINTTOFILE;
    if (!PrintDlgW(&pd)) return false; // user cancelled
    if (!pd.hDC) { error = L"No printer is available."; return false; }
    PageOutput pages;
    if (!renderPages(richEditClass, rtf, title, true, pages, error, prepareControl)) {
        DeleteDC(pd.hDC);
        return false;
    }
    HDC dc = pd.hDC;
    DOCINFOW di = {};
    di.cbSize = sizeof(di);
    std::wstring docName = cleanTitle(title);
    di.lpszDocName = docName.c_str();
    if (StartDocW(dc, &di) <= 0) {
        for (HBITMAP b : pages.bitmaps) DeleteObject(b);
        DeleteDC(dc);
        error = L"The printer rejected the print job.";
        return false;
    }
    int printerW = GetDeviceCaps(dc, HORZRES);
    int printerH = GetDeviceCaps(dc, VERTRES);
    if (printerW <= 0) printerW = GetDeviceCaps(dc, PHYSICALWIDTH);
    if (printerH <= 0) printerH = GetDeviceCaps(dc, PHYSICALHEIGHT);
    HDC mem = CreateCompatibleDC(dc);
    bool failed = (mem == nullptr);
    for (HBITMAP bmp : pages.bitmaps) {
        if (failed || StartPage(dc) <= 0) { failed = true; break; }
        HGDIOBJ old = SelectObject(mem, bmp);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        if (!StretchBlt(dc, 0, 0, printerW, printerH, mem, 0, 0, PAGE_W, PAGE_H, SRCCOPY)) failed = true;
        SelectObject(mem, old);
        if (EndPage(dc) <= 0) failed = true;
        if (failed) break;
    }
    if (mem) DeleteDC(mem);
    for (HBITMAP b : pages.bitmaps) DeleteObject(b);
    if (failed) {
        AbortDoc(dc);
        error = L"Printing failed. Check the printer and try again.";
        DeleteDC(dc);
        return false;
    }
    if (EndDoc(dc) <= 0) {
        error = L"Printing failed. Check the printer and try again.";
        DeleteDC(dc);
        return false;
    }
    DeleteDC(dc);
    return true;
}

// ----------------------------------------------------------------- PDF export

bool rtfToPdf(const std::wstring& richEditClass, const std::wstring& rtf, const std::wstring& pdfPath,
              const std::wstring& title, std::wstring& error, void (*prepareControl)(void*)) {
    error.clear();
    PageOutput pages;
    if (!renderPages(richEditClass, rtf, title, false, pages, error, prepareControl)) return false;
    return writePdf(pdfPath, pages.pdfPages, cleanTitle(title), error);
}

} // namespace printpdf
