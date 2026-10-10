#include "PrintLayout.h"

#include <algorithm>
#include <cmath>

namespace tf {

namespace {

// Helvetica / Helvetica-Bold advance widths (1/1000 em) for ASCII 32..126.
const short kHelv[95] = {278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556,
                         556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
                         667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278, 556,
                         556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};
const short kHelvB[95] = {278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556,
                          556, 556, 333, 333, 584, 584, 584, 611, 975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,
                          667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556, 333, 556, 611, 556, 611, 556, 333, 611,
                          611, 278, 278, 556, 278, 889, 611, 611, 611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584};

int highWidth(unsigned char b, bool bold) {
    switch (b) {
        case 0x80: return 556;
        case 0x85: return 1000;
        case 0x91: case 0x92: return bold ? 278 : 222;
        case 0x93: case 0x94: return bold ? 500 : 333;
        case 0x95: return 350;
        case 0x96: return 556;
        case 0x97: return 1000;
        case 0x99: return 1000;
        case 0x8B: case 0x9B: return 333;
        case 0xA0: return 278;
        case 0xA9: return 737;
        case 0xB7: return 278;
        case 0xD7: return 584;
        default: return 556;
    }
}

// Decodes one UTF-8 code point at s[i], advancing i.
uint32_t nextCp(std::string_view s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    int n;
    if (c < 0x80) { cp = c; n = 1; }
    else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
    else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
    else if ((c >> 3) == 30) { cp = c & 0x07; n = 4; }
    else { ++i; return '?'; }
    for (int k = 1; k < n; ++k) {
        if (i + k >= s.size()) { i = s.size(); return '?'; }
        cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    }
    i += n;
    return cp;
}

unsigned char winAnsi(uint32_t cp) {
    // control characters (tab, CR, LF, backspace, ...) print as a space: on a printer DC they could
    // move the pen and overprint a check; the PDF writer does the same (Pdf.cpp literal)
    if (cp < 0x20 || cp == 0x7F) return ' ';
    if (cp < 0x80) return static_cast<unsigned char>(cp);
    if (cp >= 0xA0 && cp <= 0xFF) return static_cast<unsigned char>(cp);
    switch (cp) {
        case 0x20AC: return 0x80;
        case 0x2026: return 0x85;
        case 0x2018: return 0x91;
        case 0x2019: return 0x92;
        case 0x201C: return 0x93;
        case 0x201D: return 0x94;
        case 0x2022: return 0x95;
        case 0x2013: return 0x96;
        case 0x2014: return 0x97;
        case 0x2122: return 0x99;
        case 0x2039: return 0x8B;
        case 0x203A: return 0x9B;
        case 0x2212: return '-';
        case 0x2009: case 0x202F: case 0x2002: case 0x2003: return ' ';
        default: return '?';
    }
}

struct RowStyle {
    double h;      // row height
    double size;   // font size
    Face face;
    Rgb color;
};

RowStyle styleOf(DocRowKind k) {
    switch (k) {
        case DocRowKind::Section: return {24, 7.5, Face::Bold, ink::accent};
        case DocRowKind::Group: return {16, 8.5, Face::Bold, ink::text};
        case DocRowKind::Split: return {13, 7.5, Face::Regular, ink::muted};
        case DocRowKind::Subtotal: return {17, 8.5, Face::Bold, ink::text};
        case DocRowKind::Total: return {20, 8.5, Face::Bold, ink::text};
        case DocRowKind::Check: return {16, 8, Face::Oblique, ink::muted};
        case DocRowKind::Note: return {14, 8, Face::Oblique, ink::muted};
        default: return {16, 8.5, Face::Regular, ink::text};
    }
}

constexpr double kCellPad = 6;
constexpr double kIndent = 11;
constexpr double kHeadSize = 7.5;

std::string upper(std::string s) {
    for (auto& ch : s)
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
    return s;
}

}  // namespace

std::string toWinAnsi(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) o += static_cast<char>(winAnsi(nextCp(s, i)));
    return o;
}

double textWidth(std::string_view utf8, Face f, double size) {
    bool bold = f == Face::Bold;
    const short* tab = bold ? kHelvB : kHelv;
    double w = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char b = winAnsi(nextCp(utf8, i));
        if (b >= 32 && b <= 126) w += tab[b - 32];
        else if (b >= 0x80) w += highWidth(b, bold);
    }
    return w * size / 1000.0;
}

