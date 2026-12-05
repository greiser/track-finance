#include "views/CategoriesView.h"

#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/time.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

#include "CategoryDialogs.h"
#include "CategoryOps.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr wchar_t kChevronDown = 0xE70D, kChevronRight = 0xE76C, kSearchGlyph = 0xE721, kCheckGlyph = 0xE73E;

const wxFont& iconFont(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) {
        wxFont base = theme::font(Font::Icon);
        it = cache.emplace(pt, wxFont(wxFontInfo(pt).FaceName(base.GetFaceName()))).first;
    }
    return it->second;
}
const wxFont& kpiValueFont() {
    static wxFont f(wxFontInfo(14).FaceName("Segoe UI").Weight(wxFONTWEIGHT_SEMIBOLD));
    return f;
}

wxString monthShort(int key) {
    static const char* n[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int m = key % 100;
    return (m >= 1 && m <= 12) ? wxString(n[m - 1]) : wxString();
}
wxString plural(int n, const char* one, const char* many) { return wxString::Format("%d %s", n, n == 1 ? one : many); }

// Shown sign: spending and earnings both read positive.
tf::Money shown(tf::AccountType t, tf::Money raw) { return t == tf::AccountType::Income ? -raw : raw; }

}  // namespace

struct CatRow {
    tf::Id id = tf::kNoId, parentId = tf::kNoId;
    int depth = 0;
    int childCount = 0, descendantCount = 0;
    wxString name, path, desc;
    tf::AccountType type = tf::AccountType::Expense;
    bool hidden = false, tax = false;
    wxString taxCode, taxShort, taxLabel, taxHelp;  // tax line (empty: none)
    int taxMappedBelow = 0;                         // subcategories with a tax line
    int own = 0, uses = 0;          // splits: own, subtree
    tf::Money ytd, month;           // subtree, shown sign
    tf::Money budget;               // subtree budget this month (expenses)
    std::vector<int64_t> series;    // subtree, shown sign, last 12 months
    tf::Date lastUsed;
    bool root() const { return depth == 0; }
    bool hasChildren() const { return childCount > 0; }
};

struct CatSummary {
    int expense = 0, income = 0, hidden = 0, unused = 0, tax = 0;
    tf::Money spent, earned;
    int year = 0, monthKey = 0;
    std::vector<int> months;
};

// ---------------------------------------------------------------- KPI strip

class CategoryKpiStrip : public wxWindow {
public:
    explicit CategoryKpiStrip(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(500, theme::kHeaderHeight - 2), wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &CategoryKpiStrip::OnPaint, this);
    }
    void Set(const CatSummary& s) {
        sum_ = s;
        auto& c = colors();
        items_.clear();
        // narrow window: the counts go (the subtitle under the title says them too)
        if (!compact_) {
            items_.push_back({"EXPENSE CATEGORIES", wxString::Format("%d", s.expense), c.text, {}});
            items_.push_back({"INCOME CATEGORIES", wxString::Format("%d", s.income), c.text, {}});
        }
        items_.push_back({wxString::Format("SPENT %d", s.year), theme::money(s.spent), c.text, "to date"});
        items_.push_back({wxString::Format("EARNED %d", s.year), theme::money(s.earned), c.positive, "to date"});
        wxClientDC dc(this);
        widths_.clear();
        int total = 0;
        for (auto& it : items_) {
            dc.SetFont(theme::font(Font::SmallBold));
            int w = dc.GetTextExtent(it.label).x;
            dc.SetFont(kpiValueFont());
            int vw = dc.GetTextExtent(it.value).x;
            if (!it.sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                vw += 8 + dc.GetTextExtent(it.sub).x;
            }
            widths_.push_back(std::max(w, vw));
            total += widths_.back();
        }
        total += static_cast<int>(items_.size() - 1) * (2 * kGap + 1);
        SetMinSize(wxSize(total + 2, theme::kHeaderHeight - 2));
        GetParent()->Layout();
        Refresh();
    }
    void SetCompact(bool on) {
        if (on == compact_) return;
        compact_ = on;
        Set(sum_);
    }

private:
    struct Item {
        wxString label, value;
        wxColour valueColour;
        wxString sub;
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
                dc.SetTextForeground(c.textMuted);
                auto ss = dc.GetTextExtent(it.sub);
                dc.DrawText(it.sub, x + vs.x + 8, top + 15 + vs.y - ss.y - 2);
            }
            x += widths_[k];
        }
    }
    std::vector<Item> items_;
    std::vector<int> widths_;
    CatSummary sum_;
    bool compact_ = false;
};

// ---------------------------------------------------------------- search box

