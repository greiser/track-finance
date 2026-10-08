#include "views/ImportView.h"

#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

#include "QifImport.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;
using Kind = ImportView::Row::Kind;

namespace {
constexpr int kRowH = 28;        // review table row
constexpr int kColHeadH = 34;    // column header
constexpr int kSectionH = 30;    // section band ("New 1 ...")
constexpr int kFooterH = 40;     // totals / footnote
constexpr int kSummaryH = 90;    // summary strip
constexpr int kGapY = 14;

const wxString kDash = wxString(L"\x2013");
const wxString kArrow = wxString(L"\x2192");
const wxString kMinus = wxString(L"\x2212");
const wxString kDot = wxString(L"  \x00B7  ");

// "-1,234.56" -> U+2212 minus so negative amounts align and read as real numbers.
wxString amountText(tf::Money m, bool plus = false) {
    wxString s = theme::money(m.abs());
    if (m.cents < 0) return kMinus + s;
    if (plus && m.cents > 0) return "+" + s;
    return s;
}

const wxFont& metricFont() {
    static wxFont f = theme::font(Font::Title).Scaled(1.12f);
    return f;
}
const wxFont& capsFont() {
    static wxFont f = [] {
        wxFont x = theme::font(Font::SmallBold);
        x.SetPointSize(8);
        return x;
    }();
    return f;
}

// Hot zones recorded during paint, hit-tested on click / motion.
enum class Hot { Toggle, Section, Category, Account };
struct HotZone {
    wxRect r;
    Hot what;
    int item;      // plan item index (Toggle/Category) or section kind (Section)
};

// U+2713 check mark drawn as two anti-aliased strokes inside a box.
void drawCheckbox(wxDC& dc, const wxRect& box, int state /*0 off, 1 on, 2 mixed*/, bool enabled = true) {
    auto& c = colors();
    if (state == 0) {
        theme::fillRoundRect(dc, box, 4, c.surface, enabled ? c.borderStrong : c.border);
        return;
    }
    wxColour fill = enabled ? c.accent : theme::blend(c.accent, c.surface, 0.55);
    theme::fillRoundRect(dc, box, 4, fill);
    dc.SetPen(wxPen(c.accentText, 2));
    if (state == 2) {
        dc.DrawLine(box.x + 4, box.y + box.height / 2, box.GetRight() - 3, box.y + box.height / 2);
        return;
    }
    wxPoint pts[3] = {{box.x + 4, box.y + box.height / 2}, {box.x + 7, box.y + box.height - 5}, {box.GetRight() - 3, box.y + 4}};
    dc.DrawLines(3, pts);
}

wxString sectionTitle(Kind k) {
    switch (k) {
        case Kind::New: return "New";
        case Kind::Match: return "Matched to register";
        case Kind::Duplicate: return "Already imported";
        case Kind::Outstanding: return "In register, not on statement";
    }
    return {};
}
}  // namespace

class ImportCanvas : public wxScrolled<wxWindow> {
public:
    ImportCanvas(wxWindow* parent, ImportView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &ImportCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { OnMotion(e); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (hoverRow_ != -1) { hoverRow_ = -1; Refresh(); }
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { OnClick(e); });
    }
    void Update() {
        SetVirtualSize(-1, ContentHeight());
        Refresh();
    }

private:
    // Rows in display order, grouped by section.
    std::vector<std::pair<Kind, std::vector<int>>> Sections() const {
        std::vector<std::pair<Kind, std::vector<int>>> out;
        auto& rows = view_->Rows();
        for (Kind k : {Kind::New, Kind::Match, Kind::Duplicate, Kind::Outstanding}) {
            std::vector<int> idx;
            for (int i = 0; i < static_cast<int>(rows.size()); ++i)
                if (rows[i].kind == k) idx.push_back(i);
            if (!idx.empty()) out.push_back({k, idx});
        }
        return out;
    }
    int ContentHeight() const {
        if (view_->GetStage() != ImportView::Stage::PreviewOfx) return 400;
        auto secs = Sections();
        int h = (theme::kPadLarge - 4) + kSummaryH + kGapY + kColHeadH + kFooterH + 12;
        for (auto& s : secs) h += kSectionH + static_cast<int>(s.second.size()) * kRowH;
        return h;
    }

