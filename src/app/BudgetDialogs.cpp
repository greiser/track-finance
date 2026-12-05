#include "BudgetDialogs.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

#include "Budget.h"
#include "Budgets.h"
#include "Commands.h"
#include "Forms.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace budgetui {

namespace {

const wxString kDot = wxString(L"  \x00B7  ");

tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

void refresh(AppContext& ctx) {
    if (ctx.cmds && ctx.cmds->onChange) ctx.cmds->onChange();
}

wxString nameOf(const tf::Ledger& l, tf::Id id) {
    auto b = tf::getBudget(l, id);
    return b ? theme::u8(b->name) : wxString("?");
}

wxString quoted(const wxString& s) { return wxString(L"\x201C") + s + wxString(L"\x201D"); }

wxString menuSafe(wxString s) {
    s.Replace("&", "&&");
    return s;
}

// Runs a change to the set of budgets as one undoable snapshot command.
bool runOp(wxWindow* parent, AppContext& ctx, const std::string& label, std::function<void(tf::Ledger&)> op, wxString* error = nullptr) {
    try {
        ctx.run(tf::makeSnapshot(label, std::move(op)));
        return true;
    } catch (const std::exception& e) {
        ctx.ledger->reload();
        if (error) *error = theme::u8(e.what());
        else wxMessageBox(theme::u8(e.what()), theme::u8(label), wxICON_INFORMATION | wxOK, parent);
        return false;
    }
}

const wxString kMonthLong[] = {"January", "February", "March",     "April",   "May",      "June",
                               "July",    "August",   "September", "October", "November", "December"};

// A check box glyph (accent when on), 16 px.
void drawCheck(wxDC& dc, int x, int cy, bool on, bool partial = false) {
    auto& c = colors();
    wxRect r(x, cy - 8, 16, 16);
    if (on || partial) {
        theme::fillRoundRect(dc, r, 4, c.accent);
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        gc->SetPen(wxPen(c.accentText, 2));
        if (partial && !on) {
            gc->StrokeLine(r.x + 4, cy, r.x + 12, cy);
        } else {
            auto p = gc->CreatePath();
            p.MoveToPoint(r.x + 4, cy);
            p.AddLineToPoint(r.x + 7, cy + 3);
            p.AddLineToPoint(r.x + 12, cy - 3);
            gc->StrokePath(p);
        }
    } else {
        theme::fillRoundRect(dc, r, 4, c.surface, c.borderStrong);
    }
}

// ==================================================================== category checklist

// Categories with the amount each would get (a month), each with a check box. Group rows toggle
// their categories. Keyboard: Up/Down move, Space toggles, Home/End, Ctrl+A all; every category is
// an accessible check box named with its group and amount.
class CategoryChecklist : public wxWindow {
public:
    struct Item {
        tf::Id id = tf::kNoId;  // kNoId: group header
        wxString name, group;
        tf::Money perMonth;
        bool checked = true;
    };

    explicit CategoryChecklist(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &CategoryChecklist::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Clamp(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { if (focus_ < 0) focus_ = NextItem(-1, 1); Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * kRowH * 3;
            Clamp();
            Refresh();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = (e.GetY() + scroll_) / kRowH;
            if (i < 0 || i >= static_cast<int>(items_.size())) return;
            if (items_[i].id == tf::kNoId) ToggleGroup(i);
            else { focus_ = i; Toggle(i); }
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(items_.size());
            if (k == WXK_DOWN) { Move(NextItem(focus_, 1)); return; }
            if (k == WXK_UP) { Move(NextItem(focus_, -1)); return; }
            if (k == WXK_HOME) { Move(NextItem(-1, 1)); return; }
            if (k == WXK_END) { Move(NextItem(n, -1)); return; }
            if (k == WXK_PAGEDOWN) { int j = focus_; for (int s = 0; s < 10; ++s) j = NextItem(j, 1); Move(j); return; }
            if (k == WXK_PAGEUP) { int j = focus_; for (int s = 0; s < 10; ++s) j = NextItem(j, -1); Move(j); return; }
            if (k == WXK_SPACE) { if (focus_ >= 0) Toggle(focus_); return; }
            if (k == 'A' && e.ControlDown()) { SetAll(true); return; }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            if (id == 0) return wxString("Categories to budget");
            int i = ItemIndex(id);
            if (i < 0) return wxString();
            auto& it = items_[i];
            return it.name + ", " + it.group + ", " + theme::money(it.perMonth) + " a month";
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_CHECKBUTTON; };
        acc->count = [this] { return Checkable(); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            int i = ItemIndex(id);
            long s = wxACC_STATE_SYSTEM_FOCUSABLE;
            if (i >= 0 && items_[i].checked) s |= wxACC_STATE_SYSTEM_CHECKED;
            if (i == focus_ && HasFocus()) s |= wxACC_STATE_SYSTEM_FOCUSED;
            return s;
        };
        acc->value = [this](int id) {
            if (id != 0) return wxString();
            return wxString::Format("%d of %d checked", CheckedCount(), Checkable());
        };
        acc->rect = [this](int id) {
            int i = ItemIndex(id);
            return wxRect(0, i * kRowH - scroll_, GetClientSize().x, kRowH);
        };
        acc->action = [this](int id) {
            int i = ItemIndex(id);
            if (i >= 0) Toggle(i);
        };
        acc->actionName = [](int) { return wxString("Toggle"); };
        acc->focusedChild = [this] {
            int k = 0;
            for (int i = 0; i < static_cast<int>(items_.size()); ++i)
                if (items_[i].id != tf::kNoId) {
                    ++k;
                    if (i == focus_) return k;
                }
            return 0;
        };
        SetAccessible(acc);
    }

    std::function<void()> onChange;

    // Keeps the check state of categories already listed.
    void SetItems(std::vector<Item> items) {
        std::map<tf::Id, bool> was;
        for (auto& it : items_)
            if (it.id != tf::kNoId) was[it.id] = it.checked;
        for (auto& it : items)
            if (auto f = was.find(it.id); f != was.end()) it.checked = f->second;
        items_ = std::move(items);
        if (focus_ >= static_cast<int>(items_.size())) focus_ = -1;
        Clamp();
        Refresh();
    }
    const std::vector<Item>& Items() const { return items_; }
    void SetAll(bool on) {
        for (auto& it : items_) it.checked = on;
        Changed();
    }
    void CheckWithAmounts() {
        for (auto& it : items_)
            if (it.id != tf::kNoId) it.checked = !it.perMonth.isZero();
        Changed();
    }
    int CheckedCount() const {
        int n = 0;
        for (auto& it : items_) n += it.id != tf::kNoId && it.checked;
        return n;
    }
    int Checkable() const {
        int n = 0;
        for (auto& it : items_) n += it.id != tf::kNoId;
        return n;
    }

protected:
    wxSize DoGetBestClientSize() const override { return wxSize(360, 15 * kRowH); }

private:
    static constexpr int kRowH = 26;

    int ItemIndex(int accId) const {
        int k = 0;
        for (int i = 0; i < static_cast<int>(items_.size()); ++i)
            if (items_[i].id != tf::kNoId && ++k == accId) return i;
        return -1;
    }
    int NextItem(int from, int dir) const {
        int n = static_cast<int>(items_.size());
        for (int i = from + dir; i >= 0 && i < n; i += dir)
            if (items_[i].id != tf::kNoId) return i;
        return from >= 0 && from < n ? from : -1;
    }
    void Move(int i) {
        if (i < 0) return;
        focus_ = i;
        int top = i * kRowH, h = GetClientSize().y;
        if (top - kRowH < scroll_) scroll_ = std::max(0, top - kRowH);  // keep its group header in view
        else if (top + kRowH > scroll_ + h) scroll_ = top + kRowH - h;
        Clamp();
        Refresh();
    }
    void Clamp() {
        int maxS = std::max(0, static_cast<int>(items_.size()) * kRowH - GetClientSize().y);
        scroll_ = std::clamp(scroll_, 0, maxS);
    }
    void Toggle(int i) {
        items_[i].checked = !items_[i].checked;
        Changed();
    }
    void ToggleGroup(int i) {
        bool all = true;
        for (int j = i + 1; j < static_cast<int>(items_.size()) && items_[j].id != tf::kNoId; ++j) all &= items_[j].checked;
        for (int j = i + 1; j < static_cast<int>(items_.size()) && items_[j].id != tf::kNoId; ++j) items_[j].checked = !all;
        Changed();
    }
    void Changed() {
        Refresh();
        if (onChange) onChange();
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto sz = GetClientSize();
        const int amtRight = sz.x - 16;
        for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
            int y = i * kRowH - scroll_;
            if (y + kRowH < 0) continue;
            if (y > sz.y) break;
            auto& it = items_[i];
            int cy = y + kRowH / 2;
            if (it.id == tf::kNoId) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.surfaceAlt));
                dc.DrawRectangle(0, y, sz.x, kRowH);
                bool all = true, any = false;
                tf::Money sum;
                for (int j = i + 1; j < static_cast<int>(items_.size()) && items_[j].id != tf::kNoId; ++j) {
                    all &= items_[j].checked;
                    any |= items_[j].checked;
                    if (items_[j].checked) sum += items_[j].perMonth;
                }
                drawCheck(dc, 10, cy, all, any);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(theme::upper(it.name), 34, cy - dc.GetCharHeight() / 2);
                dc.SetFont(theme::font(Font::NumericBold));
                dc.SetTextForeground(sum.isZero() ? c.textFaint : c.textMuted);
                theme::drawTextRight(dc, theme::money(sum), amtRight, cy - dc.GetCharHeight() / 2);
                continue;
            }
            bool foc = i == focus_ && HasFocus() && theme::focusRings();
            if (foc) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(0, y, sz.x, kRowH);
            }
            drawCheck(dc, 22, cy, it.checked);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(it.checked ? c.text : c.textFaint);
            theme::drawTextEllipsized(dc, it.name, 46, cy - dc.GetCharHeight() / 2, amtRight - 46 - 90);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(!it.checked || it.perMonth.isZero() ? c.textFaint : c.text);
            theme::drawTextRight(dc, it.checked ? theme::money(it.perMonth) : wxString(L"\x2014"), amtRight, cy - dc.GetCharHeight() / 2);
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.45)));
            dc.DrawLine(46, y + kRowH - 1, sz.x, y + kRowH - 1);
        }
        int total = static_cast<int>(items_.size()) * kRowH;
        if (total > sz.y) {
            int th = std::max(30, sz.y * sz.y / total);
            int ty = (sz.y - th) * scroll_ / std::max(1, total - sz.y);
            theme::fillRoundRect(dc, wxRect(sz.x - 7, ty + 3, 4, th - 6), 2, c.borderStrong);
        }
        dc.SetPen(wxPen(c.border));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0, 0, sz.x, sz.y);
    }

    std::vector<Item> items_;
    int focus_ = -1;
    int scroll_ = 0;
};