class CategorySearchBox : public wxPanel {
public:
    explicit CategorySearchBox(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(260, 34)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        text_->SetBackgroundColour(colors().surface);
        text_->SetForegroundColour(colors().text);
        text_->SetFont(theme::font(Font::Body));
        text_->SetHint("Find a category    Ctrl+F");
        text_->SetName("Find a category");
        text_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            Refresh();
            if (onChange) onChange(text_->GetValue());
        });
        text_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { focused_ = true; Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { focused_ = false; Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if (k == WXK_ESCAPE) { text_->Clear(); if (onLeave) onLeave(); return; }
            if (k == WXK_DOWN || k == WXK_RETURN || k == WXK_NUMPAD_ENTER) { if (onLeave) onLeave(); return; }
            e.Skip();
        });
        Bind(wxEVT_PAINT, &CategorySearchBox::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { LayoutText(); Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (!text_->GetValue().empty() && e.GetX() > GetClientSize().x - 30) { text_->Clear(); return; }
            text_->SetFocus();
        });
        LayoutText();
    }
    void FocusText() { text_->SetFocus(); text_->SelectAll(); }
    void SetShortHint(bool on) { text_->SetHint(on ? "Find a category" : "Find a category    Ctrl+F"); }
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
        dc.SetFont(iconFont(9));
        dc.SetTextForeground(c.textMuted);
        wxString g(kSearchGlyph);
        auto gs = dc.GetTextExtent(g);
        dc.DrawText(g, 11, (r.height - gs.y) / 2);
        if (!text_->GetValue().empty()) {
            dc.SetFont(iconFont(8));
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

class CategoryTreeCanvas : public wxWindow {
public:
    CategoryTreeCanvas(wxWindow* parent, AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxVSCROLL | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        SetName("Category list");
        Bind(wxEVT_PAINT, &CategoryTreeCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            UpdateScroll();
            // A selection made before the canvas had its real height is scrolled into view now.
            if (ensurePending_ && ViewH() >= 2 * kRowH) { ensurePending_ = false; EnsureVisible(sel_); }
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;
            int r = RowAt(e.GetPosition());
            bool overHide = r >= 0 && HideBox(r).Contains(e.GetPosition());
            if (r != hover_ || overHide != hoverHide_) {
                hover_ = r;
                hoverHide_ = overHide;
                UpdateTooltip();
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; hoverHide_ = false; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            auto* row = visible_[r];
            int caretX = CaretX(*row);
            if (row->hasChildren() && e.GetX() >= caretX - 6 && e.GetX() <= caretX + 16) { Toggle(row->id); return; }
            Select(r);
            if (!row->root() && HideBox(r).Contains(e.GetPosition())) catui::ToggleHidden(this, ctx_, row->id);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r < 0 || HideBox(r).Contains(e.GetPosition())) return;
            auto* row = visible_[r];
            if (row->root()) Toggle(row->id);
            else Reselect(catui::EditCategory(this, ctx_, row->id));
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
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
        Bind(wxEVT_KEY_DOWN, &CategoryTreeCanvas::OnKey, this);
        Bind(wxEVT_CHAR, &CategoryTreeCanvas::OnChar, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (sel_ < 0 && !visible_.empty()) Select(0);
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });

        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(visible_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Categories");
            return AccName(*visible_[id - 1]);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_OUTLINE : wxROLE_SYSTEM_OUTLINEITEM; };
        acc->value = [this](int id) {
            if (id == 0) return sel_ >= 0 ? visible_[sel_]->name : wxString();
            return wxString::Format("%d", visible_[id - 1]->depth);  // outline level
        };
        acc->state = [this](int id) {
            if (id == 0) return static_cast<long>(wxACC_STATE_SYSTEM_FOCUSABLE | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0));
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            auto& r = *visible_[id - 1];
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            if (r.hasChildren()) s |= collapsed_.count(r.id) && filter_.empty() ? wxACC_STATE_SYSTEM_COLLAPSED : wxACC_STATE_SYSTEM_EXPANDED;
            int y = kHeadH + rowY_[id - 1] - scrollY_;
            if (y + kRowH < kHeadH || y > GetClientSize().y) s |= wxACC_STATE_SYSTEM_INVISIBLE | wxACC_STATE_SYSTEM_OFFSCREEN;
            return s;
        };
        acc->description = [](int id) {
            return id == 0 ? wxString("Enter edits, Insert adds, Shift+Insert adds a subcategory, Delete deletes, Ctrl+H hides")
                           : wxString();
        };
        acc->rect = [this](int id) {
            int i = id - 1;
            auto cols = Columns();
            return wxRect(cols.card.x, kHeadH + rowY_[i] - scrollY_, cols.card.width, kRowH);
        };
        acc->action = [this](int id) { if (id > 0) { SetFocus(); Select(id - 1); } };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
    }

    std::function<void()> onSummary, onSelect;
    const CatSummary& Summary() const { return summary_; }

    void Load() {
        auto& L = *ctx_.ledger;
        all_.clear();
        tf::Date today = ctx_.today.valid() ? ctx_.today : tf::Date::today();
        int endKey = today.monthKey();
        std::vector<int> months;
        for (int k = tf::monthKeyAdd(endKey, -11); k <= endKey; k = tf::monthKeyAdd(k, 1)) months.push_back(k);
        const int yearStart = today.year() * 100 + 1;
        auto monthIndex = [&](int key) -> int {
            for (size_t i = 0; i < months.size(); ++i)
                if (months[i] == key) return static_cast<int>(i);
            return -1;
        };

        struct Own {
            int count = 0;
            tf::Money ytd, month;
            std::vector<int64_t> series;
            tf::Date last;
        };
        std::unordered_map<tf::Id, Own> own;
        {
            auto st = L.db().prepare(
                "SELECT s.account_id, t.date/100, SUM(s.amount), COUNT(*), MAX(t.date) FROM splits s "
                "JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id WHERE a.type IN (2,3) GROUP BY 1,2");
            while (st.step()) {
                tf::Id a = st.i64(0);
                int key = st.i32(1);
                tf::Money v(st.i64(2));
                auto& o = own[a];
                o.count += st.i32(3);
                tf::Date last(st.i32(4));
                if (!o.last.valid() || o.last < last) o.last = last;
                if (key > endKey) continue;
                if (key >= yearStart) o.ytd += v;
                if (key == endKey) o.month += v;
                int mi = monthIndex(key);
                if (mi >= 0) {
                    if (o.series.empty()) o.series.assign(months.size(), 0);
                    o.series[mi] += v.cents;
                }
            }
        }
        std::unordered_map<tf::Id, tf::Money> budget;
        for (auto& [k, v] : L.allBudgetAssignments())
            if (k.second == endKey) budget[k.first] += v;
        std::set<tf::Id> taxIds;
        std::unordered_map<tf::Id, std::string> taxLineOf;
        {
            auto st = L.db().prepare("SELECT account_id, tax_line FROM category_meta WHERE tax_related<>0 OR tax_line<>''");
            while (st.step()) {
                taxIds.insert(st.i64(0));
                if (!st.isNull(1) && !st.str(1).empty()) taxLineOf[st.i64(0)] = st.str(1);
            }
        }

        summary_ = {};
        summary_.year = today.year();
        summary_.monthKey = endKey;
        summary_.months = months;
        for (auto& a : L.accounts()) {
            if (!tf::isCategoryType(a.type)) continue;
            CatRow r;
            r.id = a.id;
            r.parentId = a.parentId;
            for (char ch : a.fullName) r.depth += ch == ':';
            r.name = theme::u8(a.name);
            r.path = catui::PathLabel(L, a.id);
            r.desc = theme::u8(a.description);
            r.type = a.type;
            r.hidden = a.hidden;
            r.tax = taxIds.count(a.id) > 0;
            if (auto tl = taxLineOf.find(a.id); tl != taxLineOf.end())
                if (auto* line = tf::findTaxLine(tl->second)) {
                    r.taxCode = theme::u8(tl->second);
                    r.taxShort = theme::u8(tf::taxLineShort(*line));
                    r.taxLabel = theme::u8(tf::taxLineLabel(*line));
                    r.taxHelp = theme::u8(std::string(line->help));
                }
            r.series.assign(months.size(), 0);
            for (tf::Id d : L.descendants(a.id, true)) {
                auto it = own.find(d);
                if (d != a.id) r.descendantCount++;
                if (d != a.id && taxLineOf.count(d)) r.taxMappedBelow++;
                if (budget.count(d)) r.budget += budget[d];
                if (it == own.end()) continue;
                auto& o = it->second;
                if (d == a.id) r.own = o.count;
                r.uses += o.count;
                r.ytd += o.ytd;
                r.month += o.month;
                if (!r.lastUsed.valid() || r.lastUsed < o.last) r.lastUsed = o.last;
                for (size_t i = 0; i < o.series.size(); ++i) r.series[i] += o.series[i];
            }
            r.childCount = static_cast<int>(L.children(a.id).size());
            r.ytd = shown(a.type, r.ytd);
            r.month = shown(a.type, r.month);
            for (auto& v : r.series) v = shown(a.type, tf::Money(v)).cents;
            if (!r.root()) {
                (a.type == tf::AccountType::Income ? summary_.income : summary_.expense)++;
                if (r.hidden) summary_.hidden++;
                if (r.uses == 0) summary_.unused++;
                if (r.tax) summary_.tax++;
            } else {
                (a.type == tf::AccountType::Income ? summary_.earned : summary_.spent) = r.ytd;
            }
            all_.push_back(std::move(r));
        }
        // Expenses first: most categories are spending categories (and Insert on the first row
        // then makes an expense category).
        std::stable_sort(all_.begin(), all_.end(), [](const CatRow& x, const CatRow& y) {
            return (x.type == tf::AccountType::Expense) > (y.type == tf::AccountType::Expense);
        });
        if (!initialized_) {
            initialized_ = true;
            collapsed_ = DefaultCollapsed();
        } else {
            // newly created groups start collapsed only if they existed collapsed before
            std::set<tf::Id> keep;
            for (auto id : collapsed_)
                if (Find(id)) keep.insert(id);
            collapsed_ = keep;
        }
        int prevSel = sel_;
        Rebuild();
        // The selected row is gone (deleted, merged, hidden, or its creation undone): select the row
        // now in its place, so the keyboard keeps acting on the list without a click.
        if (sel_ < 0 && prevSel >= 0 && !visible_.empty()) {
            sel_ = std::min(prevSel, static_cast<int>(visible_.size()) - 1);
            selId_ = visible_[sel_]->id;
            Refresh();
        }
        if (onSummary) onSummary();
    }

    void SetFilter(const wxString& f) {
        filter_ = f.Lower();
        filter_.Trim(true).Trim(false);
        scrollY_ = 0;
        Rebuild();
        if (!filter_.empty()) {
            for (size_t i = 0; i < visible_.size(); ++i)
                if (!visible_[i]->root() && Matches(*visible_[i])) { Select(static_cast<int>(i)); break; }
        }
    }
    void SetScope(int s) { scope_ = s; scrollY_ = 0; Rebuild(); }
    void SetShowHidden(bool on) { showHidden_ = on; Rebuild(); }
    tf::Id SelectedId() const { return sel_ >= 0 ? visible_[sel_]->id : tf::kNoId; }
    const CatRow* SelectedRow() const { return sel_ >= 0 ? visible_[sel_] : nullptr; }
    // announce: put the row's summary in the status bar (off after an action, whose own message
    // stays there)
    void SelectCategory(tf::Id id, bool announce = true) {
        if (id == tf::kNoId || !Find(id)) return;
        for (tf::Id p = Find(id)->parentId; p != tf::kNoId;) {
            collapsed_.erase(p);
            auto* r = Find(p);
            p = r ? r->parentId : tf::kNoId;
        }
        if (Find(id)->hidden) showHidden_ = true;
        selId_ = id;
        Rebuild();
        if (sel_ >= 0) Select(sel_, announce);
    }
    void Expand(tf::Id id) { collapsed_.erase(id); Rebuild(); }
    void ExpandAll() { collapsed_.clear(); Rebuild(); }
    void CollapseAll() { collapsed_ = DefaultCollapsed(); Rebuild(); }
    void FocusList() {
        SetFocus();
        if (sel_ < 0 && !visible_.empty()) Select(0);
    }
    bool ShowHidden() const { return showHidden_; }
    void NewCategory(bool sub) {
        auto* row = SelectedRow();
        tf::AccountType t = row ? row->type : tf::AccountType::Expense;
        tf::Id hint = tf::kNoId;
        if (sub && row) hint = row->id;
        else if (row && !row->root()) hint = Root(t);
        tf::Id made = catui::NewCategory(this, ctx_, t, hint);
        if (made != tf::kNoId) Reselect(made);
    }
    // Selects `id` (when it still exists) and takes the keyboard focus, now and again once the
    // closing dialog has given the frame back its activation (which restores the focus it had
    // before the dialog), so keys like Delete reach the list and act on that row.
    void Reselect(tf::Id id) {
        if (id == tf::kNoId) return;
        SelectCategory(id, false);
        SetFocus();
        CallAfter([this, id] {
            if (selId_ != id) SelectCategory(id, false);
            if (IsShownOnScreen() && !HasFocus()) SetFocus();
        });
    }

private:
    static constexpr int kMarginX = theme::kPadLarge;
    static constexpr int kHeadH = 34;
    static constexpr int kRowH = 28;
    static constexpr int kSectionGap = 8;
    static constexpr int kIndent = 20;
    static constexpr int kBottomPad = 16;

    struct Cols {
        wxRect card;
        int nameL, typeL, descL, descR, taxL, taxR, usedR, ytdR, hideC;
        bool tax = true;  // room for the tax line column (narrow window: it is only in the side panel)
    };
    Cols Columns() const {
        Cols c;
        int w = std::max(GetClientSize().x, 440) - kMarginX - 2;
        c.card = wxRect(kMarginX, 0, w, 0);
        int right = c.card.GetRight() - 14;
        c.hideC = right - 20;
        c.ytdR = c.hideC - 40;
        c.usedR = c.ytdR - 104;
        c.taxR = c.usedR - 54;
        c.nameL = c.card.x + 14;
        int flex = c.taxR - c.nameL;
        c.tax = flex >= 244 + 16 + 80 + 180;  // tax line, type, and a 180 px name column
        c.taxL = c.tax ? c.taxR - std::max(244, flex * 45 / 100) : c.taxR + 16;
        c.typeL = c.taxL - 16 - 80;
        // descriptions sit after the name, in the name column
        c.descL = c.typeL;
        c.descR = c.typeL - 12;
        return c;
    }

    const CatRow* Find(tf::Id id) const {
        for (auto& r : all_)
            if (r.id == id) return &r;
        return nullptr;
    }
    tf::Id Root(tf::AccountType t) const {
        for (auto& r : all_)
            if (r.root() && r.type == t) return r.id;
        return tf::kNoId;
    }
    std::set<tf::Id> DefaultCollapsed() const {
        std::set<tf::Id> s;
        for (auto& r : all_)
            if (r.depth >= 1 && r.hasChildren()) s.insert(r.id);
        return s;
    }
    bool InScope(const CatRow& r) const {
        if (r.root()) {
            if (scope_ == 1) return r.type == tf::AccountType::Expense;
            if (scope_ == 2) return r.type == tf::AccountType::Income;
            return true;
        }
        switch (scope_) {
            case 1: return r.type == tf::AccountType::Expense;
            case 2: return r.type == tf::AccountType::Income;
            case 3: return r.uses == 0;
            case 4: return r.tax;
            default: return true;
        }
    }
    bool Matches(const CatRow& r) const {
        if (filter_.empty()) return true;
        return r.path.Lower().Contains(filter_) || r.desc.Lower().Contains(filter_) || r.taxLabel.Lower().Contains(filter_);
    }

    void Rebuild() {
        visible_.clear();
        rowY_.clear();
        // filters (text, scope) keep the matching rows and their ancestors
        bool filtering = !filter_.empty() || scope_ >= 3;
        std::set<tf::Id> keep;
        if (filtering) {
            std::unordered_map<tf::Id, const CatRow*> byId;
            for (auto& r : all_) byId[r.id] = &r;
            for (auto& r : all_) {
                if (r.root() || !Matches(r) || !InScope(r)) continue;
                for (const CatRow* p = &r; p;) {
                    keep.insert(p->id);
                    auto it = byId.find(p->parentId);
                    p = it == byId.end() ? nullptr : it->second;
                }
            }
        }
        int hideBelow = 1 << 30;
        int y = 0;
        for (auto& r : all_) {
            if (r.depth > hideBelow) continue;
            hideBelow = 1 << 30;
            if (!r.root() && r.hidden && !showHidden_) { hideBelow = r.depth; continue; }
            if (r.root() ? !InScope(r) : (!filtering && !InScope(r))) { hideBelow = r.depth; continue; }
            if (filtering && !r.root() && !keep.count(r.id)) continue;
            if (r.depth == 0 && !visible_.empty()) y += kSectionGap;
            visible_.push_back(&r);
            rowY_.push_back(y);
            y += kRowH;
            if (!filtering && collapsed_.count(r.id)) hideBelow = r.depth;
        }
        contentH_ = y;
        sel_ = -1;
        for (size_t i = 0; i < visible_.size(); ++i)
            if (visible_[i]->id == selId_) sel_ = static_cast<int>(i);
        hover_ = -1;
        UpdateScroll();
        Refresh();
        if (onSelect) onSelect();
    }

    int ViewH() const { return std::max(0, GetClientSize().y - kHeadH); }
    int ContentH() const { return contentH_ + kBottomPad + (summary_.expense + summary_.income == 0 ? 120 : 0); }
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
        if (top < scrollY_) ScrollTo(top - (visible_[r]->root() && r > 0 ? kSectionGap : 0));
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
    int CaretX(const CatRow& r) const { return Columns().nameL + r.depth * kIndent; }
    wxRect HideBox(int i) const {
        auto cols = Columns();
        int y = kHeadH + rowY_[i] - scrollY_;
        return wxRect(cols.hideC - 9, y + (kRowH - 18) / 2, 18, 18);
    }

    wxString AccName(const CatRow& r) const {
        if (r.root()) return r.name + wxString::Format(", %d categories", r.descendantCount);
        wxString s = r.name + ", " + (r.type == tf::AccountType::Income ? "income" : "expense");
        if (r.depth > 1) s += ", in " + r.path.BeforeLast(L'\x203A').Strip(wxString::both);
        s += ", " + plural(r.uses, "transaction", "transactions");
        if (!r.ytd.isZero()) s += wxString::Format(", %d to date %s", summary_.year, theme::money(r.ytd));
        if (r.hasChildren()) s += ", " + plural(r.descendantCount, "subcategory", "subcategories");
        if (!r.taxLabel.empty()) s += ", tax line " + r.taxLabel;
        else if (r.tax) s += ", tax related";
        if (r.hidden) s += ", hidden";
        return s;
    }

    void Select(int r, bool announce = true) {
        if (r < 0 || r >= static_cast<int>(visible_.size())) return;
        sel_ = r;
        selId_ = visible_[r]->id;
        EnsureVisible(r);
        Refresh();
        if (onSelect) onSelect();
        if (!announce) { NotifyFocus(); return; }
        if (!ctx_.setStatus || ctx_.screenshotMode) return;
        auto& row = *visible_[r];
        if (row.root()) {
            ctx_.setStatus(row.name + wxString(L"  \x00B7  ") + plural(row.descendantCount, "category", "categories") +
                           wxString(L"  \x00B7  Insert adds a category"));
            return;
        }
        ctx_.setStatus(row.path + wxString(L"  \x00B7  ") + plural(row.uses, "transaction", "transactions") +
                       wxString(L"  \x00B7  F2 edits, Shift+Insert adds a subcategory, Delete deletes"));
        NotifyFocus();
    }
    void NotifyFocus() {
#if wxUSE_ACCESSIBILITY
        if (sel_ >= 0 && HasFocus()) wxAccessible::NotifyEvent(wxACC_EVENT_OBJECT_FOCUS, this, wxOBJID_CLIENT, sel_ + 1);
#endif
    }
    void Toggle(tf::Id id) {
        if (!filter_.empty()) return;
        if (collapsed_.count(id)) collapsed_.erase(id);
        else collapsed_.insert(id);
        Rebuild();
    }

    void UpdateTooltip() {
        if (hover_ < 0) { UnsetToolTip(); return; }
        auto& r = *visible_[hover_];
        if (hoverHide_ && !r.root()) { SetToolTip(r.hidden ? "Show this category again" : "Hide this category (history is kept)"); return; }
        wxString t = r.path;
        if (!r.desc.empty()) t += "\n" + r.desc;
        if (r.lastUsed.valid()) t += "\nLast used " + theme::date(r.lastUsed);
        if (!r.root()) t += "\nDouble-click or F2 to edit";
        SetToolTip(t);
    }

    void ShowContextMenu(const wxPoint& pt) {
        enum { kExpand = 1, kCollapse, kExpandAll, kCollapseAll, kCat = 100 };
        auto* r = sel_ >= 0 ? visible_[sel_] : nullptr;
        tf::Id id = r ? r->id : tf::kNoId;
        wxMenu m;
        catui::AppendCategoryItems(m, ctx_, id, kCat);
        m.AppendSeparator();
        if (r && r->hasChildren()) {
            if (collapsed_.count(r->id)) m.Append(kExpand, "E&xpand\tRight");
            else m.Append(kCollapse, "&Collapse\tLeft");
        }
        m.Append(kExpandAll, "Expand all");
        m.Append(kCollapseAll, "Collapse all");
        int choice = GetPopupMenuSelectionFromUser(m, pt);
        tf::Id select = tf::kNoId;
        if (catui::HandleCategoryItem(choice, this, ctx_, id, kCat, &select)) {
            if (select != tf::kNoId) Reselect(select);
            else SetFocus();
            return;
        }
        switch (choice) {
            case kExpand:
            case kCollapse: Toggle(id); break;
            case kExpandAll: ExpandAll(); break;
            case kCollapseAll: CollapseAll(); break;
            default: break;
        }
    }

    void OnKey(wxKeyEvent& e) {
        int n = static_cast<int>(visible_.size());
        int k = e.GetKeyCode();
        auto* row = sel_ >= 0 ? visible_[sel_] : nullptr;
        if (k == WXK_INSERT || k == WXK_NUMPAD_INSERT) { NewCategory(e.ShiftDown()); return; }
        if (!n) { e.Skip(); return; }
        int page = std::max(1, ViewH() / kRowH - 1);
        if (e.ControlDown() && !e.ShiftDown() && (k == 'H' || k == 'M')) {  // Ctrl+Shift+M is Transfer
            if (row && !row->root()) {
                if (k == 'H') catui::ToggleHidden(this, ctx_, row->id);
                else Reselect(catui::MergeCategory(this, ctx_, row->id));
            }
            return;
        }
        switch (k) {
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
            case WXK_F2:
                if (row && !row->root()) Reselect(catui::EditCategory(this, ctx_, row->id));
                else if (row) Toggle(row->id);
                return;
            case WXK_DELETE:
            case WXK_NUMPAD_DELETE:
                if (row && !row->root()) catui::DeleteCategory(this, ctx_, row->id);
                return;
            case WXK_SPACE:
                if (row && !row->root()) catui::ToggleHidden(this, ctx_, row->id);
                return;
            case WXK_ESCAPE: typed_.clear(); return;
            case WXK_WINDOWS_MENU:
                if (row) ShowContextMenu(wxPoint(CaretX(*row) + 40, kHeadH + rowY_[sel_] - scrollY_ + kRowH));
                return;
            default:
                if (k == WXK_F10 && e.ShiftDown()) {
                    ShowContextMenu(row ? wxPoint(CaretX(*row) + 40, kHeadH + rowY_[sel_] - scrollY_ + kRowH) : wxPoint(40, kHeadH));
                    return;
                }
                e.Skip();
        }
    }
    void OnChar(wxKeyEvent& e) {
        wxChar ch = e.GetUnicodeKey();
        if (ch == WXK_NONE || ch <= 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
        wxLongLong now = wxGetLocalTimeMillis();
        if ((now - lastType_).GetValue() > 900) typed_.clear();
        lastType_ = now;
        typed_ += wxString(ch).Lower();
        // search every category (expanding as needed), not only the visible rows
        std::vector<const CatRow*> order;
        for (auto& r : all_)
            if (!r.root() && (showHidden_ || !r.hidden)) order.push_back(&r);
        int n = static_cast<int>(order.size());
        int cur = -1;
        for (int i = 0; i < n; ++i)
            if (order[i]->id == selId_) cur = i;
        int start = typed_.length() == 1 ? cur + 1 : std::max(cur, 0);
        for (int k = 0; k < n; ++k) {
            int i = (start + k) % n;
            if (order[i]->name.Lower().StartsWith(typed_)) { SelectCategory(order[i]->id); return; }
        }
    }

    // ---- painting

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto cs = GetClientSize();
        auto cols = Columns();
        wxRect card = cols.card;
        bool empty = summary_.expense + summary_.income == 0;
        card.height = std::min(kHeadH + contentH_ - scrollY_ + 1 + (empty ? 120 : 0), cs.y + theme::kRadius * 2);
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        bool focused = HasFocus();
        {
            wxDCClipper clip(dc, wxRect(card.x + 1, kHeadH, card.width - 2, std::max(0, card.GetBottom() - kHeadH)));
            for (size_t i = 0; i < visible_.size(); ++i) {
                int y = kHeadH + rowY_[i] - scrollY_;
                if (y + kRowH < kHeadH || y > cs.y) continue;
                PaintRow(dc, cols, *visible_[i], static_cast<int>(i), y, focused);
            }
            if (empty) {
                int y = kHeadH + contentH_ - scrollY_ + 28;
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.text);
                dc.DrawText("No categories yet", cols.nameL + 6, y);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(L"Press Insert or click + New category to add one \x2014 e.g. Groceries, Rent or Salary.", cols.nameL + 6, y + 24);
                dc.DrawText(L"Shift+Insert adds a subcategory to the selected category.", cols.nameL + 6, y + 46);
            } else if (visible_.size() <= 2 && (!filter_.empty() || scope_ >= 3)) {
                int y = kHeadH + contentH_ - scrollY_ + 18;
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(!filter_.empty() ? wxString::Format(L"No categories match \x201C%s\x201D", filter_) : wxString("No categories in this view"),
                            cols.nameL + 6, y);
            }
        }
        // sticky header
        dc.SetPen(wxPen(scrollY_ > 0 ? theme::blend(c.border, c.borderStrong, 0.5) : c.border));
        dc.DrawLine(card.x + 1, kHeadH - 1, card.GetRight(), kHeadH - 1);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kHeadH - dc.GetTextExtent("A").y) / 2;
        dc.DrawText("CATEGORY", cols.nameL, hy);
        dc.DrawText("TYPE", cols.typeL, hy);
        auto center = [&](const wxString& s, int cx) { dc.DrawText(s, cx - dc.GetTextExtent(s).x / 2, hy); };
        if (cols.tax) dc.DrawText("TAX LINE", cols.taxL, hy);
        theme::drawTextRight(dc, "USED", cols.usedR, hy);
        theme::drawTextRight(dc, wxString::Format("%d TO DATE", summary_.year), cols.ytdR, hy);
        center("HIDE", cols.hideC);
    }

    void PaintTaxCell(wxDC& dc, const Cols& cols, const CatRow& r, int y) {
        auto& c = colors();
        int w = cols.taxR - cols.taxL;
        if (!r.taxShort.empty()) {
            wxString code = r.taxShort.BeforeFirst(L'\x00B7').Strip(wxString::both);
            wxString title = r.taxShort.AfterFirst(L'\x00B7').Strip(wxString::both);
            dc.SetFont(theme::font(Font::SmallBold));
            wxSize cs = dc.GetTextExtent(code);
            wxRect pill(cols.taxL, y + (kRowH - cs.y - 4) / 2, cs.x + 10, cs.y + 4);
            theme::fillRoundRect(dc, pill, 4, r.hidden ? c.surfaceAlt : c.warningSoft);
            dc.SetTextForeground(r.hidden ? c.textFaint : theme::blend(c.warning, c.text, 0.45));
            dc.DrawText(code, pill.x + 5, pill.y + 2);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(r.hidden ? c.textFaint : c.textMuted);
            int tx = pill.GetRight() + 7;
            theme::drawTextEllipsized(dc, title, tx, y + (kRowH - dc.GetTextExtent("Ag").y) / 2, cols.taxL + w - tx);
        } else if (r.tax) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(r.hidden ? c.textFaint : c.textMuted);
            dc.DrawText(L"Tax related \x00B7 no line", cols.taxL, y + (kRowH - dc.GetTextExtent("Ag").y) / 2);
        } else if (r.taxMappedBelow > 0 && collapsed_.count(r.id) && filter_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(wxString::Format("%d mapped inside", r.taxMappedBelow), cols.taxL, y + (kRowH - dc.GetTextExtent("Ag").y) / 2);
        }
    }

    void PaintRow(wxDC& dc, const Cols& cols, const CatRow& r, int i, int y, bool focused) {
        auto& c = colors();
        const bool root = r.root();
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
        const wxColour textCol = r.hidden ? c.textFaint : c.text;
        dc.SetFont(theme::font(Font::Body));
        int th = dc.GetTextExtent("Ag").y;
        int ty = y + (kRowH - th) / 2;
        int x = CaretX(r);
        if (r.hasChildren()) {
            bool open = filter_.empty() && scope_ < 3 ? !collapsed_.count(r.id) : true;
            dc.SetFont(iconFont(8));
            dc.SetTextForeground(root ? c.textMuted : theme::blend(c.textMuted, c.textFaint, 0.5));
            wxString g(open ? kChevronDown : kChevronRight);
            auto gs = dc.GetTextExtent(g);
            dc.DrawText(g, x + (10 - gs.x) / 2, y + (kRowH - gs.y) / 2);
        }
        int nx = x + 16;
        dc.SetFont(theme::font(root || (r.depth == 1 && r.hasChildren()) ? Font::BodyBold : Font::Body));
        dc.SetTextForeground(textCol);
        int nameW = dc.GetTextExtent(r.name).x;
        int avail = cols.typeL - 12 - nx;
        theme::drawTextEllipsized(dc, r.name, nx, ty, avail);
        int after = nx + std::min(nameW, avail) + 8;
        dc.SetFont(theme::font(Font::Small));
        int sy = ty + (th - dc.GetTextExtent("Ag").y) / 2 + 1;
        if (r.hidden && after < cols.typeL - 70) {
            dc.SetFont(theme::font(Font::SmallBold));
            wxString chip = "HIDDEN";
            wxSize csz = dc.GetTextExtent(chip);
            wxRect pill(after, y + (kRowH - csz.y - 4) / 2, csz.x + 12, csz.y + 4);
            theme::fillRoundRect(dc, pill, 4, c.surfaceAlt, c.border);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(chip, pill.x + 6, pill.y + 2);
            after = pill.GetRight() + 8;
        }
        if (r.hasChildren() && after < cols.typeL - 40) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            wxString n = root ? plural(r.descendantCount, "category", "categories") : wxString::Format("%d", r.descendantCount);
            theme::drawTextEllipsized(dc, n, after, sy, cols.typeL - 12 - after);
        }
        if (!root) {
            // type chip
            bool inc = r.type == tf::AccountType::Income;
            dc.SetFont(theme::font(Font::Small));
            wxString t = inc ? "Income" : "Expense";
            wxSize ts = dc.GetTextExtent(t);
            wxColour dot = inc ? c.positive : theme::blend(c.accent, c.surface, 0.2);
            if (r.hidden) dot = c.textFaint;
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(dot));
            dc.DrawCircle(cols.typeL + 4, y + kRowH / 2, 3);
            dc.SetTextForeground(r.hidden ? c.textFaint : c.textMuted);
            dc.DrawText(t, cols.typeL + 14, y + (kRowH - ts.y) / 2);
            // description: after the name, when there is room
            if (!r.desc.empty() && !r.hasChildren() && after + 40 < cols.descR) {
                dc.SetTextForeground(c.textFaint);
                theme::drawTextEllipsized(dc, r.desc, after + 4, y + (kRowH - ts.y) / 2, cols.descR - after - 4);
            }
            // tax line: "Sch A 1" in a chip, then the line's title
            if (cols.tax) PaintTaxCell(dc, cols, r, y);
        } else {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(r.type == tf::AccountType::Income ? "Money coming in" : "Money going out", cols.typeL, sy);
        }
        // usage
        dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
        dc.SetTextForeground(r.uses ? (r.hidden ? c.textFaint : c.textMuted) : c.textFaint);
        theme::drawTextRight(dc, r.uses ? wxString::Format("%d", r.uses) : wxString(L"\x2013"), cols.usedR, ty);
        // year to date
        dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
        if (r.ytd.isZero()) {
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, wxString(L"\x2013"), cols.ytdR, ty);
        } else {
            wxColour col = r.hidden ? c.textFaint : (r.type == tf::AccountType::Income ? c.positive : textCol);
            if (r.ytd.cents < 0) col = c.textMuted;  // net refunds / clawbacks
            dc.SetTextForeground(col);
            theme::drawTextRight(dc, theme::money(r.ytd), cols.ytdR, ty);
        }
        // hide checkbox
        if (!root) {
            wxRect b = HideBox(i);
            bool hov = i == hover_ && hoverHide_;
            theme::fillRoundRect(dc, b, 4, r.hidden ? c.accent : c.surface, r.hidden ? c.accent : (hov ? c.accent : c.borderStrong));
            if (r.hidden) {
                dc.SetFont(iconFont(8));
                dc.SetTextForeground(c.accentText);
                wxString g(kCheckGlyph);
                auto gs = dc.GetTextExtent(g);
                dc.DrawText(g, b.x + (b.width - gs.x) / 2, b.y + (b.height - gs.y) / 2);
            }
        }
    }

    AppContext& ctx_;
    std::vector<CatRow> all_;
    std::vector<const CatRow*> visible_;
    std::vector<int> rowY_;
    CatSummary summary_;
    std::set<tf::Id> collapsed_;
    wxString filter_;
    int scope_ = 0;
    bool showHidden_ = true;
    bool initialized_ = false;
    int contentH_ = 0, scrollY_ = 0;
    bool ensurePending_ = false;
    int hover_ = -1, sel_ = -1;
    bool hoverHide_ = false;
    tf::Id selId_ = tf::kNoId;
    wxString typed_;
    wxLongLong lastType_ = 0;

    friend class CategoryDetailPanel;
};

