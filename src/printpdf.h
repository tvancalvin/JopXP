// JopXP - print and PDF export for a note's formatted RTF preview.
#pragma once
#include <string>

namespace printpdf {

// Show the Windows print dialog and print the RTF document on the chosen printer.
// Returns false when the user cancels (error is empty) or when printing fails (error is set).
bool printRtf(void* ownerHwnd, const std::wstring& richEditClass, const std::wstring& rtf,
              const std::wstring& title, std::wstring& error,
              void (*prepareControl)(void*) = nullptr);

// Render the RTF document to a PDF file (A4 pages, 192 DPI JPEG pages).
bool rtfToPdf(const std::wstring& richEditClass, const std::wstring& rtf, const std::wstring& pdfPath,
              const std::wstring& title, std::wstring& error,
              void (*prepareControl)(void*) = nullptr);

} // namespace printpdf
