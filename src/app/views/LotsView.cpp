#include "views/LotsView.h"

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

#include "Commands.h"
#include "Forms.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr int kMargin = 24;
constexpr int kSummaryH = 112;
constexpr int kHeadH = 34;
constexpr int kLotRowH = 50;
constexpr int kSaleRowH = 34;

const wxFont& statFont() {
    static wxFont f = theme::fontAt(Font::NumericBold, 13);
    return f;
}
wxString qtyText(int64_t q) { return theme::u8(tf::formatQty(q)); }
wxString priceText(int64_t p) { return theme::u8(tf::formatPrice(p)); }
tf::Date todayOf(const AppContext& ctx) { return ctx.screenshotMode && ctx.today.valid() ? ctx.today : tf::Date::today(); }
wxColour gainColour(tf::Money m) {
    auto& c = colors();
    return m.cents > 0 ? c.positive : m.cents < 0 ? c.negative : c.textMuted;
}
wxString pctOf(tf::Money part, tf::Money whole) {
    if (whole.cents == 0) return wxString(L"\x2013");
    double v = 100.0 * static_cast<double>(part.cents) / static_cast<double>(whole.cents);
    return wxString::Format(v > 0.049 ? "+%.1f%%" : "%.1f%%", v);
}
wxString daysText(int d) { return wxString::Format(d == 1 ? "%d day" : "%d days", d); }

// A small rounded label ("Short term", "FIFO").
int drawChip(wxDC& dc, const wxString& text, int x, int cy, const wxColour& fg, const wxColour& bg) {
    dc.SetFont(theme::font(Font::SmallBold));
    auto sz = dc.GetTextExtent(text);
    wxRect r(x, cy - sz.y / 2 - 3, sz.x + 14, sz.y + 6);
    theme::fillRoundRect(dc, r, r.height / 2, bg);
    dc.SetTextForeground(fg);
    dc.DrawText(text, x + 7, cy - sz.y / 2);
    return r.width;
}

void termChip(wxDC& dc, bool longTerm, int x, int cy) {
    auto& c = colors();
    if (longTerm) drawChip(dc, "Long term", x, cy, theme::blend(c.positive, c.text, 0.25), c.positiveSoft);
    else drawChip(dc, "Short term", x, cy, theme::blend(c.warning, c.text, 0.35), c.warningSoft);
}

// ---------------------------------------------------------------- a card-styled table

class TableBase : public wxWindow {
public:
    TableBase(wxWindow* parent, const wxString& accName)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          accName_(accName) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetName(accName);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { ClampScroll(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (sel_ < 0) Move(1);
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(SelectableFor(r));
            if (r >= 0 && onClick) onClick(SelectableFor(r), e.GetPosition());
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0 && onActivate) {
                Select(SelectableFor(r));
                if (sel_ >= 0) onActivate(sel_);
            }
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(SelectableFor(r));
            if (onMenu) onMenu(sel_, e.GetPosition());
        });
        Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
            if (e.GetPosition() != wxDefaultPosition) { e.Skip(); return; }
            if (onMenu) onMenu(sel_, sel_ >= 0 ? wxPoint(60, RowY(sel_) + RowH(sel_) / 2) : wxPoint(60, HeadH()));
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / e.GetWheelDelta() * 34 * 3;
            ClampScroll();
            Refresh();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = hoverEnabled ? RowAt(e.GetPosition()) : -1;
            if (r >= 0) r = SelectableFor(r);
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_DOWN: Move(1); return;
                case WXK_UP: Move(-1); return;
                case WXK_PAGEDOWN: Move(8); return;
                case WXK_PAGEUP: Move(-8); return;
                case WXK_HOME: sel_ = -1; Move(1); return;
                case WXK_END: sel_ = RowCount(); Move(-1); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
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
            long s = Selectable(id - 1) ? wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE : 0L;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->rect = [this](int id) { return wxRect(0, RowY(id - 1), GetClientSize().x, RowH(id - 1)); };
        acc->action = [this](int id) {
            if (id > 0 && Selectable(id - 1)) {
                SetFocus();
                Select(id - 1);
                if (onActivate) onActivate(id - 1);
            }
        };
        acc->actionName = [this](int) { return actionName_; };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->description = [this](int id) { return id == 0 ? hint_ : wxString(); };
        SetAccessible(acc);
    }

    std::function<void(int)> onActivate;
    std::function<void(int, wxPoint)> onMenu;
    std::function<void(int, wxPoint)> onClick;
    std::function<bool(wxKeyEvent&)> onKey;
    std::function<void(int)> onSelect;
    bool hoverEnabled = true;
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
    void SetActionName(const wxString& a) { actionName_ = a; }
    int ContentHeight() const {
        int h = HeadH() + 2;
        for (int r = 0; r < RowCount(); ++r) h += RowH(r);
        return h;
    }
    void ResetRows() {
        if (sel_ >= RowCount()) sel_ = -1;
        ClampScroll();
        Refresh();
    }

protected:
    virtual int RowCount() const = 0;
    virtual int RowH(int r) const = 0;
    virtual int HeadH() const { return kHeadH; }
    virtual bool Selectable(int r) const { return r >= 0 && r < RowCount(); }
    virtual int SelectableFor(int r) const { return Selectable(r) ? r : -1; }  // a child row -> its parent
    virtual wxString RowSpoken(int r) const = 0;
    virtual void PaintHeader(wxDC& dc, const wxRect& r) = 0;
    virtual void PaintRow(wxDC& dc, int row, const wxRect& r, bool selected) = 0;
    virtual void PaintEmpty(wxDC&, const wxRect&) {}
    virtual void PaintBelow(wxDC&, const wxRect&) {}  // the free space under the last row
    virtual bool InSelection(int r) const { return r == sel_; }  // child rows of the selected row

    int RowY(int r) const {
        int y = HeadH() - scroll_;
        for (int i = 0; i < r && i < RowCount(); ++i) y += RowH(i);
        return y;
    }
    int RowAt(const wxPoint& p) const {
        if (p.y < HeadH()) return -1;
        int y = HeadH() - scroll_;
        for (int i = 0; i < RowCount(); ++i) {
            if (p.y >= y && p.y < y + RowH(i)) return i;
            y += RowH(i);
        }
        return -1;
    }
    void ClampScroll() { scroll_ = std::clamp(scroll_, 0, std::max(0, ContentHeight() - GetClientSize().y)); }
    void EnsureVisible(int r) {
        int y = RowY(r) + scroll_;
        int h = GetClientSize().y;
        if (y - scroll_ < HeadH()) scroll_ = y - HeadH();
        else if (y + RowH(r) - scroll_ > h - 2) scroll_ = y + RowH(r) - h + 2;
        ClampScroll();
    }
    void Move(int d) {
        int n = RowCount();
        if (!n) return;
        int r = sel_ < 0 ? (d > 0 ? -1 : n) : sel_;
        int step = d > 0 ? 1 : -1, left = std::abs(d), best = sel_;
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
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        dc.SetClippingRegion(wxRect(1, HeadH(), card.width - 2, card.height - HeadH() - 1));
        int n = RowCount();
        int y = HeadH() - scroll_;
        for (int r = 0; r < n; ++r) {
            int h = RowH(r);
            if (y + h >= HeadH() && y <= card.height) {
                wxRect rr(1, y, card.width - 2, h);
                bool selected = InSelection(r);
                if (selected) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(c.rowSelected));
                    dc.DrawRectangle(rr);
                    if (r == sel_ && HasFocus() && theme::focusRings()) {
                        dc.SetBrush(wxBrush(c.accent));
                        dc.DrawRectangle(rr.x, rr.y, 3, rr.height);
                    }
                } else if (hover_ >= 0 && (r == hover_ || SelectableFor(r) == hover_)) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(c.rowHover));
                    dc.DrawRectangle(rr);
                }
                PaintRow(dc, r, rr, selected);
            }
            y += h;
        }
        if (n == 0) PaintEmpty(dc, wxRect(1, HeadH(), card.width - 2, card.height - HeadH() - 1));
        else if (y < card.height - 60) PaintBelow(dc, wxRect(1, y, card.width - 2, card.height - y - 1));
        dc.DestroyClippingRegion();
        PaintHeader(dc, wxRect(1, 1, card.width - 2, HeadH() - 1));
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, HeadH() - 1, card.width - 1, HeadH() - 1);
        int total = ContentHeight();
        if (total > card.height && card.height > HeadH() + 20) {
            int track = card.height - HeadH() - 8;
            int thumb = std::max(24, track * (card.height - HeadH()) / std::max(1, total - HeadH()));
            int maxScroll = total - card.height;
            int ty = HeadH() + 4 + (track - thumb) * scroll_ / std::max(1, maxScroll);
            theme::fillRoundRect(dc, wxRect(card.width - 7, ty, 4, thumb), 2, c.borderStrong);
        }
    }
    wxString accName_, hint_, actionName_ = "Open";
};