// ---------------------------------------------------------------- side panel

class CategoryDetailInfo : public wxWindow {
public:
    explicit CategoryDetailInfo(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 300), wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &CategoryDetailInfo::OnPaint, this);
    }
    static constexpr int kChartH = 94;  // the 12-month bars section
    // Height with the 12-month bars shown.
    int FullHeight() const { return height_ + (compact_ ? kChartH : 0); }
    void SetCompact(bool on) {
        if (on == compact_) return;
        compact_ = on;
        Refresh();
    }
    void Set(const CatRow* r, const CatSummary& s, const wxString& parentName) {
        has_ = r != nullptr;
        if (r) row_ = *r;
        sum_ = s;
        parentName_ = parentName;
        Refresh();
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto sz = GetClientSize();
        int x = 20, w = sz.x - 40, y = 18;
        if (!has_) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Select a category", x, y);
            return;
        }
        auto& r = row_;
        bool inc = r.type == tf::AccountType::Income;
        // title + path
        dc.SetFont(theme::fontOf(14, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(r.hidden ? c.textMuted : c.text);
        theme::drawTextEllipsized(dc, r.name, x, y, w);
        y += dc.GetTextExtent("Ag").y + 2;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString where = r.root() ? wxString(inc ? "All income categories" : "All expense categories")
                                  : (r.depth == 1 ? wxString("Top-level category") : "Subcategory of " + parentName_);
        if (!r.root()) where += wxString(L"  \x00B7  ") + (r.lastUsed.valid() ? "last used " + theme::date(r.lastUsed) : wxString("never used"));
        theme::drawTextEllipsized(dc, where, x, y, w);
        y += 24;
        // chips
        int cx = x;
        auto chip = [&](const wxString& t, const wxColour& fg, const wxColour& bg) {
            dc.SetFont(theme::font(Font::SmallBold));
            auto ts = dc.GetTextExtent(t);
            wxRect p(cx, y, ts.x + 14, ts.y + 6);
            theme::fillRoundRect(dc, p, p.height / 2, bg);
            dc.SetTextForeground(fg);
            dc.DrawText(t, p.x + 7, p.y + 3);
            cx = p.GetRight() + 6;
        };
        chip(inc ? "INCOME" : "EXPENSE", inc ? c.positive : c.accent, inc ? c.positiveSoft : c.accentSoft);
        if (r.tax && r.taxLabel.empty()) chip("TAX RELATED", theme::blend(c.warning, c.text, 0.3), c.warningSoft);
        if (r.hidden) chip("HIDDEN", c.textMuted, c.surfaceAlt);
        if (!r.root() && r.uses == 0) chip("UNUSED", c.textMuted, c.surfaceAlt);
        y += 34;
        // stats
        struct Stat { wxString label, value; wxColour col; };
        wxString mon = monthShort(sum_.monthKey);
        std::vector<Stat> stats = {
            {"TRANSACTIONS", wxString::Format("%d", r.uses), c.text},
            {wxString::Format("%d TO DATE", sum_.year), theme::money(r.ytd), inc ? c.positive : c.text},
            {mon.Upper() + (inc ? " RECEIVED" : " SPENT"), theme::money(r.month), c.text},
        };
        if (!inc) stats.push_back({mon.Upper() + " BUDGETED", theme::money(r.budget), c.text});
        else stats.push_back({"LAST USED", r.lastUsed.valid() ? theme::date(r.lastUsed) : wxString(L"\x2013"), c.text});
        int colW = w / 2;
        for (size_t k = 0; k < stats.size(); ++k) {
            int sx = x + static_cast<int>(k % 2) * colW, sy = y + static_cast<int>(k / 2) * 40;
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[k].label, sx, sy);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(stats[k].col);
            dc.DrawText(stats[k].value, sx, sy + 16);
        }
        y += 84;
        // 12-month bars (left out when the window is too short for them and the actions)
        if (!compact_) {
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(inc ? "RECEIVED BY MONTH" : "SPENT BY MONTH", x, y);
            y += 20;
            int chartH = 44;
            int64_t hi = 0;
            for (auto v : r.series) hi = std::max(hi, v);
            size_t n = r.series.size();
            if (n) {
                double slot = static_cast<double>(w) / static_cast<double>(n);
                double bw = std::max(4.0, std::min(14.0, slot - 6.0));
                int base = y + chartH;
                for (size_t i = 0; i < n; ++i) {
                    int64_t v = std::max<int64_t>(0, r.series[i]);
                    double h = hi ? (chartH - 2.0) * static_cast<double>(v) / static_cast<double>(hi) : 0.0;
                    if (v > 0) h = std::max(h, 2.0);
                    bool last = i + 1 == n;
                    wxColour fill = last ? (inc ? c.positive : c.accent) : theme::blend(inc ? c.positive : c.accent, c.surface, 0.55);
                    int bx = x + static_cast<int>(slot * static_cast<double>(i) + (slot - bw) / 2);
                    if (h > 0) theme::fillRoundRect(dc, wxRect(bx, base - static_cast<int>(h), static_cast<int>(bw), static_cast<int>(h) + 1), 2, fill);
                }
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(x, base + 1, x + w, base + 1);
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                if (!sum_.months.empty()) {
                    dc.DrawText(monthShort(sum_.months.front()), x, base + 5);
                    theme::drawTextRight(dc, monthShort(sum_.months.back()), x + w, base + 5);
                }
                if (hi == 0) {
                    dc.SetTextForeground(c.textMuted);
                    wxString none = "No activity in the last 12 months";
                    dc.DrawText(none, x + (w - dc.GetTextExtent(none).x) / 2, base - 30);
                }
            }
            y += chartH + 30;
        }
        if (!r.root()) {
            // tax line: form and line, title, what belongs there
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("TAX LINE", x, y);
            y += 18;
            if (!r.taxLabel.empty()) {
                wxString formLine = r.taxLabel.BeforeFirst(':'), title = r.taxLabel.AfterFirst(':').Strip(wxString::both);
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(theme::blend(c.warning, c.text, 0.45));
                theme::drawTextEllipsized(dc, formLine, x, y, w);
                y += dc.GetTextExtent("Ag").y + 1;
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                for (auto& ln : Wrap(dc, title, w, 2)) {
                    dc.DrawText(ln, x, y);
                    y += dc.GetTextExtent("Ag").y;
                }
                y += 3;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                for (auto& ln : Wrap(dc, r.taxHelp, w, 2)) {
                    dc.DrawText(ln, x, y);
                    y += dc.GetTextExtent("Ag").y + 1;
                }
            } else {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                wxString t = r.tax ? wxString("Tax related, no line yet. Edit to pick the form line.")
                                   : wxString("Not tax related. Edit (F2) to map it to a form line.");
                for (auto& ln : Wrap(dc, t, w, 2)) {
                    dc.DrawText(ln, x, y);
                    y += dc.GetTextExtent("Ag").y + 1;
                }
            }
            y += 10;
        }
        if (!r.desc.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, r.desc, x, y, w);
            y += 20;
        }
        if (y + 4 != height_) {
            height_ = y + 4;
            CallAfter([this] {
                SetMinSize(wxSize(-1, height_));
                if (GetParent()) GetParent()->SendSizeEvent();
            });
        }
    }
    static std::vector<wxString> Wrap(wxDC& dc, const wxString& text, int w, int maxLines) {
        std::vector<wxString> out;
        wxString cur;
        wxStringTokenizer tok(text, " ");
        while (tok.HasMoreTokens()) {
            wxString word = tok.GetNextToken();
            wxString t = cur.empty() ? word : cur + " " + word;
            if (dc.GetTextExtent(t).x <= w || cur.empty()) cur = t;
            else {
                out.push_back(cur);
                cur = word;
            }
        }
        if (!cur.empty()) out.push_back(cur);
        if (static_cast<int>(out.size()) > maxLines) {
            out.resize(maxLines);
            wxString& last = out.back();
            while (!last.empty() && dc.GetTextExtent(last + L"\x2026").x > w) last.RemoveLast();
            last += L"\x2026";
        }
        return out;
    }
    int height_ = 300;
    bool compact_ = false;
    bool has_ = false;
    CatRow row_;
    CatSummary sum_;
    wxString parentName_;
};

