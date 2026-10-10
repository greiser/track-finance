#include "views/SpendingReport.h"

#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/ffile.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>

#include "Budgets.h"
#include "Forms.h"
#include "Spending.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSlots = 6;      // groups that get their own colour; the rest share "other" grey
constexpr int kOtherSlot = kSlots;

const char* kMonShort[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

wxString monShort(int key) { return kMonShort[(key % 100 + 11) % 12]; }

wxString moneyNoSym(tf::Money m) { return theme::money(m, false); }

// "$9.1k" style compact axis / column labels.
wxString compact(double v) {
    double a = std::fabs(v);
    wxString s;
    if (a >= 1000) s = wxString::Format("%.1fk", a / 1000.0);
    else s = wxString::Format("%.0f", a);
    s.Replace(".0k", "k");
    return (v < 0 ? "-$" : "$") + s;
}

tf::Money divRound(tf::Money m, int n) {
    if (n <= 0) return m;
    return tf::Money(static_cast<int64_t>(std::llround(static_cast<double>(m.cents) / n)));
}

wxColour slotColour(int slot) {
    auto& c = colors();
    return slot >= 0 && slot < kSlots ? c.chart[slot] : theme::blend(c.chart[7], c.surface, 0.25);
}

// ------------------------------------------------------------------ model
// The numbers come from tf::buildSpendingReport (src/core/Spending.h, unit tested); this adapter
// only adds presentation state (colour slots, per-slot month stacks).

struct Row {
    tf::Id id = tf::kNoId;   // account id; negative for a group's "(other)" own-postings line
    wxString name;
    int depth = 0;           // 0 = group (child of Expenses), 1 = subcategory
    int parent = -1;
    std::vector<int> kids;
    std::vector<tf::Money> months;  // chart window
    tf::Money total, last, avg;
    tf::Money budget, budgetSpent, unbudgeted, payroll;
    int overLeaves = 0, budgetedLeaves = 0;
    int slot = kOtherSlot;
};

struct Model {
    tf::SpendingReportData d;
    int fromKey = 0, toKey = 0, chartFrom = 0;
    int rangeMonths = 1, chartMonths = 1;
    tf::Date fromDate, toDate;
    std::vector<Row> rows;
    std::vector<int> groups;                 // table groups, by total desc
    std::vector<int> donut;                  // groups with positive spending (donut / colour slots)
    std::vector<tf::Money> monthTotals, monthBudgets;  // chart window
    std::vector<std::vector<tf::Money>> monthSlots;  // [month][slot 0..kSlots]
    tf::Money total, last, avg;
    tf::Money budget, budgetSpent;
    int overBudget = 0, budgetedCats = 0, txnCount = 0, otherGroups = 0;
    bool all = false;
    bool inRange(int mi) const { return mi >= chartMonths - rangeMonths; }
};

Model buildModel(const tf::Ledger& L, tf::Date today, SpendingReport::Period p, tf::SpendScope scope, tf::Id budgetId) {
    Model m;
    m.toKey = today.monthKey();
    tf::Date first = L.firstTransactionDate();
    int firstKey = first.valid() ? std::min(first.monthKey(), m.toKey) : m.toKey;
    int span = 1;
    switch (p) {
        case SpendingReport::Period::ThisMonth: span = 1; break;
        case SpendingReport::Period::ThreeMonths: span = 3; break;
        case SpendingReport::Period::YearToDate: span = today.month(); break;
        case SpendingReport::Period::TwelveMonths: span = 12; break;
    }
    tf::SpendingQuery q;
    q.fromKey = std::max(firstKey, tf::monthKeyAdd(m.toKey, -(span - 1)));
    q.toKey = m.toKey;
    q.chartFromKey = std::min(q.fromKey, std::max(firstKey, tf::monthKeyAdd(m.toKey, -5)));
    q.asOf = today;
    q.scope = scope;
    q.budgetId = budgetId;
    m.d = tf::buildSpendingReport(L, q);
    const auto& d = m.d;
    m.all = scope == tf::SpendScope::AllExpenses;
    m.fromKey = d.query.fromKey;
    m.chartFrom = d.query.chartFromKey;
    m.rangeMonths = d.rangeMonths;
    m.chartMonths = d.chartMonths;
    m.fromDate = d.fromDate;
    m.toDate = d.toDate;
    for (const auto& ln : d.lines) {
        Row r;
        r.id = ln.ownPostings ? -ln.accountId : ln.accountId;
        r.name = theme::u8(ln.name);
        r.depth = ln.depth;
        r.parent = ln.parent;
        r.kids = ln.kids;
        r.months = ln.months;
        r.total = ln.total;
        r.last = ln.last;
        r.avg = ln.avg;
        r.budget = ln.budget;
        r.budgetSpent = ln.budgetedSpent;
        r.unbudgeted = ln.unbudgetedSpent;
        r.payroll = ln.payroll;
        r.overLeaves = ln.overBudgetLeaves;
        r.budgetedLeaves = ln.budgetedLeaves;
        m.rows.push_back(std::move(r));
    }
    m.groups = d.groups;
    for (int g : m.groups)
        if (m.rows[g].total.cents > 0) m.donut.push_back(g);
    for (size_t i = 0; i < m.donut.size(); ++i) {
        int slot = i < static_cast<size_t>(kSlots) ? static_cast<int>(i) : kOtherSlot;
        m.rows[m.donut[i]].slot = slot;
        for (int k : m.rows[m.donut[i]].kids) m.rows[k].slot = slot;
    }
    m.otherGroups = std::max(0, static_cast<int>(m.donut.size()) - kSlots);
    m.total = d.total;
    m.last = d.last;
    m.avg = d.avg;
    m.budget = d.budget;
    m.budgetSpent = d.budgetedSpent;
    m.overBudget = d.overBudget;
    m.budgetedCats = d.budgetedCategories;
    m.txnCount = d.transactions;
    m.monthTotals = d.monthTotals;
    m.monthBudgets = d.monthBudgets;
    m.monthSlots.assign(m.chartMonths, std::vector<tf::Money>(kSlots + 1));
    for (int g : m.groups)
        for (int mi = 0; mi < m.chartMonths; ++mi) m.monthSlots[mi][m.rows[g].slot] += m.rows[g].months[mi];
    return m;
}

wxString rangeLabel(tf::Date a, tf::Date b) {
    if (!a.valid() || !b.valid()) return {};
    // dates can come from a damaged book: never index outside the table
    auto mon = [](tf::Date d) { return d.month() >= 1 && d.month() <= 12 ? kMonShort[d.month() - 1] : "?"; };
    wxString left = wxString::Format("%s %d", mon(a), a.day());
    wxString right = wxString::Format("%s %d, %d", mon(b), b.day(), b.year());
    if (a.year() != b.year()) left += wxString::Format(", %d", a.year());
    return left + wxString(L" \x2013 ") + right;
}

}  // namespace

// ================================================================== canvas

class SpendingCanvas : public wxWindow {
public:
    enum class SortKey { Spent, Name, Last, Avg, Budget, Left, Used };