void headerText(wxDC& dc, const wxRect& r, const wxString& s, int x, bool right) {
    dc.SetFont(theme::font(Font::SmallBold));
    dc.SetTextForeground(colors().textMuted);
    int y = r.y + (r.height - dc.GetTextExtent("A").y) / 2;
    if (right) theme::drawTextRight(dc, s, x, y);
    else dc.DrawText(s, x, y);
}

}  // namespace

// ---------------------------------------------------------------- summary band

class LotsSummary : public wxWindow {
public:
    explicit LotsSummary(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kSummaryH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH));
        Bind(wxEVT_PAINT, &LotsSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Spoken(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(const tf::HoldingLots& h, const wxString& account, tf::Money unrealShort, tf::Money unrealLong, int openLots) {
        h_ = h;
        account_ = account;
        uShort_ = unrealShort;
        uLong_ = unrealLong;
        open_ = openLots;
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }
    wxString Spoken() const {
        return wxString::Format("%s lots in %s: %s shares in %d open lots, market value %s, cost basis %s, unrealized gain %s, realized gain %s",
                                theme::u8(h_.security.symbol), account_, qtyText(h_.qty), open_, theme::money(h_.value), theme::money(h_.cost),
                                theme::moneySigned(h_.unrealized), theme::moneySigned(h_.realized));
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        int x0 = kMargin + 2;
        wxString title = theme::u8(h_.security.symbol);
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        dc.DrawText(title, x0, 16);
        auto tsz = dc.GetTextExtent(title);
        wxString kind = (h_.security.name.empty() ? wxString() : theme::u8(h_.security.name) + wxString(L" \x00B7 ")) + "lots in " + account_;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        auto ksz = dc.GetTextExtent(kind);
        dc.DrawText(kind, x0 + tsz.x + 10, 16 + tsz.y - ksz.y - 3);
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(c.text);
        wxString val = theme::money(h_.value, true);
        dc.DrawText(val, x0 - 1, 46);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString cap = h_.priced ? "at " + priceText(h_.price) + " on " + theme::date(h_.priceDate) : wxString("at average cost (no price yet)");
        dc.DrawText(cap, x0, 86);
        int heroRight = x0 + std::max({dc.GetTextExtent(val).x + 30, tsz.x + 10 + ksz.x, dc.GetTextExtent(cap).x + 10, 170});

        struct Stat {
            wxString label, value, caption;
            wxColour valueColour;
        };
        wxString dot(L" \x00B7 ");
        std::vector<Stat> stats;
        stats.push_back({"Shares held", qtyText(h_.qty), wxString::Format(open_ == 1 ? "in %d open lot" : "in %d open lots", open_), c.text});
        stats.push_back({"Cost basis", theme::money(h_.cost),
                         h_.qty > 0 ? "average " + priceText(tf::priceOf(h_.cost, h_.qty)) + " a share" : wxString("nothing held"), c.text});
        stats.push_back({"Unrealized gain", theme::moneySigned(h_.unrealized),
                         "short " + theme::moneySigned(uShort_) + dot + "long " + theme::moneySigned(uLong_), gainColour(h_.unrealized)});
        stats.push_back({"Realized gain", theme::moneySigned(h_.realized),
                         "short " + theme::moneySigned(h_.realizedShort) + dot + "long " + theme::moneySigned(h_.realizedLong),
                         gainColour(h_.realized)});
        int x = std::max(heroRight + 40, x0 + 240);
        for (auto& st : stats) {
            dc.SetFont(theme::font(Font::Small));
            int w = std::max({130, dc.GetTextExtent(st.label).x, dc.GetTextExtent(st.caption).x});
            dc.SetFont(statFont());
            w = std::max(w, dc.GetTextExtent(st.value).x) + 44;
            if (x + w - 24 > sz.x - kMargin) break;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 22, 22, x - 22, 92);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(st.label, x, 22);
            dc.SetFont(statFont());
            dc.SetTextForeground(st.valueColour);
            dc.DrawText(st.value, x, 41);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(st.caption, x, 68);
            x += w;
        }
    }

    tf::HoldingLots h_;
    wxString account_;
    tf::Money uShort_, uLong_;
    int open_ = 0;
};

// ---------------------------------------------------------------- lots table

class LotsTable : public TableBase {
public:
    LotsTable(wxWindow* parent, const AppContext& ctx) : TableBase(parent, "Lots"), ctx_(ctx) {
        SetHint("Every purchase of this security: shares bought and left, cost, value, gain and holding period. Enter shows the sales "
                "that used the lot.");
        SetActionName("Show its sales");
    }
    void Set(const tf::HoldingLots& h) {
        h_ = h;
        order_.clear();
        // open lots first (oldest first), then the closed ones
        for (size_t i = 0; i < h_.lots.size(); ++i)
            if (h_.lots[i].open()) order_.push_back(static_cast<int>(i));
        for (size_t i = 0; i < h_.lots.size(); ++i)
            if (!h_.lots[i].open()) order_.push_back(static_cast<int>(i));
        ResetRows();
    }
    const tf::LotDetail* Lot(int row) const {
        return row >= 0 && row < static_cast<int>(order_.size()) ? &h_.lots[static_cast<size_t>(order_[row])] : nullptr;
    }
    int RowOfLot(tf::Id txn) const {
        for (size_t i = 0; i < order_.size(); ++i)
            if (h_.lots[static_cast<size_t>(order_[i])].txnId == txn) return static_cast<int>(i);
        return -1;
    }
    void Highlight(const std::vector<tf::Id>& lots) {
        highlight_ = lots;
        Refresh();
    }

protected:
    int RowCount() const override { return static_cast<int>(order_.size()) + (order_.empty() ? 0 : 1); }
    int RowH(int r) const override { return r < static_cast<int>(order_.size()) ? kLotRowH : 40; }
    bool Selectable(int r) const override { return r >= 0 && r < static_cast<int>(order_.size()); }

