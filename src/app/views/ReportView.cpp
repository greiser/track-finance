#include "views/ReportView.h"

#include "Export.h"
#include "ExportPrint.h"

#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

#include "Budgets.h"
#include "DateField.h"
#include "Forms.h"
#include "Invest.h"
#include "Theme.h"
#include "Widgets.h"
#include "views/ReportDraw.h"

using theme::colors;
using theme::Font;

namespace {

constexpr wchar_t kChevDown = 0xE70D, kChevRight = 0xE76C, kCheckGlyph = 0xE73E;
constexpr int kOptionsW = 320;

// A native edit's accessible name (screen readers and UI automation would otherwise take the
// nearest static text, e.g. a section heading).
void nameIt(wxWindow* w, const wxString& name) {
    w->SetName(name);
    auto* acc = new SimpleAccessible(w);
    acc->name = [name](int) { return name; };
    w->SetAccessible(acc);
}

const wxFont& glyph(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) it = cache.emplace(pt, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

wxString cellText(const tf::ReportColumn& col, const tf::ReportCell& c) {
    switch (c.kind) {
        case tf::CellKind::Empty: return {};
        case tf::CellKind::Text: return theme::u8(c.text);
        case tf::CellKind::Money: return col.title == "Change" ? rdraw::signedMoney(c.money) : rdraw::money(c.money);
        case tf::CellKind::Percent:
            if (c.na) return c.text.empty() ? wxString(L"\x2014") : theme::u8(c.text);
            return col.title == "% change" && c.pct > 0 ? "+" + rdraw::percent(c.pct) : rdraw::percent(c.pct);
        case tf::CellKind::Shares: return theme::u8(tf::formatQty(c.qty));
        case tf::CellKind::Price: return theme::u8(tf::formatPrice(c.qty));
        case tf::CellKind::Date: return c.date.valid() ? theme::date(c.date) : wxString();
    }
    return {};
}

bool numericKind(tf::CellKind k) {
    return k == tf::CellKind::Money || k == tf::CellKind::Percent || k == tf::CellKind::Shares || k == tf::CellKind::Price;
}

wxString chartTitle(const tf::ReportTable& t) {
    switch (t.kind) {
        case tf::ReportKind::IncomeExpenseChart: return "Income and expenses by month";
        case tf::ReportKind::ExpenseDonut: return "Where it went";
        case tf::ReportKind::NetWorthChart: return "Net worth at each month end";
        case tf::ReportKind::Transactions: return !t.chart.labels.empty() && t.chart.labels[0].rfind("Week", 0) == 0 ? "Total by week" : "Total by month";
        default: return {};
    }
}

}  // namespace

// ================================================================ header band

class ReportHeaderBand : public wxPanel {
public:
    explicit ReportHeaderBand(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, theme::kHeaderHeight)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().headerBg);
        SetMinSize(wxSize(-1, theme::kHeaderHeight));
        Bind(wxEVT_PAINT, &ReportHeaderBand::OnPaint, this);
        auto* outer = new wxBoxSizer(wxHORIZONTAL);
        outer->AddStretchSpacer(1);
        right_ = new wxBoxSizer(wxHORIZONTAL);
        outer->Add(right_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, theme::kPadLarge);
        SetSizer(outer);
    }
    wxBoxSizer* Right() { return right_; }
    void Set(const wxString& title, const wxString& chip, const wxString& subtitle, const wxString& state) {
        title_ = title;
        chip_ = chip;
        subtitle_ = subtitle;
        state_ = state;
        Refresh();
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.headerBg));
        dc.Clear();
        auto sz = GetClientSize();
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, sz.y - 1, sz.x, sz.y - 1);
        int x = theme::kPadLarge;
        dc.SetFont(theme::font(Font::Title));
        auto th = dc.GetTextExtent(title_);
        dc.SetFont(theme::font(Font::Small));
        auto sh = dc.GetTextExtent("Ag");
        int y = (sz.y - th.y - sh.y) / 2;
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        dc.DrawText(title_, x, y);
        int cx = x + th.x + 12;
        if (!chip_.empty()) {
            dc.SetFont(theme::font(Font::SmallBold));
            auto cs = dc.GetTextExtent(chip_);
            wxRect r(cx, y + (th.y - cs.y - 6) / 2 + 1, cs.x + 16, cs.y + 6);
            theme::fillRoundRect(dc, r, r.height / 2, c.accentSoft);
            dc.SetTextForeground(c.accent);
            dc.DrawText(chip_, r.x + 8, r.y + 3);
            cx = r.GetRight() + 10;
        }
        if (!state_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.warning);
            auto ss = dc.GetTextExtent(state_);
            dc.DrawText(state_, cx, y + (th.y - ss.y) / 2 + 1);
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(subtitle_, x + 1, y + th.y);
    }
    wxString title_, chip_, subtitle_, state_;
    wxBoxSizer* right_;
};

// ================================================================ check list

// A list of accounts or categories with check boxes, keyboard driven: Up / Down move, Space
// toggles, typing filters through the attached filter box. A checked parent includes its
// children (shown ticked and dimmed).
class CheckList : public wxWindow {
public:
    struct Item {
        tf::Id id = tf::kNoId;
        wxString label;
        int depth = 0;
        tf::Id parent = tf::kNoId;
    };
    CheckList(wxWindow* parent, const wxString& accName, int rows)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, rows * kRow + 2), wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          name_(accName) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, rows * kRow + 2));
        Bind(wxEVT_PAINT, &CheckList::OnPaint, this);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = top_ + e.GetY() / kRow;
            if (i >= 0 && i < static_cast<int>(vis_.size())) {
                cur_ = i;
                Toggle(vis_[i]);
            }
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            top_ = std::clamp(top_ - e.GetWheelRotation() / 40, 0, std::max(0, static_cast<int>(vis_.size()) - Rows()));
            Refresh();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = top_ + e.GetY() / kRow;
            if (h != hover_) {
                hover_ = h;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            hover_ = -1;
            Refresh();
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(vis_.size());
            switch (e.GetKeyCode()) {
                case WXK_UP: Move(cur_ - 1); return;
                case WXK_DOWN: Move(cur_ + 1); return;
                case WXK_PAGEUP: Move(cur_ - Rows()); return;
                case WXK_PAGEDOWN: Move(cur_ + Rows()); return;
                case WXK_HOME: Move(0); return;
                case WXK_END: Move(n - 1); return;
                case WXK_SPACE:
                    if (cur_ >= 0 && cur_ < n) Toggle(vis_[cur_]);
                    return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) { return id == 0 ? name_ : (id - 1 < static_cast<int>(vis_.size()) ? items_[vis_[id - 1]].label : wxString()); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_CHECKBUTTON; };
        acc->count = [this] { return static_cast<int>(vis_.size()); };
        acc->state = [this](int id) {
            if (id == 0 || id - 1 >= static_cast<int>(vis_.size())) return 0L;
            long s = wxACC_STATE_SYSTEM_FOCUSABLE | wxACC_STATE_SYSTEM_SELECTABLE;
            if (IsChecked(vis_[id - 1]) || Implied(vis_[id - 1])) s |= wxACC_STATE_SYSTEM_CHECKED;
            if (id - 1 == cur_) s |= wxACC_STATE_SYSTEM_FOCUSED | wxACC_STATE_SYSTEM_SELECTED;
            return s;
        };
        acc->value = [this](int id) {
            if (id == 0 || id - 1 >= static_cast<int>(vis_.size())) return wxString::Format("%d ticked", static_cast<int>(checked_.size()));
            return (IsChecked(vis_[id - 1]) || Implied(vis_[id - 1])) ? wxString("ticked") : wxString("not ticked");
        };
        acc->rect = [this](int id) { return wxRect(0, (id - 1 - top_) * kRow, GetClientSize().x, kRow); };
        acc->action = [this](int id) {
            if (id > 0 && id - 1 < static_cast<int>(vis_.size())) {
                cur_ = id - 1;
                Toggle(vis_[id - 1]);
            }
        };
        acc->actionName = [](int) { return wxString("Toggle"); };
        acc->focusedChild = [this] { return cur_ + 1; };
        SetAccessible(acc);
    }
    void SetItems(std::vector<Item> items) {
        items_ = std::move(items);
        ApplyFilter();
    }
    void SetChecked(const std::vector<tf::Id>& ids) {
        checked_ = ids;
        Refresh();
    }
    const std::vector<tf::Id>& Checked() const { return checked_; }
    void SetFilter(const wxString& f) {
        filter_ = f.Lower().Strip(wxString::both);
        ApplyFilter();
    }
    // Ticks the first item that matches the filter (Enter in the filter box).
    void ToggleFirst() {
        if (!vis_.empty()) {
            cur_ = 0;
            Toggle(vis_[0]);
        }
    }
    void ScrollToFirstChecked() {
        for (size_t i = 0; i < vis_.size(); ++i)
            if (IsChecked(vis_[i])) {
                top_ = std::clamp(static_cast<int>(i) - 1, 0, std::max(0, static_cast<int>(vis_.size()) - Rows()));
                cur_ = static_cast<int>(i);
                Refresh();
                return;
            }
    }
    std::function<void()> onChange;
    static constexpr int kRow = 24;

private:
    int Rows() const { return std::max(1, GetClientSize().y / kRow); }
    bool IsChecked(size_t i) const { return std::find(checked_.begin(), checked_.end(), items_[i].id) != checked_.end(); }
    bool Implied(size_t i) const {
        tf::Id p = items_[i].parent;
        while (p != tf::kNoId) {
            if (std::find(checked_.begin(), checked_.end(), p) != checked_.end()) return true;
            tf::Id next = tf::kNoId;
            for (auto& it : items_)
                if (it.id == p) next = it.parent;
            p = next;
        }
        return false;
    }
    void ApplyFilter() {
        vis_.clear();
        for (size_t i = 0; i < items_.size(); ++i) {
            if (filter_.empty()) { vis_.push_back(i); continue; }
            // a match shows with its parents
            wxString full = items_[i].label.Lower();
            for (tf::Id p = items_[i].parent; p != tf::kNoId;) {
                tf::Id next = tf::kNoId;
                for (auto& it : items_)
                    if (it.id == p) { full = it.label.Lower() + " " + full; next = it.parent; }
                p = next;
            }
            if (full.find(filter_) != wxString::npos) vis_.push_back(i);
        }
        // when filtering, put the direct matches (not just parents) first for Enter
        top_ = 0;
        cur_ = vis_.empty() ? -1 : 0;
        if (!filter_.empty()) {
            std::stable_sort(vis_.begin(), vis_.end(), [this](size_t a, size_t b) {
                bool ma = items_[a].label.Lower().find(filter_) != wxString::npos, mb = items_[b].label.Lower().find(filter_) != wxString::npos;
                return ma && !mb;
            });
        }
        Refresh();
    }
    void Move(int i) {
        int n = static_cast<int>(vis_.size());
        if (n == 0) return;
        cur_ = std::clamp(i, 0, n - 1);
        if (cur_ < top_) top_ = cur_;
        if (cur_ >= top_ + Rows()) top_ = cur_ - Rows() + 1;
        Refresh();
    }
    void Toggle(size_t i) {
        auto it = std::find(checked_.begin(), checked_.end(), items_[i].id);
        if (it != checked_.end()) checked_.erase(it);
        else checked_.push_back(items_[i].id);
        Refresh();
        if (onChange) onChange();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto sz = GetClientSize();
        bool focus = HasFocus() && theme::focusRings();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius, c.surface, focus ? c.accent : c.border);
        dc.SetClippingRegion(wxRect(1, 1, sz.x - 2, sz.y - 2));
        for (int r = 0; r < Rows() + 1; ++r) {
            int vi = top_ + r;
            if (vi >= static_cast<int>(vis_.size())) break;
            auto& it = items_[vis_[vi]];
            int y = r * kRow + 1;
            if (vi == cur_ && focus) dc.SetBrush(wxBrush(c.rowSelected)), dc.SetPen(*wxTRANSPARENT_PEN), dc.DrawRectangle(1, y, sz.x - 2, kRow);
            else if (vi == hover_) dc.SetBrush(wxBrush(c.rowHover)), dc.SetPen(*wxTRANSPARENT_PEN), dc.DrawRectangle(1, y, sz.x - 2, kRow);
            bool on = IsChecked(vis_[vi]);
            bool implied = !on && Implied(vis_[vi]);
            int x = 10 + it.depth * 16;
            wxRect box(x, y + (kRow - 14) / 2, 14, 14);
            if (on || implied) {
                theme::fillRoundRect(dc, box, 3, implied ? theme::blend(c.accent, c.surface, 0.55) : c.accent);
                dc.SetFont(glyph(7));
                dc.SetTextForeground(*wxWHITE);
                auto gs = dc.GetTextExtent(wxString(kCheckGlyph));
                dc.DrawText(wxString(kCheckGlyph), box.x + (14 - gs.x) / 2, box.y + (14 - gs.y) / 2);
            } else {
                theme::fillRoundRect(dc, box, 3, c.surface, c.borderStrong);
            }
            bool group = false;
            for (auto& o : items_)
                if (o.parent == it.id) { group = true; break; }
            dc.SetFont(theme::font(group && it.depth == 0 ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(implied ? c.textMuted : c.text);
            auto ts = dc.GetTextExtent(it.label);
            dc.DrawText(it.label, x + 22, y + (kRow - ts.y) / 2);
        }
        if (vis_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Nothing matches", 10, 6);
        }
        dc.DestroyClippingRegion();
        // scroll hint
        int n = static_cast<int>(vis_.size());
        if (n > Rows()) {
            double frac = static_cast<double>(Rows()) / n;
            int th = std::max(16, static_cast<int>((sz.y - 8) * frac));
            int ty = 4 + static_cast<int>((sz.y - 8 - th) * (static_cast<double>(top_) / std::max(1, n - Rows())));
            theme::fillRoundRect(dc, wxRect(sz.x - 6, ty, 3, th), 1, c.borderStrong);
        }
    }
    wxString name_, filter_;
    std::vector<Item> items_;
    std::vector<size_t> vis_;
    std::vector<tf::Id> checked_;
    int top_ = 0, cur_ = -1, hover_ = -1;
};