    const HotZone* HitTest(wxPoint p) const {
        for (auto& z : hot_)
            if (z.r.Contains(p)) return &z;
        return nullptr;
    }
    void OnMotion(wxMouseEvent& e) {
        wxPoint p = CalcUnscrolledPosition(e.GetPosition());
        int row = -1;
        for (auto& [r, idx] : rowRects_)
            if (r.Contains(p)) { row = idx; break; }
        const HotZone* hz = HitTest(p);
        bool pick = hz && hz->what == Hot::Account;
        if (pick != hoverPick_) { hoverPick_ = pick; Refresh(); }
        bool hand = hz != nullptr || (view_->GetStage() == ImportView::Stage::Empty && dropRect_.Contains(p));
        SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        if (row != hoverRow_) { hoverRow_ = row; Refresh(); }
    }
    void OnClick(wxMouseEvent& e) {
        wxPoint p = CalcUnscrolledPosition(e.GetPosition());
        if (view_->GetStage() == ImportView::Stage::Empty && dropRect_.Contains(p)) { view_->ChooseFile(); return; }
        const HotZone* z = HitTest(p);
        if (!z) return;
        HotZone hit = *z;  // the action rebuilds hot_
        wxPoint below = ClientToScreen(CalcScrolledPosition(wxPoint(hit.r.x, hit.r.GetBottom() + 2)));
        switch (hit.what) {
            case Hot::Toggle: view_->ToggleInclude(hit.item); break;
            case Hot::Section: {
                Kind k = static_cast<Kind>(hit.item);
                bool allOn = true;
                for (auto& r : view_->Rows())
                    if (r.kind == k && r.toggleable && !r.include) allOn = false;
                view_->SetSectionIncluded(k, !allOn);
                break;
            }
            case Hot::Category: view_->PickCategory(hit.item, below); break;
            case Hot::Account: view_->PickAccount(below); break;
        }
    }

    void Text(wxDC& dc, const wxString& s, int x, int y, const wxFont& f, const wxColour& col) {
        dc.SetFont(f);
        dc.SetTextForeground(col);
        dc.DrawText(s, x, y);
    }
    int TextW(wxDC& dc, const wxString& s, const wxFont& f) {
        dc.SetFont(f);
        return dc.GetTextExtent(s).x;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        hot_.clear();
        rowRects_.clear();
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = std::max(sz.x - theme::kPadLarge, 900);
        int top = theme::kPadLarge - 4;
        switch (view_->GetStage()) {
            case ImportView::Stage::Empty: PaintEmpty(dc, left, right, top); break;
            case ImportView::Stage::PreviewQif:
            case ImportView::Stage::Done: PaintResult(dc, left, right, top); break;
            case ImportView::Stage::PreviewOfx: PaintReview(dc, left, right, top); break;
        }
    }

    void PaintEmpty(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        dropRect_ = wxRect(left, top, right - left, 260);
        theme::fillRoundRect(dc, dropRect_, 10, c.surface, c.borderStrong);
        dc.SetPen(wxPen(c.borderStrong, 1, wxPENSTYLE_SHORT_DASH));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(dropRect_.Deflate(10), 8);
        wxString t1 = "Drop a bank file here";
        dc.SetFont(theme::font(Font::Big));
        auto s1 = dc.GetTextExtent(t1);
        Text(dc, t1, dropRect_.x + (dropRect_.width - s1.x) / 2, dropRect_.y + 80, theme::font(Font::Big), c.text);
        wxString t2 = "OFX / QFX statements are matched against your register; QIF files import whole books. Or click to choose a file.";
        dc.SetFont(theme::font(Font::Body));
        auto s2 = dc.GetTextExtent(t2);
        Text(dc, t2, dropRect_.x + (dropRect_.width - s2.x) / 2, dropRect_.y + 124, theme::font(Font::Body), c.textMuted);
    }

