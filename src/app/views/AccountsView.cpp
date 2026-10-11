#include "Export.h"
#include "views/AccountsView.h"

#include "Invest.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/time.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

#include "AccountDialogs.h"
#include "AccountOps.h"
#include "BalanceSheet.h"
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
// Accounting (chart-of-accounts) order: 1 Assets, 2 Liabilities, 3 Equity, 4 Income, 5 Expenses.
int sectionRank(tf::AccountType t) {
    switch (t) {
        case tf::AccountType::Asset: return 0;
        case tf::AccountType::Liability: return 1;
        case tf::AccountType::Equity: return 2;
        case tf::AccountType::Income: return 3;
        case tf::AccountType::Expense: return 4;
    }
    return 5;
}
// Ids of the computed equity rows (never real account ids, which are positive).
constexpr tf::Id kRetainedId = -2, kNetIncomeId = -3, kUnrealizedId = -4;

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
    int shareTenths = 0;                    // displayed share in 0.1% steps
    tf::Date lastReconciled;
    bool computed = false;  // derived row (equity earnings), not a stored account
    bool closed = false;    // hidden (closed) account: listed dimmed so it can be reopened
    wxString credit;        // card / line of credit with a limit: "6,322.00 available of 8,000.00 (21% used)"
    int creditLevel = 0;    // tf::CreditStatus::Level
    wxString details;       // tooltip: masked number, credit, APR
    bool hasChildren() const { return childCount > 0; }
    bool openable() const {
        // an investment account opens as its holdings even though its holdings are sub-accounts
        return !computed && (childCount == 0 || kind == tf::AccountKind::Investment) &&
               (type == tf::AccountType::Asset || type == tf::AccountType::Liability);
    }
};

