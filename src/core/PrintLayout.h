// Page layout for printing and PDF: a TableDoc is laid out on pages in points (1/72 inch) and
// drawn onto an abstract Canvas, so the PDF writer (Pdf.h), the printer (wxPrintout) and the
// on-screen print preview all draw exactly the same pages.
//
// Text is measured with the standard Helvetica metrics (Arial, used on screen and on paper, has
// the same advance widths), so the layout is identical everywhere and testable without a UI.
//
// A page: the header (book name, title, period, KPIs on page 1; a compact running header after),
// the column header (repeated on every page), the rows, and a footer (book · title, "Page x of y").
// Scale to fit width shrinks everything so all columns fit across the page.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Export.h"

namespace tf {

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb&) const = default;
};

enum class Face { Regular = 0, Bold, Oblique };

// Advance width of UTF-8 text in points (Helvetica metrics; characters outside Windows-1252 count
// as a question mark).
double textWidth(std::string_view utf8, Face f, double size);
// Windows-1252 bytes for UTF-8 text (unknown characters become '?'). U+2212 minus becomes '-'.
std::string toWinAnsi(std::string_view utf8);
// Longest prefix of s that fits `width` with "…" appended (s itself when it fits).
std::string fitText(const std::string& s, Face f, double size, double width);

class Canvas {
public:
    virtual ~Canvas() = default;
    // y is the text baseline.
    virtual void text(double x, double y, const std::string& utf8, Face f, double size, Rgb c) = 0;
    virtual void line(double x1, double y1, double x2, double y2, double width, Rgb c) = 0;
    virtual void fillRect(double x, double y, double w, double h, Rgb c) = 0;
    virtual void strokeRect(double x, double y, double w, double h, double width, Rgb c) {
        line(x, y, x + w, y, width, c);
        line(x + w, y, x + w, y + h, width, c);
        line(x + w, y + h, x, y + h, width, c);
        line(x, y + h, x, y, width, c);
    }
    // Right-aligned / centred text (a screen canvas may align with its own font metrics).
    virtual void textRight(double right, double y, const std::string& s, Face f, double size, Rgb c) { text(right - textWidth(s, f, size), y, s, f, size, c); }
    virtual void textCenter(double cx, double y, const std::string& s, Face f, double size, Rgb c) { text(cx - textWidth(s, f, size) / 2, y, s, f, size, c); }
};

// Draws onto another canvas through a scale and an offset (scale to fit, check alignment offsets).
class TransformCanvas : public Canvas {
public:
    TransformCanvas(Canvas& inner, double scale, double dx, double dy) : in_(inner), s_(scale), dx_(dx), dy_(dy) {}
    void text(double x, double y, const std::string& t, Face f, double size, Rgb c) override { in_.text(dx_ + x * s_, dy_ + y * s_, t, f, size * s_, c); }
    void line(double x1, double y1, double x2, double y2, double w, Rgb c) override { in_.line(dx_ + x1 * s_, dy_ + y1 * s_, dx_ + x2 * s_, dy_ + y2 * s_, w * s_, c); }
    void fillRect(double x, double y, double w, double h, Rgb c) override { in_.fillRect(dx_ + x * s_, dy_ + y * s_, w * s_, h * s_, c); }
    void strokeRect(double x, double y, double w, double h, double lw, Rgb c) override { in_.strokeRect(dx_ + x * s_, dy_ + y * s_, w * s_, h * s_, lw * s_, c); }
    void textRight(double right, double y, const std::string& t, Face f, double size, Rgb c) override { in_.textRight(dx_ + right * s_, dy_ + y * s_, t, f, size * s_, c); }
    void textCenter(double cx, double y, const std::string& t, Face f, double size, Rgb c) override { in_.textCenter(dx_ + cx * s_, dy_ + y * s_, t, f, size * s_, c); }

private:
    Canvas& in_;
    double s_, dx_, dy_;
};

// Colours of the printed pages (the app's palette).
namespace ink {
constexpr Rgb text{0x1C, 0x22, 0x2E}, muted{0x66, 0x70, 0x80}, faint{0x9A, 0xA3, 0xB2}, accent{0x5B, 0x4B, 0xDB}, border{0xE4, 0xE7, 0xEC},
    borderStrong{0xCF, 0xD4, 0xDC}, band{0xF8, 0xF9, 0xFB}, good{0x13, 0x7A, 0x3E}, bad{0xC8, 0x2A, 0x2A}, white{0xFF, 0xFF, 0xFF};
}

enum class Margins { Narrow = 0, Normal, Wide };

struct PageSetup {
    double paperW = 612, paperH = 792;  // US Letter, portrait, points
    bool landscape = false;
    Margins margins = Margins::Normal;
    bool fitWidth = true;      // scale down so every column fits across the page
    bool repeatHeader = true;  // column header on every page
    bool pageNumbers = true;   // "Page x of y" footer
    bool splitRows = true;     // print Split rows
    double pageW() const { return landscape ? paperH : paperW; }
    double pageH() const { return landscape ? paperW : paperH; }
    double margin() const { return margins == Margins::Narrow ? 25.2 : margins == Margins::Wide ? 72.0 : 43.2; }  // 0.35 / 0.6 / 1 in
};

const char* marginsLabel(Margins m);  // "Narrow (0.35 in)"

// Splits rows of the given heights into pages. firstBody / otherBody: the height available for
// rows on page 1 / later pages. keepWithNext[i]: row i must not end a page (headings), unless
// the row would otherwise sit alone on its page. Returns [first, last) row ranges; at least one
// page (empty when there are no rows). A row taller than a page gets a page of its own.
std::vector<std::pair<int, int>> paginate(const std::vector<double>& heights, double firstBody, double otherBody,
                                          const std::vector<bool>& keepWithNext = {});

struct DocLayout {
    double scale = 1;           // applied to everything inside the margins
    double contentW = 0;        // usable width in layout units (page width / scale)
    double contentH = 0;
    std::vector<int> cols;      // printed column indices
    std::vector<double> colX, colW;  // per printed column (layout units, from the left margin)
    std::vector<int> rows;      // printed row indices into doc.rows
    std::vector<double> rowH;
    std::vector<std::pair<int, int>> pages;  // ranges into `rows`
    double firstHeaderH = 0, laterHeaderH = 0, columnHeaderH = 0, footerH = 0;
    int pageCount() const { return static_cast<int>(pages.size()); }
};

DocLayout layoutDoc(const TableDoc& d, const PageSetup& s);
// Draws page `index` (0-based) in page coordinates (points, origin top-left of the paper).
void drawDocPage(Canvas& c, const TableDoc& d, const DocLayout& lay, const PageSetup& s, int index, const std::string& printedOn = {});

}  // namespace tf