    struct Cols {
        int acquired, bought, left, cps, basis, value, gain, period, right;
    };
    Cols Geo() const {
        int w = GetClientSize().x;
        Cols c{};
        c.right = w - 20;
        c.acquired = 20;
        int periodW = std::clamp(w * 22 / 100, 210, 290);
        c.period = c.right - periodW;  // left edge
        c.gain = c.period - 28;
        c.value = c.gain - 150;
        c.basis = c.value - 130;
        c.cps = c.basis - 130;
        c.left = c.cps - 110;
        c.bought = c.left - 110;
        return c;
    }
    void PaintHeader(wxDC& dc, const wxRect& r) override {
        auto L = Geo();
        headerText(dc, r, "ACQUIRED", L.acquired + 12, false);
        headerText(dc, r, "BOUGHT", L.bought, true);
        headerText(dc, r, "REMAINING", L.left, true);
        headerText(dc, r, "COST / SHARE", L.cps, true);
        headerText(dc, r, "COST BASIS", L.basis, true);
        headerText(dc, r, "MARKET VALUE", L.value, true);
        headerText(dc, r, "UNREALIZED GAIN", L.gain, true);
        headerText(dc, r, "HOLDING PERIOD", L.period, false);
    }
    wxString RowSpoken(int r) const override {
        if (auto* d = Lot(r)) {
            tf::Date today = todayOf(ctx_);
            bool lt = tf::isLongTerm(d->acquired, today);
            return wxString::Format("Lot bought %s, %s shares bought, %s remaining, cost %s a share, basis %s, market value %s, "
                                    "unrealized gain %s, %s%s",
                                    theme::date(d->acquired), qtyText(d->qtyAcquired), qtyText(d->qty), priceText(d->costPerShare),
                                    theme::money(d->remainingCost), theme::money(d->value), theme::moneySigned(d->unrealized),
                                    d->open() ? (lt ? wxString("long term") : wxString("short term")) : wxString("closed"),
                                    d->open() && !lt ? ", long term from " + theme::date(d->longTermDate) : wxString());
        }
        return wxString::Format("Total, %s shares, basis %s, market value %s, unrealized gain %s", qtyText(h_.qty), theme::money(h_.cost),
                                theme::money(h_.value), theme::moneySigned(h_.unrealized));
    }
    void PaintEmpty(wxDC& dc, const wxRect& r) override {
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(colors().textMuted);
        dc.DrawText("No shares of this security were bought in this account.", r.x + 30, r.y + 16);
    }
    void PaintRow(wxDC& dc, int row, const wxRect& r, bool) override {
        auto& c = colors();
        auto L = Geo();
        if (row > 0) {
            dc.SetPen(wxPen(row == static_cast<int>(order_.size()) ? c.borderStrong : c.border));
            dc.DrawLine(r.x + (row == static_cast<int>(order_.size()) ? 0 : 16), r.y, r.GetRight(), r.y);
        }
        const int top = r.y + 8, low = r.y + 28, mid = r.y + (r.height - 18) / 2;
        if (row == static_cast<int>(order_.size())) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(r.x, r.y + 1, r.width, r.height - 1);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            int open = 0;
            for (auto& d : h_.lots) open += d.open() ? 1 : 0;
            dc.DrawText(wxString::Format(open == 1 ? "Total, %d open lot" : "Total, %d open lots", open), L.acquired + 12, mid);
            dc.SetFont(theme::font(Font::NumericBold));
            theme::drawTextRight(dc, qtyText(h_.qty), L.left, mid);
            if (h_.qty > 0) {
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, priceText(tf::priceOf(h_.cost, h_.qty)), L.cps, mid);
            }
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, theme::money(h_.cost), L.basis, mid);
            theme::drawTextRight(dc, theme::money(h_.value), L.value, mid);
            dc.SetTextForeground(gainColour(h_.unrealized));
            theme::drawTextRight(dc, theme::moneySigned(h_.unrealized), L.gain, mid);
            return;
        }
        const auto& d = *Lot(row);
        bool closed = !d.open();
        bool hl = std::find(highlight_.begin(), highlight_.end(), d.txnId) != highlight_.end();
        wxColour main = closed ? c.textFaint : c.text;
        // colour bar: the lot's place in the holding
        wxColour bar = closed ? c.border : hl ? c.accent : theme::blend(c.chart[0], c.surface, 0.15);
        theme::fillRoundRect(dc, wxRect(L.acquired, r.y + 10, 4, r.height - 20), 2, bar);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(main);
        dc.DrawText(theme::date(d.acquired), L.acquired + 12, top - 1);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(closed ? c.textFaint : c.textMuted);
        wxString how = d.action == tf::InvAction::Buy ? "Bought" : d.action == tf::InvAction::Reinvest ? "Reinvested dividend" : "Shares added";
        if (d.qtyAcquired > 0) how += " at " + priceText(tf::priceOf(d.cost - d.commission, d.qtyAcquired));
        dc.DrawText(how, L.acquired + 12, low);
        // bought
        dc.SetFont(theme::font(Font::Numeric));
        dc.SetTextForeground(main);
        theme::drawTextRight(dc, qtyText(d.qtyAcquired), L.bought, top);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        theme::drawTextRight(dc, "shares", L.bought, low);
        // remaining
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(main);
        theme::drawTextRight(dc, qtyText(d.qty), L.left, top);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(d.qtySold > 0 ? (closed ? c.textFaint : c.accent) : c.textFaint);
        theme::drawTextRight(dc, closed ? wxString("sold out") : d.qtySold > 0 ? qtyText(d.qtySold) + " sold" : wxString("none sold"), L.left, low);
        // cost per share, basis
        dc.SetFont(theme::font(Font::Numeric));
        dc.SetTextForeground(main);
        theme::drawTextRight(dc, priceText(d.costPerShare), L.cps, top);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        theme::drawTextRight(dc, d.commission.isZero() ? wxString("no commission") : "incl. " + theme::money(d.commission) + " fee", L.cps, low);
        dc.SetFont(theme::font(Font::Numeric));
        dc.SetTextForeground(main);
        theme::drawTextRight(dc, theme::money(closed ? d.cost : d.remainingCost), L.basis, top);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        theme::drawTextRight(dc, closed ? wxString("was the basis") : d.qtySold > 0 ? "of " + theme::money(d.cost) : wxString("as bought"), L.basis, low);
        if (closed) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, wxString(L"\x2014"), L.value, mid + 2);
            dc.SetTextForeground(gainColour(d.realized));
            dc.SetFont(theme::font(Font::Numeric));
            theme::drawTextRight(dc, theme::moneySigned(d.realized), L.gain, top);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, "realized", L.gain, low);
            drawChip(dc, "Closed", L.period, mid + 9, c.textMuted, c.surfaceAlt);
            if (!d.sales.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                dc.DrawText("sold out " + theme::date(d.sales.back().date), L.period + 70, mid + 1);
            }
            return;
        }
        dc.SetFont(theme::font(Font::Numeric));
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, theme::money(d.value), L.value, top);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        theme::drawTextRight(dc, "at " + priceText(h_.price), L.value, low);
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(gainColour(d.unrealized));
        theme::drawTextRight(dc, theme::moneySigned(d.unrealized), L.gain, top);
        dc.SetFont(theme::font(Font::Small));
        theme::drawTextRight(dc, pctOf(d.unrealized, d.remainingCost), L.gain, low);
        // holding period: chip + the date it turns long term, and a bar towards it
        tf::Date today = todayOf(ctx_);
        bool lt = tf::isLongTerm(d.acquired, today);
        termChip(dc, lt, L.period, top + 8);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        int held = std::max(0, today.toDays() - d.acquired.toDays());
        wxString note = lt ? "held " + daysText(held) : "long term " + theme::date(d.longTermDate);
        int chipW = 0;
        {
            dc.SetFont(theme::font(Font::SmallBold));
            chipW = dc.GetTextExtent(lt ? "Long term" : "Short term").x + 14;
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(note, L.period + chipW + 8, top + 1);
        int barW = L.right - L.period;
        int total = std::max(1, d.longTermDate.toDays() - d.acquired.toDays());
        double frac = lt ? 1.0 : std::clamp(static_cast<double>(held) / total, 0.0, 1.0);
        wxRect track(L.period, low + 6, barW, 5);
        theme::fillRoundRect(dc, track, 2, theme::blend(c.border, c.surface, 0.3));
        int fw = static_cast<int>(std::lround(frac * barW));
        if (fw > 0) theme::fillRoundRect(dc, wxRect(track.x, track.y, std::max(fw, 5), 5), 2, lt ? c.positive : c.warning);
    }

private:
    const AppContext& ctx_;
    tf::HoldingLots h_;
    std::vector<int> order_;
    std::vector<tf::Id> highlight_;
};

// ---------------------------------------------------------------- sales table

class SalesTable : public TableBase {
public:
    SalesTable(wxWindow* parent) : TableBase(parent, "Sales and the lots they used") {
        SetHint("Every sale with the lots it used. Enter changes which lots a sale used.");
        SetActionName("Change lots");
    }
    void Set(const tf::HoldingLots& h) {
        h_ = h;
        rows_.clear();
        for (int s = static_cast<int>(h_.sales.size()) - 1; s >= 0; --s) {  // newest first
            rows_.push_back({s, -1});
            for (size_t u = 0; u < h_.sales[static_cast<size_t>(s)].used.size(); ++u) rows_.push_back({s, static_cast<int>(u)});
        }
        ResetRows();
    }
    const tf::SaleDetail* Sale(int row) const {
        return row >= 0 && row < static_cast<int>(rows_.size()) ? &h_.sales[static_cast<size_t>(rows_[row].sale)] : nullptr;
    }
    int RowOfSale(tf::Id txn) const {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].used < 0 && h_.sales[static_cast<size_t>(rows_[i].sale)].txnId == txn) return static_cast<int>(i);
        return -1;
    }
    int SaleCount() const { return static_cast<int>(h_.sales.size()); }
    bool OnChangeLink(int row, const wxPoint& p) const {
        if (row < 0 || row >= static_cast<int>(rows_.size()) || rows_[row].used >= 0) return false;
        return p.x >= Geo().method && p.x <= GetClientSize().x - 10;
    }

