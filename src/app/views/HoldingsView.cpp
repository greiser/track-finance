#include "Export.h"
#include "ExportPrint.h"
#include "HoldingsView.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>

#include "Attach.h"
#include "Attachments.h"
#include "InvestDialogs.h"
#include "QuoteDialogs.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr int kMargin = 24;
constexpr int kSummaryH = 112;
constexpr int kHeadH = 34;
constexpr int kHoldRowH = 50;
constexpr int kTxnRowH = 34;

const wxFont& statFont() {
    static wxFont f = theme::fontAt(Font::NumericBold, 13);
    return f;
}

wxString qtyText(int64_t q) { return theme::u8(tf::formatQty(q)); }
wxString priceText(int64_t p) { return theme::u8(tf::formatPrice(p)); }
wxString pctText(double v, bool sign = true) {
    if (!std::isfinite(v)) return wxString(L"\x2013");
    return wxString::Format(sign && v > 0.00049 ? "+%.1f%%" : "%.1f%%", v * 100.0);
}
double ratio(tf::Money a, tf::Money b) {
    return b.cents == 0 ? NAN : static_cast<double>(a.cents) / static_cast<double>(b.cents);
}
tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }

int textW(const wxWindow* w, const wxString& s, const wxFont& f) {
    int x = 0, y = 0;
    w->GetTextExtent(s, &x, &y, nullptr, nullptr, &f);
    return x;
}

// Column widths that fit `avail`: each column's usual width when there is room, shrinking
// evenly toward the least it needs (its header and its widest value) when there is not.
std::vector<int> fitWidths(const std::vector<int>& base, const std::vector<int>& need, int avail) {
    int sumBase = 0, sumNeed = 0;
    std::vector<int> b(base.size());
    for (size_t i = 0; i < base.size(); ++i) {
        b[i] = std::max(base[i], need[i]);
        sumBase += b[i];
        sumNeed += need[i];
    }
    if (avail >= sumBase) return b;
    double t = sumBase > sumNeed ? std::clamp(static_cast<double>(avail - sumNeed) / (sumBase - sumNeed), 0.0, 1.0) : 0.0;
    std::vector<int> out(b.size());
    for (size_t i = 0; i < b.size(); ++i) out[i] = need[i] + static_cast<int>(std::lround(t * (b[i] - need[i])));
    return out;
}
int sum(const std::vector<int>& v) {
    int n = 0;
    for (int x : v) n += x;
    return n;
}

wxColour actionColour(tf::InvAction a) {
    auto& c = colors();
    switch (a) {
        case tf::InvAction::Buy: return c.chart[0];
        case tf::InvAction::Sell: return c.chart[2];
        case tf::InvAction::Dividend:
        case tf::InvAction::Reinvest:
        case tf::InvAction::Interest: return c.positive;
        case tf::InvAction::Fee: return c.negative;
        case tf::InvAction::TransferIn:
        case tf::InvAction::TransferOut: return c.chart[4];
        case tf::InvAction::AddShares:
        case tf::InvAction::RemoveShares: return c.chart[1];
        case tf::InvAction::Split: return c.chart[6];
    }
    return c.textMuted;
}

// Paints a rounded white card with a hairline border filling `r`.
void paintCard(wxDC& dc, const wxRect& r) {
    auto& c = colors();
    theme::fillRoundRect(dc, r, theme::kRadius + 2, c.surface, c.border);
}

}  // namespace

// ---------------------------------------------------------------- summary band

struct HoldingsSummaryData {
    wxString name, kind, caption;
    tf::Portfolio p;
    std::vector<std::pair<tf::Date, tf::Money>> series;  // account total over time
};

class HoldingsSummary : public wxWindow {
public:
    explicit HoldingsSummary(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kSummaryH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH));
        Bind(wxEVT_PAINT, &HoldingsSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Spoken(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(HoldingsSummaryData d) {
        d_ = std::move(d);
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }
    wxString Spoken() const {
        const auto& p = d_.p;
        return wxString::Format("%s total %s, cash %s, holdings %s, unrealized gain %s", d_.name, theme::money(p.total, true),
                                theme::money(p.cash), theme::money(p.value), theme::moneySigned(p.gain));
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        const auto& p = d_.p;
        int x0 = kMargin + 2;

        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        dc.DrawText(d_.name, x0, 16);
        auto tsz = dc.GetTextExtent(d_.name);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        auto ksz = dc.GetTextExtent(d_.kind);
        dc.DrawText(d_.kind, x0 + tsz.x + 10, 16 + tsz.y - ksz.y - 3);
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(p.total.cents < 0 ? c.negative : c.text);
        wxString tot = theme::money(p.total, true);
        dc.DrawText(tot, x0 - 1, 46);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        int heroRight = x0 + std::max({dc.GetTextExtent(tot).x + 30, tsz.x + ksz.x + 10, 150});

        struct Stat {
            wxString label, value, caption;
            wxColour valueColour, captionColour;
        };
        wxString dot = wxString(L" \x00B7 ");
        std::vector<Stat> stats;
        stats.push_back({"Cash", theme::money(p.cash), pctText(ratio(p.cash, p.total), false) + " of account",
                         p.cash.cents < 0 ? c.negative : c.text, c.textMuted});
        int n = static_cast<int>(p.holdings.size());
        stats.push_back({"Holdings value", theme::money(p.value),
                         wxString::Format(n == 1 ? "%d holding" : "%d holdings", n) + dot + "cost " + theme::money(p.cost), c.text,
                         c.textMuted});
        stats.push_back({"Unrealized gain", theme::moneySigned(p.gain), pctText(ratio(p.gain, p.cost)) + " on cost",
                         p.gain.cents < 0 ? c.negative : p.gain.cents > 0 ? c.positive : c.text,
                         p.gain.cents < 0 ? c.negative : p.gain.cents > 0 ? c.positive : c.textMuted});
        stats.push_back({wxString::Format("Realized %d", p.year), theme::moneySigned(p.realizedYear),
                         "Dividends & interest " + theme::money(p.incomeYear),
                         p.realizedYear.cents < 0 ? c.negative : p.realizedYear.cents > 0 ? c.positive : c.text, c.textMuted});
        int sx = std::max(heroRight + 40, x0 + 230);
        // each stat as wide as its text (+ the divider gap), so nothing is cut off
        std::vector<int> widths;
        for (auto& st : stats) {
            int w = 120;
            dc.SetFont(theme::font(Font::Small));
            w = std::max({w, dc.GetTextExtent(st.label).x, dc.GetTextExtent(st.caption).x});
            dc.SetFont(statFont());
            w = std::max(w, dc.GetTextExtent(st.value).x);
            widths.push_back(w + 40);
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        theme::drawTextEllipsized(dc, d_.caption, x0, 82, sx - 40 - x0);
        int x = sx;
        int shown = 0;
        for (size_t i = 0; i < stats.size(); ++i) {
            int statW = widths[i];
            if (x + statW - 24 > sz.x - kMargin) break;
            ++shown;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 22, x - 20, 92);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].label, x, 22);
            dc.SetFont(statFont());
            dc.SetTextForeground(stats[i].valueColour);
            dc.DrawText(stats[i].value, x, 41);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(stats[i].captionColour);
            theme::drawTextEllipsized(dc, stats[i].caption, x, 68, statW - 26);
            x += statW;
        }
        int statsRight = x;
        (void)shown;
        int sw = std::min(320, sz.x - kMargin - statsRight - 4);
        if (sw >= 170 && d_.series.size() >= 2) DrawSpark(dc, wxRect(sz.x - kMargin - sw, 16, sw, 80));
    }

    void DrawSpark(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(r.x - 20, 22, r.x - 20, 92);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        const auto& s = d_.series;
        wxString range = theme::u8(tf::monthKeyLabel(s.front().first.monthKey())) + wxString(L" \x2013 ") +
                         theme::u8(tf::monthKeyLabel(s.back().first.monthKey()));
        dc.DrawText("Account value", r.x, r.y + 6);
        dc.SetTextForeground(c.textFaint);
        theme::drawTextRight(dc, range, r.GetRight() + 1, r.y + 6);
        wxRect plot(r.x, r.y + 28, r.width, r.height - 36);
        int64_t lo = s[0].second.cents, hi = lo;
        for (auto& [d, m] : s) {
            lo = std::min(lo, m.cents);
            hi = std::max(hi, m.cents);
        }
        if (hi == lo) hi = lo + 100;
        auto px = [&](size_t i) { return plot.x + static_cast<double>(i) * (plot.width - 1) / (s.size() - 1); };
        auto py = [&](int64_t v) { return plot.y + plot.height - static_cast<double>(v - lo) * plot.height / (hi - lo); };
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        wxGraphicsPath area = gc->CreatePath(), line = gc->CreatePath();
        area.MoveToPoint(px(0), plot.y + plot.height);
        for (size_t i = 0; i < s.size(); ++i) {
            double x = px(i), y = py(s[i].second.cents);
            area.AddLineToPoint(x, y);
            if (i == 0) line.MoveToPoint(x, y);
            else line.AddLineToPoint(x, y);
        }
        area.AddLineToPoint(px(s.size() - 1), plot.y + plot.height);
        area.CloseSubpath();
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(gc->CreateLinearGradientBrush(0, plot.y, 0, plot.y + plot.height,
                                                    wxColour(c.accent.Red(), c.accent.Green(), c.accent.Blue(), 46),
                                                    wxColour(c.accent.Red(), c.accent.Green(), c.accent.Blue(), 4)));
        gc->FillPath(area);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.accent).Width(1.5)));
        gc->StrokePath(line);
        double x = px(s.size() - 1), y = py(s.back().second.cents);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.appBg).Width(1.5)));
        gc->SetBrush(wxBrush(c.accent));
        gc->DrawEllipse(x - 3.5, y - 3.5, 7, 7);
    }

    HoldingsSummaryData d_;
};