struct AccountsSummary {
    tf::BalanceSheetSummary bs;
    tf::Money netWorthChange;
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
        const auto& b = s.bs;
        wxString mon = monthShort(s.monthKey);
        // Reads as the accounting identity: Assets - Liabilities = Net worth.
        items_.push_back({"ASSETS", theme::money(b.assets), c.text, {}, c.textMuted, {}});
        items_.push_back({"LIABILITIES", theme::money(b.liabilities), c.text, "owed", c.textMuted, wxString(L"\x2212")});
        Item nw{"NET WORTH", theme::money(b.netWorth()), b.netWorth().cents < 0 ? c.negative : c.text, {}, c.textMuted, "="};
        if (!s.netWorthChange.isZero()) {
            nw.sub = theme::moneySigned(s.netWorthChange) + " in " + mon;
            nw.subColour = s.netWorthChange.cents > 0 ? c.positive : c.negative;
        }
        items_.push_back(nw);
        tf::Money net = b.netIncomeYtd();
        Item ni{wxString::Format("NET INCOME %d", s.year), theme::money(net), net.cents < 0 ? c.negative : c.text, {}, c.textMuted, {}};
        if (b.incomeYtd.cents > 0) {
            double rate = 100.0 * static_cast<double>(net.cents) / static_cast<double>(b.incomeYtd.cents);
            ni.sub = wxString::Format("%.1f%% of income", rate);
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
        wxString op;  // operator drawn between this item and the previous one; empty = divider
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
                if (it.op.empty()) {
                    dc.SetPen(wxPen(c.border));
                    dc.DrawLine(x, top + 4, x, top + 38);
                } else {
                    dc.SetFont(kpiValueFont());
                    dc.SetTextForeground(c.textFaint);
                    auto os = dc.GetTextExtent(it.op);
                    dc.DrawText(it.op, x - os.x / 2, top + 15);
                }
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
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            UpdateScroll();
            // A selection made before the canvas had its real height is scrolled into view now.
            if (ensurePending_ && ViewH() >= 2 * kRowH) { ensurePending_ = false; EnsureVisible(sel_); }
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;  // a stray desktop cursor must not tint rows in shots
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

        // Everything on this screen is "as of today": later-dated items are excluded everywhere.
        tf::Date today = ctx_.today.valid() ? ctx_.today : L.lastTransactionDate();
        if (!today.valid()) today = tf::Date::today();
        const tf::BalanceSheetSummary bs = tf::balanceSheet(L, today);
        const int fyStartKey = bs.fiscalYearStart.monthKey();

        // month window: up to the last 12 months ending with today's month
        tf::Date first = L.firstTransactionDate();
        int endKey = today.monthKey();
        int startKey = endKey;
        if (first.valid()) startKey = std::max(first.monthKey(), tf::monthKeyAdd(endKey, -11));
        if (startKey > endKey) startKey = endKey;
        for (int k = startKey; k <= endKey; k = tf::monthKeyAdd(k, 1)) months_.push_back(k);
        const size_t nm = months_.size();
        auto monthIndex = [&](int key) -> int {
            for (size_t i = 0; i < nm; ++i)
                if (months_[i] == key) return static_cast<int>(i);
            return -1;
        };
        auto isPnl = [&](tf::Id a) {
            auto it = idx.find(a);
            return it != idx.end() && !isBalanceSheet(accts[it->second].type);
        };

        // own activity by month (window), before the window, and fiscal-YTD; all raw cents
        std::unordered_map<tf::Id, std::vector<int64_t>> act;
        std::unordered_map<tf::Id, int64_t> before;
        std::unordered_map<tf::Id, tf::Money> ytdOwn;
        std::map<int, int64_t> pnlRawByMonth;  // income + expense raw per month (negative = profit)
        {
            auto st = L.db().prepare(
                "SELECT s.account_id, t.date/100, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
                "WHERE t.date<=? GROUP BY 1,2");
            st.bind(1, today.ymd);
            while (st.step()) {
                tf::Id a = st.i64(0);
                int key = static_cast<int>(st.i64(1));
                int64_t v = st.i64(2);
                if (isPnl(a)) pnlRawByMonth[key] += v;
                if (key >= fyStartKey) ytdOwn[a] += tf::Money(v);
                if (nm && key < months_.front()) { before[a] += v; continue; }
                int mi = monthIndex(key);
                if (mi < 0) continue;
                auto& vec = act[a];
                if (vec.size() != nm) vec.assign(nm, 0);
                vec[mi] += v;
            }
        }
        std::unordered_map<tf::Id, tf::Money> recOwn;
        {
            auto st = L.db().prepare(
                "SELECT s.account_id, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
                "WHERE s.state='y' AND t.date<=? GROUP BY s.account_id");
            st.bind(1, today.ymd);
            while (st.step()) recOwn[st.i64(0)] = tf::Money(st.i64(1));
        }
        auto tot = L.rollUp(tf::valuedBalances(L, today));  // holdings at market value
        auto ytd = L.rollUp(ytdOwn);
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
            if (a.parentId != tf::kNoId) kids[a.parentId]++;
            for (tf::Id p = a.parentId; p != tf::kNoId;) {
                desc[p]++;
                auto pi = idx.find(p);
                p = pi == idx.end() ? tf::kNoId : accts[pi->second].parentId;
            }
        }

        size_t equityRoot = SIZE_MAX;
        for (auto& a : accts) {
            AccountRow r;
            r.id = a.id;
            r.closed = a.hidden;
            r.parentId = a.parentId;
            for (char ch : a.fullName) r.depth += (ch == ':');
            r.childCount = kids[a.id];
            r.descendantCount = desc[a.id];
            r.name = theme::u8(a.name);
            r.desc = theme::u8(a.description);
            r.path = theme::u8(a.fullName);
            if (isBalanceSheet(a.type) && kids[a.id] == 0) {
                tf::Money raw = tf::Money(tot[a.id]);
                r.details = acctui::DetailsTooltip(a, raw);
                auto cs = tf::creditStatus(a, raw);
                if (cs.hasLimit) {
                    r.credit = cs.overLimit ? "Over the limit by " + theme::money(-cs.available) + " (" + theme::money(cs.limit) + " limit)"
                                            : theme::money(cs.available) + " available of " + theme::money(cs.limit) + " (" +
                                                  theme::u8(tf::formatUtilization(cs.utilizationBp)) + " used)";
                    r.creditLevel = static_cast<int>(cs.level);
                }
            }
            r.type = a.type;
            r.kind = a.kind;
            // balance-sheet accounts: balance as of today; income/expense: fiscal year to date
            r.balance = shown(a.type, isBalanceSheet(a.type) ? tot[a.id] : ytd[a.id]);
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
            if (a.parentId == tf::kNoId && a.type == tf::AccountType::Equity) equityRoot = all_.size();
            all_.push_back(std::move(r));
        }

