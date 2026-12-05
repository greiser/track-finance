#include "views/RegisterEntry.h"

#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <functional>
#include <map>

#include "Attach.h"
#include "CategoryDialogs.h"
#include "CategoryOps.h"
#include "Checks.h"
#include "Commands.h"
#include "DateField.h"
#include "Widgets.h"
#include "views/RegisterView.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kCardTop = 4;
constexpr int kFieldTop = 12;
constexpr int kFieldH = 30;
constexpr int kStripTop = 52;  // separator between field row and assist strip
constexpr int kStripH = 40;
constexpr int kCardH = kStripTop + kStripH - kCardTop;
constexpr int kPanelH = kCardTop + kCardH + 6;

constexpr int kShadow = 7;
constexpr int kPopHeaderH = 30;
constexpr int kPopFooterH = 32;
constexpr int kPopRow2 = 46;
constexpr int kPopRow1 = 30;
constexpr int kPopCreateH = 36;
constexpr int kPopListW = 330;
constexpr int kPopDetailW = 300;
constexpr int kHistRowH = 26;
constexpr int kMaxPayees = 6;
constexpr int kMaxCats = 9;
constexpr int kHistShown = 5;
constexpr int kImpactH = 92;

struct Match {
    int tier = -1;  // 4 prefix, 3 word start, 2 substring, 1 fuzzy, 0 empty query, -1 none
    std::vector<int> pos;
};

bool isSep(wxUniChar c) { return c == ' ' || c == '-' || c == ':' || c == '\'' || c == '&' || c == '(' || c == '/' || c == '.'; }

Match matchText(const wxString& text, const wxString& q) {
    Match m;
    if (q.empty()) {
        m.tier = 0;
        return m;
    }
    wxString t = text.Lower();
    auto fill = [&](size_t at) {
        for (size_t k = 0; k < q.length(); ++k) m.pos.push_back(static_cast<int>(at + k));
    };
    if (t.StartsWith(q)) {
        m.tier = 4;
        fill(0);
        return m;
    }
    for (size_t i = 1; i < t.length(); ++i) {
        if (isSep(t[i - 1]) && !isSep(t[i]) && t.compare(i, q.length(), q) == 0) {
            m.tier = 3;
            fill(i);
            return m;
        }
    }
    int at = t.Find(q);
    if (at != wxNOT_FOUND) {
        m.tier = 2;
        fill(static_cast<size_t>(at));
        return m;
    }
    if (q.length() >= 2) {
        // fuzzy (initials / word chunks): every query character in order, each one either
        // starting a word or directly following the previous matched character. "rcg" finds
        // "Rose City Climbing Gym" and "nwan" finds "Northwind Analytics", but scattered letters
        // ("atm" inside "Maple Court Apartments") are not a match.
        std::vector<int> p;
        std::function<bool(size_t, size_t)> rec = [&](size_t ti, size_t qi) -> bool {
            if (qi == q.length()) return true;
            for (size_t i = ti; i < t.length(); ++i) {
                if (t[i] != q[qi]) continue;
                bool wordStart = i == 0 || (isSep(t[i - 1]) && !isSep(t[i]));
                bool follows = !p.empty() && static_cast<size_t>(p.back()) + 1 == i;
                if (!wordStart && !follows) continue;
                p.push_back(static_cast<int>(i));
                if (rec(i + 1, qi + 1)) return true;
                p.pop_back();
            }
            return false;
        };
        if (rec(0, 0)) {
            m.tier = 1;
            m.pos = std::move(p);
        }
    }
    return m;
}

// Draws `s` with the characters at `hl` in semibold.
void drawHighlighted(wxDC& dc, const wxString& s, const std::vector<int>& hl, int x, int y, int maxW, const wxColour& col,
                     const wxColour& hlCol) {
    dc.SetFont(theme::font(Font::Body));
    if (hl.empty() || dc.GetTextExtent(s).x > maxW) {
        dc.SetTextForeground(col);
        theme::drawTextEllipsized(dc, s, x, y, maxW);
        return;
    }
    size_t i = 0;
    while (i < s.length()) {
        bool on = std::find(hl.begin(), hl.end(), static_cast<int>(i)) != hl.end();
        size_t j = i + 1;
        while (j < s.length() && (std::find(hl.begin(), hl.end(), static_cast<int>(j)) != hl.end()) == on) ++j;
        wxString part = s.Mid(i, j - i);
        dc.SetFont(theme::font(on ? Font::BodyBold : Font::Body));
        dc.SetTextForeground(on ? hlCol : col);
        dc.DrawText(part, x, y);
        x += dc.GetTextExtent(part).x;
        i = j;
    }
}

// Small key cap ("Tab") followed by nothing; returns the width drawn.
int drawKeycap(wxDC& dc, const wxString& key, int x, int cy) {
    auto& c = colors();
    dc.SetFont(theme::font(Font::Small));
    auto sz = dc.GetTextExtent(key);
    wxRect r(x, cy - 9, std::max(sz.x + 10, 20), 18);
    theme::fillRoundRect(dc, r, 4, c.surface, c.borderStrong);
    dc.SetPen(wxPen(c.borderStrong));
    dc.DrawLine(r.x + 3, r.GetBottom(), r.GetRight() - 2, r.GetBottom());
    dc.SetTextForeground(c.textMuted);
    dc.DrawText(key, r.x + (r.width - sz.x) / 2, cy - sz.y / 2 - 1);
    return r.width;
}

wxString upper(const wxString& s) { return theme::upper(s); }
}  // namespace

// ---------------------------------------------------------------- suggestion panel

// Overlay list shown under the payee / category field. It is a child of the register view (not a
// top-level popup) so it never takes focus from the text field and is part of window captures.
class EntrySuggestPopup : public wxWindow {
public:
    struct Item {
        wxString title;
        std::vector<int> hl;
        wxString sub;
        wxString right;
        wxColour rightColour;
        bool create = false;
        wxString createLabel;  // "New expense category" (default: "New payee")
        wxString createNote;   // muted, right-aligned: "in Expenses"
        wxString createMark = "+";
    };
    struct Detail {
        bool valid = false;
        std::vector<std::pair<wxString, wxString>> fills;
        wxString recentLabel, recentCount;
        struct Row {
            wxString date, text, amount;
            tf::Money value;
        };
        std::vector<Row> rows;
        wxString summary;
        // budget / balance effect of the previewed fill, shown under the list
        wxString impactTitle, impactLabel, impactNow, impactAfter, impactNote, impactChip;
        wxColour impactNowCol, impactAfterCol;
        // budget meter: funds = carried in + budgeted; spent so far; this entry (all >= 0)
        bool meter = false;
        tf::Money meterFunds, meterSpent, meterEntry;
    };

    std::function<void(int)> onAccept, onSel;
    std::function<void(tf::Money)> onPickAmount;

    explicit EntrySuggestPopup(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(10, 10), wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Hide();
        Bind(wxEVT_PAINT, &EntrySuggestPopup::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0 && r != sel_) {
                sel_ = r;
                if (onSel) onSel(sel_);
                Refresh();
            }
            int h = HistAt(e.GetPosition());
            if (h != histHover_) {
                histHover_ = h;
                SetCursor(wxCursor(h >= 0 || r >= 0 ? wxCURSOR_HAND : wxCURSOR_ARROW));
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            histHover_ = -1;
            Refresh();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) {
                if (onAccept) onAccept(r);
                return;
            }
            int h = HistAt(e.GetPosition());
            if (h >= 0 && onPickAmount) onPickAmount(detail_.rows[h].value);
        });
    }

    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }

    void Set(const wxString& header, const wxString& headerRight, std::vector<Item> items, bool twoLine, int sel,
             const wxString& hint) {
        header_ = header;
        headerRight_ = headerRight;
        items_ = std::move(items);
        twoLine_ = twoLine;
        sel_ = items_.empty() ? -1 : std::clamp(sel, 0, static_cast<int>(items_.size()) - 1);
        hint_ = hint;
        histHover_ = -1;
        Relayout();
    }
    void SetDetail(Detail d) {
        detail_ = std::move(d);
        Relayout();
    }
    int Sel() const { return sel_; }
    int Count() const { return static_cast<int>(items_.size()); }
    void MoveSel(int d) {
        if (items_.empty()) return;
        int n = static_cast<int>(items_.size());
        sel_ = ((sel_ < 0 ? 0 : sel_ + d) % n + n) % n;
        if (onSel) onSel(sel_);
        Refresh();
    }
    void Place(const wxPoint& topLeftOfCard, int maxBottom) {
        wxPoint p(topLeftOfCard.x - kShadow, topLeftOfCard.y - kShadow + 2);
        (void)maxBottom;
        SetPosition(p);
    }