// ---------------------------------------------------------------- shared table behaviour

// A card-styled list: header row, keyboard selection, context menu, accessible rows.
class CardTable : public wxWindow {
public:
    CardTable(wxWindow* parent, const wxString& accName)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          accName_(accName) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { ClampScroll(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (sel_ < 0 && Selectable(0)) Select(0);
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0 && onActivate) { Select(r); onActivate(r); }
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
            if (onMenu) onMenu(r, e.GetPosition());
        });
        Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
            if (e.GetPosition() != wxDefaultPosition) { e.Skip(); return; }
            if (onMenu) onMenu(sel_, sel_ >= 0 ? wxPoint(40, RowY(sel_) + RowH() / 2) : wxPoint(40, HeadH()));
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / e.GetWheelDelta() * RowH() * 3;
            ClampScroll();
            Refresh();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = hoverEnabled ? RowAt(e.GetPosition()) : -1;
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = RowCount();
            int page = std::max(1, (GetClientSize().y - HeadH()) / RowH() - 1);
            switch (e.GetKeyCode()) {
                case WXK_DOWN: Move(1); return;
                case WXK_UP: Move(-1); return;
                case WXK_PAGEDOWN: Move(page); return;
                case WXK_PAGEUP: Move(-page); return;
                case WXK_HOME: if (n) { sel_ = -1; Move(1); } return;
                case WXK_END: if (n) { sel_ = n; Move(-1); } return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                case WXK_F2:
                    if (sel_ >= 0 && onActivate) onActivate(sel_);
                    return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default:
                    if (onKey && onKey(e)) return;
                    e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return RowCount(); };
        acc->name = [this](int id) { return id == 0 ? accName_ : RowSpoken(id - 1); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->rect = [this](int id) { return wxRect(0, RowY(id - 1), GetClientSize().x, RowH()); };
        acc->action = [this](int id) { if (id > 0) { SetFocus(); Select(id - 1); if (onActivate) onActivate(id - 1); } };
        acc->actionName = [](int) { return wxString("Open"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->description = [this](int id) { return id == 0 ? hint_ : wxString(); };
        SetAccessible(acc);
    }

    std::function<void(int)> onActivate;
    std::function<void(int, wxPoint)> onMenu;
    std::function<bool(wxKeyEvent&)> onKey;
    std::function<void(int)> onSelect;
    bool hoverEnabled = true;  // off for screenshots: the mouse position must not show
    int Selection() const { return sel_; }
    void Select(int r) {
        if (r < 0 || r >= RowCount() || !Selectable(r)) return;
        sel_ = r;
        EnsureVisible(r);
        Refresh();
        if (onSelect) onSelect(r);
    }
    void ClearSelection() { sel_ = -1; Refresh(); }
    void SetHint(const wxString& h) { hint_ = h; }
    int FitHeight() const { return HeadH() + RowCount() * RowH() + 2; }

protected:
    virtual int RowCount() const = 0;
    virtual int RowH() const = 0;
    virtual int HeadH() const { return kHeadH; }
    virtual bool Selectable(int r) const { return r >= 0 && r < RowCount(); }
    virtual wxString RowSpoken(int r) const = 0;
    virtual void PaintHeader(wxDC& dc, const wxRect& r) = 0;
    virtual void PaintRow(wxDC& dc, int row, const wxRect& r, bool selected) = 0;
    virtual void PaintEmpty(wxDC&, const wxRect&) {}

    int RowY(int r) const { return HeadH() + r * RowH() - scroll_; }
    int RowAt(const wxPoint& p) const {
        if (p.y < HeadH()) return -1;
        int r = (p.y - HeadH() + scroll_) / RowH();
        return r >= 0 && r < RowCount() ? r : -1;
    }
    void ClampScroll() {
        int maxScroll = std::max(0, HeadH() + RowCount() * RowH() + 2 - GetClientSize().y);
        scroll_ = std::clamp(scroll_, 0, maxScroll);
    }
    void EnsureVisible(int r) {
        int y = HeadH() + r * RowH();
        int h = GetClientSize().y;
        if (y - scroll_ < HeadH()) scroll_ = y - HeadH();
        else if (y + RowH() - scroll_ > h - 2) scroll_ = y + RowH() - h + 2;
        ClampScroll();
    }
    void Move(int d) {
        int n = RowCount();
        if (!n) return;
        int r = sel_ < 0 ? (d > 0 ? -1 : n) : sel_;
        int step = d > 0 ? 1 : -1;
        int left = std::abs(d);
        int best = sel_;
        while (left > 0) {
            r += step;
            if (r < 0 || r >= n) break;
            if (Selectable(r)) { best = r; --left; }
        }
        if (best >= 0) Select(best);
    }

    int sel_ = -1, hover_ = -1, scroll_ = 0;

private:
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect card = GetClientRect();
        paintCard(dc, card);
        dc.SetClippingRegion(wxRect(1, HeadH(), card.width - 2, card.height - HeadH() - 1));
        int n = RowCount();
        for (int r = 0; r < n; ++r) {
            int y = RowY(r);
            if (y + RowH() < HeadH() || y > card.height) continue;
            wxRect rr(1, y, card.width - 2, RowH());
            bool selected = r == sel_;
            if (selected) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(rr);
                if (HasFocus() && theme::focusRings()) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(rr.x, rr.y, 3, rr.height);
                }
            } else if (r == hover_ && Selectable(r)) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowHover));
                dc.DrawRectangle(rr);
            }
            PaintRow(dc, r, rr, selected);
        }
        if (n == 0) PaintEmpty(dc, wxRect(1, HeadH(), card.width - 2, card.height - HeadH() - 1));
        dc.DestroyClippingRegion();
        wxRect hr(1, 1, card.width - 2, HeadH() - 1);
        PaintHeader(dc, hr);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, HeadH() - 1, card.width - 1, HeadH() - 1);
        // scroll hint
        int total = HeadH() + n * RowH();
        if (total > card.height && card.height > HeadH() + 20) {
            int track = card.height - HeadH() - 8;
            int thumb = std::max(24, track * (card.height - HeadH()) / (total - HeadH()));
            int maxScroll = total - card.height + 2;
            int ty = HeadH() + 4 + (track - thumb) * scroll_ / std::max(1, maxScroll);
            theme::fillRoundRect(dc, wxRect(card.width - 7, ty, 4, thumb), 2, c.borderStrong);
        }
    }

    wxString accName_, hint_;
};