        // Holdings count at market value: add market value - cost basis to their month-end series
        // (and their ancestors'); the book-wide total becomes the computed unrealized-gains row.
        std::vector<int64_t> adjTotal(nm, 0);
        if (nm && std::any_of(accts.begin(), accts.end(), [](const tf::Account& a) { return tf::isSecurityAccount(a); })) {
            std::unordered_map<tf::Id, std::vector<int64_t>> adj;
            for (size_t i = 0; i < nm; ++i) {
                tf::Date end = tf::Date(months_[i] * 100 + 1).lastOfMonth();
                if (end > today) end = today;
                auto mv = tf::marketValues(L, end);
                auto ob = L.allBalances(end);
                for (auto& [id, v] : mv) {
                    int64_t d = (v - ob[id]).cents;
                    if (!d) continue;
                    adjTotal[i] += d;
                    for (tf::Id p = id; p != tf::kNoId;) {
                        auto& vec = adj[p];
                        if (vec.size() != nm) vec.assign(nm, 0);
                        vec[i] += d;
                        auto pi = idx.find(p);
                        p = pi == idx.end() ? tf::kNoId : accts[pi->second].parentId;
                    }
                }
            }
            for (auto& r : all_) {
                auto it = adj.find(r.id);
                if (it == adj.end()) continue;
                for (size_t i = 0; i < nm; ++i) r.series[i] += it->second[i];
                r.change += tf::Money(it->second[nm - 1] - (nm >= 2 ? it->second[nm - 2] : 0));
            }
        }

        // Income and expenses are never closed into equity in this book, so (like a balance-sheet
        // report) the Equity section shows the earnings that belong to it as computed rows:
        // retained earnings of earlier fiscal years and net income of this one. With them the
        // Equity total equals Assets - Liabilities.
        if (equityRoot != SIZE_MAX) {
            const tf::Id rootId = all_[equityRoot].id;
            // cumulative net income at each window month end, split at that month's fiscal-year start
            std::vector<int64_t> cur(nm, 0), ret(nm, 0);
            for (size_t i = 0; i < nm; ++i) {
                int fy = tf::fiscalYearStart(tf::Date(months_[i] * 100 + 1)).monthKey();
                for (auto& [k, raw] : pnlRawByMonth) {
                    if (k > months_[i]) break;
                    (k >= fy ? cur[i] : ret[i]) -= raw;
                }
            }
            auto lastChange = [&](const std::vector<int64_t>& s, bool resetsAtFy) {
                if (!nm) return tf::Money();
                bool fresh = nm == 1 || (resetsAtFy && months_[nm - 1] == fyStartKey);
                return tf::Money(s[nm - 1] - (fresh ? 0 : s[nm - 2]));
            };
            std::vector<AccountRow> extra;
            auto make = [&](tf::Id id, const wxString& name, const wxString& d, tf::Money bal,
                            const std::vector<int64_t>& series, bool resets) {
                AccountRow r;
                r.id = id;
                r.parentId = rootId;
                r.depth = 1;
                r.computed = true;
                r.name = name;
                r.desc = d;
                r.path = "Equity:" + name;
                r.type = tf::AccountType::Equity;
                r.balance = bal;
                r.series = series;
                r.change = lastChange(series, resets);
                extra.push_back(std::move(r));
            };
            bool anyRetained = !bs.retainedEarnings.isZero() ||
                               std::any_of(ret.begin(), ret.end(), [](int64_t x) { return x != 0; });
            if (anyRetained)
                make(kRetainedId, "Retained earnings", wxString(L"Net income of earlier fiscal years \x00B7 computed"),
                     bs.retainedEarnings, ret, false);
            if (!bs.unrealizedGains.isZero() || std::any_of(adjTotal.begin(), adjTotal.end(), [](int64_t x) { return x != 0; }))
                make(kUnrealizedId, "Unrealized gains", wxString(L"Holdings at market value \x2212 cost basis \x00B7 computed"),
                     bs.unrealizedGains, adjTotal, false);
            make(kNetIncomeId, wxString::Format("Net income %d", bs.fiscalYearStart.year()),
                 wxString(L"Income \x2212 Expenses since ") + theme::date(bs.fiscalYearStart) + wxString(L" \x00B7 computed"),
                 bs.netIncomeYtd(), cur, true);
            auto& er = all_[equityRoot];
            for (auto& r : extra) {
                er.childCount++;
                er.balance += r.balance;
                er.change += r.change;
                for (size_t i = 0; i < nm; ++i) er.series[i] += r.series[i];
            }
            // insert right after the last row of the Equity subtree
            size_t pos = equityRoot + 1;
            while (pos < all_.size() && all_[pos].depth > 0 && all_[pos].type == tf::AccountType::Equity) ++pos;
            all_.insert(all_.begin() + static_cast<std::ptrdiff_t>(pos), extra.begin(), extra.end());
        }