private:
    int ListW() const { return twoLine_ ? kPopListW : kPopListW + 30; }
    int ImpactH() const { return detail_.meter ? kImpactH + 44 : kImpactH; }
    int RowH(int i) const { return items_[i].create ? kPopCreateH : (twoLine_ ? kPopRow2 : kPopRow1); }
    wxRect Card() const {
        auto sz = GetClientSize();
        return wxRect(kShadow, kShadow - 2, sz.x - 2 * kShadow, sz.y - 2 * kShadow);
    }

    void Relayout() {
        int listH = kPopHeaderH + 4;
        for (int i = 0; i < Count(); ++i) listH += RowH(i);
        listH += 6;
        if (detail_.valid && !detail_.impactTitle.empty()) listH += ImpactH();
        int w = ListW();
        int h = listH;
        if (detail_.valid) {
            w += kPopDetailW;
            int dh = 12 + 22 + 22 * static_cast<int>(detail_.fills.size()) + 10 + 24 +
                     kHistRowH * static_cast<int>(detail_.rows.size()) + 34;
            h = std::max(h, dh);
        }
        h += kPopFooterH;
        SetSize(wxSize(w + 2 * kShadow, h + 2 * kShadow));
        rowRects_.clear();
        auto card = Card();
        int y = card.y + kPopHeaderH + 2;
        for (int i = 0; i < Count(); ++i) {
            if (items_[i].create) y += 4;
            rowRects_.push_back(wxRect(card.x + 6, y, ListW() - 12, RowH(i) - (items_[i].create ? 4 : 0)));
            y += RowH(i) - (items_[i].create ? 4 : 0);
        }
        histRects_.clear();
        if (detail_.valid) {
            int dx = card.x + ListW();
            int dy = card.y + 12 + 22 + 22 * static_cast<int>(detail_.fills.size()) + 10 + 24;
            for (size_t k = 0; k < detail_.rows.size(); ++k)
                histRects_.push_back(wxRect(dx + 8, dy + static_cast<int>(k) * kHistRowH, kPopDetailW - 16, kHistRowH));
        }
        Refresh();
    }

    int RowAt(const wxPoint& p) const {
        for (size_t i = 0; i < rowRects_.size(); ++i)
            if (rowRects_[i].Contains(p)) return static_cast<int>(i);
        return -1;
    }
    int HistAt(const wxPoint& p) const {
        for (size_t i = 0; i < histRects_.size(); ++i)
            if (histRects_[i].Contains(p)) return static_cast<int>(i);
        return -1;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto card = Card();
        // soft drop shadow (the panel floats over white register rows)
        wxColour shade(0x1C, 0x22, 0x3A);
        for (int i = 0; i < kShadow; ++i) {
            wxRect r = card;
            r.Inflate(kShadow - i);
            r.Offset(0, 2);
            double a = 0.006 + 0.0115 * i;
            theme::fillRoundRect(dc, r, 8 + (kShadow - i), theme::blend(c.surface, shade, a));
        }
        theme::fillRoundRect(dc, card, 8, c.surface, c.borderStrong);

        // footer
        int fy = card.GetBottom() - kPopFooterH + 1;
        theme::fillRoundRect(dc, wxRect(card.x + 1, fy, card.width - 2, kPopFooterH - 1), 7, c.surfaceAlt);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(card.x + 1, fy, card.width - 2, 10);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x + 1, fy, card.GetRight(), fy);
        int fcy = fy + kPopFooterH / 2;
        int x = card.x + 14;
        auto keyGroup = [&](std::initializer_list<const wchar_t*> keys, const wxString& label) {
            for (auto* k : keys) x += drawKeycap(dc, k, x, fcy) + 4;
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            auto sz = dc.GetTextExtent(label);
            dc.DrawText(label, x + 2, fcy - sz.y / 2 - 1);
            x += sz.x + 18;
        };
        keyGroup({L"\x2191", L"\x2193"}, "Select");
        keyGroup({L"Tab", L"Enter"}, "Fill");
        keyGroup({L"Esc"}, "Close");
        if (!hint_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            auto sz = dc.GetTextExtent(hint_);
            dc.DrawText(hint_, card.GetRight() - 14 - sz.x, fcy - sz.y / 2 - 1);
        }

        // list header
        int lx = card.x + 16;
        int listRight = card.x + ListW();
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textFaint);
        dc.DrawText(header_, lx, card.y + 10);
        if (!headerRight_.empty()) theme::drawTextRight(dc, headerRight_, listRight - 16, card.y + 10);

        // rows
        for (int i = 0; i < Count(); ++i) {
            auto& it = items_[i];
            wxRect r = rowRects_[i];
            if (it.create && (i == 0 || !items_[i - 1].create)) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(card.x + 1, r.y - 3, listRight, r.y - 3);
            }
            bool sel = i == sel_;
            if (sel) {
                theme::fillRoundRect(dc, r, 6, c.accentSoft);
                theme::fillRoundRect(dc, wxRect(r.x, r.y + 6, 3, r.height - 12), 1, c.accent);
            }
            dc.SetFont(theme::font(Font::Body));
            int th = dc.GetTextExtent("Ag").y;
            if (it.create) {
                int ty = r.y + (r.height - th) / 2;
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.accent);
                dc.DrawText(it.createMark, r.x + 12, ty);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                wxString pre = (it.createLabel.empty() ? wxString("New payee") : it.createLabel) + "  ";
                dc.DrawText(pre, r.x + 30, ty);
                int px = r.x + 30 + dc.GetTextExtent(pre).x;
                int noteW = 0;
                if (!it.createNote.empty()) {
                    dc.SetFont(theme::font(Font::Small));
                    noteW = dc.GetTextExtent(it.createNote).x + 16;
                    dc.SetTextForeground(c.textFaint);
                    theme::drawTextRight(dc, it.createNote, r.GetRight() - 12, r.y + (r.height - dc.GetTextExtent("Ag").y) / 2);
                }
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.text);
                if (!it.title.empty())
                    theme::drawTextEllipsized(dc, wxString(L"\x201C") + it.title + wxString(L"\x201D"), px, ty, r.GetRight() - px - 8 - noteW);
                continue;
            }
            int rightW = 0;
            if (!it.right.empty()) {
                dc.SetFont(theme::font(Font::Numeric));
                rightW = dc.GetTextExtent(it.right).x + 16;
            }
            int ty = twoLine_ ? r.y + 6 : r.y + (r.height - th) / 2;
            drawHighlighted(dc, it.title, it.hl, r.x + 14, ty, r.width - 28 - rightW, c.text, sel ? c.accent : c.text);
            if (!it.right.empty()) {
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(it.rightColour.IsOk() ? it.rightColour : c.textMuted);
                theme::drawTextRight(dc, it.right, r.GetRight() - 12, ty);
            }
            if (twoLine_ && !it.sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextEllipsized(dc, it.sub, r.x + 14, r.y + 25, r.width - 28);
            }
        }
        if (items_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No matches", lx, card.y + kPopHeaderH + 10);
        }

        if (!detail_.valid) return;
        if (!detail_.impactTitle.empty()) {
            // effect block anchored to the bottom of the list column
            int by = fy - ImpactH();
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(card.x + 16, by, listRight - 16, by);
            int y = by + 12;
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(detail_.impactTitle, lx, y);
            y += 22;
            int rx = lx;
            auto run = [&](const wxString& t, Font f, const wxColour& col) {
                dc.SetFont(theme::font(f));
                dc.SetTextForeground(col);
                dc.DrawText(t, rx, y);
                rx += dc.GetTextExtent(t).x;
            };
            run(detail_.impactLabel + "  ", Font::Body, c.textMuted);
            run(detail_.impactNow, Font::NumericBold, detail_.impactNowCol.IsOk() ? detail_.impactNowCol : c.text);
            if (!detail_.impactAfter.empty()) {
                run(wxString(L"  \x2192  "), Font::Body, c.textFaint);
                run(detail_.impactAfter, Font::NumericBold, detail_.impactAfterCol.IsOk() ? detail_.impactAfterCol : c.text);
                run("  after", Font::Body, c.textMuted);
            }
            y += 24;
            rx = lx;
            if (detail_.meter) {
                // spent | this entry | left, as shares of the month's funds (carried in + budgeted)
                int bw = listRight - 16 - lx;
                wxRect bar(lx, y + 2, bw, 8);
                int64_t funds = std::max<int64_t>(detail_.meterFunds.cents, 0);
                int64_t used = detail_.meterSpent.cents + detail_.meterEntry.cents;
                int64_t scale = std::max<int64_t>({funds, used, 1});
                auto wOf = [&](int64_t v) { return static_cast<int>(std::max<int64_t>(v, 0) * bw / scale); };
                theme::fillRoundRect(dc, bar, 4, c.positiveSoft);
                int ws = wOf(detail_.meterSpent.cents);
                int we = wOf(detail_.meterEntry.cents);
                bool over = used > funds;
                if (ws > 0) theme::fillRoundRect(dc, wxRect(bar.x, bar.y, ws, bar.height), 4, c.textMuted);
                if (we > 0) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(over ? c.negative : c.accent));
                    dc.DrawRectangle(bar.x + ws, bar.y, std::min(we, bw - ws), bar.height);
                }
                if (over && funds > 0) {  // where the funds run out
                    int fx = bar.x + wOf(funds);
                    dc.SetPen(wxPen(c.text, 2));
                    dc.DrawLine(fx, bar.y - 3, fx, bar.GetBottom() + 3);
                }
                y += 18;
                int kx = lx;
                auto key = [&](const wxColour& col, const wxString& label, const wxString& val) {
                    theme::fillRoundRect(dc, wxRect(kx, y + 4, 8, 8), 2, col);
                    kx += 13;
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(c.textMuted);
                    dc.DrawText(label, kx, y);
                    kx += dc.GetTextExtent(label).x + 4;
                    dc.SetTextForeground(c.text);
                    dc.DrawText(val, kx, y);
                    kx += dc.GetTextExtent(val).x + 14;
                };
                tf::Money left = detail_.meterFunds - detail_.meterSpent - detail_.meterEntry;
                key(c.textMuted, "Spent", theme::money(detail_.meterSpent));
                key(over ? c.negative : c.accent, "This", theme::money(detail_.meterEntry));
                key(c.positiveSoft, left.cents < 0 ? "Short" : "Left", theme::money(left.abs()));
                y += 22;
            }
            if (!detail_.impactChip.empty()) {
                dc.SetFont(theme::font(Font::SmallBold));
                auto sz = dc.GetTextExtent(detail_.impactChip);
                wxRect cr(lx, y - 1, sz.x + 16, 20);
                theme::fillRoundRect(dc, cr, 10, c.negativeSoft);
                dc.SetTextForeground(c.negative);
                dc.DrawText(detail_.impactChip, cr.x + 8, cr.y + (20 - sz.y) / 2);
                rx = cr.GetRight() + 10;
            }
            if (!detail_.impactNote.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextEllipsized(dc, detail_.impactNote, rx, y + 1, listRight - 16 - rx);
            }
        }
        // detail pane
        int dx = listRight;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(dx, card.y + 1, dx, fy);
        int px = dx + 18, pr = card.GetRight() - 18;
        int y = card.y + 10;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textFaint);
        dc.DrawText("TAB FILLS", px, y);
        y += 24;
        for (auto& [label, value] : detail_.fills) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(label, px, y);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, value, px + 84, y, pr - px - 84);
            y += 22;
        }
        y += 10;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(px, y - 6, pr, y - 6);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textFaint);
        dc.DrawText(detail_.recentLabel, px, y + 2);
        dc.SetFont(theme::font(Font::Small));
        theme::drawTextRight(dc, detail_.recentCount, pr, y + 2);
        for (size_t k = 0; k < detail_.rows.size(); ++k) {
            auto& row = detail_.rows[k];
            wxRect r = histRects_[k];
            bool hov = static_cast<int>(k) == histHover_;
            if (hov) theme::fillRoundRect(dc, r, 5, c.accentSoft);
            dc.SetFont(theme::font(Font::Body));
            int ty = r.y + (r.height - dc.GetTextExtent("Ag").y) / 2;
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(row.date, px, ty);
            dc.SetFont(theme::font(Font::Numeric));
            int aw = dc.GetTextExtent(row.amount).x;
            dc.SetTextForeground(hov ? c.accent : (row.value.cents > 0 ? c.positive : c.text));
            theme::drawTextRight(dc, row.amount, pr, ty);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, row.text, px + 86, ty, pr - aw - 12 - (px + 86));
        }
        if (!detail_.summary.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            int sy = histRects_.empty() ? y + 26 : histRects_.back().GetBottom() + 8;
            dc.DrawText(detail_.summary, px, sy);
        }
    }

    wxString header_, headerRight_, hint_;
    std::vector<Item> items_;
    bool twoLine_ = true;
    int sel_ = -1, histHover_ = -1;
    Detail detail_;
    std::vector<wxRect> rowRects_, histRects_;
};