protected:
    struct Row {
        int sale;
        int used;  // -1: the sale's own row
    };
    int RowCount() const override { return static_cast<int>(rows_.size()); }
    int RowH(int r) const override { return rows_[static_cast<size_t>(r)].used < 0 ? kLotRowH : kSaleRowH - 2; }
    bool Selectable(int r) const override { return r >= 0 && r < static_cast<int>(rows_.size()) && rows_[static_cast<size_t>(r)].used < 0; }
    int SelectableFor(int r) const override {
        while (r > 0 && !Selectable(r)) --r;
        return Selectable(r) ? r : -1;
    }
    bool InSelection(int r) const override { return sel_ >= 0 && SelectableFor(r) == sel_; }

    struct Cols {
        int sold, lot, shares, proceeds, basis, gain, term, method, right;
    };
    Cols Geo() const {
        int w = GetClientSize().x;
        Cols c{};
        c.right = w - 20;
        c.sold = 20;
        c.method = c.right - 250;  // left edge of the method column
        c.term = c.method - 130;   // left edge
        c.gain = c.term - 30;
        c.basis = c.gain - 140;
        c.proceeds = c.basis - 130;
        c.shares = c.proceeds - 110;
        c.lot = c.sold + 172;
        return c;
    }
    void PaintHeader(wxDC& dc, const wxRect& r) override {
        auto L = Geo();
        headerText(dc, r, "SOLD", L.sold + 12, false);
        headerText(dc, r, "FROM LOT", L.lot, false);
        headerText(dc, r, "SHARES", L.shares, true);
        headerText(dc, r, "PROCEEDS", L.proceeds, true);
        headerText(dc, r, "COST BASIS", L.basis, true);
        headerText(dc, r, "REALIZED GAIN", L.gain, true);
        headerText(dc, r, "TERM", L.term, false);
        headerText(dc, r, "LOTS CHOSEN BY", L.method, false);
    }
    wxString RowSpoken(int r) const override {
        auto& row = rows_[static_cast<size_t>(r)];
        const auto& s = h_.sales[static_cast<size_t>(row.sale)];
        if (row.used < 0)
            return wxString::Format("%s %s %s shares%s on %s, proceeds %s, cost basis %s, realized gain %s, lots chosen by %s",
                                    s.action == tf::InvAction::Sell ? "Sold" : "Removed", theme::u8(h_.security.symbol), qtyText(s.qty),
                                    s.price ? " at " + priceText(s.price) : wxString(), theme::date(s.date), theme::money(s.proceeds),
                                    theme::money(s.basis), theme::moneySigned(s.gain), MethodText(s));
        const auto& u = s.used[static_cast<size_t>(row.used)];
        return wxString::Format("From the lot bought %s: %s shares, cost basis %s", theme::date(u.date), qtyText(u.qty), theme::money(u.cost));
    }
    void PaintEmpty(wxDC& dc, const wxRect& r) override {
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(colors().textMuted);
        dc.DrawText("No sales yet. When you sell, each sale shows here with the lots it used.", r.x + 30, r.y + 14);
    }
    void PaintBelow(wxDC& dc, const wxRect& r) override {
        auto& c = colors();
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(r.x, r.y, r.GetRight(), r.y);
        int x = r.x + 32, y = r.y + 22;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("Choosing lots", x, y);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        const wxString lines[] = {
            wxString(L"Select a sale and press Enter (or Change lots\x2026) to say which shares it sold: type the shares per lot, click Use on a lot, or "
                     L"fill by first in, last in, highest or lowest cost."),
            wxString(L"The preview shows the cost basis and realized gain before and after; saving rewrites the sale\x2019s splits (cash is "
                     L"unchanged) and Ctrl+Z puts the old lots back."),
            wxString(L"Lots held more than a year are long term (lower tax in the US). The lot method above applies to new sales in this "
                     L"account only; past sales keep their lots.")};
        for (auto& t : lines) {
            y += 22;
            theme::drawTextEllipsized(dc, t, x, y, r.width - 64);
        }
    }
    static wxString MethodText(const tf::SaleDetail& s) {
        if (!s.stored) return "FIFO (recorded elsewhere)";
        if (s.specific) return "Specific lots";
        return theme::u8(tf::lotMethodShort(s.method));
    }
    void PaintRow(wxDC& dc, int row, const wxRect& r, bool selected) override {
        auto& c = colors();
        auto L = Geo();
        auto& rw = rows_[static_cast<size_t>(row)];
        const auto& s = h_.sales[static_cast<size_t>(rw.sale)];
        int ty = r.y + (r.height - dc.GetCharHeight()) / 2;
        dc.SetFont(theme::font(Font::Body));
        ty = r.y + (r.height - dc.GetCharHeight()) / 2;
        if (rw.used < 0) {
            if (row > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(r.x, r.y, r.GetRight(), r.y);
            }
            theme::fillRoundRect(dc, wxRect(L.sold, r.y + 9, 4, r.height - 18), 2, s.action == tf::InvAction::Sell ? c.chart[2] : c.chart[1]);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            dc.DrawText(theme::date(s.date), L.sold + 12, r.y + 7);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString what = s.action == tf::InvAction::Sell ? "Sold " + qtyText(s.qty) + " @ " + priceText(s.price) : "Removed " + qtyText(s.qty);
            if (!s.commission.isZero()) what += " less " + theme::money(s.commission);
            theme::drawTextEllipsized(dc, what, L.sold + 12, r.y + 27, L.shares - 40 - L.sold - 12);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            int nLots = static_cast<int>(s.used.size());
            dc.DrawText(wxString::Format(nLots == 1 ? "1 lot" : "%d lots", nLots), L.lot, r.y + 7);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, qtyText(s.qty), L.shares, ty);
            theme::drawTextRight(dc, theme::money(s.proceeds), L.proceeds, ty);
            theme::drawTextRight(dc, theme::money(s.basis), L.basis, ty);
            dc.SetTextForeground(gainColour(s.gain));
            theme::drawTextRight(dc, theme::moneySigned(s.gain), L.gain, ty);
            bool anyLong = false, anyShort = false;
            for (auto& u : s.used) (tf::isLongTerm(u.date, s.date) ? anyLong : anyShort) = true;
            if (anyLong && anyShort) drawChip(dc, "Mixed", L.term, r.y + r.height / 2, c.textMuted, c.surfaceAlt);
            else termChip(dc, anyLong, L.term, r.y + r.height / 2);
            wxString m = MethodText(s);
            int mw = drawChip(dc, m, L.method, r.y + r.height / 2, s.specific ? c.accent : c.textMuted, s.specific ? c.accentSoft : c.surfaceAlt);
            if (s.stored) {
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(selected ? c.accent : theme::blend(c.accent, c.surface, 0.15));
                wxString link = wxString(L"Change lots\x2026");
                dc.DrawText(link, L.method + mw + 14, r.y + (r.height - dc.GetCharHeight()) / 2);
            }
            return;
        }
        const auto& u = s.used[static_cast<size_t>(rw.used)];
        // tree line from the sale
        int cx = L.sold + 18;
        dc.SetPen(wxPen(c.borderStrong));
        bool last = row + 1 >= static_cast<int>(rows_.size()) || rows_[static_cast<size_t>(row) + 1].used < 0;
        dc.DrawLine(cx, r.y - 4, cx, last ? r.y + r.height / 2 : r.GetBottom() + 1);
        dc.DrawLine(cx, r.y + r.height / 2, cx + 10, r.y + r.height / 2);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        int sty = r.y + (r.height - dc.GetCharHeight()) / 2;
        dc.DrawText("held " + daysText(std::max(0, s.date.toDays() - u.date.toDays())), cx + 16, sty);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        dc.DrawText(wxString(L"Lot of ") + theme::date(u.date), L.lot, ty);
        // proceeds of this lot: allocated by shares like the core does (the last lot takes the rest)
        tf::Money proceeds = s.proceeds, gain;
        if (s.action == tf::InvAction::Sell) {
            int64_t total = 0;
            for (auto& x : s.used) total += x.qty;
            tf::Money allocated;
            for (size_t i = 0; i < s.used.size(); ++i) {
                tf::Money part = i + 1 == s.used.size() ? s.proceeds - allocated : tf::Money(tf::mulDivRound(s.proceeds.cents, s.used[i].qty, total));
                allocated += part;
                if (static_cast<int>(i) == rw.used) proceeds = part;
            }
            gain = proceeds - u.cost;
        } else {
            proceeds = u.cost;
        }
        dc.SetFont(theme::font(Font::Numeric));
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, qtyText(u.qty), L.shares, ty);
        theme::drawTextRight(dc, theme::money(proceeds), L.proceeds, ty);
        theme::drawTextRight(dc, theme::money(u.cost), L.basis, ty);
        dc.SetTextForeground(gainColour(gain));
        theme::drawTextRight(dc, theme::moneySigned(gain), L.gain, ty);
        bool lt = tf::isLongTerm(u.date, s.date);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(lt ? c.positive : theme::blend(c.warning, c.text, 0.35));
        dc.DrawText(lt ? "Long term" : "Short term", L.term + 7, sty);
        dc.SetTextForeground(c.textFaint);
        dc.DrawText(priceText(tf::priceOf(u.cost, u.qty)) + " a share", L.method + 7, sty);
    }

