#include "views/BudgetView.h"

#include <wx/dcbuffer.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kSummaryH = 92;
constexpr int kHeadH = 36;
constexpr int kGroupH = 34;
constexpr int kLineH = 32;
}  // namespace

class BudgetCanvas : public wxScrolled<wxWindow> {
public:
    BudgetCanvas(wxWindow* parent, BudgetView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, 16);
        editor_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_RIGHT | wxTE_PROCESS_ENTER | wxBORDER_NONE);
        editor_->SetFont(theme::font(Font::Numeric));
        editor_->Hide();
        editor_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { CommitEdit(+1); });
        editor_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) { editor_->Hide(); editCat_ = tf::kNoId; Refresh(); }
            else if (e.GetKeyCode() == WXK_TAB) CommitEdit(e.ShiftDown() ? -1 : +1);
            else e.Skip();
        });
        Bind(wxEVT_PAINT, &BudgetCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); PlaceEditor(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitRow(e.GetPosition());
            if (h != hover_) { hover_ = h; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int h = HitRow(e.GetPosition());
            if (h < 0 || rows_[h].group) return;
            BeginEdit(h);
        });
    }

    void Rebuild() {
        rows_.clear();
        auto& d = view_->Data();
        for (auto& g : d.groups) {
            rows_.push_back({true, g.groupId, theme::u8(g.name), g.assigned, g.activity, g.available});
            for (auto& l : g.lines) {
                auto a = ctx_.ledger->account(l.categoryId);
                rows_.push_back({false, l.categoryId, a ? theme::u8(a->name) : wxString("?"), l.assigned, l.activity, l.available});
            }
        }
        SetVirtualSize(-1, TableTop() + kHeadH + TableHeight() + theme::kPadLarge);
        if (editCat_ != tf::kNoId) {
            int idx = IndexOf(editCat_);
            if (idx < 0) { editor_->Hide(); editCat_ = tf::kNoId; }
        }
        PlaceEditor();
        Refresh();
    }

    void BeginEditFirst() {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (!rows_[i].group) { BeginEdit(static_cast<int>(i)); return; }
    }