// ==================================================================== new budget

class NewBudgetDialog : public ModalCard {
public:
    NewBudgetDialog(wxWindow* parent, AppContext& ctx)
        : ModalCard(parent, "New budget", "Its own amount for every category and month. Transactions, categories and balances are shared.", kW),
          ctx_(ctx) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        today_ = todayOf(ctx_);
        budgets_ = tf::listBudgets(L);

        auto* cols = new wxBoxSizer(wxHORIZONTAL);
        auto* left = new wxBoxSizer(wxVERTICAL);
        auto* right = new wxBoxSizer(wxVERTICAL);
        cols->Add(left, 0, wxEXPAND);
        cols->AddSpacer(28);
        cols->Add(right, 1, wxEXPAND);
        Content()->Add(cols, 1, wxEXPAND);

        auto section = [&](wxBoxSizer* s, const wxString& text) {
            auto* l = B->AddLabel(text);
            l->SetFont(theme::font(Font::SmallBold));
            l->SetForegroundColour(c.textMuted);
            s->Add(l, 0, wxLEFT, 2);
            return l;
        };

        // name
        section(left, "&Name");
        int year = today_.year();
        name_ = B->AddText(theme::u8(tf::suggestBudgetName(L, std::to_string(year) + " Budget")), 0, "e.g. Lean 2026, 2027 plan");
        name_->SetMinSize(wxSize(kLeftW - 2 * FormPanel::kFieldPad, -1));
        left->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        left->AddSpacer(8);

