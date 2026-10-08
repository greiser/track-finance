#include "views/AccountsView.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/time.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

// Local font sizes not covered by the shared Theme enum (same face as the theme).
const wxFont& kpiValueFont() {
    static wxFont f(wxFontInfo(14).FaceName("Segoe UI").Weight(wxFONTWEIGHT_SEMIBOLD));
    return f;
}
const wxFont& smallIconFont() {
    static wxFont f = [] {
        wxFont base = theme::font(Font::Icon);
        return wxFont(wxFontInfo(8).FaceName(base.GetFaceName()));
    }();
    return f;
}
const wxFont& searchIconFont() {
    static wxFont f = [] {
        wxFont base = theme::font(Font::Icon);
        return wxFont(wxFontInfo(9).FaceName(base.GetFaceName()));
    }();
    return f;
}
constexpr wchar_t kChevronDown = 0xE70D, kChevronRight = 0xE76C, kSearchGlyph = 0xE721;

// Balance shown on this screen: assets/expenses debit-positive, income/equity flipped so earned
// reads positive, liabilities raw so money owed reads negative (as on the sidebar and the bank).
tf::Money shown(tf::AccountType t, tf::Money raw) {
    return t == tf::AccountType::Liability ? raw : tf::displayBalance(t, raw);
}
bool isBalanceSheet(tf::AccountType t) {
    return t == tf::AccountType::Asset || t == tf::AccountType::Liability || t == tf::AccountType::Equity;
}

wxString monthShort(int key) {
    static const char* n[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int m = key % 100;
    return (m >= 1 && m <= 12) ? wxString(n[m - 1]) : wxString();
}

}  // namespace

struct AccountRow {
    tf::Id id = tf::kNoId, parentId = tf::kNoId;
    int depth = 0;
    int childCount = 0;      // direct children
    int descendantCount = 0;
    wxString name, desc, path;
    tf::AccountType type = tf::AccountType::Asset;
    tf::AccountKind kind = tf::AccountKind::Generic;
    tf::Money balance, reconciled, change;  // shown sign, subtree totals
    std::vector<int64_t> series;            // shown sign cents per month (B/S: month-end balance; I/E: activity)
    double share = -1;                      // |balance| / |root balance|
    tf::Date lastReconciled;
    bool hasChildren() const { return childCount > 0; }
    bool openable() const {
        return childCount == 0 && (type == tf::AccountType::Asset || type == tf::AccountType::Liability);
    }
};

struct AccountsSummary {
    tf::Money assets, liabilities, netWorth, netWorthChange, incomeYtd, expenseYtd;
    int monthKey = 0, year = 0, accountCount = 0;
    tf::Date through;
};

// ---------------------------------------------------------------- KPI strip (in the header)

class AccountsKpiStrip : public wxWindow {
public:
    explicit AccountsKpiStrip(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(600, theme::kHeaderHeight - 2), wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &AccountsKpiStrip::OnPaint, this);
    }

    void Set(const AccountsSummary& s) {
        s_ = s;
        items_.clear();
        auto& c = colors();
        wxString mon = monthShort(s.monthKey);
        Item nw{"NET WORTH", theme::money(s.netWorth), c.text, {}, c.textMuted};
        if (!s.netWorthChange.isZero()) {
            nw.sub = theme::moneySigned(s.netWorthChange) + " in " + mon;
            nw.subColour = s.netWorthChange.cents > 0 ? c.positive : c.negative;
        }
        items_.push_back(nw);
        items_.push_back({"ASSETS", theme::money(s.assets), c.text, {}, c.textMuted});
        items_.push_back({"LIABILITIES", theme::money(-s.liabilities), c.text, "owed", c.textMuted});
        tf::Money net = s.incomeYtd - s.expenseYtd;
        Item ni{wxString::Format("NET INCOME %d", s.year), theme::money(net), net.cents < 0 ? c.negative : c.text, {}, c.textMuted};
        if (s.incomeYtd.cents > 0) {
            double rate = 100.0 * static_cast<double>(net.cents) / static_cast<double>(s.incomeYtd.cents);
            ni.sub = wxString::Format("%.1f%% saved", rate);
        }
        items_.push_back(ni);
        // Measure
        wxClientDC dc(this);
        int total = 0;
        widths_.clear();
        for (auto& it : items_) {
            dc.SetFont(theme::font(Font::SmallBold));
            int w = dc.GetTextExtent(it.label).x;
            dc.SetFont(kpiValueFont());
            int vw = dc.GetTextExtent(it.value).x;
            if (!it.sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                vw += 8 + dc.GetTextExtent(it.sub).x;
            }
            w = std::max(w, vw);
            widths_.push_back(w);
            total += w;
        }
        total += static_cast<int>(items_.size() - 1) * (2 * kGap + 1);
        SetMinSize(wxSize(total + 2, theme::kHeaderHeight - 2));
        GetParent()->Layout();
        Refresh();
    }