// ---------------------------------------------------------------- paperclip

// The entry row's paperclip, in the register's attachment column: a tab stop after the amounts.
class EntryClipButton : public wxWindow {
public:
    explicit EntryClipButton(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(34, 30), wxBORDER_NONE | wxWANTS_CHARS) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetCursor(wxCursor(wxCURSOR_HAND));
        SetToolTip("Attach a receipt (Ctrl+Shift+A). You can also drop files on the row or paste with Ctrl+Shift+V.");
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            auto sz = GetClientSize();
            bool focus = HasFocus() && theme::focusRings();
            wxColour fill = count > 0 ? c.accentSoft : hover_ ? c.surfaceAlt : c.surface;
            theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), 5, fill, focus || count > 0 ? c.accent : c.border);
            dc.SetFont(theme::fontAt(Font::Icon, 10));
            dc.SetTextForeground(count > 0 || hover_ ? c.accent : c.textMuted);
            wxString g(wchar_t(0xE723));
            auto gs = dc.GetTextExtent(g);
            dc.DrawText(g, (sz.x - gs.x) / 2 - (count > 0 ? 4 : 0), (sz.y - gs.y) / 2);
            if (count > 0) {
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.accent);
                dc.DrawText(wxString::Format("%d", count), sz.x / 2 + 4, (sz.y - dc.GetCharHeight()) / 2);
            }
        });
        Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { if (onClick) onClick(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if ((k == WXK_SPACE || k == WXK_RETURN || k == WXK_NUMPAD_ENTER) && !e.HasAnyModifiers()) {
                if (k != WXK_SPACE && onEnter) onEnter();
                else if (onClick) onClick();
                return;
            }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) {
            return count > 0 ? wxString::Format("Attach a receipt, %d file%s will be attached when saved", count, count == 1 ? "" : "s")
                             : wxString("Attach a receipt (Ctrl+Shift+A)");
        };
        acc->role = [](int) { return wxROLE_SYSTEM_PUSHBUTTON; };
        acc->action = [this](int) { if (onClick) onClick(); };
        SetAccessible(acc);
    }
    bool AcceptsFocusFromKeyboard() const override { return true; }
    std::function<void()> onClick, onEnter;
    int count = 0;

private:
    bool hover_ = false;
};

namespace {
class EntryDrop : public wxFileDropTarget {
public:
    explicit EntryDrop(RegisterEntryRow* r) : r_(r) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        r_->CallAfter([r = r_, files] { r->AddPending(files); });
        return true;
    }

private:
    RegisterEntryRow* r_;
};
}  // namespace

// ---------------------------------------------------------------- entry row

RegisterEntryRow::RegisterEntryRow(wxWindow* parent, RegisterView* view, AppContext& ctx)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kPanelH)), view_(view), ctx_(ctx) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(colors().appBg);
    SetMinSize(wxSize(-1, kPanelH));
    f_[FDate] = MakeField("mm/dd/yyyy");
    f_[FNum] = MakeField("Num");
    f_[FPayee] = MakeField("Payee");
    f_[FCat] = MakeField(catHint_);
    f_[FCat]->SetName("Category, or Transfer : an account to move money there");
    f_[FMemo] = MakeField("Memo");
    f_[FOut] = MakeField("", wxTE_RIGHT);
    f_[FIn] = MakeField("", wxTE_RIGHT);
    cancel_ = new FlatButton(this, "Cancel", ButtonStyle::Secondary);
    cancel_->onClick = [this] { Clear(); };
    save_ = new FlatButton(this, "Add", ButtonStyle::Primary);
    save_->onClick = [this] { Commit(); };
    clip_ = new EntryClipButton(this);
    clip_->MoveAfterInTabOrder(f_[FIn]);
    clip_->onClick = [this] { AttachClicked(); };
    clip_->onEnter = [this] { Commit(); };
    SetDropTarget(new EntryDrop(this));

    for (int i = 0; i < FCount; ++i) {
        auto* t = f_[i];
        t->Bind(wxEVT_CHAR_HOOK, [this, i](wxKeyEvent& e) { OnFieldKey(i, e); });
        t->Bind(wxEVT_SET_FOCUS, [this, i](wxFocusEvent& e) {
            focus_ = i;
            if (i == FCat) {
                UpdateAssist();  // says how to transfer while the field is empty
                ShowCategorySuggestions();
            } else if (i == FPayee && !f_[FPayee]->GetValue().empty() && editing_ == tf::kNoId) ShowPayeeSuggestions();
            else HidePopup();
            Refresh();
            e.Skip();
        });
        t->Bind(wxEVT_KILL_FOCUS, [this, i](wxFocusEvent& e) {
            if (focus_ == i) focus_ = -1;
            CallAfter([this] {
                if (focus_ != FPayee && focus_ != FCat) HidePopup();
                UpdateAssist();
                Refresh();
            });
            e.Skip();
        });
        t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Commit(); });
    }
    f_[FPayee]->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
        if (suppress_) return;
        ShowPayeeSuggestions();
    });
    f_[FCat]->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
        if (suppress_) return;
        ShowCategorySuggestions();
        UpdateAssist();
    });
    for (int i : {FDate, FOut, FIn})
        f_[i]->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            if (suppress_) return;
            UpdateAssist();
            Refresh();
        });
    // Date: +/- day, PgUp/PgDn month, T today, Alt+Down / F4 or the button for the calendar.
    // Attached after the key handlers above, so the open calendar gets Enter and Esc first.
    date_ = DateField::Attach(f_[FDate], ctx_);
    date_->anchorRect = [this] {
        wxRect r = FieldRect(FDate);
        return wxRect(ClientToScreen(r.GetPosition()), r.GetSize());
    };
    f_[FNum]->Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
        if (e.GetUnicodeKey() == '+' || e.GetUnicodeKey() == '=') {
            f_[FNum]->ChangeValue(NextCheckNumber());
            f_[FNum]->SetInsertionPointEnd();
            return;
        }
        e.Skip();
    });

    popup_ = new EntrySuggestPopup(parent);
    popup_->onSel = [this](int i) { OnSuggestSel(i); };
    popup_->onAccept = [this](int i) { AcceptSuggestion(i); };
    popup_->onPickAmount = [this](tf::Money m) {
        if (mode_ != Mode::Payee) return;
        AcceptSuggestion(popup_->Sel());
        suppress_ = true;
        f_[FOut]->ChangeValue(m.cents < 0 ? theme::money(-m) : wxString());
        f_[FIn]->ChangeValue(m.cents > 0 ? theme::money(m) : wxString());
        suppress_ = false;
        UpdateAssist();
        Refresh();
    };

    Bind(wxEVT_PAINT, &RegisterEntryRow::OnPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        Place();
        e.Skip();
    });
}

wxTextCtrl* RegisterEntryRow::MakeField(const wxString& hint, long style) {
    auto* t = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER | style);
    t->SetHint(hint);
    t->SetFont(theme::font(Font::Body));
    t->SetBackgroundColour(colors().surface);
    t->SetForegroundColour(colors().text);
    return t;
}

void RegisterEntryRow::Reset() {
    editing_ = tf::kNoId;
    budget_.reset();
    budgetKey_ = 0;
    BuildStats();
    Clear();
}