private:
    tf::HoldingLots h_;
    std::vector<Row> rows_;
};

// ---------------------------------------------------------------- the reassign card

namespace {

class ReassignCard : public ModalCard {
public:
    ReassignCard(wxWindow* parent, AppContext& ctx, tf::Id sale)
        : ModalCard(parent, "Choose the lots for this sale", {}, 860), ctx_(ctx), sale_(sale) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        holding_ = tf::holdingOfSale(L, sale_);
        lots_ = tf::holdingLots(L, holding_);
        const tf::SaleDetail* s = lots_.sale(sale_);
        auto base = tf::previewLotReassign(L, sale_, s ? s->picks : std::vector<tf::LotPick>{}, s ? s->method : tf::LotMethod::FIFO);
        available_ = base.available;
        qty_ = base.qty;
        gainBefore_ = base.gainBefore;
        basisBefore_ = base.basisBefore;
        if (s) {
            saleDate_ = s->date;
            sell_ = s->action == tf::InvAction::Sell;
            proceeds_ = s->proceeds;
            method_ = s->specific ? tf::LotMethod::Specific : s->method;
            wxString sub = (sell_ ? "Sold " : "Removed ") + qtyText(s->qty) + " " + theme::u8(lots_.security.symbol) +
                           (sell_ ? " @ " + priceText(s->price) : wxString()) + " on " + theme::date(s->date);
            if (sell_) sub += wxString(L"  \x00B7  proceeds ") + theme::money(s->proceeds);
            sub += wxString(L"  \x00B7  now ") + (s->specific ? wxString("specific lots") : theme::u8(tf::lotMethodShort(s->method)));
            SetHeading("Choose the lots for this sale", sub);
        }