private:
    struct Item {
        wxString label, value;
        wxColour valueColour;
        wxString sub;
        wxColour subColour;
    };
    static constexpr int kGap = 22;

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.headerBg));
        dc.Clear();
        auto sz = GetClientSize();
        int x = sz.x - 2;
        for (size_t k = 0; k < items_.size(); ++k) x -= widths_[k] + (k ? 2 * kGap + 1 : 0);
        int top = (sz.y - 40) / 2;
        for (size_t k = 0; k < items_.size(); ++k) {
            auto& it = items_[k];
            if (k) {
                x += kGap;
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(x, top + 4, x, top + 38);
                x += kGap + 1;
            }
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(it.label, x, top);
            dc.SetFont(kpiValueFont());
            dc.SetTextForeground(it.valueColour);
            auto vs = dc.GetTextExtent(it.value);
            dc.DrawText(it.value, x, top + 15);
            if (!it.sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(it.subColour);
                auto ss = dc.GetTextExtent(it.sub);
                dc.DrawText(it.sub, x + vs.x + 8, top + 15 + vs.y - ss.y - 2);
            }
            x += widths_[k];
        }
    }

    AccountsSummary s_;
    std::vector<Item> items_;
    std::vector<int> widths_;
};

// ---------------------------------------------------------------- search box

class AccountsSearchBox : public wxPanel {
public:
    explicit AccountsSearchBox(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(272, 34)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        text_->SetBackgroundColour(colors().surface);
        text_->SetForegroundColour(colors().text);
        text_->SetFont(theme::font(Font::Body));
        text_->SetHint("Filter accounts    Ctrl+F");
        text_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            Refresh();
            if (onChange) onChange(text_->GetValue());
        });
        text_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { focused_ = true; Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { focused_ = false; Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) { text_->Clear(); if (onLeave) onLeave(); return; }
            if (e.GetKeyCode() == WXK_DOWN || e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) {
                if (onLeave) onLeave();
                return;
            }
            e.Skip();
        });
        Bind(wxEVT_PAINT, &AccountsSearchBox::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { LayoutText(); Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (!text_->GetValue().empty() && e.GetX() > GetClientSize().x - 30) { text_->Clear(); return; }
            text_->SetFocus();
        });
        LayoutText();
    }
    void FocusText() { text_->SetFocus(); text_->SelectAll(); }
    std::function<void(const wxString&)> onChange;
    std::function<void()> onLeave;

private:
    void LayoutText() {
        auto sz = GetClientSize();
        int th = text_->GetBestSize().y;
        text_->SetSize(32, (sz.y - th) / 2, std::max(10, sz.x - 32 - 30), th);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect r = GetClientRect();
        theme::fillRoundRect(dc, r, theme::kRadius, c.surface, focused_ ? c.accent : c.borderStrong);
        dc.SetFont(searchIconFont());
        dc.SetTextForeground(c.textMuted);
        wxString g(kSearchGlyph);
        auto gs = dc.GetTextExtent(g);
        dc.DrawText(g, 11, (r.height - gs.y) / 2);
        if (!text_->GetValue().empty()) {
            dc.SetFont(smallIconFont());
            dc.SetTextForeground(c.textFaint);
            wxString x(static_cast<wchar_t>(0xE711));
            auto xs = dc.GetTextExtent(x);
            dc.DrawText(x, r.width - 18 - xs.x / 2, (r.height - xs.y) / 2);
        }
    }
    wxTextCtrl* text_;
    bool focused_ = false;
};

// ---------------------------------------------------------------- tree table