    SpendingCanvas(wxWindow* parent, AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &SpendingCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, &SpendingCanvas::OnMotion, this);
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { SetHover(-1, -1, -1); });
        Bind(wxEVT_LEFT_DOWN, &SpendingCanvas::OnLeftDown, this);
        Bind(wxEVT_LEFT_DCLICK, &SpendingCanvas::OnDClick, this);
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            int before = scroll_;
            scroll_ -= e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * 3;
            ClampScroll();
            if (scroll_ != before) Refresh();
        });
        Bind(wxEVT_KEY_DOWN, &SpendingCanvas::OnKey, this);
    }

    void Load(SpendingReport::Period p, tf::SpendScope scope, tf::Id budgetId = tf::kNoId) {
        tf::Date today = ctx_.screenshotMode ? ctx_.today : tf::Date::today();
        model_ = buildModel(*ctx_.ledger, today, p, scope, budgetId);
        if (!initialized_) {
            // First load: open the groups that hold an over-budget category, so every overspend is
            // visible without clicking; with none over, open the two largest groups.
            for (int g : model_.groups)
                if (!model_.rows[g].kids.empty() && model_.rows[g].overLeaves > 0) expanded_.insert(model_.rows[g].id);
            int opened = 0;
            bool anyOver = !expanded_.empty();
            for (int g : model_.groups)
                if (!anyOver && !model_.rows[g].kids.empty() && opened < 2) {
                    expanded_.insert(model_.rows[g].id);
                    ++opened;
                }
            initialized_ = true;
        }
        if (selectedId_ != tf::kNoId) {
            bool found = false;
            for (auto& r : model_.rows) found |= r.id == selectedId_;
            if (!found) selectedId_ = tf::kNoId;
        }
        RebuildVisible();
        Refresh();
    }

    const Model& model() const { return model_; }
    bool AllExpanded() const {
        for (int g : model_.groups)
            if (!model_.rows[g].kids.empty() && !expanded_.count(model_.rows[g].id)) return false;
        return true;
    }
    void ExpandAll(bool on) {
        expanded_.clear();
        if (on)
            for (int g : model_.groups)
                if (!model_.rows[g].kids.empty()) expanded_.insert(model_.rows[g].id);
        RebuildVisible();
        Refresh();
        if (onExpandChanged) onExpandChanged();
    }
    std::function<void()> onExpandChanged;