        // period
        section(left, "&Year and first month");
        auto* prow = new wxBoxSizer(wxHORIZONTAL);
        year_ = new PickerBox(B, "Year");
        std::vector<wxString> years;
        for (int y = year - 1; y <= year + 2; ++y) {
            years.push_back(wxString::Format("%d", y));
            yearValues_.push_back(y);
        }
        year_->SetItems(years, 1);
        year_->SetMinSize(wxSize(104, 36));
        prow->Add(year_, 0, wxALIGN_CENTER_VERTICAL);
        month_ = new PickerBox(B, "First month");
        std::vector<wxString> months(std::begin(kMonthLong), std::end(kMonthLong));
        month_->SetItems(months, 0);
        month_->SetMinSize(wxSize(140, 36));
        prow->Add(month_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
        periodNote_ = B->AddNote({}, c.textMuted);
        prow->Add(periodNote_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
        left->AddSpacer(6);
        left->Add(prow, 0, wxLEFT, 2);
        left->AddSpacer(18);

        // source
        section(left, "Start from");
        left->AddSpacer(8);
        optBlank_ = new wxRadioButton(B, wxID_ANY, "&Blank: every amount 0.00", wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
        optCopy_ = new wxRadioButton(B, wxID_ANY, "&Copy a budget");
        optActual_ = new wxRadioButton(B, wxID_ANY, "&Actual spending");
        for (auto* r : {optBlank_, optCopy_, optActual_}) {
            r->SetBackgroundColour(c.surface);
            r->SetFont(theme::font(Font::BodyBold));
        }
        left->Add(optCopy_, 0, wxLEFT, 4);
        left->AddSpacer(6);
        copyFrom_ = new PickerBox(B, "Budget to copy");
        std::vector<wxString> names;
        int activeIdx = 0;
        for (size_t i = 0; i < budgets_.size(); ++i) {
            names.push_back(theme::u8(budgets_[i].name) + wxString(L"   \x00B7   ") + theme::u8(tf::periodLabel(budgets_[i].startMonth, budgets_[i].months)));
            if (budgets_[i].id == L.activeBudget()) activeIdx = static_cast<int>(i);
        }
        copyFrom_->SetItems(names, activeIdx);
        copyFrom_->SetMinSize(wxSize(kLeftW - 28, 36));
        left->Add(copyFrom_, 0, wxLEFT, 28);
        left->AddSpacer(14);
        left->Add(optActual_, 0, wxLEFT, 4);
        left->AddSpacer(6);
        actual_ = new PickerBox(B, "Actual spending to use");
        actual_->SetMinSize(wxSize(kLeftW - 28, 36));
        left->Add(actual_, 0, wxLEFT, 28);
        auto* roundNote = B->AddNote(L"Per category, rounded to whole dollars; pay withholding left out.", c.textMuted);
        left->AddSpacer(4);
        left->Add(roundNote, 0, wxLEFT, 32);
        left->AddSpacer(14);
        left->Add(optBlank_, 0, wxLEFT, 4);
        left->AddSpacer(16);
        auto* srow = new wxBoxSizer(wxHORIZONTAL);
        scaleLabel_ = B->AddLabel("&Scale to");
        srow->Add(scaleLabel_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
        scale_ = B->AddText("100", wxTE_RIGHT);
        scale_->SetMinSize(wxSize(54, -1));
        srow->Add(scale_, 0, wxALL, FormPanel::kFieldPad);
        scaleNote_ = B->AddLabel(L"% of those amounts", true);
        srow->Add(scaleNote_, 0, wxALIGN_CENTER_VERTICAL);
        left->Add(srow, 0);

        // categories
        auto* chead = new wxBoxSizer(wxHORIZONTAL);
        auto* cl = B->AddLabel("Ca&tegories");
        cl->SetFont(theme::font(Font::SmallBold));
        cl->SetForegroundColour(c.textMuted);
        chead->Add(cl, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 2);
        list_ = new CategoryChecklist(B);
        chead->AddStretchSpacer(1);
        auto link = [&](const wxString& s, std::function<void()> f) {
            auto* b = new FlatButton(B, s, ButtonStyle::Ghost);
            b->onClick = std::move(f);
            chead->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 2);
            return b;
        };
        link("All", [this] { list_->SetAll(true); });
        link("None", [this] { list_->SetAll(false); });
        link("With amounts", [this] { list_->CheckWithAmounts(); });
        right->Add(chead, 0, wxEXPAND);
        right->AddSpacer(2);
        listHead_ = B->AddNote({}, c.textMuted);
        right->Add(listHead_, 0, wxLEFT | wxBOTTOM, 2);
        right->AddSpacer(6);
        list_->SetMinSize(wxSize(kRightW, 390));
        right->Add(list_, 1, wxEXPAND);

        summary_ = B->AddNote({}, c.text);
        summary_->SetFont(theme::font(Font::Body));
        Content()->AddSpacer(22);
        Content()->Add(summary_, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
        Content()->AddSpacer(10);
        B->AddCallout(summary_, c.accentSoft, theme::blend(c.accent, c.surface, 0.75));
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        Content()->Add(err_, 0, wxEXPAND | wxTOP, 4);

        auto* hint = B->AddNote(L"Enter creates it and opens it  \x00B7  Ctrl+Z undoes", c.textFaint);
        FooterLeft()->Add(hint, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, "Create budget", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        (budgets_.empty() ? optBlank_ : optCopy_)->SetValue(true);
        auto sync = [this](wxCommandEvent&) { Sync(); };
        for (auto* r : {optBlank_, optCopy_, optActual_}) r->Bind(wxEVT_RADIOBUTTON, sync);
        year_->onChange = [this](int) { Sync(); };
        month_->onChange = [this](int) { Sync(); };
        copyFrom_->onChange = [this](int) { optCopy_->SetValue(true); Sync(); };
        actual_->onChange = [this](int) { optActual_->SetValue(true); Sync(); };
        scale_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Sync(); });
        name_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Body()->SetError(name_, false); UpdateSummary(); });
        list_->onChange = [this] { UpdateSummary(); };
        initialFocus = name_;
        Sync();
    }

    // screenshot states
    wxTextCtrl* NameCtrl() { return name_; }
    void SetYear(int y) {
        for (size_t i = 0; i < yearValues_.size(); ++i)
            if (yearValues_[i] == y) year_->SetSelection(static_cast<int>(i));
        Sync();
    }
    void UseActualAverage(int months) {
        optActual_->SetValue(true);
        actual_->SetSelection(months == 3 ? 0 : months == 6 ? 1 : 2);
        Sync();
    }
    tf::Id Created() const { return created_; }

private:
    static constexpr int kW = 900;
    static constexpr int kLeftW = 400;
    static constexpr int kRightW = 410;

    tf::NewBudgetSpec Spec() const {
        tf::NewBudgetSpec s;
        s.name = theme::s8(name_->GetValue());
        int y = yearValues_[std::max(0, year_->Selection())];
        s.startMonth = y * 100 + std::max(0, month_->Selection()) + 1;
        s.months = 12;
        long pct = 100;
        if (!scale_->GetValue().Strip(wxString::both).ToLong(&pct)) pct = -1;
        s.scalePercent = static_cast<int>(pct);
        s.asOfMonth = today_.monthKey();
        s.created = today_.ymd;
        if (optCopy_->GetValue()) {
            s.source = tf::BudgetSource::Copy;
            int i = copyFrom_->Selection();
            s.copyFrom = i >= 0 && i < static_cast<int>(budgets_.size()) ? budgets_[i].id : tf::kNoId;
        } else if (optActual_->GetValue()) {
            int a = std::max(0, actual_->Selection());
            if (a == 3) {
                s.source = tf::BudgetSource::SameMonthsLastYear;
            } else {
                s.source = tf::BudgetSource::AverageMonths;
                s.avgMonths = a == 0 ? 3 : a == 1 ? 6 : 12;
            }
        } else {
            s.source = tf::BudgetSource::Blank;
            s.scalePercent = 100;
        }
        return s;
    }