    void PaintResult(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        wxRect card(left, top, right - left, 120);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);
        bool done = view_->GetStage() == ImportView::Stage::Done;
        theme::fillRoundRect(dc, wxRect(card.x + 24, card.y + 30, 60, 60), 30, done ? c.positiveSoft : c.accentSoft);
        wxString glyph = done ? wxString(L"\x2713") : wxString(L"\x2193");
        dc.SetFont(theme::font(Font::Big));
        auto gs = dc.GetTextExtent(glyph);
        Text(dc, glyph, card.x + 54 - gs.x / 2, card.y + 60 - gs.y / 2, theme::font(Font::Big), done ? c.positive : c.accent);
        Text(dc, done ? "Import complete" : "Ready to import QIF", card.x + 104, card.y + 32, theme::font(Font::Title), c.text);
        Text(dc, view_->ResultText(), card.x + 104, card.y + 64, theme::font(Font::Body), c.textMuted);
    }

    // ---- OFX review ----
    void PaintSummary(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        auto& s = view_->Sum();
        theme::fillRoundRect(dc, r, 8, c.surface, c.border);
        const int cells = 4;
        int cw = r.width / cells;
        auto label = [&](int i, const wxString& t) { Text(dc, t.Upper(), r.x + i * cw + 20, r.y + 16, capsFont(), c.textMuted); };
        auto value = [&](int i, const wxString& t, const wxColour& col) { Text(dc, t, r.x + i * cw + 20, r.y + 29, metricFont(), col); };
        auto sub = [&](int i, const wxString& t, const wxColour& col) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(col);
            theme::drawTextEllipsized(dc, t, r.x + i * cw + 20, r.y + 64, cw - 36);
        };
        dc.SetPen(wxPen(c.border));
        for (int i = 1; i < cells; ++i) dc.DrawLine(r.x + i * cw, r.y + 16, r.x + i * cw, r.GetBottom() - 15);

        // 1. target account (picker)
        label(0, "Into account");
        wxString acct = s.accountName.empty() ? wxString("Choose account") : s.accountName;
        int aw = TextW(dc, acct, metricFont());
        wxRect pick(r.x + 12, r.y + 27, aw + 40, 34);
        if (hoverPick_) theme::fillRoundRect(dc, pick, 6, c.surfaceAlt);
        value(0, acct, s.accountRecognised ? c.text : c.warning);
        dc.SetPen(wxPen(c.textMuted, 1));
        int chx = r.x + 20 + aw + 10, chy = r.y + 45;
        wxPoint chev[3] = {{chx, chy - 2}, {chx + 4, chy + 2}, {chx + 8, chy - 2}};
        dc.DrawLines(3, chev);
        hot_.push_back({pick, Hot::Account, 0});
        sub(0, s.accountHow, s.accountRecognised ? c.textMuted : c.warning);

        // 2. statement balance
        label(1, "Statement balance");
        if (s.hasStmtBalance) {
            value(1, amountText(s.stmtBalance), c.text);
            sub(1, "Bank's ledger balance on " + theme::date(s.stmtDate), c.textMuted);
        } else {
            value(1, kDash, c.textFaint);
            sub(1, "Not in file", c.textMuted);
        }

        // 3. cleared after import vs statement
        label(2, "Cleared after import");
        tf::Money diff = s.stmtBalance - s.clearedAfter;
        bool ok = s.hasStmtBalance && diff.isZero();
        value(2, amountText(s.clearedAfter), ok ? c.positive : c.text);
        if (!s.hasStmtBalance)
            sub(2, "was " + amountText(s.clearedNow), c.textMuted);
        else if (ok)
            sub(2, wxString(L"\x2713 ") + "Equals statement " + kDash + " reconcile will balance", c.positive);
        else
            sub(2, "Differs from statement by " + amountText(diff), c.warning);

        // 4. register balance
        label(3, "Register balance");
        value(3, amountText(s.registerAfter), c.text);
        tf::Money delta = s.registerAfter - s.registerNow;
        wxString d = delta.isZero() ? wxString("unchanged") : amountText(delta, true);
        sub(3, "now " + amountText(s.registerNow) + "  " + kArrow + "  " + d + " from " +
                   wxString::Format("%d new", s.newIncluded),
            c.textMuted);
    }

    void PaintReview(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        auto& rows = view_->Rows();
        auto& s = view_->Sum();
        PaintSummary(dc, wxRect(left, top, right - left, kSummaryH));

        auto secs = Sections();
        int ty = top + kSummaryH + kGapY;
        int bodyH = kColHeadH + kFooterH;
        for (auto& sec : secs) bodyH += kSectionH + static_cast<int>(sec.second.size()) * kRowH;
        wxRect card(left, ty, right - left, bodyH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);

        // columns
        int w = card.width;
        int xChk = card.x + 18;
        int xDate = card.x + 50;
        int xPayee = card.x + 148;
        int xBank = xPayee + w * 19 / 100;
        int xCat = xBank + w * 24 / 100;
        int xMatch = xCat + w * 20 / 100;
        int xAmt = card.GetRight() - 20;
        int wPayee = xBank - xPayee - 16, wBank = xCat - xBank - 16, wCat = xMatch - xCat - 16, wMatch = xAmt - 110 - xMatch;

        // header
        int hy = ty + (kColHeadH - 12) / 2;
        {
            int on = 0, total = 0;
            for (auto& r : rows)
                if (r.toggleable) { ++total; on += r.include; }
            wxRect box(xChk, ty + (kColHeadH - 16) / 2, 16, 16);
            drawCheckbox(dc, box, on == 0 ? 0 : (on == total ? 1 : 2));
            // master toggle acts on New + Matched together
            hot_.push_back({box.Inflate(6), Hot::Section, -1});
        }
        auto head = [&](const wxString& t, int x) { Text(dc, t, x, hy, capsFont(), c.textMuted); };
        head("DATE", xDate);
        head("PAYEE", xPayee);
        head("BANK DESCRIPTION", xBank);
        head("CATEGORY", xCat);
        head("MATCH", xMatch);
        dc.SetFont(capsFont());
        dc.SetTextForeground(c.textMuted);
        theme::drawTextRight(dc, "AMOUNT", xAmt, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, ty + kColHeadH - 1, card.GetRight(), ty + kColHeadH - 1);

        int y = ty + kColHeadH;
        for (auto& [kind, idx] : secs) {
            // section band
            wxRect band(card.x + 1, y, card.width - 2, kSectionH);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(band);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(card.x, y + kSectionH - 1, card.GetRight(), y + kSectionH - 1);
            int toggleable = 0, on = 0;
            tf::Money subtotal;
            for (int i : idx) {
                if (rows[i].toggleable) { ++toggleable; on += rows[i].include; }
                if (rows[i].include || rows[i].kind == Kind::Outstanding || rows[i].kind == Kind::Duplicate) subtotal += rows[i].amount;
            }
            int bcy = y + kSectionH / 2;
            if (toggleable) {
                wxRect box(xChk, bcy - 8, 16, 16);
                drawCheckbox(dc, box, on == 0 ? 0 : (on == toggleable ? 1 : 2));
                hot_.push_back({box.Inflate(6), Hot::Section, static_cast<int>(kind)});
            }
            wxString title = sectionTitle(kind);
            const wxFont& tf = theme::font(Font::BodyBold);
            dc.SetFont(tf);
            int th = dc.GetTextExtent(title).y;
            Text(dc, title, xDate, bcy - th / 2, tf, c.text);
            int tx = xDate + TextW(dc, title, tf) + 8;
            // count badge
            wxString cnt = wxString::Format("%d", static_cast<int>(idx.size()));
            int cwid = TextW(dc, cnt, theme::font(Font::SmallBold)) + 14;
            wxColour badgeBg = kind == Kind::New ? c.accentSoft : c.border;
            wxColour badgeFg = kind == Kind::New ? c.accent : c.textMuted;
            theme::fillRoundRect(dc, wxRect(tx, bcy - 9, cwid, 18), 9, badgeBg);
            dc.SetFont(theme::font(Font::SmallBold));
            int ch = dc.GetTextExtent(cnt).y;
            Text(dc, cnt, tx + 7, bcy - ch / 2, theme::font(Font::SmallBold), badgeFg);
            tx += cwid + 14;
            wxString note;
            switch (kind) {
                case Kind::New: note = "Will be added to " + s.accountName + " as cleared. Check the category."; break;
                case Kind::Match: note = "Already in your register. Import stamps the bank ID and marks them cleared."; break;
                case Kind::Duplicate: note = "This file was imported before. Nothing to do."; break;
                case Kind::Outstanding: note = "Not cleared by the bank yet; stays uncleared and outstanding at reconcile."; break;
            }
            dc.SetFont(theme::font(Font::Small));
            int nh = dc.GetTextExtent(note).y;
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, note, tx, bcy - nh / 2, xMatch + wMatch - tx);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(c.text);
            int sh = dc.GetTextExtent("0").y;
            theme::drawTextRight(dc, amountText(subtotal), xAmt, bcy - sh / 2);
            y += kSectionH;

            for (size_t n = 0; n < idx.size(); ++n) {
                int i = idx[n];
                auto& r = rows[i];
                wxRect rr(card.x + 1, y, card.width - 2, kRowH);
                rowRects_.push_back({rr, i});
                if (hoverRow_ == i) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(c.rowHover));
                    dc.DrawRectangle(rr);
                }
                if (n > 0) {
                    dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                    dc.DrawLine(xDate, y, card.GetRight() - 1, y);
                }
                bool dim = r.toggleable && !r.include;
                wxColour txt = dim ? c.textFaint : c.text;
                wxColour mut = dim ? c.textFaint : c.textMuted;
                int cy = y + kRowH / 2;
                const wxFont& body = theme::font(Font::Body);
                dc.SetFont(body);
                int ry = cy - dc.GetTextExtent("Ag").y / 2;
                if (r.toggleable) {
                    wxRect box(xChk, cy - 8, 16, 16);
                    drawCheckbox(dc, box, r.include ? 1 : 0);
                    hot_.push_back({box.Inflate(6), Hot::Toggle, r.item});
                } else if (r.kind == Kind::Outstanding) {
                    dc.SetPen(wxPen(c.borderStrong, 1));
                    dc.SetBrush(*wxTRANSPARENT_BRUSH);
                    dc.DrawCircle(xChk + 8, cy, 5);
                }
                Text(dc, theme::date(r.date), xDate, ry, body, mut);
                dc.SetFont(r.kind == Kind::New ? theme::font(Font::BodyBold) : body);
                dc.SetTextForeground(txt);
                theme::drawTextEllipsized(dc, r.payee, xPayee, ry, wPayee);
                dc.SetFont(body);
                dc.SetTextForeground(mut);
                theme::drawTextEllipsized(dc, r.bank, xBank, ry, wBank);
                if (r.kind == Kind::New) {
                    // category picker pill
                    wxString cat = r.category.empty() ? wxString("Choose category") : r.category;
                    int cw = std::min(TextW(dc, cat, body) + 34, wCat);
                    wxRect pill(xCat - 8, cy - 12, cw, 24);
                    bool hov = hoverRow_ == i;
                    theme::fillRoundRect(dc, pill, 5, hov ? c.surface : c.surfaceAlt, hov ? c.borderStrong : c.border);
                    dc.SetFont(body);
                    dc.SetTextForeground(r.category.empty() ? c.warning : txt);
                    theme::drawTextEllipsized(dc, cat, xCat, ry, cw - 30);
                    dc.SetPen(wxPen(c.textMuted, 1));
                    int chx = pill.GetRight() - 15;
                    wxPoint chev[3] = {{chx, cy - 2}, {chx + 4, cy + 2}, {chx + 8, cy - 2}};
                    dc.DrawLines(3, chev);
                    hot_.push_back({pill, Hot::Category, r.item});
                } else {
                    dc.SetTextForeground(mut);
                    theme::drawTextEllipsized(dc, r.category, xCat, ry, wCat);
                }
                dc.SetTextForeground(r.kind == Kind::New ? (dim ? c.textFaint : c.accent) : (r.match == "Same day" ? c.textFaint : mut));
                dc.SetFont(theme::font(Font::Small));
                int sy = cy - dc.GetTextExtent("Ag").y / 2;
                theme::drawTextEllipsized(dc, r.match, xMatch, sy, wMatch);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(dim ? c.textFaint : (r.amount.cents > 0 ? c.positive : c.text));
                theme::drawTextRight(dc, amountText(r.amount), xAmt, ry);
                y += kRowH;
            }
        }

        // footer: what happens + totals of included items
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, y, card.GetRight(), y);
        int fcy = y + kFooterH / 2;
        dc.SetFont(theme::font(Font::Small));
        int fh = dc.GetTextExtent("Ag").y;
        dc.SetTextForeground(c.textMuted);
        auto& p = *view_->Plan();
        wxString foot = wxString::Format("%s  %s  %s", theme::date(p.stmt.start), kDash, theme::date(p.stmt.end)) + kDot +
                        "Matched on amount, date within 5 days and check number" + kDot +
                        "Nothing changes until you import; Ctrl+Z undoes it";
        theme::drawTextEllipsized(dc, foot, xChk, fcy - fh / 2, xMatch - xChk - 24);
        // totals: deposits / withdrawals / net, right aligned in amount column
        dc.SetFont(theme::font(Font::Numeric));
        int nh = dc.GetTextExtent("0").y;
        int x = xAmt;
        auto pair = [&](const wxString& lab, tf::Money m, const wxColour& col, bool bold) {
            wxString v = amountText(m, bold);
            const wxFont& vf = theme::font(bold ? Font::NumericBold : Font::Numeric);
            int vw = TextW(dc, v, vf);
            Text(dc, v, x - vw, fcy - nh / 2, vf, col);
            x -= vw + 6;
            int lw = TextW(dc, lab, theme::font(Font::Small));
            Text(dc, lab, x - lw, fcy - fh / 2, theme::font(Font::Small), c.textMuted);
            x -= lw + 22;
        };
        pair("Net", s.deposits + s.withdrawals, c.text, true);
        pair("Out", s.withdrawals, c.text, false);
        pair("In", s.deposits, c.positive, false);
    }

    ImportView* view_;
    AppContext& ctx_;
    wxRect dropRect_;
    std::vector<HotZone> hot_;
    std::vector<std::pair<wxRect, int>> rowRects_;
    int hoverRow_ = -1;
    bool hoverPick_ = false;
};