std::string fitText(const std::string& s, Face f, double size, double width) {
    if (textWidth(s, f, size) <= width) return s;
    const std::string ell = "\xE2\x80\xA6";
    double ew = textWidth(ell, f, size);
    // cut on code point boundaries
    std::vector<size_t> bounds;
    size_t i = 0;
    while (i < s.size()) {
        nextCp(s, i);
        bounds.push_back(i);
    }
    std::string best;
    for (size_t b : bounds) {
        std::string pre = s.substr(0, b);
        if (textWidth(pre, f, size) + ew > width) break;
        best = pre;
    }
    while (!best.empty() && best.back() == ' ') best.pop_back();
    return best.empty() ? std::string() : best + ell;
}

const char* marginsLabel(Margins m) {
    switch (m) {
        case Margins::Narrow: return "Narrow (0.35 in)";
        case Margins::Wide: return "Wide (1 in)";
        default: return "Normal (0.6 in)";
    }
}

std::vector<std::pair<int, int>> paginate(const std::vector<double>& h, double firstBody, double otherBody, const std::vector<bool>& keep) {
    std::vector<std::pair<int, int>> pages;
    const int n = static_cast<int>(h.size());
    if (n == 0) {
        pages.emplace_back(0, 0);
        return pages;
    }
    int i = 0;
    while (i < n) {
        double avail = pages.empty() ? firstBody : otherBody;
        int start = i;
        double used = 0;
        while (i < n && (i == start || used + h[i] <= avail + 1e-9)) {
            used += h[i];
            ++i;
        }
        // a heading never ends a page: move it (and the headings right above it) to the next one
        if (i < n && !keep.empty()) {
            int j = i;
            while (j - 1 > start && keep[static_cast<size_t>(j - 1)]) --j;
            i = j;
        }
        pages.emplace_back(start, i);
    }
    return pages;
}

