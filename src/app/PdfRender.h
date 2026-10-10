// First page of a PDF rendered by Windows itself (Windows.Data.Pdf, part of Windows 10/11: no
// library, no extra DLL). Kept in its own translation unit: C++/WinRT headers do not mix with wx.
#pragma once
#include <string>

namespace pdfrender {

struct Page {
    std::string png;   // the page as PNG bytes (empty on failure)
    int pageCount = 0;
    double widthPt = 0, heightPt = 0;  // the page's size in points
    std::string error;                 // why it failed (diagnostics)
};

// Renders page `index` (0-based) of the PDF in `bytes` at `widthPx` pixels wide. Runs on a worker
// thread (multi-threaded apartment) and waits for it, so it is safe from the UI thread.
Page render(const std::string& bytes, int widthPx, int index = 0);

}  // namespace pdfrender