    void Sync() {
        auto& L = *ctx_.ledger;
        tf::NewBudgetSpec s = Spec();
        periodNote_->SetLabel(theme::u8(tf::periodLabel(s.startMonth, 12)));
        // the actual-spending choices name their months
        {
            int sel = std::max(0, actual_->Selection());
            std::vector<wxString> items;
            for (int n : {3, 6, 12}) {
                tf::NewBudgetSpec t = s;
                t.avgMonths = n;
                auto [from, to] = tf::averageWindow(t);
                items.push_back(wxString::Format("Average of the last %d months  (", n) + theme::u8(tf::periodLabel(from, n)) + ")");
                (void)to;
            }
            items.push_back("Same months last year  (" + theme::u8(tf::periodLabel(tf::monthKeyAdd(s.startMonth, -12), 12)) + ")");
            actual_->SetItems(items, sel);
        }
        bool scaled = s.source != tf::BudgetSource::Blank;
        scale_->Enable(scaled);
        scaleLabel_->Enable(scaled);
        scaleNote_->Enable(scaled);
        // what each category would get
        tf::NewBudgetSpec plan = s;
        if (plan.scalePercent < 0) plan.scalePercent = 100;
        plan_ = s.source == tf::BudgetSource::Blank ? std::map<std::pair<tf::Id, int>, tf::Money>() : tf::planBudget(L, plan);
        std::map<tf::Id, int64_t> sum;
        tf::BudgetInfo period;
        period.startMonth = s.startMonth;
        period.months = 12;
        for (auto& [k, v] : plan_)
            if (period.covers(k.second)) sum[k.first] += v.cents;
        // the Budget view's envelopes, grouped as it groups them
        std::vector<CategoryChecklist::Item> items;
        auto month = tf::BudgetEngine(L).month(today_.monthKey());
        for (auto& g : month.groups) {
            std::vector<CategoryChecklist::Item> lines;
            for (auto& ln : g.lines) {
                auto* cat = L.account(ln.categoryId);
                if (!cat || cat->hidden) continue;
                CategoryChecklist::Item it;
                it.id = cat->id;
                it.name = theme::u8(cat->name);
                it.group = theme::u8(g.name);
                int64_t v = sum.count(cat->id) ? sum[cat->id] : 0;
                it.perMonth = tf::Money(v >= 0 ? (v + 6) / 12 : -((-v + 6) / 12));
                lines.push_back(it);
            }
            if (lines.empty()) continue;
            CategoryChecklist::Item h;
            h.name = theme::u8(g.name);
            items.push_back(h);
            items.insert(items.end(), lines.begin(), lines.end());
        }
        list_->SetItems(std::move(items));
        UpdateSummary();
    }

    void UpdateSummary() {
        tf::NewBudgetSpec s = Spec();
        std::set<tf::Id> on;
        for (auto& it : list_->Items())
            if (it.id != tf::kNoId && it.checked) on.insert(it.id);
        tf::BudgetInfo period;
        period.startMonth = s.startMonth;
        period.months = 12;
        tf::Money total;
        std::set<tf::Id> withAmount;
        for (auto& [k, v] : plan_)
            if (on.count(k.first) && period.covers(k.second)) {
                total += v;
                if (!v.isZero()) withAmount.insert(k.first);
            }
        tf::Money perMonth((total.cents + 6) / 12);
        bool varies = s.source == tf::BudgetSource::Copy || s.source == tf::BudgetSource::SameMonthsLastYear;
        listHead_->SetLabel(wxString::Format("%d of %d checked", list_->CheckedCount(), list_->Checkable()) + kDot +
                            (varies ? "average amount a month" : "amount every month"));
        wxString nm = name_->GetValue().Strip(wxString::both);
        wxString pctTail = s.scalePercent != 100 && s.scalePercent >= 0 ? wxString::Format(" at %d%%", s.scalePercent) : wxString();
        wxString what;
        switch (s.source) {
            case tf::BudgetSource::Blank: what = "starting blank"; break;
            case tf::BudgetSource::Copy: what = "copied from " + quoted(nameOf(*ctx_.ledger, s.copyFrom)) + pctTail; break;
            case tf::BudgetSource::AverageMonths: {
                auto [from, to] = tf::averageWindow(s);
                (void)to;
                what = "from average spending in " + theme::u8(tf::periodLabel(from, s.avgMonths)) + pctTail;
                break;
            }
            case tf::BudgetSource::SameMonthsLastYear: what = "from the same months last year" + pctTail; break;
        }
        wxString line = quoted(nm.empty() ? wxString("New budget") : nm) + ", " + theme::u8(tf::periodLabel(s.startMonth, 12)) + ", " + what + ".";
        if (s.source != tf::BudgetSource::Blank)
            line += "\n" + wxString::Format("%d categor%s", static_cast<int>(withAmount.size()), withAmount.size() == 1 ? "y" : "ies") + kDot +
                    theme::money(perMonth, true) + " a month" + kDot + theme::money(total, true) + " for the year";
        else
            line += "\nEvery category starts at 0.00; type amounts in the Budget view.";
        summary_->SetLabel(line);
        summary_->Wrap(kW - 56 - 2 * (FormPanel::kFieldPad + 4));
        Body()->Layout();
        Body()->Refresh();
    }

    void Submit() {
        auto& L = *ctx_.ledger;
        tf::NewBudgetSpec s = Spec();
        for (auto& it : list_->Items())
            if (it.id != tf::kNoId && it.checked) s.categories.push_back(it.id);
        if (s.categories.empty() && s.source != tf::BudgetSource::Blank) {
            Fail("Check at least one category.");
            list_->SetFocus();
            return;
        }
        if (static_cast<int>(s.categories.size()) == list_->Checkable()) s.categories.clear();  // all of them
        if (auto why = tf::newBudgetProblem(L, s); !why.empty()) {
            Fail(theme::u8(why));
            if (why.find("percentage") != std::string::npos) {
                scale_->SetFocus();
                scale_->SelectAll();
            } else if (why.find("name") != std::string::npos || why.find("budget called") != std::string::npos) {
                Body()->SetError(name_, true);
                name_->SetFocus();
                name_->SelectAll();
            }
            return;
        }
        tf::Id made = tf::kNoId;
        wxString err;
        if (!runOp(this, ctx_, "New Budget", [s, &made](tf::Ledger& l) {
                made = tf::createBudget(l, s);
                l.setActiveBudget(made);
            }, &err)) {
            Fail(err);
            return;
        }
        created_ = made;
        auto sum = tf::summarizeBudget(L, made);
        status(ctx_, wxString::Format(L"Created and opened %s: %d categories, %s a month.  Ctrl+Z undoes this.", quoted(theme::u8(s.name)),
                                      sum.categories, theme::money(sum.perMonth, true)));
        Accept();
    }

    void Fail(const wxString& why) {
        err_->SetLabel(why);
        err_->Wrap(kW - 56);
        err_->Show();
        Body()->Layout();
        Refit();
    }

    AppContext& ctx_;
    tf::Date today_;
    std::vector<tf::BudgetInfo> budgets_;
    std::vector<int> yearValues_;
    std::map<std::pair<tf::Id, int>, tf::Money> plan_;
    wxTextCtrl* name_ = nullptr;
    PickerBox* year_ = nullptr;
    PickerBox* month_ = nullptr;
    wxStaticText* periodNote_ = nullptr;
    wxRadioButton* optBlank_ = nullptr;
    wxRadioButton* optCopy_ = nullptr;
    wxRadioButton* optActual_ = nullptr;
    PickerBox* copyFrom_ = nullptr;
    PickerBox* actual_ = nullptr;
    wxStaticText* scaleLabel_ = nullptr;
    wxStaticText* scaleNote_ = nullptr;
    wxTextCtrl* scale_ = nullptr;
    CategoryChecklist* list_ = nullptr;
    wxStaticText* listHead_ = nullptr;
    wxStaticText* summary_ = nullptr;
    wxStaticText* err_ = nullptr;
    FlatButton* primary_ = nullptr;
    tf::Id created_ = tf::kNoId;
};