DocLayout layoutDoc(const TableDoc& d, const PageSetup& s) {
    DocLayout L;
    const double availW = s.pageW() - 2 * s.margin();
    const double availH = s.pageH() - 2 * s.margin();
    for (size_t i = 0; i < d.columns.size(); ++i)
        if (!d.columns[i].csvOnly) L.cols.push_back(static_cast<int>(i));
    for (size_t r = 0; r < d.rows.size(); ++r)
        if (s.splitRows || d.rows[r].kind != DocRowKind::Split) L.rows.push_back(static_cast<int>(r));
    // natural column widths
    std::vector<double> nat(L.cols.size(), 0), minW(L.cols.size(), 0);
    for (size_t k = 0; k < L.cols.size(); ++k) {
        auto& col = d.columns[static_cast<size_t>(L.cols[k])];
        nat[k] = std::max(textWidth(col.title, Face::Bold, kHeadSize), col.minChars * 4.6);
        minW[k] = col.wide ? 56 : nat[k];
    }
    for (int r : L.rows) {
        auto& row = d.rows[static_cast<size_t>(r)];
        RowStyle st = styleOf(row.kind);
        for (size_t k = 0; k < L.cols.size(); ++k) {
            size_t ci = static_cast<size_t>(L.cols[k]);
            if (ci >= row.cells.size()) continue;
            if (row.kind == DocRowKind::Section && k == 0) continue;  // section headings span the row
            double w = textWidth(row.kind == DocRowKind::Section ? upper(row.cells[ci].text) : row.cells[ci].text, st.face, st.size);
            if (k == 0 || (!d.columns[ci].numeric && row.depth > 0 && k == 0)) w += row.depth * kIndent;
            nat[k] = std::max(nat[k], w);
            if (!d.columns[ci].wide) minW[k] = std::max(minW[k], w);
        }
    }
    double total = 0;
    for (size_t k = 0; k < nat.size(); ++k) {
        auto& col = d.columns[static_cast<size_t>(L.cols[k])];
        if (col.wide) nat[k] = std::min(nat[k], 230.0);  // long payees / memos are cut, not given the page
        nat[k] += 2 * kCellPad;
        minW[k] += 2 * kCellPad;
        total += nat[k];
    }
    L.scale = 1;
    if (s.fitWidth && total > availW) L.scale = std::max(0.45, availW / total);
    L.contentW = availW / L.scale;
    L.contentH = availH / L.scale;
    L.colW = nat;
    double sum = total;
    if (sum < L.contentW) {
        // spread the spare width over the wide columns (or the first column)
        std::vector<size_t> wide;
        for (size_t k = 0; k < L.cols.size(); ++k)
            if (d.columns[static_cast<size_t>(L.cols[k])].wide) wide.push_back(k);
        if (wide.empty() && !L.cols.empty()) wide.push_back(0);
        double extra = (L.contentW - sum) / std::max<size_t>(1, wide.size());
        for (size_t k : wide) L.colW[k] += extra;
    } else if (sum > L.contentW) {
        // still too wide: shrink wide columns towards their minimum
        double over = sum - L.contentW;
        double shrinkable = 0;
        for (size_t k = 0; k < L.cols.size(); ++k)
            if (d.columns[static_cast<size_t>(L.cols[k])].wide) shrinkable += std::max(0.0, L.colW[k] - minW[k]);
        if (shrinkable > 0) {
            double f = std::min(1.0, over / shrinkable);
            for (size_t k = 0; k < L.cols.size(); ++k)
                if (d.columns[static_cast<size_t>(L.cols[k])].wide) L.colW[k] -= std::max(0.0, L.colW[k] - minW[k]) * f;
        }
    }
    double x = 0;
    for (double w : L.colW) {
        L.colX.push_back(x);
        x += w;
    }
    // heights
    bool bands = false;
    for (int ci : L.cols)
        if (!d.columns[static_cast<size_t>(ci)].band.empty()) bands = true;
    L.columnHeaderH = bands ? 34 : 22;
    L.firstHeaderH = 14 + 26 + 16 + (d.kpis.empty() ? 0 : 48) + 14;
    L.laterHeaderH = 26;
    L.footerH = 26;
    std::vector<bool> keep;
    for (int r : L.rows) {
        auto k = d.rows[static_cast<size_t>(r)].kind;
        L.rowH.push_back(styleOf(k).h);
        keep.push_back(k == DocRowKind::Section || k == DocRowKind::Group);
    }
    double firstBody = L.contentH - L.firstHeaderH - L.columnHeaderH - L.footerH;
    double otherBody = L.contentH - L.laterHeaderH - (s.repeatHeader ? L.columnHeaderH : 0) - L.footerH;
    // notes after the table: wrapped lines appended as pseudo rows (index -1)
    std::vector<double> heights = L.rowH;
    std::vector<std::string> noteLines;
    for (auto& n : d.notes) {
        std::string line, word;
        auto flushWord = [&] {
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && textWidth(cand, Face::Oblique, 8) > L.contentW - 12) {
                noteLines.push_back(line);
                line = word;
            } else {
                line = cand;
            }
            word.clear();
        };
        for (char ch : n) {
            if (ch == ' ') flushWord();
            else word += ch;
        }
        if (!word.empty()) flushWord();
        if (!line.empty()) noteLines.push_back(line);
    }
    for (size_t i = 0; i < noteLines.size(); ++i) {
        heights.push_back(i == 0 ? 22 : 12);
        keep.push_back(false);
        L.rows.push_back(-1 - static_cast<int>(i));
        L.rowH.push_back(heights.back());
    }
    L.pages = paginate(heights, firstBody, otherBody, keep);
    return L;
}