void RegisterEntryRow::Clear() {
    editing_ = tf::kNoId;
    pending_.clear();
    if (clip_) {
        clip_->count = 0;
        clip_->Refresh();
    }
    HidePopup();
    suppress_ = true;
    f_[FDate]->ChangeValue(theme::date(ctx_.screenshotMode ? ctx_.today : tf::Date::today()));
    for (int i : {FNum, FPayee, FCat, FMemo, FOut, FIn}) f_[i]->ChangeValue("");
    suppress_ = false;
    ghostPayee_ = -1;
    save_->SetLabelText("Add");
    UpdateGhosts();
    UpdateAssist();
    Place();
    Refresh();
}

void RegisterEntryRow::Load(const tf::Transaction& t) {
    HidePopup();
    editing_ = t.id;
    pending_.clear();
    if (clip_) {
        clip_->count = static_cast<int>(tf::attachmentsFor(*ctx_.ledger, t.id).size());
        clip_->Refresh();
    }
    editTxn_ = t;
    suppress_ = true;
    f_[FDate]->ChangeValue(theme::date(t.date));
    f_[FNum]->ChangeValue(theme::u8(t.num));
    f_[FPayee]->ChangeValue(theme::u8(t.payee));
    f_[FMemo]->ChangeValue(theme::u8(t.memo));
    tf::Money amt = t.amountFor(view_->AccountId());
    f_[FOut]->ChangeValue(amt.cents < 0 ? theme::money(-amt) : wxString());
    f_[FIn]->ChangeValue(amt.cents > 0 ? theme::money(amt) : wxString());
    tf::Id counter = tf::kNoId;
    for (auto& s : t.splits)
        if (s.accountId != view_->AccountId()) counter = s.accountId;
    f_[FCat]->ChangeValue(view_->CategoryLabel(counter));
    suppress_ = false;
    ghostPayee_ = -1;
    save_->SetLabelText("Save");
    UpdateGhosts();
    UpdateAssist();
    Place();
    f_[FPayee]->SetFocus();
    Refresh();
}

void RegisterEntryRow::Demo() {
    Clear();
    f_[FPayee]->SetFocus();
    f_[FPayee]->ChangeValue("ATM");
    f_[FPayee]->SetInsertionPointEnd();
    ShowPayeeSuggestions();
    // the view may still be laying out; place the list again once sizes settle
    CallAfter([this] {
        Place();
        Refresh();
    });
}

void RegisterEntryRow::DemoCalendar() {
    Clear();
    suppress_ = true;
    f_[FDate]->ChangeValue("09/24/2026");
    suppress_ = false;
    UpdateAssist();
    f_[FDate]->SetFocus();
    f_[FDate]->SetInsertionPointEnd();
    CallAfter([this] {
        Place();
        date_->OpenPopup();
        Refresh();
    });
}

void RegisterEntryRow::FocusPayee() { f_[FPayee]->SetFocus(); }

// ---------------------------------------------------------------- data

void RegisterEntryRow::BuildStats() {
    payees_.clear();
    categoryUse_.clear();
    std::map<wxString, size_t> byName;
    tf::Id acct = view_->AccountId();
    if (acct == tf::kNoId) return;
    for (auto& r : ctx_.ledger->registerRows(acct)) {  // oldest first
        if (r.splitCount == 2 && r.counterId != tf::kNoId) categoryUse_[r.counterId]++;
        if (r.payee.empty()) continue;
        wxString name = theme::u8(r.payee);
        wxString key = name.Lower();
        auto it = byName.find(key);
        if (it == byName.end()) {
            it = byName.emplace(key, payees_.size()).first;
            payees_.push_back(PayeeStats{});
            payees_.back().name = name;
        }
        auto& p = payees_[it->second];
        p.count++;
        p.lastDate = r.date;
        p.lastCounter = r.splitCount == 2 ? r.counterId : tf::kNoId;
        p.lastAmount = r.amount;
        p.lastMemo = theme::u8(r.memo);
        p.total += r.amount;
        p.absTotal += r.amount.abs();
        p.recent.push_back({r.date, r.amount, r.splitCount == 2 ? r.counterId : tf::kNoId, theme::u8(r.memo), r.splitCount});
        if (p.recent.size() > static_cast<size_t>(kHistShown)) p.recent.erase(p.recent.begin());
    }
    for (auto& p : payees_) std::reverse(p.recent.begin(), p.recent.end());
    // payees seen only in other accounts still complete (category from their last use)
    for (auto& s : ctx_.ledger->payees()) {
        wxString name = theme::u8(s);
        if (byName.count(name.Lower())) continue;
        PayeeStats p;
        p.name = name;
        if (auto c = ctx_.ledger->lastCounterAccountForPayee(s, acct)) p.lastCounter = *c;
        byName.emplace(name.Lower(), payees_.size());
        payees_.push_back(std::move(p));
    }
    balance_ = ctx_.ledger->balance(acct);
}

const tf::BudgetMonth* RegisterEntryRow::BudgetFor(int monthKey) {
    if (!budget_ || budgetKey_ != monthKey) {
        budget_ = tf::BudgetEngine(*ctx_.ledger).month(monthKey);
        budgetKey_ = monthKey;
    }
    return &*budget_;
}

tf::Date RegisterEntryRow::EntryDate() const {
    auto d = tf::Date::parse(theme::s8(f_[FDate]->GetValue()));
    if (d) return *d;
    return ctx_.screenshotMode ? ctx_.today : tf::Date::today();
}

wxString RegisterEntryRow::NextCheckNumber() const {
    return wxString::Format("%d", tf::nextCheckNumber(*ctx_.ledger, view_->AccountId()));  // as Print checks numbers them
}

std::optional<tf::Money> RegisterEntryRow::TypedAmount() const {
    tf::Money amt;
    bool any = false;
    auto outS = f_[FOut]->GetValue().Trim().Trim(false);
    auto inS = f_[FIn]->GetValue().Trim().Trim(false);
    if (!outS.empty()) {
        auto m = tf::Money::parse(theme::s8(outS));
        if (!m) return std::nullopt;
        amt -= *m;
        any = true;
    }
    if (!inS.empty()) {
        auto m = tf::Money::parse(theme::s8(inS));
        if (!m) return std::nullopt;
        amt += *m;
        any = true;
    }
    if (!any) return std::nullopt;
    return amt;
}

tf::Money RegisterEntryRow::PreviewAmount() const {
    if (auto a = TypedAmount()) return *a;
    bool emptyAmounts = f_[FOut]->GetValue().Trim().empty() && f_[FIn]->GetValue().Trim().empty();
    if (emptyAmounts && ghostPayee_ >= 0) return payees_[ghostPayee_].lastAmount;
    return tf::Money();
}

tf::Id RegisterEntryRow::PreviewCategory() const {
    auto typed = f_[FCat]->GetValue();
    if (!typed.Trim().empty()) return view_->CategoryFromLabel(typed);
    if (ghostPayee_ >= 0) return payees_[ghostPayee_].lastCounter;
    return tf::kNoId;
}

// ---------------------------------------------------------------- suggestions

// A memo is only carried forward when the payee's last two uses share it.
// A memo that only repeats the category name ("Cash" on a Cash withdrawal) adds nothing.
wxString RegisterEntryRow::RepeatMemo(const PayeeStats& p) const {
    if (p.recent.size() < 2 || p.recent[0].memo.empty() || p.recent[0].memo != p.recent[1].memo) return wxString();
    if (p.recent[0].counter != tf::kNoId && view_->CategoryLabel(p.recent[0].counter).AfterLast(':').CmpNoCase(p.recent[0].memo) == 0)
        return wxString();
    return p.recent[0].memo;
}

void RegisterEntryRow::ShowPayeeSuggestions(bool force) {
    if (editing_ != tf::kNoId && !force) {
        HidePopup();
        return;
    }
    wxString typed = f_[FPayee]->GetValue();
    wxString q = typed.Lower().Trim().Trim(false);
    if (q.empty() && !force) {
        HidePopup();
        return;
    }
    struct Cand {
        int idx;
        Match m;
    };
    std::vector<Cand> cands;
    bool exact = false;
    for (size_t j = 0; j < payees_.size(); ++j) {
        auto m = matchText(payees_[j].name, q);
        if (m.tier < 0) continue;
        if (payees_[j].name.Lower() == q) exact = true;
        cands.push_back({static_cast<int>(j), std::move(m)});
    }
    std::stable_sort(cands.begin(), cands.end(), [this](const Cand& a, const Cand& b) {
        if (a.m.tier != b.m.tier) return a.m.tier > b.m.tier;
        auto& pa = payees_[a.idx];
        auto& pb = payees_[b.idx];
        if (pa.count != pb.count) return pa.count > pb.count;
        return pa.lastDate > pb.lastDate;
    });
    if (cands.size() > static_cast<size_t>(kMaxPayees)) cands.resize(kMaxPayees);
    bool cc = view_->IsCreditCard();
    auto acct = ctx_.ledger->account(view_->AccountId());
    wxString acctName = acct ? theme::u8(acct->name) : wxString("this account");

    std::vector<EntrySuggestPopup::Item> items;
    shownPayees_.clear();
    for (auto& cd : cands) {
        auto& p = payees_[cd.idx];
        EntrySuggestPopup::Item it;
        it.title = p.name;
        it.hl = cd.m.pos;
        wxString cat = p.lastCounter != tf::kNoId ? view_->CategoryLabel(p.lastCounter) : wxString("Split");
        if (p.count > 0) {
            it.sub = cat + wxString(L"  \x00B7  ") + wxString::Format(p.count == 1 ? "1 time" : "%d times", p.count) +
                     wxString(L"  \x00B7  last ") + theme::date(p.lastDate);
            it.right = theme::money(p.lastAmount.abs());
            it.rightColour = p.lastAmount.cents > 0 ? colors().positive : colors().textMuted;
        } else {
            it.sub = (p.lastCounter != tf::kNoId ? cat + wxString(L"  \x00B7  ") : wxString()) + "not yet used in " + acctName;
        }
        items.push_back(std::move(it));
        shownPayees_.push_back(cd.idx);
    }
    if (!exact && !q.empty()) {
        EntrySuggestPopup::Item it;
        it.title = typed.Trim().Trim(false);
        it.create = true;
        items.push_back(std::move(it));
        shownPayees_.push_back(-1);
    }
    mode_ = Mode::Payee;
    (void)cc;
    popup_->Set("PAYEES", q.empty() ? wxString("MOST USED") : wxString(), std::move(items), true, 0,
                "Click a past amount to use it");
    OnSuggestSel(popup_->Sel());
    RepositionPopup();
    if (!popup_->IsShown()) popup_->Show();
    popup_->Raise();
}