class CategoryDetailPanel : public wxPanel {
public:
    CategoryDetailPanel(wxWindow* parent, AppContext& ctx, CategoryTreeCanvas* canvas)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(300, -1), wxTAB_TRAVERSAL), ctx_(ctx), canvas_(canvas) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(300, -1));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            theme::fillRoundRect(dc, GetClientRect(), theme::kRadius + 2, c.surface, c.border);
            if (sepY_ > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(1, sepY_, GetClientSize().x - 1, sepY_);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText("ACTIONS", 20, sepY_ + 12);
            }
            auto sz = GetClientSize();
            if (del_->GetRect().GetBottom() + 12 > sz.y - 46) return;  // short window: no room for the key hints
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(L"Ins new  \x00B7  Shift+Ins subcategory  \x00B7  F2 edit", 20, sz.y - 46);
            dc.DrawText(L"Ctrl+M merge  \x00B7  Ctrl+H hide  \x00B7  Del delete", 20, sz.y - 28);
        });
        auto* s = new wxBoxSizer(wxVERTICAL);
        info_ = new CategoryDetailInfo(this);
        info_->SetBackgroundColour(colors().surface);
        s->Add(info_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 2);
        s->AddSpacer(34);
        auto add = [&](const wxString& label, const wxString& acc, const wxString& key) {
            auto* b = new FlatButton(this, label, ButtonStyle::Secondary);
            b->SetAccessibleName(acc);
            b->SetToolTip(key);
            s->Add(b, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 18);
            s->GetItem(b)->SetBorder(18);
            buttons_.push_back(b);
            return b;
        };
        edit_ = add("Edit or rename", "Edit or rename category", "F2 or Enter");
        sub_ = add("New subcategory", "New subcategory", "Shift+Insert");
        move_ = add(L"Move to\x2026", "Move category", "Choose a new parent");
        merge_ = add(L"Merge into\x2026", "Merge into another category", "Ctrl+M");
        hide_ = add("Hide", "Hide category", "Ctrl+H or Space");
        del_ = add(L"Delete\x2026", "Delete category", "Delete");
        // 18px side margins, 8px between buttons
        for (auto* b : buttons_) {
            s->Detach(b);
        }
        for (auto* b : buttons_) {
            s->Add(b, 0, wxEXPAND | wxLEFT | wxRIGHT, 18);
            s->AddSpacer(8);
        }
        SetSizer(s);
        edit_->onClick = [this] { Act([this](tf::Id id) { canvas_->Reselect(catui::EditCategory(this, ctx_, id)); }); };
        sub_->onClick = [this] { canvas_->NewCategory(true); };
        move_->onClick = [this] { Act([this](tf::Id id) { canvas_->Reselect(catui::EditCategory(this, ctx_, id, true)); }); };
        merge_->onClick = [this] { Act([this](tf::Id id) { canvas_->Reselect(catui::MergeCategory(this, ctx_, id)); }); };
        hide_->onClick = [this] { Act([this](tf::Id id) { catui::ToggleHidden(this, ctx_, id); }); };
        del_->onClick = [this] { Act([this](tf::Id id) { catui::DeleteCategory(this, ctx_, id); }); };
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            e.Skip();
            CallAfter([this] {
                // short window: drop the 12-month bars so every action stays visible
                int need = info_->FullHeight() + 34 + static_cast<int>(buttons_.size()) * 40 + 12;
                info_->SetCompact(GetClientSize().y < need);
                sepY_ = edit_->GetPosition().y - 40;
                Refresh();
            });
        });
    }

    void Update(const CatRow* r, const CatSummary& sum) {
        wxString parentName;
        if (r && r->depth > 1) {
            if (auto* p = ctx_.ledger->account(r->parentId)) parentName = theme::u8(p->name);
        }
        info_->Set(r, sum, parentName);
        bool cat = r && !r->root();
        for (auto* b : {edit_, move_, merge_, hide_, del_}) b->SetEnabledLook(cat);
        sub_->SetEnabledLook(r != nullptr);
        sub_->SetLabelText(r && r->root() ? wxString(r->type == tf::AccountType::Income ? "New income category" : "New expense category")
                                          : wxString("New subcategory"));
        sub_->SetAccessibleName(sub_->LabelText());
        merge_->SetEnabledLook(cat && !r->hasChildren());
        hide_->SetLabelText(cat && r->hidden ? "Show again" : "Hide");
        hide_->SetAccessibleName(cat && r->hidden ? "Show category" : "Hide category");
        Layout();
        Refresh();
    }