// ================================================================ options panel

class ReportOptions : public wxScrolledWindow {
public:
    ReportOptions(wxWindow* parent, ReportView* view, AppContext& ctx)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(kOptionsW, -1), wxVSCROLL | wxTAB_TRAVERSAL), view_(view), ctx_(ctx) {
        SetBackgroundColour(colors().appBg);
        SetScrollRate(0, 16);
        SetMinSize(wxSize(kOptionsW, -1));
        auto* s = new wxBoxSizer(wxVERTICAL);
        SetSizer(s);
    }

    void Build(const tf::ReportSpec& spec) {
        suppress_ = true;
        Freeze();
        GetSizer()->Clear(true);
        built_ = spec.kind;
        auto& c = colors();
        form_ = new FormPanel(this);
        form_->paintOver = [this](wxDC& dc) {
            // section rules
            auto& cc = colors();
            dc.SetPen(wxPen(cc.border));
            for (int y : rules_) dc.DrawLine(16, y, form_->GetClientSize().x - 16, y);
        };
        auto* v = new wxBoxSizer(wxVERTICAL);
        auto* pad = new wxBoxSizer(wxVERTICAL);
        pad->Add(v, 1, wxEXPAND | wxALL, 16);
        form_->SetSizer(pad);
        GetSizer()->Add(form_, 0, wxEXPAND | wxTOP | wxBOTTOM, 16);
        sections_.clear();
        rules_.clear();
        auto F = form_;
        bool asOf = tf::reportIsAsOf(spec.kind);
        auto section = [&](const wxString& title) {
            auto* t = new wxStaticText(F, wxID_ANY, theme::upper(title));
            t->SetFont(theme::font(Font::SmallBold));
            t->SetForegroundColour(c.textMuted);
            if (!sections_.empty()) v->AddSpacer(14);
            v->Add(t, 0, wxBOTTOM, 6);
            sections_.push_back(t);
        };
        auto label = [&](const wxString& text) {
            auto* l = F->AddLabel(text, true);
            l->SetFont(theme::font(Font::Small));
            return l;
        };
        auto check = [&](const wxString& text, bool on) {
            auto* cb = new wxCheckBox(F, wxID_ANY, text);
            cb->SetValue(on);
            cb->SetFont(theme::font(Font::Body));
            cb->SetBackgroundColour(c.surface);
            cb->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Changed(); });
            return cb;
        };
        auto picker = [&](const wxString& acc, std::vector<wxString> items, int sel) {
            auto* p = new PickerBox(F, acc);
            p->SetItems(std::move(items), sel);
            p->SetMinSize(wxSize(80, 34));
            p->onChange = [this](int) { Changed(); };
            return p;
        };
        // ---- period ----
        section(asOf ? "As of" : (spec.kind == tf::ReportKind::BudgetVsActual ? "Month" : "Period"));
        {
            std::vector<wxString> items;
            presets_.clear();
            if (asOf) {
                for (auto p : tf::asOfPresets()) {
                    items.push_back(tf::asOfPresetLabel(p));
                    presets_.push_back(p);
                }
            } else if (spec.kind == tf::ReportKind::BudgetVsActual) {
                for (auto p : {tf::PeriodPreset::ThisMonth, tf::PeriodPreset::LastMonth, tf::PeriodPreset::Custom}) {
                    items.push_back(p == tf::PeriodPreset::Custom ? "Another month" : tf::periodPresetLabel(p));
                    presets_.push_back(p);
                }
            } else {
                for (int i = 0; i < tf::kPeriodPresetCount; ++i) {
                    items.push_back(tf::periodPresetLabel(static_cast<tf::PeriodPreset>(i)));
                    presets_.push_back(static_cast<tf::PeriodPreset>(i));
                }
            }
            int sel = 0;
            for (size_t i = 0; i < presets_.size(); ++i)
                if (presets_[i] == spec.period) sel = static_cast<int>(i);
            period_ = picker(asOf ? "As of" : "Period", items, sel);
            period_->onChange = [this](int) {
                if (suppress_) return;
                auto s = view_->Spec();
                s.period = presets_[std::max(0, period_->Selection())];
                if (s.period == tf::PeriodPreset::Custom) {
                    auto [f, t] = tf::resolvePeriod(*ctx_.ledger, view_->Spec(), view_->Today());
                    s.from = f;
                    s.to = t;
                }
                view_->SetSpec(s);
                SyncDates(s);
            };
            v->Add(period_, 0, wxEXPAND);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            if (asOf || spec.kind == tf::ReportKind::BudgetVsActual) {
                row->Add(label(asOf ? "Date" : "Any day in"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
                from_ = nullptr;
                to_ = F->AddText({}, 0, "mm/dd/yyyy");
                nameIt(to_, asOf ? "As of date" : "Month");
                row->Add(to_, 1, wxALL, FormPanel::kFieldPad);
                DateField::Attach(to_, ctx_, wxSize(FormPanel::kFieldPad, FormPanel::kFieldPad));
            } else {
                from_ = F->AddText({}, 0, "mm/dd/yyyy");
                nameIt(from_, "From date");
                to_ = F->AddText({}, 0, "mm/dd/yyyy");
                nameIt(to_, "To date");
                row->Add(from_, 1, wxALL, FormPanel::kFieldPad);
                row->Add(label(wxString(L"\x2013")), 0, wxALIGN_CENTER_VERTICAL);
                row->Add(to_, 1, wxALL, FormPanel::kFieldPad);
                from_->SetMinSize(wxSize(78, -1));
                to_->SetMinSize(wxSize(78, -1));
                DateField::Attach(from_, ctx_, wxSize(FormPanel::kFieldPad, FormPanel::kFieldPad));
                DateField::Attach(to_, ctx_, wxSize(FormPanel::kFieldPad, FormPanel::kFieldPad));
            }
            v->Add(row, 0, wxEXPAND | wxTOP, 4);
            for (auto* t : {from_, to_})
                if (t) t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { DatesTyped(); });
        }
        compare_ = nullptr;
        compareDate_ = nullptr;
        columns_ = nullptr;
        depth_ = nullptr;
        showZero_ = nullptr;
        budget_ = nullptr;
        group_ = sort_ = nullptr;
        subtotals_ = desc_ = running_ = splits_ = nullptr;
        cats_ = accts_ = nullptr;
        catFilter_ = payees_ = text_ = amtMin_ = amtMax_ = nullptr;
        stU_ = stC_ = stR_ = nullptr;
        auto k = spec.kind;
        // ---- compare / columns ----
        if (k == tf::ReportKind::IncomeStatement || k == tf::ReportKind::BalanceSheet) {
            section("Compare");
            std::vector<wxString> items;
            int n = k == tf::ReportKind::BalanceSheet ? 4 : 3;
            for (int i = 0; i < n; ++i) items.push_back(tf::compareModeLabel(static_cast<tf::CompareMode>(i), k == tf::ReportKind::BalanceSheet));
            compare_ = picker("Compare with", items, std::min(static_cast<int>(spec.compare), n - 1));
            v->Add(compare_, 0, wxEXPAND);
            if (k == tf::ReportKind::BalanceSheet) {
                auto* row = new wxBoxSizer(wxHORIZONTAL);
                row->Add(label("Other date"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
                compareDate_ = F->AddText(spec.compareDate.valid() ? theme::date(spec.compareDate) : wxString(), 0, "mm/dd/yyyy");
                nameIt(compareDate_, "Compare date");
                row->Add(compareDate_, 1, wxALL, FormPanel::kFieldPad);
                DateField::Attach(compareDate_, ctx_, wxSize(FormPanel::kFieldPad, FormPanel::kFieldPad));
                compareDate_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Changed(); });
                v->Add(row, 0, wxEXPAND | wxTOP, 4);
            }
            if (k == tf::ReportKind::IncomeStatement) {
                v->AddSpacer(10);
                v->Add(label("Columns"), 0, wxBOTTOM, 4);
                columns_ = picker("Columns", {tf::columnModeLabel(tf::ColumnMode::Total), tf::columnModeLabel(tf::ColumnMode::Months), tf::columnModeLabel(tf::ColumnMode::Quarters)},
                                  static_cast<int>(spec.columns));
                v->Add(columns_, 0, wxEXPAND);
            }
        }
        if (k == tf::ReportKind::BudgetVsActual) {
            section("Budget");
            auto all = tf::listBudgets(*ctx_.ledger);
            std::vector<wxString> items;
            budgetIds_.clear();
            int sel = 0;
            tf::Id cur = spec.budgetId != tf::kNoId ? spec.budgetId : tf::defaultBudget(*ctx_.ledger);
            for (auto& b : all) {
                if (b.id == cur) sel = static_cast<int>(items.size());
                items.push_back(theme::u8(b.name) + (b.id == tf::defaultBudget(*ctx_.ledger) ? "  (default)" : ""));
                budgetIds_.push_back(b.id);
            }
            budget_ = picker("Budget", items, sel);
            v->Add(budget_, 0, wxEXPAND);
        }
        // ---- transaction report ----
        if (k == tf::ReportKind::Transactions) {
            section("Group and sort");
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            std::vector<wxString> groups;
            for (int i = 0; i <= 5; ++i) groups.push_back(tf::groupByLabel(static_cast<tf::GroupBy>(i)));
            auto* gcol = new wxBoxSizer(wxVERTICAL);
            gcol->Add(label("Group by"), 0, wxBOTTOM, 4);
            group_ = picker("Group by", groups, static_cast<int>(spec.groupBy));
            gcol->Add(group_, 0, wxEXPAND);
            row->Add(gcol, 1, wxRIGHT, 8);
            auto* scol = new wxBoxSizer(wxVERTICAL);
            scol->Add(label("Sort by"), 0, wxBOTTOM, 4);
            std::vector<wxString> sorts;
            for (int i = 0; i <= 4; ++i) sorts.push_back(tf::sortByLabel(static_cast<tf::SortBy>(i)));
            sort_ = picker("Sort by", sorts, static_cast<int>(spec.sortBy));
            scol->Add(sort_, 0, wxEXPAND);
            row->Add(scol, 1);
            v->Add(row, 0, wxEXPAND);
            auto* grid = new wxFlexGridSizer(2, 4, 12);
            subtotals_ = check("&Subtotals", spec.subtotals);
            desc_ = check("&Newest / largest first", spec.sortDesc);
            running_ = check("&Running total", spec.runningTotal);
            splits_ = check("Show s&plits", spec.showSplits);
            grid->Add(subtotals_);
            grid->Add(desc_);
            grid->Add(running_);
            grid->Add(splits_);
            v->Add(grid, 0, wxTOP, 10);

            section("Categories");
            catFilter_ = F->AddText({}, 0, L"Type to find a category, Enter ticks it");
            nameIt(catFilter_, "Find a category");
            v->Add(catFilter_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
            cats_ = new CheckList(F, "Categories", 8);
            cats_->SetItems(TreeItems({tf::AccountType::Income, tf::AccountType::Expense}));
            cats_->SetChecked(spec.categories);
            cats_->onChange = [this] { Changed(); };
            v->Add(cats_, 0, wxEXPAND | wxTOP, 4);
            catFilter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { cats_->SetFilter(catFilter_->GetValue()); });
            catFilter_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
                if (e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) {
                    cats_->ToggleFirst();
                    catFilter_->SelectAll();
                    return;
                }
                if (e.GetKeyCode() == WXK_DOWN) { cats_->SetFocus(); return; }
                e.Skip();
            });
            catNote_ = F->AddNote(CatNote(spec), c.textMuted);
            v->Add(catNote_, 0, wxTOP, 4);
        }
        if (k == tf::ReportKind::Transactions || k == tf::ReportKind::CashFlow || k == tf::ReportKind::AverageBalance) {
            section("Accounts");
            accts_ = new CheckList(F, "Accounts", k == tf::ReportKind::Transactions ? 5 : 7);
            accts_->SetItems(TreeItems({tf::AccountType::Asset, tf::AccountType::Liability}));
            accts_->SetChecked(spec.accounts);
            accts_->onChange = [this] { Changed(); };
            v->Add(accts_, 0, wxEXPAND);
            auto* note = F->AddNote(k == tf::ReportKind::Transactions ? "None ticked: every account" : "None ticked: bank, cash and card accounts", c.textMuted);
            v->Add(note, 0, wxTOP, 4);
        }
        if (k == tf::ReportKind::Transactions) {
            section("Filter");
            v->Add(label("Payees (comma between them)"), 0, wxBOTTOM, 2);
            wxString p;
            for (auto& s : spec.payees) p += (p.empty() ? "" : ", ") + theme::u8(s);
            payees_ = F->AddText(p, 0, L"e.g. Safeway, Trader Joe’s");
            nameIt(payees_, "Payees");
            v->Add(payees_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
            v->Add(label("Payee, memo or number contains"), 0, wxTOP | wxBOTTOM, 2);
            text_ = F->AddText(theme::u8(spec.text), 0, "Any text");
            nameIt(text_, "Text contains");
            v->Add(text_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
            v->Add(label("Amount between"), 0, wxTOP | wxBOTTOM, 2);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            amtMin_ = F->AddText(spec.amountMin ? theme::money(*spec.amountMin) : wxString(), wxTE_RIGHT, "0.00");
            nameIt(amtMin_, "Smallest amount");
            amtMax_ = F->AddText(spec.amountMax ? theme::money(*spec.amountMax) : wxString(), wxTE_RIGHT, "any");
            nameIt(amtMax_, "Largest amount");
            row->Add(amtMin_, 1, wxALL, FormPanel::kFieldPad);
            row->Add(label("and"), 0, wxALIGN_CENTER_VERTICAL);
            row->Add(amtMax_, 1, wxALL, FormPanel::kFieldPad);
            v->Add(row, 0, wxEXPAND);
            v->Add(label("Status (none ticked: any)"), 0, wxTOP | wxBOTTOM, 4);
            auto* st = new wxBoxSizer(wxHORIZONTAL);
            stU_ = check("Uncleared", spec.uncleared);
            stC_ = check("Cleared", spec.cleared);
            stR_ = check("Reconciled", spec.reconciled);
            st->Add(stU_, 0, wxRIGHT, 10);
            st->Add(stC_, 0, wxRIGHT, 10);
            st->Add(stR_, 0);
            v->Add(st, 0);
            for (auto* t : {payees_, text_, amtMin_, amtMax_}) t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Changed(); });
        }
        // ---- detail ----
        bool tree = k == tf::ReportKind::IncomeStatement || k == tf::ReportKind::BalanceSheet || k == tf::ReportKind::AccountSummary ||
                    k == tf::ReportKind::ExpenseDonut || k == tf::ReportKind::BudgetVsActual;
        bool zero = tree || k == tf::ReportKind::TrialBalance || k == tf::ReportKind::Portfolio || k == tf::ReportKind::AverageBalance;
        if (tree || zero) {
            section("Detail");
            if (tree) {
                depth_ = picker("Account levels", {"Every level", "Top level only", "Two levels"}, std::min(spec.depth, 2));
                v->Add(depth_, 0, wxEXPAND | wxBOTTOM, 8);
            }
            if (zero) {
                showZero_ = check("Show rows with &zero", spec.showZero);
                v->Add(showZero_, 0);
            }
        }
        auto* reset = new FlatButton(F, "Reset options", ButtonStyle::Ghost);
        reset->SetToolTip("Back to this report's standard options");
        // after the click returns: Build destroys this button along with the rest of the form
        reset->onClick = [this] {
            CallAfter([this] {
                auto s = tf::defaultReportSpec(view_->Spec().kind);
                view_->SetSpec(s);
                Build(s);
            });
        };
        v->AddSpacer(12);
        v->Add(reset, 0);
        SyncDates(spec);
        if (cats_) cats_->ScrollToFirstChecked();
        GetSizer()->Layout();
        FitInside();
        Layout();
        Thaw();
        suppress_ = false;
        // section rules (between sections) once laid out
        CallAfter([this] {
            if (!form_) return;
            rules_.clear();
            for (size_t i = 1; i < sections_.size(); ++i) rules_.push_back(sections_[i]->GetPosition().y - 8);
            form_->Refresh();
        });
    }
    tf::ReportKind Built() const { return built_; }

    // keeps the date boxes in step with the spec (after a preset change, a reload)
    void SyncDates(const tf::ReportSpec& s) {
        auto [f, t] = tf::resolvePeriod(*ctx_.ledger, s, view_->Today());
        bool keep = suppress_;
        suppress_ = true;
        if (from_ && !from_->HasFocus()) from_->ChangeValue(theme::date(f));
        if (to_ && !to_->HasFocus()) to_->ChangeValue(theme::date(t));
        int sel = 0;
        for (size_t i = 0; i < presets_.size(); ++i)
            if (presets_[i] == s.period) sel = static_cast<int>(i);
        if (period_ && period_->Selection() != sel) period_->SetSelection(sel);
        suppress_ = keep;
    }
    wxWindow* FirstField() const { return period_; }
    CheckList* Categories() const { return cats_; }