void RegisterEntryRow::ShowCategorySuggestions() {
    if (focus_ != FCat && !f_[FCat]->HasFocus()) return;
    wxString q = f_[FCat]->GetValue().Lower().Trim().Trim(false);
    struct Cand {
        tf::Id id;
        wxString label;
        Match m;
    };
    std::vector<Cand> cands;
    for (auto& label : view_->CategoryChoices()) {
        auto m = matchText(label, q);
        if (m.tier < 0) continue;
        cands.push_back({view_->CategoryFromLabel(label), label, std::move(m)});
    }
    std::stable_sort(cands.begin(), cands.end(), [this](const Cand& a, const Cand& b) {
        if (a.m.tier != b.m.tier) return a.m.tier > b.m.tier;
        int ua = categoryUse_.count(a.id) ? categoryUse_.at(a.id) : 0;
        int ub = categoryUse_.count(b.id) ? categoryUse_.at(b.id) : 0;
        if (ua != ub) return ua > ub;
        return a.label.CmpNoCase(b.label) < 0;
    });
    if (cands.size() > static_cast<size_t>(kMaxCats)) cands.resize(kMaxCats);
    tf::Date d = EntryDate();
    const tf::BudgetMonth* bm = BudgetFor(d.monthKey());
    std::vector<EntrySuggestPopup::Item> items;
    shownCats_.clear();
    for (auto& cd : cands) {
        EntrySuggestPopup::Item it;
        it.title = cd.label;
        it.hl = cd.m.pos;
        if (auto a = ctx_.ledger->account(cd.id)) {
            if (a->type == tf::AccountType::Expense) {
                if (auto* line = bm->line(cd.id)) {
                    it.right = theme::money(line->available);
                    it.rightColour = theme::amountColour(line->available);
                }
            } else if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) {
                tf::Money b = ctx_.ledger->balance(cd.id);
                it.right = theme::money(b);
                it.rightColour = colors().textMuted;
            }
        }
        items.push_back(std::move(it));
        shownCats_.push_back(cd.id);
    }
    // Typed a category that does not exist: offer to create it right here (expense or income,
    // "Parent:Child" makes a subcategory, or open the form to pick the parent).
    wxString typedCat = f_[FCat]->GetValue().Strip(wxString::both);
    bool exact = false;
    for (auto& label : view_->CategoryChoices())
        if (label.CmpNoCase(typedCat) == 0) exact = true;
    if (!q.empty() && !exact && !typedCat.StartsWith("Transfer")) {
        wxString leaf = typedCat.AfterLast(':').Strip(wxString::both);
        wxString parentPath = typedCat.Contains(":") ? typedCat.BeforeLast(':').Strip(wxString::both) : wxString();
        bool deposit = !f_[FIn]->GetValue().Strip(wxString::both).empty() && f_[FOut]->GetValue().Strip(wxString::both).empty();
        auto where = [&](bool income) {
            if (parentPath.empty()) return wxString();  // top level: the label already says which kind
            wxString pp = parentPath;
            pp.Replace(":", wxString(L" \x203A "));
            return "in " + pp;
        };
        auto addCreate = [&](tf::Id code, const wxString& label, const wxString& note, const wxString& title, const wxString& mark = "+") {
            EntrySuggestPopup::Item it;
            it.create = true;
            it.title = title;
            it.createLabel = label;
            it.createNote = note;
            it.createMark = mark;
            items.push_back(std::move(it));
            shownCats_.push_back(code);
        };
        // The typed path may name a hidden category (hidden ones are not suggested above): offer to
        // show it again, first, instead of "New ... category" (which would only unhide it).
        tf::Id existing[2] = {tf::kNoId, tf::kNoId};  // [0] expense, [1] income
        bool hidden[2] = {false, false};
        for (int k = 0; k < 2; ++k) {
            existing[k] = tf::findCategoryPath(*ctx_.ledger, k ? tf::AccountType::Income : tf::AccountType::Expense, theme::s8(typedCat));
            for (auto* a = ctx_.ledger->account(existing[k]); a && a->parentId != tf::kNoId; a = ctx_.ledger->account(a->parentId))
                hidden[k] = hidden[k] || a->hidden;
        }
        auto offer = [&](bool income, bool unhide) {
            int k = income ? 1 : 0;
            if (unhide && hidden[k])
                addCreate(income ? kUnhideIncome : kUnhideExpense, "Unhide", income ? "hidden income category" : "hidden expense category",
                          view_->CategoryLabel(existing[k]), wxString());
            else if (!unhide && existing[k] == tf::kNoId)
                addCreate(income ? kCreateIncome : kCreateExpense, income ? "New income category" : "New expense category", where(income), leaf);
        };
        if (!leaf.empty()) {
            for (bool unhide : {true, false}) {
                offer(deposit, unhide);
                offer(!deposit, unhide);
            }
            addCreate(kCreateChoose, wxString(L"Choose type and parent\x2026"), "Ctrl+Enter", wxString());
        }
    }
    int firstSel = 0;
    if (cands.empty() && !shownCats_.empty()) firstSel = 0;
    mode_ = Mode::Category;
    wxString month = theme::u8(tf::monthKeyLabel(d.monthKey()));
    popup_->Set(q.empty() ? wxString("MOST USED CATEGORIES") : wxString("CATEGORIES"), "AVAILABLE " + upper(month).BeforeFirst(' '),
                std::move(items), false, firstSel, wxString());
    popup_->SetDetail({});
    RepositionPopup();
    if (!popup_->IsShown()) popup_->Show();
    popup_->Raise();
}

void RegisterEntryRow::HidePopup() {
    bool had = mode_ != Mode::None || ghostPayee_ >= 0;
    mode_ = Mode::None;
    if (popup_ && popup_->IsShown()) popup_->Hide();
    if (had) {
        ghostPayee_ = -1;
        UpdateGhosts();
        UpdateAssist();
    }
}

void RegisterEntryRow::RepositionPopup() {
    if (!popup_ || mode_ == Mode::None) return;
    wxRect r = FieldRect(mode_ == Mode::Payee ? FPayee : FCat);
    wxPoint scr = ClientToScreen(wxPoint(r.x - 2, r.GetBottom() + 6));
    popup_->Place(popup_->GetParent()->ScreenToClient(scr), popup_->GetParent()->GetClientSize().y);
}

void RegisterEntryRow::OnSuggestSel(int i) {
    if (mode_ != Mode::Payee) return;
    int idx = i >= 0 && i < static_cast<int>(shownPayees_.size()) ? shownPayees_[i] : -1;
    ghostPayee_ = idx;
    EntrySuggestPopup::Detail d;
    if (idx >= 0) {
        auto& p = payees_[idx];
        bool cc = view_->IsCreditCard();
        d.valid = true;
        if (p.lastCounter != tf::kNoId) d.fills.push_back({"Category", view_->CategoryLabel(p.lastCounter)});
        if (!p.lastAmount.isZero())
            d.fills.push_back({p.lastAmount.cents < 0 ? (cc ? "Charge" : "Payment") : (cc ? "Payment" : "Deposit"),
                               theme::money(p.lastAmount.abs())});
        if (!RepeatMemo(p).empty()) d.fills.push_back({"Memo", RepeatMemo(p)});
        if (d.fills.empty()) d.fills.push_back({"Payee", p.name});
        auto acct = ctx_.ledger->account(view_->AccountId());
        d.recentLabel = "RECENT IN " + upper(acct ? theme::u8(acct->name) : wxString("ACCOUNT"));
        if (p.count > 0) d.recentCount = wxString::Format("%d total", p.count);
        for (auto& h : p.recent) {
            wxString text = h.splits > 2 ? wxString::Format("Split (%d)", h.splits - 1) : view_->CategoryLabel(h.counter);
            if (!h.memo.empty() && h.memo != text) text = h.memo;
            d.rows.push_back({theme::date(h.date), text, theme::money(h.amount.abs()), h.amount});
        }
        if (p.count > 1) {
            tf::Money lo = p.recent.front().amount.abs(), hi = lo;
            for (auto& h : p.recent) {
                lo = std::min(lo, h.amount.abs());
                hi = std::max(hi, h.amount.abs());
            }
            // mean of the absolute amounts, rounded half up to the cent
            int64_t n = static_cast<int64_t>(p.count);
            tf::Money avg((p.absTotal.cents * 2 + n) / (2 * n));
            d.summary = wxString::Format("Average of %d  ", p.count) + theme::money(avg) +
                        wxString::Format(L"  \x00B7  last %d  ", static_cast<int>(p.recent.size())) + theme::money(lo) +
                        wxString(L" \x2013 ") + theme::money(hi);
        } else if (p.count == 0) {
            d.rows.clear();
            d.recentLabel = "NO HISTORY IN " + upper(acct ? theme::u8(acct->name) : wxString("ACCOUNT"));
        }
    }
    if (idx >= 0) {
        // what this fill would do to the category's budget (or the transfer account)
        auto& p = payees_[idx];
        tf::Id cat = !f_[FCat]->GetValue().Trim().empty() ? view_->CategoryFromLabel(f_[FCat]->GetValue()) : p.lastCounter;
        tf::Money amt = TypedAmount().value_or(p.lastAmount);
        const tf::Account* a = cat != tf::kNoId ? ctx_.ledger->account(cat) : nullptr;
        tf::Date dt = EntryDate();
        wxString month = theme::u8(tf::monthKeyLabel(dt.monthKey(), true));
        auto& c = colors();
        if (a && a->type == tf::AccountType::Expense) {
            if (auto* line = BudgetFor(dt.monthKey())->line(cat)) {
                d.impactTitle = upper(view_->CategoryLabel(cat)) + wxString(L"  \x00B7  ") + upper(month) + " BUDGET";
                d.impactLabel = "Available";
                d.impactNow = theme::money(line->available);
                d.impactNowCol = theme::amountColour(line->available);
                if (!amt.isZero()) {
                    tf::Money after = line->available + amt;
                    d.impactAfter = theme::money(after);
                    d.impactAfterCol = theme::amountColour(after);
                    if (after.cents < 0 && line->available.cents >= 0) d.impactChip = "OVERSPENDS BY " + theme::money(-after);
                    else if (after.cents < 0) d.impactChip = "ALREADY OVERSPENT";
                }
                // funds for the month = carried in + budgeted; available = funds - spent (BudgetEngine)
                d.meter = true;
                d.meterFunds = line->carryIn + line->assigned;
                d.meterSpent = -line->activity;
                d.meterEntry = -amt;
                d.impactNote = "Funds " + theme::money(d.meterFunds) + " = " +
                               (line->carryIn.isZero() ? wxString() : "carried in " + theme::money(line->carryIn) + " + ") + "budgeted " +
                               theme::money(line->assigned);
            }
        } else if (a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) {
            tf::Money b = ctx_.ledger->balance(cat);
            d.impactTitle = upper(theme::u8(a->name)) + " BALANCE";
            d.impactLabel = "Balance";
            d.impactNow = theme::money(b);
            d.impactNowCol = c.text;
            if (!amt.isZero()) d.impactAfter = theme::money(b - amt);
            d.impactNote = "Transfer between your accounts";
        }
    }
    popup_->SetDetail(std::move(d));
    UpdateGhosts();
    UpdateAssist();
    Refresh();
}