        // accounting order: Assets, Liabilities, Equity, Income, Expenses (stable within a section)
        std::stable_sort(all_.begin(), all_.end(), [](const AccountRow& a, const AccountRow& b) {
            return sectionRank(a.type) < sectionRank(b.type);
        });

        // shares of the section (root) total
        std::unordered_map<tf::Id, tf::Money> rootBal;
        std::unordered_map<tf::Id, tf::Id> parentOf;
        for (auto& r : all_) {
            parentOf[r.id] = r.parentId;
            if (r.parentId == tf::kNoId) rootBal[r.id] = r.balance;
        }
        for (auto& r : all_) {
            if (r.parentId == tf::kNoId) continue;
            tf::Id root = r.id;
            for (tf::Id p = r.parentId; p != tf::kNoId;) {
                root = p;
                auto it = parentOf.find(p);
                p = it == parentOf.end() ? tf::kNoId : it->second;
            }
            int64_t rb = std::llabs(rootBal[root].cents);
            if (rb > 0) r.share = static_cast<double>(std::llabs(r.balance.cents)) / static_cast<double>(rb);
            if (r.share >= 0) r.shareTenths = static_cast<int>(std::lround(r.share * 1000.0));
        }
        // Direct children of a section are shown to 0.1% and must add up to exactly 100.0%:
        // round them with the largest-remainder method when they all carry the section's sign.
        for (auto& root : all_) {
            if (root.parentId != tf::kNoId || root.balance.isZero()) continue;
            std::vector<AccountRow*> kidsOf;
            bool sameSign = true;
            int64_t sum = 0;
            for (auto& r : all_)
                if (r.parentId == root.id) {
                    kidsOf.push_back(&r);
                    sum += r.balance.cents;
                    if (!r.balance.isZero() && ((r.balance.cents < 0) != (root.balance.cents < 0))) sameSign = false;
                }
            if (!sameSign || sum != root.balance.cents || kidsOf.empty()) continue;
            int total = 0;
            std::vector<std::pair<double, AccountRow*>> rem;
            for (auto* r : kidsOf) {
                double exact = r->share * 1000.0;
                r->shareTenths = static_cast<int>(std::floor(exact));
                total += r->shareTenths;
                rem.push_back({exact - std::floor(exact), r});
            }
            std::stable_sort(rem.begin(), rem.end(), [](auto& a, auto& b) { return a.first > b.first; });
            for (size_t k = 0; total < 1000 && k < rem.size(); ++k, ++total) rem[k].second->shareTenths++;
        }