private:
    std::vector<CheckList::Item> TreeItems(std::initializer_list<tf::AccountType> types) {
        std::vector<CheckList::Item> out;
        auto& L = *ctx_.ledger;
        for (auto ty : types) {
            tf::Id root = tf::kNoId;
            for (auto& a : L.accounts())
                if (a.parentId == tf::kNoId && a.type == ty) root = a.id;
            std::function<void(tf::Id, int)> walk = [&](tf::Id p, int d) {
                for (auto* a : L.children(p)) {
                    if (a->hidden && L.splitCount(a->id) == 0) continue;
                    if (tf::isSecurityAccount(*a)) continue;
                    out.push_back({a->id, theme::u8(a->name), d, p == root ? tf::kNoId : p});
                    walk(a->id, d + 1);
                }
            };
            // children() follows the book's display order
            walk(root, 0);
        }
        return out;
    }
    wxString CatNote(const tf::ReportSpec& s) const {
        if (s.categories.empty()) return "None ticked: every account's transactions";
        wxString n;
        for (auto id : s.categories)
            if (auto* a = ctx_.ledger->account(id)) n += (n.empty() ? "" : ", ") + theme::u8(a->name);
        return wxString::Format("%d ticked: ", static_cast<int>(s.categories.size())) + n;
    }
    void DatesTyped() {
        if (suppress_) return;
        auto s = view_->Spec();
        auto pf = from_ ? tf::Date::parse(theme::s8(from_->GetValue())) : std::nullopt;
        auto pt = tf::Date::parse(theme::s8(to_->GetValue()));
        if ((from_ && !pf) || !pt) return;
        auto [f, t] = tf::resolvePeriod(*ctx_.ledger, s, view_->Today());
        tf::Date nf = pf ? *pf : f, nt = *pt;
        if (s.kind == tf::ReportKind::BudgetVsActual) {
            nf = nt.firstOfMonth();
            nt = nt.lastOfMonth();
        }
        if (nf == f && nt == t) return;
        s.period = tf::PeriodPreset::Custom;
        s.from = nf;
        s.to = nt;
        bool keep = suppress_;
        suppress_ = true;
        int sel = 0;
        for (size_t i = 0; i < presets_.size(); ++i)
            if (presets_[i] == tf::PeriodPreset::Custom) sel = static_cast<int>(i);
        period_->SetSelection(sel);
        suppress_ = keep;
        view_->SetSpec(s);
    }
    void Changed() {
        if (suppress_) return;
        auto s = view_->Spec();
        if (compare_) s.compare = static_cast<tf::CompareMode>(std::max(0, compare_->Selection()));
        if (compareDate_) {
            auto d = tf::Date::parse(theme::s8(compareDate_->GetValue()));
            if (d) s.compareDate = *d;
            if (d && s.compare != tf::CompareMode::CustomDate && compareDate_->HasFocus()) {
                s.compare = tf::CompareMode::CustomDate;
                suppress_ = true;
                compare_->SetSelection(3);
                suppress_ = false;
            }
        }
        if (columns_) {
            s.columns = static_cast<tf::ColumnMode>(std::max(0, columns_->Selection()));
            if (compare_) compare_->Enable(s.columns == tf::ColumnMode::Total);
        }
        if (depth_) s.depth = std::max(0, depth_->Selection());
        if (showZero_) s.showZero = showZero_->GetValue();
        if (budget_ && budget_->Selection() >= 0 && budget_->Selection() < static_cast<int>(budgetIds_.size())) s.budgetId = budgetIds_[budget_->Selection()];
        if (group_) s.groupBy = static_cast<tf::GroupBy>(std::max(0, group_->Selection()));
        if (sort_) s.sortBy = static_cast<tf::SortBy>(std::max(0, sort_->Selection()));
        if (subtotals_) s.subtotals = subtotals_->GetValue();
        if (desc_) s.sortDesc = desc_->GetValue();
        if (running_) s.runningTotal = running_->GetValue();
        if (splits_) s.showSplits = splits_->GetValue();
        if (cats_) s.categories = cats_->Checked();
        if (accts_) s.accounts = accts_->Checked();
        if (payees_) {
            s.payees.clear();
            wxString all = payees_->GetValue();
            wxStringTokenizer tok(all, ",;");
            while (tok.HasMoreTokens()) {
                wxString p = tok.GetNextToken().Strip(wxString::both);
                if (!p.empty()) s.payees.push_back(theme::s8(p));
            }
        }
        if (text_) s.text = theme::s8(text_->GetValue());
        if (amtMin_) {
            auto m = tf::Money::parse(theme::s8(amtMin_->GetValue()));
            form_->SetError(amtMin_, !amtMin_->GetValue().Strip(wxString::both).empty() && !m);
            s.amountMin = amtMin_->GetValue().Strip(wxString::both).empty() || !m ? std::nullopt : std::optional<tf::Money>(m->abs());
        }
        if (amtMax_) {
            auto m = tf::Money::parse(theme::s8(amtMax_->GetValue()));
            form_->SetError(amtMax_, !amtMax_->GetValue().Strip(wxString::both).empty() && !m);
            s.amountMax = amtMax_->GetValue().Strip(wxString::both).empty() || !m ? std::nullopt : std::optional<tf::Money>(m->abs());
        }
        if (stU_) {
            s.uncleared = stU_->GetValue();
            s.cleared = stC_->GetValue();
            s.reconciled = stR_->GetValue();
        }
        if (catNote_ && cats_) {
            catNote_->SetLabel(CatNote(s));
        }
        view_->SetSpec(s);
    }

    ReportView* view_;
    AppContext& ctx_;
    tf::ReportKind built_ = tf::ReportKind::IncomeStatement;
    bool suppress_ = false;
    FormPanel* form_ = nullptr;
    std::vector<wxStaticText*> sections_;
    std::vector<int> rules_;
    std::vector<tf::PeriodPreset> presets_;
    std::vector<tf::Id> budgetIds_;
    PickerBox* period_ = nullptr;
    wxTextCtrl *from_ = nullptr, *to_ = nullptr, *compareDate_ = nullptr;
    PickerBox *compare_ = nullptr, *columns_ = nullptr, *depth_ = nullptr, *budget_ = nullptr, *group_ = nullptr, *sort_ = nullptr;
    wxCheckBox *showZero_ = nullptr, *subtotals_ = nullptr, *desc_ = nullptr, *running_ = nullptr, *splits_ = nullptr;
    wxCheckBox *stU_ = nullptr, *stC_ = nullptr, *stR_ = nullptr;
    CheckList *cats_ = nullptr, *accts_ = nullptr;
    wxTextCtrl *catFilter_ = nullptr, *payees_ = nullptr, *text_ = nullptr, *amtMin_ = nullptr, *amtMax_ = nullptr;
    wxStaticText* catNote_ = nullptr;
};

// ================================================================ the report canvas