        // strategies
        auto* strat = new wxBoxSizer(wxHORIZONTAL);
        auto* sl = B->AddLabel("Fill by", true);
        strat->Add(sl, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
        struct S {
            const char* label;
            tf::LotMethod m;
            const char* acc;
        };
        for (auto st : {S{"First in (FIFO)", tf::LotMethod::FIFO, "Fill first in, first out: the oldest shares first"},
                        S{"Last in (LIFO)", tf::LotMethod::LIFO, "Fill last in, first out: the newest shares first"},
                        S{"Highest cost", tf::LotMethod::HighestCost, "Fill from the highest cost lots first (smallest gain)"},
                        S{"Lowest cost", tf::LotMethod::LowestCost, "Fill from the lowest cost lots first (largest gain)"}}) {
            auto* b = new FlatButton(B, st.label, ButtonStyle::Secondary);
            b->SetAccessibleName(st.acc);
            tf::LotMethod m = st.m;
            b->onClick = [this, m] { FillBy(m); };
            strat->Add(b, 0, wxRIGHT, 6);
        }
        auto* clear = new FlatButton(B, "Clear", ButtonStyle::Ghost);
        clear->SetAccessibleName("Clear every lot's shares");
        clear->onClick = [this] {
            filling_ = true;
            for (auto& r : rows_) r.text->ChangeValue("");
            filling_ = false;
            method_ = tf::LotMethod::Specific;
            Update();
        };
        strat->AddStretchSpacer(1);
        strat->Add(clear, 0);
        Content()->Add(strat, 0, wxEXPAND | wxBOTTOM, 10);

        // the lots held on the sale date
        auto* grid = new wxFlexGridSizer(8, 6, 14);
        grid->AddGrowableCol(0, 1);
        auto head = [&](const wxString& t, bool right) {
            auto* h = new wxStaticText(B, wxID_ANY, t);
            h->SetFont(theme::font(Font::SmallBold));
            h->SetForegroundColour(c.textMuted);
            grid->Add(h, 0, (right ? wxALIGN_RIGHT : wxALIGN_LEFT) | wxALIGN_BOTTOM | wxBOTTOM, 2);
        };
        head("LOT", false);
        head("HELD THEN", true);
        head("COST / SHARE", true);
        head("TERM AT SALE", false);
        head("SHARES TO SELL", true);
        head("COST BASIS", true);
        head(sell_ ? "GAIN" : "", true);
        head("", false);
        tf::Date saleDate = s ? s->date : tf::Date();
        for (auto& lot : available_) {
            Row r;
            r.lot = lot;
            auto mk = [&](const wxString& t, bool muted = false) {
                auto* st = new wxStaticText(B, wxID_ANY, t);
                st->SetFont(theme::font(Font::Body));
                st->SetForegroundColour(muted ? c.textMuted : c.text);
                return st;
            };
            // created before the lot label and the field, so a screen reader names the field by the lot
            auto* held = mk(qtyText(lot.qty));
            auto* cps = mk(priceText(tf::priceOf(lot.cost, lot.qty)));
            bool lt = tf::isLongTerm(lot.date, saleDate);
            auto* term = mk(lt ? "Long term" : "Short term", true);
            term->SetForegroundColour(lt ? c.positive : theme::blend(c.warning, c.text, 0.35));
            auto* label = mk("Bought " + theme::date(lot.date));
            label->SetFont(theme::font(Font::BodyBold));
            r.text = B->AddText({}, wxTE_RIGHT, "");
            r.text->SetMinSize(wxSize(96, -1));
            r.text->SetName("Shares from the lot bought " + theme::date(lot.date));
            r.text->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
                if (filling_) return;
                method_ = tf::LotMethod::Specific;
                Update();
            });
            r.basis = mk("", false);
            r.gain = mk("", false);
            r.use = new FlatButton(B, "Use", ButtonStyle::Ghost);
            r.use->SetAccessibleName("Sell from the lot bought " + theme::date(lot.date) + " first");
            tf::Id id = lot.txnId;
            r.use->onClick = [this, id] { UseLot(id); };
            grid->Add(label, 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(held, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            grid->Add(cps, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            grid->Add(term, 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(r.text, 0, wxALL | wxALIGN_RIGHT, FormPanel::kFieldPad);
            grid->Add(r.basis, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            grid->Add(r.gain, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            grid->Add(r.use, 0, wxALIGN_CENTER_VERTICAL);
            r.basis->SetMinSize(wxSize(110, -1));
            r.gain->SetMinSize(wxSize(110, -1));
            rows_.push_back(r);
        }
        if (available_.size() > 9) {
            // many lots: the same grid in a scrolled area
        }
        Content()->Add(grid, 0, wxEXPAND);
        Content()->AddSpacer(12);
        summary_ = new wxWindow(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 92));
        summary_->SetBackgroundStyle(wxBG_STYLE_PAINT);
        summary_->Bind(wxEVT_PAINT, [this](wxPaintEvent&) { PaintSummary(); });
        auto* acc = new SimpleAccessible(summary_);
        acc->name = [this](int) { return spoken_; };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        summary_->SetAccessible(acc);
        Content()->Add(summary_, 0, wxEXPAND);
        error_ = B->AddNote({}, c.negative);
        Content()->Add(error_, 0, wxEXPAND | wxTOP, 6);

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        save_ = new FlatButton(B, "Save lots", ButtonStyle::Primary);
        save_->SetAccessibleName("Save the lots for this sale");
        cancel->onClick = [this] { Cancel(); };
        save_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        // start from what the sale uses now
        filling_ = true;
        for (auto& u : base.usedBefore)
            for (auto& r : rows_)
                if (r.lot.txnId == u.txnId) r.text->ChangeValue(qtyText(u.qty));
        filling_ = false;
        if (!rows_.empty()) initialFocus = rows_.front().text;
        Update();
        Finish();
    }

    // Screenshot: the second lot used instead.
    void DemoUse(int index) {
        if (index < 0) index = static_cast<int>(rows_.size()) - 1;
        if (index >= 0 && index < static_cast<int>(rows_.size())) UseLot(rows_[static_cast<size_t>(index)].lot.txnId);
    }
    bool Saved() const { return saved_; }

private:
    struct Row {
        tf::Lot lot;
        wxTextCtrl* text = nullptr;
        wxStaticText* basis = nullptr;
        wxStaticText* gain = nullptr;
        FlatButton* use = nullptr;
    };

    std::vector<tf::LotPick> Picks(bool& parseError) const {
        std::vector<tf::LotPick> p;
        parseError = false;
        for (auto& r : rows_) {
            wxString t = r.text->GetValue().Strip(wxString::both);
            if (t.empty()) continue;
            auto q = tf::parseQty(theme::s8(t));
            if (!q || *q < 0) {
                parseError = true;
                continue;
            }
            if (*q > 0) p.push_back({r.lot.txnId, *q});
        }
        return p;
    }

    void FillBy(tf::LotMethod m) {
        auto pv = tf::previewLotReassign(*ctx_.ledger, sale_, {}, m);
        filling_ = true;
        for (auto& r : rows_) {
            int64_t q = 0;
            for (auto& u : pv.usedAfter)
                if (u.txnId == r.lot.txnId) q += u.qty;
            r.text->ChangeValue(q ? qtyText(q) : wxString());
        }
        filling_ = false;
        method_ = m;
        Update();
    }

    // Takes as much as the lot holds from it, the rest first in first out from the others.
    void UseLot(tf::Id id) {
        int64_t need = qty_;
        std::map<tf::Id, int64_t> take;
        for (auto& r : rows_)
            if (r.lot.txnId == id) {
                take[id] = std::min(need, r.lot.qty);
                need -= take[id];
            }
        for (auto& r : rows_) {
            if (need <= 0) break;
            if (r.lot.txnId == id) continue;
            int64_t q = std::min(need, r.lot.qty);
            take[r.lot.txnId] = q;
            need -= q;
        }
        filling_ = true;
        for (auto& r : rows_) {
            int64_t q = take.count(r.lot.txnId) ? take[r.lot.txnId] : 0;
            r.text->ChangeValue(q ? qtyText(q) : wxString());
        }
        filling_ = false;
        method_ = tf::LotMethod::Specific;
        Update();
    }

    void Update() {
        auto& c = colors();
        bool parseError = false;
        auto picks = Picks(parseError);
        int64_t chosen = 0;
        for (auto& p : picks) chosen += p.qty;
        chosen_ = chosen;
        if (parseError) {
            pv_ = tf::LotReassign();
            pv_.error = "Type the number of shares, e.g. 5 or 2.5.";
        } else if (method_ != tf::LotMethod::Specific) {
            pv_ = tf::previewLotReassign(*ctx_.ledger, sale_, {}, method_);
        } else {
            pv_ = tf::previewLotReassign(*ctx_.ledger, sale_, picks, tf::LotMethod::Specific);
        }
        // per-lot basis and gain
        for (auto& r : rows_) {
            int64_t q = 0;
            for (auto& p : picks)
                if (p.lotTxnId == r.lot.txnId) q = p.qty;
            bool over = q > r.lot.qty;
            Body()->SetError(r.text, over);
            if (q <= 0) {
                r.basis->SetLabel(wxString(L"\x2014"));
                r.basis->SetForegroundColour(c.textFaint);
                r.gain->SetLabel("");
                continue;
            }
            tf::Money basis = q == r.lot.qty ? r.lot.cost : tf::Money(tf::mulDivRound(r.lot.cost.cents, q, r.lot.qty));
            r.basis->SetLabel(theme::money(basis));
            r.basis->SetForegroundColour(c.text);
            if (sell_ && qty_ > 0) {
                tf::Money part(tf::mulDivRound(proceeds_.cents, q, qty_));
                tf::Money g = part - basis;
                r.gain->SetLabel(theme::moneySigned(g));
                r.gain->SetForegroundColour(gainColour(g));
            } else {
                r.gain->SetLabel("");
            }
        }
        wxString err;
        if (!pv_.ok()) err = theme::u8(pv_.error);
        error_->SetLabel(err);
        error_->Show(!err.empty());
        bool can = pv_.ok() && pv_.changed;
        save_->SetEnabledLook(can);
        spoken_ = wxString::Format("Shares chosen %s of %s. Cost basis %s, was %s. %s %s, was %s.", qtyText(chosen), qtyText(qty_),
                                   theme::money(pv_.ok() ? pv_.basisAfter : tf::Money()), theme::money(basisBefore_),
                                   sell_ ? "Realized gain" : "Gain", theme::moneySigned(pv_.ok() ? pv_.gainAfter : tf::Money()),
                                   theme::moneySigned(gainBefore_));
        Body()->Layout();
        summary_->Refresh();
        Body()->Refresh();
        if (IsShown()) Refit();
    }

    void PaintSummary() {
        wxAutoBufferedPaintDC dc(summary_);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto sz = summary_->GetClientSize();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius, c.surfaceAlt, c.border);
        int colW = sz.x / 3;
        auto block = [&](int i, const wxString& label, const wxString& before, const wxString& after, const wxColour& afterCol,
                         const wxString& note, const wxColour& noteCol) {
            int x = 18 + i * colW;
            if (i > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(x - 18, 14, x - 18, sz.y - 14);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(label, x, 12);
            dc.SetFont(statFont());
            dc.SetTextForeground(afterCol);
            dc.DrawText(after, x, 32);
            int ax = x + dc.GetTextExtent(after).x;
            if (!before.empty()) {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textFaint);
                wxString was = "was " + before;
                dc.DrawText(was, ax + 10, 36);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(noteCol);
            dc.DrawText(note, x, 62);
        };
        bool ok = pv_.ok();
        int64_t remaining = qty_ - chosen_;
        block(0, "Shares chosen", "", qtyText(chosen_) + " of " + qtyText(qty_), remaining == 0 ? c.text : c.negative,
              remaining == 0 ? wxString("all shares assigned") : remaining > 0 ? qtyText(remaining) + " left to choose" : qtyText(-remaining) + " too many",
              remaining == 0 ? c.positive : c.negative);
        block(1, "Cost basis", theme::money(basisBefore_), ok ? theme::money(pv_.basisAfter) : wxString(L"\x2014"), c.text,
              ok ? "change " + theme::moneySigned(pv_.basisAfter - basisBefore_) : wxString(), c.textMuted);
        if (sell_) {
            tf::Money d = pv_.gainAfter - gainBefore_;
            wxString term;
            if (ok) {
                bool anyL = false, anyS = false;
                for (auto& u : pv_.usedAfter) (tf::isLongTerm(u.date, saleDate_) ? anyL : anyS) = true;
                term = anyL && anyS ? "short and long term" : anyL ? "long term" : "short term";
            }
            block(2, "Realized gain", theme::moneySigned(gainBefore_), ok ? theme::moneySigned(pv_.gainAfter) : wxString(L"\x2014"),
                  ok ? gainColour(pv_.gainAfter) : c.textMuted,
                  ok ? term + (d.isZero() ? wxString(", unchanged") : ", change " + theme::moneySigned(d) + ", cash unchanged") : wxString(),
                  ok && !d.isZero() ? gainColour(d) : c.textMuted);
        } else {
            block(2, "Gain", "", "0.00", c.textMuted, "a removal has no gain", c.textMuted);
        }
    }

    void Submit() {
        Update();
        if (!pv_.ok()) {
            wxBell();
            return;
        }
        if (!pv_.changed) {
            Cancel();
            return;
        }
        bool parseError = false;
        auto picks = method_ == tf::LotMethod::Specific ? Picks(parseError) : std::vector<tf::LotPick>{};
        tf::LotMethod m = method_;
        tf::Id sale = sale_;
        tf::Money before = gainBefore_, after = pv_.gainAfter;
        try {
            ctx_.run(tf::makeSnapshot("Change lots of sale", [sale, picks, m](tf::Ledger& l) { tf::reassignLots(l, sale, picks, m); }));
        } catch (const std::exception& e) {
            error_->SetLabel(theme::u8(e.what()));
            error_->Show();
            Body()->Layout();
            return;
        }
        saved_ = true;
        if (ctx_.setStatus)
            ctx_.setStatus(sell_ ? "Lots changed: realized gain " + theme::moneySigned(before) + wxString(L" \x2192 ") + theme::moneySigned(after) +
                                       ". Ctrl+Z restores the previous lots."
                                 : wxString("Lots changed. Ctrl+Z restores the previous lots."));
        Accept();
    }

    AppContext& ctx_;
    tf::Id sale_, holding_ = tf::kNoId;
    tf::HoldingLots lots_;
    std::vector<tf::Lot> available_;
    std::vector<Row> rows_;
    int64_t qty_ = 0, chosen_ = 0;
    bool sell_ = true;
    tf::Money proceeds_, gainBefore_, basisBefore_;
    tf::Date saleDate_;
    tf::LotMethod method_ = tf::LotMethod::FIFO;
    tf::LotReassign pv_;
    wxWindow* summary_ = nullptr;
    wxStaticText* error_ = nullptr;
    FlatButton* save_ = nullptr;
    wxString spoken_;
    bool filling_ = false;
    bool saved_ = false;
};

}  // namespace

// ---------------------------------------------------------------- view

LotsView::LotsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto& c = colors();
    auto* s = new wxBoxSizer(wxVERTICAL);
    summary_ = new LotsSummary(this);
    s->Add(summary_, 0, wxEXPAND);

    auto* bar = new wxPanel(this);
    bar->SetBackgroundColour(c.appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    switcherHost_ = bar;
    auto* back = new FlatButton(bar, wxString(L"\x2039  Holdings"), ButtonStyle::Ghost);
    back->SetAccessibleName("Back to the holdings of this account");
    back->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Holdings, inv_}); };
    bs->Add(back, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin - 8);
    bs->AddSpacer(8);
    bs->AddStretchSpacer(1);
    auto* ml = new wxStaticText(bar, wxID_ANY, "Lot method for new sales");
    ml->SetFont(theme::font(Font::Small));
    ml->SetForegroundColour(c.textMuted);
    method_ = new PickerBox(bar, "Lot method for new sales in this account");
    std::vector<wxString> items;
    for (int i = 0; i < tf::kLotMethodCount; ++i) items.push_back(theme::u8(tf::lotMethodName(static_cast<tf::LotMethod>(i))));
    method_->SetItems(items, 0);
    method_->SetMinSize(wxSize(270, 34));
    method_->onChange = [this](int i) { ChangeMethod(i); };
    change_ = new FlatButton(bar, wxString(L"Change lots of sale\x2026"), ButtonStyle::Primary);
    change_->SetAccessibleName("Change which lots the selected sale used (Enter)");
    change_->onClick = [this] { ReassignSelected(); };
    bs->Add(ml, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(method_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    bs->Add(change_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin);
    bar->SetSizer(bs);
    bar->SetMinSize(wxSize(-1, 48));
    s->Add(bar, 0, wxEXPAND);

    auto titleRow = [&](wxStaticText*& title, wxStaticText*& note, const wxString& t) {
        auto* p = new wxPanel(this);
        p->SetBackgroundColour(c.appBg);
        auto* ps = new wxBoxSizer(wxHORIZONTAL);
        title = new wxStaticText(p, wxID_ANY, t);
        title->SetFont(theme::fontAt(Font::BodyBold, 11));
        title->SetForegroundColour(c.text);
        note = new wxStaticText(p, wxID_ANY, wxEmptyString);
        note->SetFont(theme::font(Font::Small));
        note->SetForegroundColour(c.textMuted);
        ps->Add(title, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin + 2);
        ps->Add(note, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
        p->SetSizer(ps);
        p->SetMinSize(wxSize(-1, 36));
        s->Add(p, 0, wxEXPAND);
    };
    titleRow(lotsTitle_, lotsNote_, "Lots");
    lotsTable_ = new LotsTable(this, ctx_);
    lotsTable_->hoverEnabled = !ctx.screenshotMode;
    s->Add(lotsTable_, 0, wxEXPAND | wxLEFT | wxRIGHT, kMargin);
    titleRow(salesTitle_, salesNote_, "Sales: closed and partially closed lots");
    salesTable_ = new SalesTable(this);
    salesTable_->hoverEnabled = !ctx.screenshotMode;
    s->Add(salesTable_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, kMargin);
    SetSizer(s);

    salesTable_->onActivate = [this](int) { ReassignSelected(); };
    salesTable_->onSelect = [this](int r) {
        UpdateButtons();
        std::vector<tf::Id> used;
        if (auto* sd = salesTable_->Sale(r))
            for (auto& u : sd->used) used.push_back(u.txnId);
        lotsTable_->Highlight(used);
    };
    salesTable_->onClick = [this](int r, wxPoint p) {
        if (salesTable_->OnChangeLink(r, p)) CallAfter([this] { ReassignSelected(); });
    };
    salesTable_->onMenu = [this](int r, wxPoint pt) {
        wxMenu m;
        m.Append(1, wxString(L"&Change lots of this sale\x2026\tEnter"))->Enable(salesTable_->Sale(r) && salesTable_->Sale(r)->stored);
        m.Append(2, "&Open in the holdings");
        int id = salesTable_->GetPopupMenuSelectionFromUser(m, pt);
        if (id == 1) ReassignSelected();
        else if (id == 2) ctx_.navigate(NavRequest{ViewId::Holdings, inv_});
    };
    lotsTable_->onActivate = [this](int r) {
        // a lot's first sale
        auto* lot = lotsTable_->Lot(r);
        if (!lot || lot->sales.empty()) {
            if (ctx_.setStatus) ctx_.setStatus("No shares of this lot were sold.");
            return;
        }
        int row = salesTable_->RowOfSale(lot->sales.front().saleTxnId);
        salesTable_->SetFocus();
        salesTable_->Select(row);
    };
    lotsTable_->onSelect = [this](int) { UpdateButtons(); };
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        wxWindow* f = FindFocus();
        if ((f == lotsTable_ || f == salesTable_) && !e.HasAnyModifiers()) {
            if (e.GetKeyCode() == 'M') {
                method_->SetFocus();
                return;
            }
            if (e.GetKeyCode() == 'C') {
                ReassignSelected();
                return;
            }
        }
        if (e.GetKeyCode() == WXK_BACK && f != method_) {
            ctx_.navigate(NavRequest{ViewId::Holdings, inv_});
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this] { LayoutTables(); });
    });
}