class ImportDropTarget : public wxFileDropTarget {
public:
    explicit ImportDropTarget(ImportView* v) : view_(v) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        return !files.empty() && view_->LoadFile(files[0]);
    }

private:
    ImportView* view_;
};

ImportView::ImportView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Import");
    choose_ = new FlatButton(header_, "Choose file...", ButtonStyle::Secondary);
    choose_->onClick = [this] { ChooseFile(); };
    import_ = new FlatButton(header_, "Import", ButtonStyle::Primary);
    import_->onClick = [this] { DoImport(); };
    reconcile_ = new FlatButton(header_, "Reconcile now", ButtonStyle::Primary);
    reconcile_->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, lastAccount_}); };
    header_->Right()->Add(choose_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(import_, 0, wxALIGN_CENTER_VERTICAL);
    header_->Right()->Add(reconcile_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new ImportCanvas(this, this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
    SetDropTarget(new ImportDropTarget(this));
    // Ctrl+Enter imports from anywhere in the view.
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if ((e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) && e.ControlDown() &&
            (stage_ == Stage::PreviewOfx || stage_ == Stage::PreviewQif)) {
            DoImport();
            return;
        }
        e.Skip();
    });
    UpdateChrome();
}

void ImportView::Reload() {
    if (stage_ == Stage::PreviewOfx && plan_) Replan(plan_->accountId);
    UpdateChrome();
}