void RegisterEntryRow::AcceptSuggestion(int i) {
    if (mode_ == Mode::Payee) {
        int idx = i >= 0 && i < static_cast<int>(shownPayees_.size()) ? shownPayees_[i] : -1;
        suppress_ = true;
        if (idx < 0) {
            f_[FPayee]->ChangeValue(f_[FPayee]->GetValue().Trim().Trim(false));
            suppress_ = false;
            HidePopup();
            f_[FCat]->SetFocus();
            return;
        }
        auto& p = payees_[idx];
        f_[FPayee]->ChangeValue(p.name);
        if (f_[FCat]->GetValue().Trim().empty() && p.lastCounter != tf::kNoId)
            f_[FCat]->ChangeValue(view_->CategoryLabel(p.lastCounter));
        bool noAmount = f_[FOut]->GetValue().Trim().empty() && f_[FIn]->GetValue().Trim().empty();
        if (noAmount && !p.lastAmount.isZero()) {
            if (p.lastAmount.cents < 0) f_[FOut]->ChangeValue(theme::money(-p.lastAmount));
            else f_[FIn]->ChangeValue(theme::money(p.lastAmount));
        }
        if (f_[FMemo]->GetValue().empty() && !RepeatMemo(p).empty()) f_[FMemo]->ChangeValue(RepeatMemo(p));
        suppress_ = false;
        HidePopup();
        int target = !f_[FIn]->GetValue().empty() ? FIn : FOut;
        if (f_[FCat]->GetValue().Trim().empty()) target = FCat;
        f_[target]->SetFocus();
        f_[target]->SelectAll();
    } else if (mode_ == Mode::Category) {
        if (i < 0 || i >= static_cast<int>(shownCats_.size())) return;
        if (shownCats_[i] < 0) {
            CreateCategoryHere(shownCats_[i]);
            return;
        }
        suppress_ = true;
        f_[FCat]->ChangeValue(view_->CategoryLabel(shownCats_[i]));
        suppress_ = false;
        HidePopup();
        FocusAfterCategory(shownCats_[i]);
    }
    UpdateAssist();
    Refresh();
}

void RegisterEntryRow::UpdateGhosts() {
    auto& c = colors();
    wxColour ghostBg = theme::blend(c.surface, c.accentSoft, 0.55);
    bool cc = view_->IsCreditCard();
    (void)cc;
    auto setGhost = [&](int f, const wxString& ghost, const wxString& normalHint) {
        bool g = !ghost.empty() && f_[f]->GetValue().empty();
        f_[f]->SetHint(g ? ghost : normalHint);
        wxColour bg = g ? ghostBg : c.surface;
        if (f_[f]->GetBackgroundColour() != bg) {
            f_[f]->SetBackgroundColour(bg);
            f_[f]->Refresh();
        }
    };
    wxString gCat, gOut, gIn;
    if (ghostPayee_ >= 0) {
        auto& p = payees_[ghostPayee_];
        if (p.lastCounter != tf::kNoId) gCat = view_->CategoryLabel(p.lastCounter);
        bool emptyAmounts = f_[FOut]->GetValue().empty() && f_[FIn]->GetValue().empty();
        if (emptyAmounts && !p.lastAmount.isZero()) (p.lastAmount.cents < 0 ? gOut : gIn) = theme::money(p.lastAmount.abs());
    }
    setGhost(FCat, gCat, catHint_);
    setGhost(FMemo, ghostPayee_ >= 0 ? RepeatMemo(payees_[ghostPayee_]) : wxString(), "Memo");
    setGhost(FOut, gOut, "");
    setGhost(FIn, gIn, "");
}

void RegisterEntryRow::UpdateAssist() {
    auto& c = colors();
    assist_.clear();
    balanceAfter_.clear();
    if (view_->AccountId() == tf::kNoId) return;
    if (!pending_.empty()) {
        wxString what = pending_.size() == 1 ? theme::u8(pending_.front().a.name) : wxString::Format("%d FILES", static_cast<int>(pending_.size()));
        assist_.push_back({"ATTACHING " + theme::upper(what).Left(28), Font::SmallBold, c.accent, true, c.accentSoft});
    }
    tf::Money amt = PreviewAmount();
    tf::Id cat = PreviewCategory();
    bool ghost = ghostPayee_ >= 0 && (f_[FCat]->GetValue().Trim().empty() || !TypedAmount());
    if (!amt.isZero()) balanceAfter_ = theme::money(balance_ + amt);
    auto add = [&](const wxString& t, Font f, const wxColour& col) { assist_.push_back({t, f, col}); };
    auto chip = [&](const wxString& t, const wxColour& fg, const wxColour& bg) { assist_.push_back({t, Font::SmallBold, fg, true, bg}); };
    const tf::Account* a = cat != tf::kNoId ? ctx_.ledger->account(cat) : nullptr;
    if (!a) {
        if (RegisterView::IsTransferText(f_[FCat]->GetValue())) {
            add(f_[FCat]->GetValue().Trim(), Font::BodyBold, c.negative);
            add("  is not one of your open accounts; choose one from the list", Font::Body, c.textMuted);
        } else if (!f_[FCat]->GetValue().Trim().empty()) {
            add(f_[FCat]->GetValue().Trim(), Font::BodyBold, c.text);
            add("  is a new category; it will be created when you save", Font::Body, c.textMuted);
        } else if (focus_ == FCat) {
            // the one-entry transfer: an account in Category posts to both registers
            wxString example = "Transfer : Savings";
            for (auto& label : view_->CategoryChoices())
                if (label.StartsWith("Transfer : ")) { example = label; break; }
            add("Type a category, or an account to move money there: ", Font::Body, c.textMuted);
            add(example, Font::BodyBold, c.text);
            add(" (one entry in both registers; or use Transfer above)", Font::Body, c.textMuted);
        } else {
            add("Type a payee: ", Font::Body, c.textMuted);
            add("Tab", Font::BodyBold, c.text);
            add(" fills category and amount from its last use, ", Font::Body, c.textMuted);
            add("Enter", Font::BodyBold, c.text);
            add(" saves.", Font::Body, c.textMuted);
        }
        return;
    }
    if (ghost) chip("PREVIEW", c.accent, c.accentSoft);
    wxString arrow = wxString(L"   \x2192   ");
    wxString dot = wxString(L"   \x00B7   ");
    add(view_->CategoryLabel(cat), Font::BodyBold, c.text);
    tf::Date d = EntryDate();
    wxString month = theme::u8(tf::monthKeyLabel(d.monthKey(), true));
    if (a->type == tf::AccountType::Expense) {
        auto* line = BudgetFor(d.monthKey())->line(cat);
        if (!line) {
            add(dot + "not a budget category", Font::Body, c.textMuted);
            return;
        }
        add(dot + month + " budgeted ", Font::Body, c.textMuted);
        add(theme::money(line->assigned), Font::Numeric, c.text);
        add(dot + "spent ", Font::Body, c.textMuted);
        add(theme::money(-line->activity), Font::Numeric, c.text);
        add(dot + "available ", Font::Body, c.textMuted);
        add(theme::money(line->available), Font::NumericBold, theme::amountColour(line->available));
        if (!amt.isZero()) {
            tf::Money after = line->available + amt;
            add(arrow, Font::Body, c.textFaint);
            add(theme::money(after), Font::NumericBold, theme::amountColour(after));
            add(" after this", Font::Body, c.textMuted);
            if (after.cents < 0 && line->available.cents >= 0)
                chip("OVERSPENDS BY " + theme::money(-after), c.negative, c.negativeSoft);
            else if (after.cents < 0)
                chip("ALREADY OVERSPENT", c.negative, c.negativeSoft);
        }
    } else if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) {
        tf::Money b = ctx_.ledger->balance(cat);
        add(dot + "balance ", Font::Body, c.textMuted);
        add(theme::money(b), Font::Numeric, c.text);
        if (!amt.isZero()) {
            add(arrow, Font::Body, c.textFaint);
            add(theme::money(b - amt), Font::NumericBold, c.text);
            add(" after this transfer", Font::Body, c.textMuted);
        }
    } else if (a->type == tf::AccountType::Income) {
        auto acts = ctx_.ledger->activity(d.firstOfMonth(), d.lastOfMonth());
        tf::Money got = acts.count(cat) ? -acts.at(cat) : tf::Money();
        add(dot + month + " received ", Font::Body, c.textMuted);
        add(theme::money(got), Font::Numeric, c.positive);
    }
}

