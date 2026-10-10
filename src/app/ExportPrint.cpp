#include "ExportPrint.h"
#include "SafeWrite.h"

#include <wx/msw/wrapwin.h>
#include <winspool.h>

#include <wx/checkbox.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/dcbuffer.h>
#include <wx/dcmemory.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/paper.h>
#include <wx/print.h>
#include <wx/printdlg.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#include <wx/strconv.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "Checks.h"
#include "Forms.h"
#include "Pdf.h"
#include "QifExport.h"
#include "Prefs.h"
#include "Theme.h"
#include "Widgets.h"

#pragma comment(lib, "winspool.lib")

using theme::colors;
using theme::Font;

namespace {

wxColour col(tf::Rgb c) { return wxColour(c.r, c.g, c.b); }

wxString winAnsiText(const std::string& utf8) {
    std::string w = tf::toWinAnsi(utf8);
    return wxString(w.data(), wxCSConv(wxFONTENCODING_CP1252), w.size());
}

tf::Date todayOf(const AppContext& ctx) { return ctx.screenshotMode && ctx.today.valid() ? ctx.today : tf::Date::today(); }

// ---------------------------------------------------------------- canvas on a wxDC

// Draws page coordinates (points) onto a wxDC: x_px = ox + x * scale. Text in Arial (the metric
// twin of the PDF's Helvetica) at an exact pixel size, so the printer, the preview and the PDF
// put every word in the same place.
class DcCanvas : public tf::Canvas {
public:
    DcCanvas(wxDC& dc, double scale, double ox = 0, double oy = 0) : dc_(dc), s_(scale), ox_(ox), oy_(oy) {}

    void text(double x, double y, const std::string& t, tf::Face f, double size, tf::Rgb c) override {
        wxString s = winAnsiText(t);
        if (s.empty()) return;
        int asc = use(f, size, c);
        dc_.DrawText(s, X(x), Y(y) - asc);
    }
    void textRight(double right, double y, const std::string& t, tf::Face f, double size, tf::Rgb c) override {
        wxString s = winAnsiText(t);
        if (s.empty()) return;
        int asc = use(f, size, c);
        wxCoord w = 0, h = 0;
        dc_.GetTextExtent(s, &w, &h);
        dc_.DrawText(s, X(right) - w, Y(y) - asc);
    }
    void textCenter(double cx, double y, const std::string& t, tf::Face f, double size, tf::Rgb c) override {
        wxString s = winAnsiText(t);
        if (s.empty()) return;
        int asc = use(f, size, c);
        wxCoord w = 0, h = 0;
        dc_.GetTextExtent(s, &w, &h);
        dc_.DrawText(s, X(cx) - w / 2, Y(y) - asc);
    }
    void line(double x1, double y1, double x2, double y2, double width, tf::Rgb c) override {
        int w = std::max(1, static_cast<int>(std::lround(width * s_)));
        wxPen pen(col(c), w);
        pen.SetCap(wxCAP_BUTT);
        dc_.SetPen(pen);
        if (std::abs(y1 - y2) < 1e-6 && w > 1) {
            // horizontal rule: a filled band is exact on every device
            dc_.SetPen(*wxTRANSPARENT_PEN);
            dc_.SetBrush(wxBrush(col(c)));
            int ya = Y(y1) - w / 2;
            dc_.DrawRectangle(std::min(X(x1), X(x2)), ya, std::abs(X(x2) - X(x1)), w);
            return;
        }
        dc_.DrawLine(X(x1), Y(y1), X(x2), Y(y2));
    }
    void fillRect(double x, double y, double w, double h, tf::Rgb c) override {
        dc_.SetPen(*wxTRANSPARENT_PEN);
        dc_.SetBrush(wxBrush(col(c)));
        int x0 = X(x), y0 = Y(y), x1 = X(x + w), y1 = Y(y + h);
        dc_.DrawRectangle(x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0));
    }

private:
    int X(double x) const { return static_cast<int>(std::lround(ox_ + x * s_)); }
    int Y(double y) const { return static_cast<int>(std::lround(oy_ + y * s_)); }
    // selects the font; returns its ascent in pixels
    int use(tf::Face f, double size, tf::Rgb c) {
        int px = std::max(1, static_cast<int>(std::lround(size * s_)));
        auto key = std::make_pair(static_cast<int>(f), px);
        auto it = fonts_.find(key);
        if (it == fonts_.end()) {
            wxFont font(wxFontInfo().FaceName("Arial").Bold(f == tf::Face::Bold).Italic(f == tf::Face::Oblique));
            font.SetPixelSize(wxSize(0, px));
            dc_.SetFont(font);
            wxCoord w = 0, h = 0, d = 0;
            dc_.GetTextExtent("Hg", &w, &h, &d);
            it = fonts_.emplace(key, std::make_pair(font, static_cast<int>(h - d))).first;
        }
        dc_.SetFont(it->second.first);
        dc_.SetTextForeground(col(c));
        dc_.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);
        return it->second.second;
    }
    wxDC& dc_;
    double s_, ox_, oy_;
    std::map<std::pair<int, int>, std::pair<wxFont, int>> fonts_;
};

// ---------------------------------------------------------------- printers and print data

wxPrintData& printData() {
    static wxPrintData d = [] {
        wxPrintData p;
        p.SetPaperId(wxPAPER_LETTER);
        return p;
    }();
    return d;
}

std::vector<wxString> installedPrinters(wxString* defaultName) {
    std::vector<wxString> out;
    DWORD needed = 0, count = 0;
    ::EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 4, nullptr, 0, &needed, &count);
    if (needed > 0) {
        std::vector<BYTE> buf(needed);
        if (::EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 4, buf.data(), needed, &needed, &count)) {
            auto* pi = reinterpret_cast<PRINTER_INFO_4W*>(buf.data());
            for (DWORD i = 0; i < count; ++i) out.emplace_back(pi[i].pPrinterName);
        }
    }
    std::sort(out.begin(), out.end(), [](const wxString& a, const wxString& b) { return a.CmpNoCase(b) < 0; });
    if (defaultName) {
        DWORD n = 0;
        ::GetDefaultPrinterW(nullptr, &n);
        if (n > 0) {
            std::wstring d(n, L'\0');
            if (::GetDefaultPrinterW(d.data(), &n)) *defaultName = wxString(d.c_str());
        }
    }
    return out;
}

// The printer to preselect: the last one used this session, else Windows' default. Screenshots
// prefer "Microsoft Print to PDF" so they do not depend on the machine's default printer.
int preferredPrinter(const std::vector<wxString>& list, bool shot) {
    wxString def;
    installedPrinters(&def);
    wxString want = printData().GetPrinterName();
    if (shot) want = "Microsoft Print to PDF";
    if (want.empty()) want = def;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].CmpNoCase(want) == 0) return static_cast<int>(i);
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].CmpNoCase(def) == 0) return static_cast<int>(i);
    return list.empty() ? -1 : 0;
}

// Sends a printout to `printer` through the wx print framework. prompt: show the system dialog.
// Returns true when printed; `cancelled` says the user backed out.
bool runPrint(wxWindow* parent, wxPrintout& po, const wxString& printer, bool landscape, bool prompt, bool* cancelled) {
    wxPrintDialogData pdd(printData());
    if (!printer.empty()) pdd.GetPrintData().SetPrinterName(printer);
    pdd.GetPrintData().SetOrientation(landscape ? wxLANDSCAPE : wxPORTRAIT);
    wxPrinter pr(&pdd);
    bool ok = pr.Print(parent, &po, prompt);
    if (cancelled) *cancelled = !ok && wxPrinter::GetLastError() == wxPRINTER_CANCELLED;
    if (ok) printData() = pr.GetPrintDialogData().GetPrintData();
    return ok;
}

// Paper size of the session's print data, in points (portrait).
std::pair<double, double> paperPoints() {
    wxPaperSize id = printData().GetPaperId();
    if (id == wxPAPER_NONE) id = wxPAPER_LETTER;
    if (auto* t = wxThePrintPaperDatabase ? wxThePrintPaperDatabase->FindPaperType(id) : nullptr) {
        wxSize mm = t->GetSize();  // tenths of a millimetre
        return {mm.x / 254.0 * 72.0, mm.y / 254.0 * 72.0};
    }
    return {612, 792};
}

wxString paperName() {
    wxPaperSize id = printData().GetPaperId();
    if (id == wxPAPER_NONE || id == wxPAPER_LETTER) return "US Letter";
    if (auto* t = wxThePrintPaperDatabase ? wxThePrintPaperDatabase->FindPaperType(id) : nullptr) return t->GetName();
    return "US Letter";
}

class DocPrintout : public wxPrintout {
public:
    DocPrintout(const tf::TableDoc& d, const tf::PageSetup& s, std::string printedOn)
        : wxPrintout(theme::u8(d.title)), d_(d), s_(s), printedOn_(std::move(printedOn)) {
        lay_ = tf::layoutDoc(d_, s_);
    }
    bool HasPage(int p) override { return p >= 1 && p <= lay_.pageCount(); }
    void GetPageInfo(int* minP, int* maxP, int* from, int* to) override {
        *minP = 1;
        *maxP = lay_.pageCount();
        *from = 1;
        *to = lay_.pageCount();
    }
    bool OnPrintPage(int p) override {
        wxDC* dc = GetDC();
        if (!dc) return false;
        wxRect paper = GetPaperRectPixels();
        double sc = paper.width / s_.pageW();
        DcCanvas c(*dc, sc, paper.x, paper.y);
        tf::drawDocPage(c, d_, lay_, s_, p - 1, printedOn_);
        return true;
    }
    int Pages() const { return lay_.pageCount(); }

private:
    tf::TableDoc d_;
    tf::PageSetup s_;
    tf::DocLayout lay_;
    std::string printedOn_;
};

class CheckPrintout : public wxPrintout {
public:
    CheckPrintout(std::vector<tf::CheckItem> items, int firstNumber, tf::CheckSettings s, tf::CheckDraw how, bool alignment)
        : wxPrintout(alignment ? "Check alignment" : "Checks"), items_(std::move(items)), first_(firstNumber), s_(s), how_(std::move(how)),
          alignment_(alignment) {
        how_.stock = false;
        pages_ = tf::checkPages(static_cast<int>(items_.size()), s_);
    }
    int Count() const { return alignment_ ? 1 : static_cast<int>(pages_.size()); }
    bool HasPage(int p) override { return p >= 1 && p <= Count(); }
    void GetPageInfo(int* minP, int* maxP, int* from, int* to) override {
        *minP = 1;
        *maxP = Count();
        *from = 1;
        *to = Count();
    }
    bool OnPrintPage(int p) override {
        wxDC* dc = GetDC();
        if (!dc) return false;
        wxRect paper = GetPaperRectPixels();
        DcCanvas c(*dc, paper.width / tf::kCheckPageW, paper.x, paper.y);
        if (alignment_) {
            tf::drawAlignmentPage(c, s_, how_);
            return true;
        }
        std::vector<const tf::CheckItem*> its;
        std::vector<std::string> nums;
        for (int i : pages_[static_cast<size_t>(p - 1)]) {
            its.push_back(&items_[static_cast<size_t>(i)]);
            nums.push_back(std::to_string(first_ + i));
        }
        tf::drawCheckPage(c, its, nums, p - 1, s_, how_);
        return true;
    }

private:
    std::vector<tf::CheckItem> items_;
    int first_;
    tf::CheckSettings s_;
    tf::CheckDraw how_;
    bool alignment_;
    std::vector<std::vector<int>> pages_;
};

// ---------------------------------------------------------------- page preview