// ==================================================================== rename

class RenameDialog : public ModalCard {
public:
    RenameDialog(wxWindow* parent, AppContext& ctx, tf::Id id) : ModalCard(parent, "Rename budget", {}, 460), ctx_(ctx), id_(id) {
        auto& c = colors();
        auto* B = Body();
        auto b = tf::getBudget(*ctx_.ledger, id_);
        SetHeading(L"Rename " + quoted(b ? theme::u8(b->name) : wxString()), b ? theme::u8(tf::periodLabel(b->startMonth, b->months)) : wxString());
        auto* l = B->AddLabel("&Name");
        Content()->Add(l, 0, wxLEFT, 2);
        name_ = B->AddText(b ? theme::u8(b->name) : wxString());
        Content()->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        Content()->Add(err_, 0, wxEXPAND | wxTOP, 4);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, "Rename", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = name_;
    }

private:
    void Submit() {
        std::string nm = theme::s8(name_->GetValue());
        auto b = tf::getBudget(*ctx_.ledger, id_);
        if (b && nm == b->name) { Cancel(); return; }
        if (auto why = tf::budgetNameProblem(*ctx_.ledger, nm, id_); !why.empty()) { Fail(theme::u8(why)); return; }
        wxString err;
        tf::Id id = id_;
        if (!runOp(this, ctx_, "Rename Budget", [id, nm](tf::Ledger& l) { tf::renameBudget(l, id, nm); }, &err)) { Fail(err); return; }
        status(ctx_, L"Renamed to " + quoted(theme::u8(nm)) + L".  Ctrl+Z undoes this.");
        Accept();
    }
    void Fail(const wxString& why) {
        Body()->SetError(name_, true);
        err_->SetLabel(why);
        err_->Wrap(400);
        err_->Show();
        Body()->Layout();
        Refit();
        name_->SetFocus();
        name_->SelectAll();
    }
    AppContext& ctx_;
    tf::Id id_;
    wxTextCtrl* name_ = nullptr;
    wxStaticText* err_ = nullptr;
};

// ==================================================================== budgets manager

// The book's budgets with what tells them apart: period, categories, the amount a month and for
// the period, and this month's To Budget under each. Up/Down select; every row is an accessible
// list item that reads all of it.
class BudgetList : public wxWindow {
public:
    struct Row {
        tf::BudgetInfo info;
        tf::BudgetSummary sum;
        tf::Money toBudget;
        bool active = false, isDefault = false;
    };

    BudgetList(wxWindow* parent, int monthKey)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), month_(monthKey) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &BudgetList::OnPaint, this);
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = (e.GetY() - kHeadH) / kRowH;
            if (e.GetY() >= kHeadH && i >= 0 && i < static_cast<int>(rows_.size())) Select(i);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int i = (e.GetY() - kHeadH) / kRowH;
            if (e.GetY() >= kHeadH && i >= 0 && i < static_cast<int>(rows_.size()) && onOpen) onOpen();
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(rows_.size());
            if (k == WXK_DOWN) { if (sel_ + 1 < n) Select(sel_ + 1); return; }
            if (k == WXK_UP) { if (sel_ > 0) Select(sel_ - 1); return; }
            if (k == WXK_HOME && n) { Select(0); return; }
            if (k == WXK_END && n) { Select(n - 1); return; }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            if (id == 0) return wxString("Budgets");
            if (id < 1 || id > static_cast<int>(rows_.size())) return wxString();
            return Describe(rows_[id - 1]);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->count = [this] { return static_cast<int>(rows_.size()); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->value = [this](int id) {
            return id == 0 && sel_ >= 0 && sel_ < static_cast<int>(rows_.size()) ? theme::u8(rows_[sel_].info.name) : wxString();
        };
        acc->rect = [this](int id) { return wxRect(0, kHeadH + (id - 1) * kRowH, GetClientSize().x, kRowH); };
        acc->action = [this](int id) {
            if (id >= 1) Select(id - 1);
        };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
    }

    std::function<void()> onSelect, onOpen;

    void Load(const tf::Ledger& L) {
        tf::Id keep = Selected();
        rows_.clear();
        tf::Id def = tf::defaultBudget(L);
        for (auto& b : tf::listBudgets(L)) {
            Row r;
            r.info = b;
            r.sum = tf::summarizeBudget(L, b.id);
            r.toBudget = tf::BudgetEngine(L, b.id).month(month_).toBudget;
            r.active = b.id == L.activeBudget();
            r.isDefault = b.id == def;
            rows_.push_back(r);
        }
        sel_ = -1;
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].info.id == keep) sel_ = static_cast<int>(i);
        if (sel_ < 0)
            for (size_t i = 0; i < rows_.size(); ++i)
                if (rows_[i].active) sel_ = static_cast<int>(i);
        if (sel_ < 0 && !rows_.empty()) sel_ = 0;
        SetMinSize(wxSize(-1, kHeadH + std::max<int>(3, static_cast<int>(rows_.size())) * kRowH + 1));
        Refresh();
    }
    void SelectId(tf::Id id) {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].info.id == id) Select(static_cast<int>(i));
    }
    tf::Id Selected() const { return sel_ >= 0 && sel_ < static_cast<int>(rows_.size()) ? rows_[sel_].info.id : tf::kNoId; }
    const Row* SelectedRow() const { return sel_ >= 0 && sel_ < static_cast<int>(rows_.size()) ? &rows_[sel_] : nullptr; }
    size_t Count() const { return rows_.size(); }