// ---------------------------------------------------------------- holdings table

class HoldingsTable : public CardTable {
public:
    explicit HoldingsTable(wxWindow* parent) : CardTable(parent, "Holdings") {
        SetHint("Up and Down select a holding. Enter opens its price history. B buys, S sells, D records a dividend, U updates prices "
                "online, P enters prices by hand.");
    }
    void Set(const tf::Portfolio& p) {
        p_ = p;
        Measure();
        if (sel_ >= RowCount()) sel_ = RowCount() - 1;
        ClampScroll();
        Refresh();
    }
    // Index into the portfolio's holdings, or -1 (cash / total / nothing).
    int HoldingAt(int row) const { return row >= 0 && row < static_cast<int>(p_.holdings.size()) ? row : -1; }
    bool IsCashRow(int row) const { return row == static_cast<int>(p_.holdings.size()); }
    int CashRow() const { return static_cast<int>(p_.holdings.size()); }
    int RowOfSecurity(tf::Id sec) const {
        for (size_t i = 0; i < p_.holdings.size(); ++i)
            if (p_.holdings[i].security.id == sec) return static_cast<int>(i);
        return -1;
    }

protected:
    int RowCount() const override { return static_cast<int>(p_.holdings.size()) + 2; }
    int RowH() const override { return kHoldRowH; }
    bool Selectable(int r) const override { return r >= 0 && r <= static_cast<int>(p_.holdings.size()); }

    struct Cols {
        int name, shares, price, value, cost, gain, pct, right;  // right edges (name: left)
        bool showPct;                                              // % of account (dropped when narrow)
    };
    // What each column needs to show its header and its widest value without overlapping.
    struct Need {
        int name = 0, shares = 0, price = 0, value = 0, cost = 0, gain = 0, pct = 0;
    };
    void Measure() {
        const wxFont& head = theme::font(Font::SmallBold);
        const wxFont& num = theme::font(Font::Numeric);
        const wxFont& bold = theme::font(Font::NumericBold);
        const wxFont& note = theme::font(Font::Small);
        const wxFont chip = theme::fontAt(Font::Small, 7.5);
        Need n;
        n.name = textW(this, "Total", theme::font(Font::BodyBold));
        n.shares = textW(this, "SHARES", head);
        n.price = textW(this, "PRICE", head);
        n.value = textW(this, "MARKET VALUE", head);
        n.cost = textW(this, "COST BASIS", head);
        n.gain = textW(this, "GAIN / LOSS", head);
        n.pct = std::max(textW(this, "% OF ACCOUNT", head), textW(this, "100.0%", bold));
        auto more = [](int& m, int w) { m = std::max(m, w); };
        for (const auto& h : p_.holdings) {
            more(n.name, textW(this, theme::u8(h.security.symbol), theme::font(Font::BodyBold)) + 8 +
                             textW(this, theme::u8(tf::securityTypeName(h.security.type)), chip) + 10);
            more(n.shares, textW(this, qtyText(h.qty), num));
            more(n.price, textW(this, priceText(h.price), num));
            more(n.price, textW(this, h.priced ? theme::date(h.priceDate) : wxString("avg. cost"), note));
            more(n.value, textW(this, theme::money(h.value), bold));
            more(n.cost, textW(this, theme::money(h.cost), num));
            if (h.qty) more(n.cost, textW(this, priceText(tf::mulDivRound(tf::priceOf(h.cost, h.qty), 1, 100) * 100) + " / sh", note));
            more(n.gain, textW(this, theme::moneySigned(h.gain), num));
        }
        more(n.value, textW(this, theme::money(p_.total), bold));
        more(n.cost, textW(this, theme::money(p_.cost + p_.cash), bold));
        more(n.gain, textW(this, theme::moneySigned(p_.gain), bold));
        need_ = n;
    }
    Cols Geo() const {
        const int gap = 18;
        int w = GetClientSize().x;
        Cols c{};
        c.name = 18;
        c.right = w - 20;
        c.showPct = true;
        // columns right of Shares, right to left: % of account, gain, cost, value, price
        std::vector<int> base{(w > 1100 ? 180 : 130) + 8, 140, 132, 140, 118};
        std::vector<int> need{need_.pct + gap, need_.gain + gap, need_.cost + gap, need_.value + gap, need_.price + gap};
        // the holding's symbol and type, then its shares, keep their room
        int avail = c.right - (c.name + 14 + std::max(need_.name, 110) + gap + need_.shares);
        if (avail < sum(need)) {
            c.showPct = false;
            base.erase(base.begin());
            need.erase(need.begin());
        }
        auto wd = fitWidths(base, need, avail);
        size_t i = 0;
        c.pct = c.right;
        c.gain = c.showPct ? c.pct - wd[i++] : c.right;
        c.cost = c.gain - wd[i++];
        c.value = c.cost - wd[i++];
        c.price = c.value - wd[i++];
        c.shares = c.price - wd[i++];
        return c;
    }

    void PaintHeader(wxDC& dc, const wxRect& r) override {
        auto& c = colors();
        auto L = Geo();
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int y = r.y + (r.height - dc.GetTextExtent("A").y) / 2;
        dc.DrawText("HOLDING", L.name + 14, y);
        theme::drawTextRight(dc, "SHARES", L.shares, y);
        theme::drawTextRight(dc, "PRICE", L.price, y);
        theme::drawTextRight(dc, "MARKET VALUE", L.value, y);
        theme::drawTextRight(dc, "COST BASIS", L.cost, y);
        theme::drawTextRight(dc, "GAIN / LOSS", L.gain, y);
        if (L.showPct) theme::drawTextRight(dc, "% OF ACCOUNT", L.pct, y);
    }

    wxString RowSpoken(int r) const override {
        if (HoldingAt(r) >= 0) {
            const auto& h = p_.holdings[r];
            return wxString::Format("%s, %s, %s shares, price %s%s, market value %s, cost basis %s, gain %s (%s), %s of account",
                                    theme::u8(h.security.symbol), theme::u8(h.security.name), qtyText(h.qty), priceText(h.price),
                                    h.priced ? " on " + theme::date(h.priceDate) : wxString(" (average cost, no price yet)"),
                                    theme::money(h.value), theme::money(h.cost), theme::moneySigned(h.gain),
                                    pctText(ratio(h.gain, h.cost)), pctText(ratio(h.value, p_.total), false));
        }
        if (IsCashRow(r)) return wxString::Format("Cash, %s, %s of account", theme::money(p_.cash), pctText(ratio(p_.cash, p_.total), false));
        return wxString::Format("Total, %s, cost basis %s, unrealized gain %s", theme::money(p_.total), theme::money(p_.cost),
                                theme::moneySigned(p_.gain));
    }