private:
    // ---------------------------------------------------------- ordering / visibility
    std::vector<int> Sorted(std::vector<int> idx) const {
        auto& R = model_.rows;
        auto left = [&](const Row& r) { return r.budget.cents > 0 ? (r.budget - r.budgetSpent).cents : INT64_MIN; };
        auto used = [&](const Row& r) { return r.budget.cents > 0 ? static_cast<double>(r.budgetSpent.cents) / r.budget.cents : -1.0; };
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
            const Row &x = R[a], &y = R[b];
            switch (sortKey_) {
                case SortKey::Name: return sortDesc_ ? x.name.CmpNoCase(y.name) > 0 : x.name.CmpNoCase(y.name) < 0;
                case SortKey::Last: return sortDesc_ ? x.last > y.last : x.last < y.last;
                case SortKey::Avg: return sortDesc_ ? x.avg > y.avg : x.avg < y.avg;
                case SortKey::Spent: return sortDesc_ ? x.total > y.total : x.total < y.total;
                case SortKey::Budget: return sortDesc_ ? x.budget > y.budget : x.budget < y.budget;
                case SortKey::Left: return sortDesc_ ? left(x) > left(y) : left(x) < left(y);
                case SortKey::Used: return sortDesc_ ? used(x) > used(y) : used(x) < used(y);
            }
            return false;
        });
        return idx;
    }

    void RebuildVisible() {
        visible_.clear();
        for (int g : Sorted(model_.groups)) {
            visible_.push_back(g);
            if (expanded_.count(model_.rows[g].id)) {
                std::vector<int> kids;
                for (int k : model_.rows[g].kids)
                    if (!model_.rows[k].total.isZero() || model_.rows[k].budget.cents > 0) kids.push_back(k);
                for (int k : Sorted(kids)) visible_.push_back(k);
            }
        }
        ClampScroll();
    }

    void ClampScroll() {
        int maxScroll = std::max(0, static_cast<int>(visible_.size()) - bodyRows_);
        scroll_ = std::clamp(scroll_, 0, maxScroll);
    }

    int RowAt(wxPoint p) const {
        for (auto& [rc, idx] : rowRects_)
            if (rc.Contains(p)) return idx;
        return -1;
    }

    // ---------------------------------------------------------- interaction
    int GroupOf(int row) const { return row < 0 ? -1 : (model_.rows[row].depth == 0 ? row : model_.rows[row].parent); }

    void SetHover(int row, int group, int month) {
        if (row == hoverRow_ && group == hoverGroup_ && month == hoverMonth_) return;
        hoverRow_ = row;
        hoverGroup_ = group;
        hoverMonth_ = month;
        wxString tip;
        if (row >= 0) {
            auto& r = model_.rows[row];
            tip = r.name + ": " + theme::money(r.total, true) + " in " + rangeLabel(model_.fromDate, model_.toDate);
            if (r.budget.cents > 0) {
                tf::Money left = r.budget - r.budgetSpent;
                tip += "\nBudgeted " + theme::money(r.budget, true) + ", " +
                       (left.isNegative() ? "over by " + theme::money(-left, true) : theme::money(left, true) + " left");
            }
            if (r.overLeaves > 0 && r.depth == 0 && !r.kids.empty())
                tip += wxString::Format("\n%d categor%s over budget", r.overLeaves, r.overLeaves == 1 ? "y" : "ies");
            if (!r.unbudgeted.isZero()) tip += "\nNot budgeted: " + theme::money(r.unbudgeted, true);
            if (!model_.all && !r.payroll.isZero())
                tip += "\nExcludes " + theme::money(r.payroll, true) + " deducted from pay";
            if (r.depth == 0 && !r.kids.empty()) tip += "\nClick the arrow to show subcategories";
            if (r.id > 0 && (r.depth == 1 || r.kids.empty())) tip += "\nDouble-click to open its register";
        } else if (group >= 0) {
            auto& r = model_.rows[group];
            tip = r.name + ": " + theme::money(r.total, true) + wxString::Format(" (%.1f%%)", Share(r.total));
        } else if (month >= 0) {
            int key = tf::monthKeyAdd(model_.chartFrom, month);
            tip = theme::u8(tf::monthKeyLabel(key, true)) + ": " + theme::money(model_.monthTotals[month], true);
            if (model_.monthBudgets[month].cents > 0) tip += "\nBudgeted " + theme::money(model_.monthBudgets[month], true);
        }
        if (tip != lastTip_) {
            lastTip_ = tip;
            if (tip.empty()) UnsetToolTip();
            else SetToolTip(tip);
        }
        SetCursor(row >= 0 || group >= 0 || HeaderAt(lastMouse_) >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        Refresh();
    }

    int HeaderAt(wxPoint p) const {
        for (size_t i = 0; i < headerRects_.size(); ++i)
            if (headerRects_[i].first.Contains(p)) return static_cast<int>(i);
        return -1;
    }

    int SliceAt(wxPoint p) const {
        double dx = p.x - donutCx_, dy = p.y - donutCy_;
        double d = std::sqrt(dx * dx + dy * dy);
        if (d < donutRin_ || d > donutRout_) return -1;
        double ang = std::atan2(dy, dx);  // -pi..pi, 0 = east, clockwise positive (y down)
        double rel = ang + kPi / 2;       // start at 12 o'clock
        while (rel < 0) rel += 2 * kPi;
        while (rel >= 2 * kPi) rel -= 2 * kPi;
        for (auto& [a0, a1, row] : slices_)
            if (rel >= a0 && rel < a1) return row;
        return -1;
    }

    int MonthAt(wxPoint p) const {
        for (size_t i = 0; i < monthRects_.size(); ++i)
            if (monthRects_[i].Contains(p)) return static_cast<int>(i);
        return -1;
    }

    void OnMotion(wxMouseEvent& e) {
        lastMouse_ = e.GetPosition();
        int row = RowAt(lastMouse_);
        int slice = row < 0 ? SliceAt(lastMouse_) : -1;
        int month = row < 0 && slice < 0 ? MonthAt(lastMouse_) : -1;
        SetHover(row, slice, month);
    }

    void Select(int row) {
        tf::Id id = row >= 0 ? model_.rows[row].id : tf::kNoId;
        selectedId_ = id == selectedId_ ? tf::kNoId : id;
        Refresh();
    }

    void ToggleExpand(int row) {
        auto& r = model_.rows[row];
        if (r.depth != 0 || r.kids.empty()) return;
        if (expanded_.count(r.id)) expanded_.erase(r.id);
        else expanded_.insert(r.id);
        RebuildVisible();
        Refresh();
        if (onExpandChanged) onExpandChanged();
    }

    void OnLeftDown(wxMouseEvent& e) {
        SetFocus();
        wxPoint p = e.GetPosition();
        int h = HeaderAt(p);
        if (h >= 0) {
            SortKey k = headerRects_[h].second;
            if (k == sortKey_) sortDesc_ = !sortDesc_;
            else {
                sortKey_ = k;
                sortDesc_ = k != SortKey::Name;
            }
            RebuildVisible();
            Refresh();
            return;
        }
        for (auto& [rc, idx] : caretRects_)
            if (rc.Contains(p)) {
                ToggleExpand(idx);
                return;
            }
        int row = RowAt(p);
        if (row >= 0) {
            Select(row);
            return;
        }
        int slice = SliceAt(p);
        if (slice >= 0) {
            Select(slice);
            return;
        }
        if (selectedId_ != tf::kNoId) Select(-1);
    }

    void OnDClick(wxMouseEvent& e) {
        int row = RowAt(e.GetPosition());
        if (row < 0) {
            OnLeftDown(e);
            return;
        }
        auto& r = model_.rows[row];
        if (r.depth == 0 && !r.kids.empty()) {
            ToggleExpand(row);
            return;
        }
        tf::Id acct = r.id > 0 ? r.id : -r.id;  // "(general)" rows open the group's own register
        if (ctx_.navigate && acct != tf::kNoId) {
            NavRequest req;
            req.view = ViewId::Register;
            req.accountId = acct;
            ctx_.navigate(req);
        }
    }

    void OnKey(wxKeyEvent& e) {
        int pos = -1;
        for (size_t i = 0; i < visible_.size(); ++i)
            if (model_.rows[visible_[i]].id == selectedId_) pos = static_cast<int>(i);
        switch (e.GetKeyCode()) {
            case WXK_DOWN:
            case WXK_UP: {
                if (visible_.empty()) return;
                int n = static_cast<int>(visible_.size());
                pos = pos < 0 ? 0 : std::clamp(pos + (e.GetKeyCode() == WXK_DOWN ? 1 : -1), 0, n - 1);
                selectedId_ = model_.rows[visible_[pos]].id;
                if (pos < scroll_) scroll_ = pos;
                if (pos >= scroll_ + bodyRows_) scroll_ = pos - bodyRows_ + 1;
                Refresh();
                return;
            }
            case WXK_RIGHT:
            case WXK_LEFT:
                if (pos >= 0) {
                    int row = visible_[pos];
                    bool open = expanded_.count(model_.rows[row].id) > 0;
                    if ((e.GetKeyCode() == WXK_RIGHT) != open) ToggleExpand(row);
                }
                return;
            case WXK_ESCAPE:
                selectedId_ = tf::kNoId;
                Refresh();
                return;
            default: e.Skip();
        }
    }

    // ---------------------------------------------------------- helpers
    double Share(tf::Money m) const { return model_.total.cents > 0 ? 100.0 * m.cents / model_.total.cents : 0.0; }

    int FocusGroup() const {  // group highlighted by hover or selection, else -1
        if (hoverRow_ >= 0) return GroupOf(hoverRow_);
        if (hoverGroup_ >= 0) return hoverGroup_;
        for (int i = 0; i < static_cast<int>(model_.rows.size()); ++i)
            if (model_.rows[i].id == selectedId_ && selectedId_ != tf::kNoId) return GroupOf(i);
        return -1;
    }
    int FocusRow() const {
        if (hoverRow_ >= 0) return hoverRow_;
        if (hoverGroup_ >= 0) return hoverGroup_;
        for (int i = 0; i < static_cast<int>(model_.rows.size()); ++i)
            if (model_.rows[i].id == selectedId_ && selectedId_ != tf::kNoId) return i;
        return -1;
    }

    static void Text(wxDC& dc, const wxString& s, int x, int y, Font f, const wxColour& col) {
        dc.SetFont(theme::font(f));
        dc.SetTextForeground(col);
        dc.DrawText(s, x, y);
    }
    static void TextR(wxDC& dc, const wxString& s, int right, int y, Font f, const wxColour& col) {
        dc.SetFont(theme::font(f));
        dc.SetTextForeground(col);
        theme::drawTextRight(dc, s, right, y);
    }
    static void TextC(wxDC& dc, const wxString& s, int cx, int y, Font f, const wxColour& col) {
        dc.SetFont(theme::font(f));
        dc.SetTextForeground(col);
        dc.DrawText(s, cx - dc.GetTextExtent(s).x / 2, y);
    }
    static int TextH(wxDC& dc, Font f) {
        dc.SetFont(theme::font(f));
        return dc.GetTextExtent("Ag").y;
    }

    void Card(wxDC& dc, const wxRect& r) { theme::fillRoundRect(dc, r, theme::kRadius + 2, colors().surface, colors().border); }

    // ---------------------------------------------------------- paint
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        rowRects_.clear();
        caretRects_.clear();
        headerRects_.clear();
        slices_.clear();
        monthRects_.clear();

        auto sz = GetClientSize();
        const int pad = theme::kPadLarge, gap = theme::kPad;
        wxRect kpi(pad, 0, sz.x - 2 * pad, 88);
        int top = kpi.GetBottom() + 1 + gap;
        int bottom = sz.y - pad;
        int leftW = std::clamp(sz.x * 30 / 100, 320, 420);
        int cardsH = std::max(200, bottom - top);
        int donutH = std::clamp(cardsH * 46 / 100, 200, 330);
        wxRect donutCard(pad, top, leftW, donutH);
        wxRect monthCard(pad, top + donutH + gap, leftW, cardsH - donutH - gap);
        wxRect tableCard(pad + leftW + gap, top, sz.x - 2 * pad - leftW - gap, cardsH);

        DrawKpis(dc, kpi);
        if (model_.groups.empty()) {
            Card(dc, wxRect(pad, top, sz.x - 2 * pad, cardsH));
            TextC(dc, "No spending in this period", sz.x / 2, top + cardsH / 2 - 10, Font::Body, c.textMuted);
            return;
        }
        DrawDonut(dc, donutCard);
        DrawMonths(dc, monthCard);
        DrawTable(dc, tableCard);
    }

    void DrawKpis(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        Card(dc, r);
        const auto& m = model_;
        int cells = 4, cw = r.width / cells;
        auto cell = [&](int i, const wxString& label, const wxString& value, const wxColour& valueCol, const wxString& sub,
                        const wxColour& subCol, const wxString& subTail = {}) {
            int x = r.x + i * cw + 22;
            if (i > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(r.x + i * cw, r.y + 16, r.x + i * cw, r.GetBottom() - 15);
            }
            Text(dc, label, x, r.y + 13, Font::Small, c.textMuted);
            Text(dc, value, x - 1, r.y + 29, Font::Big, valueCol);
            dc.SetFont(theme::font(Font::Small));
            Text(dc, sub, x, r.y + 63, Font::Small, subCol);
            if (!subTail.empty()) {
                dc.SetFont(theme::font(Font::Small));
                int w = dc.GetTextExtent(sub).x;
                Text(dc, subTail, x + w, r.y + 63, Font::Small, c.textMuted);
            }
        };
        wxString dot = wxString(L"  \x00B7  ");
        wxString sub0 = wxString::Format("%d transactions", m.txnCount);
        if (m.d.refunds.cents > 0) sub0 += dot + "net of " + theme::money(m.d.refunds, true) + " refunds";
        cell(0, m.all ? "Total expenses" : "Spent from accounts", theme::money(m.total, true), c.text, sub0, c.textMuted);

        int hi = -1, lo = -1;
        for (int mi = m.chartMonths - m.rangeMonths; mi < m.chartMonths; ++mi) {
            if (hi < 0 || m.monthTotals[mi] > m.monthTotals[hi]) hi = mi;
            if (lo < 0 || m.monthTotals[mi] < m.monthTotals[lo]) lo = mi;
        }
        wxString avgSub = m.rangeMonths > 1 && hi >= 0
                              ? "High " + monShort(tf::monthKeyAdd(m.chartFrom, hi)) + " " + theme::money(m.monthTotals[hi], true) + dot +
                                    "Low " + monShort(tf::monthKeyAdd(m.chartFrom, lo)) + " " + theme::money(m.monthTotals[lo], true)
                              : wxString("Single month");
        if (m.rangeMonths > 1) {
            cell(1, wxString::Format("Monthly average (%d mo)", m.rangeMonths), theme::money(m.avg, true), c.text, avgSub, c.textMuted);
        } else {
            int days = std::max(1, m.toDate.toDays() - m.fromDate.toDays() + 1);
            cell(1, "Daily average", theme::money(divRound(m.total, days), true), c.text, wxString::Format("over %d days", days), c.textMuted);
        }

        // last month vs the average of the chart months before it
        int priorN = m.chartMonths - 1;
        tf::Money priorSum;
        for (int mi = 0; mi < priorN; ++mi) priorSum += m.monthTotals[mi];
        wxString lastLabel = theme::u8(tf::monthKeyLabel(m.toKey, true));
        if (m.toDate.day() < m.toDate.lastOfMonth().day()) lastLabel += " to date";
        if (priorN > 0 && priorSum.cents > 0) {
            tf::Money pavg = divRound(priorSum, priorN);
            double d = 100.0 * (m.last.cents - pavg.cents) / pavg.cents;
            bool up = d >= 0;
            wxString arrow = up ? wxString(L"\x25B2 ") : wxString(L"\x25BC ");
            cell(2, lastLabel, theme::money(m.last, true), c.text, arrow + wxString::Format("%.1f%%", std::fabs(d)), up ? c.negative : c.positive,
                 " vs " + monShort(m.chartFrom) + wxString(L"\x2013") + monShort(tf::monthKeyAdd(m.toKey, -1)) + " avg " +
                     theme::money(pavg, true));
        } else {
            cell(2, lastLabel, theme::money(m.last, true), c.text, "No earlier months to compare", c.textMuted);
        }

        if (m.budget.cents > 0) {
            double used = 100.0 * m.budgetSpent.cents / m.budget.cents;
            tf::Money left = m.budget - m.budgetSpent;
            wxString sub = left.isNegative() ? theme::money(-left, true) + " over " + theme::money(m.budget, true) + " budgeted"
                                             : theme::money(left, true) + " left of " + theme::money(m.budget, true);
            cell(3, "Budget used", wxString::Format("%.1f%%", used), used > 100 ? c.negative : c.text, sub, c.textMuted);
            int cx = r.x + 3 * cw + 22, right = r.GetRight() - 22;
            wxString tail = m.overBudget > 0 ? wxString::Format("%d of %d categories over", m.overBudget, m.budgetedCats)
                                             : wxString::Format("All %d categories within", m.budgetedCats);
            TextR(dc, tail, right, r.y + 13, Font::Small, m.overBudget > 0 ? c.negative : c.positive);
            // meter beside the value
            dc.SetFont(theme::font(Font::Big));
            int vx = cx + dc.GetTextExtent(wxString::Format("%.1f%%", used)).x + 14;
            int my = r.y + 42, mw = right - vx;
            if (mw > 40) {
                theme::fillRoundRect(dc, wxRect(vx, my, mw, 6), 3, c.border);
                int fw = static_cast<int>(mw * std::min(1.0, used / 100.0));
                if (fw > 0) theme::fillRoundRect(dc, wxRect(vx, my, std::max(6, fw), 6), 3, used > 100 ? c.negative : c.accent);
            }
        } else {
            cell(3, "Budget used", wxString(L"\x2014"), c.textFaint, "No budgets in this period", c.textMuted);
        }
    }

    void DrawDonut(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        Card(dc, r);
        Text(dc, "Where it went", r.x + 20, r.y + 16, Font::BodyBold, c.text);
        wxString sub = model_.otherGroups > 0 ? wxString::Format("Top %d groups + %d more", kSlots, model_.otherGroups) : wxString("By category group");
        TextR(dc, sub, r.GetRight() - 20, r.y + 18, Font::Small, c.textMuted);

        double avail = std::min(r.width - 40.0, r.height - 60.0);
        double Rout = avail / 2.0;               // outer edge of subcategory ring
        double R = Rout - 11;                    // outer edge of group ring
        double Rin = R - std::max(22.0, R * 0.30);
        double cx = r.x + r.width / 2.0, cy = r.y + 46 + (r.height - 46) / 2.0;
        donutCx_ = cx;
        donutCy_ = cy;
        donutRin_ = Rin;
        donutRout_ = Rout;

        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        int focus = FocusGroup();
        auto arc = [&](double r0, double r1, double a0, double a1, const wxColour& col) {
            auto path = gc->CreatePath();
            path.AddArc(cx, cy, r1, a0 - kPi / 2, a1 - kPi / 2, true);
            path.AddArc(cx, cy, r0, a1 - kPi / 2, a0 - kPi / 2, false);
            path.CloseSubpath();
            gc->SetBrush(wxBrush(col));
            gc->SetPen(wxPen(c.surface, 1.5));
            gc->DrawPath(path);
        };
        double total = static_cast<double>(model_.total.cents);
        double a = 0;
        // "other" groups are drawn as one slice but still hit-test individually
        const auto& order = model_.donut;
        for (size_t oi = 0; oi < order.size(); ++oi) {
            int g = order[oi];
            auto& row = model_.rows[g];
            double sweep = 2 * kPi * row.total.cents / total;
            wxColour col = slotColour(row.slot);
            bool dim = focus >= 0 && focus != g;
            if (dim) col = theme::blend(col, c.surface, 0.72);
            bool other = row.slot == kOtherSlot;
            // others: alternate two greys so they stay distinguishable
            if (other && !dim) col = (oi % 2) ? theme::blend(col, c.surface, 0.3) : col;
            arc(Rin, R, a, a + sweep, col);
            slices_.push_back({a, a + sweep, g});
            // subcategory ring
            if (row.slot != kOtherSlot) {
                std::vector<int> kids;
                for (int k : row.kids)
                    if (model_.rows[k].total.cents > 0) kids.push_back(k);
                std::sort(kids.begin(), kids.end(), [&](int x, int y) { return model_.rows[x].total > model_.rows[y].total; });
                double sa = a;
                int n = 0;
                for (int k : kids) {
                    double sw = 2 * kPi * model_.rows[k].total.cents / total;
                    double t = 0.15 + 0.5 * (n % 4) / 3.0;
                    wxColour kc = theme::blend(slotColour(row.slot), c.surface, dim ? 0.8 : t);
                    arc(R + 3, Rout, sa, sa + sw, kc);
                    sa += sw;
                    ++n;
                }
                if (kids.empty()) arc(R + 3, Rout, a, a + sweep, theme::blend(slotColour(row.slot), c.surface, dim ? 0.8 : 0.15));
            }
            a += sweep;
        }
        gc.reset();

        // centre label
        int fr = FocusRow();
        int th = TextH(dc, Font::Small);
        if (fr >= 0) {
            auto& row = model_.rows[fr];
            wxString name = wxControl::Ellipsize(row.name, dc, wxELLIPSIZE_END, static_cast<int>(Rin * 1.6));
            TextC(dc, name, static_cast<int>(cx), static_cast<int>(cy) - th - 16, Font::Small, c.textMuted);
            TextC(dc, theme::money(row.total, true), static_cast<int>(cx), static_cast<int>(cy) - 14, Font::Title, c.text);
            TextC(dc, wxString::Format(model_.all ? "%.1f%% of expenses" : "%.1f%% of spending", Share(row.total)), static_cast<int>(cx), static_cast<int>(cy) + 16, Font::Small,
                  c.textMuted);
        } else {
            TextC(dc, model_.all ? "Total expenses" : "Spent from accounts", static_cast<int>(cx), static_cast<int>(cy) - th - 16, Font::Small, c.textMuted);
            TextC(dc, theme::money(model_.total, true), static_cast<int>(cx), static_cast<int>(cy) - 14, Font::Title, c.text);
            TextC(dc, rangeLabel(model_.fromDate, model_.toDate),
                  static_cast<int>(cx), static_cast<int>(cy) + 16, Font::Small, c.textMuted);
        }
    }

    void DrawMonths(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        const auto& m = model_;
        Card(dc, r);
        Text(dc, "By month", r.x + 20, r.y + 16, Font::BodyBold, c.text);
        tf::Money avg = m.avg;
        bool hasBudget = false;
        for (auto& b : m.monthBudgets) hasBudget |= b.cents > 0;

        double maxV = 0;
        for (auto& t : m.monthTotals) maxV = std::max(maxV, t.toDouble());
        for (auto& b : m.monthBudgets) maxV = std::max(maxV, b.toDouble());
        if (maxV <= 0) return;
        double step = std::pow(10, std::floor(std::log10(maxV / 3)));
        for (double s : {1.0, 2.0, 2.5, 5.0, 10.0})
            if (maxV / (step * s) <= 4) {
                step *= s;
                break;
            }
        double hiV = std::ceil(maxV / step) * step;
        int axisW = 44;
        wxRect plot(r.x + 16 + axisW, r.y + 76, r.width - 32 - axisW, r.height - 76 - 34);
        auto Y = [&](double v) { return plot.GetBottom() - v / hiV * plot.height; };

        // legend row: focus group or colour key
        int fg = FocusGroup();
        {
            int lx = r.x + 20, ly = r.y + 38;
            dc.SetFont(theme::font(Font::Small));
            if (fg >= 0) {
                auto& g = m.rows[fg];
                theme::fillRoundRect(dc, wxRect(lx, ly + 4, 8, 8), 2, slotColour(g.slot));
                Text(dc, g.name + "  " + theme::money(g.avg, true) + "/mo avg", lx + 13, ly, Font::Small, c.text);
            } else {
                dc.SetPen(wxPen(c.text, 1, wxPENSTYLE_SHORT_DASH));
                dc.DrawLine(lx, ly + 8, lx + 16, ly + 8);
                wxString a = "Average " + theme::money(avg, true);
                Text(dc, a, lx + 22, ly, Font::Small, c.textMuted);
                if (hasBudget) {
                    int bx = lx + 22 + dc.GetTextExtent(a).x + 18;
                    theme::fillRoundRect(dc, wxRect(bx, ly + 6, 16, 3), 1, c.text);
                    Text(dc, "Budgeted", bx + 22, ly, Font::Small, c.textMuted);
                }
            }
        }
        TextR(dc, wxString::Format("%s %d", monShort(m.chartFrom), m.chartFrom / 100) + wxString(L" \x2013 ") +
                  wxString::Format("%s %d", monShort(m.toKey), m.toKey / 100),
              r.GetRight() - 20, r.y + 18, Font::Small, c.textMuted);

        // gridlines + labels
        dc.SetFont(theme::font(Font::Small));
        for (double v = 0; v <= hiV + step / 2; v += step) {
            int y = static_cast<int>(Y(v));
            dc.SetPen(wxPen(v == 0 ? c.borderStrong : theme::blend(c.border, c.surface, 0.4)));
            dc.DrawLine(plot.x, y, plot.GetRight(), y);
            TextR(dc, compact(v), plot.x - 8, y - 8, Font::Small, c.textFaint);
        }

        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        int n = m.chartMonths;
        double slot = static_cast<double>(plot.width) / n;
        double bw = std::min(30.0, slot * 0.58);
        for (int mi = 0; mi < n; ++mi) {
            double x = plot.x + slot * mi + (slot - bw) / 2;
            bool inR = m.inRange(mi);
            double base = 0;
            monthRects_.push_back(wxRect(static_cast<int>(plot.x + slot * mi), plot.y, static_cast<int>(slot), plot.height + 24));
            // focus group first (sits on the baseline), then slots in order
            std::vector<std::pair<double, wxColour>> segs;
            if (fg >= 0) {
                double v = m.rows[fg].months[mi].toDouble();
                double rest = m.monthTotals[mi].toDouble() - v;
                segs.push_back({v, slotColour(m.rows[fg].slot)});
                segs.push_back({rest, theme::blend(c.border, c.surface, 0.1)});
            } else {
                for (int s = 0; s <= kSlots; ++s) segs.push_back({m.monthSlots[mi][s].toDouble(), slotColour(s)});
            }
            for (auto& [v, col] : segs) {
                if (v <= 0) continue;
                double y0 = Y(base + v), y1 = Y(base);
                wxColour cc = inR ? col : theme::blend(col, c.surface, 0.65);
                if (hoverMonth_ >= 0 && hoverMonth_ != mi) cc = theme::blend(cc, c.surface, 0.45);
                gc->SetBrush(wxBrush(cc));
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->DrawRectangle(x, y0, bw, std::max(0.0, y1 - y0 - 1.0));
                base += v;
            }
        }
        // budget marker per month: a short bar wider than the column
        if (fg < 0 && hasBudget) {
            gc->SetPen(*wxTRANSPARENT_PEN);
            for (int mi = 0; mi < n; ++mi) {
                if (m.monthBudgets[mi].cents <= 0) continue;
                double x = plot.x + slot * mi + (slot - bw) / 2 - 4;
                double by = Y(m.monthBudgets[mi].toDouble());
                wxColour bc = m.inRange(mi) ? c.text : theme::blend(c.text, c.surface, 0.6);
                if (hoverMonth_ >= 0 && hoverMonth_ != mi) bc = theme::blend(bc, c.surface, 0.5);
                gc->SetBrush(wxBrush(bc));
                gc->DrawRectangle(x, by - 1.5, bw + 8, 3);
            }
        }
        // average line across the in-range span
        if (m.rangeMonths > 1) {
            double ay = Y(avg.toDouble());
            double ax0 = plot.x + slot * (n - m.rangeMonths), ax1 = plot.GetRight();
            gc->SetPen(wxPen(c.text, 1, wxPENSTYLE_SHORT_DASH));
            gc->StrokeLine(ax0, ay, ax1, ay);
        }
        gc.reset();

        // value labels + month labels
        for (int mi = 0; mi < n; ++mi) {
            int key = tf::monthKeyAdd(m.chartFrom, mi);
            int cx = static_cast<int>(plot.x + slot * (mi + 0.5));
            bool inR = m.inRange(mi);
            bool last = mi == n - 1;
            double v = fg >= 0 ? m.rows[fg].months[mi].toDouble() : m.monthTotals[mi].toDouble();
            double top = fg >= 0 ? m.monthTotals[mi].toDouble() : v;
            if (fg < 0) top = std::max(top, m.monthBudgets[mi].toDouble());
            wxColour lc = inR ? c.textMuted : c.textFaint;
            if (hoverMonth_ == mi) lc = c.text;
            // value labels only where they carry information: last month, hovered month, focus group
            if (last || hoverMonth_ == mi || fg >= 0)
                TextC(dc, compact(v), cx, static_cast<int>(Y(top)) - 17, last ? Font::SmallBold : Font::Small, last ? c.text : lc);
            TextC(dc, monShort(key), cx, plot.GetBottom() + 7, last ? Font::SmallBold : Font::Small, inR ? (last ? c.text : c.textMuted) : c.textFaint);
        }
    }

    // "Spent from accounts 43,754.43 + Deducted from pay 25,610.70 (...) = Total expenses 69,365.13"
    std::vector<std::pair<wxString, bool>> TieOut() const {  // (text, emphasised)
        const auto& d = model_.d;
        std::vector<std::pair<wxString, bool>> parts;
        wxString items;
        for (size_t i = 0; i < d.payrollItems.size(); ++i)
            items += (i ? ", " : "") + theme::u8(d.payrollItems[i].name) + " " + moneyNoSym(d.payrollItems[i].amount);
        if (d.payroll.isZero()) {
            parts.push_back({"Every expense in this period was paid from your accounts; nothing was withheld from pay.", false});
            return parts;
        }
        tf::Money spent = d.allExpenses - d.payroll;
        if (!model_.all) {
            parts.push_back({"Spent from accounts ", false});
            parts.push_back({moneyNoSym(spent), true});
            parts.push_back({" + withheld from pay ", false});
            parts.push_back({moneyNoSym(d.payroll), true});
            parts.push_back({" (" + items + ") = total expenses ", false});
            parts.push_back({moneyNoSym(d.allExpenses), true});
        } else {
            parts.push_back({"Includes ", false});
            parts.push_back({moneyNoSym(d.payroll), true});
            parts.push_back({" withheld from pay (" + items + "), not budgeted. Spent from accounts ", false});
            parts.push_back({moneyNoSym(spent), true});
        }
        return parts;
    }

    // Name-cell chips: "1 over" when a group hides an overspent subcategory; "withheld" when the
    // row's spending includes payroll deductions (All expenses scope).
    std::vector<std::pair<wxString, bool>> Chips(const Row& r) const {  // (label, alert)
        std::vector<std::pair<wxString, bool>> out;
        if (r.overLeaves > 0 && !r.kids.empty()) out.push_back({wxString::Format("%d over", r.overLeaves), true});
        if (model_.all && !r.payroll.isZero()) out.push_back({"withheld", false});
        return out;
    }
    int ChipsWidth(wxDC& dc, const Row& r) const {
        auto chips = Chips(r);
        if (chips.empty()) return 0;
        wxFont keep = dc.GetFont();
        dc.SetFont(theme::font(Font::Small));
        int w = 0;
        for (auto& [t, alert] : chips) w += 8 + dc.GetTextExtent(t).x + 12;
        dc.SetFont(keep);
        return w;
    }
    void DrawChips(wxDC& dc, const Row& r, int x, int y, int rowH, bool dim) {
        auto& c = colors();
        dc.SetFont(theme::font(Font::Small));
        for (auto& [t, alert] : Chips(r)) {
            auto ts = dc.GetTextExtent(t);
            wxRect pill(x + 8, y + rowH / 2 - 8, ts.x + 12, 16);
            wxColour base = alert ? c.negative : c.textMuted;
            theme::fillRoundRect(dc, pill, 8, theme::blend(base, c.surface, dim ? 0.92 : 0.87));
            dc.SetTextForeground(dim ? theme::blend(base, c.surface, 0.4) : base);
            dc.DrawText(t, pill.x + (pill.width - ts.x) / 2, pill.y + (pill.height - ts.y) / 2);
            x = pill.GetRight() + 1;
        }
    }

    void DrawTable(wxDC& dc, const wxRect& card) {
        auto& c = colors();
        const auto& m = model_;
        Card(dc, card);

        const int x0 = card.x + 20, x1 = card.GetRight() - 20;
        // column right edges, from the right
        const int wUsed = 96, wLeft = 80, wBudget = 88, wSpent = 92, wAvg = 80, wLast = 76, wTrend = 70;
        int rUsed = x1, rLeft = rUsed - wUsed, rBudget = rLeft - wLeft, rSpent = rBudget - wBudget, rAvg = rSpent - wSpent,
            rLast = rAvg - wAvg, rTrend = rLast - wLast;
        int trendL = rTrend - wTrend + 12;
        int nameR = trendL - 12;

        const int headerH = 40, footH = 40, noteH = 30;
        int y = card.y;
        int hy = y + 14;
        auto header = [&](const wxString& label, int right, SortKey key, bool leftAlign = false, int left = 0) {
            bool active = sortKey_ == key;
            dc.SetFont(theme::font(active ? Font::SmallBold : Font::Small));
            int w = dc.GetTextExtent(label).x;
            int arrowW = active ? 12 : 0;
            int tx = leftAlign ? left : right - w - arrowW;
            Text(dc, label, tx, hy, active ? Font::SmallBold : Font::Small, active ? c.text : c.textMuted);
            if (active) Text(dc, sortDesc_ ? wxString(L"\x2193") : wxString(L"\x2191"), tx + w + 3, hy, Font::Small, c.text);
            headerRects_.push_back({wxRect(tx - 4, y + 6, w + arrowW + 8, headerH - 10), key});
        };
        header("Category", 0, SortKey::Name, true, x0);
        Text(dc, wxString::Format("%d-month trend", m.chartMonths), trendL, hy, Font::Small, c.textMuted);
        header(monShort(m.toKey), rLast, SortKey::Last);
        header("Avg / mo", rAvg, SortKey::Avg);
        header("Spent", rSpent, SortKey::Spent);
        header("Budgeted", rBudget, SortKey::Budget);
        header("Left", rLeft, SortKey::Left);
        header("Used", rUsed, SortKey::Used);
        y += headerH;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x + 1, y - 1, card.GetRight(), y - 1);

        int bodyTop = y, bodyBottom = card.GetBottom() - footH - noteH;
        // Row height adapts (24..30 px) so every visible row fits without scrolling when possible:
        // a total row that sums rows the reader cannot see is not a total they can check.
        int rowH = std::clamp((bodyBottom - bodyTop) / std::max<int>(1, static_cast<int>(visible_.size())), 24, 30);
        bodyRows_ = std::max(1, (bodyBottom - bodyTop) / rowH);
        ClampScroll();
        int fg = FocusGroup();
        tf::Id sel = selectedId_;
        int textOff = (rowH - TextH(dc, Font::Body)) / 2;

        std::unique_ptr<wxGraphicsContext> gc;
        int shown = 0;
        for (int vi = scroll_; vi < static_cast<int>(visible_.size()) && shown < bodyRows_; ++vi, ++shown) {
            int idx = visible_[vi];
            const Row& r = m.rows[idx];
            wxRect rr(card.x + 1, y, card.width - 2, rowH);
            rowRects_.push_back({rr, idx});
            bool isSel = sel != tf::kNoId && r.id == sel;
            bool hov = idx == hoverRow_;
            if (isSel) dc.SetBrush(wxBrush(c.rowSelected));
            else if (hov) dc.SetBrush(wxBrush(c.rowHover));
            if (isSel || hov) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.DrawRectangle(rr);
            }
            if (r.depth == 0 && shown > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.35)));
                dc.DrawLine(x0, y, x1, y);
            }
            bool dimRow = fg >= 0 && GroupOf(idx) != fg && !isSel && !hov;
            wxColour txt = dimRow ? c.textMuted : c.text;
            wxColour num = r.depth == 0 ? txt : (dimRow ? c.textFaint : c.textMuted);
            int ty = y + textOff;

            // name cell
            int nx = x0;
            if (r.depth == 0) {
                if (!r.kids.empty()) {
                    bool open = expanded_.count(r.id) > 0;
                    wxString glyph(open ? wchar_t(0xE70D) : wchar_t(0xE76C));
                    wxFont caretFont = theme::font(Font::Icon);
                    caretFont.SetPointSize(7);
                    dc.SetFont(caretFont);
                    dc.SetTextForeground(c.textMuted);
                    auto gs = dc.GetTextExtent(glyph);
                    dc.DrawText(glyph, nx + (12 - gs.x) / 2, y + (rowH - gs.y) / 2);
                    caretRects_.push_back({wxRect(nx - 6, y, 24, rowH), idx});
                }
                nx += 18;
                theme::fillRoundRect(dc, wxRect(nx, y + rowH / 2 - 5, 10, 10), 3,
                                     dimRow ? theme::blend(slotColour(r.slot), c.surface, 0.6) : slotColour(r.slot));
                nx += 18;
                dc.SetFont(theme::font(isSel ? Font::BodyBold : Font::Body));
                dc.SetTextForeground(txt);
                int nameW = dc.GetTextExtent(r.name).x;
                int chipsW = ChipsWidth(dc, r);
                if (nx + nameW + chipsW > nameR) chipsW = 0;  // no room: the tooltip still explains
                theme::drawTextEllipsized(dc, r.name, nx, ty, nameR - nx - chipsW);
                if (chipsW) DrawChips(dc, r, nx + nameW, y, rowH, dimRow);
            } else {
                nx += 36;
                dc.SetPen(wxPen(theme::blend(slotColour(r.slot), c.surface, 0.55), 2));
                dc.DrawLine(nx - 12, y + 6, nx - 12, y + rowH - 6);
                dc.SetFont(theme::font(isSel ? Font::BodyBold : Font::Body));
                dc.SetTextForeground(dimRow ? c.textFaint : c.textMuted);
                int nameW = dc.GetTextExtent(r.name).x;
                int chipsW = ChipsWidth(dc, r);
                if (nx + nameW + chipsW > nameR) chipsW = 0;  // no room: the tooltip still explains
                theme::drawTextEllipsized(dc, r.name, nx, ty, nameR - nx - chipsW);
                if (chipsW) DrawChips(dc, r, nx + nameW, y, rowH, dimRow);
            }

            // trend: mini columns, last month emphasised
            {
                double mx = 0;
                for (auto& v : r.months) mx = std::max(mx, v.toDouble());
                int n = static_cast<int>(r.months.size());
                double tw = rTrend - trendL - 12;
                double bwid = std::max(2.0, tw / n - 2);
                int base = y + rowH - 7, hgt = rowH - 12;
                if (!gc) {
                    gc.reset(wxGraphicsContext::CreateFromUnknownDC(dc));
                    if (gc) gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
                }
                if (gc && mx > 0) {
                    gc->SetPen(*wxTRANSPARENT_PEN);
                    wxColour col = slotColour(r.slot);
                    for (int mi = 0; mi < n; ++mi) {
                        double v = r.months[mi].toDouble();
                        double h = v <= 0 ? 1 : std::max(1.5, hgt * v / mx);
                        double t = mi == n - 1 ? 0.0 : (m.inRange(mi) ? 0.55 : 0.78);
                        if (dimRow) t = std::min(0.85, t + 0.35);
                        gc->SetBrush(wxBrush(v <= 0 ? c.border : theme::blend(col, c.surface, t)));
                        gc->DrawRectangle(trendL + mi * (bwid + 2), base - h, bwid, h);
                    }
                }
            }

            auto amount = [&](tf::Money v, int right, const wxColour& col, Font f) {
                if (v.isZero()) TextR(dc, wxString(L"\x2014"), right, ty, Font::Body, c.textFaint);
                else TextR(dc, moneyNoSym(v), right, ty, f, col);
            };
            amount(r.last, rLast, num, Font::Numeric);
            amount(r.avg, rAvg, num, Font::Numeric);
            amount(r.total, rSpent, txt, r.depth == 0 ? Font::NumericBold : Font::Numeric);
            if (r.budget.cents > 0) {
                TextR(dc, moneyNoSym(r.budget), rBudget, ty, Font::Numeric, num);
                tf::Money left = r.budget - r.budgetSpent;
                bool over = left.isNegative();
                TextR(dc, moneyNoSym(left), rLeft, ty, over ? Font::NumericBold : Font::Numeric, over ? c.negative : num);
                double used = 100.0 * r.budgetSpent.cents / r.budget.cents;
                wxString pct = wxString::Format(used > 99.5 && used < 100.5 && used != 100.0 ? "%.1f%%" : "%.0f%%", used);
                int pw = 46;
                TextR(dc, pct, rUsed, ty + 1, over ? Font::SmallBold : Font::Small, over ? c.negative : num);
                int mw = wUsed - pw - 18, mx = rUsed - pw - mw - 2, my = y + rowH / 2 - 2;
                theme::fillRoundRect(dc, wxRect(mx, my, mw, 5), 2, theme::blend(c.border, c.surface, 0.1));
                int fw = static_cast<int>(mw * std::min(1.0, used / 100.0));
                wxColour fc = over ? c.negative : theme::blend(c.textMuted, c.surface, 0.35);
                if (dimRow) fc = theme::blend(fc, c.surface, 0.5);
                if (fw > 0) theme::fillRoundRect(dc, wxRect(mx, my, std::max(4, fw), 5), 2, fc);
            } else {
                TextR(dc, wxString(L"\x2014"), rBudget, ty, Font::Body, c.textFaint);
                TextR(dc, "not budgeted", rUsed, ty + 1, Font::Small, c.textFaint);
            }
            y += rowH;
            if (gc) gc->Flush();
        }
        gc.reset();

        // scroll indicator
        int total = static_cast<int>(visible_.size());
        if (total > bodyRows_) {
            int trackH = bodyRows_ * rowH;
            int th = std::max(24, trackH * bodyRows_ / total);
            int sy = bodyTop + (trackH - th) * scroll_ / std::max(1, total - bodyRows_);
            theme::fillRoundRect(dc, wxRect(card.GetRight() - 7, sy, 4, th), 2, c.borderStrong);
        }

        // footer totals
        int fy = card.GetBottom() - footH - noteH + 1;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x + 1, fy, card.GetRight(), fy);
        int fty = fy + (footH - TextH(dc, Font::BodyBold)) / 2;
        Text(dc, "Total", x0 + 36, fty, Font::BodyBold, c.text);
        TextR(dc, moneyNoSym(m.last), rLast, fty, Font::NumericBold, c.text);
        TextR(dc, moneyNoSym(m.avg), rAvg, fty, Font::NumericBold, c.text);
        TextR(dc, moneyNoSym(m.total), rSpent, fty, Font::NumericBold, c.text);
        if (m.budget.cents > 0) {
            TextR(dc, moneyNoSym(m.budget), rBudget, fty, Font::NumericBold, c.text);
            tf::Money left = m.budget - m.budgetSpent;
            TextR(dc, moneyNoSym(left), rLeft, fty, Font::NumericBold, left.isNegative() ? c.negative : c.text);
            double used = 100.0 * m.budgetSpent.cents / m.budget.cents;
            TextR(dc, wxString::Format("%.1f%%", used), rUsed, fty, Font::BodyBold, used > 100 ? c.negative : c.text);
        }

        // tie-out to the income statement
        int ny = card.GetBottom() - noteH + 1;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x + 1, ny, card.GetRight(), ny);
        int nty = ny + (noteH - TextH(dc, Font::Small)) / 2 - 1;
        int nx = x0;
        for (auto& [t, bold] : TieOut()) {
            Font f = bold ? Font::SmallBold : Font::Small;
            dc.SetFont(theme::font(f));
            int w = dc.GetTextExtent(t).x;
            if (nx + w > x1) {
                dc.SetFont(theme::font(f));
                dc.SetTextForeground(bold ? c.text : c.textMuted);
                theme::drawTextEllipsized(dc, t, nx, nty, x1 - nx);
                break;
            }
            Text(dc, t, nx, nty, f, bold ? c.text : c.textMuted);
            nx += w;
        }
    }

    AppContext& ctx_;
    Model model_;
    std::vector<int> visible_;
    std::set<tf::Id> expanded_;
    bool initialized_ = false;
    tf::Id selectedId_ = tf::kNoId;
    SortKey sortKey_ = SortKey::Spent;
    bool sortDesc_ = true;
    int scroll_ = 0, bodyRows_ = 1;
    int hoverRow_ = -1, hoverGroup_ = -1, hoverMonth_ = -1;
    wxPoint lastMouse_;
    wxString lastTip_;
    // hit-test geometry from the last paint
    std::vector<std::pair<wxRect, int>> rowRects_, caretRects_;
    std::vector<std::pair<wxRect, SortKey>> headerRects_;
    struct Slice {
        double a0, a1;
        int row;
    };
    std::vector<Slice> slices_;
    std::vector<wxRect> monthRects_;
    double donutCx_ = 0, donutCy_ = 0, donutRin_ = 0, donutRout_ = 0;

    friend class SpendingReport;
};