class AccountTreeCanvas : public wxWindow {
public:
    AccountTreeCanvas(wxWindow* parent, AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxVSCROLL | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        Bind(wxEVT_PAINT, &AccountTreeCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateScroll(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) {
                hover_ = r;
                UpdateTooltip();
                SetCursor(r >= 0 && (visible_[r]->hasChildren() || visible_[r]->openable()) ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            auto* row = visible_[r];
            int caretX = CaretX(*row);
            if (row->hasChildren() && e.GetX() >= caretX - 6 && e.GetX() <= caretX + 16) {
                Toggle(row->id);
                return;
            }
            Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            auto* row = visible_[r];
            if (row->openable()) OpenRegister(*row);
            else if (row->hasChildren()) Toggle(row->id);
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            Select(r);
            ShowContextMenu(e.GetPosition());
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            int delta = e.GetWheelDelta() ? e.GetWheelDelta() : 120;
            ScrollTo(scrollY_ - e.GetWheelRotation() * 3 * kRowH / delta);
        });
        auto onScroll = [this](wxScrollWinEvent& e) {
            auto t = e.GetEventType();
            int page = std::max(kRowH, ViewH() - kRowH);
            int pos = scrollY_;
            if (t == wxEVT_SCROLLWIN_THUMBTRACK || t == wxEVT_SCROLLWIN_THUMBRELEASE) pos = e.GetPosition();
            else if (t == wxEVT_SCROLLWIN_LINEUP) pos -= kRowH;
            else if (t == wxEVT_SCROLLWIN_LINEDOWN) pos += kRowH;
            else if (t == wxEVT_SCROLLWIN_PAGEUP) pos -= page;
            else if (t == wxEVT_SCROLLWIN_PAGEDOWN) pos += page;
            else if (t == wxEVT_SCROLLWIN_TOP) pos = 0;
            else if (t == wxEVT_SCROLLWIN_BOTTOM) pos = ContentH();
            ScrollTo(pos);
        };
        for (auto t : {wxEVT_SCROLLWIN_THUMBTRACK, wxEVT_SCROLLWIN_THUMBRELEASE, wxEVT_SCROLLWIN_LINEUP, wxEVT_SCROLLWIN_LINEDOWN,
                       wxEVT_SCROLLWIN_PAGEUP, wxEVT_SCROLLWIN_PAGEDOWN, wxEVT_SCROLLWIN_TOP, wxEVT_SCROLLWIN_BOTTOM})
            Bind(t, onScroll);
        Bind(wxEVT_KEY_DOWN, &AccountTreeCanvas::OnKey, this);
        Bind(wxEVT_CHAR, &AccountTreeCanvas::OnChar, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    }

    std::function<void()> onSummary;
    const AccountsSummary& Summary() const { return summary_; }
    const std::vector<int>& MonthKeys() const { return months_; }

    void Load() {
        auto& L = *ctx_.ledger;
        all_.clear();
        months_.clear();
        const auto& accts = L.accounts();
        std::unordered_map<tf::Id, size_t> idx;
        for (size_t i = 0; i < accts.size(); ++i) idx[accts[i].id] = i;

        // month window: up to the last 12 months ending with "today"'s month
        tf::Date today = ctx_.today.valid() ? ctx_.today : L.lastTransactionDate();
        tf::Date first = L.firstTransactionDate();
        int endKey = today.valid() ? today.monthKey() : 0;
        int startKey = endKey;
        if (first.valid() && endKey) startKey = std::max(first.monthKey(), tf::monthKeyAdd(endKey, -11));
        if (startKey > endKey) startKey = endKey;
        for (int k = startKey; endKey && k <= endKey; k = tf::monthKeyAdd(k, 1)) months_.push_back(k);
        const size_t nm = months_.size();
        auto monthIndex = [&](int key) -> int {
            for (size_t i = 0; i < nm; ++i)
                if (months_[i] == key) return static_cast<int>(i);
            return -1;
        };

        // own activity by month, before the window, and reconciled amount; all raw cents
        std::unordered_map<tf::Id, std::vector<int64_t>> act;
        std::unordered_map<tf::Id, int64_t> before;
        {
            auto st = L.db().prepare(
                "SELECT s.account_id, t.date/100, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id GROUP BY 1,2");
            while (st.step()) {
                tf::Id a = st.i64(0);
                int key = static_cast<int>(st.i64(1));
                int64_t v = st.i64(2);
                if (nm && key < months_.front()) { before[a] += v; continue; }
                int mi = monthIndex(key);
                if (mi < 0) continue;  // future months are not part of the trend
                auto& vec = act[a];
                if (vec.size() != nm) vec.assign(nm, 0);
                vec[mi] += v;
            }
        }
        std::unordered_map<tf::Id, tf::Money> recOwn;
        {
            auto st = L.db().prepare("SELECT account_id, SUM(amount) FROM splits WHERE state='y' GROUP BY account_id");
            while (st.step()) recOwn[st.i64(0)] = tf::Money(st.i64(1));
        }
        auto own = L.allBalances();
        auto tot = L.rollUp(own);
        auto rec = L.rollUp(recOwn);

        // roll monthly activity up to ancestors
        std::unordered_map<tf::Id, std::vector<int64_t>> actTot;
        std::unordered_map<tf::Id, int64_t> beforeTot;
        for (auto& a : accts) {
            for (tf::Id p = a.id; p != tf::kNoId;) {
                auto& dst = actTot[p];
                if (dst.size() != nm) dst.assign(nm, 0);
                auto it = act.find(a.id);
                if (it != act.end())
                    for (size_t i = 0; i < nm; ++i) dst[i] += it->second[i];
                beforeTot[p] += before.count(a.id) ? before[a.id] : 0;
                auto pi = idx.find(p);
                p = pi == idx.end() ? tf::kNoId : accts[pi->second].parentId;
            }
        }

        std::unordered_map<tf::Id, int> kids, desc;
        for (auto& a : accts) {
            if (a.hidden) continue;
            if (a.parentId != tf::kNoId) kids[a.parentId]++;
            for (tf::Id p = a.parentId; p != tf::kNoId;) {
                desc[p]++;
                auto pi = idx.find(p);
                p = pi == idx.end() ? tf::kNoId : accts[pi->second].parentId;
            }
        }

        std::unordered_map<tf::Id, tf::Money> rootBal;
        for (auto& a : accts) {
            if (a.hidden) continue;
            AccountRow r;
            r.id = a.id;
            r.parentId = a.parentId;
            for (char ch : a.fullName) r.depth += (ch == ':');
            r.childCount = kids[a.id];
            r.descendantCount = desc[a.id];
            r.name = theme::u8(a.name);
            r.desc = theme::u8(a.description);
            r.path = theme::u8(a.fullName);
            r.type = a.type;
            r.kind = a.kind;
            r.balance = shown(a.type, tot[a.id]);
            r.reconciled = shown(a.type, rec[a.id]);
            auto& v = actTot[a.id];
            if (v.size() != nm) v.assign(nm, 0);
            r.series.resize(nm);
            if (isBalanceSheet(a.type)) {
                int64_t bal = beforeTot[a.id];
                for (size_t i = 0; i < nm; ++i) { bal += v[i]; r.series[i] = shown(a.type, tf::Money(bal)).cents; }
            } else {
                for (size_t i = 0; i < nm; ++i) r.series[i] = shown(a.type, tf::Money(v[i])).cents;
            }
            r.change = nm ? shown(a.type, tf::Money(v[nm - 1])) : tf::Money();
            if (r.childCount == 0 && isBalanceSheet(a.type)) {
                if (auto lr = L.lastReconciliation(a.id)) r.lastReconciled = lr->first;
            }
            if (a.parentId == tf::kNoId) rootBal[a.id] = r.balance;
            all_.push_back(std::move(r));
        }
        // shares of the section (root) total
        for (auto& r : all_) {
            if (r.parentId == tf::kNoId) continue;
            tf::Id root = r.id;
            for (tf::Id p = r.parentId; p != tf::kNoId;) {
                root = p;
                auto pi = idx.find(p);
                p = pi == idx.end() ? tf::kNoId : accts[pi->second].parentId;
            }
            int64_t rb = std::llabs(rootBal[root].cents);
            if (rb > 0) r.share = static_cast<double>(std::llabs(r.balance.cents)) / static_cast<double>(rb);
        }

        // summary
        summary_ = {};
        summary_.monthKey = endKey;
        summary_.year = endKey / 100;
        summary_.through = today;
        for (auto& r : all_) {
            if (r.parentId == tf::kNoId) {
                if (r.type == tf::AccountType::Asset) { summary_.assets += r.balance; summary_.netWorthChange += r.change; }
                if (r.type == tf::AccountType::Liability) { summary_.liabilities += r.balance; summary_.netWorthChange += r.change; }
                if (r.type == tf::AccountType::Income || r.type == tf::AccountType::Expense) {
                    int64_t ytd = 0;
                    for (size_t i = 0; i < nm; ++i)
                        if (months_[i] / 100 == summary_.year) ytd += r.series[i];
                    (r.type == tf::AccountType::Income ? summary_.incomeYtd : summary_.expenseYtd) += tf::Money(ytd);
                }
            } else {
                summary_.accountCount++;
            }
        }
        summary_.netWorth = summary_.assets + summary_.liabilities;

        if (!initialized_) {
            initialized_ = true;
            collapsed_ = DefaultCollapsed();
            for (auto& r : all_)
                if (r.openable()) { selId_ = r.id; break; }
        }
        Rebuild();
        if (onSummary) onSummary();
    }

    void SetFilter(const wxString& f) {
        filter_ = f.Lower();
        filter_.Trim(true).Trim(false);
        scrollY_ = 0;
        Rebuild();
        if (!filter_.empty()) {
            // select the first direct match so Enter opens it
            for (size_t i = 0; i < visible_.size(); ++i)
                if (Matches(*visible_[i])) { Select(static_cast<int>(i)); break; }
        }
    }
    void SetScope(int s) { scope_ = s; scrollY_ = 0; Rebuild(); }
    void ExpandAll() { collapsed_.clear(); Rebuild(); }
    void CollapseAll() { collapsed_ = DefaultCollapsed(); Rebuild(); }
    void FocusFirstMatch() {
        SetFocus();
        if (sel_ < 0 && !visible_.empty()) Select(0);
    }

private:
    static constexpr int kMarginX = theme::kPadLarge;
    static constexpr int kHeadH = 32;
    static constexpr int kRowH = 25;
    static constexpr int kSectionGap = 6;
    static constexpr int kIndent = 18;
    static constexpr int kBottomPad = 16;

    struct Cols {
        wxRect card;
        int nameL, nameR, trendL, trendR, chgR, shareL, shareR, recR, balR;
    };

    Cols Columns() const {
        Cols c;
        int w = std::max(GetClientSize().x, 760) - 2 * kMarginX;
        c.card = wxRect(kMarginX, 0, w, 0);
        int right = c.card.GetRight() - 18;
        c.balR = right;
        c.recR = c.balR - 112 - 28;
        c.shareR = c.recR - 112 - 28;
        c.shareL = c.shareR - 96;
        c.chgR = c.shareL - 28;
        c.trendR = c.chgR - 112 - 36;
        c.trendL = c.trendR - 116;
        c.nameL = c.card.x + 14;
        c.nameR = c.trendL - 28;
        return c;
    }

    std::set<tf::Id> DefaultCollapsed() const {
        std::set<tf::Id> s;
        for (auto& r : all_)
            if (r.depth >= 1 && r.hasChildren()) s.insert(r.id);
        return s;
    }

    bool InScope(const AccountRow& r) const {
        if (scope_ == 1) return isBalanceSheet(r.type);
        if (scope_ == 2) return !isBalanceSheet(r.type);
        return true;
    }
    bool Matches(const AccountRow& r) const {
        if (filter_.empty()) return true;
        return r.path.Lower().Contains(filter_) || r.desc.Lower().Contains(filter_);
    }

    void Rebuild() {
        visible_.clear();
        rowY_.clear();
        std::set<tf::Id> keep;
        if (!filter_.empty()) {
            std::unordered_map<tf::Id, const AccountRow*> byId;
            for (auto& r : all_) byId[r.id] = &r;
            for (auto& r : all_) {
                if (!Matches(r)) continue;
                for (const AccountRow* p = &r; p;) {
                    keep.insert(p->id);
                    auto it = byId.find(p->parentId);
                    p = it == byId.end() ? nullptr : it->second;
                }
            }
        }
        int hideBelow = 1 << 30;
        int y = 0;
        for (auto& r : all_) {
            if (!InScope(r)) continue;
            if (!filter_.empty()) {
                if (!keep.count(r.id)) continue;
            } else {
                if (r.depth > hideBelow) continue;
                hideBelow = 1 << 30;
                if (collapsed_.count(r.id)) hideBelow = r.depth;
            }
            if (r.depth == 0 && !visible_.empty()) y += kSectionGap;
            visible_.push_back(&r);
            rowY_.push_back(y);
            y += kRowH;
        }
        contentH_ = y;
        sel_ = -1;
        for (size_t i = 0; i < visible_.size(); ++i)
            if (visible_[i]->id == selId_) sel_ = static_cast<int>(i);
        hover_ = -1;
        UpdateScroll();
        Refresh();
    }

    int ViewH() const { return std::max(0, GetClientSize().y - kHeadH); }
    int ContentH() const { return contentH_ + kBottomPad; }
    void UpdateScroll() {
        int maxY = std::max(0, ContentH() - ViewH());
        scrollY_ = std::clamp(scrollY_, 0, maxY);
        SetScrollbar(wxVERTICAL, scrollY_, ViewH(), ContentH());
    }
    void ScrollTo(int y) {
        int maxY = std::max(0, ContentH() - ViewH());
        y = std::clamp(y, 0, maxY);
        if (y == scrollY_) return;
        scrollY_ = y;
        SetScrollPos(wxVERTICAL, scrollY_);
        Refresh();
    }
    void EnsureVisible(int r) {
        if (r < 0) return;
        int top = rowY_[r], bot = top + kRowH;
        if (top < scrollY_) ScrollTo(top - (r > 0 && visible_[r]->depth == 0 ? kSectionGap : 0));
        else if (bot > scrollY_ + ViewH()) ScrollTo(bot - ViewH() + 4);
    }

    int RowAt(const wxPoint& p) const {
        auto cols = Columns();
        if (p.y < kHeadH || p.x < cols.card.x || p.x > cols.card.GetRight()) return -1;
        int y = p.y - kHeadH + scrollY_;
        auto it = std::upper_bound(rowY_.begin(), rowY_.end(), y);
        if (it == rowY_.begin()) return -1;
        int r = static_cast<int>(it - rowY_.begin()) - 1;
        if (y >= rowY_[r] + kRowH) return -1;
        return r;
    }
    int CaretX(const AccountRow& r) const { return Columns().nameL + r.depth * kIndent; }

    void Select(int r) {
        if (r < 0 || r >= static_cast<int>(visible_.size())) return;
        sel_ = r;
        selId_ = visible_[r]->id;
        EnsureVisible(r);
        Refresh();
        if (!ctx_.setStatus || ctx_.screenshotMode) return;
        auto& row = *visible_[r];
        wxString s = row.path;
        int n = ctx_.ledger->splitCount(row.id);
        if (!row.hasChildren()) s += wxString::Format(L"  \x00B7  %d transaction%s", n, n == 1 ? "" : "s");
        if (row.lastReconciled.valid()) s += wxString(L"  \x00B7  reconciled through ") + theme::date(row.lastReconciled);
        if (row.openable()) s += wxString(L"  \x00B7  Enter opens the register");
        ctx_.setStatus(s);
    }
    void Toggle(tf::Id id) {
        if (collapsed_.count(id)) collapsed_.erase(id); else collapsed_.insert(id);
        if (!filter_.empty()) return;
        Rebuild();
    }
    void OpenRegister(const AccountRow& r) {
        if (r.openable() && ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Register, r.id});
    }

    void UpdateTooltip() {
        if (hover_ < 0) { UnsetToolTip(); return; }
        auto& r = *visible_[hover_];
        wxString t = r.path;
        if (!r.desc.empty()) t += "\n" + r.desc;
        if (r.lastReconciled.valid()) t += "\nLast reconciled " + theme::date(r.lastReconciled);
        if (r.openable()) t += "\nDouble-click to open the register";
        SetToolTip(t);
    }

    void ShowContextMenu(const wxPoint& pt) {
        if (sel_ < 0) return;
        auto& r = *visible_[sel_];
        enum { kOpen = 1, kReconcile, kExpand, kCollapse, kExpandAll, kCollapseAll };
        wxMenu m;
        m.Append(kOpen, "&Open register\tEnter")->Enable(r.openable());
        m.Append(kReconcile, "&Reconcile...")->Enable(r.openable());
        m.AppendSeparator();
        if (r.hasChildren()) {
            if (collapsed_.count(r.id)) m.Append(kExpand, "E&xpand\tRight");
            else m.Append(kCollapse, "&Collapse\tLeft");
        }
        m.Append(kExpandAll, "Expand all");
        m.Append(kCollapseAll, "Collapse all");
        tf::Id id = r.id;
        int choice = GetPopupMenuSelectionFromUser(m, pt);
        switch (choice) {
            case kOpen: OpenRegister(r); break;
            case kReconcile: if (ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Reconcile, id}); break;
            case kExpand:
            case kCollapse: Toggle(id); break;
            case kExpandAll: ExpandAll(); break;
            case kCollapseAll: CollapseAll(); break;
            default: break;
        }
    }