private:
    static constexpr int kHeadH = 34;
    static constexpr int kRowH = 60;

    wxString MonthShort() const {
        static const char* m[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        return m[(month_ % 100) - 1];
    }
    wxString Describe(const Row& r) const {
        wxString s = theme::u8(r.info.name);
        if (r.active && r.isDefault) s += " (open, default)";
        else if (r.active) s += " (open)";
        else if (r.isDefault) s += " (default)";
        s += ", " + theme::u8(tf::periodLabel(r.info.startMonth, r.info.months));
        s += wxString::Format(", %d categories, %s a month, %s for the period, To Budget in %s %s", r.sum.categories,
                              theme::money(r.sum.perMonth), theme::money(r.sum.total), MonthShort(), theme::money(r.toBudget));
        return s;
    }
    void Select(int i) {
        if (i == sel_) return;
        sel_ = i;
        Refresh();
        if (onSelect) onSelect();
    }

    struct Cols { int name, cats, month, period, toBudget; };
    Cols Columns() const {
        int W = GetClientSize().x;
        Cols c;
        c.toBudget = W - 20;
        c.period = c.toBudget - 150;
        c.month = c.period - 130;
        c.cats = c.month - 116;
        c.name = 52;
        return c;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto sz = GetClientSize();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto cols = Columns();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(0, 0, sz.x, kHeadH);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kHeadH - dc.GetCharHeight()) / 2;
        dc.DrawText("BUDGET", cols.name, hy);
        theme::drawTextRight(dc, "CATEGORIES", cols.cats, hy);
        theme::drawTextRight(dc, "A MONTH", cols.month, hy);
        theme::drawTextRight(dc, "FOR THE PERIOD", cols.period, hy);
        theme::drawTextRight(dc, "TO BUDGET, " + theme::upper(MonthShort()), cols.toBudget, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, kHeadH - 1, sz.x, kHeadH - 1);

        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            auto& r = rows_[i];
            int y = kHeadH + i * kRowH;
            if (i == sel_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(0, y, sz.x, kRowH);
                dc.SetBrush(wxBrush(c.accent));
                dc.DrawRectangle(0, y, 3, kRowH);
            }
            // the budget the Budget view shows: a filled radio dot
            int cx = 26, cy = y + kRowH / 2;
            if (r.active) {
                theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.accent);
                theme::fillRoundRect(dc, wxRect(cx - 3, cy - 3, 6, 6), 3, c.accentText);
            } else {
                theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.surface, c.borderStrong);
            }
            int ty = y + 11;
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            wxString nm = theme::u8(r.info.name);
            int maxName = cols.cats - 90 - cols.name - 150;
            theme::drawTextEllipsized(dc, nm, cols.name, ty, maxName);
            int bx = cols.name + std::min(maxName, dc.GetTextExtent(nm).x) + 10;
            auto badge = [&](const wxString& s, const wxColour& fill, const wxColour& fg) {
                dc.SetFont(theme::font(Font::SmallBold));
                auto ts = dc.GetTextExtent(s);
                wxRect br(bx, ty + 1, ts.x + 14, ts.y + 2);
                theme::fillRoundRect(dc, br, br.height / 2, fill);
                dc.SetTextForeground(fg);
                dc.DrawText(s, br.x + 7, br.y + 1);
                bx += br.width + 6;
            };
            if (r.active) badge("OPEN", c.accent, c.accentText);
            if (r.isDefault) badge("DEFAULT", c.positiveSoft, c.positive);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString sub = theme::u8(tf::periodLabel(r.info.startMonth, r.info.months));
            if (r.info.created) sub += kDot + "created " + theme::date(tf::Date(r.info.created));
            if (!r.info.notes.empty()) sub += kDot + theme::u8(r.info.notes);
            theme::drawTextEllipsized(dc, sub, cols.name, ty + 23, cols.cats - 70 - cols.name);
            dc.SetFont(theme::font(Font::Numeric));
            int ny = cy - dc.GetCharHeight() / 2;
            dc.SetTextForeground(r.sum.categories ? c.text : c.textFaint);
            theme::drawTextRight(dc, wxString::Format("%d", r.sum.categories), cols.cats, ny);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(r.sum.total.isZero() ? c.textFaint : c.text);
            theme::drawTextRight(dc, theme::money(r.sum.perMonth), cols.month, ny);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(r.sum.total.isZero() ? c.textFaint : c.textMuted);
            theme::drawTextRight(dc, theme::money(r.sum.total), cols.period, ny);
            dc.SetFont(theme::font(Font::NumericBold));
            wxString tb = r.toBudget.cents < 0 ? wxString(L"\x2212") + theme::money(-r.toBudget) : theme::money(r.toBudget);
            dc.SetTextForeground(r.toBudget.cents < 0 ? c.negative : r.toBudget.isZero() ? c.text : c.positive);
            theme::drawTextRight(dc, tb, cols.toBudget, ny);
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.3)));
            dc.DrawLine(0, y + kRowH - 1, sz.x, y + kRowH - 1);
        }
        dc.SetPen(wxPen(c.border));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0, 0, sz.x, sz.y);
    }

    int month_;
    std::vector<Row> rows_;
    int sel_ = -1;
};

class ManageDialog : public ModalCard {
public:
    ManageDialog(wxWindow* parent, AppContext& ctx) : ModalCard(parent, "Budgets", {}, kW), ctx_(ctx) {
        auto& c = colors();
        auto* B = Body();
        list_ = new BudgetList(B, todayOf(ctx_).monthKey());
        Content()->Add(list_, 0, wxEXPAND);
        Content()->AddSpacer(12);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto btn = [&](const wxString& label, const wxString& acc, ButtonStyle st, std::function<void()> f) {
            auto* b = new FlatButton(B, label, st);
            b->SetAccessibleName(acc);
            b->onClick = std::move(f);
            row->Add(b, 0, wxRIGHT, 6);
            return b;
        };
        btn("New budget...", "New budget (Insert)", ButtonStyle::Secondary, [this] { New(); });
        rename_ = btn("Rename...", "Rename (F2)", ButtonStyle::Secondary, [this] { Rename(); });
        dup_ = btn("Duplicate", "Duplicate (Ctrl+D)", ButtonStyle::Secondary, [this] { Duplicate(); });
        default_ = btn("Make default", "Make default", ButtonStyle::Secondary, [this] { MakeDefault(); });
        row->AddStretchSpacer(1);
        del_ = new FlatButton(B, "Delete", ButtonStyle::Danger);
        del_->SetAccessibleName("Delete (Delete key)");
        del_->onClick = [this] { Delete(); };
        row->Add(del_, 0);
        Content()->Add(row, 0, wxEXPAND);
        Content()->AddSpacer(12);
        note_ = B->AddNote({}, c.textMuted);
        Content()->Add(note_, 0, wxEXPAND | wxLEFT, 2);

        undo_ = new FlatButton(B, "Undo", ButtonStyle::Ghost);
        undo_->onClick = [this] { Undo(); };
        undo_->Hide();
        FooterLeft()->Add(undo_, 0, wxALIGN_CENTER_VERTICAL);
        hint_ = B->AddNote(L"Enter opens  \x00B7  F2 rename  \x00B7  Ctrl+D duplicate  \x00B7  Del delete  \x00B7  Ctrl+Z undo", c.textFaint);
        FooterLeft()->Add(hint_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        auto* close = new FlatButton(B, "Close", ButtonStyle::Secondary);
        open_ = new FlatButton(B, "Open budget", ButtonStyle::Primary);
        close->onClick = [this] { Cancel(); };
        open_->onClick = [this] { Open(); };
        FooterRight()->Add(close, 0);
        FooterRight()->Add(open_, 0, wxLEFT, 8);
        onAccept = [this] { Open(); };
        list_->onSelect = [this] { Sync(); };
        list_->onOpen = [this] { Open(); };

        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            bool inText = dynamic_cast<wxTextCtrl*>(FindFocus()) != nullptr;
            if (!inText) {
                if (k == 'Z' && e.GetModifiers() == wxMOD_CONTROL) { Undo(); return; }
                if (k == 'Y' && e.GetModifiers() == wxMOD_CONTROL) { Redo(); return; }
                if (k == 'D' && e.GetModifiers() == wxMOD_CONTROL) { Duplicate(); return; }
                if (k == 'N' && e.GetModifiers() == wxMOD_CONTROL) { New(); return; }
                if (!e.HasAnyModifiers()) {
                    if (k == WXK_F2) { Rename(); return; }
                    if (k == WXK_DELETE || k == WXK_NUMPAD_DELETE) { Delete(); return; }
                    if (k == WXK_INSERT || k == WXK_NUMPAD_INSERT) { New(); return; }
                }
            }
            e.Skip();
        });
        list_->Load(*ctx_.ledger);
        Sync();
        initialFocus = list_;
    }

    BudgetList* List() { return list_; }