    void PaintRow(wxDC& dc, int row, const wxRect& r, bool) override {
        auto& c = colors();
        auto L = Geo();
        int n = static_cast<int>(p_.holdings.size());
        bool total = row == n + 1;
        if (total) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(r);
        }
        if (row > 0) {
            dc.SetPen(wxPen(total ? c.borderStrong : c.border));
            dc.DrawLine(r.x + (total ? 0 : 16), r.y, r.GetRight(), r.y);
        }
        const int top = r.y + 8, mid = r.y + (r.height - 18) / 2, low = r.y + 27;
        auto money2 = [&](const wxString& main, const wxString& sub, int right, const wxColour& mc, const wxColour& sc, bool bold) {
            dc.SetFont(theme::font(bold ? Font::NumericBold : Font::Numeric));
            dc.SetTextForeground(mc);
            theme::drawTextRight(dc, main, right, sub.empty() ? mid : top);
            if (!sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(sc);
                theme::drawTextRight(dc, sub, right, low);
            }
        };
        auto pctBar = [&](tf::Money v, const wxColour& col) {
            if (!L.showPct) return;
            double share = ratio(v, p_.total);
            wxString t = pctText(share, false);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, t, L.pct, mid);
            int bw = L.pct - L.gain - 74;
            if (bw < 30 || !std::isfinite(share)) return;
            int bx = L.gain + 22;
            int by = r.y + r.height / 2 - 3;
            theme::fillRoundRect(dc, wxRect(bx, by, bw, 6), 3, c.surfaceAlt == c.surface ? c.border : theme::blend(c.border, c.surface, 0.3));
            int fw = static_cast<int>(std::lround(std::clamp(share, 0.0, 1.0) * bw));
            if (fw > 0) theme::fillRoundRect(dc, wxRect(bx, by, std::max(fw, 4), 6), 3, col);
        };
        if (row < n) {
            const auto& h = p_.holdings[row];
            wxColour sw = c.chart[row % 8];
            theme::fillRoundRect(dc, wxRect(L.name, r.y + 11, 4, r.height - 22), 2, sw);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            wxString sym = theme::u8(h.security.symbol);
            dc.DrawText(sym, L.name + 14, top - 1);
            int sx = L.name + 14 + dc.GetTextExtent(sym).x + 8;
            // type chip
            wxString type = theme::u8(tf::securityTypeName(h.security.type));
            dc.SetFont(theme::fontAt(Font::Small, 7.5));
            auto ts = dc.GetTextExtent(type);
            theme::fillRoundRect(dc, wxRect(sx, top + 2, ts.x + 10, ts.y + 2), 3, c.surfaceAlt, c.border);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(type, sx + 5, top + 3);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, theme::u8(h.security.name), L.name + 14, low, L.shares - need_.shares - 24 - L.name - 14);
            money2(qtyText(h.qty), {}, L.shares, c.text, c.textMuted, false);
            money2(priceText(h.price), h.priced ? theme::date(h.priceDate) : wxString("avg. cost"), L.price, c.text, c.textMuted, false);
            money2(theme::money(h.value), {}, L.value, c.text, c.textMuted, true);
            money2(theme::money(h.cost), h.qty ? priceText(tf::mulDivRound(tf::priceOf(h.cost, h.qty), 1, 100) * 100) + " / sh" : wxString(), L.cost, c.text,
                   c.textMuted, false);
            wxColour gc = h.gain.cents < 0 ? c.negative : h.gain.cents > 0 ? c.positive : c.textMuted;
            money2(theme::moneySigned(h.gain), pctText(ratio(h.gain, h.cost)), L.gain, gc, gc, false);
            pctBar(h.value, sw);
        } else if (row == n) {
            theme::fillRoundRect(dc, wxRect(L.name, r.y + 11, 4, r.height - 22), 2, c.borderStrong);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            dc.DrawText("Cash", L.name + 14, top - 1);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Uninvested cash, USD", L.name + 14, low);
            money2(theme::money(p_.cash), {}, L.value, p_.cash.cents < 0 ? c.negative : c.text, c.textMuted, true);
            money2(theme::money(p_.cash), {}, L.cost, c.textMuted, c.textMuted, false);
            pctBar(p_.cash, c.borderStrong);
        } else {
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            dc.DrawText("Total", L.name + 14, mid);
            money2(theme::money(p_.total), {}, L.value, c.text, c.textMuted, true);
            money2(theme::money(p_.cost + p_.cash), {}, L.cost, c.text, c.textMuted, true);
            wxColour gc = p_.gain.cents < 0 ? c.negative : p_.gain.cents > 0 ? c.positive : c.textMuted;
            money2(theme::moneySigned(p_.gain), pctText(ratio(p_.gain, p_.cost)), L.gain, gc, gc, true);
            if (L.showPct) {
                dc.SetFont(theme::font(Font::NumericBold));
                dc.SetTextForeground(c.text);
                theme::drawTextRight(dc, p_.total.isZero() ? wxString(L"\x2013") : wxString("100.0%"), L.pct, mid);
            }
        }
    }

    void PaintEmpty(wxDC&, const wxRect&) override {}

private:
    tf::Portfolio p_;
    Need need_;
};

// ---------------------------------------------------------------- transactions table

class InvTxnTable : public CardTable {
public:
    std::function<bool(tf::Id)> isEquity;
    explicit InvTxnTable(wxWindow* parent) : CardTable(parent, "Investment transactions") {
        SetHint("Newest first. Enter or F2 edits, Delete deletes, Insert adds a transaction.");
    }
    void Set(std::vector<tf::InvRegisterRow> rows) {
        rows_ = std::move(rows);
        std::reverse(rows_.begin(), rows_.end());  // newest first
        Measure();
        if (sel_ >= RowCount()) sel_ = RowCount() - 1;
        ClampScroll();
        Refresh();
    }
    const tf::InvRegisterRow* Row(int r) const { return r >= 0 && r < RowCount() ? &rows_[r] : nullptr; }
    int RowOf(tf::Id txn) const {
        for (int i = 0; i < RowCount(); ++i)
            if (rows_[i].txnId == txn) return i;
        return -1;
    }

protected:
    int RowCount() const override { return static_cast<int>(rows_.size()); }
    int RowH() const override { return kTxnRowH; }