// ---------------------------------------------------------------- keyboard

void RegisterEntryRow::OnFieldKey(int field, wxKeyEvent& e) {
    int k = e.GetKeyCode();
    bool popupHere = popup_->IsShown() && ((field == FPayee && mode_ == Mode::Payee) || (field == FCat && mode_ == Mode::Category));
    if (k == WXK_ESCAPE) {
        if (popup_->IsShown()) HidePopup();
        else Clear();
        Refresh();
        return;
    }
    if (field == FCat && (k == WXK_RETURN || k == WXK_NUMPAD_ENTER) && e.ControlDown() &&
        !f_[FCat]->GetValue().Strip(wxString::both).empty() && view_->CategoryFromLabel(f_[FCat]->GetValue()) == tf::kNoId)
        return CreateCategoryHere(kCreateChoose);
    if (popupHere) {
        if (k == WXK_DOWN) return popup_->MoveSel(1);
        if (k == WXK_UP) return popup_->MoveSel(-1);
        if ((k == WXK_TAB && !e.ShiftDown()) || k == WXK_RETURN || k == WXK_NUMPAD_ENTER) {
            if (popup_->Sel() >= 0) return AcceptSuggestion(popup_->Sel());
        }
    }
    if (field == FPayee && k == WXK_DOWN && !popup_->IsShown()) return ShowPayeeSuggestions(true);
    e.Skip();
}

// ---------------------------------------------------------------- layout / paint

wxRect RegisterEntryRow::FieldRect(int f) const {
    static const int map[FCount] = {RegisterColumns::Date, RegisterColumns::Num,  RegisterColumns::Payee, RegisterColumns::Category,
                                    RegisterColumns::Memo, RegisterColumns::Out, RegisterColumns::In};
    auto& cols = view_->Columns();
    int col = map[f];
    return wxRect(cols.x[col] + 4, kFieldTop, cols.w[col] - 8, kFieldH);
}

void RegisterEntryRow::Place() {
    auto& cols = view_->Columns();
    for (int i = 0; i < FCount; ++i) {
        wxRect r = FieldRect(i);
        int h = f_[i]->GetBestSize().y;
        // the date box reaches closer to its edges, so the date clears the calendar button
        int leftInset = i == FDate ? 4 : 7, rightInset = i == FDate ? 1 : 7;
        f_[i]->SetSize(r.x + leftInset, r.y + (r.height - h) / 2, std::max(10, r.width - leftInset - rightInset), h);
    }
    {
        // the Category hint names the transfer when the field is wide enough
        int w = f_[FCat]->GetClientSize().x - 6;
        wxString fit = "Category";
        for (const wxString& h : {wxString("Category or Transfer : account"), wxString("Category or account")})
            if (f_[FCat]->GetTextExtent(h).x <= w) { fit = h; break; }
        if (fit != catHint_) {
            catHint_ = fit;
            UpdateGhosts();
        }
    }
    int by = kStripTop + (kStripH - 28) / 2;
    auto sb = save_->GetBestSize();
    int sw = std::max(sb.x, 76);
    int right = cols.right - 12;
    save_->SetSize(right - sw, by, sw, 28);
    auto cb = cancel_->GetBestSize();
    cancel_->SetSize(right - sw - 8 - cb.x, by, cb.x, 28);
    {
        int ax = cols.x[RegisterColumns::Attach], aw = cols.w[RegisterColumns::Attach];
        clip_->SetSize(ax + (aw - 34) / 2, kFieldTop, 34, kFieldH);
    }
    RepositionPopup();
}

void RegisterEntryRow::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(c.appBg));
    dc.Clear();
    auto& cols = view_->Columns();
    wxRect card(cols.left, kCardTop, cols.right - cols.left, kCardH);
    // card: white field row over a tinted assist strip
    wxColour stroke = editing_ != tf::kNoId ? c.accent : theme::blend(c.borderStrong, c.accent, 0.25);
    theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surfaceAlt, stroke);
    theme::fillRoundRect(dc, wxRect(card.x + 1, card.y + 1, card.width - 2, kStripTop - card.y + 6), theme::kRadius + 1, c.surface);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(c.surfaceAlt));
    dc.DrawRectangle(card.x + 1, kStripTop, card.width - 2, 8);
    dc.SetPen(wxPen(c.border));
    dc.DrawLine(card.x + 1, kStripTop, card.GetRight(), kStripTop);
    // left accent edge marks the row being entered
    theme::fillRoundRect(dc, wxRect(card.x, card.y + 10, 3, kFieldH + 2), 1, editing_ != tf::kNoId ? c.accent : c.accent);

    wxColour ghostBg = theme::blend(c.surface, c.accentSoft, 0.55);
    for (int i = 0; i < FCount; ++i) {
        wxRect r = FieldRect(i);
        bool focused = i == focus_;
        bool ghost = f_[i]->GetBackgroundColour() == ghostBg;
        if (focused) {
            wxRect halo = r;
            halo.Inflate(3);
            theme::fillRoundRect(dc, halo, 7, theme::blend(c.surface, c.accent, 0.16));
            theme::fillRoundRect(dc, r, 5, c.surface, c.accent);
        } else if (ghost) {
            theme::fillRoundRect(dc, r, 5, ghostBg, theme::blend(c.border, c.accent, 0.35));
        } else {
            theme::fillRoundRect(dc, r, 5, c.surface, c.border);
        }
    }
    // projected running balance, aligned with the register's balance column
    if (!balanceAfter_.empty()) {
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(c.textMuted);
        int bx = cols.x[RegisterColumns::Balance] + cols.w[RegisterColumns::Balance] - 12;
        int th = dc.GetTextExtent(balanceAfter_).y;
        theme::drawTextRight(dc, balanceAfter_, bx, kFieldTop + (kFieldH - th) / 2);
        int nw = dc.GetTextExtent(balanceAfter_).x;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        wxString lab = "after";
        auto sz = dc.GetTextExtent(lab);
        dc.DrawText(lab, bx - nw - 6 - sz.x, kFieldTop + (kFieldH - sz.y) / 2 + 1);
    }
    // assist strip (the suggestion list shows the same effect while it is open)
    if (popup_->IsShown()) return;
    int x = card.x + 16;
    int cy = kStripTop + kStripH / 2;
    int limit = cancel_->GetPosition().x - 16;
    for (auto& r : assist_) {
        dc.SetFont(theme::font(r.font));
        auto sz = dc.GetTextExtent(r.text);
        if (r.chip) {
            if (x + sz.x + 14 > limit) break;
            wxRect cr(x, cy - 10, sz.x + 14, 20);
            if (x > card.x + 16) cr.x += 10;
            theme::fillRoundRect(dc, cr, 10, r.chipBg);
            dc.SetTextForeground(r.colour);
            dc.DrawText(r.text, cr.x + 7, cy - sz.y / 2);
            x = cr.GetRight() + 12;
            continue;
        }
        if (x + sz.x > limit) {
            dc.SetTextForeground(r.colour);
            theme::drawTextEllipsized(dc, r.text, x, cy - sz.y / 2 - 1, limit - x);
            break;
        }
        dc.SetTextForeground(r.colour);
        dc.DrawText(r.text, x, cy - sz.y / 2 - 1);
        x += sz.x;
    }
}

// ---------------------------------------------------------------- save