private:
    struct Row {
        bool group;
        tf::Id id;
        wxString name;
        tf::Money assigned, activity, available;
    };

    int TableTop() const { return theme::kPadLarge + kSummaryH + theme::kPadLarge; }
    int TableHeight() const {
        int h = 0;
        for (auto& r : rows_) h += r.group ? kGroupH : kLineH;
        return h;
    }
    int RowY(int idx) const {
        int y = TableTop() + kHeadH;
        for (int i = 0; i < idx; ++i) y += rows_[i].group ? kGroupH : kLineH;
        return y;
    }
    int IndexOf(tf::Id cat) const {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (!rows_[i].group && rows_[i].id == cat) return static_cast<int>(i);
        return -1;
    }
    int HitRow(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        int y = TableTop() + kHeadH;
        for (size_t i = 0; i < rows_.size(); ++i) {
            int h = rows_[i].group ? kGroupH : kLineH;
            if (u.y >= y && u.y < y + h) return static_cast<int>(i);
            y += h;
        }
        return -1;
    }

    struct Cols {
        int left, right, name, assigned, activity, available;
    };
    Cols Columns() const {
        Cols c;
        int w = GetClientSize().x;
        c.left = theme::kPadLarge;
        c.right = std::max(w - theme::kPadLarge, 760);
        c.available = c.right - 16;
        c.activity = c.available - 170;
        c.assigned = c.activity - 170;
        c.name = c.left + 16;
        return c;
    }

    void BeginEdit(int idx) {
        editCat_ = rows_[idx].id;
        editor_->ChangeValue(rows_[idx].assigned.isZero() ? wxString() : theme::money(rows_[idx].assigned));
        PlaceEditor();
        editor_->Show();
        editor_->SetFocus();
        editor_->SelectAll();
        Refresh();
    }

    void PlaceEditor() {
        if (editCat_ == tf::kNoId) return;
        int idx = IndexOf(editCat_);
        if (idx < 0) return;
        auto c = Columns();
        int y = RowY(idx);
        auto p = CalcScrolledPosition(wxPoint(c.assigned - 120, y + 6));
        editor_->SetSize(p.x, p.y + 2, 112, kLineH - 16);
    }

    void CommitEdit(int move) {
        if (editCat_ == tf::kNoId) return;
        auto v = editor_->GetValue().Trim().Trim(false);
        auto m = v.empty() ? std::optional<tf::Money>(tf::Money()) : tf::Money::parse(theme::s8(v));
        tf::Id cat = editCat_;
        int idx = IndexOf(cat);
        if (m) view_->CommitAssigned(cat, *m);  // triggers Rebuild
        // move to next/prev category for fast entry
        idx = IndexOf(cat);
        int n = static_cast<int>(rows_.size());
        int j = idx + move;
        while (j >= 0 && j < n && rows_[j].group) j += move;
        if (j >= 0 && j < n) BeginEdit(j);
        else { editor_->Hide(); editCat_ = tf::kNoId; Refresh(); }
    }

    void Pill(wxDC& dc, tf::Money m, int right, int cy, bool bold) {
        auto& c = colors();
        wxString s = theme::money(m);
        dc.SetFont(theme::font(bold ? Font::NumericBold : Font::NumericBold));
        auto sz = dc.GetTextExtent(s);
        wxColour bg, fg;
        if (m.cents > 0) { bg = c.positiveSoft; fg = c.positive; }
        else if (m.cents < 0) { bg = c.negativeSoft; fg = c.negative; }
        else { bg = c.surfaceAlt; fg = c.textFaint; }
        wxRect r(right - sz.x - 20, cy - 12, sz.x + 20, 24);
        theme::fillRoundRect(dc, r, 12, bg);
        dc.SetTextForeground(fg);
        dc.DrawText(s, r.x + 10, cy - sz.y / 2);
    }

    void SummaryCard(wxDC& dc, const wxRect& r, const wxString& label, tf::Money m, const wxColour& accent, bool hero) {
        auto& c = colors();
        theme::fillRoundRect(dc, r, theme::kRadius + 2, hero ? accent : c.surface, hero ? wxNullColour : c.border);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(hero ? theme::blend(*wxWHITE, accent, 0.25) : c.textMuted);
        dc.DrawText(label.Upper(), r.x + 18, r.y + 16);
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(hero ? *wxWHITE : c.text);
        dc.DrawText(theme::money(m, true), r.x + 18, r.y + 38);
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto& d = view_->Data();
        auto cols = Columns();

        // summary strip
        int top = theme::kPadLarge;
        int gap = 16;
        int cw = (cols.right - cols.left - 3 * gap) / 4;
        tf::Money spent = -d.activity;
        SummaryCard(dc, wxRect(cols.left, top, cw, kSummaryH), "Income this month", d.income, c.positive, false);
        SummaryCard(dc, wxRect(cols.left + (cw + gap), top, cw, kSummaryH), "Assigned", d.assigned, c.accent, false);
        SummaryCard(dc, wxRect(cols.left + 2 * (cw + gap), top, cw, kSummaryH), "Spent", spent, c.accent, false);
        wxColour heroCol = d.toBudget.cents < 0 ? c.negative : (d.toBudget.isZero() ? c.textMuted : c.positive);
        SummaryCard(dc, wxRect(cols.left + 3 * (cw + gap), top, cw, kSummaryH), d.toBudget.cents < 0 ? "Overbudgeted" : "To budget",
                    d.toBudget, heroCol, true);
        if (!d.overspentPrev.isZero()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(theme::blend(*wxWHITE, heroCol, 0.2));
            theme::drawTextRight(dc, theme::money(d.overspentPrev) + " overspent last month",
                                 cols.left + 3 * (cw + gap) + cw - 18, top + 17);
        }

        // table card
        int tt = TableTop();
        wxRect card(cols.left, tt, cols.right - cols.left, kHeadH + TableHeight());
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("CATEGORY", cols.name, tt + 11);
        theme::drawTextRight(dc, "ASSIGNED", cols.assigned, tt + 11);
        theme::drawTextRight(dc, "ACTIVITY", cols.activity, tt + 11);
        theme::drawTextRight(dc, "AVAILABLE", cols.available, tt + 11);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, tt + kHeadH - 1, card.GetRight(), tt + kHeadH - 1);

        int y = tt + kHeadH;
        for (size_t i = 0; i < rows_.size(); ++i) {
            auto& r = rows_[i];
            int h = r.group ? kGroupH : kLineH;
            wxRect rr(card.x + 1, y, card.width - 2, h);
            dc.SetPen(*wxTRANSPARENT_PEN);
            if (r.group) {
                dc.SetBrush(wxBrush(c.surfaceAlt));
                dc.DrawRectangle(rr);
            } else if (r.id == editCat_) {
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(rr);
            } else if (static_cast<int>(i) == hover_) {
                dc.SetBrush(wxBrush(c.rowHover));
                dc.DrawRectangle(rr);
            }
            if (i > 0) {
                dc.SetPen(wxPen(r.group ? c.border : theme::blend(c.border, c.surface, 0.4)));
                dc.DrawLine(card.x + 1, y, card.GetRight() - 1, y);
            }
            int ty = y + (h - 18) / 2;
            int cy = y + h / 2;
            if (r.group) {
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.text);
                dc.DrawText(r.name, cols.name, ty);
                dc.SetFont(theme::font(Font::NumericBold));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, theme::money(r.assigned), cols.assigned, ty);
                theme::drawTextRight(dc, theme::money(r.activity), cols.activity, ty);
                dc.SetTextForeground(r.available.cents < 0 ? c.negative : c.text);
                theme::drawTextRight(dc, theme::money(r.available), cols.available - 10, ty);
            } else {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                dc.DrawText(r.name, cols.name + 18, ty);
                dc.SetFont(theme::font(Font::Numeric));
                if (r.id != editCat_) {
                    // assigned looks like an editable field on hover
                    if (static_cast<int>(i) == hover_)
                        theme::fillRoundRect(dc, wxRect(cols.assigned - 124, y + 4, 128, h - 8), 4, c.surface, c.borderStrong);
                    dc.SetTextForeground(r.assigned.isZero() ? c.textFaint : c.text);
                    theme::drawTextRight(dc, theme::money(r.assigned), cols.assigned, ty);
                } else {
                    theme::fillRoundRect(dc, wxRect(cols.assigned - 124, y + 4, 128, h - 8), 4, c.surface, c.accent);
                }
                dc.SetTextForeground(r.activity.isZero() ? c.textFaint : c.textMuted);
                theme::drawTextRight(dc, theme::money(r.activity), cols.activity, ty);
                Pill(dc, r.available, cols.available, cy, false);
            }
            y += h;
        }
    }

    BudgetView* view_;
    AppContext& ctx_;
    std::vector<Row> rows_;
    wxTextCtrl* editor_;
    tf::Id editCat_ = tf::kNoId;
    int hover_ = -1;
};