    void OnKey(wxKeyEvent& e) {
        int n = static_cast<int>(visible_.size());
        if (!n) { e.Skip(); return; }
        int page = std::max(1, ViewH() / kRowH - 1);
        auto* row = sel_ >= 0 ? visible_[sel_] : nullptr;
        switch (e.GetKeyCode()) {
            case WXK_UP: Select(sel_ < 0 ? 0 : std::max(0, sel_ - 1)); return;
            case WXK_DOWN: Select(sel_ < 0 ? 0 : std::min(n - 1, sel_ + 1)); return;
            case WXK_PAGEUP: Select(std::max(0, sel_ - page)); return;
            case WXK_PAGEDOWN: Select(std::min(n - 1, std::max(0, sel_) + page)); return;
            case WXK_HOME: Select(0); return;
            case WXK_END: Select(n - 1); return;
            case WXK_LEFT:
                if (!row) return;
                if (row->hasChildren() && !collapsed_.count(row->id) && filter_.empty()) { Toggle(row->id); return; }
                for (int i = sel_ - 1; i >= 0; --i)
                    if (visible_[i]->id == row->parentId) { Select(i); return; }
                return;
            case WXK_RIGHT:
                if (!row || !row->hasChildren()) return;
                if (collapsed_.count(row->id) && filter_.empty()) { Toggle(row->id); return; }
                if (sel_ + 1 < n) Select(sel_ + 1);
                return;
            case WXK_RETURN:
            case WXK_NUMPAD_ENTER:
                if (row) {
                    if (row->openable()) OpenRegister(*row);
                    else if (row->hasChildren()) Toggle(row->id);
                }
                return;
            case WXK_ESCAPE: typed_.clear(); return;
            default: e.Skip();
        }
    }
    void OnChar(wxKeyEvent& e) {
        wxChar ch = e.GetUnicodeKey();
        if (ch == WXK_NONE || ch < 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
        wxLongLong now = wxGetLocalTimeMillis();
        if ((now - lastType_).ToLong() > 900) typed_.clear();
        lastType_ = now;
        typed_ += wxString(ch).Lower();
        int n = static_cast<int>(visible_.size());
        int start = typed_.length() == 1 ? sel_ + 1 : std::max(sel_, 0);
        for (int k = 0; k < n; ++k) {
            int i = (start + k) % n;
            if (visible_[i]->name.Lower().StartsWith(typed_)) { Select(i); return; }
        }
    }

    // ---- painting

    void DrawSparkline(wxGraphicsContext* gc, const AccountRow& r, const wxRect& box, bool strong) {
        auto& c = colors();
        const auto& s = r.series;
        if (s.size() < 2 || !gc) return;
        size_t n = s.size();
        if (isBalanceSheet(r.type)) {
            int64_t lo = *std::min_element(s.begin(), s.end()), hi = *std::max_element(s.begin(), s.end());
            if (lo == hi && lo == 0) {
                gc->SetPen(wxPen(c.border, 1));
                gc->StrokeLine(box.x, box.y + box.height / 2.0, box.GetRight(), box.y + box.height / 2.0);
                return;
            }
            double span = hi == lo ? 1.0 : static_cast<double>(hi - lo);
            auto px = [&](size_t i) { return box.x + (box.width - 1) * static_cast<double>(i) / static_cast<double>(n - 1); };
            auto py = [&](size_t i) {
                if (hi == lo) return box.y + box.height / 2.0;
                return box.y + 1.5 + (box.height - 3.0) * (1.0 - static_cast<double>(s[i] - lo) / span);
            };
            wxColour line = r.type == tf::AccountType::Liability ? theme::blend(c.negative, c.surface, 0.15) : c.accent;
            if (!strong) line = theme::blend(line, c.surface, 0.15);
            auto area = gc->CreatePath();
            area.MoveToPoint(px(0), box.GetBottom() + 1.0);
            for (size_t i = 0; i < n; ++i) area.AddLineToPoint(px(i), py(i));
            area.AddLineToPoint(px(n - 1), box.GetBottom() + 1.0);
            area.CloseSubpath();
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(wxColour(line.Red(), line.Green(), line.Blue(), 28)));
            gc->FillPath(area);
            auto path = gc->CreatePath();
            path.MoveToPoint(px(0), py(0));
            for (size_t i = 1; i < n; ++i) path.AddLineToPoint(px(i), py(i));
            gc->SetPen(wxPen(line, strong ? 2 : 1.5));
            gc->StrokePath(path);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(line));
            gc->DrawEllipse(px(n - 1) - 2.5, py(n - 1) - 2.5, 5, 5);
        } else {
            int64_t hi = 0;
            for (auto v : s) hi = std::max(hi, std::llabs(v));
            double slot = static_cast<double>(box.width) / static_cast<double>(n);
            double bw = std::max(2.0, std::min(8.0, slot - 5.0));
            wxColour base = theme::blend(c.textFaint, c.surface, strong ? 0.25 : 0.5);
            wxColour last = theme::blend(r.type == tf::AccountType::Income ? c.positive : c.accent, c.surface, strong ? 0.0 : 0.2);
            gc->SetPen(*wxTRANSPARENT_PEN);
            double baseY = box.GetBottom() + 1.0;
            for (size_t i = 0; i < n; ++i) {
                double h = hi ? (box.height - 1.0) * static_cast<double>(std::max<int64_t>(s[i], 0)) / static_cast<double>(hi) : 0.0;
                if (s[i] != 0) h = std::max(h, 1.5);
                gc->SetBrush(wxBrush(i == n - 1 ? last : base));
                gc->DrawRectangle(box.x + slot * static_cast<double>(i) + (slot - bw) / 2, baseY - h, bw, h);
            }
            gc->SetPen(wxPen(c.border, 1));
            gc->StrokeLine(box.x, baseY + 0.5, box.GetRight(), baseY + 0.5);
        }
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto cs = GetClientSize();
        auto cols = Columns();
        wxRect card = cols.card;
        card.y = 0;
        card.height = std::min(kHeadH + contentH_ - scrollY_ + 1, cs.y + theme::kRadius * 2);
        if (visible_.empty()) card.height = kHeadH + 64;
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);

        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (gc) gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        bool focused = HasFocus();

        // rows (clipped below the sticky header)
        {
            wxDCClipper clip(dc, wxRect(card.x + 1, kHeadH, card.width - 2, std::max(0, card.GetBottom() - kHeadH)));
            if (gc) gc->Clip(card.x + 1, kHeadH, card.width - 2, std::max(0, card.GetBottom() - kHeadH));
            for (size_t i = 0; i < visible_.size(); ++i) {
                int y = kHeadH + rowY_[i] - scrollY_;
                if (y + kRowH < kHeadH || y > cs.y) continue;
                PaintRow(dc, gc.get(), cols, *visible_[i], static_cast<int>(i), y, focused);
            }
            if (gc) gc->ResetClip();
        }
        if (visible_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            wxString msg = filter_.empty() ? wxString("No accounts") : wxString::Format(L"No accounts match \x201C%s\x201D", filter_);
            dc.DrawText(msg, cols.nameL + 4, kHeadH + 22);
        }

        // sticky header
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x + 1, kHeadH - 1, card.GetRight(), kHeadH - 1);
        if (scrollY_ > 0) {
            dc.SetPen(wxPen(theme::blend(c.border, c.borderStrong, 0.5)));
            dc.DrawLine(card.x + 1, kHeadH - 1, card.GetRight(), kHeadH - 1);
        }
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kHeadH - dc.GetTextExtent("A").y) / 2;
        dc.DrawText("ACCOUNT", cols.nameL, hy);
        wxString trendLabel = "TREND";
        if (months_.size() >= 2)
            trendLabel = monthShort(months_.front()).Upper() + wxString(L" \x2013 ") + monthShort(months_.back()).Upper();
        dc.DrawText(trendLabel, cols.trendL, hy);
        wxString monLabel = months_.empty() ? wxString("THIS MONTH") : (monthShort(months_.back()).Upper() + wxString::Format(" %d", months_.back() / 100));
        theme::drawTextRight(dc, monLabel, cols.chgR, hy);
        dc.DrawText("OF SECTION", cols.shareL, hy);
        theme::drawTextRight(dc, "RECONCILED", cols.recR, hy);
        theme::drawTextRight(dc, "BALANCE", cols.balR, hy);
    }

    void PaintRow(wxDC& dc, wxGraphicsContext* gc, const Cols& cols, const AccountRow& r, int i, int y, bool focused) {
        auto& c = colors();
        const bool root = r.depth == 0;
        const bool sel = i == sel_;
        wxRect rr(cols.card.x + 1, y, cols.card.width - 2, kRowH);
        dc.SetPen(*wxTRANSPARENT_PEN);
        if (sel) {
            dc.SetBrush(wxBrush(focused || ctx_.screenshotMode ? c.rowSelected : theme::blend(c.rowSelected, c.surface, 0.4)));
            dc.DrawRectangle(rr);
            dc.SetBrush(wxBrush(c.accent));
            dc.DrawRectangle(rr.x, rr.y, 3, rr.height);
        } else if (i == hover_) {
            dc.SetBrush(wxBrush(c.rowHover));
            dc.DrawRectangle(rr);
        } else if (root) {
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(rr);
        }
        // separators: strong line above sections, hairline elsewhere
        if (root && i > 0) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(rr.x, y - kSectionGap, rr.GetRight() + 1, y - kSectionGap);
            dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
        } else if (i > 0) {
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.45)));
            dc.DrawLine(cols.nameL + r.depth * kIndent, y, rr.GetRight() + 1, y);
        }
        if (root) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(rr.x, y + kRowH - 1, rr.GetRight() + 1, y + kRowH - 1);
        }

        dc.SetFont(theme::font(Font::Body));
        int th = dc.GetTextExtent("Ag").y;
        int ty = y + (kRowH - th) / 2;
        int x = CaretX(r);
        if (r.hasChildren()) {
            bool open = filter_.empty() ? !collapsed_.count(r.id) : true;
            dc.SetFont(smallIconFont());
            dc.SetTextForeground(root ? c.textMuted : theme::blend(c.textMuted, c.textFaint, 0.5));
            wxString g(open ? kChevronDown : kChevronRight);
            auto gs = dc.GetTextExtent(g);
            dc.DrawText(g, x + (10 - gs.x) / 2, y + (kRowH - gs.y) / 2);
        }
        int nx = x + 16;
        dc.SetFont(theme::font(root ? Font::BodyBold : Font::Body));
        dc.SetTextForeground(c.text);
        int nameW = dc.GetTextExtent(r.name).x;
        int avail = cols.nameR - nx;
        theme::drawTextEllipsized(dc, r.name, nx, ty, avail);
        int after = nx + std::min(nameW, avail) + 10;
        dc.SetFont(theme::font(Font::Small));
        int sy = ty + (th - dc.GetTextExtent("Ag").y) / 2 + 1;
        wxString extra;
        if (r.hasChildren() && (collapsed_.count(r.id) && filter_.empty()))
            extra = wxString::Format("%d accounts", r.descendantCount);
        else if (root)
            extra = r.descendantCount ? wxString::Format("%d account%s", r.descendantCount, r.descendantCount == 1 ? "" : "s") : wxString();
        else if (!r.desc.empty())
            extra = r.desc;
        if (!extra.empty() && after < cols.nameR - 24) {
            dc.SetTextForeground(c.textFaint);
            theme::drawTextEllipsized(dc, extra, after, sy, cols.nameR - after);
        }

        // trend
        wxRect tb(cols.trendL, y + 6, cols.trendR - cols.trendL, kRowH - 12);
        DrawSparkline(gc, r, tb, root);

        // this month
        dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
        if (r.change.isZero()) {
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, wxString(L"\x2013"), cols.chgR, ty);
        } else if (isBalanceSheet(r.type)) {
            dc.SetTextForeground(r.change.cents > 0 ? c.positive : c.textMuted);
            theme::drawTextRight(dc, theme::moneySigned(r.change), cols.chgR, ty);
        } else {
            dc.SetTextForeground(r.change.cents < 0 ? c.negative : c.textMuted);
            theme::drawTextRight(dc, theme::money(r.change), cols.chgR, ty);
        }

        // share of section
        if (!root && r.share >= 0) {
            int barW = 44, barH = 4;
            wxRect track(cols.shareL, y + (kRowH - barH) / 2, barW, barH);
            theme::fillRoundRect(dc, track, 2, theme::blend(c.border, c.surface, 0.3));
            int fw = static_cast<int>(std::lround(barW * std::min(1.0, r.share)));
            if (fw > 0) {
                wxColour fill = r.depth == 1 ? theme::blend(c.accent, c.surface, 0.25) : theme::blend(c.accent, c.surface, 0.6);
                theme::fillRoundRect(dc, wxRect(track.x, track.y, std::max(fw, 3), barH), 2, fill);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            double pct = r.share * 100.0;
            wxString ps = pct >= 9.95 ? wxString::Format("%.0f%%", pct) : (pct > 0 && pct < 0.1 ? wxString("<0.1%") : wxString::Format("%.1f%%", pct));
            theme::drawTextRight(dc, ps, cols.shareR, sy);
        }

        // reconciled (balance sheet only)
        if (isBalanceSheet(r.type) && r.type != tf::AccountType::Equity) {
            dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
            if (r.reconciled.isZero()) {
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, wxString(L"\x2013"), cols.recR, ty);
            } else {
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, theme::money(r.reconciled), cols.recR, ty);
            }
        }

        // balance
        dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
        dc.SetTextForeground(r.balance.isZero() ? c.textFaint : (r.balance.cents < 0 ? c.negative : c.text));
        theme::drawTextRight(dc, theme::money(r.balance), cols.balR, ty);
    }

    AppContext& ctx_;
    std::vector<AccountRow> all_;
    std::vector<const AccountRow*> visible_;
    std::vector<int> rowY_;
    std::vector<int> months_;
    AccountsSummary summary_;
    std::set<tf::Id> collapsed_;
    wxString filter_;
    int scope_ = 0;
    bool initialized_ = false;
    int contentH_ = 0, scrollY_ = 0;
    int hover_ = -1, sel_ = -1;
    tf::Id selId_ = tf::kNoId;
    wxString typed_;
    wxLongLong lastType_ = 0;
};