// Pages drawn by a callback at the zoom shown, with a soft shadow on a grey desk. Keyboard:
// Page Up / Page Down (or Left / Right) change page, + / - zoom, 0 fits, arrows scroll.
class PagePreview : public wxWindow {
public:
    PagePreview(wxWindow* parent, const wxString& accName, wxSize size)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, size, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), name_(accName) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(size);
        Bind(wxEVT_PAINT, &PagePreview::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { cache_.clear(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { SetFocus(); e.Skip(); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            if (e.ControlDown()) {
                Zoom(e.GetWheelRotation() > 0 ? 1.25 : 0.8);
                return;
            }
            int d = -e.GetWheelRotation() / 2;
            if (e.ShiftDown() || e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL) ScrollBy(d, 0);
            else if (!ScrollBy(0, d)) {
                // at the end of a page, the wheel turns it
                if (d > 0 && page_ + 1 < count_) { SetPage(page_ + 1); scrollY_ = 0; }
                else if (d < 0 && page_ > 0) { SetPage(page_ - 1); scrollY_ = 1 << 20; ClampScroll(); Refresh(); }
            }
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if (k == WXK_PAGEDOWN || k == WXK_RIGHT) { SetPage(page_ + 1); return; }
            if (k == WXK_PAGEUP || k == WXK_LEFT) { SetPage(page_ - 1); return; }
            if (k == WXK_HOME && e.ControlDown()) { SetPage(0); return; }
            if (k == WXK_END && e.ControlDown()) { SetPage(count_ - 1); return; }
            if (k == '+' || k == '=' || k == WXK_NUMPAD_ADD) { Zoom(1.25); return; }
            if (k == '-' || k == WXK_NUMPAD_SUBTRACT) { Zoom(0.8); return; }
            if (k == '0' || k == WXK_NUMPAD0) { if (fitWidth_) FitPage(); else FitWidth(); return; }
            if (k == WXK_DOWN) { ScrollBy(0, 40); return; }
            if (k == WXK_UP) { ScrollBy(0, -40); return; }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return name_; };
        acc->role = [](int) { return wxROLE_SYSTEM_GRAPHIC; };
        acc->value = [this](int) { return wxString::Format("Page %d of %d, %s", page_ + 1, count_, ZoomLabel()); };
        acc->description = [](int) { return wxString("Page Up / Page Down change page; + and - zoom; 0 fits the page"); };
        SetAccessible(acc);
    }
    std::function<void(tf::Canvas&, int)> drawPage;
    std::function<void()> onChange;  // page or zoom changed
    void SetPages(int count, double wPt, double hPt) {
        count_ = std::max(1, count);
        wPt_ = wPt;
        hPt_ = hPt;
        if (page_ >= count_) page_ = count_ - 1;
        cache_.clear();
        ClampScroll();
        Refresh();
        if (onChange) onChange();
    }
    void Invalidate() {
        cache_.clear();
        Refresh();
    }
    void SetPage(int p) {
        p = std::clamp(p, 0, count_ - 1);
        if (p == page_) return;
        page_ = p;
        scrollY_ = 0;
        Refresh();
        if (onChange) onChange();
    }
    int Page() const { return page_; }
    int Count() const { return count_; }
    void Zoom(double f) {
        zoom_ = std::clamp(zoom_ * f, 0.5, 4.0);
        if (std::abs(zoom_ - 1.0) < 0.03) zoom_ = 1.0;
        cache_.clear();
        ClampScroll();
        Refresh();
        if (onChange) onChange();
    }
    void FitPage() {
        zoom_ = 1.0;
        fitWidth_ = false;
        scrollX_ = scrollY_ = 0;
        cache_.clear();
        Refresh();
        if (onChange) onChange();
    }
    void FitWidth() {
        zoom_ = 1.0;
        fitWidth_ = true;
        scrollX_ = scrollY_ = 0;
        cache_.clear();
        Refresh();
        if (onChange) onChange();
    }
    bool FitsWidth() const { return fitWidth_ && std::abs(zoom_ - 1.0) < 0.01; }
    wxString ZoomLabel() const {
        if (std::abs(zoom_ - 1.0) < 0.01) return fitWidth_ ? "Page width" : "Whole page";
        return wxString::Format("%d%%", static_cast<int>(std::lround(Scale() / (96.0 / 72.0) * 100)));
    }
    bool showPageLabel = false;

private:
    double FitScale() const {
        wxSize sz = GetClientSize();
        if (wPt_ <= 0 || hPt_ <= 0) return 1;
        if (fitWidth_) return std::max(0.05, (sz.x - 40.0) / wPt_);
        return std::max(0.05, std::min((sz.x - 40.0) / wPt_, (sz.y - 40.0) / hPt_));
    }
    double Scale() const { return FitScale() * zoom_; }
    wxSize PagePx() const { return wxSize(static_cast<int>(std::lround(wPt_ * Scale())), static_cast<int>(std::lround(hPt_ * Scale()))); }
    void ClampScroll() {
        wxSize sz = GetClientSize(), p = PagePx();
        scrollX_ = std::clamp(scrollX_, 0, std::max(0, p.x + 40 - sz.x));
        scrollY_ = std::clamp(scrollY_, 0, std::max(0, p.y + 40 - sz.y));
    }
    bool ScrollBy(int dx, int dy) {
        int ox = scrollX_, oy = scrollY_;
        scrollX_ += dx;
        scrollY_ += dy;
        ClampScroll();
        if (ox == scrollX_ && oy == scrollY_) return false;
        Refresh();
        return true;
    }
    const wxBitmap& PageBitmap() {
        wxSize p = PagePx();
        auto key = std::make_pair(page_, p.x);
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;
        // drawn at twice the size and scaled down: smooth text, and whole-pixel font sizes stay
        // within a percent of the page's own proportions
        const int ss = 2;
        wxBitmap big(std::max(1, p.x * ss), std::max(1, p.y * ss));
        {
            wxMemoryDC mdc(big);
            mdc.SetBackground(*wxWHITE_BRUSH);
            mdc.Clear();
            DcCanvas c(mdc, Scale() * ss);
            if (drawPage) drawPage(c, page_);
        }
        wxImage img = big.ConvertToImage();
        img.Rescale(std::max(1, p.x), std::max(1, p.y), wxIMAGE_QUALITY_BOX_AVERAGE);
        if (cache_.size() > 6) cache_.clear();
        return cache_.emplace(key, wxBitmap(img)).first->second;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        wxColour desk(0xE6, 0xE8, 0xEE);
        dc.SetBackground(wxBrush(desk));
        dc.Clear();
        wxSize sz = GetClientSize(), p = PagePx();
        int x = p.x + 40 <= sz.x ? (sz.x - p.x) / 2 : 20 - scrollX_;
        int y = p.y + 40 <= sz.y ? (sz.y - p.y) / 2 : 20 - scrollY_;
        // soft shadow
        for (int i = 6; i >= 1; --i) {
            wxColour sh = theme::blend(desk, wxColour(0x30, 0x36, 0x48), 0.05 * (7 - i) / 2.0);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(sh));
            dc.DrawRectangle(x - i + 1, y - i + 3, p.x + 2 * i - 2, p.y + 2 * i - 2);
        }
        dc.DrawBitmap(PageBitmap(), x, y);
        dc.SetPen(wxPen(wxColour(0xC9, 0xCE, 0xD8)));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(x - 1, y - 1, p.x + 2, p.y + 2);
        if (HasFocus() && theme::focusRings()) {
            dc.SetPen(wxPen(c.accent, 2));
            dc.DrawRectangle(1, 1, sz.x - 2, sz.y - 2);
        }
    }
    wxString name_;
    int count_ = 1, page_ = 0;
    double wPt_ = 612, hPt_ = 792, zoom_ = 1.0;
    bool fitWidth_ = false;
    int scrollX_ = 0, scrollY_ = 0;
    std::map<std::pair<int, int>, wxBitmap> cache_;
};

// ---------------------------------------------------------------- text preview (CSV, QIF)

class TextPreview : public wxWindow {
public:
    TextPreview(wxWindow* parent, wxSize size) : wxWindow(parent, wxID_ANY, wxDefaultPosition, size, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(size);
        Bind(wxEVT_PAINT, &TextPreview::OnPaint, this);
        auto* acc = new SimpleAccessible(this);
        acc->name = [](int) { return wxString("File preview"); };
        acc->role = [](int) { return wxROLE_SYSTEM_TEXT; };
        acc->value = [this](int) {
            wxString s;
            for (size_t i = 0; i < lines_.size() && i < 6; ++i) s += lines_[i] + "\n";
            return s;
        };
        SetAccessible(acc);
    }
    bool AcceptsFocus() const override { return false; }
    // grid: show CSV as a small spreadsheet (parsed cells, figures right-aligned)
    void SetText(const std::string& text, int maxLines, bool header, bool grid = false) {
        lines_.clear();
        cells_.clear();
        grid_ = grid;
        header_ = header;
        size_t i = 0;
        if (text.rfind("\xEF\xBB\xBF", 0) == 0) i = 3;
        total_ = 0;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::string ln = text.substr(i, e - i);
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (static_cast<int>(lines_.size()) < maxLines) lines_.push_back(theme::u8(ln));
            ++total_;
            i = e + 1;
        }
        if (grid_) {
            // re-read as CSV records (quoted fields may hold commas)
            size_t k = text.rfind("\xEF\xBB\xBF", 0) == 0 ? 3 : 0;
            std::vector<wxString> rec;
            std::string cur;
            bool q = false;
            while (k < text.size() && static_cast<int>(cells_.size()) < maxLines) {
                char ch = text[k++];
                if (q) {
                    if (ch == '"') {
                        if (k < text.size() && text[k] == '"') { cur += '"'; ++k; }
                        else q = false;
                    } else cur += ch;
                } else if (ch == '"') q = true;
                else if (ch == ',') { rec.push_back(theme::u8(cur)); cur.clear(); }
                else if (ch == '\r') {}
                else if (ch == '\n') { rec.push_back(theme::u8(cur)); cur.clear(); cells_.push_back(rec); rec.clear(); }
                else cur += ch;
            }
        }
        Refresh();
    }
    int TotalLines() const { return total_; }

private:
    static bool Numeric(const wxString& v) {
        if (v.empty()) return false;
        int digits = 0;
        for (auto ch : v) {
            if (ch >= '0' && ch <= '9') ++digits;
            else if (!(ch == ',' || ch == '.' || ch == '-' || ch == '+' || ch == '%' || ch == '/' || ch == ' ')) return false;
        }
        return digits > 0;
    }
    void PaintGrid(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        theme::fillRoundRect(dc, r, theme::kRadius, c.surface, c.border);
        dc.SetFont(theme::font(Font::Small));
        int lh = dc.GetTextExtent("Ag").y + 9;
        const int gutter = 30, headH = 22;
        size_t ncol = 0;
        for (auto& row : cells_) ncol = std::max(ncol, row.size());
        std::vector<int> w(ncol, 34);
        for (size_t i = 0; i < cells_.size(); ++i) {
            dc.SetFont(theme::font(Font::SmallBold));
            for (size_t j = 0; j < cells_[i].size(); ++j) w[j] = std::max(w[j], std::min(j == 0 ? 170 : 128, dc.GetTextExtent(cells_[i][j]).x + 16));
        }
        dc.SetFont(theme::font(Font::Small));
        // column letters
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wxColour(0xF3, 0xF4, 0xF8)));
        dc.DrawRectangle(1, 1, r.width - 2, headH);
        dc.DrawRectangle(1, 1, gutter, r.height - 2);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        int x = gutter;
        for (size_t j = 0; j < ncol && x < r.width; ++j) {
            wxString letter(static_cast<wxChar>('A' + static_cast<int>(j % 26)));
            dc.DrawText(letter, x + (w[j] - dc.GetTextExtent(letter).x) / 2, 4);
            x += w[j];
        }
        int bottom = total_ > static_cast<int>(cells_.size()) ? r.height - 26 : r.height - 2;
        int y = headH + 1;
        size_t shown = 0;
        for (size_t i = 0; i < cells_.size() && y + lh <= bottom; ++i, ++shown) {
            bool head = i == 0 && header_;
            wxString first = cells_[i].empty() ? wxString() : wxString(cells_[i][0]).Trim(false);
            bool total = !head && (first.StartsWith("Total") || first.StartsWith("Net ") || first == "Net");
            if (total) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(wxColour(0xF8, 0xF9, 0xFB)));
                dc.DrawRectangle(gutter + 1, y, r.width - gutter - 2, lh - 1);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            wxString n = wxString::Format("%d", static_cast<int>(i) + 1);
            dc.DrawText(n, gutter - 6 - dc.GetTextExtent(n).x, y + 4);
            dc.SetFont(theme::font(head || total ? Font::SmallBold : Font::Small));
            x = gutter;
            for (size_t j = 0; j < cells_[i].size() && x < r.width; ++j) {
                const wxString& v = cells_[i][j];
                dc.SetTextForeground(head ? c.text : v.StartsWith("-") && Numeric(v) ? c.negative : c.text);
                int cw = w[j];
                wxString vv = v;
                vv.Trim(false);
                int indent = static_cast<int>(v.length() - vv.length()) * 3;
                // each cell clipped to itself (the last column may run off the preview's edge)
                dc.SetClippingRegion(x + 1, y, std::max(1, std::min(cw, r.width - 2 - x) - 1), lh);
                if (!head && Numeric(v)) theme::drawTextRight(dc, v, x + cw - 7, y + 4);
                else theme::drawTextEllipsized(dc, vv, x + 7 + indent, y + 4, cw - 12 - indent);
                dc.DestroyClippingRegion();
                x += w[j];
            }
            dc.SetPen(wxPen(wxColour(0xEC, 0xEE, 0xF2)));
            dc.DrawLine(1, y + lh - 1, r.width - 1, y + lh - 1);
            y += lh;
        }
        // vertical grid lines
        dc.SetPen(wxPen(wxColour(0xEC, 0xEE, 0xF2)));
        x = gutter;
        for (size_t j = 0; j <= ncol && x < r.width; ++j) {
            dc.DrawLine(x, 1, x, y);
            if (j < ncol) x += w[j];
        }
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, headH, r.width - 1, headH);
        if (total_ > static_cast<int>(shown)) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(wxString::Format(L"\x2026 and %d more rows", total_ - static_cast<int>(shown)), gutter + 8, r.height - 21);
        }
        dc.SetPen(wxPen(c.border));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(r, theme::kRadius);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        wxRect r = GetClientRect();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        if (grid_) {
            PaintGrid(dc, r);
            return;
        }
        theme::fillRoundRect(dc, r, theme::kRadius, wxColour(0xFB, 0xFB, 0xFD), c.border);
        static wxFont mono(wxFontInfo(9).FaceName("Consolas"));
        static wxFont monoB(wxFontInfo(9).FaceName("Consolas").Bold());
        dc.SetFont(mono);
        int lh = dc.GetTextExtent("Ag").y + 5;
        int gutter = 34;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(gutter, 1, gutter, r.height - 1);
        int y = 8;
        int bottom = total_ > static_cast<int>(lines_.size()) ? r.height - 26 : r.height - 4;
        size_t shown = 0;
        for (size_t i = 0; i < lines_.size() && y + lh <= bottom; ++i, ++shown) {
            if (i % 2 == 1) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(wxColour(0xF3, 0xF4, 0xF8)));
                dc.DrawRectangle(gutter + 1, y - 2, r.width - gutter - 2, lh);
            }
            dc.SetFont(mono);
            dc.SetTextForeground(c.textFaint);
            wxString n = wxString::Format("%d", static_cast<int>(i) + 1);
            dc.DrawText(n, gutter - 8 - dc.GetTextExtent(n).x, y);
            dc.SetFont(i == 0 && header_ ? monoB : mono);
            dc.SetTextForeground(i == 0 && header_ ? c.accent : c.text);
            theme::drawTextEllipsized(dc, lines_[i], gutter + 8, y, r.width - gutter - 16);
            y += lh;
        }
        if (total_ > static_cast<int>(shown)) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString more = wxString::Format(L"\x2026 and %d more lines", total_ - static_cast<int>(shown));
            dc.DrawText(more, gutter + 8, r.height - 21);
        }
    }
    std::vector<wxString> lines_;
    std::vector<std::vector<wxString>> cells_;
    bool header_ = true, grid_ = false;
    int total_ = 0;
};