    struct Cols {
        int date, action, sec, desc, shares, price, amount, gain, cash;  // date..desc: left; rest: right edges
        int sharesW;                                                      // desc < 0: no room for descriptions
        bool showPrice, showGain;                                         // dropped, in that order, when narrow
    };
    struct Need {
        int date = 0, chip = 0, sec = 0, shares = 0, price = 0, amount = 0, gain = 0, cash = 0;
    };
    wxString ActionLabel(const tf::InvRegisterRow& r) const {
        if (!r.stored && r.action == tf::InvAction::TransferIn && isEquity && isEquity(r.otherAccountId)) return "Opening cash";
        return theme::u8(tf::invActionName(r.action));
    }
    wxString AmountText(const tf::InvRegisterRow& r) const {
        if (!r.cashEffect.isZero()) return theme::moneySigned(r.cashEffect);
        if (!r.amount.isZero()) return theme::money(r.amount) + (r.action == tf::InvAction::Reinvest ? " reinvested" : " basis");
        return {};
    }
    void Measure() {
        const wxFont& head = theme::font(Font::SmallBold);
        const wxFont& body = theme::font(Font::Body);
        const wxFont& num = theme::font(Font::Numeric);
        Need n;
        n.date = textW(this, "DATE", head);
        n.chip = textW(this, "ACTION", head);
        n.sec = textW(this, "SECURITY", head);
        n.shares = textW(this, "SHARES", head);
        n.price = textW(this, "PRICE", head);
        n.amount = textW(this, "CASH AMOUNT", head);
        n.gain = textW(this, "REALIZED GAIN", head);
        n.cash = textW(this, "CASH BALANCE", head);
        auto more = [](int& m, int w) { m = std::max(m, w); };
        for (const auto& r : rows_) {
            more(n.date, textW(this, theme::date(r.date), body));
            more(n.chip, textW(this, ActionLabel(r), head) + 16);
            more(n.sec, textW(this, theme::u8(r.symbol), theme::font(Font::BodyBold)));
            if (r.qty) more(n.shares, textW(this, "+" + qtyText(r.qty < 0 ? -r.qty : r.qty), num));
            if (r.price) more(n.price, textW(this, priceText(r.price), num));
            more(n.amount, textW(this, AmountText(r), num));
            if (r.action == tf::InvAction::Sell) more(n.gain, textW(this, theme::moneySigned(r.gain), num));
            more(n.cash, textW(this, theme::money(r.cashBalance), num));
        }
        need_ = n;
    }
    Cols Geo() const {
        int w = GetClientSize().x;
        Cols c{};
        c.date = 18;
        c.cash = w - 20;
        c.showPrice = c.showGain = true;
        // columns, right to left: cash balance, realized gain, cash amount, price, shares
        std::vector<int> base{128, 112, 120, 100, 90};
        auto needs = [&](int gap) {
            return std::vector<int>{need_.cash + gap, need_.gain + gap, need_.amount + gap, need_.price + gap, need_.shares + gap};
        };
        // the usual left columns; packed to what they hold when narrow
        int action = 0, sec = 0, desc = 0;
        auto pack = [&](int gap) {
            action = std::min(112, c.date + need_.date + gap);
            sec = std::min(230, action + need_.chip + gap);
            desc = std::min(300, sec + need_.sec + gap);
        };
        auto need = needs(16);
        pack(16);
        std::vector<int> wd;
        if (c.cash - (300 + 140) >= sum(need)) {
            c.action = 112, c.sec = 230, c.desc = 300;
            wd = fitWidths(base, need, c.cash - (300 + 140));
        } else if (c.cash - (desc + 100) >= sum(need)) {
            c.action = action, c.sec = sec, c.desc = desc;
            wd = fitWidths(base, need, c.cash - (desc + 100));
        } else {
            // no descriptions; then tighter gaps; then without the price, then the realized gain
            if (c.cash - desc < sum(need)) need = needs(10), pack(10);
            if (c.cash - desc < sum(need)) c.showPrice = false, need[3] = base[3] = 0;
            if (c.cash - desc < sum(need)) c.showGain = false, need[1] = base[1] = 0;
            c.action = action, c.sec = sec, c.desc = -1;
            wd = fitWidths(base, need, c.cash - desc);
        }
        c.gain = c.cash - wd[0];
        c.amount = c.gain - wd[1];
        c.price = c.amount - wd[2];
        c.shares = c.price - wd[3];
        c.sharesW = wd[4];
        return c;
    }

    void PaintHeader(wxDC& dc, const wxRect& r) override {
        auto& c = colors();
        auto L = Geo();
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int y = r.y + (r.height - dc.GetTextExtent("A").y) / 2;
        dc.DrawText("DATE", L.date, y);
        dc.DrawText("ACTION", L.action, y);
        dc.DrawText("SECURITY", L.sec, y);
        if (L.desc >= 0) dc.DrawText("DESCRIPTION", L.desc, y);
        theme::drawTextRight(dc, "SHARES", L.shares, y);
        if (L.showPrice) theme::drawTextRight(dc, "PRICE", L.price, y);
        theme::drawTextRight(dc, "CASH AMOUNT", L.amount, y);
        if (L.showGain) theme::drawTextRight(dc, "REALIZED GAIN", L.gain, y);
        theme::drawTextRight(dc, "CASH BALANCE", L.cash, y);
    }

    wxString RowSpoken(int i) const override {
        const auto& r = rows_[i];
        wxString s = theme::date(r.date) + ", " + theme::u8(tf::invActionName(r.action));
        if (!r.symbol.empty()) s += " " + theme::u8(r.symbol);
        if (r.qty) s += ", " + qtyText(r.qty < 0 ? -r.qty : r.qty) + " shares";
        if (r.price) s += " at " + priceText(r.price);
        if (!r.cashEffect.isZero()) s += ", cash " + theme::moneySigned(r.cashEffect);
        if (r.action == tf::InvAction::Sell) s += ", realized gain " + theme::moneySigned(r.gain);
        s += ", cash balance " + theme::money(r.cashBalance);
        return s;
    }

    void PaintRow(wxDC& dc, int i, const wxRect& rr, bool) override {
        auto& c = colors();
        auto L = Geo();
        const auto& r = rows_[i];
        if (i > 0) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(rr.x + 16, rr.y, rr.GetRight(), rr.y);
        }
        dc.SetFont(theme::font(Font::Body));
        int y = rr.y + (rr.height - dc.GetTextExtent("Ag").y) / 2;
        dc.SetTextForeground(c.text);
        dc.DrawText(theme::date(r.date), L.date, y);
        // action chip
        wxColour ac = actionColour(r.action);
        wxString an = ActionLabel(r);
        dc.SetFont(theme::font(Font::SmallBold));
        auto as = dc.GetTextExtent(an);
        wxRect chip(L.action, rr.y + (rr.height - as.y - 6) / 2, as.x + 16, as.y + 6);
        theme::fillRoundRect(dc, chip, chip.height / 2, theme::blend(ac, c.surface, 0.86));
        dc.SetTextForeground(theme::blend(ac, c.text, 0.25));
        dc.DrawText(an, chip.x + 8, chip.y + 3);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        dc.DrawText(theme::u8(r.symbol), L.sec, y);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.textMuted);
        if (L.desc >= 0) theme::drawTextEllipsized(dc, theme::u8(r.description), L.desc, y, L.shares - L.sharesW - L.desc);
        dc.SetFont(theme::font(Font::Numeric));
        if (r.qty) {
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, (r.qty > 0 ? wxString("+") : wxString(L"\x2212")) + qtyText(r.qty < 0 ? -r.qty : r.qty), L.shares, y);
        }
        if (r.price && L.showPrice) {
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, priceText(r.price), L.price, y);
        }
        if (!r.cashEffect.isZero()) {
            dc.SetTextForeground(r.cashEffect.cents > 0 ? c.positive : c.text);
            theme::drawTextRight(dc, theme::moneySigned(r.cashEffect), L.amount, y);
        } else if (!r.amount.isZero()) {
            dc.SetTextForeground(c.textMuted);
            theme::drawTextRight(dc, theme::money(r.amount) + (r.action == tf::InvAction::Reinvest ? " reinvested" : " basis"), L.amount, y);
        }
        if (r.action == tf::InvAction::Sell && L.showGain) {
            dc.SetTextForeground(r.gain.cents < 0 ? c.negative : r.gain.cents > 0 ? c.positive : c.textMuted);
            theme::drawTextRight(dc, theme::moneySigned(r.gain), L.gain, y);
        }
        dc.SetTextForeground(r.cashBalance.cents < 0 ? c.negative : c.text);
        theme::drawTextRight(dc, theme::money(r.cashBalance), L.cash, y);
    }

    void PaintEmpty(wxDC& dc, const wxRect& r) override {
        auto& c = colors();
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.textMuted);
        wxString s = "No transactions yet. Buy a holding (B), add shares you already own, or transfer cash in.";
        auto sz = dc.GetTextExtent(s);
        dc.DrawText(s, r.x + (r.width - sz.x) / 2, r.y + 24);
    }

private:
    std::vector<tf::InvRegisterRow> rows_;
    Need need_;
};

// ---------------------------------------------------------------- view

