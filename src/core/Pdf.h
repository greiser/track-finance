// Minimal vector PDF writer (PDF 1.4): pages of text in the standard Helvetica fonts (WinAnsi
// encoding, so the text is selectable and searchable), lines and filled rectangles. No external
// libraries and no embedded fonts. Coordinates are points with the origin at the top left.
#pragma once
#include <string>
#include <vector>

#include "PrintLayout.h"

namespace tf {

class PdfDocument : public Canvas {
public:
    explicit PdfDocument(std::string title = {}, std::string author = {});
    void beginPage(double widthPt, double heightPt);
    void text(double x, double y, const std::string& utf8, Face f, double size, Rgb c) override;
    void line(double x1, double y1, double x2, double y2, double width, Rgb c) override;
    void fillRect(double x, double y, double w, double h, Rgb c) override;
    void strokeRect(double x, double y, double w, double h, double width, Rgb c) override;
    int pageCount() const { return static_cast<int>(pages_.size()); }
    // The finished file.
    std::string bytes() const;

private:
    struct Page {
        double w, h;
        std::string content;
    };
    Page& cur();
    std::string title_, author_;
    std::vector<Page> pages_;
};

// The whole document as a PDF (every page of the layout).
std::string tableDocPdf(const TableDoc& d, const PageSetup& s, const std::string& printedOn = {});

}  // namespace tf