// ---------------------------------------------------------------- view

AccountsView::AccountsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Accounts");
    kpis_ = new AccountsKpiStrip(header_);
    header_->Right()->Add(kpis_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);

    auto* bar = new wxPanel(this);
    bar->SetBackgroundColour(colors().appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    search_ = new AccountsSearchBox(bar);
    scope_ = new SegmentedControl(bar, {"All", "Balance sheet", "Income & expense"});
    auto* expand = new FlatButton(bar, "Expand all", ButtonStyle::Ghost);
    auto* collapse = new FlatButton(bar, "Collapse all", ButtonStyle::Ghost);
    auto* imp = new FlatButton(bar, "Import...", ButtonStyle::Secondary);
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(scope_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->AddStretchSpacer(1);
    bs->Add(expand, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(collapse, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
    bs->Add(imp, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(bs, 0, wxEXPAND | wxLEFT | wxRIGHT, theme::kPadLarge);
    bar->SetSizer(outer);
    s->Add(bar, 0, wxEXPAND | wxTOP | wxBOTTOM, 12);

    canvas_ = new AccountTreeCanvas(this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);

    search_->onChange = [this](const wxString& f) { canvas_->SetFilter(f); };
    search_->onLeave = [this] { canvas_->FocusFirstMatch(); };
    scope_->onChange = [this](int i) { canvas_->SetScope(i); };
    expand->onClick = [this] { canvas_->ExpandAll(); };
    collapse->onClick = [this] { canvas_->CollapseAll(); };
    imp->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Import}); };
    canvas_->onSummary = [this] {
        auto& sm = canvas_->Summary();
        kpis_->Set(sm);
        wxString sub = wxString::Format("%d accounts", sm.accountCount);
        if (sm.through.valid()) sub += wxString(L"  \x00B7  balances through ") + theme::date(sm.through);
        header_->SetSubtitle(sub);
        header_->Layout();
    };
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.ControlDown() && (e.GetKeyCode() == 'F' || e.GetKeyCode() == 'f')) { search_->FocusText(); return; }
        e.Skip();
    });
}

void AccountsView::Reload() { canvas_->Load(); }

bool AccountsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "expanded") { canvas_->ExpandAll(); return true; }
    return false;
}