// ---------------------------------------------------------------- choice tiles

// A radio group drawn as tiles in labelled rows (format pickers). Left / Right / Up / Down /
// Home / End move the choice; each tile is an accessible radio button.
class ChoiceTiles : public wxWindow {
public:
    struct Tile {
        wxString badge, title, sub;
        wxColour tint;
        int row = 0;
        int value = 0;
    };
    ChoiceTiles(wxWindow* parent, const wxString& accName, std::vector<wxString> rowTitles, std::vector<Tile> tiles, int tileW)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          name_(accName), rows_(std::move(rowTitles)), tiles_(std::move(tiles)), tileW_(tileW) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ChoiceTiles::OnPaint, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetPosition());
            if (h != hover_) { hover_ = h; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int h = HitTest(e.GetPosition());
            if (h >= 0) Select(h, true);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(tiles_.size());
            if (k == WXK_RIGHT) { if (sel_ + 1 < n) Select(sel_ + 1, true); return; }
            if (k == WXK_LEFT) { if (sel_ > 0) Select(sel_ - 1, true); return; }
            if (k == WXK_DOWN || k == WXK_UP) {
                int row = tiles_[static_cast<size_t>(sel_)].row + (k == WXK_DOWN ? 1 : -1);
                int col = ColOf(sel_);
                int best = -1;
                for (int i = 0; i < n; ++i)
                    if (tiles_[static_cast<size_t>(i)].row == row && (best < 0 || std::abs(ColOf(i) - col) < std::abs(ColOf(best) - col))) best = i;
                if (best >= 0) Select(best, true);
                return;
            }
            if (k == WXK_HOME) { Select(0, true); return; }
            if (k == WXK_END) { Select(n - 1, true); return; }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(tiles_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return name_;
            auto& t = tiles_[static_cast<size_t>(id - 1)];
            return t.title + ", " + t.sub;
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            return static_cast<long>(id - 1 == sel_ ? wxACC_STATE_SYSTEM_CHECKED : 0) | static_cast<long>(wxACC_STATE_SYSTEM_FOCUSABLE);
        };
        acc->value = [this](int id) { return id == 0 && sel_ >= 0 ? tiles_[static_cast<size_t>(sel_)].title : wxString(); };
        acc->rect = [this](int id) { return id == 0 ? GetClientRect() : TileRect(id - 1); };
        acc->action = [this](int id) { if (id > 0) Select(id - 1, true); };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return HasFocus() ? sel_ + 1 : 0; };
        SetAccessible(acc);
        int nrows = 0;
        for (auto& t : tiles_) nrows = std::max(nrows, t.row + 1);
        int perRow = 0;
        for (int r = 0; r < nrows; ++r) {
            int k = 0;
            for (auto& t : tiles_)
                if (t.row == r) ++k;
            perRow = std::max(perRow, k);
        }
        SetMinSize(wxSize(perRow * (tileW_ + kGap) - kGap + 4, nrows * (kHead + kTileH + kRowGap) - kRowGap + 4));
    }
    std::function<void(int)> onChange;  // tile value
    void SelectValue(int v) {
        for (size_t i = 0; i < tiles_.size(); ++i)
            if (tiles_[i].value == v) Select(static_cast<int>(i), false);
    }
    int Value() const { return sel_ >= 0 ? tiles_[static_cast<size_t>(sel_)].value : -1; }

private:
    static constexpr int kTileH = 58, kGap = 10, kHead = 22, kRowGap = 10;
    int ColOf(int i) const {
        int c = 0;
        for (int j = 0; j < i; ++j)
            if (tiles_[static_cast<size_t>(j)].row == tiles_[static_cast<size_t>(i)].row) ++c;
        return c;
    }
    wxRect TileRect(int i) const {
        int row = tiles_[static_cast<size_t>(i)].row;
        int y = 2 + row * (kHead + kTileH + kRowGap) + kHead;
        return wxRect(2 + ColOf(i) * (tileW_ + kGap), y, tileW_, kTileH);
    }
    int HitTest(wxPoint p) const {
        for (size_t i = 0; i < tiles_.size(); ++i)
            if (TileRect(static_cast<int>(i)).Contains(p)) return static_cast<int>(i);
        return -1;
    }
    void Select(int i, bool notify) {
        if (i < 0 || i >= static_cast<int>(tiles_.size())) return;
        bool changed = i != sel_;
        sel_ = i;
        Refresh();
        if (notify && changed && onChange) onChange(tiles_[static_cast<size_t>(i)].value);
        if (changed && HasFocus()) ::NotifyWinEvent(EVENT_OBJECT_FOCUS, static_cast<HWND>(GetHWND()), OBJID_CLIENT, sel_ + 1);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        int nrows = static_cast<int>(rows_.size());
        for (int r = 0; r < nrows; ++r) {
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::upper(rows_[static_cast<size_t>(r)]), 2, 2 + r * (kHead + kTileH + kRowGap) + 1);
        }
        for (size_t i = 0; i < tiles_.size(); ++i) {
            auto& t = tiles_[i];
            wxRect tr = TileRect(static_cast<int>(i));
            bool sel = static_cast<int>(i) == sel_;
            bool hov = static_cast<int>(i) == hover_;
            wxColour fill = sel ? c.accentSoft : hov ? c.surfaceAlt : c.surface;
            wxColour stroke = sel ? c.accent : c.borderStrong;
            theme::fillRoundRect(dc, tr, theme::kRadius + 1, fill, stroke);
            if (sel) {
                wxRect in = tr;
                in.Deflate(1);
                theme::fillRoundRect(dc, in, theme::kRadius, fill, stroke);
            }
            if (sel && HasFocus() && theme::focusRings()) {
                wxRect out = tr;
                out.Inflate(2);
                dc.SetPen(wxPen(theme::blend(c.accent, c.surface, 0.55), 1, wxPENSTYLE_DOT));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRoundedRectangle(out, theme::kRadius + 3);
            }
            // file badge: a small page with a folded corner and a coloured label
            wxRect b(tr.x + 12, tr.y + (tr.height - 34) / 2, 27, 34);
            dc.SetPen(wxPen(theme::blend(t.tint, *wxWHITE, 0.35)));
            dc.SetBrush(wxBrush(*wxWHITE));
            wxPoint page[] = {{b.x, b.y}, {b.x + b.width - 8, b.y}, {b.x + b.width, b.y + 8}, {b.x + b.width, b.y + b.height}, {b.x, b.y + b.height}};
            dc.DrawPolygon(5, page);
            dc.SetBrush(wxBrush(theme::blend(t.tint, *wxWHITE, 0.6)));
            wxPoint fold[] = {{b.x + b.width - 8, b.y}, {b.x + b.width - 8, b.y + 8}, {b.x + b.width, b.y + 8}};
            dc.DrawPolygon(3, fold);
            wxRect band(b.x - 4, b.y + 15, b.width + 2, 13);
            theme::fillRoundRect(dc, band, 2, t.tint);
            wxFont bf = theme::fontAt(Font::SmallBold, t.badge.length() > 3 ? 5.5 : 6.5);
            dc.SetFont(bf);
            dc.SetTextForeground(*wxWHITE);
            auto bs = dc.GetTextExtent(t.badge);
            dc.DrawText(t.badge, band.x + (band.width - bs.x) / 2, band.y + (band.height - bs.y) / 2);
            int tx = b.GetRight() + 12;
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            int th = dc.GetTextExtent("Ag").y;
            dc.SetFont(theme::font(Font::Small));
            int sh = dc.GetTextExtent("Ag").y;
            int ty = tr.y + (tr.height - th - sh) / 2;
            dc.SetFont(theme::font(Font::BodyBold));
            theme::drawTextEllipsized(dc, t.title, tx, ty, tr.GetRight() - tx - 8);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, t.sub, tx, ty + th, tr.GetRight() - tx - 8);
        }
    }
    wxString name_;
    std::vector<wxString> rows_;
    std::vector<Tile> tiles_;
    int tileW_;
    int sel_ = 0, hover_ = -1;
};

wxCheckBox* checkBox(FormPanel* B, const wxString& label, bool value) {
    auto* cb = new wxCheckBox(B, wxID_ANY, label);
    cb->SetValue(value);
    cb->SetFont(theme::font(Font::Body));
    cb->SetForegroundColour(colors().text);
    cb->SetBackgroundColour(colors().surface);
    return cb;
}

// The folder every export, PDF and check file goes to by default: the last one used, a per-user
// preference on this computer (never the book: a shared book must not choose where files are
// written, or make the app look at a network path), else Documents. A book's old export_dir
// meta is ignored.
wxString defaultExportDir(const AppContext&) {
    wxString d = prefs::Folder("export_dir");
    return d.empty() ? wxStandardPaths::Get().GetDocumentsDir() : d;
}
void rememberExportDir(AppContext&, const wxString& filePath) { prefs::RememberFolderOf("export_dir", filePath); }

wxString withCount(int n, const char* one, const char* many) {
    return theme::money(tf::Money(static_cast<int64_t>(n) * 100)).BeforeLast('.') + " " + (n == 1 ? one : many);
}

std::string printedOn(const AppContext& ctx) { return "Printed " + todayOf(ctx).us(); }

}  // namespace

// ================================================================ export card