// Creates the typed category without leaving the row: an undoable "New Category" step of its own,
// after which every field of the entry is put back (the ledger change reloads the register).
void RegisterEntryRow::CreateCategoryHere(tf::Id code) {
    wxString typed = f_[FCat]->GetValue().Strip(wxString::both);
    if (typed.empty()) return;
    wxString vals[FCount];
    for (int k = 0; k < FCount; ++k) vals[k] = f_[k]->GetValue();
    tf::Id editing = editing_;
    tf::Transaction editTxn = editTxn_;
    HidePopup();
    tf::Id made = tf::kNoId;
    wxString err;
    if (code == kCreateChoose) {
        bool deposit = !vals[FIn].Strip(wxString::both).empty() && vals[FOut].Strip(wxString::both).empty();
        tf::AccountType t = deposit ? tf::AccountType::Income : tf::AccountType::Expense;
        tf::Id parent = tf::kNoId;
        if (typed.Contains(":")) {
            wxString root = deposit ? "Income:" : "Expenses:";
            if (auto* p = ctx_.ledger->findAccount(theme::s8(root + typed.BeforeLast(':')))) parent = p->id;
        }
        made = catui::NewCategory(this, ctx_, t, parent, typed.AfterLast(':').Strip(wxString::both));
    } else {
        tf::AccountType t = code == kCreateIncome || code == kUnhideIncome ? tf::AccountType::Income : tf::AccountType::Expense;
        std::string path = theme::s8(typed);
        // a hidden category of that name is shown again, not created
        bool exists = tf::findCategoryPath(*ctx_.ledger, t, path) != tf::kNoId;
        try {
            ctx_.run(tf::makeSnapshot(exists ? "Show Category" : "New Category",
                                      [t, path, &made](tf::Ledger& l) { made = tf::ensureCategoryPath(l, t, path); }));
        } catch (const std::exception& ex) {
            ctx_.ledger->reload();
            err = theme::u8(ex.what());
        }
        const char* kind = t == tf::AccountType::Income ? "income" : "expense";
        if (made != tf::kNoId && ctx_.setStatus)
            ctx_.setStatus(exists ? wxString::Format(L"Unhid %s category %s.  Ctrl+Z hides it again.", kind, catui::PathLabel(*ctx_.ledger, made))
                                  : wxString::Format(L"Created %s category %s.  Ctrl+Z undoes this.", kind, catui::PathLabel(*ctx_.ledger, made)));
    }
    // put the row back as it was (a reload clears it), with the new category filled in
    suppress_ = true;
    for (int k = 0; k < FCount; ++k) f_[k]->ChangeValue(vals[k]);
    if (editing != tf::kNoId) {
        editing_ = editing;
        editTxn_ = editTxn;
        save_->SetLabelText("Save");
    }
    if (made != tf::kNoId) f_[FCat]->ChangeValue(view_->CategoryLabel(made));
    suppress_ = false;
    UpdateGhosts();
    UpdateAssist();
    Place();
    if (!err.empty()) Fail(err);
    if (made != tf::kNoId) {
        FocusAfterCategory(made);
    } else {
        f_[FCat]->SetFocus();
        f_[FCat]->SetInsertionPointEnd();
    }
    Refresh();
}

void RegisterEntryRow::FocusAfterCategory(tf::Id cat) {
    int next = FMemo;
    if (f_[FOut]->GetValue().Strip(wxString::both).empty() && f_[FIn]->GetValue().Strip(wxString::both).empty()) {
        auto* a = ctx_.ledger->account(cat);
        next = a && a->type == tf::AccountType::Income ? FIn : FOut;
    }
    f_[next]->SetFocus();
    f_[next]->SelectAll();
}

void RegisterEntryRow::Fail(const wxString& m) {
    if (ctx_.setStatus) ctx_.setStatus(m);
    wxBell();
}

void RegisterEntryRow::AttachClicked() {
    if (editing_ != tf::kNoId) {
        tf::Id t = editing_;
        view_->OpenAttachments(t);
        if (clip_ && editing_ == t) {
            clip_->count = static_cast<int>(tf::attachmentsFor(*ctx_.ledger, t).size());
            clip_->Refresh();
        }
        return;
    }
    wxArrayString paths;
    if (attachui::ChooseFiles(this, ctx_, paths)) AddPending(paths);
}

void RegisterEntryRow::AddPending(const wxArrayString& paths) {
    if (editing_ != tf::kNoId) {
        attachui::AddPaths(ctx_, editing_, paths);
        return;
    }
    wxString err;
    auto recs = attachui::RecordsFromPaths(ctx_, tf::kNoId, paths, &err);
    if (recs.empty()) {
        if (!err.empty()) Fail(err);
        return;
    }
    for (auto& r : recs) pending_.push_back(std::move(r));
    clip_->count = static_cast<int>(pending_.size());
    clip_->Refresh();
    UpdateAssist();
    Refresh();
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format("%d file%s will be attached when you save this transaction (Enter).", static_cast<int>(pending_.size()),
                                        pending_.size() == 1 ? "" : "s"));
}

void RegisterEntryRow::PasteForNew() {
    wxString what;
    auto recs = attachui::RecordsFromClipboard(ctx_, tf::kNoId, &what);
    if (recs.empty()) return Fail(what);
    for (auto& r : recs) pending_.push_back(std::move(r));
    clip_->count = static_cast<int>(pending_.size());
    clip_->Refresh();
    UpdateAssist();
    Refresh();
    if (ctx_.setStatus) ctx_.setStatus("The pasted image will be attached when you save this transaction (Enter).");
}

void RegisterEntryRow::Commit() {
    if (popup_->IsShown()) HidePopup();
    auto d = tf::Date::parse(theme::s8(f_[FDate]->GetValue()));
    if (!d) return Fail("Enter a date like 09/30/2026");
    auto outS = f_[FOut]->GetValue().Trim().Trim(false);
    auto inS = f_[FIn]->GetValue().Trim().Trim(false);
    if (!outS.empty() && !tf::Money::parse(theme::s8(outS))) return Fail("Payment amount is not a number");
    if (!inS.empty() && !tf::Money::parse(theme::s8(inS))) return Fail("Deposit amount is not a number");
    tf::Money amt = TypedAmount().value_or(tf::Money());
    if (amt.isZero()) return Fail("Enter an amount");
    if (f_[FCat]->GetValue().Trim().empty() && editing_ == tf::kNoId && !f_[FPayee]->GetValue().Trim().empty()) {
        if (auto c = ctx_.ledger->lastCounterAccountForPayee(theme::s8(f_[FPayee]->GetValue().Trim()), view_->AccountId()))
            f_[FCat]->ChangeValue(view_->CategoryLabel(*c));
    }
    wxString catText = f_[FCat]->GetValue().Trim().Trim(false);
    tf::Id counter = view_->CategoryFromLabel(catText);
    // A category or payee that does not exist yet is created inside the same undoable step, so
    // Ctrl+Z removes it together with the transaction instead of leaving it behind.
    std::string newCategory;
    tf::AccountType newCategoryType = tf::AccountType::Expense;
    if (counter == tf::kNoId) {
        if (catText.empty()) {
            if (auto* u = ctx_.ledger->findAccount("Expenses:Uncategorized")) counter = u->id;
            else newCategory = "Expenses:Uncategorized";
        } else if (RegisterView::IsTransferText(catText)) {
            // a transfer to an account that does not exist: never a category named "Transfer : X"
            return Fail(wxString(L"There is no open account named \x201C") + catText + L"\x201D. Choose one from the list (Transfer : account), or type a category.");
        } else {
            // New category typed: create it under Expenses (or Income for deposits).
            bool income = amt.cents > 0;
            newCategory = std::string(income ? "Income:" : "Expenses:") + theme::s8(catText);
            newCategoryType = income ? tf::AccountType::Income : tf::AccountType::Expense;
            if (auto* e = ctx_.ledger->findAccount(newCategory)) { counter = e->id; newCategory.clear(); }
        }
    }
    tf::Transaction t;
    if (editing_ != tf::kNoId) t = editTxn_;
    t.date = *d;
    t.num = theme::s8(f_[FNum]->GetValue().Trim().Trim(false));
    t.payee = theme::s8(f_[FPayee]->GetValue().Trim().Trim(false));
    t.memo = theme::s8(f_[FMemo]->GetValue());
    wxString payee = f_[FPayee]->GetValue().Trim();
    bool newPayee = false;
    if (!t.payee.empty()) {
        newPayee = true;
        wxString lp = theme::u8(t.payee).Lower();
        for (auto& p : ctx_.ledger->payees())
            if (theme::u8(p).Lower() == lp) { newPayee = false; break; }
    }
    const tf::Id self = view_->AccountId();
    const bool isEdit = editing_ != tf::kNoId && t.splits.size() == 2;
    auto fill = [self, amt, isEdit](tf::Transaction& tx, tf::Id cat) {
        if (isEdit) {
            for (auto& s : tx.splits) {
                if (s.accountId == self) s.amount = amt;
                else {
                    s.accountId = cat;
                    s.amount = -amt;
                }
            }
        } else {
            tx.id = tf::kNoId;
            tx.splits = {tf::Split{0, 0, self, amt}, tf::Split{0, 0, cat, -amt}};
        }
    };
    // files chosen for a new transaction are attached right after it is saved (the reload that
    // follows clears the row, so keep them here)
    std::vector<tf::AttachmentRecord> pending = isEdit ? std::vector<tf::AttachmentRecord>() : std::move(pending_);
    pending_.clear();
    if (!newCategory.empty() || newPayee) {
        ctx_.run(tf::makeSnapshot(isEdit ? "Edit Transaction" : "Add Transaction",
                                  [t, fill, counter, newCategory, newCategoryType, isEdit](tf::Ledger& L) mutable {
                                      tf::Id cat = counter;
                                      if (!newCategory.empty()) cat = L.ensureAccount(newCategory, newCategoryType);
                                      fill(t, cat);
                                      if (isEdit) L.updateTransaction(t);
                                      else L.addTransaction(t);
                                  }));
    } else if (isEdit) {
        fill(t, counter);
        ctx_.run(tf::makeEditTransaction(editTxn_, t));
    } else {
        fill(t, counter);
        ctx_.run(tf::makeAddTransaction(t));
    }
    if (ctx_.setStatus) ctx_.setStatus("Saved " + payee + " " + theme::moneySigned(amt) + "  (Ctrl+Z to undo)");
    if (!pending.empty()) {
        // the new transaction has the highest id (rows are never reused while it exists)
        auto st = ctx_.ledger->db().prepare("SELECT MAX(id) FROM transactions");
        if (st.step()) attachui::Commit(ctx_, st.i64(0), std::move(pending));
    }
    // ctx_.run reloads the view (and this row); keep the date for rapid entry and go to the payee
    Clear();
    f_[FDate]->ChangeValue(theme::date(*d));
    f_[FPayee]->SetFocus();
}