wxString LotsView::Title() const {
    return lots_.security.symbol.empty() ? wxString("Lots") : theme::u8(lots_.security.symbol) + " lots";
}

tf::Id LotsView::SelectedTransaction() const {
    if (auto* s = salesTable_->Sale(salesTable_->Selection())) return s->txnId;
    if (auto* l = lotsTable_->Lot(lotsTable_->Selection())) return l->txnId;
    return tf::kNoId;
}

void LotsView::Navigate(const NavRequest& req) {
    auto& L = *ctx_.ledger;
    tf::Id h = req.accountId;
    if (req.txnId != tf::kNoId)
        if (tf::Id hs = tf::holdingOfSale(L, req.txnId)) h = hs;
    auto* a = L.account(h);
    if (a && tf::isInvestmentAccount(*a)) {
        // the largest holding of the account
        auto p = tf::portfolio(L, a->id);
        h = p.holdings.empty() ? tf::kNoId : p.holdings.front().accountId;
        if (h == tf::kNoId)
            for (auto& x : L.accounts())
                if (x.parentId == a->id && tf::isSecurityAccount(x)) { h = x.id; break; }
    }
    if (h != tf::kNoId) SetHolding(h);
    int row = req.txnId != tf::kNoId ? salesTable_->RowOfSale(req.txnId) : -1;
    // the newest sale selected and the keyboard on it: Enter changes its lots right away
    if (row < 0 && salesTable_->Selection() < 0 && salesTable_->SaleCount() > 0) row = 0;
    if (row >= 0) salesTable_->Select(row);
    CallAfter([this] {
        if (salesTable_->SaleCount() > 0) salesTable_->SetFocus();
        else lotsTable_->SetFocus();
    });
}