private:
    void Act(const std::function<void(tf::Id)>& f) {
        auto* r = canvas_->SelectedRow();
        if (!r || r->root()) return;
        tf::Id id = r->id;
        f(id);
    }
    AppContext& ctx_;
    CategoryTreeCanvas* canvas_;
    CategoryDetailInfo* info_;
    std::vector<FlatButton*> buttons_;
    FlatButton *edit_, *sub_, *move_, *merge_, *hide_, *del_;
    int sepY_ = 0;
};

// ---------------------------------------------------------------- view

CategoriesView::CategoriesView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Categories");
    kpis_ = new CategoryKpiStrip(header_);
    header_->Right()->Add(kpis_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);

    auto* bar = bar_ = new wxPanel(this);
    bar->SetBackgroundColour(colors().appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    search_ = new CategorySearchBox(bar);
    scope_ = new SegmentedControl(bar, {"All", "Expenses", "Income", "Unused", "Tax related"});
    showHidden_ = new wxCheckBox(bar, wxID_ANY, "Show &hidden");
    showHidden_->SetValue(true);
    showHidden_->SetFont(theme::font(Font::Body));
    showHidden_->SetBackgroundColour(colors().appBg);
    showHidden_->SetForegroundColour(colors().text);
    auto* expand = expand_ = new FlatButton(bar, "Expand all", ButtonStyle::Ghost);
    auto* taxes = taxes_ = new FlatButton(bar, "Tax summary", ButtonStyle::Ghost);
    taxes->SetAccessibleName("Tax summary");
    taxes->SetToolTip("Tax-related categories totalled by form line (Ctrl+Shift+T)");
    auto* add = add_ = new FlatButton(bar, "+ New category", ButtonStyle::Primary);
    add->SetAccessibleName("New category");
    add->SetToolTip("Insert");
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(scope_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->Add(showHidden_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 16);
    bs->AddStretchSpacer(1);
    bs->Add(taxes, 0, wxALIGN_CENTER_VERTICAL);
    bs->Add(expand, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
    bs->Add(add, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(bs, 0, wxEXPAND | wxLEFT | wxRIGHT, theme::kPadLarge);
    bar->SetSizer(outer);
    bar->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        FitToolbar();
        e.Skip();
    });
    s->Add(bar, 0, wxEXPAND | wxTOP | wxBOTTOM, 12);

    auto* body = new wxBoxSizer(wxHORIZONTAL);
    canvas_ = new CategoryTreeCanvas(this, ctx);
    detail_ = new CategoryDetailPanel(this, ctx, canvas_);
    body->Add(canvas_, 1, wxEXPAND);
    body->Add(detail_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, theme::kPadLarge);
    body->GetItem(detail_)->SetBorder(theme::kPadLarge);
    s->Add(body, 1, wxEXPAND);
    SetSizer(s);

    search_->onChange = [this](const wxString& f) { canvas_->SetFilter(f); };
    search_->onLeave = [this] { canvas_->FocusList(); };
    scope_->onChange = [this](int i) { canvas_->SetScope(i); };
    showHidden_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { canvas_->SetShowHidden(showHidden_->GetValue()); });
    // one button: Expand all <-> Collapse all
    expand->onClick = [this, expand] {
        bool open = expand->LabelText() == "Expand all";
        if (open) canvas_->ExpandAll();
        else canvas_->CollapseAll();
        expand->SetLabelText(open ? "Collapse all" : "Expand all");
        expand->SetAccessibleName(expand->LabelText());
        FitToolbar();
    };
    taxes->onClick = [this] {
        if (catui::ShowTaxSummary(this, ctx_)) ShowTaxRelated();
    };
    add->onClick = [this] { canvas_->NewCategory(false); };
    canvas_->onSelect = [this] { OnSelection(); };
    canvas_->onSummary = [this] {
        auto& sm = canvas_->Summary();
        kpis_->Set(sm);
        wxString sub = plural(sm.expense, "expense", "expense") + " and " + plural(sm.income, "income category", "income categories");
        if (sm.hidden) sub += wxString(L"  \x00B7  ") + wxString::Format("%d hidden", sm.hidden);
        if (sm.unused) sub += wxString(L"  \x00B7  ") + wxString::Format("%d unused", sm.unused);
        header_->SetSubtitle(sub);
        header_->Layout();
        OnSelection();
    };
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.ControlDown() && !e.ShiftDown() && (e.GetKeyCode() == 'F' || e.GetKeyCode() == 'f')) { search_->FocusText(); return; }
        e.Skip();
    });
}