int ImportView::IncludedCount() const {
    if (!plan_) return 0;
    int n = 0;
    for (auto& it : plan_->items) n += it.include && it.action != tf::OfxAction::Duplicate;
    return n;
}

wxString ImportView::CategoryLabel(tf::Id accountId) const {
    auto a = ctx_.ledger->account(accountId);
    if (!a) return {};
    wxString full = theme::u8(a->fullName);
    wxString rest = full.Contains(":") ? full.AfterFirst(':') : full;
    rest.Replace(":", wxString(L" \x203A "));
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return "Transfer " + kArrow + " " + rest;
    if (a->type == tf::AccountType::Income) return "Income " + wxString(L"\x203A ") + rest;
    return rest;
}

void ImportView::BuildModel() {
    rows_.clear();
    sum_ = Summary{};
    if (!plan_) return;
    auto& L = *ctx_.ledger;
    auto& db = L.db();
    const tf::Id acct = plan_->accountId;
    const auto& st = plan_->stmt;

    // ---- account + why it was chosen
    if (auto a = L.account(acct)) {
        sum_.accountName = theme::u8(a->name);
        wxString last4 = st.acctId.size() >= 4 ? theme::u8(st.acctId.substr(st.acctId.size() - 4)) : wxString();
        if (!st.acctId.empty() && a->ofxAcctId == st.acctId) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "remembered from last import";
            sum_.accountRecognised = true;
        } else if (!last4.empty() && a->description.find(theme::s8(last4)) != std::string::npos) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "matched by account number";
            sum_.accountRecognised = true;
        } else {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + " not recognised " + kDash + " check the account";
        }
    }

    sum_.stmtDate = st.ledgerBalanceDate.valid() ? st.ledgerBalanceDate : st.end;
    if (st.ledgerBalance) {
        sum_.hasStmtBalance = true;
        sum_.stmtBalance = *st.ledgerBalance;
    }
    const int through = sum_.stmtDate.valid() ? sum_.stmtDate.ymd : 99991231;

    // cleared balance as the reconcile session will compute it: reconciled (any date) + cleared through the statement date
    {
        auto q = db.prepare(
            "SELECT COALESCE(SUM(CASE WHEN s.state='y' OR (s.state='c' AND t.date<=?) THEN s.amount ELSE 0 END),0) "
            "FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=?");
        q.bindAll(through, acct);
        q.step();
        sum_.clearedNow = tf::Money(q.i64(0));
    }
    sum_.clearedAfter = sum_.clearedNow;
    sum_.registerNow = L.balance(acct, std::nullopt, false);
    sum_.registerAfter = sum_.registerNow;

    std::set<tf::Id> matchedSplits;
    for (int i = 0; i < static_cast<int>(plan_->items.size()); ++i) {
        auto& it = plan_->items[i];
        Row r;
        r.item = i;
        r.date = it.src.user.valid() ? it.src.user : it.src.posted;
        r.amount = it.src.amount;
        r.include = it.include;
        r.bank = theme::u8(it.src.name);
        switch (it.action) {
            case tf::OfxAction::New: {
                r.kind = Kind::New;
                r.toggleable = true;
                r.payee = theme::u8(it.payee.empty() ? tf::cleanBankPayee(it.src.name) : it.payee);
                r.category = CategoryLabel(it.counterAccountId);
                r.match = it.src.checkNum.empty() ? wxString("No register match") : "No match for #" + theme::u8(it.src.checkNum);
                if (it.include) {
                    ++sum_.newIncluded;
                    sum_.registerAfter += it.src.amount;
                    if (r.date.ymd <= through) sum_.clearedAfter += it.src.amount;
                }
                break;
            }
            case tf::OfxAction::Match:
            case tf::OfxAction::Duplicate: {
                bool dup = it.action == tf::OfxAction::Duplicate;
                r.kind = dup ? Kind::Duplicate : Kind::Match;
                r.toggleable = !dup;
                if (!dup) matchedSplits.insert(it.matchedSplitId);
                // the register side of the match
                auto q = db.prepare("SELECT s.txn_id,s.state,t.date FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.id=?");
                q.bind(1, it.matchedSplitId);
                tf::Id tid = it.matchedTxnId;
                char state = 'n';
                tf::Date regDate;
                if (q.step()) {
                    tid = q.i64(0);
                    std::string sv = q.str(1);
                    state = sv.empty() ? 'n' : sv[0];
                    regDate = tf::Date(q.i32(2));
                }
                if (auto t = L.transaction(tid)) {
                    r.payee = theme::u8(t->payee);
                    std::vector<tf::Id> others;
                    for (auto& sp : t->splits)
                        if (sp.accountId != acct) others.push_back(sp.accountId);
                    r.category = others.size() == 1 ? CategoryLabel(others[0]) : wxString::Format("Split (%d)", static_cast<int>(others.size()));
                    wxString how;
                    int dist = 1 << 20;
                    for (tf::Date d : {it.src.posted, it.src.user})
                        if (d.valid() && regDate.valid()) dist = std::min(dist, std::abs(d.toDays() - regDate.toDays()));
                    if (!t->num.empty() && t->num == it.src.checkNum) how = "Check #" + theme::u8(t->num);
                    else if (dist == 0) how = "Same day";
                    else if (dist < (1 << 20)) how = wxString::Format("%d day%s apart", dist, dist == 1 ? "" : "s");
                    if (dup) how = "Already imported";
                    else if (state == 'c') how += ", already cleared";
                    r.match = how;
                }
                if (!dup && it.include && state == 'n' && regDate.ymd <= through) sum_.clearedAfter += it.src.amount;
                if (!dup && it.include) ++sum_.matchIncluded;
                break;
            }
        }
        if (it.include && it.action != tf::OfxAction::Duplicate) {
            if (it.src.amount.cents > 0) sum_.deposits += it.src.amount;
            else sum_.withdrawals += it.src.amount;
        }
        rows_.push_back(r);
    }
    std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) { return a.date.ymd < b.date.ymd; });

    // register items through the statement date that the bank did not report (outstanding)
    if (st.start.valid()) {
        auto q = db.prepare(
            "SELECT s.id,t.id,t.date,t.num,s.amount FROM splits s JOIN transactions t ON t.id=s.txn_id "
            "WHERE s.account_id=? AND s.state='n' AND t.date<=? ORDER BY t.date,t.id");
        q.bindAll(acct, through);
        while (q.step()) {
            tf::Id sid = q.i64(0);
            if (matchedSplits.count(sid)) continue;
            Row r;
            r.kind = Kind::Outstanding;
            r.date = tf::Date(q.i32(2));
            r.amount = tf::Money(q.i64(4));
            if (auto t = L.transaction(q.i64(1))) {
                r.payee = theme::u8(t->payee);
                std::vector<tf::Id> others;
                for (auto& sp : t->splits)
                    if (sp.accountId != acct) others.push_back(sp.accountId);
                r.category = others.size() == 1 ? CategoryLabel(others[0]) : wxString::Format("Split (%d)", static_cast<int>(others.size()));
            }
            std::string num = q.str(3);
            r.bank = kDash;
            tf::Date ref = st.end.valid() ? st.end : sum_.stmtDate;
            int age = ref.valid() ? ref.toDays() - r.date.toDays() : 0;
            r.match = (num.empty() ? wxString() : "#" + theme::u8(num) + ", ") + wxString::Format("%d days old", age);
            ++sum_.outstanding;
            sum_.outstandingSum += r.amount;
            rows_.push_back(r);
        }
    }
}