namespace exportui {

tf::PageSetup LoadPageSetup(const tf::Ledger& l, const tf::TableDoc* doc) {
    tf::PageSetup s;
    auto [pw, ph] = paperPoints();
    s.paperW = pw;
    s.paperH = ph;
    std::string o = l.meta("print_landscape");
    s.landscape = o.empty() ? (doc && doc->landscapeHint) : o == "1";
    s.margins = static_cast<tf::Margins>(std::clamp(std::atoi(l.meta("print_margins", "1").c_str()), 0, 2));
    s.fitWidth = l.meta("print_fit", "1") != "0";
    s.repeatHeader = l.meta("print_repeat", "1") != "0";
    s.pageNumbers = l.meta("print_numbers", "1") != "0";
    return s;
}

static void SavePageSetup(tf::Ledger& l, const tf::PageSetup& s) {
    l.setMeta("print_landscape", s.landscape ? "1" : "0");
    l.setMeta("print_margins", std::to_string(static_cast<int>(s.margins)));
    l.setMeta("print_fit", s.fitWidth ? "1" : "0");
    l.setMeta("print_repeat", s.repeatHeader ? "1" : "0");
    l.setMeta("print_numbers", s.pageNumbers ? "1" : "0");
}

namespace {

class ExportCard : public ModalCard {
public:
    ExportCard(wxWindow* parent, AppContext& ctx, const tf::TableDoc* doc, Target initial)
        : ModalCard(parent, doc ? wxString("Export ") + theme::u8(doc->title) : wxString("Export the book"), {}, 1160), ctx_(ctx) {
        if (doc) doc_ = *doc;
        hasDoc_ = doc != nullptr;
        auto& c = colors();
        wxString sub;
        if (hasDoc_) {
            sub = theme::u8(doc_.period);
            if (!doc_.subtitle.empty()) sub += wxString(L"  \x00B7  ") + theme::u8(doc_.subtitle);
        } else {
            sub = withCount(ctx_.ledger->transactionCount(), "transaction", "transactions") + wxString(L"  \x00B7  ") + theme::u8(tf::bookDisplayName(*ctx_.ledger));
        }
        SetHeading(GetTitle(), sub);
        page_ = LoadPageSetup(*ctx_.ledger, hasDoc_ ? &doc_ : nullptr);
        auto* B = Body();
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* left = new wxBoxSizer(wxVERTICAL);
        std::vector<ChoiceTiles::Tile> tiles;
        const wxColour green(0x1F, 0x8A, 0x4C), red(0xD0, 0x3A, 0x3A), orange(0xE0, 0x7A, 0x1F), purple(0x5B, 0x4B, 0xDB), teal(0x1F, 0x86, 0x9D),
            slate(0x5A, 0x67, 0x7D);
        std::vector<wxString> rows;
        int r = 0;
        if (hasDoc_) {
            wxString what = theme::u8(doc_.title);
            rows.push_back("This " + (what.Lower().Contains("register") ? wxString("register") : what.Lower().Contains("result") ? wxString("search") : wxString("view")) +
                           wxString(L" \x00B7 ") + what);
            tiles.push_back({"CSV", "CSV", "For spreadsheets", green, r, static_cast<int>(Target::ViewCsv)});
            tiles.push_back({"PDF", "PDF", "Pages to share", red, r, static_cast<int>(Target::ViewPdf)});
            tiles.push_back({"HTML", "Web page", "Opens anywhere", orange, r, static_cast<int>(Target::ViewHtml)});
            ++r;
        }
        rows.push_back(L"Whole book \x00B7 " + theme::u8(tf::bookDisplayName(*ctx_.ledger)));
        tiles.push_back({"QIF", "QIF", "Moves to any app", purple, r, static_cast<int>(Target::BookQif)});
        tiles.push_back({"CSV", "Transactions", "Every split", teal, r, static_cast<int>(Target::BookCsv)});
        tiles.push_back({"CSV", "Account list", "With balances", slate, r, static_cast<int>(Target::AccountList)});
        tiles_ = new ChoiceTiles(B, "Export format", rows, tiles, 176);
        tiles_->SelectValue(static_cast<int>(hasDoc_ ? initial : (initial < Target::BookQif ? Target::BookQif : initial)));
        target_ = static_cast<Target>(tiles_->Value());
        tiles_->onChange = [this](int v) {
            target_ = static_cast<Target>(v);
            Sync(true);
        };
        left->Add(tiles_, 0, wxBOTTOM, 14);

        // options (one set shown per format; the area keeps its height so the card does not jump)
        opts_ = new wxFlexGridSizer(2, 8, 12);
        opts_->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s, true);
            l->SetMinSize(wxSize(118, -1));
            return l;
        };
        numbersL_ = label("&Numbers");
        numbers_ = new PickerBox(B, "Numbers");
        numbers_->SetItems({"As shown (1,234.56, 09/30/2026)", "Raw (1234.56, 2026-09-30)"}, 0);
        numbers_->onChange = [this](int) { Sync(false); };
        opts_->Add(numbersL_, 0, wxALIGN_CENTER_VERTICAL);
        opts_->Add(numbers_, 1, wxEXPAND);
        orientL_ = label("&Orientation");
        orient_ = new PickerBox(B, "Orientation");
        orient_->SetItems({"Portrait", "Landscape"}, page_.landscape ? 1 : 0);
        orient_->onChange = [this](int i) {
            page_.landscape = i == 1;
            Sync(false);
        };
        opts_->Add(orientL_, 0, wxALIGN_CENTER_VERTICAL);
        opts_->Add(orient_, 1, wxEXPAND);
        auto* flags = new wxBoxSizer(wxVERTICAL);
        bom_ = checkBox(B, "UTF-8 with BOM (Excel opens accents correctly)", prefs::GetBool("export_bom", true));
        bom_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Sync(false); });
        splits_ = checkBox(B, "Include split lines", true);
        splits_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Sync(false); });
        fit_ = checkBox(B, "Fit all columns to the page width", page_.fitWidth);
        fit_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            page_.fitWidth = fit_->GetValue();
            Sync(false);
        });
        flags->Add(bom_, 0, wxBOTTOM, 6);
        flags->Add(splits_, 0, wxBOTTOM, 6);
        flags->Add(fit_, 0, wxBOTTOM, 6);
        flagsL_ = label("");
        opts_->Add(flagsL_, 0);
        opts_->Add(flags, 1, wxEXPAND);
        auto* optsHost = new wxBoxSizer(wxVERTICAL);
        optsHost->Add(opts_, 0, wxEXPAND);
        note_ = B->AddNote({}, c.textMuted);
        optsHost->Add(note_, 0, wxEXPAND | wxTOP, 8);
        optsHost->SetMinSize(wxSize(-1, 132));
        left->Add(optsHost, 0, wxEXPAND);

        // where
        auto* where = new wxBoxSizer(wxHORIZONTAL);
        auto* sl = label("Save &to");
        where->Add(sl, 0, wxALIGN_CENTER_VERTICAL);
        path_ = B->AddText({});
        path_->SetName("Save to");
        path_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            UpdateExists();
            e.Skip();
        });
        where->Add(path_, 1, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        auto* browse = new FlatButton(B, L"Browse\x2026", ButtonStyle::Secondary);
        browse->SetAccessibleName("Browse for the file to save");
        browse->onClick = [this] { Browse(); };
        where->Add(browse, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        left->Add(where, 0, wxEXPAND | wxTOP, 6);
        exists_ = B->AddNote({}, c.warning);
        left->Add(exists_, 0, wxLEFT, 126);
        row->Add(left, 0, wxEXPAND);
        row->SetItemMinSize(static_cast<size_t>(0), wxSize(560, -1));

        // preview
        auto* right = new wxBoxSizer(wxVERTICAL);
        auto* head = new wxBoxSizer(wxHORIZONTAL);
        auto* pl = B->AddLabel("Preview", true);
        pl->SetFont(theme::font(Font::SmallBold));
        head->Add(pl, 0, wxALIGN_BOTTOM);
        head->AddStretchSpacer(1);
        previewInfo_ = B->AddNote({}, c.textMuted);
        head->Add(previewInfo_, 0, wxALIGN_BOTTOM);
        right->Add(head, 0, wxEXPAND | wxBOTTOM, 6);
        text_ = new TextPreview(B, wxSize(520, 398));
        right->Add(text_, 1, wxEXPAND);
        pages_ = new PagePreview(B, "Export preview", wxSize(520, 398));
        pages_->drawPage = [this](tf::Canvas& cv, int p) {
            if (target_ == Target::ViewHtml || target_ == Target::ViewPdf) tf::drawDocPage(cv, Doc(), layout_, page_, p, printedOn(ctx_));
        };
        right->Add(pages_, 1, wxEXPAND);
        row->Add(right, 1, wxEXPAND | wxLEFT, 28);
        Content()->Add(row, 1, wxEXPAND);

        // footer
        if (hasDoc_) {
            auto* print = new FlatButton(B, L"Print\x2026", ButtonStyle::Ghost);
            print->SetAccessibleName("Print (Ctrl+P)");
            print->onClick = [this] {
                printAfter = true;
                Cancel();
            };
            FooterLeft()->Add(print, 0);
            copy_ = new FlatButton(B, "Copy to clipboard", ButtonStyle::Ghost);
            copy_->SetAccessibleName("Copy the table to the clipboard (tab separated)");
            copy_->onClick = [this] { CopyToClipboard(); };
            FooterLeft()->Add(copy_, 0, wxLEFT, 4);
        }
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        go_ = new FlatButton(B, "Export CSV", ButtonStyle::Primary);
        go_->onClick = [this] { DoExport(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(go_, 0, wxLEFT, 8);
        onAccept = [this] { DoExport(); };
        initialFocus = tiles_;
        Sync(true);
        Finish();
    }

    // screenshots: never touch the disk
    bool dryRun = false;
    // the Print... button: the caller opens the Print card once this one is closed
    bool printAfter = false;

private:
    tf::TableDoc Doc() const {
        tf::TableDoc d = doc_;
        if (!splits_->GetValue() && target_ != Target::ViewCsv) {
            d.rows.erase(std::remove_if(d.rows.begin(), d.rows.end(), [](const tf::DocRow& r) { return r.kind == tf::DocRowKind::Split; }), d.rows.end());
        }
        return d;
    }
    tf::CsvOptions Csv() const {
        tf::CsvOptions o;
        o.bom = bom_->GetValue();
        o.rawNumbers = numbers_->Selection() == 1;
        o.splitRows = splits_->GetValue();
        return o;
    }
    wxString Ext() const {
        switch (target_) {
            case Target::ViewPdf: return "pdf";
            case Target::ViewHtml: return "html";
            case Target::BookQif: return "qif";
            default: return "csv";
        }
    }
    wxString Stem() const {
        std::string book = tf::bookDisplayName(*ctx_.ledger);
        switch (target_) {
            case Target::BookQif: return theme::u8(tf::safeFileStem(book));
            case Target::BookCsv: return theme::u8(tf::safeFileStem(book + " transactions"));
            case Target::AccountList: return theme::u8(tf::safeFileStem(book + " accounts"));
            default: return theme::u8(doc_.fileStem.empty() ? std::string("export") : doc_.fileStem);
        }
    }
    void Sync(bool newTarget) {
        bool csv = target_ == Target::ViewCsv || target_ == Target::BookCsv || target_ == Target::AccountList;
        bool paged = target_ == Target::ViewPdf;
        numbersL_->Show(csv);
        numbers_->Show(csv);
        orientL_->Show(paged);
        orient_->Show(paged);
        bom_->Show(csv);
        splits_->Show(hasDoc_ && doc_.hasSplitRows && target_ <= Target::ViewHtml);
        fit_->Show(paged);
        flagsL_->Show(csv || paged);
        if (newTarget) {
            if (hasDoc_ && doc_.hasSplitRows) splits_->SetValue(target_ != Target::ViewCsv || doc_.rowCount(tf::DocRowKind::Split) == 0 ? true : false);
            wxString dir = path_->GetValue().empty() ? defaultExportDir(ctx_) : wxFileName(path_->GetValue()).GetPath();
            if (dir.empty()) dir = defaultExportDir(ctx_);
            path_->ChangeValue(wxFileName(dir, Stem(), Ext()).GetFullPath());
            path_->SetInsertionPointEnd();
            static const char* goLabels[] = {"Export CSV", "Export PDF", "Export web page", "Export QIF", "Export CSV", "Export CSV"};
            go_->SetLabelText(goLabels[static_cast<int>(target_)]);
            if (copy_) copy_->Show(target_ == Target::ViewCsv);
        }
        // preview + note
        wxString note;
        auto& L = *ctx_.ledger;
        if (target_ == Target::ViewPdf || target_ == Target::ViewHtml) {
            tf::PageSetup ps = page_;
            if (target_ == Target::ViewHtml) { ps.landscape = doc_.landscapeHint; ps.fitWidth = true; }
            layout_ = tf::layoutDoc(Doc(), ps);
            pages_->SetPages(layout_.pageCount(), ps.pageW(), ps.pageH());
            pages_->Invalidate();
            text_->Hide();
            pages_->Show();
            if (target_ == Target::ViewPdf) {
                note = withCount(layout_.pageCount(), "page", "pages") + wxString(L" \x00B7 ") + paperName() + (page_.landscape ? ", landscape" : ", portrait") +
                       wxString(L" \x00B7 ") + "vector text you can search and copy; header with the book, title and period, \"Page x of y\" on every page.";
                previewInfo_->SetLabel(wxString::Format("Page 1 of %d", layout_.pageCount()));
            } else {
                note = L"One self-contained page styled like the app: the header, figures in tabular numbers, totals ruled. Opens in any browser and prints from there.";
                previewInfo_->SetLabel("Styled like this");
            }
        } else {
            std::string text;
            bool header = true;
            if (target_ == Target::ViewCsv) {
                text = tf::toCsv(doc_, Csv());
                int nrows = 0;
                for (auto& r : doc_.rows)
                    if (r.kind != tf::DocRowKind::Note && (r.kind != tf::DocRowKind::Split || Csv().splitRows)) ++nrows;
                int ncols = 0;
                for (auto& cl : doc_.columns)
                    if (!cl.printOnly) ++ncols;
                note = wxString::Format(L"All %d columns, %s plus the header. ", ncols, withCount(nrows, "row", "rows")) +
                       (Csv().rawNumbers ? L"Raw numbers: no separators, minus signs, ISO dates." : L"Figures as on screen, totals included.");
            } else if (target_ == Target::BookCsv) {
                text = tf::bookSplitsCsv(L, Csv());
                note = L"One row per split: " + withCount(tf::bookSplitRowCount(L), "row", "rows") + " for " +
                       withCount(L.transactionCount(), "transaction", "transactions") + L", each with its account's full path, status and reconcile date.";
            } else if (target_ == Target::AccountList) {
                text = tf::accountListCsv(L, Csv());
                note = withCount(static_cast<int>(L.accounts().size()), "account", "accounts") + L" with full path, type, kind, description, balance and whether closed.";
            } else {
                auto q = tf::exportQif(L);
                text = q.text;
                header = false;
                note = wxString::Format(L"%s, %s, %s; %s paired on import. Re-imports into a new book with identical balances. ",
                                        withCount(q.accounts, "account", "accounts"), withCount(q.categories, "category", "categories"),
                                        withCount(q.transactions, "transaction", "transactions"), withCount(q.mirrors, "transfer", "transfers"));
                if (q.holdings > 0) note += L"Investment holdings go as their money postings (QIF here has no share quantities or prices).";
            }
            text_->SetText(text, 40, header, target_ != Target::BookQif);
            pages_->Hide();
            text_->Show();
            previewInfo_->SetLabel(target_ == Target::BookQif ? withCount(text_->TotalLines(), "line", "lines")
                                                               : withCount(text_->TotalLines(), "row", "rows") + L" \x00B7 as a spreadsheet opens it");
        }
        note_->SetLabel(note);
        note_->Wrap(552);
        UpdateExists();
        Body()->Layout();
        Body()->Refresh();
    }
    void UpdateExists() {
        bool ex = !dryRun && wxFileExists(path_->GetValue());
        exists_->SetLabel(ex ? wxString(L"A file with this name exists; exporting replaces it.") : wxString());
        Body()->Layout();
    }
    void Browse() {
        wxFileName fn(path_->GetValue());
        wxString filters;
        switch (target_) {
            case Target::ViewPdf: filters = "PDF (*.pdf)|*.pdf"; break;
            case Target::ViewHtml: filters = "Web page (*.html)|*.html;*.htm"; break;
            case Target::BookQif: filters = "QIF (*.qif)|*.qif"; break;
            default: filters = "CSV (*.csv)|*.csv"; break;
        }
        wxFileDialog dlg(this, "Export to", fn.GetPath(), fn.GetFullName(), filters + "|All files (*.*)|*.*", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() != wxID_OK) return;
        path_->SetValue(dlg.GetPath());
    }
    void CopyToClipboard() {
        tf::CsvOptions o = Csv();
        o.delimiter = '\t';
        o.bom = false;
        std::string text = tf::toCsv(doc_, o);
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(theme::u8(text)));
            wxTheClipboard->Close();
            if (ctx_.setStatus) ctx_.setStatus(wxString::Format("Copied %s to the clipboard (tab separated, paste into a spreadsheet).", theme::u8(doc_.title)));
            Accept();
        }
    }
    void DoExport() {
        std::string writeNote;  // SafeWrite.h: e.g. another account's file replaced
        wxString path = path_->GetValue().Strip(wxString::both);
        if (path.empty()) {
            Body()->SetError(path_, true);
            path_->SetFocus();
            return;
        }
        wxFileName fn(path);
        if (!fn.HasExt()) fn.SetExt(Ext());
        if (!fn.IsAbsolute()) fn.MakeAbsolute(defaultExportDir(ctx_));
        std::string bytes;
        wxString what;
        auto& L = *ctx_.ledger;
        try {
            switch (target_) {
                case Target::ViewCsv: {
                    bytes = tf::toCsv(doc_, Csv());
                    int n = 0;
                    for (auto& r : doc_.rows)
                        if (r.kind != tf::DocRowKind::Note && (r.kind != tf::DocRowKind::Split || Csv().splitRows)) ++n;
                    what = withCount(n, "row", "rows");
                    break;
                }
                case Target::ViewPdf: {
                    bytes = tf::tableDocPdf(Doc(), page_, printedOn(ctx_));
                    what = withCount(tf::layoutDoc(Doc(), page_).pageCount(), "page", "pages");
                    break;
                }
                case Target::ViewHtml:
                    bytes = tf::toHtml(Doc());
                    what = "a web page";
                    break;
                case Target::BookQif: {
                    auto q = tf::exportQif(L);
                    bytes = q.text;
                    what = withCount(q.accounts, "account", "accounts") + ", " + withCount(q.transactions, "transaction", "transactions");
                    break;
                }
                case Target::BookCsv:
                    bytes = tf::bookSplitsCsv(L, Csv());
                    what = withCount(tf::bookSplitRowCount(L), "split", "splits");
                    break;
                case Target::AccountList:
                    bytes = tf::accountListCsv(L, Csv());
                    what = withCount(static_cast<int>(L.accounts().size()), "account", "accounts");
                    break;
            }
            if (!dryRun) {
                if (!wxDirExists(fn.GetPath())) wxFileName::Mkdir(fn.GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
                writeNote = tf::writeFile(theme::s8(fn.GetFullPath()), bytes, tf::bookFiles(ctx_.ledger->path()));
            }
        } catch (const std::exception& e) {
            exists_->SetLabel(theme::u8(e.what()));
            exists_->SetForegroundColour(colors().negative);
            Body()->SetError(path_, true);
            Body()->Layout();
            return;
        }
        rememberExportDir(ctx_, fn.GetFullPath());
        prefs::SetBool("export_bom", bom_->GetValue());
        if (target_ == Target::ViewPdf) SavePageSetup(L, page_);
        if (ctx_.setStatus)
            ctx_.setStatus(wxString::Format(L"Exported %s to %s%s", what, fn.GetFullPath(), writeNote.empty() ? wxString() : "  " + theme::u8(writeNote)));
        Accept();
    }

    AppContext& ctx_;
    tf::TableDoc doc_;
    bool hasDoc_ = false;
    Target target_ = Target::ViewCsv;
    tf::PageSetup page_;
    tf::DocLayout layout_;
    ChoiceTiles* tiles_;
    wxFlexGridSizer* opts_;
    wxStaticText *numbersL_, *orientL_, *flagsL_, *note_, *exists_, *previewInfo_;
    PickerBox *numbers_, *orient_;
    wxCheckBox *bom_, *splits_, *fit_;
    wxTextCtrl* path_;
    TextPreview* text_;
    PagePreview* pages_;
    FlatButton* go_ = nullptr;
    FlatButton* copy_ = nullptr;
};

// ---------------------------------------------------------------- print card

class PrintCard : public ModalCard {
public:
    PrintCard(wxWindow* parent, AppContext& ctx, const tf::TableDoc& doc)
        : ModalCard(parent, wxString("Print ") + theme::u8(doc.title), {}, 1180), ctx_(ctx), doc_(doc) {
        auto& c = colors();
        wxString sub = theme::u8(doc_.period);
        if (!doc_.subtitle.empty()) sub += wxString(L"  \x00B7  ") + theme::u8(doc_.subtitle);
        SetHeading(GetTitle(), sub);
        page_ = LoadPageSetup(*ctx_.ledger, &doc_);
        auto* B = Body();
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        // preview with its toolbar
        auto* left = new wxBoxSizer(wxVERTICAL);
        auto* bar = new wxBoxSizer(wxHORIZONTAL);
        prev_ = new FlatButton(B, wxString(L"\x2039  Previous"), ButtonStyle::Ghost);
        prev_->SetAccessibleName("Previous page (Page Up)");
        prev_->onClick = [this] { preview_->SetPage(preview_->Page() - 1); };
        pageLbl_ = B->AddLabel("Page 1 of 1");
        pageLbl_->SetName("Page indicator");
        pageLbl_->SetFont(theme::font(Font::BodyBold));
        next_ = new FlatButton(B, wxString(L"Next  \x203A"), ButtonStyle::Ghost);
        next_->SetAccessibleName("Next page (Page Down)");
        next_->onClick = [this] { preview_->SetPage(preview_->Page() + 1); };
        auto* zoomOut = new FlatButton(B, wxString(L"\x2212"), ButtonStyle::Secondary);
        zoomOut->SetAccessibleName("Zoom out (-)");
        zoomOut->onClick = [this] { preview_->Zoom(0.8); };
        zoomLbl_ = B->AddLabel("Fit page", true);
        zoomLbl_->SetName("Zoom");
        zoomLbl_->SetMinSize(wxSize(78, -1));
        auto* zoomIn = new FlatButton(B, "+", ButtonStyle::Secondary);
        zoomIn->SetAccessibleName("Zoom in (+)");
        zoomIn->onClick = [this] { preview_->Zoom(1.25); };
        fitBtn_ = new FlatButton(B, "Whole page", ButtonStyle::Ghost);
        fitBtn_->SetAccessibleName("Whole page or page width (0)");
        fitBtn_->onClick = [this] {
            if (preview_->FitsWidth()) preview_->FitPage();
            else preview_->FitWidth();
        };
        auto* fitBtn = fitBtn_;
        bar->Add(prev_, 0, wxALIGN_CENTER_VERTICAL);
        bar->Add(pageLbl_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 10);
        bar->Add(next_, 0, wxALIGN_CENTER_VERTICAL);
        bar->AddStretchSpacer(1);
        bar->Add(zoomOut, 0, wxALIGN_CENTER_VERTICAL);
        bar->Add(zoomLbl_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 6);
        bar->Add(zoomIn, 0, wxALIGN_CENTER_VERTICAL);
        bar->Add(fitBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
        left->Add(bar, 0, wxEXPAND | wxBOTTOM, 8);
        preview_ = new PagePreview(B, "Print preview", wxSize(800, 596));
        preview_->drawPage = [this](tf::Canvas& cv, int p) { tf::drawDocPage(cv, Doc(), layout_, page_, p, printedOn(ctx_)); };
        preview_->onChange = [this] { SyncNav(); };
        preview_->FitWidth();
        left->Add(preview_, 1, wxEXPAND);
        row->Add(left, 1, wxEXPAND);

        // settings
        auto* right = new wxBoxSizer(wxVERTICAL);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s, true);
            right->Add(l, 0, wxBOTTOM, 2);
            return l;
        };
        label("P&rinter");
        printers_ = installedPrinters(nullptr);
        printer_ = new PickerBox(B, "Printer");
        std::vector<wxString> items = printers_;
        if (items.empty()) items.push_back("(No printers installed)");
        printer_->SetItems(items, std::max(0, preferredPrinter(printers_, ctx_.screenshotMode)));
        right->Add(printer_, 0, wxEXPAND | wxBOTTOM, 14);
        label("&Orientation");
        orient_ = new PickerBox(B, "Orientation");
        orient_->SetItems({"Portrait", "Landscape"}, page_.landscape ? 1 : 0);
        orient_->onChange = [this](int i) {
            page_.landscape = i == 1;
            Relayout();
        };
        right->Add(orient_, 0, wxEXPAND | wxBOTTOM, 14);
        label("&Margins");
        margins_ = new PickerBox(B, "Margins");
        margins_->SetItems({tf::marginsLabel(tf::Margins::Narrow), tf::marginsLabel(tf::Margins::Normal), tf::marginsLabel(tf::Margins::Wide)},
                           static_cast<int>(page_.margins));
        margins_->onChange = [this](int i) {
            page_.margins = static_cast<tf::Margins>(i);
            Relayout();
        };
        right->Add(margins_, 0, wxEXPAND | wxBOTTOM, 16);
        fit_ = checkBox(B, "Scale to fit the page width", page_.fitWidth);
        repeat_ = checkBox(B, "Repeat column headers on every page", page_.repeatHeader);
        numbers_ = checkBox(B, "Page numbers (Page x of y)", page_.pageNumbers);
        splits_ = checkBox(B, "Include split lines", true);
        for (auto* cb : {fit_, repeat_, numbers_, splits_}) {
            cb->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
                page_.fitWidth = fit_->GetValue();
                page_.repeatHeader = repeat_->GetValue();
                page_.pageNumbers = numbers_->GetValue();
                Relayout();
            });
            right->Add(cb, 0, wxBOTTOM, 8);
        }
        splits_->Show(doc_.hasSplitRows);
        summary_ = B->AddNote({}, c.textMuted);
        right->Add(summary_, 0, wxEXPAND | wxTOP, 8);
        auto* more = new FlatButton(B, L"System print dialog\x2026", ButtonStyle::Ghost);
        more->SetAccessibleName("Open the system print dialog (copies, page range, printer properties)");
        more->onClick = [this] { Print(true); };
        right->AddStretchSpacer(1);
        right->Add(more, 0);
        row->Add(right, 0, wxEXPAND | wxLEFT, 24);
        row->SetItemMinSize(static_cast<size_t>(1), wxSize(276, -1));
        Content()->Add(row, 1, wxEXPAND);

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        auto* pdf = new FlatButton(B, L"Save as PDF\x2026", ButtonStyle::Secondary);
        pdf->SetAccessibleName("Save as PDF");
        pdf->onClick = [this] { SavePdf(); };
        auto* print = new FlatButton(B, "Print", ButtonStyle::Primary);
        print->SetAccessibleName("Print (Enter)");
        print->onClick = [this] { Print(false); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(pdf, 0, wxLEFT, 8);
        FooterRight()->Add(print, 0, wxLEFT, 8);
        onAccept = [this] { Print(false); };
        initialFocus = preview_;
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if (k == WXK_PAGEDOWN) { preview_->SetPage(preview_->Page() + 1); return; }
            if (k == WXK_PAGEUP) { preview_->SetPage(preview_->Page() - 1); return; }
            if (e.ControlDown() && (k == '=' || k == WXK_NUMPAD_ADD)) { preview_->Zoom(1.25); return; }
            if (e.ControlDown() && (k == '-' || k == WXK_NUMPAD_SUBTRACT)) { preview_->Zoom(0.8); return; }
            e.Skip();
        });
        Relayout();
        Finish();
    }