// ================================================================== panel

SpendingReport::SpendingReport(wxWindow* parent, AppContext& ctx) : wxPanel(parent, wxID_ANY), ctx_(ctx) {
    SetBackgroundColour(colors().appBg);
    auto* s = new wxBoxSizer(wxVERTICAL);
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    periodSeg_ = new SegmentedControl(this, {"This month", "3 months", "Year to date", "12 months"});
    periodSeg_->SetSelection(static_cast<int>(period_));
    periodSeg_->onChange = [this](int i) { SetPeriod(static_cast<Period>(i)); };
    bar->Add(periodSeg_, 0, wxALIGN_CENTER_VERTICAL);
    scopeSeg_ = new SegmentedControl(this, {"Spent from accounts", "All expenses"});
    scopeSeg_->SetSelection(0);
    scopeSeg_->SetToolTip("Spent from accounts leaves out payroll deductions (taxes and benefits withheld from pay).\n"
                          "All expenses includes them, as on an income statement.");
    scopeSeg_->onChange = [this](int i) {
        allExpenses_ = i == 1;
        Load();
    };
    bar->Add(scopeSeg_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, theme::kGap * 2);
    // Which named budget "budget vs actual" compares with (shown when the book has more than one).
    budgetPick_ = new PickerBox(this, "Budget to compare with");
    budgetPick_->SetMinSize(wxSize(210, 34));
    budgetPick_->SetToolTip("The budget the Budget column and markers come from");
    budgetPick_->onChange = [this](int i) {
        if (i >= 0 && i < static_cast<int>(budgetIds_.size())) budgetId_ = budgetIds_[i];
        Load();
    };
    bar->Add(budgetPick_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, theme::kGap * 2);
    bar->AddStretchSpacer(1);
    expandBtn_ = new FlatButton(this, "Collapse all", ButtonStyle::Ghost);
    expandBtn_->onClick = [this] {
        canvas_->ExpandAll(!canvas_->AllExpanded());
        UpdateExpandLabel();
    };
    bar->Add(expandBtn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, theme::kGap);
    exportBtn_ = new FlatButton(this, "Export CSV", ButtonStyle::Secondary);
    exportBtn_->onClick = [this] { ExportCsv(); };
    bar->Add(exportBtn_, 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(theme::kPad);
    s->Add(bar, 0, wxEXPAND | wxLEFT | wxRIGHT, theme::kPadLarge);
    s->AddSpacer(theme::kGap + 2);
    canvas_ = new SpendingCanvas(this, ctx_);
    canvas_->onExpandChanged = [this] { UpdateExpandLabel(); };
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
}

void SpendingReport::UpdateExpandLabel() {
    expandBtn_->SetLabelText(canvas_->AllExpanded() ? "Collapse all" : "Expand all");
    Layout();
}

void SpendingReport::Load() {
    // budget picker: the active budget unless another was picked (and still exists)
    auto all = tf::listBudgets(*ctx_.ledger);
    budgetIds_.clear();
    std::vector<wxString> names;
    int sel = -1;
    tf::Id want = budgetId_ != tf::kNoId ? budgetId_ : ctx_.ledger->activeBudget();
    for (auto& b : all) {
        if (b.id == want) sel = static_cast<int>(budgetIds_.size());
        budgetIds_.push_back(b.id);
        names.push_back("Budget: " + theme::u8(b.name));
    }
    if (sel < 0) {
        budgetId_ = tf::kNoId;
        want = ctx_.ledger->activeBudget();
        for (size_t i = 0; i < budgetIds_.size(); ++i)
            if (budgetIds_[i] == want) sel = static_cast<int>(i);
    }
    budgetPick_->SetItems(names, sel);
    bool show = all.size() > 1;
    if (budgetPick_->IsShown() != show) {
        budgetPick_->Show(show);
        Layout();
    }
    canvas_->Load(period_, allExpenses_ ? tf::SpendScope::AllExpenses : tf::SpendScope::OutOfPocket, want);
    UpdateExpandLabel();
    if (onChanged) onChanged();
}

void SpendingReport::SetPeriod(Period p) {
    period_ = p;
    periodSeg_->SetSelection(static_cast<int>(p));
    Load();
}

void SpendingReport::SetAllExpenses(bool all) {
    allExpenses_ = all;
    scopeSeg_->SetSelection(all ? 1 : 0);
    Load();
}

wxString SpendingReport::PeriodLabel() const {
    const auto& m = canvas_->model();
    return (m.all ? "All expenses " : "Spending ") + rangeLabel(m.fromDate, m.toDate);
}

void SpendingReport::ExportCsv() {
    const auto& m = canvas_->model();
    wxString def = wxString::Format("spending_%d-%02d_%d-%02d.csv", m.fromKey / 100, m.fromKey % 100, m.toKey / 100, m.toKey % 100);
    wxFileDialog dlg(this, "Export spending report", "", def, "CSV files (*.csv)|*.csv", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    auto q = [](const wxString& s) {
        wxString t = s;
        // Neutralize spreadsheet formula injection: category names can come from imported files.
        if (!t.empty() && wxString("=+-@\t\r").find(t[0]) != wxString::npos) t = "'" + t;
        t.Replace("\"", "\"\"");
        return "\"" + t + "\"";
    };
    wxString out = "Group,Category";
    int firstMi = m.chartMonths - m.rangeMonths;
    for (int mi = firstMi; mi < m.chartMonths; ++mi) out += "," + theme::u8(tf::monthKeyLabel(tf::monthKeyAdd(m.chartFrom, mi)));
    out += ",Total,Average per month,Share %,Budgeted,Left,Deducted from pay\n";
    auto money = [](tf::Money v) { return theme::u8(v.toPlain()); };
    auto line = [&](const Row& r, const wxString& group) {
        out += q(group) + "," + q(r.depth == 0 ? wxString() : r.name);
        for (int mi = firstMi; mi < m.chartMonths; ++mi) out += "," + money(r.months[mi]);
        double share = m.total.cents > 0 ? 100.0 * r.total.cents / m.total.cents : 0.0;
        out += "," + money(r.total) + "," + money(r.avg) + wxString::Format(",%.2f,", share);
        out += r.budget.cents > 0 ? money(r.budget) + "," + money(r.budget - r.budgetSpent) : wxString(",");
        out += "," + (r.payroll.isZero() ? wxString() : money(r.payroll)) + "\n";
    };
    for (int g : m.groups) {
        line(m.rows[g], m.rows[g].name);
        for (int k : m.rows[g].kids)
            if (!m.rows[k].total.isZero() || m.rows[k].budget.cents > 0) line(m.rows[k], m.rows[g].name);
    }
    out += q("Total") + ",";
    for (int mi = firstMi; mi < m.chartMonths; ++mi) out += "," + money(m.monthTotals[mi]);
    out += "," + money(m.total) + "," + money(m.avg) + ",100.00," + money(m.budget) + "," + money(m.budget - m.budgetSpent) + "," +
           money(m.d.payroll) + "\n";
    out += "\n" + q(m.all ? "Scope: all expenses, including payroll deductions" : "Scope: spent from accounts; payroll deductions excluded") + "\n";
    out += q("Spent from accounts") + "," + money(m.d.allExpenses - m.d.payroll) + "\n";
    out += q("Deducted from pay") + "," + money(m.d.payroll) + "\n";
    out += q("Total expenses") + "," + money(m.d.allExpenses) + "\n";
    out += q("Refunds netted") + "," + money(m.d.refunds) + "\n";
    wxFFile f(dlg.GetPath(), "wb");
    if (!f.IsOpened() || !f.Write(out, wxConvUTF8)) {
        if (ctx_.setStatus) ctx_.setStatus("Could not write " + dlg.GetPath());
        return;
    }
    if (ctx_.setStatus) ctx_.setStatus("Exported spending report to " + dlg.GetPath());
}