BudgetView::BudgetView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Budget");
    auto* prev = new FlatButton(header_, wxString(L"\x2039"), ButtonStyle::Secondary);
    monthLabel_ = new FlatButton(header_, "September 2026", ButtonStyle::Ghost);
    auto* next = new FlatButton(header_, wxString(L"\x203A"), ButtonStyle::Secondary);
    prev->onClick = [this] { SetMonth(tf::monthKeyAdd(month_, -1)); };
    next->onClick = [this] { SetMonth(tf::monthKeyAdd(month_, 1)); };
    monthLabel_->onClick = [this] {
        tf::Date t = ctx_.screenshotMode ? ctx_.today : tf::Date::today();
        SetMonth(t.monthKey());
    };
    header_->Right()->Add(prev, 0, wxALIGN_CENTER_VERTICAL);
    header_->Right()->Add(monthLabel_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 4);
    header_->Right()->Add(next, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new BudgetCanvas(this, this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
}

void BudgetView::SetMonth(int monthKey) {
    month_ = monthKey;
    Reload();
}

void BudgetView::Reload() {
    if (month_ == 0) month_ = (ctx_.screenshotMode ? ctx_.today : tf::Date::today()).monthKey();
    tf::BudgetEngine eng(*ctx_.ledger);
    data_ = eng.month(month_);
    monthLabel_->SetLabelText(theme::u8(tf::monthKeyLabel(month_, true)));
    header_->Layout();
    int cats = 0;
    for (auto& g : data_.groups) cats += static_cast<int>(g.lines.size());
    header_->SetSubtitle(wxString::Format("%d categories", cats) + wxString(L"  \x00B7  ") +
                         (data_.toBudget.cents < 0 ? "Over-assigned by " + theme::money(-data_.toBudget, true)
                                                   : theme::money(data_.toBudget, true) + " left to assign"));
    canvas_->Rebuild();
}

bool BudgetView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "edit") {
        canvas_->BeginEditFirst();
        return true;
    }
    long v;
    if (state.ToLong(&v) && v > 190001 && v < 300012) {
        SetMonth(static_cast<int>(v));
        return true;
    }
    return false;
}

void BudgetView::CommitAssigned(tf::Id categoryId, tf::Money amount) {
    tf::Money before = ctx_.ledger->budgetAssigned(categoryId, month_);
    if (before == amount) return;
    ctx_.run(tf::makeSetBudget(categoryId, month_, before, amount));
}