private:
    tf::TableDoc Doc() const {
        if (splits_->GetValue()) return doc_;
        tf::TableDoc d = doc_;
        d.rows.erase(std::remove_if(d.rows.begin(), d.rows.end(), [](const tf::DocRow& r) { return r.kind == tf::DocRowKind::Split; }), d.rows.end());
        return d;
    }
    void Relayout() {
        layout_ = tf::layoutDoc(Doc(), page_);
        preview_->SetPages(layout_.pageCount(), page_.pageW(), page_.pageH());
        preview_->Invalidate();
        int rows = 0;
        for (int r : layout_.rows)
            if (r >= 0) ++rows;
        wxString s = withCount(layout_.pageCount(), "page", "pages") + wxString(L" \x00B7 ") + paperName() + wxString(L" \x00B7 ") +
                     withCount(rows, "row", "rows");
        if (layout_.scale < 0.999) s += wxString::Format(L" \x00B7 scaled to %d%%", static_cast<int>(std::lround(layout_.scale * 100)));
        summary_->SetLabel(s);
        summary_->Wrap(270);
        SyncNav();
        Body()->Layout();
    }
    void SyncNav() {
        pageLbl_->SetLabel(wxString::Format("Page %d of %d", preview_->Page() + 1, preview_->Count()));
        zoomLbl_->SetLabel(preview_->ZoomLabel());
        fitBtn_->SetLabelText(preview_->FitsWidth() ? "Whole page" : "Page width");
        prev_->SetEnabledLook(preview_->Page() > 0);
        next_->SetEnabledLook(preview_->Page() + 1 < preview_->Count());
        Body()->Layout();
    }
    void Remember() { SavePageSetup(*ctx_.ledger, page_); }
    void Print(bool prompt) {
        if (printers_.empty() && !prompt) {
            summary_->SetLabel("No printer is installed. Save as PDF instead.");
            return;
        }
        wxString printer = printers_.empty() ? wxString() : printers_[static_cast<size_t>(std::max(0, printer_->Selection()))];
        DocPrintout po(Doc(), page_, printedOn(ctx_));
        bool cancelled = false;
        wxLogNull quiet;
        bool ok = runPrint(this, po, printer, page_.landscape, prompt, &cancelled);
        if (!ok) {
            if (!cancelled) summary_->SetLabel("Printing failed. Check the printer, or save as PDF.");
            return;
        }
        Remember();
        if (ctx_.setStatus)
            ctx_.setStatus(wxString::Format(L"Printed %s (%s) on %s.", theme::u8(doc_.title), withCount(po.Pages(), "page", "pages"),
                                            printData().GetPrinterName().empty() ? printer : printData().GetPrinterName()));
        Accept();
    }
    void SavePdf() {
        wxString dir = defaultExportDir(ctx_);
        wxFileDialog dlg(this, "Save as PDF", dir, theme::u8(doc_.fileStem) + ".pdf", "PDF (*.pdf)|*.pdf", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() != wxID_OK) return;
        std::string note;
        try {
            note = tf::writeFile(theme::s8(dlg.GetPath()), tf::tableDocPdf(Doc(), page_, printedOn(ctx_)), tf::bookFiles(ctx_.ledger->path()));
        } catch (const std::exception& e) {
            summary_->SetLabel(theme::u8(e.what()));
            return;
        }
        Remember();
        rememberExportDir(ctx_, dlg.GetPath());
        if (ctx_.setStatus)
            ctx_.setStatus(wxString::Format(L"Saved %s (%s) to %s%s", theme::u8(doc_.title), withCount(layout_.pageCount(), "page", "pages"), dlg.GetPath(),
                                            note.empty() ? wxString() : "  " + theme::u8(note)));
        Accept();
    }

    AppContext& ctx_;
    tf::TableDoc doc_;
    tf::PageSetup page_;
    tf::DocLayout layout_;
    PagePreview* preview_;
    FlatButton *prev_, *next_, *fitBtn_ = nullptr;
    wxStaticText *pageLbl_, *zoomLbl_, *summary_;
    std::vector<wxString> printers_;
    PickerBox *printer_, *orient_, *margins_;
    wxCheckBox *fit_, *repeat_, *numbers_, *splits_;
};

}  // namespace