        // summary
        summary_ = {};
        summary_.bs = bs;
        summary_.monthKey = endKey;
        summary_.year = bs.fiscalYearStart.year();
        summary_.through = today;
        for (auto& r : all_) {
            if (r.computed) continue;
            if (r.parentId == tf::kNoId) {
                if (r.type == tf::AccountType::Asset || r.type == tf::AccountType::Liability) summary_.netWorthChange += r.change;
            } else {
                summary_.accountCount++;
            }
        }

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
    tf::Id SelectedId() const { return sel_ >= 0 && !visible_[sel_]->computed ? visible_[sel_]->id : tf::kNoId; }
    // Selects an account, expanding its ancestors (after create / navigate).
    void SelectAccount(tf::Id id) {
        if (id == tf::kNoId) return;
        std::unordered_map<tf::Id, tf::Id> parentOf;
        for (auto& r : all_) parentOf[r.id] = r.parentId;
        if (!parentOf.count(id)) return;
        for (tf::Id p = parentOf[id]; p != tf::kNoId; p = parentOf.count(p) ? parentOf[p] : tf::kNoId) collapsed_.erase(p);
        selId_ = id;
        Rebuild();
        if (sel_ >= 0) Select(sel_);
    }
    void ExpandAll() { collapsed_.clear(); Rebuild(); }
    void CollapseAll() { collapsed_ = DefaultCollapsed(); Rebuild(); }
    void FocusFirstMatch() {
        SetFocus();
        if (sel_ < 0 && !visible_.empty()) Select(0);
    }

private:
    static constexpr int kMarginX = theme::kPadLarge;
    static constexpr int kHeadH = 32;
    static constexpr int kRowH = 24;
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
        // Not laid out yet (a tiny client height would scroll the row to the bottom edge):
        // defer to the first real size event.
        if (ViewH() < 2 * kRowH) { ensurePending_ = true; return; }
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
        if (row.computed) { ctx_.setStatus(row.name + wxString(L"  \x00B7  ") + row.desc); return; }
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
        if (!r.details.empty()) t += "\n" + r.details;
        if (r.lastReconciled.valid()) t += "\nLast reconciled " + theme::date(r.lastReconciled);
        if (r.openable()) t += "\nDouble-click to open the register";
        SetToolTip(t);
    }

    void ShowContextMenu(const wxPoint& pt) {
        if (sel_ < 0) return;
        auto& r = *visible_[sel_];
        enum { kOpen = 1, kReconcile, kExpand, kCollapse, kExpandAll, kCollapseAll, kAcct = 100 };
        wxMenu m;
        m.Append(kOpen, "&Open register\tEnter")->Enable(r.openable());
        m.Append(kReconcile, "&Reconcile...")->Enable(r.openable() && !r.closed);
        m.AppendSeparator();
        acctui::AppendAccountItems(m, ctx_, r.computed ? tf::kNoId : r.id, kAcct);
        m.AppendSeparator();
        if (r.hasChildren()) {
            if (collapsed_.count(r.id)) m.Append(kExpand, "E&xpand\tRight");
            else m.Append(kCollapse, "&Collapse\tLeft");
        }
        m.Append(kExpandAll, "Expand all");
        m.Append(kCollapseAll, "Collapse all");
        tf::Id id = r.id;
        int choice = GetPopupMenuSelectionFromUser(m, pt);
        if (acctui::HandleAccountItem(choice, this, ctx_, r.computed ? tf::kNoId : id, kAcct)) return;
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
            case WXK_F2:
                if (row && !row->computed) acctui::EditAccount(this, ctx_, row->id);
                return;
            case WXK_DELETE:
                if (row && !row->computed) acctui::DeleteAccount(this, ctx_, row->id);
                return;
            case WXK_WINDOWS_MENU:
                if (row) ShowContextMenu(wxPoint(CaretX(*row) + 40, kHeadH + rowY_[sel_] - scrollY_ + kRowH));
                return;
            default:
                if (e.GetKeyCode() == WXK_F10 && e.ShiftDown() && row) {
                    ShowContextMenu(wxPoint(CaretX(*row) + 40, kHeadH + rowY_[sel_] - scrollY_ + kRowH));
                    return;
                }
                e.Skip();
        }
    }
    void OnChar(wxKeyEvent& e) {
        wxChar ch = e.GetUnicodeKey();
        if (ch == WXK_NONE || ch < 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
        wxLongLong now = wxGetLocalTimeMillis();
        if ((now - lastType_).GetValue() > 900) typed_.clear();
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
        if (r.computed) {
            // derived row: italic name with a small "fx"-style marker, never a stored account
            dc.SetFont(theme::font(Font::Body).Italic());
        } else {
            dc.SetFont(theme::font(root ? Font::BodyBold : Font::Body));
        }
        dc.SetTextForeground(r.computed || r.closed ? c.textMuted : c.text);
        int nameW = dc.GetTextExtent(r.name).x;
        int avail = cols.nameR - nx;
        theme::drawTextEllipsized(dc, r.name, nx, ty, avail);
        int after = nx + std::min(nameW, avail) + 10;
        if (r.closed && after < cols.nameR - 60) {
            dc.SetFont(theme::font(Font::SmallBold));
            wxString chip = "CLOSED";
            wxSize cs = dc.GetTextExtent(chip);
            wxRect pill(after, y + (kRowH - cs.y - 4) / 2, cs.x + 12, cs.y + 4);
            theme::fillRoundRect(dc, pill, 4, c.surfaceAlt, c.border);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(chip, pill.x + 6, pill.y + 2);
            after = pill.GetRight() + 10;
            dc.SetFont(theme::font(Font::Small));
        }
        dc.SetFont(theme::font(Font::Small));
        int sy = ty + (th - dc.GetTextExtent("Ag").y) / 2 + 1;
        wxString extra;
        if (r.hasChildren() && (collapsed_.count(r.id) && filter_.empty()))
            extra = wxString::Format("%d accounts", r.descendantCount);
        else if (root)
            extra = r.descendantCount ? wxString::Format("%d account%s", r.descendantCount, r.descendantCount == 1 ? "" : "s") : wxString();
        else if (!r.desc.empty())
            extra = r.desc;
        if (root && !isBalanceSheet(r.type))
            extra += wxString(L"  \x00B7  ") + wxString::Format("%d to date", summary_.year);
        if (!r.credit.empty() && !root && after < cols.nameR - 24) {
            // available credit first, coloured by how much of the limit is used
            dc.SetTextForeground(r.creditLevel == 2 ? c.negative : r.creditLevel == 1 ? c.warning : c.textMuted);
            theme::drawTextEllipsized(dc, r.credit, after, sy, cols.nameR - after);
            after += dc.GetTextExtent(r.credit).x + 12;
            if (!extra.empty()) extra = wxString(L"\x00B7  ") + extra;
        }
        if (!extra.empty() && after < cols.nameR - 24) {
            dc.SetTextForeground(c.textFaint);
            theme::drawTextEllipsized(dc, extra, after, sy, cols.nameR - after);
            after += dc.GetTextExtent(extra).x + 12;
        }
        // Equity proves the books: its total must equal Assets - Liabilities.
        if (root && r.type == tf::AccountType::Equity && after < cols.nameR - 60) {
            tf::Money off = summary_.bs.imbalance();
            wxString badge = off.isZero() ? wxString(L"\x2713  Equals Assets \x2212 Liabilities")
                                          : wxString(L"Out of balance by ") + theme::money(off);
            wxSize bsz = dc.GetTextExtent(badge);
            wxRect pill(after, y + (kRowH - bsz.y - 4) / 2, bsz.x + 14, bsz.y + 4);
            if (pill.GetRight() < cols.nameR) {
                theme::fillRoundRect(dc, pill, pill.height / 2, off.isZero() ? c.positiveSoft : c.negativeSoft);
                dc.SetTextForeground(off.isZero() ? c.positive : c.negative);
                dc.DrawText(badge, pill.x + 7, pill.y + 2);
            }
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
            wxString ps = r.shareTenths == 0 && r.share > 0 ? wxString("<0.1%")
                                                            : wxString::Format("%d.%d%%", r.shareTenths / 10, r.shareTenths % 10);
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
    bool ensurePending_ = false;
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
    auto* add = new FlatButton(bar, "+ New account", ButtonStyle::Primary);
    add->SetAccessibleName("New account");
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(scope_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->AddStretchSpacer(1);
    bs->Add(expand, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(collapse, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
    bs->Add(imp, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->Add(add, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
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
    add->onClick = [this] {
        tf::Id sel = canvas_->SelectedId();
        auto* a = ctx_.ledger->account(sel);
        bool group = a && (!ctx_.ledger->children(sel).empty() || a->parentId == tf::kNoId);
        acctui::NewAccount(this, ctx_, group ? sel : tf::kNoId);
    };
    canvas_->onSummary = [this] {
        auto& sm = canvas_->Summary();
        kpis_->Set(sm);
        wxString sub = wxString::Format("%d accounts", sm.accountCount);
        if (sm.through.valid()) sub += wxString(L"  \x00B7  balances through ") + theme::date(sm.through);
        header_->SetSubtitle(sub);
        header_->Layout();
    };
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.ControlDown() && !e.ShiftDown() && (e.GetKeyCode() == 'F' || e.GetKeyCode() == 'f')) { search_->FocusText(); return; }
        e.Skip();
    });
}

void AccountsView::Reload() { canvas_->Load(); }

void AccountsView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId) canvas_->SelectAccount(req.accountId);
}

tf::Id AccountsView::SelectedAccount() const { return canvas_->SelectedId(); }

bool AccountsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "expanded") { canvas_->ExpandAll(); return true; }
    return false;
}

bool AccountsView::BuildExportDoc(tf::TableDoc& out) const {
    out = tf::docAccountList(*ctx_.ledger, ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today());
    return true;
}
