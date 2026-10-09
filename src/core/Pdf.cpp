#include "Pdf.h"

#include <cstdio>

namespace tf {

namespace {

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    return s;
}

std::string color(Rgb c, bool stroke) {
    return num(c.r / 255.0) + " " + num(c.g / 255.0) + " " + num(c.b / 255.0) + (stroke ? " RG\n" : " rg\n");
}

// A PDF literal string (WinAnsi bytes).
std::string literal(const std::string& winAnsi) {
    std::string o = "(";
    for (char ch : winAnsi) {
        unsigned char b = static_cast<unsigned char>(ch);
        if (ch == '(' || ch == ')' || ch == '\\') {
            o += '\\';
            o += ch;
        } else if (b < 32) {
            o += ' ';
        } else {
            o += ch;
        }
    }
    o += ')';
    return o;
}

// Text strings in the info dictionary: PDFDocEncoding is close enough to WinAnsi for our titles.
std::string infoString(const std::string& utf8) { return literal(toWinAnsi(utf8)); }

}  // namespace

PdfDocument::PdfDocument(std::string title, std::string author) : title_(std::move(title)), author_(std::move(author)) {}

void PdfDocument::beginPage(double w, double h) { pages_.push_back(Page{w, h, {}}); }

PdfDocument::Page& PdfDocument::cur() {
    if (pages_.empty()) beginPage(612, 792);
    return pages_.back();
}

void PdfDocument::text(double x, double y, const std::string& utf8, Face f, double size, Rgb c) {
    auto& p = cur();
    const char* font = f == Face::Bold ? "/F2" : f == Face::Oblique ? "/F3" : "/F1";
    p.content += "BT\n" + color(c, false) + font + std::string(" ") + num(size) + " Tf\n" + num(x) + " " + num(p.h - y) + " Td\n" +
                 literal(toWinAnsi(utf8)) + " Tj\nET\n";
}

void PdfDocument::line(double x1, double y1, double x2, double y2, double width, Rgb c) {
    auto& p = cur();
    p.content += color(c, true) + num(width) + " w\n" + num(x1) + " " + num(p.h - y1) + " m " + num(x2) + " " + num(p.h - y2) + " l S\n";
}

void PdfDocument::fillRect(double x, double y, double w, double h, Rgb c) {
    auto& p = cur();
    p.content += color(c, false) + num(x) + " " + num(p.h - y - h) + " " + num(w) + " " + num(h) + " re f\n";
}

void PdfDocument::strokeRect(double x, double y, double w, double h, double width, Rgb c) {
    auto& p = cur();
    p.content += color(c, true) + num(width) + " w\n" + num(x) + " " + num(p.h - y - h) + " " + num(w) + " " + num(h) + " re S\n";
}

std::string PdfDocument::bytes() const {
    // objects: 1 catalog, 2 pages, 3..5 fonts, 6 info, then per page: page object + content stream
    std::vector<std::string> objs;
    const int nPages = static_cast<int>(pages_.size());
    const int firstPageObj = 7;
    std::string kids;
    for (int i = 0; i < nPages; ++i) kids += std::to_string(firstPageObj + 2 * i) + " 0 R ";
    objs.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objs.push_back("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(nPages) + " >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Oblique /Encoding /WinAnsiEncoding >>");
    objs.push_back("<< /Title " + infoString(title_) + " /Author " + infoString(author_) + " /Producer (Track Finance) /Creator (Track Finance) >>");
    for (int i = 0; i < nPages; ++i) {
        const auto& p = pages_[static_cast<size_t>(i)];
        objs.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num(p.w) + " " + num(p.h) +
                       "] /Resources << /Font << /F1 3 0 R /F2 4 0 R /F3 5 0 R >> >> /Contents " + std::to_string(firstPageObj + 2 * i + 1) + " 0 R >>");
        objs.push_back("<< /Length " + std::to_string(p.content.size()) + " >>\nstream\n" + p.content + "endstream");
    }
    std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> offsets;
    for (size_t i = 0; i < objs.size(); ++i) {
        offsets.push_back(out.size());
        out += std::to_string(i + 1) + " 0 obj\n" + objs[i] + "\nendobj\n";
    }
    size_t xref = out.size();
    out += "xref\n0 " + std::to_string(objs.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t off : offsets) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%010zu 00000 n \n", off);
        out += buf;
    }
    out += "trailer\n<< /Size " + std::to_string(objs.size() + 1) + " /Root 1 0 R /Info 6 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return out;
}

std::string tableDocPdf(const TableDoc& d, const PageSetup& s, const std::string& printedOn) {
    PdfDocument pdf(d.title + (d.period.empty() ? "" : " - " + d.period), d.book);
    auto lay = layoutDoc(d, s);
    for (int i = 0; i < lay.pageCount(); ++i) {
        pdf.beginPage(s.pageW(), s.pageH());
        drawDocPage(pdf, d, lay, s, i, printedOn);
    }
    return pdf.bytes();
}

}  // namespace tf