private:
    static constexpr int kW = 860;

    void Sync() {
        size_t n = list_->Count();
        SetHeading("Budgets", wxString::Format("%d budget%s in this book", static_cast<int>(n), n == 1 ? "" : "s") + kDot +
                                  "each keeps its own amounts; transactions, categories and balances are shared");
        auto* r = list_->SelectedRow();
        bool has = r != nullptr;
        wxString nm = has ? theme::u8(r->info.name) : wxString();
        rename_->SetEnabledLook(has);
        dup_->SetEnabledLook(has);
        default_->SetEnabledLook(has && !r->isDefault);
        default_->SetLabelText(has && r->isDefault ? "Default" : "Make default");
        del_->SetEnabledLook(has && n > 1);
        open_->SetEnabledLook(has);
        open_->SetLabelText(has && r->active ? "Back to budget" : "Open budget");
        wxString note;
        if (has) {
            note = quoted(nm) + (r->active ? " is open in the Budget view." : " is not open; Enter opens it.");
            if (r->isDefault) note += " Default: reports start with it, and it opens if the open budget is deleted.";
            if (n == 1) note += " It is the only budget, so it cannot be deleted.";
        }
        note_->SetForegroundColour(colors().textMuted);
        note_->SetLabel(note);
        note_->Wrap(kW - 56);
        bool canUndo = ctx_.cmds->canUndo() && didSomething_;
        undo_->Show(canUndo);
        if (canUndo) undo_->SetLabelText("Undo " + theme::u8(ctx_.cmds->undoLabel()).Lower());
        hint_->Show(!canUndo);
        Body()->Layout();
        Body()->Refresh();
    }
    void After(tf::Id select) {
        didSomething_ = true;
        list_->Load(*ctx_.ledger);
        if (select != tf::kNoId) list_->SelectId(select);
        Sync();
        Refit();
        list_->SetFocus();
    }
    void New() {
        if (budgetui::NewBudget(this, ctx_) != tf::kNoId) Accept();  // created and opened in the Budget view
        else list_->SetFocus();
    }
    void Rename() {
        tf::Id id = list_->Selected();
        if (id == tf::kNoId) return;
        if (budgetui::RenameBudget(this, ctx_, id)) After(id);
        else list_->SetFocus();
    }
    void Duplicate() {
        tf::Id id = list_->Selected();
        if (id == tf::kNoId) return;
        auto& L = *ctx_.ledger;
        auto b = tf::getBudget(L, id);
        std::string nm = tf::suggestBudgetName(L, b->name);
        tf::Id made = tf::kNoId;
        int created = todayOf(ctx_).ymd;
        if (!runOp(this, ctx_, "Duplicate Budget", [id, nm, created, &made](tf::Ledger& l) { made = tf::duplicateBudget(l, id, nm, created); }))
            return;
        status(ctx_, L"Duplicated as " + quoted(theme::u8(nm)) + L".  F2 renames it; Ctrl+Z undoes.");
        After(made);
    }
    void MakeDefault() {
        tf::Id id = list_->Selected();
        if (id == tf::kNoId || id == tf::defaultBudget(*ctx_.ledger)) return;
        if (!runOp(this, ctx_, "Set Default Budget", [id](tf::Ledger& l) { tf::setDefaultBudget(l, id); })) return;
        After(id);
    }
    void Delete() {
        tf::Id id = list_->Selected();
        if (id == tf::kNoId) return;
        if (list_->Count() <= 1) {
            note_->SetLabel("This is the book's only budget. Create another one before deleting it.");
            note_->SetForegroundColour(colors().negative);
            Body()->Layout();
            Body()->Refresh();
            return;
        }
        if (budgetui::DeleteBudget(this, ctx_, id)) After(tf::kNoId);
    }
    void Undo() {
        if (!ctx_.cmds->canUndo()) return;
        wxString lbl = theme::u8(ctx_.cmds->undoLabel());
        ctx_.cmds->undo();
        status(ctx_, wxString::Format(L"Undid \x201C%s\x201D.  Ctrl+Y redoes it.", lbl));
        After(tf::kNoId);
    }
    void Redo() {
        if (!ctx_.cmds->canRedo()) return;
        ctx_.cmds->redo();
        After(tf::kNoId);
    }
    void Open() {
        tf::Id id = list_->Selected();
        if (id == tf::kNoId) return;
        budgetui::SwitchTo(ctx_, id);
        Accept();
    }

    AppContext& ctx_;
    BudgetList* list_ = nullptr;
    FlatButton* rename_ = nullptr;
    FlatButton* dup_ = nullptr;
    FlatButton* default_ = nullptr;
    FlatButton* del_ = nullptr;
    FlatButton* open_ = nullptr;
    FlatButton* undo_ = nullptr;
    wxStaticText* note_ = nullptr;
    wxStaticText* hint_ = nullptr;
    bool didSomething_ = false;
};

}  // namespace

// ==================================================================== public

tf::Id NewBudget(wxWindow* parent, AppContext& ctx) {
    NewBudgetDialog dlg(parent, ctx);
    if (dlg.RunModal() == wxID_OK) {
        refresh(ctx);
        if (ctx.navigate) ctx.navigate(NavRequest{ViewId::Budget});
        return dlg.Created();
    }
    return tf::kNoId;
}

void ManageBudgets(wxWindow* parent, AppContext& ctx) {
    ManageDialog dlg(parent, ctx);
    dlg.RunModal();
    refresh(ctx);
}

bool RenameBudget(wxWindow* parent, AppContext& ctx, tf::Id id) {
    if (!tf::getBudget(*ctx.ledger, id)) return false;
    RenameDialog dlg(parent, ctx, id);
    return dlg.RunModal() == wxID_OK;
}

tf::Id DuplicateBudget(AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    auto b = tf::getBudget(L, id);
    if (!b) return tf::kNoId;
    std::string nm = tf::suggestBudgetName(L, b->name);
    tf::Id made = tf::kNoId;
    int created = todayOf(ctx).ymd;
    if (!runOp(nullptr, ctx, "Duplicate Budget", [id, nm, created, &made](tf::Ledger& l) {
            made = tf::duplicateBudget(l, id, nm, created);
            l.setActiveBudget(made);
        }))
        return tf::kNoId;
    status(ctx, L"Duplicated " + quoted(theme::u8(b->name)) + L" as " + quoted(theme::u8(nm)) + L" and opened it.  Ctrl+Z undoes this.");
    return made;
}