class ReportCanvas : public wxScrolledCanvas {
public:
    ReportCanvas(wxWindow* parent, ReportView* view)
        : wxScrolledCanvas(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kStep);
        Bind(wxEVT_PAINT, &ReportCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            Relayout();
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_MOTION, &ReportCanvas::OnMotion, this);
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            hover_ = Hit();
            Refresh();
        });
        Bind(wxEVT_LEFT_DOWN, &ReportCanvas::OnClick, this);
        Bind(wxEVT_KEY_DOWN, &ReportCanvas::OnKey, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_SCROLLWIN_THUMBTRACK, [this](wxScrollWinEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            const auto& t = view_->Table();
            if (id == 0) return theme::u8(t.title) + ", " + theme::u8(t.period);
            int vi = id - 1;
            if (vi < 0 || vi >= static_cast<int>(vis_.size())) return wxString();
            return RowText(vis_[vi]);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->count = [this] { return static_cast<int>(vis_.size()); };
        acc->state = [this](int id) {
            long s = 0;
            if (id > 0) {
                s |= wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
                if (id - 1 == cur_) s |= wxACC_STATE_SYSTEM_SELECTED | wxACC_STATE_SYSTEM_FOCUSED;
                const auto& t = view_->Table();
                if (id - 1 < static_cast<int>(vis_.size())) {
                    auto& r = t.rows[vis_[id - 1]];
                    if (r.hasChildren) s |= collapsed_.count(vis_[id - 1]) ? wxACC_STATE_SYSTEM_COLLAPSED : wxACC_STATE_SYSTEM_EXPANDED;
                }
            }
            return s;
        };
        acc->rect = [this](int id) {
            int vi = id - 1;
            if (vi < 0 || vi >= static_cast<int>(vis_.size())) return wxRect();
            return wxRect(table_.x, rowY_[vi] - ScrollY(), table_.width, rowH_[vi]);
        };
        acc->action = [this](int id) {
            int vi = id - 1;
            if (vi < 0 || vi >= static_cast<int>(vis_.size())) return;
            cur_ = vi;
            curCol_ = FirstDrillCol(vis_[vi], -1, +1);
            DrillCurrent();
        };
        acc->actionName = [](int) { return wxString("Show transactions"); };
        acc->focusedChild = [this] { return cur_ + 1; };
        SetAccessible(acc);
    }

    void SetTable() {
        collapsed_.clear();
        cur_ = -1;
        curCol_ = -1;
        hover_ = Hit();
        Relayout();
        Scroll(0, 0);
        Refresh();
    }
    void Refreshed() {
        // same report, new figures (options changed): keep folds of groups that still exist
        std::set<int> keep;
        auto& rows = view_->Table().rows;
        for (int r : collapsed_)
            if (r < static_cast<int>(rows.size()) && rows[r].hasChildren) keep.insert(r);
        collapsed_ = keep;
        if (cur_ >= 0) cur_ = std::min(cur_, static_cast<int>(rows.size()) - 1);
        hover_ = Hit();
        Relayout();
        Refresh();
    }
    void FocusTable() {
        SetFocus();
        if (cur_ < 0 && !vis_.empty()) {
            cur_ = 0;
            curCol_ = FirstDrillCol(vis_[0], -1, +1);
        }
        Refresh();
    }

private:
    static constexpr int kStep = 20;
    static constexpr int kGutter = 24;
    struct Hit {
        enum Kind { None, Cell, Kpi, Chart, Fold } kind = None;
        int a = -1, b = -1;  // row/col, kpi index, chart index
        bool operator==(const Hit& o) const { return kind == o.kind && a == o.a && b == o.b; }
    };

    int ScrollY() const { return GetViewStart().y * kStep; }

    int RowHeight(const tf::ReportRow& r) const {
        switch (r.kind) {
            case tf::RowKind::Section: return 38;
            case tf::RowKind::Group: return 30;
            case tf::RowKind::Detail: return 28;
            case tf::RowKind::Split: return 24;
            case tf::RowKind::Subtotal: return 32;
            case tf::RowKind::Total: return 38;
            case tf::RowKind::Check: return 30;
            case tf::RowKind::Note: return 24;
        }
        return 28;
    }

    bool Hidden(int r) const {
        auto& rows = view_->Table().rows;
        int p = rows[r].parent;
        while (p >= 0) {
            if (collapsed_.count(p)) return true;
            p = rows[p].parent;
        }
        return false;
    }

    void Relayout() {
        const auto& t = view_->Table();
        auto sz = GetClientSize();
        int W = std::max(300, sz.x - kGutter);
        int y = 16;
        kpiRect_ = chartRect_ = wxRect();
        if (!t.kpis.empty()) {
            kpiRect_ = wxRect(0, y, W, 92);
            y += 92 + 14;
        }
        if (t.chart.kind != tf::ReportChart::None && !t.chart.labels.empty()) {
            int h = t.chart.kind == tf::ReportChart::Donut ? 250 : 236;
            chartRect_ = wxRect(0, y, W, h);
            y += h + 14;
        }
        // columns
        bool band = false;
        for (auto& c : t.columns) band |= !c.band.empty();
        headH_ = band ? 58 : 36;
        vis_.clear();
        rowY_.clear();
        rowH_.clear();
        int ry = y + headH_ + 4;
        for (int i = 0; i < static_cast<int>(t.rows.size()); ++i) {
            if (Hidden(i)) continue;
            vis_.push_back(i);
            rowY_.push_back(ry);
            int h = RowHeight(t.rows[i]);
            if (t.rows[i].kind == tf::RowKind::Section && vis_.size() == 1) h -= 8;
            rowH_.push_back(h);
            ry += h;
        }
        int notesH = static_cast<int>(t.notes.size()) * 20 + (t.notes.empty() ? 0 : 10);
        if (t.rows.empty()) ry += 60;
        table_ = wxRect(0, y, W, ry - y + 12 + notesH);
        LayoutColumns(W - 40);
        SetVirtualSize(sz.x, table_.GetBottom() + 24);
        if (cur_ >= static_cast<int>(vis_.size())) cur_ = static_cast<int>(vis_.size()) - 1;
    }

    void LayoutColumns(int avail) {
        const auto& t = view_->Table();
        size_t n = t.columns.size();
        colX_.assign(n, 0);
        colW_.assign(n, 0);
        if (n == 0) return;
        wxClientDC dc(this);
        std::vector<int> nat(n, 0), minW(n, 0);
        dc.SetFont(theme::font(Font::SmallBold));
        for (size_t c = 0; c < n; ++c) nat[c] = dc.GetTextExtent(theme::u8(t.columns[c].title)).x;
        dc.SetFont(theme::font(Font::Body));
        int charW = dc.GetTextExtent("0").x;
        size_t limit = std::min<size_t>(t.rows.size(), 1500);
        std::vector<bool> used(n, false);
        used[0] = true;
        int indent0 = 18;
        for (size_t r = 0; r < limit; ++r) {
            auto& row = t.rows[r];
            for (size_t c = 0; c < n && c < row.cells.size(); ++c) {
                if (row.cells[c].kind == tf::CellKind::Empty) continue;
                bool label = row.kind == tf::RowKind::Section || row.kind == tf::RowKind::Check || row.kind == tf::RowKind::Note ||
                             ((row.kind == tf::RowKind::Total || row.kind == tf::RowKind::Subtotal) && !numericKind(row.cells[c].kind));
                if (!label && !cellText(t.columns[c], row.cells[c]).empty()) used[c] = true;
                // "Total for September 2026" in a date column runs over the empty columns beside it
                if (c == 0 && t.columns[0].kind == tf::CellKind::Date && label) continue;
                if (c == 0 && (row.kind == tf::RowKind::Section || row.kind == tf::RowKind::Check || row.kind == tf::RowKind::Note)) continue;
                if (label && c > 0) continue;  // "12 transactions" on a total runs over empty neighbours
                int w = dc.GetTextExtent(cellText(t.columns[c], row.cells[c])).x;
                if (c == 0) {
                    w += row.depth * 18 + 18;
                    if (row.kind != tf::RowKind::Total && row.kind != tf::RowKind::Subtotal) indent0 = std::max(indent0, row.depth * 18 + 18);
                }
                if (row.kind == tf::RowKind::Total || row.kind == tf::RowKind::Subtotal || row.kind == tf::RowKind::Group) w += w / 12;
                nat[c] = std::max(nat[c], w);
            }
        }
        std::vector<int> content = nat;
        int total = 0;
        auto measure = [&](bool tight) {
            total = 0;
            for (size_t c = 0; c < n; ++c) {
                bool fixed = numericKind(t.columns[c].kind) || t.columns[c].kind == tf::CellKind::Date;
                if (!used[c] && c > 0) {
                    nat[c] = minW[c] = 0;  // nothing in this column for these options
                    continue;
                }
                // tight: numbers take only what they show, with less air between columns
                int floorChars = tight && numericKind(t.columns[c].kind) ? 0 : t.columns[c].minChars * charW;
                int pad = tight && numericKind(t.columns[c].kind) ? 16 : 24;
                nat[c] = content[c];
                minW[c] = std::max(floorChars, fixed ? nat[c] : std::min(nat[c], 60));
                if (c == 0 && !fixed) minW[c] = std::max(minW[c], std::min(content[c], indent0 + 16 * charW));
                if (c == 0 && fixed) minW[c] = std::max(minW[c], nat[c]);
                nat[c] = std::max(nat[c], floorChars);
                nat[c] += pad;
                minW[c] += pad;
                total += nat[c];
            }
        };
        measure(false);
        if (total > avail) measure(true);
        std::vector<int> w = nat;
        int nWide = 0;
        for (size_t c = 0; c < n; ++c) nWide += t.columns[c].wide && w[c] > 0 ? 1 : 0;
        if (total < avail) {
            int extra = avail - total;
            if (nWide == 0) w[0] += extra;
            else {
                int first = -1;
                for (size_t c = 0; c < n; ++c)
                    if (t.columns[c].wide && w[c] > 0) {
                        int add = extra / nWide;
                        if (first < 0) { first = static_cast<int>(c); add += extra % nWide; }
                        w[c] += add;
                    }
            }
        } else if (total > avail) {
            int over = total - avail;
            // shrink text columns (wide first) towards their minimum
            for (int pass = 0; pass < 2 && over > 0; ++pass)
                for (size_t c = 0; c < n && over > 0; ++c) {
                    if (numericKind(t.columns[c].kind) || t.columns[c].kind == tf::CellKind::Date) continue;
                    if (pass == 0 && !t.columns[c].wide) continue;
                    int can = w[c] - minW[c];
                    int take = std::min(can, over);
                    w[c] -= take;
                    over -= take;
                }
            // still too wide: text columns give up more (they are cut with an ellipsis)
            for (size_t c = 0; c < n && over > 0; ++c) {
                if (numericKind(t.columns[c].kind) || w[c] == 0) continue;
                int floor = t.columns[c].kind == tf::CellKind::Date ? w[c] : c == 0 ? std::min(w[c], indent0 + 12 * charW) : std::max(48, charW * 6);
                int take = std::min(std::max(0, w[c] - floor), over);
                w[c] -= take;
                over -= take;
            }
        }
        int x = 20;
        for (size_t c = 0; c < n; ++c) {
            colX_[c] = x;
            colW_[c] = w[c];
            x += w[c];
        }
    }

    // the row's drillable column nearest `from` in direction dir
    int FirstDrillCol(int row, int from, int dir) const {
        const auto& t = view_->Table();
        auto& cells = t.rows[row].cells;
        int n = static_cast<int>(cells.size());
        if (dir > 0) {
            for (int c = std::max(0, from + 1); c < n; ++c)
                if (cells[c].drill >= 0) return c;
        } else {
            for (int c = std::min(n - 1, from - 1); c >= 0; --c)
                if (cells[c].drill >= 0) return c;
        }
        return -1;
    }

    wxString RowText(int r) const {
        const auto& t = view_->Table();
        auto& row = t.rows[r];
        wxString s;
        for (size_t c = 0; c < row.cells.size() && c < t.columns.size(); ++c) {
            wxString v = cellText(t.columns[c], row.cells[c]);
            if (v.empty()) continue;
            if (!s.empty()) s += ", ";
            if (c > 0 && numericKind(t.columns[c].kind)) s += theme::u8(t.columns[c].band.empty() ? "" : t.columns[c].band + " ") + theme::u8(t.columns[c].title) + " ";
            s += v;
        }
        return s;
    }

    Hit HitAt(wxPoint p) const {
        Hit h;
        const auto& t = view_->Table();
        int y = p.y + ScrollY();
        wxPoint cp(p.x, y);
        if (kpiRect_.Contains(cp)) {
            for (size_t i = 0; i < kpiHits_.size(); ++i)
                if (kpiHits_[i].Contains(cp) && t.kpis[i].drill >= 0) return Hit{Hit::Kpi, static_cast<int>(i), -1};
            return h;
        }
        if (chartRect_.Contains(cp)) {
            if (t.chart.kind == tf::ReportChart::Donut) {
                int i = rdraw::donutHit(donutC_.x, donutC_.y, donutR_, donutT_, t.chart.values.empty() ? std::vector<tf::Money>{} : t.chart.values[0], cp);
                if (i < 0)
                    for (size_t k = 0; k < legendHits_.size(); ++k)
                        if (legendHits_[k].Contains(cp)) i = static_cast<int>(k);
                if (i >= 0 && i < static_cast<int>(t.chart.drills.size()) && t.chart.drills[i] >= 0) return Hit{Hit::Chart, i, -1};
                return h;
            }
            for (size_t i = 0; i < chartHits_.size(); ++i)
                if (chartHits_[i].Contains(cp) && i < t.chart.drills.size() && t.chart.drills[i] >= 0) return Hit{Hit::Chart, static_cast<int>(i), -1};
            return h;
        }
        if (!table_.Contains(cp)) return h;
        auto it = std::upper_bound(rowY_.begin(), rowY_.end(), y);
        if (it == rowY_.begin()) return h;
        int vi = static_cast<int>(it - rowY_.begin()) - 1;
        if (y >= rowY_[vi] + rowH_[vi]) return h;
        int r = vis_[vi];
        auto& row = t.rows[r];
        if (row.hasChildren && p.x < colX_[0] + row.depth * 18 + 22 + 140 && p.x >= colX_[0]) {
            // the label of a foldable row folds it
            if (p.x < colX_[0] + colW_[0]) return Hit{Hit::Fold, vi, 0};
        }
        for (size_t c = 0; c < colX_.size(); ++c) {
            if (p.x < colX_[c] || p.x >= colX_[c] + colW_[c]) continue;
            if (c < row.cells.size() && row.cells[c].drill >= 0) return Hit{Hit::Cell, vi, static_cast<int>(c)};
            return Hit{Hit::None, vi, -1};
        }
        return Hit{Hit::None, vi, -1};
    }

    void OnMotion(wxMouseEvent& e) {
        Hit h = HitAt(e.GetPosition());
        SetCursor(h.kind == Hit::None ? wxNullCursor : wxCursor(wxCURSOR_HAND));
        if (!(h == hover_)) {
            hover_ = h;
            Refresh();
        }
        if (h.kind == Hit::Cell) {
            wxString tip = "Show the transactions behind this figure";
            if (GetToolTipText() != tip) SetToolTip(tip);
        } else if (h.kind == Hit::Fold) {
            SetToolTip("Fold or unfold");
        } else {
            UnsetToolTip();
        }
    }

    void OnClick(wxMouseEvent& e) {
        SetFocus();
        Hit h = HitAt(e.GetPosition());
        const auto& t = view_->Table();
        switch (h.kind) {
            case Hit::Cell:
                cur_ = h.a;
                curCol_ = h.b;
                Refresh();
                view_->Drill(t.rows[vis_[h.a]].cells[h.b].drill, t.rows[vis_[h.a]].cells[h.b].money);
                break;
            case Hit::Fold: Fold(h.a); break;
            case Hit::Kpi: view_->Drill(t.kpis[h.a].drill, t.kpis[h.a].value); break;
            case Hit::Chart: {
                size_t nl = t.chart.labels.size();
                tf::Money v;
                if (nl) {
                    size_t s = h.a / nl, i = h.a % nl;
                    if (s < t.chart.values.size() && i < t.chart.values[s].size()) v = t.chart.values[s][i];
                }
                view_->Drill(t.chart.drills[h.a], v);
                break;
            }
            default:
                if (h.a >= 0) {
                    cur_ = h.a;
                    curCol_ = FirstDrillCol(vis_[h.a], -1, +1);
                    Refresh();
                }
        }
    }

    void Fold(int vi) {
        if (vi < 0 || vi >= static_cast<int>(vis_.size())) return;
        int r = vis_[vi];
        if (!view_->Table().rows[r].hasChildren) return;
        if (collapsed_.count(r)) collapsed_.erase(r);
        else collapsed_.insert(r);
        Relayout();
        for (size_t i = 0; i < vis_.size(); ++i)
            if (vis_[i] == r) cur_ = static_cast<int>(i);
        Refresh();
    }

    void DrillCurrent() {
        if (cur_ < 0 || cur_ >= static_cast<int>(vis_.size())) return;
        auto& row = view_->Table().rows[vis_[cur_]];
        if (curCol_ < 0) curCol_ = FirstDrillCol(vis_[cur_], -1, +1);
        if (curCol_ >= 0 && curCol_ < static_cast<int>(row.cells.size()) && row.cells[curCol_].drill >= 0)
            view_->Drill(row.cells[curCol_].drill, row.cells[curCol_].money);
        else if (row.txnId != tf::kNoId)
            view_->OpenTransaction(row.txnId, row.accountId);
    }

    void EnsureVisible() {
        if (cur_ < 0) return;
        int top = ScrollY(), h = GetClientSize().y;
        int y = rowY_[cur_], rh = rowH_[cur_];
        if (y - headH_ - 8 < top) Scroll(0, std::max(0, (y - headH_ - 8) / kStep));
        else if (y + rh > top + h) Scroll(0, (y + rh - h + kStep - 1) / kStep);
    }

    void OnKey(wxKeyEvent& e) {
        int n = static_cast<int>(vis_.size());
        int k = e.GetKeyCode();
        if (n == 0) { e.Skip(); return; }
        auto moveTo = [&](int i) {
            cur_ = std::clamp(i, 0, n - 1);
            int keepCol = curCol_;
            curCol_ = -1;
            auto& cells = view_->Table().rows[vis_[cur_]].cells;
            if (keepCol >= 0 && keepCol < static_cast<int>(cells.size()) && cells[keepCol].drill >= 0) curCol_ = keepCol;
            else curCol_ = FirstDrillCol(vis_[cur_], -1, +1);
            EnsureVisible();
            Refresh();
        };
        int page = std::max(1, GetClientSize().y / 30 - 2);
        auto& row = view_->Table().rows[vis_[std::max(0, cur_)]];
        switch (k) {
            case WXK_UP: moveTo(cur_ < 0 ? 0 : cur_ - 1); return;
            case WXK_DOWN: moveTo(cur_ + 1); return;
            case WXK_PAGEUP: moveTo(cur_ - page); return;
            case WXK_PAGEDOWN: moveTo(cur_ + page); return;
            case WXK_HOME: moveTo(0); return;
            case WXK_END: moveTo(n - 1); return;
            case WXK_RIGHT:
                if (cur_ >= 0) {
                    if (row.hasChildren && collapsed_.count(vis_[cur_]) && curCol_ < 0) { Fold(cur_); return; }
                    int c = FirstDrillCol(vis_[cur_], curCol_, +1);
                    if (c >= 0) curCol_ = c;
                    else if (row.hasChildren && collapsed_.count(vis_[cur_])) Fold(cur_);
                    Refresh();
                }
                return;
            case WXK_LEFT:
                if (cur_ >= 0) {
                    int c = FirstDrillCol(vis_[cur_], curCol_ < 0 ? static_cast<int>(row.cells.size()) : curCol_, -1);
                    if (c >= 0 && curCol_ >= 0) curCol_ = c;
                    else if (row.hasChildren && !collapsed_.count(vis_[cur_])) Fold(cur_);
                    else if (row.parent >= 0) {
                        for (int i = 0; i < n; ++i)
                            if (vis_[i] == row.parent) moveTo(i);
                    }
                    Refresh();
                }
                return;
            case WXK_SPACE:
                if (cur_ >= 0 && row.hasChildren) Fold(cur_);
                return;
            case WXK_RETURN:
            case WXK_NUMPAD_ENTER:
                if (cur_ < 0) moveTo(0);
                DrillCurrent();
                return;
            default: e.Skip();
        }
    }

    // ---------------------------------------------------------------- painting

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        int sy = ScrollY();
        gc->Translate(0, -sy);
        const auto& t = view_->Table();
        if (!kpiRect_.IsEmpty()) DrawKpis(*gc, t);
        if (!chartRect_.IsEmpty()) DrawChart(*gc, t);
        DrawTable(*gc, t, sy);
    }

    void DrawKpis(wxGraphicsContext& gc, const tf::ReportTable& t) {
        auto& c = colors();
        rdraw::card(gc, kpiRect_);
        rdraw::Tx tx{gc};
        size_t n = t.kpis.size();
        double w = static_cast<double>(kpiRect_.width) / n;
        kpiHits_.assign(n, wxRect());
        for (size_t i = 0; i < n; ++i) {
            auto& k = t.kpis[i];
            double x = kpiRect_.x + w * i + 22;
            if (i > 0) {
                gc.SetPen(wxPen(c.border));
                gc.StrokeLine(kpiRect_.x + w * i, kpiRect_.y + 18, kpiRect_.x + w * i, kpiRect_.GetBottom() - 18);
            }
            tx.Fit(theme::u8(k.label), x, kpiRect_.y + 14, w - 40, theme::font(Font::Small), c.textMuted);
            wxString val = theme::money(k.value, true);
            bool isChange = k.label.find("Change") != std::string::npos || k.label.find("change") != std::string::npos;
            if (k.value.cents < 0) val = wxString(L"\x2212") + theme::money(k.value.abs(), true);
            else if (isChange && k.value.cents > 0) val = "+" + val;
            if (k.label == "Transactions") val = wxString::Format("%lld", static_cast<long long>(k.value.cents / 100));
            wxColour col = k.tone > 0 ? c.positive : k.tone < 0 ? c.negative : c.text;
            bool hv = hover_.kind == Hit::Kpi && hover_.a == static_cast<int>(i);
            if (hv) col = c.accent;
            tx.At(val, x, kpiRect_.y + 32, theme::font(Font::Big), col);
            double vw = tx.W(val), vh = tx.H(val);
            kpiHits_[i] = wxRect(static_cast<int>(x - 4), kpiRect_.y + 30, static_cast<int>(vw + 8), static_cast<int>(vh + 4));
            if (hv) {
                gc.SetPen(wxPen(c.accent, 1));
                gc.StrokeLine(x, kpiRect_.y + 32 + vh, x + vw, kpiRect_.y + 32 + vh);
            }
            tx.Fit(theme::u8(k.sub), x, kpiRect_.y + 66, w - 40, theme::font(Font::Small), c.textMuted);
        }
    }

    void DrawChart(wxGraphicsContext& gc, const tf::ReportTable& t) {
        auto& c = colors();
        rdraw::card(gc, chartRect_);
        rdraw::Tx tx{gc};
        tx.At(chartTitle(t), chartRect_.x + 22, chartRect_.y + 16, theme::font(Font::BodyBold), c.text);
        std::vector<wxColour> cols;
        if (t.kind == tf::ReportKind::IncomeExpenseChart) cols = {c.positive, c.chart[0]};
        else cols = {c.chart[0], c.chart[1]};
        int hv = hover_.kind == Hit::Chart ? hover_.a : -1;
        if (t.chart.series.size() > 1) {
            double lx = chartRect_.GetRight() - 22;
            for (int s = static_cast<int>(t.chart.series.size()) - 1; s >= 0; --s) {
                wxString lab = theme::u8(t.chart.series[s]);
                double w = tx.W(lab);
                gc.SetFont(theme::font(Font::Small), c.textMuted);
                w = tx.W(lab);
                lx -= w;
                tx.At(lab, lx, chartRect_.y + 18, theme::font(Font::Small), c.textMuted);
                gc.SetBrush(wxBrush(cols[s]));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRoundedRectangle(lx - 16, chartRect_.y + 21, 10, 10, 3);
                lx -= 34;
            }
        }
        wxRect plot(chartRect_.x + 22, chartRect_.y + 46, chartRect_.width - 44, chartRect_.height - 60);
        std::vector<wxString> labels;
        for (auto& l : t.chart.labels) labels.push_back(theme::u8(l));
        if (t.chart.kind == tf::ReportChart::Bars) {
            if (t.kind == tf::ReportKind::Transactions)
                for (auto& l : labels) {
                    // "September 2026" -> "Sep", "Week of Sep 7, 2026" -> "9/7"
                    if (l.StartsWith("Week of ")) {
                        auto d = tf::Date::parse(theme::s8(l.Mid(8)));
                        l = l.Mid(8).BeforeFirst(',');
                        (void)d;
                    } else {
                        l = l.Left(3);
                    }
                }
            rdraw::bars(gc, plot, labels, t.chart.values, cols, hv, &chartHits_, t.chart.series.size() == 1);
        } else if (t.chart.kind == tf::ReportChart::Line) {
            rdraw::line(gc, plot, labels, t.chart.values.empty() ? std::vector<tf::Money>{} : t.chart.values[0], c.chart[0], hv, &chartHits_);
        } else if (t.chart.kind == tf::ReportChart::Donut && !t.chart.values.empty()) {
            auto& vals = t.chart.values[0];
            donutR_ = std::min(96.0, (chartRect_.height - 70) / 2.0);
            donutT_ = donutR_ * 0.36;
            donutC_ = wxPoint(chartRect_.x + 40 + static_cast<int>(donutR_), chartRect_.y + 40 + (chartRect_.height - 40) / 2);
            rdraw::donut(gc, donutC_.x, donutC_.y, donutR_, donutT_, vals, hv);
            tf::Money total;
            for (auto& m : vals) total += m;
            tx.Center("TOTAL", donutC_.x, donutC_.y - 20, theme::font(Font::SmallBold), c.textMuted);
            tx.Center(theme::money(total, true), donutC_.x, donutC_.y, theme::font(Font::BodyBold), c.text);
            // legend in two columns
            double lx0 = donutC_.x + donutR_ + 60, ly0 = chartRect_.y + 52;
            double colW = (chartRect_.GetRight() - 22 - lx0) / 2;
            legendHits_.assign(vals.size(), wxRect());
            for (size_t i = 0; i < vals.size(); ++i) {
                double lx = lx0 + (i % 2) * colW, ly = ly0 + (i / 2) * 44;
                wxColour col = rdraw::seriesColour(static_cast<int>(i));
                if (i + 1 == vals.size() && vals.size() > 7) col = c.chart[7];
                gc.SetBrush(wxBrush(col));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRoundedRectangle(lx, ly + 4, 10, 10, 3);
                bool h = hv == static_cast<int>(i);
                tx.Fit(labels[i], lx + 18, ly, colW - 150, theme::font(h ? Font::BodyBold : Font::Body), h ? c.accent : c.text);
                tx.Right(theme::money(vals[i], true), lx + colW - 70, ly, theme::font(Font::NumericBold), c.text);
                double pct = total.isZero() ? 0 : 100.0 * vals[i].toDouble() / total.toDouble();
                tx.Right(rdraw::percent(pct), lx + colW - 16, ly, theme::font(Font::Small), c.textMuted);
                // share bar
                double bw = (colW - 34) * pct / 100.0;
                gc.SetBrush(wxBrush(theme::blend(col, c.surface, 0.75)));
                gc.DrawRoundedRectangle(lx + 18, ly + 22, colW - 34, 5, 2);
                gc.SetBrush(wxBrush(col));
                gc.DrawRoundedRectangle(lx + 18, ly + 22, std::max(2.0, bw), 5, 2);
                legendHits_[i] = wxRect(static_cast<int>(lx), static_cast<int>(ly), static_cast<int>(colW - 10), 36);
            }
        }
    }

    void DrawTable(wxGraphicsContext& gc, const tf::ReportTable& t, int sy) {
        auto& c = colors();
        rdraw::Tx tx{gc};
        rdraw::card(gc, table_);
        size_t n = t.columns.size();
        int viewTop = sy, viewBot = sy + GetClientSize().y;
        bool focus = HasFocus();
        // rows
        auto it = std::upper_bound(rowY_.begin(), rowY_.end(), viewTop - 60);
        size_t start = it == rowY_.begin() ? 0 : static_cast<size_t>(it - rowY_.begin()) - 1;
        double left = table_.x + 1, right = table_.GetRight() - 1;
        for (size_t vi = start; vi < vis_.size(); ++vi) {
            int y = rowY_[vi], h = rowH_[vi];
            if (y > viewBot) break;
            int r = vis_[vi];
            auto& row = t.rows[r];
            bool isCur = static_cast<int>(vi) == cur_;
            bool isHover = (hover_.kind == Hit::Cell || hover_.kind == Hit::None || hover_.kind == Hit::Fold) && hover_.a == static_cast<int>(vi);
            // backgrounds
            if (row.kind == tf::RowKind::Total) {
                gc.SetBrush(wxBrush(c.surfaceAlt));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRectangle(left, y + 2, right - left, h - 4);
                gc.SetPen(wxPen(c.borderStrong));
                gc.StrokeLine(left, y + 2, right, y + 2);
            }
            if (isCur && focus && theme::focusRings()) {
                gc.SetBrush(wxBrush(c.rowSelected));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRectangle(left, y, right - left, h);
            } else if (isHover && row.kind != tf::RowKind::Section && row.kind != tf::RowKind::Total) {
                gc.SetBrush(wxBrush(c.rowHover));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRectangle(left, y, right - left, h);
            }
            if (row.kind == tf::RowKind::Subtotal) {
                gc.SetPen(wxPen(c.border));
                gc.StrokeLine(colX_[0] + row.depth * 18, y + 1, table_.GetRight() - 20, y + 1);
            }
            if (row.kind == tf::RowKind::Section && vi > 0) {
                gc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.3)));
                gc.StrokeLine(left + 12, y + 6, right - 12, y + 6);
            }
            const wxFont* f = &theme::font(Font::Body);
            wxColour col = c.text;
            switch (row.kind) {
                case tf::RowKind::Section: f = &theme::font(Font::SmallBold); col = c.textMuted; break;
                case tf::RowKind::Group: f = &theme::font(Font::BodyBold); break;
                case tf::RowKind::Subtotal: f = &theme::font(Font::BodyBold); break;
                case tf::RowKind::Total: f = &theme::font(Font::BodyBold); break;
                case tf::RowKind::Split: f = &theme::font(Font::Small); col = c.textMuted; break;
                case tf::RowKind::Check: f = &theme::font(Font::Small); col = c.positive; break;
                case tf::RowKind::Note: f = &theme::font(Font::Small); col = c.textMuted; break;
                default: break;
            }
            if (row.kind == tf::RowKind::Check && !t.balanced) col = c.negative;
            double textY = y + (h - tx.H()) / 2;
            if (row.kind == tf::RowKind::Section) textY = y + h - 22 + (vi == 0 ? 0 : 2);
            for (size_t ci = 0; ci < n && ci < row.cells.size(); ++ci) {
                auto& cell = row.cells[ci];
                if (cell.kind == tf::CellKind::Empty || colW_[ci] == 0) continue;
                wxString s = cellText(t.columns[ci], cell);
                if (s.empty()) continue;
                double x = colX_[ci], w = colW_[ci];
                bool num = numericKind(cell.kind);
                wxColour cc = col;
                const wxFont* cf = f;
                if (ci == 0 && row.kind == tf::RowKind::Section) s = theme::upper(s);
                if (num) {
                    if (cell.kind == tf::CellKind::Money && cell.money.isZero() && row.kind != tf::RowKind::Total && row.kind != tf::RowKind::Check) cc = c.textFaint;
                    if (cell.good) cc = c.positive;
                    if (cell.bad) cc = c.negative;
                    if (cell.kind == tf::CellKind::Percent && t.columns[ci].title.rfind("%", 0) == 0 && t.columns[ci].title != "% change" && !cell.bad) cc = c.textMuted;
                    if (cell.kind == tf::CellKind::Percent && cell.na) cc = c.textFaint;
                    if (row.kind == tf::RowKind::Section) cf = &theme::font(Font::SmallBold), cc = c.textMuted;
                    bool hot = (hover_.kind == Hit::Cell && hover_.a == static_cast<int>(vi) && hover_.b == static_cast<int>(ci)) ||
                               (isCur && curCol_ == static_cast<int>(ci) && focus && theme::focusRings());
                    if (hot && cell.drill >= 0) cc = c.accent;
                    double cellRight = x + w - 12;
                    tx.Right(s, cellRight, textY, *cf, cc);
                    if (hot && cell.drill >= 0) {
                        double tw = tx.W(s), th = tx.H(s);
                        gc.SetPen(wxPen(c.accent, 1));
                        gc.StrokeLine(cellRight - tw, textY + th - 1, cellRight, textY + th - 1);
                        if (isCur && focus && theme::focusRings()) {
                            gc.SetBrush(*wxTRANSPARENT_BRUSH);
                            gc.SetPen(wxPen(c.accent, 1));
                            gc.DrawRoundedRectangle(cellRight - tw - 5, y + 3, tw + 10, h - 6, 4);
                        }
                    }
                } else {
                    double indent = ci == 0 ? row.depth * 18 : 0;
                    double tx0 = x + indent;
                    if (ci == 0 && (row.hasChildren || row.kind == tf::RowKind::Group)) {
                        bool folded = collapsed_.count(r) > 0;
                        wxString g(folded ? kChevRight : kChevDown);
                        tx.At(g, tx0, textY + 3, glyph(7), c.textMuted);
                    }
                    if (ci == 0) tx0 += 16;
                    if (ci == 0 && row.kind == tf::RowKind::Check) s = wxString(t.balanced ? L"\x2713  " : L"\x2717  ") + s;
                    // free text stays within its column; a section heading may run across
                    double avail = row.kind == tf::RowKind::Section || row.kind == tf::RowKind::Check || row.kind == tf::RowKind::Note
                                       ? (table_.GetRight() - 20 - tx0) : (w - (tx0 - x) - 10);
                    if (row.kind == tf::RowKind::Section) {
                        // a heading leaves room for figures on its right
                        for (size_t k = 1; k < row.cells.size(); ++k)
                            if (row.cells[k].kind != tf::CellKind::Empty) { avail = colX_[k] - tx0 - 10; break; }
                    }
                    if (row.kind == tf::RowKind::Check || row.kind == tf::RowKind::Note || (row.kind == tf::RowKind::Total && ci == 0) || (row.kind == tf::RowKind::Subtotal && ci == 0)) {
                        // labels of totals may run into empty neighbouring text columns
                        double lim = table_.GetRight() - 20;
                        for (size_t k = ci + 1; k < row.cells.size(); ++k)
                            if (row.cells[k].kind != tf::CellKind::Empty) { lim = colX_[k] - 10; break; }
                        avail = lim - tx0;
                    }
                    wxColour tc = cc;
                    if (row.kind == tf::RowKind::Detail && ci > 0 && t.columns[ci].kind == tf::CellKind::Date) tc = c.textMuted;
                    tx.Fit(s, tx0, textY, avail, *cf, tc);
                }
            }
        }
        if (t.rows.empty() || vis_.empty()) {
            tx.Center("Nothing to report for these options", table_.x + table_.width / 2.0, table_.y + headH_ + 24, theme::font(Font::Body), c.textMuted);
        }
        // notes under the rows
        if (!t.notes.empty()) {
            double ny = (rowY_.empty() ? table_.y + headH_ + 60 : rowY_.back() + rowH_.back()) + 10;
            for (auto& nt : t.notes) {
                tx.Fit(theme::u8(nt), colX_.empty() ? 20 : colX_[0], ny, table_.width - 40, theme::font(Font::Small), c.textMuted);
                ny += 20;
            }
        }
        // column header: sticky at the top of the view once the table scrolls under it
        int hy = std::max(table_.y, viewTop);
        if (hy > table_.y) {
            gc.SetBrush(wxBrush(c.surface));
            gc.SetPen(*wxTRANSPARENT_PEN);
            gc.DrawRectangle(table_.x + 1, hy, table_.width - 2, headH_ + 2);
            gc.SetPen(wxPen(c.border));
            gc.StrokeLine(table_.x, hy + headH_ + 2, table_.GetRight(), hy + headH_ + 2);
        }
        double titleY = hy + headH_ - 26;
        // bands
        for (size_t ci = 0; ci < n;) {
            auto& b = t.columns[ci].band;
            size_t cj = ci + 1;
            while (cj < n && t.columns[cj].band == b) ++cj;
            if (!b.empty()) {
                double x0 = colX_[ci] + 12, x1 = colX_[cj - 1] + colW_[cj - 1] - 12;
                tx.Center(theme::u8(b), (x0 + x1) / 2, hy + 10, theme::font(Font::SmallBold), c.text);
                gc.SetPen(wxPen(c.borderStrong));
                gc.StrokeLine(x0, hy + 30, x1, hy + 30);
            }
            ci = cj;
        }
        for (size_t ci = 0; ci < n; ++ci) {
            if (colW_[ci] == 0) continue;
            wxString s = theme::u8(t.columns[ci].title);
            if (numericKind(t.columns[ci].kind)) tx.Right(s, colX_[ci] + colW_[ci] - 12, titleY, theme::font(Font::SmallBold), c.textMuted);
            else tx.Fit(s, colX_[ci] + (ci == 0 ? 16 : 0), titleY, colW_[ci] - 12, theme::font(Font::SmallBold), c.textMuted);
        }
        gc.SetPen(wxPen(c.border));
        gc.StrokeLine(table_.x + 1, hy + headH_, table_.GetRight() - 1, hy + headH_);
    }

    ReportView* view_;
    std::vector<int> vis_, rowY_, rowH_;
    std::vector<int> colX_, colW_;
    std::set<int> collapsed_;
    int headH_ = 36;
    int cur_ = -1, curCol_ = -1;
    Hit hover_;
    wxRect kpiRect_, chartRect_, table_;
    std::vector<wxRect> kpiHits_, chartHits_, legendHits_;
    wxPoint donutC_;
    double donutR_ = 0, donutT_ = 0;
};