// Fits the toolbar to the window (down to 1100 px wide): the search box gives up width first, then
// the secondary actions go (Expand all is also in the list's context menu, Tax summary in Tools >
// Tax Summary, Ctrl+Shift+T), and last the primary button shortens to "+ New". The header drops
// its two count figures at the same time (the subtitle states them).
void CategoriesView::FitToolbar() {
    const int avail = bar_->GetClientSize().x - 2 * theme::kPadLarge;
    if (avail <= 0) return;
    constexpr int kSearchMin = 170, kSearchMax = 260, kGap = 16;  // kGap: least space before the actions
    auto bw = [](wxWindow* w) { return w->GetBestSize().x; };
    if (add_->LabelText() != "+ New category") add_->SetLabelText("+ New category");
    int core = bw(scope_) + 12 + bw(showHidden_) + 16 + kGap + 12 + bw(add_);
    int tax = bw(taxes_), exp = 4 + bw(expand_);
    bool showTax = core + kSearchMin + tax <= avail;
    bool showExpand = showTax && core + kSearchMin + tax + exp <= avail;
    if (!showTax && core + kSearchMin > avail) {
        add_->SetLabelText("+ New");
        core = bw(scope_) + 12 + bw(showHidden_) + 16 + kGap + 12 + bw(add_);
    }
    int used = core + (showTax ? tax : 0) + (showExpand ? exp : 0);
    int sw = std::clamp(avail - used, kSearchMin, kSearchMax);
    if (search_->GetMinSize().x != sw) {
        search_->SetMinSize(wxSize(sw, 34));
        search_->SetSize(wxSize(sw, 34));
        search_->SetShortHint(sw < 230);
    }
    taxes_->Show(showTax);
    expand_->Show(showExpand);
    bar_->Layout();
    kpis_->SetCompact(GetClientSize().x < 1000);
}