HoldingsView::HoldingsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto& c = colors();
    auto* s = new wxBoxSizer(wxVERTICAL);
    summary_ = new HoldingsSummary(this);
    s->Add(summary_, 0, wxEXPAND);

    auto* bar = new wxPanel(this);
    bar->SetBackgroundColour(c.appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    holdTitle_ = new wxStaticText(bar, wxID_ANY, "Holdings");
    holdTitle_->SetFont(theme::fontAt(Font::BodyBold, 11));
    holdTitle_->SetForegroundColour(c.text);
    bar_ = bar;
    auto* holdNote = holdNote_ = new wxStaticText(bar, wxID_ANY, wxEmptyString);
    holdNote->SetFont(theme::font(Font::Small));
    holdNote->SetForegroundColour(c.textMuted);
    holdNote->SetName("holdingsNote");
    bs->Add(holdTitle_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin + 2);
    bs->Add(holdNote, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
    bs->AddStretchSpacer(1);
    auto* more = new FlatButton(bar, wxString(L"More actions \x25BE"), ButtonStyle::Ghost);
    more->SetAccessibleName("More investment actions");
    auto* exportBtn = new FlatButton(bar, "Export", ButtonStyle::Ghost);
    exportBtn->SetAccessibleName("Export the holdings (Ctrl+E)");
    exportBtn->onClick = [this] {
        tf::TableDoc d;
        if (BuildExportDoc(d)) exportui::ExportDoc(this, ctx_, &d);
    };
    auto* prices = new FlatButton(bar, "Enter prices", ButtonStyle::Secondary);
    prices->SetAccessibleName("Enter prices by hand (P)");
    online_ = new FlatButton(bar, wxString(L"\x21BB  Update online"), ButtonStyle::Secondary);
    online_->SetAccessibleName("Update prices online (F9 or U)");
    online_->onClick = [this] { UpdatePricesOnline(); };
    auto* div = new FlatButton(bar, "Dividend", ButtonStyle::Secondary);
    div->SetAccessibleName("Record dividend (D)");
    sell_ = new FlatButton(bar, "Sell", ButtonStyle::Secondary);
    sell_->SetAccessibleName("Sell (S)");
    buy_ = new FlatButton(bar, "+ Buy", ButtonStyle::Primary);
    buy_->SetAccessibleName("Buy (B)");
    more->onClick = [this, more] {
        wxMenu m;
        // buttons folded away for lack of room come first
        for (size_t i = 0; i < folds_.size(); ++i)
            if (!folds_[i].button->IsShown()) m.Append(300 + static_cast<int>(i), folds_[i].menuLabel);
        if (m.GetMenuItemCount()) m.AppendSeparator();
        const tf::InvAction acts[] = {tf::InvAction::Reinvest, tf::InvAction::Interest, tf::InvAction::Fee,
                                      tf::InvAction::TransferIn, tf::InvAction::TransferOut, tf::InvAction::AddShares,
                                      tf::InvAction::RemoveShares, tf::InvAction::Split};
        const char* labels[] = {"&Reinvest dividend...", "&Interest...", "&Fee...", "Transfer cash &in...", "Transfer cash &out...",
                                "&Add shares (already owned)...", "Re&move shares...", "Stock s&plit..."};
        m.Append(203, "&Lots of the selected holding...\tL");
        m.AppendSeparator();
        for (int i = 0; i < 8; ++i) m.Append(100 + i, labels[i]);
        m.AppendSeparator();
        m.Append(201, "Price &history...\tH");
        m.Append(202, "Online &quote settings...");
        m.Append(200, "&Edit security...");
        int id = more->GetPopupMenuSelectionFromUser(m, wxPoint(0, more->GetSize().y + 2));
        if (id >= 300 && id < 300 + static_cast<int>(folds_.size())) folds_[id - 300].button->Click();
        else if (id >= 100 && id < 108) StartAction(acts[id - 100]);
        else if (id == 200) EditSelectedSecurity();
        else if (id == 201) ShowPriceHistory();
        else if (id == 202) ShowQuoteSettings();
        else if (id == 203) ShowLots();
    };
    prices->onClick = [this] { UpdatePrices(); };
    div->onClick = [this] { StartAction(tf::InvAction::Dividend); };
    sell_->onClick = [this] { StartAction(tf::InvAction::Sell); };
    // the toolbar button starts empty: most buys are of something new or chosen by typing
    buy_->onClick = [this] { StartAction(tf::InvAction::Buy, false); };
    bs->Add(exportBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(more, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(prices, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(online_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(div, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(sell_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(buy_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin);
    bar->SetSizer(bs);
    bar->SetMinSize(wxSize(-1, 48));
    folds_ = {{exportBtn, "E&xport...	Ctrl+E"},
              {prices, "Enter &prices by hand...	P"},
              {online_, "Update prices o&nline	U"},
              {div, "&Dividend...	D"}};
    bar->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        FitToolbar();
    });
    s->Add(bar, 0, wxEXPAND);

    holdings_ = new HoldingsTable(this);
    holdings_->hoverEnabled = !ctx.screenshotMode;
    holdings_->SetName("Holdings");
    s->Add(holdings_, 0, wxEXPAND | wxLEFT | wxRIGHT, kMargin);

    auto* tbar = new wxPanel(this);
    tbar->SetBackgroundColour(c.appBg);
    auto* ts = new wxBoxSizer(wxHORIZONTAL);
    auto* tTitle = new wxStaticText(tbar, wxID_ANY, "Transactions");
    tTitle->SetFont(theme::fontAt(Font::BodyBold, 11));
    tTitle->SetForegroundColour(c.text);
    auto* tNote = new wxStaticText(tbar, wxID_ANY, wxEmptyString);
    tNote->SetFont(theme::font(Font::Small));
    tNote->SetForegroundColour(c.textMuted);
    tNote->SetName("txnNote");
    ts->Add(tTitle, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin + 2);
    ts->Add(tNote, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
    tbar->SetSizer(ts);
    tbar->SetMinSize(wxSize(-1, 46));
    s->Add(tbar, 0, wxEXPAND);

    txns_ = new InvTxnTable(this);
    txns_->hoverEnabled = !ctx.screenshotMode;
    txns_->isEquity = [this](tf::Id id) {
        auto* a = ctx_.ledger->account(id);
        return a && a->type == tf::AccountType::Equity;
    };
    txns_->SetName("Investment transactions");
    s->Add(txns_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, kMargin);
    SetSizer(s);

    holdings_->onActivate = [this](int r) {
        if (holdings_->HoldingAt(r) >= 0) ShowPriceHistory();
        else if (holdings_->IsCashRow(r)) StartAction(tf::InvAction::TransferIn);
    };
    holdings_->onMenu = [this](int r, wxPoint pt) {
        wxMenu m;
        bool h = holdings_->HoldingAt(r) >= 0;
        m.Append(1, h ? "&Buy more...\tB" : "&Buy...\tB");
        m.Append(2, "&Sell...\tS")->Enable(h);
        m.Append(3, "&Dividend...\tD");
        m.Append(4, "&Reinvest dividend...")->Enable(h);
        m.Append(5, "Stock s&plit...")->Enable(h);
        m.Append(6, "Re&move shares...")->Enable(h);
        m.AppendSeparator();
        m.Append(11, "Update prices &online\tU");
        m.Append(7, "Enter &prices by hand...\tP");
        m.Append(12, "Price &history...\tEnter")->Enable(h);
        m.Append(13, "&Lots...\tL")->Enable(h);
        m.Append(8, "&Edit security...")->Enable(h);
        m.AppendSeparator();
        m.Append(9, "Transfer cash &in...");
        m.Append(10, "Transfer cash &out...");
        int id = holdings_->GetPopupMenuSelectionFromUser(m, pt);
        switch (id) {
            case 1: StartAction(tf::InvAction::Buy); break;
            case 2: StartAction(tf::InvAction::Sell); break;
            case 3: StartAction(tf::InvAction::Dividend); break;
            case 4: StartAction(tf::InvAction::Reinvest); break;
            case 5: StartAction(tf::InvAction::Split); break;
            case 6: StartAction(tf::InvAction::RemoveShares); break;
            case 7: UpdatePrices(); break;
            case 8: EditSelectedSecurity(); break;
            case 9: StartAction(tf::InvAction::TransferIn); break;
            case 10: StartAction(tf::InvAction::TransferOut); break;
            case 11: UpdatePricesOnline(); break;
            case 12: ShowPriceHistory(); break;
            case 13: ShowLots(); break;
            default: break;
        }
    };
    txns_->onActivate = [this](int r) {
        if (auto* row = txns_->Row(r)) EditTxn(row->txnId);
    };
    txns_->onKey = [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_DELETE || e.GetKeyCode() == WXK_NUMPAD_DELETE) {
            if (auto* row = txns_->Row(txns_->Selection())) DeleteTxn(row->txnId);
            return true;
        }
        if (e.GetKeyCode() == WXK_INSERT) {
            StartAction(tf::InvAction::Buy);
            return true;
        }
        return false;
    };
    txns_->onMenu = [this](int r, wxPoint pt) {
        wxMenu m;
        const auto* row = txns_->Row(r);
        m.Append(1, "&Edit transaction...\tEnter")->Enable(row != nullptr);
        m.Append(2, "&Delete transaction\tDel")->Enable(row != nullptr);
        m.AppendSeparator();
        int nAtt = row ? static_cast<int>(tf::attachmentsFor(*ctx_.ledger, row->txnId).size()) : 0;
        m.Append(4, nAtt ? wxString::Format(L"View &attachments (%d)\x2026\tCtrl+Shift+A", nAtt) : wxString(L"Attach &file\x2026\tCtrl+Shift+A"))
            ->Enable(row != nullptr);
        m.Append(5, "&Paste as attachment\tCtrl+Shift+V")->Enable(row != nullptr);
        bool disposal = row && (row->action == tf::InvAction::Sell || row->action == tf::InvAction::RemoveShares) && row->stored;
        if (disposal) {
            m.AppendSeparator();
            m.Append(6, "Change &lots of this sale...");
        }
        m.AppendSeparator();
        m.Append(3, "&New transaction...\tIns");
        tf::Id txn = row ? row->txnId : tf::kNoId;
        int id = txns_->GetPopupMenuSelectionFromUser(m, pt);
        if (id == 1 && row) EditTxn(txn);
        else if (id == 2 && row) DeleteTxn(txn);
        else if (id == 3) StartAction(tf::InvAction::Buy);
        else if (id == 4 && txn) attachui::Attachments(this, ctx_, txn);
        else if (id == 5 && txn) attachui::Paste(ctx_, txn);
        else if (id == 6 && txn) ChangeLotsOfSale(txn);
    };
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (!HandleKey(e)) e.Skip();
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this] { Layout_(); });
    });
    // an online update running in the background shows its progress in the note
    quoteui::SetProgressListener(this, [this] { UpdateNote(); });
}

HoldingsView::~HoldingsView() { quoteui::RemoveProgressListener(this); }

void HoldingsView::ShowLots() {
    int r = holdings_->Selection();
    int h = holdings_->HoldingAt(r);
    tf::Id target = h >= 0 ? port_.holdings[static_cast<size_t>(h)].accountId : account_;
    ctx_.navigate(NavRequest{ViewId::Lots, target});
}

void HoldingsView::ChangeLotsOfSale(tf::Id saleTxnId) {
    NavRequest r{ViewId::Lots, tf::holdingOfSale(*ctx_.ledger, saleTxnId)};
    r.txnId = saleTxnId;
    r.state = "reassign";
    ctx_.navigate(r);
}

tf::Id HoldingsView::SelectedTransaction() const {
    const auto* row = txns_ ? txns_->Row(txns_->Selection()) : nullptr;
    return row ? row->txnId : tf::kNoId;
}

bool HoldingsView::HandleKey(wxKeyEvent& e) {
    // single-letter actions while focus is on the tables (never while typing in a field)
    wxWindow* f = FindFocus();
    if (f != holdings_ && f != txns_) return false;
    if (e.HasAnyModifiers()) return false;
    switch (e.GetKeyCode()) {
        case 'B': StartAction(tf::InvAction::Buy); return true;
        case 'S': StartAction(tf::InvAction::Sell); return true;
        case 'D': StartAction(tf::InvAction::Dividend); return true;
        case 'P': UpdatePrices(); return true;
        case 'U': UpdatePricesOnline(); return true;
        case 'H': ShowPriceHistory(); return true;
        case 'L': ShowLots(); return true;
        case 'N': StartAction(tf::InvAction::Buy); return true;
        default: return false;
    }
}

bool HoldingsView::BuildExportDoc(tf::TableDoc& out) const {
    if (!ctx_.ledger->account(account_)) return false;
    tf::Date asOf = ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today();
    out = tf::docFromPortfolio(*ctx_.ledger, port_, asOf);
    return true;
}

wxString HoldingsView::Title() const {
    auto* a = ctx_.ledger->account(account_);
    return a ? theme::u8(a->name) : wxString("Holdings");
}

void HoldingsView::Navigate(const NavRequest& req) {
    tf::Id inv = tf::investmentAccountOf(*ctx_.ledger, req.accountId);
    if (inv != tf::kNoId && inv != account_) {
        account_ = inv;
        holdings_->ClearSelection();
        txns_->ClearSelection();
        Reload();
    }
}

void HoldingsView::Reload() {
    auto& L = *ctx_.ledger;
    auto* a = L.account(account_);
    if (!a || !tf::isInvestmentAccount(*a)) {
        account_ = tf::kNoId;
        for (auto& x : L.accounts())
            if (tf::isInvestmentAccount(x) && !x.hidden) { account_ = x.id; break; }
        a = L.account(account_);
    }
    if (!a) {
        port_ = tf::Portfolio();
        holdings_->Set(port_);
        txns_->Set({});
        return;
    }
    tf::Date today = todayOf(ctx_);
    tf::Date last = L.lastTransactionDate();
    port_ = tf::portfolio(L, account_, std::nullopt, (last.valid() && last > today ? last : today).year());
    HoldingsSummaryData d;
    d.name = theme::u8(a->name);
    d.kind = a->hidden ? wxString("Investment account, closed") : wxString("Investment account");
    d.caption = "Cash + market value";
    if (!a->description.empty()) d.caption += wxString(L"  \x00B7  ") + theme::u8(a->description);
    d.p = port_;
    // account value over time: weekly points through the later of today and the last entry
    auto reg = tf::investmentRegister(L, account_);
    if (!reg.empty()) {
        tf::Date first = reg.front().date;
        tf::Date end = std::max(today, reg.back().date);
        std::vector<tf::Id> kids;
        for (auto* ch : L.children(account_))
            if (tf::isSecurityAccount(*ch)) kids.push_back(ch->id);
        int days = end.toDays() - first.toDays();
        int step = std::max(1, days / 48);
        for (int k = 0;; k += step) {
            tf::Date dt = first.addDays(std::min(k, days));
            tf::Money v = L.balance(account_, dt, false);
            auto mv = tf::marketValues(L, dt);
            for (auto id : kids) {
                auto it = mv.find(id);
                if (it != mv.end()) v += it->second;
            }
            d.series.push_back({dt, v});
            if (k >= days) break;
        }
    }
    summary_->Set(d);
    holdings_->Set(port_);
    txns_->Set(reg);
    int n = static_cast<int>(port_.holdings.size());
    UpdateNote();
    if (auto* tn = FindWindowByName("txnNote", this))
        static_cast<wxStaticText*>(tn)->SetLabel(wxString::Format(reg.size() == 1 ? "%zu entry" : "%zu entries", reg.size()) +
                                                 wxString(L"  \x00B7  newest first  \x00B7  Enter edits, Delete removes"));
    sell_->SetEnabledLook(n > 0);
    Layout_();
}

void HoldingsView::UpdateNote() {
    int n = static_cast<int>(port_.holdings.size());
    tf::Date priced;
    for (auto& h : port_.holdings)
        if (h.priced && h.priceDate > priced) priced = h.priceDate;
    wxString note = wxString::Format(n == 1 ? "%d position" : "%d positions", n);
    if (priced.valid()) note += wxString(L"  \x00B7  prices as of ") + theme::date(priced);
    wxString running = quoteui::RunningText();
    wxString stamp = quoteui::UpdatedStamp(ctx_);
    if (!running.empty()) note += wxString(L"  \x00B7  ") + running;
    else if (!stamp.empty()) note += wxString(L"  \x00B7  ") + stamp;
    {
        tf::LotMethod m = tf::accountLotMethod(*ctx_.ledger, account_);
        static const wchar_t* says[] = {L"first in, first out", L"last in, first out", L"highest cost first", L"lowest cost first", L"specific lots"};
        note += wxString(L"  \x00B7  lots ") + says[static_cast<int>(m)] + " (L)";
    }
    if (auto* hn = FindWindowByName("holdingsNote", this)) {
        auto* st = static_cast<wxStaticText*>(hn);
        if (st->GetLabel() != note) {
            st->SetLabel(note);
            FitToolbar();
        }
    }
    if (online_) online_->SetEnabledLook(running.empty());
}

void HoldingsView::FitToolbar() {
    if (!bar_ || folds_.empty()) return;
    int avail = bar_->GetClientSize().x;
    if (avail <= 0) return;
    auto* bs = bar_->GetSizer();
    bool changed = false;
    auto show = [&](wxWindow* w, bool on) {
        if (w->IsShown() != on) { w->Show(on); changed = true; }
    };
    for (auto& f : folds_) show(f.button, true);
    show(holdNote_, true);
    // fold the export and hand-entered prices first, then the note, then the rest
    wxWindow* order[] = {folds_[0].button, folds_[1].button, holdNote_, folds_[2].button, folds_[3].button};
    for (wxWindow* w : order) {
        if (bs->GetMinSize().x <= avail) break;
        show(w, false);
    }
    if (changed) bar_->Layout();
}

void HoldingsView::Layout_() {
    // holdings get the room they need, up to about half of what is left below the toolbar
    int avail = GetClientSize().y - kSummaryH - 48 - 46 - kMargin;
    int want = holdings_->FitHeight();
    int minTxns = kHeadH + 4 * kTxnRowH + 2;
    int h = std::max(kHeadH + 3 * kHoldRowH, std::min(want, avail - minTxns));
    holdings_->SetMinSize(wxSize(-1, h));
    holdings_->SetMaxSize(wxSize(-1, h));
    Layout();
    Refresh();
}

bool HoldingsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "selected") {
        holdings_->Select(0);
        return true;
    }
    return false;
}