void ImportView::ChooseFile() {
    wxFileDialog dlg(this, "Import", ctx_.dataDir, "", "Statements and QIF (*.ofx;*.qfx;*.qif)|*.ofx;*.qfx;*.qif|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) LoadFile(dlg.GetPath());
}

bool ImportView::LoadFile(const wxString& path) {
    path_ = path;
    plan_.reset();
    stmts_.clear();
    wxString ext = wxFileName(path).GetExt().Lower();
    try {
        if (ext == "qif") {
            stage_ = Stage::PreviewQif;
            result_ = wxFileName(path).GetFullName() + ": accounts, categories and transfers will be created; this can be undone.";
        } else {
            stmts_ = tf::parseOfxFile(theme::s8(path));
            if (stmts_.empty()) throw std::runtime_error("No statement found in this file.");
            auto& st = stmts_.front();
            auto mapped = tf::findAccountForStatement(*ctx_.ledger, st);
            tf::Id acct = mapped ? *mapped : tf::kNoId;
            if (acct == tf::kNoId) {
                for (auto& a : ctx_.ledger->accounts())
                    if (a.kind == (st.creditCard ? tf::AccountKind::CreditCard : tf::AccountKind::Bank)) { acct = a.id; break; }
            }
            if (acct == tf::kNoId) {
                wxMessageBox("Create an account first (or import a QIF).", "Import", wxICON_INFORMATION, this);
                stage_ = Stage::Empty;
                UpdateChrome();
                return false;
            }
            plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, acct, st));
            TidyPayees();
            stage_ = Stage::PreviewOfx;
        }
    } catch (const std::exception& e) {
        wxMessageBox(theme::u8(e.what()), "Import failed", wxICON_ERROR, this);
        stage_ = Stage::Empty;
    }
    UpdateChrome();
    return stage_ != Stage::Empty;
}