// ================================================================ drill-down card

namespace {

class DrillList : public wxWindow {
public:
    DrillList(wxWindow* parent, const std::vector<tf::DrillLine>& lines, bool showAccount)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxVSCROLL | wxFULL_REPAINT_ON_RESIZE),
          lines_(lines), showAccount_(showAccount) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        int rows = std::min<int>(14, std::max<int>(3, static_cast<int>(lines_.size())));
        SetMinSize(wxSize(-1, kHead + rows * kRow + 2));
        Bind(wxEVT_PAINT, &DrillList::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { SyncScroll(); e.Skip(); });
        Bind(wxEVT_SCROLLWIN_THUMBTRACK, [this](wxScrollWinEvent& e) { top_ = e.GetPosition(); Refresh(); });
        Bind(wxEVT_SCROLLWIN_THUMBRELEASE, [this](wxScrollWinEvent& e) { top_ = e.GetPosition(); SyncScroll(); Refresh(); });
        Bind(wxEVT_SCROLLWIN_LINEUP, [this](wxScrollWinEvent&) { ScrollTo(top_ - 1); });
        Bind(wxEVT_SCROLLWIN_LINEDOWN, [this](wxScrollWinEvent&) { ScrollTo(top_ + 1); });
        Bind(wxEVT_SCROLLWIN_PAGEUP, [this](wxScrollWinEvent&) { ScrollTo(top_ - Rows()); });
        Bind(wxEVT_SCROLLWIN_PAGEDOWN, [this](wxScrollWinEvent&) { ScrollTo(top_ + Rows()); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) { ScrollTo(top_ - e.GetWheelRotation() / 40); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = top_ + (e.GetY() - kHead) / kRow;
            if (e.GetY() > kHead && i < static_cast<int>(lines_.size())) {
                cur_ = i;
                Refresh();
            }
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) {
            if (onOpen && cur_ >= 0) onOpen(cur_);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(lines_.size());
            switch (e.GetKeyCode()) {
                case WXK_UP: Select(cur_ - 1); return;
                case WXK_DOWN: Select(cur_ + 1); return;
                case WXK_PAGEUP: Select(cur_ - Rows()); return;
                case WXK_PAGEDOWN: Select(cur_ + Rows()); return;
                case WXK_HOME: Select(0); return;
                case WXK_END: Select(n - 1); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            if (id == 0) return wxString("Transactions");
            auto& l = lines_[id - 1];
            return theme::date(l.date) + ", " + theme::u8(l.payee) + ", " + theme::u8(l.account) + ", " + rdraw::money(l.amount);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->count = [this] { return static_cast<int>(lines_.size()); };
        acc->state = [this](int id) {
            return id > 0 && id - 1 == cur_ ? static_cast<long>(wxACC_STATE_SYSTEM_SELECTED | wxACC_STATE_SYSTEM_FOCUSED) : 0L;
        };
        acc->rect = [this](int id) { return wxRect(0, kHead + (id - 1 - top_) * kRow, GetClientSize().x, kRow); };
        acc->action = [this](int id) {
            if (id > 0 && onOpen) onOpen(id - 1);
        };
        acc->actionName = [](int) { return wxString("Open in register"); };
        acc->focusedChild = [this] { return cur_ + 1; };
        SetAccessible(acc);
        cur_ = lines_.empty() ? -1 : 0;
    }
    int Current() const { return cur_; }
    std::function<void(int)> onOpen;

private:
    static constexpr int kRow = 28, kHead = 30;
    int Rows() const { return std::max(1, (GetClientSize().y - kHead) / kRow); }
    void SyncScroll() {
        int n = static_cast<int>(lines_.size());
        top_ = std::clamp(top_, 0, std::max(0, n - Rows()));
        SetScrollbar(wxVERTICAL, top_, Rows(), n);
    }
    void ScrollTo(int t) {
        top_ = t;
        SyncScroll();
        Refresh();
    }
    void Select(int i) {
        int n = static_cast<int>(lines_.size());
        if (n == 0) return;
        cur_ = std::clamp(i, 0, n - 1);
        if (cur_ < top_) top_ = cur_;
        if (cur_ >= top_ + Rows()) top_ = cur_ - Rows() + 1;
        SyncScroll();
        Refresh();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        rdraw::Tx tx{*gc};
        auto sz = GetClientSize();
        int W = sz.x;
        int xDate = 8, xPayee = 104, xAcct = showAccount_ ? 300 : -1, xMemo = showAccount_ ? 470 : 300, xAmt = W - 12;
        tx.At("Date", xDate, 8, theme::font(Font::SmallBold), c.textMuted);
        tx.At("Payee", xPayee, 8, theme::font(Font::SmallBold), c.textMuted);
        if (showAccount_) tx.At("Account", xAcct, 8, theme::font(Font::SmallBold), c.textMuted);
        tx.At("Other side / memo", xMemo, 8, theme::font(Font::SmallBold), c.textMuted);
        tx.Right("Amount", xAmt, 8, theme::font(Font::SmallBold), c.textMuted);
        gc->SetPen(wxPen(c.border));
        gc->StrokeLine(0, kHead - 1, W, kHead - 1);
        for (int r = 0; r <= Rows(); ++r) {
            int i = top_ + r;
            if (i >= static_cast<int>(lines_.size())) break;
            auto& l = lines_[i];
            int y = kHead + r * kRow;
            if (i == cur_) {
                gc->SetBrush(wxBrush(HasFocus() ? c.rowSelected : c.rowHover));
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->DrawRectangle(0, y, W, kRow);
            }
            double ty = y + (kRow - tx.H()) / 2;
            tx.At(theme::date(l.date), xDate, ty, theme::font(Font::Body), c.textMuted);
            tx.Fit(theme::u8(l.payee.empty() ? l.memo : l.payee), xPayee, ty, (showAccount_ ? xAcct : xMemo) - xPayee - 10, theme::font(Font::Body), c.text);
            if (showAccount_) tx.Fit(theme::u8(l.account), xAcct, ty, xMemo - xAcct - 10, theme::font(Font::Body), c.text);
            wxString other = theme::u8(l.other);
            if (!l.memo.empty() && !l.payee.empty()) {
                if (!other.empty()) other += wxString(L" \x00B7 ");
                other += theme::u8(l.memo);
            }
            tx.Fit(other, xMemo, ty, xAmt - 110 - xMemo, theme::font(Font::Small), c.textMuted);
            tx.Right(rdraw::money(l.amount), xAmt, ty, theme::font(Font::Numeric), l.amount.cents < 0 ? c.negative : c.text);
        }
        if (lines_.empty()) tx.At("No transactions", 8, kHead + 8, theme::font(Font::Body), c.textMuted);
    }
    std::vector<tf::DrillLine> lines_;
    bool showAccount_;
    int top_ = 0, cur_ = -1;
};

class DrillCard : public ModalCard {
public:
    DrillCard(wxWindow* parent, AppContext& ctx, const tf::Drill& d, tf::Money figure)
        : ModalCard(parent, theme::u8(d.title), {}, 820), ctx_(ctx) {
        lines_ = tf::drillDown(*ctx.ledger, d);
        auto& c = colors();
        tf::Money sum;
        std::set<std::string> accts;
        for (auto& l : lines_) {
            sum += l.amount;
            accts.insert(l.account);
        }
        SetHeading(theme::u8(d.title), wxString::Format("%d %s", static_cast<int>(lines_.size()), lines_.size() == 1 ? "transaction" : "transactions") +
                                           wxString(L" \x00B7 total ") + rdraw::money(sum));
        auto* B = Body();
        auto* v = Content();
        list_ = new DrillList(B, lines_, accts.size() > 1 || !d.splits.empty());
        list_->onOpen = [this](int i) { Open(i); };
        v->Add(list_, 1, wxEXPAND);
        bool ties = sum == figure;
        wxString tie = ties ? wxString(L"\x2713  These add up to the figure, ") + rdraw::money(figure) + "."
                            : wxString(L"These add up to ") + rdraw::money(sum) + " (the figure shows " + rdraw::money(figure) + ").";
        auto* note = B->AddNote(tie, ties ? c.positive : c.textMuted);
        v->Add(note, 0, wxTOP, 10);
        if (!d.note.empty()) {
            auto* n2 = B->AddNote(theme::u8(d.note), c.textMuted);
            n2->Wrap(760);
            v->Add(n2, 0, wxTOP, 4);
        }
        auto* close = new FlatButton(B, "Close", ButtonStyle::Secondary);
        auto* open = new FlatButton(B, "Open in register", ButtonStyle::Primary);
        open->SetAccessibleName("Open the selected transaction in its register (Enter)");
        close->onClick = [this] { Cancel(); };
        open->onClick = [this] { Open(list_->Current()); };
        open->SetEnabledLook(!lines_.empty());
        FooterRight()->Add(close, 0);
        FooterRight()->Add(open, 0, wxLEFT, 8);
        onAccept = [this] { Open(list_->Current()); };
        initialFocus = list_;
        Finish();
    }
    tf::Id txn = tf::kNoId, account = tf::kNoId;

private:
    void Open(int i) {
        if (i < 0 || i >= static_cast<int>(lines_.size())) return;
        txn = lines_[i].txnId;
        // the register to open: the line's own account when it is one, else the other side's
        auto t = ctx_.ledger->transaction(txn);
        account = tf::kNoId;
        if (t) {
            for (auto& s : t->splits)
                if (s.id == lines_[i].splitId) {
                    auto* a = ctx_.ledger->account(s.accountId);
                    if (a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) account = a->id;
                }
            if (account == tf::kNoId)
                for (auto& s : t->splits) {
                    auto* a = ctx_.ledger->account(s.accountId);
                    if (a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) { account = a->id; break; }
                }
        }
        Accept();
    }
    AppContext& ctx_;
    std::vector<tf::DrillLine> lines_;
    DrillList* list_;
};

class NameReportDialog : public ModalCard {
public:
    NameReportDialog(wxWindow* parent, AppContext& ctx, const wxString& title, const wxString& subtitle, const wxString& name, tf::Id except,
                     const wxString& okLabel)
        : ModalCard(parent, title, subtitle, 500), ctx_(ctx), except_(except) {
        auto& c = colors();
        auto* B = Body();
        auto* v = Content();
        v->Add(B->AddLabel("&Name"), 0, wxBOTTOM, 2);
        name_ = B->AddText(name, 0, "e.g. Food by month");
        nameIt(name_, "Report name");
        v->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        auto* note = B->AddNote(L"Saved reports are listed on Reports home and in the Reports menu. They keep these options and run on your current data each time you open them.",
                                c.textMuted);
        note->Wrap(500 - 56);
        v->Add(note, 0, wxTOP, 4);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->Add(err_, 0, wxEXPAND | wxTOP, 6);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, okLabel, ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = name_;
        Finish();
    }
    std::string Name() const { return theme::s8(name_->GetValue().Strip(wxString::both)); }

private:
    void Submit() {
        auto problem = tf::validateReportName(*ctx_.ledger, Name(), except_);
        if (!problem.empty()) {
            err_->SetLabel(theme::u8(problem));
            err_->Show();
            Body()->SetError(name_, true);
            Refit();
            name_->SetFocus();
            return;
        }
        Accept();
    }
    AppContext& ctx_;
    tf::Id except_;
    wxTextCtrl* name_;
    wxStaticText* err_;
};

}  // namespace

namespace reportui {

bool AskName(wxWindow* parent, AppContext& ctx, const wxString& title, const wxString& subtitle, const wxString& initial, tf::Id except,
             const wxString& okLabel, std::string& out) {
    NameReportDialog dlg(parent, ctx, title, subtitle, initial, except, okLabel);
    if (dlg.RunModal() != wxID_OK) return false;
    out = dlg.Name();
    return true;
}

bool RenameReport(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto r = tf::savedReport(*ctx.ledger, id);
    if (!r) return false;
    std::string name;
    if (!AskName(parent, ctx, "Rename saved report", wxString::Format(L"\x201C%s\x201D", theme::u8(r->name)), theme::u8(r->name), id, "Rename", name)) return false;
    if (name == r->name) return false;
    auto after = *r;
    after.name = name;
    ctx.run(tf::makeUpdateReport(*r, after));
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Renamed to \x201C%s\x201D. Ctrl+Z undoes it.", theme::u8(name)));
    return true;
}

tf::Id DuplicateReport(AppContext& ctx, tf::Id id) {
    auto r = tf::savedReport(*ctx.ledger, id);
    if (!r) return tf::kNoId;
    auto made = std::make_shared<tf::Id>(tf::kNoId);
    std::string name = tf::suggestReportName(*ctx.ledger, r->name + " copy");
    ctx.run(tf::makeSaveReport(name, r->spec, made, (ctx.today.valid() ? ctx.today : tf::Date::today()).ymd));
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Duplicated as \x201C%s\x201D. Ctrl+Z undoes it.", theme::u8(name)));
    return *made;
}

bool DeleteReport(AppContext& ctx, tf::Id id) {
    auto r = tf::savedReport(*ctx.ledger, id);
    if (!r) return false;
    if (!ConfirmDelete(nullptr, wxString(L"the saved report \x201C") + theme::u8(r->name) + L"\x201D")) return false;
    ctx.run(tf::makeDeleteReport(*r));
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Deleted the saved report \x201C%s\x201D. Ctrl+Z restores it.", theme::u8(r->name)));
    return true;
}

wxWindow* ShowDrill(wxWindow* parent, AppContext& ctx, const tf::Drill& drill, tf::Money figure, bool modal) {
    auto* card = new DrillCard(parent, ctx, drill, figure);
    if (!modal) {
        card->ShowStatic();
        return card;
    }
    int rc = card->RunModal();
    tf::Id txn = card->txn, acct = card->account;
    card->Destroy();
    if (rc == wxID_OK && txn != tf::kNoId && ctx.navigate) {
        NavRequest r{ViewId::Register, acct};
        r.txnId = txn;
        ctx.navigate(r);
    }
    return nullptr;
}

wxString Describe(const tf::Ledger& l, const tf::ReportSpec& s) {
    wxString d = tf::reportKindName(s.kind);
    bool asOf = tf::reportIsAsOf(s.kind);
    d += wxString(L" \x00B7 ");
    if (s.period == tf::PeriodPreset::Custom) {
        auto [f, t] = tf::resolvePeriod(l, s, tf::Date::today());
        d += theme::u8(asOf ? tf::asOfText(t) : tf::periodText(f, t));
    } else {
        d += asOf ? tf::asOfPresetLabel(s.period) : tf::periodPresetLabel(s.period);
    }
    if (!s.categories.empty()) {
        wxString c;
        for (size_t i = 0; i < s.categories.size() && i < 3; ++i)
            if (auto* a = l.account(s.categories[i])) c += (c.empty() ? "" : " + ") + theme::u8(a->name);
        if (s.categories.size() > 3) c += wxString::Format(" +%d", static_cast<int>(s.categories.size() - 3));
        d += wxString(L" \x00B7 ") + c;
    }
    if (s.kind == tf::ReportKind::Transactions && s.groupBy != tf::GroupBy::None) d += wxString(L" \x00B7 by ") + wxString(tf::groupByLabel(s.groupBy)).Lower();
    if (s.compare != tf::CompareMode::None) d += wxString(L" \x00B7 vs ") + wxString(tf::compareModeLabel(s.compare, asOf)).Lower();
    if (!s.accounts.empty() && s.kind != tf::ReportKind::Transactions) {
        wxString c;
        for (size_t i = 0; i < s.accounts.size() && i < 2; ++i)
            if (auto* a = l.account(s.accounts[i])) c += (c.empty() ? "" : " + ") + theme::u8(a->name);
        d += wxString(L" \x00B7 ") + c;
    }
    return d;
}

}  // namespace reportui

// ================================================================ the view

ReportView::ReportView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    spec_ = tf::defaultReportSpec(tf::ReportKind::IncomeStatement);
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new ReportHeaderBand(this);
    auto* back = new FlatButton(header_, wxString(L"\x2039  All reports"), ButtonStyle::Ghost);
    back->SetAccessibleName("All reports (Backspace)");
    back->SetToolTip("Back to Reports home (Backspace)");
    back->onClick = [this] { ctx_.navigate(NavRequest{ViewId::ReportsHome}); };
    auto* opts = optsBtn_ = new FlatButton(header_, "Hide options", ButtonStyle::Ghost);
    opts->SetToolTip("Show or hide the options panel (Ctrl+Shift+O)");
    opts->onClick = [this] { ToggleOptions(); };
    auto* exportBtn = new FlatButton(header_, L"Export\x2026", ButtonStyle::Ghost);
    exportBtn->SetAccessibleName("Export (Ctrl+E)");
    exportBtn->SetToolTip("CSV, PDF or a web page (Ctrl+E)");
    exportBtn->onClick = [this] {
        tf::TableDoc d;
        BuildExportDoc(d);
        exportui::ExportDoc(this, ctx_, &d);
    };
    auto* printBtn = new FlatButton(header_, L"Print\x2026", ButtonStyle::Ghost);
    printBtn->SetAccessibleName("Print (Ctrl+P)");
    printBtn->SetToolTip("Print with a preview (Ctrl+P)");
    printBtn->onClick = [this] {
        tf::TableDoc d;
        BuildExportDoc(d);
        exportui::PrintDoc(this, ctx_, d);
    };
    auto* saveAs = new FlatButton(header_, L"Save as\x2026", ButtonStyle::Secondary);
    saveAs->SetToolTip("Save these options as a new report (Ctrl+Shift+S)");
    saveAs->onClick = [this] { SaveReportAs(); };
    auto* save = new FlatButton(header_, L"Save report\x2026", ButtonStyle::Primary);
    save->SetToolTip("Save (Ctrl+S)");
    save->onClick = [this] { SaveReport(); };
    saveBtn_ = save;
    saveAsBtn_ = saveAs;
    header_->Right()->Add(back, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    header_->Right()->Add(opts, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    header_->Right()->Add(exportBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    header_->Right()->Add(printBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    header_->Right()->Add(saveAs, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(save, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    auto* body = new wxBoxSizer(wxHORIZONTAL);
    options_ = new ReportOptions(this, this, ctx);
    body->Add(options_, 0, wxEXPAND | wxLEFT, theme::kPadLarge);
    canvas_ = new ReportCanvas(this, this);
    body->Add(canvas_, 1, wxEXPAND | wxLEFT, 16);
    s->Add(body, 1, wxEXPAND);
    SetSizer(s);
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (e.ControlDown() && !e.AltDown() && k == 'S') {
            if (e.ShiftDown()) SaveReportAs();
            else SaveReport();
            return;
        }
        if (e.ControlDown() && e.ShiftDown() && !e.AltDown() && k == 'O') {
            ToggleOptions();
            return;
        }
        wxWindow* f = wxWindow::FindFocus();
        bool typing = f && wxDynamicCast(f, wxTextCtrl);
        if ((k == WXK_BACK && !typing) || (e.AltDown() && k == WXK_LEFT)) {
            ctx_.navigate(NavRequest{ViewId::ReportsHome});
            return;
        }
        e.Skip();
    });
}

bool ReportView::BuildExportDoc(tf::TableDoc& out) const {
    out = tf::docFromReport(*ctx_.ledger, table_);
    if (savedId_ != tf::kNoId) {
        out.title = savedName_;
        out.fileStem = tf::safeFileStem(savedName_ + " " + table_.period);
    }
    return true;
}

tf::Date ReportView::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

wxString ReportView::Title() const {
    return savedId_ != tf::kNoId ? theme::u8(savedName_) : wxString(tf::reportKindName(spec_.kind));
}

void ReportView::Reload() {
    // the book changed (an edit, an undo): re-run, and follow the saved report if it changed
    if (pendingSave_ && *pendingSave_ != tf::kNoId) {
        savedId_ = *pendingSave_;
        savedSpec_ = spec_;
    }
    if (savedId_ != tf::kNoId) {
        auto r = tf::savedReport(*ctx_.ledger, savedId_);
        if (!r) {
            savedId_ = tf::kNoId;
            savedName_.clear();
        } else {
            if (spec_ == savedSpec_) spec_ = r->spec;
            savedSpec_ = r->spec;
            savedName_ = r->name;
        }
    }
    if (options_->Built() != spec_.kind) options_->Build(spec_);
    else options_->SyncDates(spec_);
    table_ = tf::buildReport(*ctx_.ledger, spec_, Today());
    canvas_->Refreshed();
    SyncHeader();
}

void ReportView::Navigate(const NavRequest& req) {
    if (req.reportId != tf::kNoId) OpenSaved(req.reportId);
    else if (req.reportKind >= tf::kReportKindFirst && req.reportKind <= tf::kReportKindLast) OpenKind(static_cast<tf::ReportKind>(req.reportKind));
}

void ReportView::OpenKind(tf::ReportKind k) {
    savedId_ = tf::kNoId;
    savedName_.clear();
    spec_ = tf::defaultReportSpec(k);
    savedSpec_ = spec_;
    options_->Build(spec_);
    table_ = tf::buildReport(*ctx_.ledger, spec_, Today());
    canvas_->SetTable();
    SyncHeader();
    if (IsShownOnScreen()) canvas_->FocusTable();
    else CallAfter([this] { canvas_->FocusTable(); });
}

void ReportView::OpenSaved(tf::Id id) {
    auto r = tf::savedReport(*ctx_.ledger, id);
    if (!r) return;
    savedId_ = id;
    savedName_ = r->name;
    spec_ = savedSpec_ = r->spec;
    options_->Build(spec_);
    table_ = tf::buildReport(*ctx_.ledger, spec_, Today());
    canvas_->SetTable();
    SyncHeader();
    CallAfter([this] { canvas_->FocusTable(); });
}

void ReportView::SetSpec(const tf::ReportSpec& s) {
    if (s == spec_) return;
    bool kindChanged = s.kind != spec_.kind;
    spec_ = s;
    table_ = tf::buildReport(*ctx_.ledger, spec_, Today());
    if (kindChanged) {
        options_->Build(spec_);
        canvas_->SetTable();
    } else {
        canvas_->Refreshed();
    }
    SyncHeader();
}

void ReportView::Rebuild() {
    table_ = tf::buildReport(*ctx_.ledger, spec_, Today());
    canvas_->Refreshed();
    SyncHeader();
}

void ReportView::SyncHeader() {
    wxString title = savedId_ != tf::kNoId ? theme::u8(savedName_) : wxString(tf::reportKindName(spec_.kind));
    wxString chip = savedId_ != tf::kNoId ? wxString(tf::reportKindName(spec_.kind)) : wxString();
    wxString sub = theme::u8(table_.period);
    if (!table_.subtitle.empty()) sub += wxString(L"  \x00B7  ") + theme::u8(table_.subtitle);
    if (table_.detailRows > 0) sub += wxString::Format(L"  \x00B7  %d transactions", table_.detailRows);
    wxString state = savedId_ != tf::kNoId && Modified() ? wxString(L"Edited \x2014 Ctrl+S saves the changes") : wxString();
    header_->Set(title, chip, sub, state);
    if (saveBtn_) {
        saveBtn_->SetLabelText(savedId_ == tf::kNoId ? wxString(L"Save report\x2026") : wxString("Save changes"));
        saveBtn_->SetEnabledLook(savedId_ == tf::kNoId || Modified());
        saveBtn_->SetAccessibleName(savedId_ == tf::kNoId ? "Save report (Ctrl+S)" : "Save changes (Ctrl+S)");
        header_->Layout();
    }
    if (auto* top = wxGetTopLevelParent(this)) {
        wxString file = theme::u8(ctx_.ledger->path()).AfterLast('\\').AfterLast('/');
        if (IsShownOnScreen()) top->SetLabel(Title() + " - " + file + " - Track Finance");
    }
}

void ReportView::SaveReport() {
    if (savedId_ == tf::kNoId) {
        SaveReportAs();
        return;
    }
    auto before = tf::savedReport(*ctx_.ledger, savedId_);
    if (!before) {
        savedId_ = tf::kNoId;
        SaveReportAs();
        return;
    }
    if (!Modified()) {
        if (ctx_.setStatus) ctx_.setStatus(wxString::Format(L"\x201C%s\x201D has no unsaved changes.", theme::u8(savedName_)));
        return;
    }
    auto after = *before;
    after.spec = spec_;
    savedSpec_ = spec_;
    ctx_.run(tf::makeUpdateReport(*before, after));
    if (ctx_.setStatus) ctx_.setStatus(wxString::Format(L"Saved the changes to \x201C%s\x201D. Ctrl+Z undoes it.", theme::u8(savedName_)));
    SyncHeader();
}

void ReportView::SaveReportAs() {
    // a name that says what the report is: "Transaction report: Dining Out + Groceries by month"
    std::string base = tf::reportKindName(spec_.kind);
    if (savedId_ != tf::kNoId) base = savedName_ + " copy";
    else if (spec_.kind == tf::ReportKind::Transactions && !spec_.categories.empty()) {
        std::string c;
        for (size_t i = 0; i < spec_.categories.size() && i < 2; ++i)
            if (auto* a = ctx_.ledger->account(spec_.categories[i])) c += (c.empty() ? "" : " + ") + a->name;
        base = c + (spec_.groupBy == tf::GroupBy::Month ? " by month" : spec_.groupBy == tf::GroupBy::Week ? " by week" : "");
    }
    std::string name;
    if (!reportui::AskName(this, ctx_, L"Save report", reportui::Describe(*ctx_.ledger, spec_), theme::u8(tf::suggestReportName(*ctx_.ledger, base)),
                           tf::kNoId, "Save", name))
        return;
    auto made = std::make_shared<tf::Id>(tf::kNoId);
    savedId_ = tf::kNoId;
    pendingSave_ = made;  // Reload (run by the shell after the command) adopts the new report
    savedName_ = name;
    ctx_.run(tf::makeSaveReport(name, spec_, made, Today().ymd));
    pendingSave_.reset();
    savedId_ = *made;
    savedName_ = name;
    savedSpec_ = spec_;
    if (ctx_.setStatus) ctx_.setStatus(wxString::Format(L"Saved \x201C%s\x201D: it is on Reports home and in the Reports menu. Ctrl+Z undoes it.", theme::u8(name)));
    SyncHeader();
}

void ReportView::ToggleOptions() {
    optionsShown_ = !optionsShown_;
    options_->Show(optionsShown_);
    if (optsBtn_) {
        optsBtn_->SetLabelText(optionsShown_ ? "Hide options" : "Show options");
        header_->Layout();
    }
    Layout();
    canvas_->Refreshed();
}

void ReportView::Drill(int drill, tf::Money figure) {
    if (drill < 0 || drill >= static_cast<int>(table_.drills.size())) return;
    reportui::ShowDrill(this, ctx_, table_.drills[drill], figure);
}

void ReportView::OpenTransaction(tf::Id txnId, tf::Id accountId) {
    auto* a = ctx_.ledger->account(accountId);
    if (!a || (a->type != tf::AccountType::Asset && a->type != tf::AccountType::Liability)) {
        accountId = tf::kNoId;
        if (auto t = ctx_.ledger->transaction(txnId))
            for (auto& s : t->splits)
                if (auto* sa = ctx_.ledger->account(s.accountId); sa && (sa->type == tf::AccountType::Asset || sa->type == tf::AccountType::Liability)) {
                    accountId = sa->id;
                    break;
                }
    }
    NavRequest r{ViewId::Register, accountId};
    r.txnId = txnId;
    ctx_.navigate(r);
}

wxWindow* ReportView::ShowForShot(const wxString& what) {
    if (what == "drill") {
        // the Groceries figure of the income statement on screen
        for (auto& r : table_.rows)
            if (r.cells.size() > 1 && r.cells[0].text == "Groceries" && r.cells[1].drill >= 0)
                return reportui::ShowDrill(this, ctx_, table_.drills[r.cells[1].drill], r.cells[1].money, false);
        return nullptr;
    }
    if (what == "save") {
        auto* dlg = new NameReportDialog(this, ctx_, L"Save report", reportui::Describe(*ctx_.ledger, spec_), "Food by month", tf::kNoId, "Save");
        dlg->ShowStatic();
        return dlg;
    }
    return nullptr;
}

bool ReportView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    auto& L = *ctx_.ledger;
    if (state == "pnl") {
        OpenKind(tf::ReportKind::IncomeStatement);
        auto s = spec_;
        s.period = tf::PeriodPreset::Custom;
        s.from = tf::Date(20260101);
        s.to = tf::Date(20260930);
        s.compare = tf::CompareMode::PreviousYear;
        spec_ = savedSpec_ = s;
        options_->Build(spec_);
        Rebuild();
        return true;
    }
    if (state == "custom") {
        OpenKind(tf::ReportKind::Transactions);
        auto s = spec_;
        s.period = tf::PeriodPreset::YearToDate;
        for (const char* n : {"Expenses:Food:Dining Out", "Expenses:Food:Groceries"})
            if (auto* a = L.findAccount(n)) s.categories.push_back(a->id);
        s.groupBy = tf::GroupBy::Month;
        s.subtotals = true;
        spec_ = s;
        options_->Build(spec_);
        Rebuild();
        return true;
    }
    if (state.StartsWith("kind=")) {
        if (auto k = tf::reportKindFromKey(theme::s8(state.Mid(5)))) {
            OpenKind(*k);
            return true;
        }
        return false;
    }
    if (state.StartsWith("saved=")) {
        if (auto r = tf::findSavedReport(L, theme::s8(state.Mid(6)))) {
            OpenSaved(r->id);
            return true;
        }
        return false;
    }
    return false;
}