tf::Id HoldingsView::SelectedSecurity() const {
    int r = holdings_->HoldingAt(holdings_->Selection());
    return r >= 0 ? port_.holdings[r].security.id : tf::kNoId;
}

void HoldingsView::StartAction(tf::InvAction a, bool fromSelection) {
    if (account_ == tf::kNoId) return;
    Return from = Origin();
    // start from the selected holding; with none selected the symbol starts empty (type it)
    tf::Id sec = fromSelection && tf::actionUsesSecurity(a) ? SelectedSecurity() : tf::kNoId;
    tf::Id saved = tf::kNoId;
    invui::NewTransaction(this, ctx_, account_, a, sec, &saved);
    RefocusAfterTxn(from, saved);
}

void HoldingsView::UpdatePrices() {
    if (account_ == tf::kNoId) return;
    Return from = Origin();
    invui::UpdatePrices(this, ctx_, account_, SelectedSecurity());
    Refocus(from);  // prices can reorder the holdings: the same holding stays selected
}

void HoldingsView::UpdatePricesOnline() {
    Return from = Origin();
    quoteui::UpdateOnline(this, ctx_);
    Refocus(from);
}

void HoldingsView::ShowPriceHistory() {
    tf::Id sec = SelectedSecurity();
    if (sec == tf::kNoId && !port_.holdings.empty()) sec = port_.holdings.front().security.id;
    if (sec == tf::kNoId) {
        auto all = tf::securities(*ctx_.ledger);
        if (all.empty()) return;
        sec = all.front().id;
    }
    Return from = Origin();
    quoteui::PriceHistory(this, ctx_, sec, account_);
    if (!from.txns) {
        from.sec = sec;
        from.cash = false;
    }
    Refocus(from);
}