void ImportView::Replan(tf::Id account) {
    if (stmts_.empty() || !plan_) return;
    plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, account, stmts_.front()));
    TidyPayees();
}

// Proposed payees are title-cased bank text ("Atm Fee Rebate"); restore common banking acronyms
// so what is shown (and imported) reads "ATM Fee Rebate".
void ImportView::TidyPayees() {
    if (!plan_) return;
    static const char* kAcronyms[] = {"ATM", "ACH", "POS", "PPD", "IRS", "USA", "LLC", "ATT", "CVS", "UPS", "DMV", "HOA"};
    for (auto& it : plan_->items) {
        if (it.action != tf::OfxAction::New || it.payee.empty()) continue;
        std::string out, word;
        auto flush = [&] {
            for (auto* a : kAcronyms) {
                if (word.size() != std::strlen(a)) continue;
                bool eq = true;
                for (size_t k = 0; k < word.size(); ++k) eq &= std::toupper(static_cast<unsigned char>(word[k])) == a[k];
                if (eq) { word = a; break; }
            }
            out += word;
            word.clear();
        };
        for (char ch : it.payee) {
            if (std::isalnum(static_cast<unsigned char>(ch))) word += ch;
            else { flush(); out += ch; }
        }
        flush();
        it.payee = out;
    }
}

void ImportView::ToggleInclude(int item) {
    if (!plan_ || item < 0 || item >= static_cast<int>(plan_->items.size())) return;
    auto& it = plan_->items[item];
    if (it.action == tf::OfxAction::Duplicate) return;
    it.include = !it.include;
    UpdateChrome();
}

void ImportView::SetSectionIncluded(Row::Kind kind, bool on) {
    if (!plan_) return;
    for (auto& it : plan_->items) {
        if (it.action == tf::OfxAction::Duplicate) continue;
        bool isNew = it.action == tf::OfxAction::New;
        if (static_cast<int>(kind) == -1 || (kind == Kind::New && isNew) || (kind == Kind::Match && !isNew)) it.include = on;
    }
    UpdateChrome();
}