void LotsView::SetHolding(tf::Id holding) {
    if (holding != holding_) {
        salesTable_->ClearSelection();
        lotsTable_->ClearSelection();
        lotsTable_->Highlight({});
    }
    holding_ = holding;
    Reload();
}

void LotsView::Reload() {
    auto& L = *ctx_.ledger;
    auto* h = L.account(holding_);
    if (!h || !tf::isSecurityAccount(*h)) {
        holding_ = tf::kNoId;
        for (auto& a : L.accounts())
            if (tf::isSecurityAccount(a)) { holding_ = a.id; break; }
        h = L.account(holding_);
    }
    inv_ = h ? h->parentId : tf::kNoId;
    tf::Id selSale = SelectedTransaction();
    lots_ = h ? tf::holdingLots(L, holding_) : tf::HoldingLots();
    tf::Date today = todayOf(ctx_);
    tf::Money uShort, uLong;
    int open = 0;
    for (auto& d : lots_.lots) {
        if (!d.open()) continue;
        ++open;
        (tf::isLongTerm(d.acquired, today) ? uLong : uShort) += d.unrealized;
    }
    auto* inv = L.account(inv_);
    summary_->Set(lots_, inv ? theme::u8(inv->name) : wxString(), uShort, uLong, open);

    // holdings switcher: every holding account of the investment account with shares or history
    std::vector<tf::Id> ids;
    std::vector<wxString> labels;
    for (auto& a : L.accounts())
        if (a.parentId == inv_ && tf::isSecurityAccount(a) && L.splitCount(a.id) > 0) {
            ids.push_back(a.id);
            auto sec = tf::security(L, a.securityId);
            labels.push_back(sec ? theme::u8(sec->symbol) : theme::u8(a.name));
        }
    if (ids != holdingIds_) {
        holdingIds_ = ids;
        if (switcher_) switcher_->Destroy();
        switcher_ = new SegmentedControl(switcherHost_, labels);
        switcher_->SetName("Holding");
        switcher_->onChange = [this](int i) {
            if (i >= 0 && i < static_cast<int>(holdingIds_.size())) SetHolding(holdingIds_[static_cast<size_t>(i)]);
        };
        auto* bs = switcherHost_->GetSizer();
        bs->Insert(2, switcher_, 0, wxALIGN_CENTER_VERTICAL);
        switcherHost_->Layout();
    }
    for (size_t i = 0; i < holdingIds_.size(); ++i)
        if (holdingIds_[i] == holding_) switcher_->SetSelection(static_cast<int>(i));

    filling_ = true;
    method_->SetSelection(static_cast<int>(tf::accountLotMethod(L, inv_)));
    filling_ = false;

    lotsTable_->Set(lots_);
    salesTable_->Set(lots_);
    lotsNote_->SetLabel(wxString::Format("%d open, %d closed", open, static_cast<int>(lots_.lots.size()) - open) +
                        wxString(L"  \x00B7  long term after one year; ") + "dates as of " + theme::date(today));
    int n = salesTable_->SaleCount();
    salesNote_->SetLabel(n == 0 ? wxString("none yet")
                                : wxString::Format(n == 1 ? "1 sale" : "%d sales", n) + wxString(L"  \x00B7  realized ") +
                                      theme::moneySigned(lots_.realized) + wxString(L"  \x00B7  Enter or \x201C") + "Change lots" +
                                      wxString(L"\x2026\x201D picks which lots a sale used"));
    if (selSale != tf::kNoId) {
        int row = salesTable_->RowOfSale(selSale);
        if (row >= 0) salesTable_->Select(row);
    }
    if (!lots_.error.empty() && ctx_.setStatus) ctx_.setStatus(theme::u8(lots_.error));
    LayoutTables();
    UpdateButtons();
}

void LotsView::LayoutTables() {
    // the lots table gets the room it needs, up to about half of what is left
    int avail = GetClientSize().y - kSummaryH - 48 - 72 - kMargin;
    int want = lotsTable_->ContentHeight();
    int h = std::max(kHeadH + kLotRowH + 2, std::min(want, std::max(avail / 2, avail - 220)));
    lotsTable_->SetMinSize(wxSize(-1, h));
    Layout();
}

void LotsView::UpdateButtons() {
    auto* s = salesTable_->Sale(salesTable_->Selection());
    change_->SetEnabledLook(s && s->stored);
}

void LotsView::ChangeMethod(int m) {
    if (filling_ || inv_ == tf::kNoId) return;
    auto& L = *ctx_.ledger;
    tf::LotMethod before = tf::accountLotMethod(L, inv_);
    tf::LotMethod after = static_cast<tf::LotMethod>(m);
    if (before == after) return;
    tf::Id inv = inv_;
    ctx_.run(tf::makeSnapshot("Change lot method", [inv, after](tf::Ledger& l) { tf::setAccountLotMethod(l, inv, after); }));
    if (ctx_.setStatus)
        ctx_.setStatus("New sales in this account now use " + theme::u8(tf::lotMethodName(after)) +
                       ". Past sales keep their lots; Ctrl+Z undoes the change.");
}

void LotsView::ReassignSelected() {
    auto* s = salesTable_->Sale(salesTable_->Selection());
    if (!s) {
        if (salesTable_->SaleCount() > 0) {
            salesTable_->SetFocus();
            salesTable_->Select(0);
            s = salesTable_->Sale(0);
        }
        if (!s) {
            if (ctx_.setStatus) ctx_.setStatus("There is no sale to change. Lots are chosen when you sell.");
            wxBell();
            return;
        }
    }
    if (!s->stored) {
        if (ctx_.setStatus) ctx_.setStatus("This removal was recorded outside the investment forms; it always uses the oldest shares.");
        wxBell();
        return;
    }
    ReassignSale(s->txnId);
}

bool LotsView::ReassignSale(tf::Id saleTxnId) {
    ReassignCard card(wxGetTopLevelParent(this), ctx_, saleTxnId);
    card.RunModal();
    if (card.Saved()) {
        int row = salesTable_->RowOfSale(saleTxnId);
        salesTable_->SetFocus();
        if (row >= 0) salesTable_->Select(row);
    } else {
        salesTable_->SetFocus();
    }
    return card.Saved();
}

bool LotsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") {
        if (salesTable_->SaleCount() > 0) {
            salesTable_->SetFocus();
            salesTable_->Select(0);
        } else {
            lotsTable_->SetFocus();
        }
        return true;
    }
    if (state == "reassign") {
        // the selected sale's card (the screenshot harness opens its own, modeless)
        if (!ctx_.screenshotMode) CallAfter([this] { ReassignSelected(); });
        return true;
    }
    return false;
}

wxWindow* LotsView::ShowForShot(const wxString& which) {
    auto* s = salesTable_->Sale(salesTable_->Selection());
    if (!s && salesTable_->SaleCount() > 0) s = salesTable_->Sale(0);
    if (!s) return nullptr;
    auto* card = new ReassignCard(wxGetTopLevelParent(this), ctx_, s->txnId);
    if (which == "use_last") card->DemoUse(-1);
    card->ShowStatic();
    return card;
}