namespace {

std::vector<std::string> wrappedNotes(const TableDoc& d, double width) {
    std::vector<std::string> out;
    for (auto& n : d.notes) {
        std::string line, word;
        auto flushWord = [&] {
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && textWidth(cand, Face::Oblique, 8) > width) {
                out.push_back(line);
                line = word;
            } else {
                line = cand;
            }
            word.clear();
        };
        for (char ch : n) {
            if (ch == ' ') flushWord();
            else word += ch;
        }
        if (!word.empty()) flushWord();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

void drawColumnHeader(Canvas& c, const TableDoc& d, const DocLayout& L, double y) {
    bool bands = L.columnHeaderH > 22;
    double top = y;
    if (bands) {
        for (size_t k = 0; k < L.cols.size();) {
            const std::string& band = d.columns[static_cast<size_t>(L.cols[k])].band;
            size_t j = k + 1;
            while (j < L.cols.size() && d.columns[static_cast<size_t>(L.cols[j])].band == band) ++j;
            if (!band.empty()) {
                double x0 = L.colX[k] + kCellPad, x1 = L.colX[j - 1] + L.colW[j - 1] - kCellPad;
                std::string t = fitText(band, Face::Bold, 8, x1 - x0);
                c.textCenter((x0 + x1) / 2, top + 10, t, Face::Bold, 8, ink::text);
                c.line(x0, top + 14, x1, top + 14, 0.6, ink::borderStrong);
            }
            k = j;
        }
        top += 12;
    }
    double base = top + 14;
    for (size_t k = 0; k < L.cols.size(); ++k) {
        auto& col = d.columns[static_cast<size_t>(L.cols[k])];
        double inner = L.colW[k] - 2 * kCellPad;
        std::string t = fitText(col.title, Face::Bold, kHeadSize, inner);
        if (col.align == DocAlign::Right) c.textRight(L.colX[k] + L.colW[k] - kCellPad, base, t, Face::Bold, kHeadSize, ink::muted);
        else if (col.align == DocAlign::Center) c.textCenter(L.colX[k] + L.colW[k] / 2, base, t, Face::Bold, kHeadSize, ink::muted);
        else c.text(L.colX[k] + kCellPad, base, t, Face::Bold, kHeadSize, ink::muted);
    }
    c.line(0, y + L.columnHeaderH - 2, L.contentW, y + L.columnHeaderH - 2, 0.9, ink::borderStrong);
}

}  // namespace

void drawDocPage(Canvas& pageCanvas, const TableDoc& d, const DocLayout& L, const PageSetup& s, int index, const std::string& printedOn) {
    if (index < 0 || index >= L.pageCount()) return;
    TransformCanvas c(pageCanvas, L.scale, s.margin(), s.margin());
    double y = 0;
    const double W = L.contentW;
    if (index == 0) {
        std::string book = upper(d.book);
        c.text(0, 9, book, Face::Bold, 7.5, ink::accent);
        if (!printedOn.empty()) c.textRight(W, 9, printedOn, Face::Regular, 7.5, ink::faint);
        c.text(0, 34, fitText(d.title, Face::Bold, 19, W), Face::Bold, 19, ink::text);
        std::string sub = d.period;
        if (!d.subtitle.empty()) sub += (sub.empty() ? "" : "  \xC2\xB7  ") + d.subtitle;
        c.text(0, 50, fitText(sub, Face::Regular, 9, W), Face::Regular, 9, ink::muted);
        y = 14 + 26 + 16;
        if (!d.kpis.empty()) {
            double boxW = W / static_cast<double>(d.kpis.size());
            c.fillRect(0, y + 2, W, 40, ink::band);
            c.strokeRect(0, y + 2, W, 40, 0.6, ink::border);
            for (size_t i = 0; i < d.kpis.size(); ++i) {
                auto& k = d.kpis[i];
                double x0 = boxW * static_cast<double>(i) + 12;
                if (i > 0) c.line(boxW * static_cast<double>(i), y + 9, boxW * static_cast<double>(i), y + 35, 0.6, ink::border);
                c.text(x0, y + 15, fitText(k.label, Face::Regular, 7.5, boxW - 18), Face::Regular, 7.5, ink::muted);
                Rgb vc = k.tone > 0 ? ink::good : k.tone < 0 ? ink::bad : ink::text;
                c.text(x0, y + 32, fitText(k.value, Face::Bold, 13, boxW - 18), Face::Bold, 13, vc);
                if (!k.sub.empty()) {
                    double vw = textWidth(k.value, Face::Bold, 13);
                    c.text(x0 + vw + 6, y + 32, fitText(k.sub, Face::Regular, 7, boxW - 24 - vw), Face::Regular, 7, ink::muted);
                }
            }
            y += 48;
        }
        y += 14;
    } else {
        std::string head = d.title;
        if (!d.period.empty()) head += "  \xC2\xB7  " + d.period;
        c.text(0, 10, fitText(head, Face::Bold, 8.5, W * 0.7), Face::Bold, 8.5, ink::text);
        c.textRight(W, 10, fitText(d.book, Face::Regular, 8, W * 0.28), Face::Regular, 8, ink::muted);
        c.line(0, 17, W, 17, 0.6, ink::border);
        y = L.laterHeaderH;
    }
    auto [from, to] = L.pages[static_cast<size_t>(index)];
    bool hasTableRows = false;
    for (int i = from; i < to; ++i)
        if (L.rows[static_cast<size_t>(i)] >= 0) hasTableRows = true;
    if (index == 0 || (s.repeatHeader && hasTableRows)) {
        drawColumnHeader(c, d, L, y);
        y += L.columnHeaderH;
    }
    auto notes = wrappedNotes(d, W - 12);
    for (int i = from; i < to; ++i) {
        int ri = L.rows[static_cast<size_t>(i)];
        double h = L.rowH[static_cast<size_t>(i)];
        if (ri < 0) {
            size_t ni = static_cast<size_t>(-1 - ri);
            if (ni < notes.size()) c.text(0, y + h - 3, notes[ni], Face::Oblique, 8, ink::muted);
            y += h;
            continue;
        }
        auto& row = d.rows[static_cast<size_t>(ri)];
        RowStyle st = styleOf(row.kind);
        double base = y + h - (row.kind == DocRowKind::Total ? 6 : row.kind == DocRowKind::Section ? 5 : 4.5);
        if (row.kind == DocRowKind::Total) {
            c.fillRect(0, y + 1, W, h - 1, ink::band);
            c.line(0, y + 1, W, y + 1, 1.1, ink::text);
        } else if (row.kind == DocRowKind::Subtotal) {
            c.line(L.colX.size() > 1 ? L.colX[1] : 0, y + 1, W, y + 1, 0.6, ink::borderStrong);
        }
        for (size_t k = 0; k < L.cols.size(); ++k) {
            size_t ci = static_cast<size_t>(L.cols[k]);
            if (ci >= row.cells.size()) continue;
            const auto& cell = row.cells[ci];
            if (cell.text.empty()) continue;
            auto& col = d.columns[ci];
            double x0 = L.colX[k] + kCellPad;
            double inner = L.colW[k] - 2 * kCellPad;
            if (k == 0 && row.depth > 0) {
                x0 += row.depth * kIndent;
                inner -= row.depth * kIndent;
            }
            if (row.kind == DocRowKind::Section && k == 0) {
                c.text(x0, base, fitText(upper(cell.text), st.face, st.size, W - 2 * kCellPad), st.face, st.size, st.color);
                continue;
            }
            Rgb color = st.color;
            if (cell.tone > 0) color = ink::good;
            if (cell.tone < 0) color = ink::bad;
            std::string t = fitText(cell.text, st.face, st.size, inner);
            if (col.align == DocAlign::Right) c.textRight(L.colX[k] + L.colW[k] - kCellPad, base, t, st.face, st.size, color);
            else if (col.align == DocAlign::Center) c.textCenter(L.colX[k] + L.colW[k] / 2, base, t, st.face, st.size, color);
            else c.text(x0, base, t, st.face, st.size, color);
        }
        if (row.kind == DocRowKind::Detail || row.kind == DocRowKind::Group) {
            bool nextIsSplit = i + 1 < to && L.rows[static_cast<size_t>(i + 1)] >= 0 &&
                               d.rows[static_cast<size_t>(L.rows[static_cast<size_t>(i + 1)])].kind == DocRowKind::Split;
            if (!nextIsSplit) c.line(0, y + h, W, y + h, 0.4, Rgb{0xEE, 0xF0, 0xF3});
        }
        y += h;
    }
    // footer
    double fy = L.contentH - L.footerH + 10;
    c.line(0, fy, W, fy, 0.6, ink::border);
    std::string left = d.book + "  \xC2\xB7  " + d.title;
    if (!d.period.empty()) left += "  \xC2\xB7  " + d.period;
    c.text(0, fy + 13, fitText(left, Face::Regular, 7.5, W * 0.7), Face::Regular, 7.5, ink::faint);
    if (s.pageNumbers)
        c.textRight(W, fy + 13, "Page " + std::to_string(index + 1) + " of " + std::to_string(L.pageCount()), Face::Regular, 7.5, ink::muted);
}

}  // namespace tf