void ExportDoc(wxWindow* parent, AppContext& ctx, const tf::TableDoc* doc, Target initial) {
    bool print = false;
    {
        ExportCard card(parent, ctx, doc, initial);
        card.RunModal();
        print = card.printAfter;
    }
    if (print && doc) PrintDoc(parent, ctx, *doc);
}

void PrintDoc(wxWindow* parent, AppContext& ctx, const tf::TableDoc& doc) {
    PrintCard card(parent, ctx, doc);
    card.RunModal();
}

void PageSetup(wxWindow* parent, AppContext& ctx) {
    wxPageSetupDialogData data(printData());
    auto s = LoadPageSetup(*ctx.ledger, nullptr);
    data.GetPrintData().SetOrientation(s.landscape ? wxLANDSCAPE : wxPORTRAIT);
    data.SetDefaultMinMargins(true);
    int mm = static_cast<int>(std::lround(s.margin() / 72.0 * 25.4));
    data.SetMarginTopLeft(wxPoint(mm, mm));
    data.SetMarginBottomRight(wxPoint(mm, mm));
    wxPageSetupDialog dlg(parent, &data);
    if (dlg.ShowModal() != wxID_OK) return;
    auto& out = dlg.GetPageSetupDialogData();
    printData() = out.GetPrintData();
    s.landscape = out.GetPrintData().GetOrientation() == wxLANDSCAPE;
    int m = out.GetMarginTopLeft().x;
    s.margins = m <= 11 ? tf::Margins::Narrow : m >= 22 ? tf::Margins::Wide : tf::Margins::Normal;
    SavePageSetup(*ctx.ledger, s);
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Page setup: %s, %s, %s margins.", paperName(), s.landscape ? "landscape" : "portrait",
                                                      wxString(tf::marginsLabel(s.margins)).BeforeFirst(' ').Lower()));
}

wxWindow* ShowForShot(wxWindow* parent, AppContext& ctx, const tf::TableDoc& doc, const wxString& what) {
    if (what == "print_preview") {
        auto* card = new PrintCard(parent, ctx, doc);
        card->ShowStatic();
        return card;
    }
    auto* card = new ExportCard(parent, ctx, &doc, Target::ViewCsv);
    card->dryRun = true;
    card->ShowStatic();
    return card;
}

}  // namespace exportui

// ================================================================ check printing