bool DeleteBudget(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    auto b = tf::getBudget(L, id);
    if (!b) return false;
    if (!ConfirmDelete(parent, quoted(theme::u8(b->name)), "Its amounts for every category go with it.")) return false;
    if (!runOp(parent, ctx, "Delete Budget", [id](tf::Ledger& l) { tf::deleteBudget(l, id); })) return false;
    status(ctx, L"Deleted " + quoted(theme::u8(b->name)) + L" and its amounts.  Ctrl+Z brings it back.");
    return true;
}

void SetDefault(AppContext& ctx, tf::Id id) {
    if (id == tf::defaultBudget(*ctx.ledger)) return;
    if (runOp(nullptr, ctx, "Set Default Budget", [id](tf::Ledger& l) { tf::setDefaultBudget(l, id); }))
        status(ctx, quoted(nameOf(*ctx.ledger, id)) + L" is now the default budget.");
}

void SwitchTo(AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    if (!tf::getBudget(L, id)) return;
    if (std::atoll(L.meta("budget_compare", "0").c_str()) == id) L.setMeta("budget_compare", "0");
    if (L.activeBudget() != id) {
        L.setActiveBudget(id);
        status(ctx, L"Showing " + quoted(nameOf(L, id)) + L".");
    }
    refresh(ctx);
}

tf::Id CompareBudget(const tf::Ledger& l) {
    tf::Id id = std::atoll(l.meta("budget_compare", "0").c_str());
    if (id == l.activeBudget() || !tf::getBudget(l, id)) return tf::kNoId;
    return id;
}

void SetCompare(AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    L.setMeta("budget_compare", std::to_string(id == tf::kNoId ? 0 : id));
    L.touch();
    if (id != tf::kNoId) status(ctx, L"Comparing with " + quoted(nameOf(L, id)) + L": its amounts are in the column beside Budgeted.");
    else status(ctx, "Comparison closed.");
    refresh(ctx);
}

void AppendBudgetItems(wxMenu& m, AppContext& ctx, int base, bool acc) {
    auto& L = *ctx.ledger;
    auto all = tf::listBudgets(L);
    tf::Id active = L.activeBudget(), cmp = CompareBudget(L), def = tf::defaultBudget(L);
    for (size_t i = 0; i < all.size() && i < 50; ++i) {
        wxString label = menuSafe(theme::u8(all[i].name));
        if (all[i].id == def) label += "  (default)";
        if (i < 9) label = wxString::Format("&%d  ", static_cast<int>(i) + 1) + label + (acc ? wxString::Format("\tCtrl+Alt+%d", static_cast<int>(i) + 1) : wxString());
        m.AppendCheckItem(base + static_cast<int>(i), label)->Check(all[i].id == active);
    }
    m.AppendSeparator();
    auto* cmpMenu = new wxMenu;
    cmpMenu->AppendCheckItem(base + 50, "&No comparison")->Check(cmp == tf::kNoId);
    cmpMenu->AppendSeparator();
    for (size_t i = 0; i < all.size() && i < 49; ++i) {
        if (all[i].id == active) continue;
        cmpMenu->AppendCheckItem(base + 51 + static_cast<int>(i), menuSafe(theme::u8(all[i].name)))->Check(all[i].id == cmp);
    }
    m.AppendSubMenu(cmpMenu, "C&ompare With");
    m.AppendSeparator();
    wxString an = menuSafe(nameOf(L, active));
    m.Append(base + 100, acc ? "&New Budget...\tCtrl+Alt+B" : "&New budget...\tCtrl+Alt+B");
    m.Append(base + 101, wxString(L"D&uplicate \x201C") + an + wxString(L"\x201D"));
    m.Append(base + 102, wxString(L"&Rename \x201C") + an + wxString(L"\x201D..."));
    m.Append(base + 104, wxString(L"Make \x201C") + an + wxString(L"\x201D the De&fault"))->Enable(active != def);
    m.Append(base + 103, wxString(L"&Delete \x201C") + an + wxString(L"\x201D"))->Enable(all.size() > 1);
    m.AppendSeparator();
    m.Append(base + 105, acc ? "&Manage Budgets...\tCtrl+Alt+M" : "&Manage budgets...\tCtrl+Alt+M");
}

bool HandleBudgetItem(int choice, wxWindow* parent, AppContext& ctx, int base) {
    if (choice < base || choice >= base + kMenuSpan) return false;
    auto& L = *ctx.ledger;
    auto all = tf::listBudgets(L);
    int k = choice - base;
    tf::Id active = L.activeBudget();
    if (k < 50) {
        if (k < static_cast<int>(all.size())) {
            SwitchTo(ctx, all[k].id);
            if (ctx.navigate) ctx.navigate(NavRequest{ViewId::Budget});
        }
    } else if (k == 50) {
        SetCompare(ctx, tf::kNoId);
    } else if (k < 100) {
        int i = k - 51;
        if (i < static_cast<int>(all.size())) {
            SetCompare(ctx, all[i].id);
            if (ctx.navigate) ctx.navigate(NavRequest{ViewId::Budget});
        }
    } else if (k == 100) {
        NewBudget(parent, ctx);
    } else if (k == 101) {
        DuplicateBudget(ctx, active);
    } else if (k == 102) {
        RenameBudget(parent, ctx, active);
    } else if (k == 103) {
        DeleteBudget(parent, ctx, active);
    } else if (k == 104) {
        SetDefault(ctx, active);
    } else if (k == 105) {
        ManageBudgets(parent, ctx);
    }
    return true;
}

void AddShotBudgets(tf::Ledger& l, tf::Date today) {
    if (tf::listBudgets(l).size() > 1) return;
    tf::Id orig = l.activeBudget();
    tf::NewBudgetSpec lean;
    lean.name = "Lean 2026";
    lean.startMonth = 202601;
    lean.source = tf::BudgetSource::Copy;
    lean.copyFrom = orig;
    lean.scalePercent = 90;
    lean.created = today.ymd;
    tf::createBudget(l, lean);
    tf::NewBudgetSpec draft;
    draft.name = "2027 draft";
    draft.startMonth = 202701;
    draft.source = tf::BudgetSource::AverageMonths;
    draft.avgMonths = 3;
    draft.asOfMonth = today.monthKey();
    draft.created = today.ymd;
    tf::createBudget(l, draft);
    l.setActiveBudget(orig);
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    if (which == "budget_list") {
        auto* d = new ManageDialog(frame, ctx);
        d->ShowStatic();
        d->List()->SetFocus();
        return d;
    }
    if (which == "budget_new") {
        auto* d = new NewBudgetDialog(frame, ctx);
        d->SetYear(2027);
        d->UseActualAverage(3);
        d->NameCtrl()->SetValue("2027 Plan");
        d->ShowStatic();
        d->Body()->forcedFocus = d->NameCtrl();
        d->NameCtrl()->SetFocus();
        d->NameCtrl()->SetInsertionPointEnd();
        return d;
    }
    return nullptr;
}

}  // namespace budgetui
