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

// Text strings in the info dictionary: UTF-16BE with a byte order mark, so any title reads right
// (PDFDocEncoding differs from WinAnsi at 0x80-0x9F: an en dash would turn into another sign).
std::string infoString(const std::string& utf8) {
    static const char* hex = "0123456789ABCDEF";
    std::string o = "<FEFF";
    auto unit = [&](unsigned u) {
        for (int sh = 12; sh >= 0; sh -= 4) o += hex[(u >> sh) & 0xF];
    };
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char b = static_cast<unsigned char>(utf8[i]);
        unsigned cp = b;
        int extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
        if (extra) cp = b & (0x3F >> extra);
        ++i;
        for (int k = 0; k < extra && i < utf8.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(utf8[i]) & 0x3F);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            unit(0xD800 + (cp >> 10));
            unit(0xDC00 + (cp & 0x3FF));
        } else {
            unit(cp);
        }
    }
    return o + ">";
}

// What each WinAnsi byte the fonts are drawn with means in Unicode, so text extraction, search
// and copy give back the real characters (an en dash, curly quotes, the euro sign), not U+FFFD.
std::string winAnsiToUnicodeCMap() {
    static const unsigned short k80[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                           0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                           0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
    char buf[64];
    std::string chars;
    int n = 0;
    for (int b = 0x80; b < 0xA0; ++b) {
        if (!k80[b - 0x80]) continue;
        std::snprintf(buf, sizeof buf, "<%02X> <%04X>\n", b, k80[b - 0x80]);
        chars += buf;
        ++n;
    }
    return "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
           "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
           "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
           "1 begincodespacerange\n<00> <FF>\nendcodespacerange\n"
           "2 beginbfrange\n<20> <7E> <0020>\n<A0> <FF> <00A0>\nendbfrange\n" +
           std::to_string(n) + " beginbfchar\n" + chars + "endbfchar\n"
           "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
}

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
    // objects: 1 catalog, 2 pages, 3..5 fonts, 6 info, then per page: page object + content
    // stream, then the fonts' ToUnicode map
    std::vector<std::string> objs;
    const int nPages = static_cast<int>(pages_.size());
    const int firstPageObj = 7;
    const std::string toUnicode = " /ToUnicode " + std::to_string(firstPageObj + 2 * nPages) + " 0 R";
    std::string kids;
    for (int i = 0; i < nPages; ++i) kids += std::to_string(firstPageObj + 2 * i) + " 0 R ";
    objs.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objs.push_back("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(nPages) + " >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding" + toUnicode + " >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding" + toUnicode + " >>");
    objs.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Oblique /Encoding /WinAnsiEncoding" + toUnicode + " >>");
    objs.push_back("<< /Title " + infoString(title_) + " /Author " + infoString(author_) + " /Producer (Track Finance) /Creator (Track Finance) >>");
    for (int i = 0; i < nPages; ++i) {
        const auto& p = pages_[static_cast<size_t>(i)];
        objs.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num(p.w) + " " + num(p.h) +
                       "] /Resources << /Font << /F1 3 0 R /F2 4 0 R /F3 5 0 R >> >> /Contents " + std::to_string(firstPageObj + 2 * i + 1) + " 0 R >>");
        objs.push_back("<< /Length " + std::to_string(p.content.size()) + " >>\nstream\n" + p.content + "endstream");
    }
    const std::string cmap = winAnsiToUnicodeCMap();
    objs.push_back("<< /Length " + std::to_string(cmap.size()) + " >>\nstream\n" + cmap + "endstream");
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