void CategoriesView::OnSelection() {
    detail_->Update(canvas_->SelectedRow(), canvas_->Summary());
    if (showHidden_->GetValue() != canvas_->ShowHidden()) showHidden_->SetValue(canvas_->ShowHidden());
}

void CategoriesView::Reload() { canvas_->Load(); }

void CategoriesView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && tf::isCategoryType(ctx_.ledger->account(req.accountId) ? ctx_.ledger->account(req.accountId)->type
                                                                                              : tf::AccountType::Asset))
        canvas_->SelectCategory(req.accountId);
    if (!ctx_.screenshotMode) CallAfter([this] { canvas_->FocusList(); });
}

tf::Id CategoriesView::SelectedCategory() const { return canvas_->SelectedId(); }
void CategoriesView::SelectCategory(tf::Id id) { canvas_->SelectCategory(id); }
void CategoriesView::EditSelected() { canvas_->Reselect(catui::EditCategory(this, ctx_, canvas_->SelectedId())); }
void CategoriesView::NewCategory(bool sub) { canvas_->NewCategory(sub); }
void CategoriesView::ShowTaxRelated() {
    scope_->SetSelection(4);
    canvas_->SetScope(4);
    FocusList();
}

void CategoriesView::FocusList() { canvas_->FocusList(); }

bool CategoriesView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "reference") {
        // the screenshot state: Health expanded, Medical (Schedule A, line 1) selected
        if (auto* g = ctx_.ledger->findAccount("Expenses:Health:Medical")) canvas_->SelectCategory(g->id);
        return true;
    }
    if (state == "groceries") {
        // Food expanded, Groceries selected (behind the delete dialog)
        if (auto* g = ctx_.ledger->findAccount("Expenses:Food:Groceries")) canvas_->SelectCategory(g->id);
        return true;
    }
    if (state == "expanded") { canvas_->ExpandAll(); return true; }
    return false;
}
