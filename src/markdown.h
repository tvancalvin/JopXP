// JopXP - Markdown helpers: HTML, RTF for RichEdit preview, excerpts.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace md {

// Render GitHub-flavoured Markdown to an HTML fragment (no <html> wrapper).
std::wstring renderHtml(const std::wstring& markdown);

// Render a complete HTML document, useful for HTML export.
std::wstring renderHtmlDocument(const std::wstring& markdown, const std::wstring& title);

// Render Markdown to RTF that RichEdit 4.1 shows as a formatted preview.
// baseFontPt is the normal text size in points (10 or 11 is typical).
// If imageResolver returns an RTF picture group for an image URL, the preview
// shows that picture instead of the "[Image: alt]" placeholder.
typedef std::function<std::wstring(const std::wstring& src, int maxWidthPx)> ImageResolver;
struct RtfLink { std::wstring label; std::wstring target; };
struct RtfLineMarkers {
    wchar_t soft = 0;
    wchar_t hard = 0;
    wchar_t br = 0;
    int softCount = 0;
    int hardCount = 0;
    int brCount = 0;
};
std::wstring renderRtf(const std::wstring& markdown, int baseFontPt = 10,
                       const ImageResolver& imageResolver = ImageResolver(), int maxImageWidthPx = 0,
                       std::vector<RtfLink>* links = nullptr, bool dark = false,
                       RtfLineMarkers* lineMarkers = nullptr);

// Strip Markdown syntax and return readable plain text. If maxChars > 0 the
// result is cut at a word boundary and ends with "...".
std::wstring plainText(const std::wstring& markdown, size_t maxChars = 0);

// Short single-line excerpt for the note list. Newlines become spaces.
std::wstring excerpt(const std::wstring& markdown, size_t maxChars = 180);

// First non-empty line without Markdown markers, for default note titles.
std::wstring defaultTitle(const std::wstring& markdown);

} // namespace md