void ImportView::PickCategory(int item, const wxPoint& screenPos) {
    if (!plan_ || item < 0 || item >= static_cast<int>(plan_->items.size())) return;
    auto& it = plan_->items[item];
    wxMenu menu;
    std::vector<tf::Id> ids;
    for (tf::AccountType type : {tf::AccountType::Expense, tf::AccountType::Income}) {
        if (!ids.empty()) menu.AppendSeparator();
        for (auto& a : ctx_.ledger->accounts()) {
            if (a.type != type || a.placeholder || a.hidden || a.parentId == tf::kNoId) continue;
            int id = 1000 + static_cast<int>(ids.size());
            menu.AppendCheckItem(id, CategoryLabel(a.id));
            if (a.id == it.counterAccountId) menu.Check(id, true);
            ids.push_back(a.id);
        }
    }
    int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screenPos));
    if (chosen >= 1000 && chosen < 1000 + static_cast<int>(ids.size())) {
        it.counterAccountId = ids[chosen - 1000];
        it.include = true;
        UpdateChrome();
    }
}

void ImportView::PickAccount(const wxPoint& screenPos) {
    if (!plan_) return;
    wxMenu menu;
    std::vector<tf::Id> ids;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        int id = 1000 + static_cast<int>(ids.size());
        menu.AppendCheckItem(id, theme::u8(a.name));
        if (a.id == plan_->accountId) menu.Check(id, true);
        ids.push_back(a.id);
    }
    int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screenPos));
    if (chosen >= 1000 && chosen < 1000 + static_cast<int>(ids.size())) {
        Replan(ids[chosen - 1000]);
        UpdateChrome();
    }
}

void ImportView::DoImport() {
    if (stage_ == Stage::PreviewOfx && plan_) {
        tf::OfxPlan plan = *plan_;
        tf::OfxApplyResult res;
        ctx_.run(tf::makeSnapshot("Import " + theme::s8(wxFileName(path_).GetFullName()),
                                  [&](tf::Ledger& l) { res = tf::applyOfxImport(l, plan); }));
        lastAccount_ = plan.accountId;
        auto a = ctx_.ledger->account(lastAccount_);
        result_ = wxString::Format("%d added, %d matched to existing, %d duplicates skipped into ", res.added, res.matched, res.duplicates) +
                  (a ? theme::u8(a->name) : wxString()) + ". Next: reconcile against the statement balance.";
        stage_ = Stage::Done;
        plan_.reset();
    } else if (stage_ == Stage::PreviewQif) {
        tf::QifImportResult res;
        std::string p = theme::s8(path_);
        ctx_.run(tf::makeSnapshot("Import QIF", [&](tf::Ledger& l) { res = tf::importQifFile(l, p); }));
        result_ = wxString::Format("%d transactions created (%d transfers paired), %d accounts, %d categories.", res.transactionsCreated,
                                   res.transfersPaired, res.accountsCreated, res.categoriesCreated);
        lastAccount_ = tf::kNoId;
        stage_ = Stage::Done;
    }
    UpdateChrome();
}

void ImportView::UpdateChrome() {
    bool ofx = stage_ == Stage::PreviewOfx;
    BuildModel();
    import_->Show(ofx || stage_ == Stage::PreviewQif);
    reconcile_->Show(stage_ == Stage::Done && lastAccount_ != tf::kNoId);
    choose_->SetLabelText(stage_ == Stage::Empty ? "Choose file..." : "Choose another file...");
    if (ofx && plan_) {
        int n = IncludedCount();
        import_->SetLabelText(n == 1 ? wxString("Import 1 transaction") : wxString::Format("Import %d transactions", n));
        import_->SetEnabledLook(n > 0);
        auto& st = plan_->stmt;
        header_->SetTitle("Review " + wxFileName(path_).GetFullName());
        wxString sub = wxString::Format("%d bank transactions", static_cast<int>(st.txns.size())) + kDot + theme::date(st.start) + " " + kDash + " " +
                       theme::date(st.end) + kDot + wxString::Format("%d new, %d matched, %d already imported", plan_->count(tf::OfxAction::New),
                                                                       plan_->count(tf::OfxAction::Match), plan_->count(tf::OfxAction::Duplicate));
        header_->SetSubtitle(sub);
    } else if (stage_ == Stage::PreviewQif) {
        import_->SetLabelText("Import");
        import_->SetEnabledLook(true);
        header_->SetTitle("Import " + wxFileName(path_).GetFullName());
        header_->SetSubtitle("Quicken Interchange Format");
    } else if (stage_ == Stage::Done) {
        header_->SetTitle("Import complete");
        header_->SetSubtitle(wxFileName(path_).GetFullName());
    } else {
        header_->SetTitle("Import");
        header_->SetSubtitle("OFX, QFX or QIF");
    }
    header_->Layout();
    canvas_->Update();
}

bool ImportView::ApplyState(const wxString& state) {
    if (state == "empty") {
        stage_ = Stage::Empty;
        plan_.reset();
        UpdateChrome();
        return true;
    }
    wxString sample = wxFileName(ctx_.dataDir, "checking_sep.ofx").GetFullPath();
    if (state.empty() || state == "default" || state == "preview") return LoadFile(sample);
    if (state == "done") return LoadFile(sample) && (DoImport(), true);
    return false;
}