void HoldingsView::ShowQuoteSettings() {
    Return from = Origin();
    quoteui::QuoteSettings(this, ctx_, SelectedSecurity());
    Refocus(from);
}

void HoldingsView::EditSelectedSecurity() {
    tf::Id sec = SelectedSecurity();
    if (sec == tf::kNoId && !port_.holdings.empty()) sec = port_.holdings.front().security.id;
    if (sec == tf::kNoId) return;
    Return from = Origin();
    invui::EditSecurity(this, ctx_, account_, sec);
    if (!from.txns) {
        from.sec = sec;
        from.cash = false;
    }
    Refocus(from);
}

void HoldingsView::EditTxn(tf::Id txnId) {
    Return from;
    from.txns = true;
    from.txn = txnId;
    from.txnRow = std::max(0, txns_->RowOf(txnId));
    invui::EditTransaction(this, ctx_, account_, txnId);
    Refocus(from);  // the edited row, or the row now in its place when the form deleted it
}

void HoldingsView::DeleteTxn(tf::Id txnId) {
    Return from;
    from.txns = true;
    from.txn = txnId;
    from.txnRow = txns_->Selection();
    invui::DeleteTransaction(this, ctx_, account_, txnId);
    Refocus(from);  // keep the cursor where the row was
}

HoldingsView::Return HoldingsView::Origin() const {
    Return r;
    wxWindow* f = FindFocus();
    if (f == txns_ && txns_->Row(txns_->Selection())) {
        r.txns = true;
        r.txn = txns_->Row(txns_->Selection())->txnId;
        r.txnRow = txns_->Selection();
        return r;
    }
    r.sec = SelectedSecurity();
    r.cash = holdings_->IsCashRow(holdings_->Selection());
    return r;
}

void HoldingsView::Refocus(const Return& r) {
    auto apply = [this, r] {
        if (!IsShownOnScreen()) return;
        if (r.txns) {
            int row = r.txn != tf::kNoId ? txns_->RowOf(r.txn) : -1;
            if (row < 0 && r.txnRow >= 0) row = r.txnRow;  // gone: the row now in its place
            if (row >= 0) {
                txns_->Select(row);
                if (txns_->Selection() != row) txns_->Select(row - 1);
            }
            txns_->SetFocus();
            return;
        }
        int row = r.sec != tf::kNoId ? holdings_->RowOfSecurity(r.sec) : r.cash ? holdings_->CashRow() : -1;
        if (row < 0 && r.txn != tf::kNoId && txns_->RowOf(r.txn) >= 0) {
            // the holding is gone (sold out): show the transaction instead
            txns_->Select(txns_->RowOf(r.txn));
            txns_->SetFocus();
            return;
        }
        if (row >= 0) holdings_->Select(row);
        holdings_->SetFocus();
    };
    apply();
    CallAfter(apply);
}

void HoldingsView::RefocusAfterTxn(const Return& from, tf::Id saved) {
    if (saved == tf::kNoId) return Refocus(from);
    Return r;
    r.txns = from.txns;
    r.txn = saved;
    if (!r.txns) {
        auto t = tf::invTxn(*ctx_.ledger, saved, account_);
        if (t && tf::actionUsesSecurity(t->action)) r.sec = t->securityId;
        else r.cash = true;
    }
    Refocus(r);
}