namespace checkui {

namespace {

// The checks queued for printing, each with a tick box. Up / Down move, Space ticks.
class CheckList : public wxWindow {
public:
    CheckList(wxWindow* parent, wxSize size) : wxWindow(parent, wxID_ANY, wxDefaultPosition, size, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(size);
        Bind(wxEVT_PAINT, &CheckList::OnPaint, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = (e.GetY() - kHead) / kRowH + top_;
            if (e.GetY() < kHead || i < 0 || i >= static_cast<int>(items_.size())) return;
            SetCurrent(i);
            if (e.GetX() < 36) Toggle(i);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int i = (e.GetY() - kHead) / kRowH + top_;
            if (i >= 0 && i < static_cast<int>(items_.size()) && e.GetX() >= 36) Toggle(i);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(items_.size());
            if (k == WXK_DOWN) { if (cur_ + 1 < n) SetCurrent(cur_ + 1); return; }
            if (k == WXK_UP) { if (cur_ > 0) SetCurrent(cur_ - 1); return; }
            if (k == WXK_SPACE) { if (cur_ >= 0) Toggle(cur_); return; }
            if (k == 'A' && e.ControlDown()) {
                bool all = std::all_of(on_.begin(), on_.end(), [](bool b) { return b; });
                for (auto&& b : on_) b = !all;
                Refresh();
                if (onToggle) onToggle();
                return;
            }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Checks to print");
            auto& it = items_[static_cast<size_t>(id - 1)];
            return theme::date(it.date) + " " + theme::u8(it.payee) + " " + theme::money(it.amount);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_CHECKBUTTON; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_FOCUSABLE | wxACC_STATE_SYSTEM_SELECTABLE;
            if (on_[static_cast<size_t>(id - 1)]) s |= wxACC_STATE_SYSTEM_CHECKED;
            if (id - 1 == cur_) s |= wxACC_STATE_SYSTEM_SELECTED;
            return s;
        };
        acc->action = [this](int id) { if (id > 0) Toggle(id - 1); };
        acc->actionName = [](int) { return wxString("Toggle"); };
        acc->rect = [this](int id) { return id == 0 ? GetClientRect() : wxRect(0, kHead + (id - 1 - top_) * kRowH, GetClientSize().x, kRowH); };
        acc->focusedChild = [this] { return HasFocus() && cur_ >= 0 ? cur_ + 1 : 0; };
        SetAccessible(acc);
    }
    std::function<void()> onToggle, onCurrent;
    void SetItems(const std::vector<tf::CheckItem>& items) {
        items_ = items;
        on_.assign(items_.size(), true);
        cur_ = items_.empty() ? -1 : 0;
        top_ = 0;
        Refresh();
    }
    std::vector<int> Ticked() const {
        std::vector<int> v;
        for (size_t i = 0; i < on_.size(); ++i)
            if (on_[i]) v.push_back(static_cast<int>(i));
        return v;
    }
    int Current() const { return cur_; }

private:
    static constexpr int kRowH = 34, kHead = 28;
    void SetCurrent(int i) {
        cur_ = i;
        int vis = (GetClientSize().y - kHead) / kRowH;
        if (cur_ < top_) top_ = cur_;
        if (cur_ >= top_ + vis) top_ = cur_ - vis + 1;
        Refresh();
        if (onCurrent) onCurrent();
        if (HasFocus()) ::NotifyWinEvent(EVENT_OBJECT_FOCUS, static_cast<HWND>(GetHWND()), OBJID_CLIENT, cur_ + 1);
    }
    void Toggle(int i) {
        on_[static_cast<size_t>(i)] = !on_[static_cast<size_t>(i)];
        Refresh();
        if (onToggle) onToggle();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        wxRect r = GetClientRect();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        theme::fillRoundRect(dc, r, theme::kRadius, c.surface, HasFocus() && theme::focusRings() ? c.accent : c.borderStrong);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int amtR = r.width - 14;
        dc.DrawText("DATE", 40, 8);
        dc.DrawText("PAYEE", 132, 8);
        theme::drawTextRight(dc, "AMOUNT", amtR, 8);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, kHead - 1, r.width - 1, kHead - 1);
        int y = kHead;
        for (int i = top_; i < static_cast<int>(items_.size()) && y + kRowH <= r.height; ++i) {
            auto& it = items_[static_cast<size_t>(i)];
            if (i == cur_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(HasFocus() ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(1, y, r.width - 2, kRowH);
            }
            wxRect box(12, y + (kRowH - 16) / 2, 16, 16);
            bool on = on_[static_cast<size_t>(i)];
            theme::fillRoundRect(dc, box, 3, on ? c.accent : c.surface, on ? c.accent : c.borderStrong);
            if (on) {
                dc.SetPen(wxPen(*wxWHITE, 2));
                dc.DrawLine(box.x + 4, box.y + 8, box.x + 7, box.y + 11);
                dc.DrawLine(box.x + 7, box.y + 11, box.x + 12, box.y + 5);
            }
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(on ? c.text : c.textMuted);
            int ty = y + (kRowH - dc.GetTextExtent("Ag").y) / 2;
            dc.DrawText(theme::date(it.date), 40, ty);
            theme::drawTextEllipsized(dc, theme::u8(it.payee), 132, ty, amtR - 132 - 90);
            dc.SetFont(theme::font(Font::NumericBold));
            theme::drawTextRight(dc, theme::money(it.amount), amtR, ty);
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
            dc.DrawLine(1, y + kRowH - 1, r.width - 1, y + kRowH - 1);
            y += kRowH;
        }
        if (items_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(L"No checks to print. Type “Print” as the number of a payment.", 14, kHead + 10);
        }
    }
    std::vector<tf::CheckItem> items_;
    std::vector<bool> on_;
    int cur_ = -1, top_ = 0;
};

class ConfirmCard : public ModalCard {
public:
    ConfirmCard(wxWindow* parent, int first, int last, const wxString& where)
        : ModalCard(parent, "Did the checks print correctly?",
                    (first == last ? wxString::Format("Check %d", first) : wxString::Format(L"Checks %d\x2013%d", first, last)) + " on " + where, 520),
          first_(first), last_(last) {
        auto& c = colors();
        auto* B = Body();
        auto* note = B->AddNote(L"When they all came out right, choose Done: the checks get their numbers. If one misprinted, enter its number: it and the "
                                L"checks after it stay marked “Print”, so you can print them again on new checks.",
                                c.textMuted);
        note->SetFont(theme::font(Font::Body));
        note->Wrap(460);
        Content()->Add(note, 0, wxBOTTOM, 14);
        auto* rowS = new wxBoxSizer(wxHORIZONTAL);
        rowS->Add(B->AddLabel("First &misprinted check", true), 0, wxALIGN_CENTER_VERTICAL);
        bad_ = B->AddText({}, 0, "none");
        bad_->SetName("First misprinted check");
        bad_->SetMinSize(wxSize(110, -1));
        rowS->Add(bad_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        Content()->Add(rowS, 0);
        err_ = B->AddNote({}, c.negative);
        Content()->Add(err_, 0, wxTOP, 4);
        auto* keep = new FlatButton(B, L"None printed", ButtonStyle::Secondary);
        keep->SetAccessibleName("None printed: keep them all marked Print");
        keep->onClick = [this] {
            reprintFrom_ = first_;
            Accept();
        };
        auto* done = new FlatButton(B, "Done", ButtonStyle::Primary);
        done->SetAccessibleName("Done: all printed correctly (Enter)");
        done->onClick = [this] { Submit(); };
        FooterRight()->Add(keep, 0);
        FooterRight()->Add(done, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = bad_;
        Finish();
    }
    // first number that needs reprinting (last + 1 when all printed)
    int ReprintFrom() const { return reprintFrom_; }

private:
    void Submit() {
        wxString v = bad_->GetValue().Strip(wxString::both);
        if (v.empty()) {
            reprintFrom_ = last_ + 1;
            Accept();
            return;
        }
        long n = 0;
        if (!v.ToLong(&n) || n < first_ || n > last_) {
            err_->SetLabel(wxString::Format(L"Enter a number from %d to %d, or leave it empty when all printed.", first_, last_));
            Body()->SetError(bad_, true);
            Refit();
            return;
        }
        reprintFrom_ = static_cast<int>(n);
        Accept();
    }
    int first_, last_;
    int reprintFrom_ = 0;
    wxTextCtrl* bad_;
    wxStaticText* err_;
};

class CheckCard : public ModalCard {
public:
    CheckCard(wxWindow* parent, AppContext& ctx, tf::Id account) : ModalCard(parent, "Print checks", {}, 1180), ctx_(ctx) {
        auto& c = colors();
        auto& L = *ctx_.ledger;
        settings_ = tf::loadCheckSettings(L);
        for (auto& [id, n] : tf::accountsWithChecksToPrint(L)) accounts_.push_back(id);
        if (account != tf::kNoId && std::find(accounts_.begin(), accounts_.end(), account) == accounts_.end()) {
            auto* a = L.account(account);
            if (a && a->type == tf::AccountType::Asset) accounts_.insert(accounts_.begin(), account);
        }
        if (accounts_.empty()) {
            for (auto& a : L.accounts())
                if (a.kind == tf::AccountKind::Bank && !a.hidden) { accounts_.push_back(a.id); break; }
        }
        account_ = account != tf::kNoId ? account : (accounts_.empty() ? tf::kNoId : accounts_.front());
        auto* B = Body();
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* left = new wxBoxSizer(wxVERTICAL);
        auto grid = new wxFlexGridSizer(2, 10, 12);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s, true);
            l->SetMinSize(wxSize(138, -1));
            return l;
        };
        grid->Add(label("&From account"), 0, wxALIGN_CENTER_VERTICAL);
        acct_ = new PickerBox(B, "From account");
        std::vector<wxString> names;
        int sel = 0;
        for (size_t i = 0; i < accounts_.size(); ++i) {
            auto* a = L.account(accounts_[i]);
            names.push_back(a ? theme::u8(a->name) : wxString("?"));
            if (accounts_[i] == account_) sel = static_cast<int>(i);
        }
        acct_->SetItems(names, sel);
        acct_->onChange = [this](int i) {
            account_ = accounts_[static_cast<size_t>(i)];
            LoadAccount();
        };
        grid->Add(acct_, 1, wxEXPAND);
        left->Add(grid, 0, wxEXPAND | wxBOTTOM, 12);
        list_ = new CheckList(B, wxSize(-1, 28 + 34 * 4 + 2));
        list_->onToggle = [this] { Update(); };
        list_->onCurrent = [this] { LoadAddress(); };
        left->Add(list_, 0, wxEXPAND | wxBOTTOM, 14);

        auto* g2 = new wxFlexGridSizer(2, 10, 12);
        g2->AddGrowableCol(1, 1);
        g2->Add(label("First check &number"), 0, wxALIGN_CENTER_VERTICAL);
        auto* numRow = new wxBoxSizer(wxHORIZONTAL);
        first_ = B->AddText({});
        first_->SetName("First check number");
        first_->SetMinSize(wxSize(90, -1));
        first_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Update(); e.Skip(); });
        numRow->Add(first_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        range_ = B->AddNote({}, c.textMuted);
        range_->SetFont(theme::font(Font::Body));
        numRow->Add(range_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
        g2->Add(numRow, 1, wxEXPAND);
        g2->Add(label("Check &style"), 0, wxALIGN_CENTER_VERTICAL);
        style_ = new PickerBox(B, "Check style");
        style_->SetItems({tf::checkStyleLabel(tf::CheckStyle::Standard), tf::checkStyleLabel(tf::CheckStyle::Voucher)}, static_cast<int>(settings_.style));
        style_->onChange = [this](int i) {
            settings_.style = static_cast<tf::CheckStyle>(i);
            Update();
        };
        g2->Add(style_, 1, wxEXPAND);
        firstL_ = label("Checks on first &sheet");
        g2->Add(firstL_, 0, wxALIGN_CENTER_VERTICAL);
        sheet_ = new PickerBox(B, "Checks on first sheet");
        sheet_->SetItems({"3 (a full sheet)", "2 (one already used)", "1 (two already used)"}, 3 - std::clamp(settings_.firstPageChecks, 1, 3));
        sheet_->onChange = [this](int i) {
            settings_.firstPageChecks = 3 - i;
            Update();
        };
        g2->Add(sheet_, 1, wxEXPAND);
        g2->Add(label("P&rinter"), 0, wxALIGN_CENTER_VERTICAL);
        printers_ = installedPrinters(nullptr);
        printer_ = new PickerBox(B, "Printer");
        std::vector<wxString> items = printers_;
        if (items.empty()) items.push_back("(No printers installed)");
        printer_->SetItems(items, std::max(0, preferredPrinter(printers_, ctx_.screenshotMode)));
        g2->Add(printer_, 1, wxEXPAND);
        g2->Add(label("Payee &address"), 0, wxALIGN_TOP | wxTOP, 8);
        address_ = B->AddText({}, wxTE_MULTILINE | wxTE_NO_VSCROLL, "Street, city, state, ZIP");
        address_->SetName("Payee address");
        address_->SetMinSize(wxSize(-1, 58));
        address_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            int i = list_->Current();
            if (i >= 0 && i < static_cast<int>(items_.size())) items_[static_cast<size_t>(i)].address = theme::s8(address_->GetValue());
            addressDirty_ = true;
            preview_->Invalidate();
            e.Skip();
        });
        g2->Add(address_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        g2->Add(label("Alignment"), 0, wxALIGN_CENTER_VERTICAL);
        auto* al = new wxBoxSizer(wxHORIZONTAL);
        al->Add(B->AddLabel("Across", true), 0, wxALIGN_CENTER_VERTICAL);
        dx_ = B->AddText(wxString::Format("%.3f", settings_.offsetX));
        dx_->SetName("Alignment across (inches)");
        dx_->SetMinSize(wxSize(56, -1));
        al->Add(dx_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        al->Add(B->AddLabel("Down", true), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        dy_ = B->AddText(wxString::Format("%.3f", settings_.offsetY));
        dy_->SetName("Alignment down (inches)");
        dy_->SetMinSize(wxSize(56, -1));
        al->Add(dy_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        al->Add(B->AddLabel("in", true), 0, wxALIGN_CENTER_VERTICAL);
        for (auto* t : {dx_, dy_}) t->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { ReadOffsets(); e.Skip(); });
        g2->Add(al, 1);
        left->Add(g2, 0, wxEXPAND);
        status_ = B->AddNote({}, c.negative);
        left->Add(status_, 0, wxEXPAND | wxTOP, 4);
        left->AddStretchSpacer(1);
        auto* help = B->AddNote(L"A payment joins this list when its number is \u201CPrint\u201D. After printing you confirm (or name the first misprinted "
                                L"check); then the numbers are filled in, as one step Ctrl+Z undoes. Alignment offsets and addresses are remembered.",
                                c.textMuted);
        help->Wrap(460);
        left->Add(help, 0, wxEXPAND | wxTOP, 8);
        row->Add(left, 0, wxEXPAND);
        row->SetItemMinSize(static_cast<size_t>(0), wxSize(468, -1));

        auto* right = new wxBoxSizer(wxVERTICAL);
        auto* head = new wxBoxSizer(wxHORIZONTAL);
        auto* pl = B->AddLabel("Preview", true);
        pl->SetFont(theme::font(Font::SmallBold));
        head->Add(pl, 0, wxALIGN_BOTTOM);
        head->AddStretchSpacer(1);
        sheetLbl_ = B->AddNote({}, c.textMuted);
        head->Add(sheetLbl_, 0, wxALIGN_BOTTOM);
        right->Add(head, 0, wxEXPAND | wxBOTTOM, 6);
        preview_ = new PagePreview(B, "Check preview", wxSize(600, 618));
        preview_->drawPage = [this](tf::Canvas& cv, int p) { DrawSheet(cv, p); };
        preview_->onChange = [this] { SyncSheet(); };
        preview_->FitWidth();
        right->Add(preview_, 1, wxEXPAND);
        row->Add(right, 1, wxEXPAND | wxLEFT, 26);
        Content()->Add(row, 1, wxEXPAND);

        auto* align = new FlatButton(B, L"Print alignment page\x2026", ButtonStyle::Ghost);
        align->SetAccessibleName("Print an alignment test page");
        align->onClick = [this] { PrintAlignment(); };
        FooterLeft()->Add(align, 0);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        pdf_ = new FlatButton(B, L"Save as PDF\x2026", ButtonStyle::Secondary);
        pdf_->SetAccessibleName("Save the checks as PDF");
        pdf_->onClick = [this] { Run(true); };
        go_ = new FlatButton(B, "Print checks", ButtonStyle::Primary);
        go_->onClick = [this] { Run(false); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(pdf_, 0, wxLEFT, 8);
        FooterRight()->Add(go_, 0, wxLEFT, 8);
        onAccept = [this] { Run(false); };
        initialFocus = first_;
        LoadAccount();
        Finish();
    }

private:
    void LoadAccount() {
        auto& L = *ctx_.ledger;
        items_ = tf::checksToPrint(L, account_);
        list_->SetItems(items_);
        first_->ChangeValue(wxString::Format("%d", tf::nextCheckNumber(L, account_)));
        LoadAddress();
        Update();
    }
    void LoadAddress() {
        int i = list_->Current();
        bool ok = i >= 0 && i < static_cast<int>(items_.size());
        address_->Enable(ok);
        address_->ChangeValue(ok ? theme::u8(items_[static_cast<size_t>(i)].address) : wxString());
        if (ok) address_->SetHint(wxString(L"Address for ") + theme::u8(items_[static_cast<size_t>(i)].payee) + " (saved for next time)");
    }
    void ReadOffsets() {
        double v = 0;
        if (dx_->GetValue().ToCDouble(&v) && std::abs(v) <= 2) settings_.offsetX = v;
        if (dy_->GetValue().ToCDouble(&v) && std::abs(v) <= 2) settings_.offsetY = v;
        preview_->Invalidate();
    }
    std::vector<tf::CheckItem> Selected() const {
        std::vector<tf::CheckItem> v;
        for (int i : list_->Ticked()) v.push_back(items_[static_cast<size_t>(i)]);
        return v;
    }
    int FirstNumber() const {
        long n = 0;
        return first_->GetValue().Strip(wxString::both).ToLong(&n) && n > 0 && n < 100000000 ? static_cast<int>(n) : 0;
    }
    void Update() {
        auto sel = Selected();
        tf::Money total;
        for (auto& it : sel) total += it.amount;
        auto* a = ctx_.ledger->account(account_);
        SetHeading("Print checks", (a ? theme::u8(a->name) : wxString()) + wxString(L"  \x00B7  ") +
                                       withCount(static_cast<int>(items_.size()), "check", "checks") + " to print" +
                                       (items_.empty() ? wxString() : wxString(L"  \x00B7  ") + theme::money(total, true) + " selected"));
        int first = FirstNumber();
        int n = static_cast<int>(sel.size());
        if (n == 0) range_->SetLabel("Tick the checks to print");
        else if (first == 0) range_->SetLabel("Enter a number");
        else if (n == 1) range_->SetLabel(wxString::Format("Check %d", first));
        else range_->SetLabel(wxString::Format(L"Checks %d\x2013%d", first, first + n - 1));
        bool std3 = settings_.style == tf::CheckStyle::Standard;
        firstL_->Enable(std3);
        sheet_->Enable(std3);
        go_->SetLabelText(n == 0 ? wxString("Print checks") : n == 1 ? wxString("Print 1 check") : wxString::Format("Print %d checks", n));
        go_->SetEnabledLook(n > 0 && first > 0);
        pdf_->SetEnabledLook(n > 0 && first > 0);
        pages_ = tf::checkPages(n, settings_);
        preview_->SetPages(std::max<int>(1, static_cast<int>(pages_.size())), tf::kCheckPageW, tf::kCheckPageH);
        preview_->Invalidate();
        SyncSheet();
        Body()->Layout();
        FooterRight()->Layout();
    }
    void SyncSheet() {
        int n = static_cast<int>(pages_.size());
        wxString s = wxString::Format("Sheet %d of %d", std::min(preview_->Page() + 1, std::max(1, n)), std::max(1, n));
        if (settings_.style == tf::CheckStyle::Standard && settings_.firstPageChecks < 3 && preview_->Page() == 0)
            s += wxString::Format(L" \x00B7 %d left on a used sheet, fed top edge first", settings_.firstPageChecks);
        else if (settings_.style == tf::CheckStyle::Voucher)
            s += L" \x00B7 check and two stubs";
        else
            s += L" \x00B7 3 checks to a sheet";
        sheetLbl_->SetLabel(s);
        Body()->Layout();
    }
    tf::CheckDraw How(bool stock) const {
        tf::CheckDraw how;
        how.stock = stock;
        auto* a = ctx_.ledger->account(account_);
        how.accountName = a ? a->name + (a->description.empty() ? std::string() : "  \xC2\xB7  " + a->description) : std::string();
        how.bookName = tf::bookDisplayName(*ctx_.ledger);
        return how;
    }
    void DrawSheet(tf::Canvas& cv, int p) {
        if (pages_.empty()) {
            cv.fillRect(0, 0, tf::kCheckPageW, tf::kCheckPageH, tf::ink::white);
            cv.textCenter(tf::kCheckPageW / 2, 140, "No checks selected", tf::Face::Regular, 14, tf::ink::faint);
            return;
        }
        if (p < 0 || p >= static_cast<int>(pages_.size())) return;
        auto sel = Selected();
        std::vector<const tf::CheckItem*> its;
        std::vector<std::string> nums;
        int first = FirstNumber();
        for (int i : pages_[static_cast<size_t>(p)]) {
            its.push_back(&sel[static_cast<size_t>(i)]);
            nums.push_back(first > 0 ? std::to_string(first + i) : std::string());
        }
        // a used sheet: the spent checks are gone (grey) below the ones left
        if (settings_.style == tf::CheckStyle::Standard && p == 0 && settings_.firstPageChecks < 3) {
            double used = tf::kCheckH * settings_.firstPageChecks;
            cv.fillRect(0, used, tf::kCheckPageW, tf::kCheckPageH - used, tf::Rgb{0xE6, 0xE8, 0xEE});
            cv.textCenter(tf::kCheckPageW / 2, used + 40, "(already used)", tf::Face::Oblique, 11, tf::ink::faint);
        }
        tf::drawCheckPage(cv, its, nums, p, settings_, How(true));
        if (settings_.style == tf::CheckStyle::Standard) {
            int cap = p == 0 ? settings_.firstPageChecks : 3;
            for (int slot = static_cast<int>(its.size()); slot < cap; ++slot) {
                double top = slot * tf::kCheckH;
                cv.fillRect(0.25 * 72, top + 0.12 * 72, 8.0 * 72, tf::kCheckH - 0.25 * 72, tf::Rgb{0xF4, 0xF8, 0xF6});
                cv.strokeRect(0.25 * 72, top + 0.12 * 72, 8.0 * 72, tf::kCheckH - 0.25 * 72, 0.8, tf::Rgb{0xC9, 0xD8, 0xD0});
                cv.textCenter(4.25 * 72, top + 1.8 * 72, "Left blank: stays on the sheet for next time", tf::Face::Oblique, 10, tf::Rgb{0x9C, 0xB3, 0xA8});
            }
        }
    }
    bool Validate(std::vector<tf::CheckItem>& sel, int& first) {
        sel = Selected();
        first = FirstNumber();
        status_->SetLabel({});
        if (sel.empty()) {
            status_->SetLabel("Tick at least one check.");
            return false;
        }
        for (auto& it : sel)
            if (auto why = tf::checkAmountProblem(it.amount); !why.empty()) {
                // never print words or figures for an impossible amount (a typo or a crafted book)
                status_->SetLabel(theme::u8("Check to " + (it.payee.empty() ? std::string("(no payee)") : it.payee) + " for " + it.amount.format() + ": " + why +
                                            " Untick it, or fix the amount in the register."));
                status_->Wrap(460);
                Body()->Layout();
                return false;
            }
        if (first == 0) {
            status_->SetLabel("Enter the number printed on the first check.");
            Body()->SetError(first_, true);
            first_->SetFocus();
            return false;
        }
        Body()->SetError(first_, false);
        return true;
    }
    void SaveSetup() {
        auto& L = *ctx_.ledger;
        tf::saveCheckSettings(L, settings_);
        if (addressDirty_)
            for (auto& it : items_) tf::setPayeeAddress(L, it.payee, it.address);
        addressDirty_ = false;
    }
    void Run(bool pdf) {
        std::vector<tf::CheckItem> sel;
        int first = 0;
        if (!Validate(sel, first)) return;
        wxString where;
        std::string writeNote;  // SafeWrite.h: e.g. another account's file replaced
        if (pdf) {
            wxString name = wxString::Format(sel.size() == 1 ? "Check %d" : "Checks %d-%d", first, first + static_cast<int>(sel.size()) - 1);
            wxFileDialog dlg(this, "Save checks as PDF", defaultExportDir(ctx_), name + ".pdf", "PDF (*.pdf)|*.pdf", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (dlg.ShowModal() != wxID_OK) return;
            try {
                writeNote = tf::writeFile(theme::s8(dlg.GetPath()), tf::checksPdf(sel, first, settings_, How(false)), tf::bookFiles(ctx_.ledger->path()));
            } catch (const std::exception& e) {
                status_->SetLabel(theme::u8(e.what()));
                return;
            }
            rememberExportDir(ctx_, dlg.GetPath());
            where = wxFileName(dlg.GetPath()).GetFullName();
        } else {
            if (printers_.empty()) {
                status_->SetLabel("No printer is installed. Save as PDF instead.");
                return;
            }
            wxString printer = printers_[static_cast<size_t>(std::max(0, printer_->Selection()))];
            CheckPrintout po(sel, first, settings_, How(false), false);
            bool cancelled = false;
            wxLogNull quiet;
            if (!runPrint(this, po, printer, false, false, &cancelled)) {
                if (!cancelled) status_->SetLabel("Printing failed. Check the printer, or save as PDF.");
                return;
            }
            where = printer;
        }
        SaveSetup();
        int last = first + static_cast<int>(sel.size()) - 1;
        ConfirmCard confirm(this, first, last, where);
        if (confirm.RunModal() != wxID_OK) return;
        int upTo = confirm.ReprintFrom();  // numbers below this printed fine
        std::vector<std::pair<tf::Id, std::string>> nums;
        for (size_t i = 0; i < sel.size(); ++i) {
            int n = first + static_cast<int>(i);
            if (n < upTo) nums.emplace_back(sel[i].txnId, std::to_string(n));
        }
        if (nums.empty()) {
            if (ctx_.setStatus)
                ctx_.setStatus(L"No checks numbered: they all stay marked “Print”." + (writeNote.empty() ? wxString() : "  " + theme::u8(writeNote)));
            Accept();
            return;
        }
        ctx_.run(tf::makeNumberChecks(nums));
        wxString done = nums.size() == 1 ? wxString::Format("Check %s", theme::u8(nums.front().second))
                                         : wxString::Format(L"Checks %s\x2013%s", theme::u8(nums.front().second), theme::u8(nums.back().second));
        int left = static_cast<int>(sel.size() - nums.size());
        if (ctx_.setStatus)
            ctx_.setStatus(done + L" numbered. " + (left > 0 ? wxString::Format(L"%d still marked “Print”. ", left) : wxString()) +
                           L"Ctrl+Z puts “Print” back." + (writeNote.empty() ? wxString() : "  " + theme::u8(writeNote)));
        Accept();
    }
    void PrintAlignment() {
        if (printers_.empty()) {
            wxFileDialog dlg(this, "Save alignment page as PDF", defaultExportDir(ctx_), "Check alignment.pdf", "PDF (*.pdf)|*.pdf", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (dlg.ShowModal() != wxID_OK) return;
            std::string note;
            try {
                note = tf::writeFile(theme::s8(dlg.GetPath()), tf::alignmentPdf(settings_, How(false)), tf::bookFiles(ctx_.ledger->path()));
            } catch (const std::exception& e) {
                status_->SetLabel(theme::u8(e.what()));
                return;
            }
            rememberExportDir(ctx_, dlg.GetPath());
            status_->SetForegroundColour(colors().textMuted);
            status_->SetLabel("Saved " + wxFileName(dlg.GetPath()).GetFullName() + (note.empty() ? wxString() : "  " + theme::u8(note)));
            status_->Wrap(460);
            Body()->Layout();
            return;
        }
        wxString printer = printers_[static_cast<size_t>(std::max(0, printer_->Selection()))];
        CheckPrintout po({}, 0, settings_, How(false), true);
        bool cancelled = false;
        wxLogNull quiet;
        if (runPrint(this, po, printer, false, false, &cancelled)) {
            tf::saveCheckSettings(*ctx_.ledger, settings_);
            status_->SetForegroundColour(colors().textMuted);
            status_->SetLabel(L"Alignment page sent. Hold it over a sheet of checks; adjust Across / Down by the gap (inches) and print again.");
            status_->Wrap(460);
            Body()->Layout();
        }
    }

    AppContext& ctx_;
    tf::CheckSettings settings_;
    std::vector<tf::Id> accounts_;
    tf::Id account_ = tf::kNoId;
    std::vector<tf::CheckItem> items_;
    std::vector<std::vector<int>> pages_;
    std::vector<wxString> printers_;
    bool addressDirty_ = false;
    PickerBox *acct_, *style_, *sheet_, *printer_;
    CheckList* list_;
    wxTextCtrl *first_, *address_, *dx_, *dy_;
    wxStaticText *range_, *firstL_, *status_, *sheetLbl_;
    PagePreview* preview_;
    FlatButton *go_, *pdf_;
};

}  // namespace

void PrintChecks(wxWindow* parent, AppContext& ctx, tf::Id account) {
    CheckCard card(parent, ctx, account);
    card.RunModal();
}

wxWindow* ShowForShot(wxWindow* parent, AppContext& ctx, tf::Id account) {
    auto* card = new CheckCard(parent, ctx, account);
    card->ShowStatic();
    return card;
}

void AddShotChecks(tf::Ledger& L) {
    auto* chk = L.findAccount("Assets:Checking");
    if (!chk) return;
    tf::Id acct = chk->id;
    if (!tf::checksToPrint(L, acct).empty()) return;
    auto cat = [&](const char* name) {
        if (auto* a = L.findAccount(name)) return a->id;
        return L.ensureAccount(name, tf::AccountType::Expense);
    };
    auto add = [&](const char* payee, int64_t cents, tf::Id category, const char* memo) {
        tf::Transaction t;
        t.date = tf::Date(20260930);
        t.num = tf::kToPrint;
        t.payee = payee;
        t.memo = memo;
        t.splits = {tf::Split{0, 0, acct, tf::Money(-cents)}, tf::Split{0, 0, category, tf::Money(cents)}};
        L.addTransaction(t);
    };
    add("ACME Plumbing", 123456, cat("Expenses:Housing:Repairs"), "Water heater replacement, inv. 4471");
    add("Pacific Power & Light", 8705, cat("Expenses:Utilities:Electric"), "Acct 220-5531-08");
    tf::setPayeeAddress(L, "ACME Plumbing", "1820 Industrial Way\nPortland, OR 97210");
    tf::setPayeeAddress(L, "Pacific Power & Light", "PO Box 4404\nPortland, OR 97208");
}

}  // namespace checkui
