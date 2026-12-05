#include "CategoryDialogs.h"

#include <wx/checkbox.h>
#include <wx/clipbrd.h>
#include <wx/scrolwin.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>

#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "CategoryOps.h"
#include "Commands.h"
#include "Export.h"
#include "Forms.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace catui {

namespace {

constexpr int kLabelW = 118;
constexpr int kFormW = 620;
const wxString kSep = wxString(L" \x203A ");

const wxFont& glyphFont(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) {
        wxFont base = theme::font(Font::Icon);
        it = cache.emplace(pt, wxFont(wxFontInfo(pt).FaceName(base.GetFaceName()))).first;
    }
    return it->second;
}

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

wxString quoted(const wxString& s) { return wxString(L"\x201C") + s + wxString(L"\x201D"); }

wxString plural(int n, const char* one, const char* many) { return wxString::Format("%d %s", n, n == 1 ? one : many); }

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

const char* typeWord(tf::AccountType t) { return t == tf::AccountType::Income ? "income" : "expense"; }

// Date range of the postings in a category's subtree.
std::pair<tf::Date, tf::Date> postingRange(const tf::Ledger& l, tf::Id id) {
    tf::Date lo, hi;
    for (tf::Id d : l.descendants(id, true)) {
        auto st = const_cast<tf::Ledger&>(l).db().prepare(
            "SELECT MIN(t.date), MAX(t.date) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=?");
        st.bind(1, d);
        if (st.step() && !st.isNull(0)) {
            tf::Date a(static_cast<int>(st.i64(0))), b(static_cast<int>(st.i64(1)));
            if (!lo.valid() || a < lo) lo = a;
            if (!hi.valid() || hi < b) hi = b;
        }
    }
    return {lo, hi};
}

}  // namespace

wxString PathLabel(const tf::Ledger& l, tf::Id id) {
    auto* a = l.account(id);
    if (!a) return {};
    if (a->parentId == tf::kNoId) return theme::u8(a->name);
    wxString s = theme::u8(a->fullName).AfterFirst(':');
    s.Replace(":", kSep);
    return s;
}

namespace {

// ---------------------------------------------------------------- Expense / Income toggle

class KindToggle : public wxWindow {
public:
    explicit KindToggle(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 54), wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(300, 54));
        Bind(wxEVT_PAINT, &KindToggle::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = Hit(e.GetPosition());
            if (h != hover_) { hover_ = h; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int h = Hit(e.GetPosition());
            if (h >= 0) Choose(h);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_LEFT: case WXK_UP: Choose(0); return;
                case WXK_RIGHT: case WXK_DOWN: Choose(1); return;
                case WXK_SPACE: Choose(1 - sel_); return;
                case 'E': Choose(0); return;
                case 'I': Choose(1); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
            wxChar ch = e.GetUnicodeKey();
            if (ch == 'e' || ch == 'E') { Choose(0); return; }
            if (ch == 'i' || ch == 'I') { Choose(1); return; }
            e.Skip();
        });
        SetCursor(wxCursor(wxCURSOR_HAND));
        auto* acc = new SimpleAccessible(this);
        acc->count = [] { return 2; };
        acc->name = [](int id) {
            if (id == 0) return wxString("Category type");
            return id == 1 ? wxString("Expense (money going out)") : wxString("Income (money coming in)");
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
        acc->value = [this](int id) { return id == 0 ? wxString(sel_ == 0 ? "Expense" : "Income") : wxString(); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_CHECKED | wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            if (!enabled_[id - 1]) s |= wxACC_STATE_SYSTEM_UNAVAILABLE;
            return s;
        };
        acc->description = [](int id) { return id == 0 ? wxString("Arrow keys, E or I choose the type") : wxString(); };
        acc->rect = [this](int id) { return Seg(id - 1); };
        acc->action = [this](int id) { if (id > 0) { SetFocus(); Choose(id - 1); } };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
    }
    tf::AccountType Value() const { return sel_ == 0 ? tf::AccountType::Expense : tf::AccountType::Income; }
    void SetValue(tf::AccountType t) { sel_ = t == tf::AccountType::Income ? 1 : 0; Refresh(); }
    void Lock(bool locked) { enabled_[0] = enabled_[1] = !locked; enabled_[sel_] = true; Refresh(); }
    std::function<void()> onChange;

private:
    wxRect Seg(int i) const {
        auto sz = GetClientSize();
        int w = (sz.x - 4 - 8) / 2;
        return wxRect(2 + i * (w + 8), 2, w, sz.y - 4);
    }
    int Hit(const wxPoint& p) const {
        for (int i = 0; i < 2; ++i)
            if (Seg(i).Contains(p)) return i;
        return -1;
    }
    void Choose(int i) {
        if (i < 0 || i > 1 || !enabled_[i] || i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        bool focused = HasFocus() && theme::focusRings();
        static const wchar_t glyphs[2] = {0xE8EC, 0xE896};
        static const char* labels[2] = {"Expense", "Income"};
        static const char* hints[2] = {"Money going out", "Money coming in"};
        for (int i = 0; i < 2; ++i) {
            wxRect r = Seg(i);
            bool sel = i == sel_, en = enabled_[i], hov = i == hover_ && en;
            wxColour tone = i == 0 ? c.accent : c.positive;
            wxColour soft = i == 0 ? c.accentSoft : c.positiveSoft;
            wxColour fill = sel ? soft : !en ? c.surfaceAlt : hov ? c.surfaceAlt : c.surface;
            wxColour stroke = sel ? tone : c.border;
            if (sel && focused) {
                wxRect ring = r;
                ring.Inflate(2);
                theme::fillRoundRect(dc, ring, theme::kRadius + 4, theme::blend(tone, c.surface, 0.55));
            }
            theme::fillRoundRect(dc, r, theme::kRadius + 2, fill, stroke);
            if (sel) {
                wxRect in = r;
                in.Deflate(1);
                theme::fillRoundRect(dc, in, theme::kRadius + 1, fill, stroke);
            }
            dc.SetFont(glyphFont(13));
            dc.SetTextForeground(!en ? c.textFaint : sel ? tone : c.textMuted);
            wxString g(glyphs[i]);
            auto gs = dc.GetTextExtent(g);
            dc.DrawText(g, r.x + 14, r.y + (r.height - gs.y) / 2);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(!en ? c.textFaint : sel ? theme::blend(tone, c.text, 0.45) : c.text);
            dc.DrawText(labels[i], r.x + 44, r.y + 8);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(!en ? c.textFaint : c.textMuted);
            dc.DrawText(hints[i], r.x + 44, r.y + 27);
            if (sel) {
                dc.SetFont(glyphFont(8));
                dc.SetTextForeground(tone);
                wxString chk(static_cast<wchar_t>(0xE73E));
                auto cs = dc.GetTextExtent(chk);
                dc.DrawText(chk, r.GetRight() - 12 - cs.x, r.y + 10);
            }
        }
    }
    int sel_ = 0, hover_ = -1;
    bool enabled_[2] = {true, true};
};

// ---------------------------------------------------------------- new / edit form

class CategoryFormDialog : public ModalCard {
public:
    CategoryFormDialog(wxWindow* parent, AppContext& ctx, tf::Id editId, tf::AccountType type, tf::Id parentHint, const wxString& nameHint)
        : ModalCard(parent, editId ? "Edit category" : "New category", {}, kFormW), ctx_(ctx), id_(editId) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        const tf::Account* cat = id_ ? L.account(id_) : nullptr;
        if (cat) {
            usage_ = tf::categoryUsage(L, id_);
            wxString sub = wxString(cat->type == tf::AccountType::Income ? "Income" : "Expense") + wxString(L"  \x00B7  ") + PathLabel(L, id_);
            sub += wxString(L"  \x00B7  ") + plural(usage_.subtreeSplits, "transaction", "transactions");
            if (cat->hidden) sub += wxString(L"  \x00B7  hidden");
            SetHeading(wxString::Format(L"Edit %s", quoted(theme::u8(cat->name))), sub);
            type = cat->type;
        } else {
            if (auto* h = L.account(parentHint); h && tf::isCategoryType(h->type)) type = h->type;
            SetHeading("New category", "Group spending and income for budgets and reports.");
        }

        auto* grid = new wxFlexGridSizer(2, 14, 16);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s);
            l->SetMinSize(wxSize(kLabelW, -1));
            grid->Add(l, 0, wxTOP, 9);
            return l;
        };

        label("&Name");
        auto* nameCol = new wxBoxSizer(wxVERTICAL);
        name_ = B->AddText(cat ? theme::u8(cat->name) : nameHint, 0, "e.g. Pets, Vet, Side Gig");
        name_->SetMaxLength(120);
        nameCol->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        nameErr_ = B->AddNote({}, c.negative);
        nameErr_->Hide();
        nameCol->Add(nameErr_, 0, wxLEFT | wxTOP, 2);
        grid->Add(nameCol, 1, wxEXPAND);

        label("&Type");
        auto* typeCol = new wxBoxSizer(wxVERTICAL);
        kind_ = new KindToggle(B);
        kind_->SetValue(type);
        typeCol->Add(kind_, 0, wxEXPAND);
        typeNote_ = B->AddNote({}, c.textMuted);
        typeNote_->Hide();
        typeCol->Add(typeNote_, 0, wxTOP | wxLEFT, 4);
        grid->Add(typeCol, 1, wxEXPAND);

        label("&Parent");
        auto* parCol = new wxBoxSizer(wxVERTICAL);
        parent_ = new PickerBox(B, "Parent category");
        parCol->Add(parent_, 0, wxEXPAND);
        auto* parNote = B->AddNote(L"Top level, or inside another category as a subcategory (e.g. Pets \x203A Vet).", c.textMuted);
        parCol->Add(parNote, 0, wxTOP | wxLEFT, 4);
        grid->Add(parCol, 1, wxEXPAND);

        if (!cat) {
            // budget: expense categories only, set for the rest of this year in one go
            budgetLabel_ = label("&Budget");
            auto* budRow = new wxBoxSizer(wxHORIZONTAL);
            budget_ = B->AddText({}, wxTE_RIGHT, "0.00");
            budget_->SetMinSize(wxSize(120, -1));
            budget_->SetMaxLength(14);
            budget_->SetName("Monthly budget");
            budRow->Add(budget_, 0, wxALL, FormPanel::kFieldPad);
            budgetNote_ = B->AddNote({}, c.textMuted);
            budRow->Add(budgetNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
            grid->Add(budRow, 1, wxEXPAND);
        }

        label("&Description");
        desc_ = B->AddText(cat ? theme::u8(cat->description) : wxString(), 0, "Optional note, e.g. what belongs here");
        grid->Add(desc_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);

        label("Ta&x line");
        auto* taxCol = new wxBoxSizer(wxVERTICAL);
        tax_ = new PickerBox(B, "Tax line");
        taxCol->Add(tax_, 0, wxEXPAND);
        taxHelp_ = B->AddNote({}, c.textMuted);
        taxCol->Add(taxHelp_, 0, wxTOP | wxLEFT, 4);
        grid->Add(taxCol, 1, wxEXPAND);
        if (cat) {
            auto m = tf::categoryMeta(L, id_);
            taxCode_ = m.taxLine;
            taxFlag_ = m.taxRelated;
        }

        if (!cat) {
            label("Options");
            hidden_ = new wxCheckBox(B, wxID_ANY, "&Hidden: keep it for history, but leave it out of pickers and the budget");
            hidden_->SetBackgroundColour(c.surface);
            hidden_->SetFont(theme::font(Font::Body));
            grid->Add(hidden_, 0, wxTOP, 9);
        }
        Content()->Add(grid, 0, wxEXPAND);

        summary_ = B->AddNote({}, c.textMuted);
        summary_->SetFont(theme::font(Font::Body));
        Content()->AddSpacer(16);
        Content()->Add(summary_, 0, wxEXPAND);

        if (cat) {
            auto* merge = new FlatButton(B, "Merge...", ButtonStyle::Ghost);
            merge->SetAccessibleName("Merge into another category");
            auto* hide = new FlatButton(B, cat->hidden ? "Show" : "Hide", ButtonStyle::Ghost);
            hide->SetAccessibleName(cat->hidden ? "Show category" : "Hide category");
            auto* del = new FlatButton(B, "Delete...", ButtonStyle::Danger);
            del->SetAccessibleName("Delete category");
            merge->onClick = [this] { follow_ = 1; Cancel(); };
            hide->onClick = [this] { follow_ = 2; Cancel(); };
            del->onClick = [this] { follow_ = 3; Cancel(); };
            FooterLeft()->Add(merge, 0);
            FooterLeft()->Add(hide, 0, wxLEFT, 4);
            FooterLeft()->Add(del, 0, wxLEFT, 4);
        }
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, cat ? "Save changes" : "Create category", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        if (cat) {
            bool locked = usage_.subtreeSplits > 0;
            kind_->Lock(locked);
            if (locked) {
                typeNote_->SetLabel(wxString::Format("Locked: %s already use it. Merge it into a category of the other type instead.",
                                                     plural(usage_.subtreeSplits, "transaction", "transactions")));
                typeNote_->Show();
            }
        }
        parentHint_ = cat ? cat->parentId : parentHint;
        FillParents();
        FillTaxLines();
        kind_->onChange = [this] { FillParents(); FillTaxLines(); };
        parent_->onChange = [this](int) { Revalidate(); };
        tax_->onChange = [this](int) { TaxChanged(); };
        name_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        desc_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        if (budget_) budget_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        if (hidden_) hidden_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Revalidate(); });
        name_->SetFocus();
        initialFocus = name_;
        Revalidate();
    }

    tf::Id CreatedId() const { return created_; }
    int Follow() const { return follow_; }
    wxTextCtrl* NameCtrl() { return name_; }
    wxTextCtrl* DescCtrl() { return desc_; }
    wxTextCtrl* BudgetCtrl() { return budget_; }
    PickerBox* ParentCtrl() { return parent_; }
    void SetTaxLine(const std::string& code) {
        taxCode_ = code;
        taxFlag_ = !code.empty();
        FillTaxLines();
    }

private:
    // Tax line picker: "Not tax related", "Tax related, no specific line", then every line that
    // fits the type, labelled "Schedule A, line 1: Medical and dental expenses".
    void FillTaxLines() {
        tf::TaxSide side = kind_->Value() == tf::AccountType::Income ? tf::TaxSide::Income : tf::TaxSide::Expense;
        if (auto* cur = tf::findTaxLine(taxCode_); cur && cur->side != side) taxCode_.clear();
        taxCodes_ = {"", ""};
        std::vector<wxString> labels = {"Not tax related", L"Tax related \x2014 no specific line"};
        int sel = taxFlag_ ? 1 : 0;
        for (auto* t : tf::taxLinesFor(side)) {
            if (t->code == taxCode_ && !taxCode_.empty()) sel = static_cast<int>(taxCodes_.size());
            taxCodes_.push_back(std::string(t->code));
            labels.push_back(theme::u8(tf::taxLineLabel(*t)));
        }
        tax_->SetItems(labels, sel);
        TaxChanged(false);
    }
    void TaxChanged(bool fromUser = true) {
        int s = tax_->Selection();
        if (fromUser) {
            taxCode_ = s >= 2 && s < static_cast<int>(taxCodes_.size()) ? taxCodes_[s] : std::string();
            taxFlag_ = s >= 1;
        }
        wxString help;
        if (auto* t = tf::findTaxLine(taxCode_)) help = theme::u8(std::string(t->help));
        else if (taxFlag_) help = "Listed under \"No specific line\" in the tax summary. Pick a line to total it with the right form.";
        else help = kind_->Value() == tf::AccountType::Income ? "Pick a line (W-2 wages, Schedule B interest, Schedule C receipts...) to report it."
                                                               : "Pick a line (Schedule A, Schedule C...) if this is deductible or a tax payment.";
        taxHelp_->SetLabel(help);
        taxHelp_->Wrap(530);  // the width of the picker above it
        Revalidate();
    }
    // Months the budget applies to: this month through December.
    std::pair<int, int> BudgetMonths() const {
        tf::Date t = ctx_.today.valid() ? ctx_.today : tf::Date::today();
        return {t.monthKey(), t.year() * 100 + 12};
    }
    tf::Money BudgetValue(bool* bad = nullptr) const {
        if (bad) *bad = false;
        if (!budget_ || kind_->Value() != tf::AccountType::Expense) return {};
        wxString v = budget_->GetValue().Strip(wxString::both);
        if (v.empty()) return {};
        auto m = tf::Money::parse(theme::s8(v));
        if (!m) {
            if (bad) *bad = true;
            return {};
        }
        return *m;
    }

    void FillParents() {
        auto& L = *ctx_.ledger;
        tf::AccountType t = kind_->Value();
        tf::Id keep = ParentId();
        if (keep == tf::kNoId || !L.account(keep) || L.account(keep)->type != t) keep = parentHint_;
        parentIds_.clear();
        std::vector<wxString> labels;
        int sel = 0;
        for (auto* a : tf::categoryParentChoices(L, t, id_)) {
            wxString lbl = a->parentId == tf::kNoId ? wxString::Format(L"Top level  (%s)", theme::u8(a->name)) : PathLabel(L, a->id);
            if (a->id == keep) sel = static_cast<int>(parentIds_.size());
            parentIds_.push_back(a->id);
            labels.push_back(lbl);
        }
        parent_->SetItems(labels, sel);
        Revalidate();
    }

    tf::Id ParentId() const {
        int s = parent_ ? parent_->Selection() : -1;
        return s >= 0 && s < static_cast<int>(parentIds_.size()) ? parentIds_[s] : tf::kNoId;
    }

    bool Revalidate(bool showAll = false) {
        if (!summary_) return false;
        auto& L = *ctx_.ledger;
        std::string nm = theme::s8(name_->GetValue());
        std::string why;
        tf::Id parent = ParentId();
        if (id_) {
            tf::CategoryEdit e = tf::currentCategory(L, id_);
            e.name = nm;
            e.parentId = parent;
            e.type = kind_->Value();
            e.taxLine = taxCode_;
            why = tf::checkCategoryEdit(L, id_, e);
        } else {
            tf::CategorySpec s = Spec();
            s.name = nm;
            s.parentId = parent;
            why = tf::checkNewCategory(L, s);
        }
        bool badBudget = false;
        BudgetValue(&badBudget);
        if (why.empty() && badBudget) why = "Enter the monthly budget as an amount, e.g. 60 or 60.00.";
        bool emptyName = name_->GetValue().Strip(wxString::both).empty();
        bool show = !why.empty() && (!emptyName || showAll);
        nameErr_->SetLabel(theme::u8(why));
        nameErr_->Wrap(kFormW - 56 - kLabelW - 16);
        nameErr_->Show(show);
        Body()->SetError(name_, show);

        wxString nmw = name_->GetValue().Strip(wxString::both);
        wxString where = PathLabel(L, parent);
        const tf::Account* p = L.account(parent);
        bool top = p && p->parentId == tf::kNoId;
        wxString s;
        if (id_) {
            const tf::Account* a = L.account(id_);
            if (a && !nmw.empty() && nmw != theme::u8(a->name))
                s += wxString::Format(L"Renames %s to %s; its %s follow. ", quoted(theme::u8(a->name)), quoted(nmw),
                                      plural(usage_.subtreeSplits, "transaction", "transactions"));
            if (a && p && p->id != a->parentId) s += (top ? wxString("Moves it to the top level. ") : "Moves it into " + where + ". ");
            if (a && a->type != kind_->Value()) s += wxString::Format("Makes it an %s category. ", typeWord(kind_->Value()));
            if (s.empty()) s = "History, budgets and reports are kept.";
        } else if (!nmw.empty()) {
            bool exp = kind_->Value() == tf::AccountType::Expense;
            s = wxString::Format(L"Creates the %s category %s", typeWord(kind_->Value()), quoted(top || !p ? nmw : where + kSep + nmw));
            s += top || !p ? wxString(".") : wxString::Format(" as a subcategory of %s.", theme::u8(p->name));
            tf::Money b = BudgetValue();
            auto [m0, m1] = BudgetMonths();
            if (exp && !b.isZero() && b.cents > 0)
                s += wxString::Format(" Budgets %s a month (%s).", theme::money(b),
                                      m0 == m1 ? theme::u8(tf::monthKeyLabel(m0)) : theme::u8(tf::monthKeyLabel(m0)).BeforeFirst(' ') + wxString(L"\x2013") + theme::u8(tf::monthKeyLabel(m1)));
            else if (exp && !(hidden_ && hidden_->GetValue())) s += " It gets its own line in the budget.";
            if (auto* t = tf::findTaxLine(taxCode_)) s += " Reports on " + theme::u8(tf::taxLineLabel(*t)) + ".";
            else if (taxFlag_) s += " Marked tax related.";
            if (hidden_ && hidden_->GetValue()) s += " Starts hidden.";
        } else {
            s = "Type a name, then press Enter.";
        }
        summary_->SetLabel(s);
        summary_->Wrap(kFormW - 56);
        if (budget_) {
            bool exp = kind_->Value() == tf::AccountType::Expense;
            if (budget_->IsEnabled() != exp) budget_->Enable(exp);
            auto [m0, m1] = BudgetMonths();
            wxString months = m0 == m1 ? theme::u8(tf::monthKeyLabel(m0))
                                       : theme::u8(tf::monthKeyLabel(m0)).BeforeFirst(' ') + wxString(L"\x2013") + theme::u8(tf::monthKeyLabel(m1));
            budgetNote_->SetLabel(exp ? wxString::Format(L"a month, %s. Optional; change any month on the Budget screen.", months)
                                      : wxString("Income categories are not budgeted."));
        }
        primary_->SetEnabledLook(why.empty());
        Body()->Layout();
        Body()->Refresh();
        if (IsShown()) Refit();
        return why.empty();
    }

    void Submit() {
        if (!Revalidate(true)) {
            name_->SetFocus();
            name_->SelectAll();
            return;
        }
        wxString err;
        tf::Id parent = ParentId();
        if (!id_) {
            tf::CategorySpec s = Spec();
            s.name = theme::s8(name_->GetValue());
            s.parentId = parent;
            s.description = theme::s8(desc_->GetValue());
            tf::Id made = tf::kNoId;
            if (!runOp(this, ctx_, "New Category", [s, &made](tf::Ledger& l) { made = tf::createCategory(l, s); }, &err)) {
                Fail(err);
                return;
            }
            created_ = made;
        } else {
            tf::CategoryEdit before = tf::currentCategory(*ctx_.ledger, id_);
            tf::CategoryEdit e = before;
            e.name = theme::s8(name_->GetValue().Strip(wxString::both));
            e.parentId = parent;
            e.type = kind_->Value();
            e.description = theme::s8(desc_->GetValue());
            e.taxRelated = taxFlag_;
            e.taxLine = taxCode_;
            std::string label = "Edit Category";
            if (e.name != before.name && e.parentId == before.parentId && e.type == before.type && e.description == before.description &&
                e.taxRelated == before.taxRelated && e.taxLine == before.taxLine)
                label = "Rename Category";
            else if (e.name == before.name && e.parentId != before.parentId && e.type == before.type)
                label = "Move Category";
            tf::Id id = id_;
            if (!runOp(this, ctx_, label, [id, e](tf::Ledger& l) { tf::editCategory(l, id, e); }, &err)) {
                Fail(err);
                return;
            }
        }
        Accept();
    }

    // type, tax, budget and hidden from the form (name / parent / description set by callers)
    tf::CategorySpec Spec() const {
        tf::CategorySpec s;
        s.type = kind_->Value();
        s.taxRelated = taxFlag_;
        s.taxLine = taxCode_;
        tf::Money b = BudgetValue();
        if (s.type == tf::AccountType::Expense && !b.isZero()) {
            s.monthlyBudget = b;
            std::tie(s.budgetFrom, s.budgetTo) = BudgetMonths();
        }
        s.hidden = hidden_ && hidden_->GetValue();
        return s;
    }

    void Fail(const wxString& err) {
        nameErr_->SetLabel(err);
        nameErr_->Wrap(kFormW - 56 - kLabelW - 16);
        nameErr_->Show();
        Body()->Layout();
        Refit();
    }

    AppContext& ctx_;
    tf::Id id_;
    tf::Id parentHint_ = tf::kNoId;
    tf::Id created_ = tf::kNoId;
    tf::CategoryUsage usage_;
    int follow_ = 0;
    std::vector<tf::Id> parentIds_;
    wxTextCtrl* name_ = nullptr;
    wxStaticText* nameErr_ = nullptr;
    KindToggle* kind_ = nullptr;
    wxStaticText* typeNote_ = nullptr;
    PickerBox* parent_ = nullptr;
    wxTextCtrl* desc_ = nullptr;
    PickerBox* tax_ = nullptr;
    wxStaticText* taxHelp_ = nullptr;
    std::vector<std::string> taxCodes_;
    std::string taxCode_;
    bool taxFlag_ = false;
    wxStaticText* budgetLabel_ = nullptr;
    wxTextCtrl* budget_ = nullptr;
    wxStaticText* budgetNote_ = nullptr;
    wxCheckBox* hidden_ = nullptr;
    wxStaticText* summary_ = nullptr;
    FlatButton* primary_ = nullptr;
};

// ---------------------------------------------------------------- filterable category list

// The list half of a "type to filter, arrows to choose" picker (the filter text is a FormPanel
// field next to it). Shows path, usage and an optional tag per category.
class CategoryPickList : public wxWindow {
public:
    struct Item {
        tf::Id id = tf::kNoId;
        wxString label;   // "Food › Dining Out"
        wxString right;   // "66 transactions"
        wxString tag;     // "parent"
    };
    CategoryPickList(wxWindow* parent, const wxString& name, int rows)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          name_(name) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(300, rows * kRowH + 2));
        Bind(wxEVT_PAINT, &CategoryPickList::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            top_ = 0;
            EnsureVisible();
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) { Select(r); if (onActivate) onActivate(); }
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            top_ = std::clamp(top_ - e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * 2, 0, std::max(0, Count() - Rows()));
            Refresh();
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { if (sel_ < 0 && Count()) Select(0); Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (Key(e.GetKeyCode())) return;
            if (e.GetKeyCode() == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return Count(); };
        acc->name = [this](int id) {
            if (id == 0) return name_;
            auto& it = shown_[id - 1];
            return it.label + (it.right.empty() ? wxString() : ", " + it.right);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->value = [this](int id) { return id == 0 && sel_ >= 0 ? shown_[sel_].label : wxString(); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            int r = id - 1 - top_;
            if (r < 0 || r >= Rows()) s |= wxACC_STATE_SYSTEM_INVISIBLE | wxACC_STATE_SYSTEM_OFFSCREEN;
            return s;
        };
        acc->rect = [this](int id) { return RowRect(id - 1); };
        acc->action = [this](int id) { if (id > 0) Select(id - 1); };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
    }

    void SetItems(std::vector<Item> items, tf::Id select) {
        all_ = std::move(items);
        Filter(filter_, select);
    }
    // Shows the items whose label contains every word of `f`; keeps the selection when it still
    // matches, else selects the best match (prefix of the leaf name first).
    void Filter(const wxString& f, tf::Id prefer = tf::kNoId) {
        filter_ = f.Lower().Strip(wxString::both);
        tf::Id keep = prefer != tf::kNoId ? prefer : Selected();
        shown_.clear();
        wxArrayString words = wxSplit(filter_, ' ');
        std::vector<Item> prefix, rest;
        for (auto& it : all_) {
            wxString hay = it.label.Lower();
            bool ok = true;
            for (auto& w : words)
                if (!w.empty() && !hay.Contains(w)) { ok = false; break; }
            if (!ok) continue;
            wxString leaf = it.label.AfterLast(L'\x203A').Strip(wxString::both).Lower();
            (!filter_.empty() && (leaf.StartsWith(filter_) || hay.StartsWith(filter_)) ? prefix : rest).push_back(it);
        }
        shown_ = prefix;
        shown_.insert(shown_.end(), rest.begin(), rest.end());
        sel_ = -1;
        for (int i = 0; i < Count(); ++i)
            if (shown_[i].id == keep) sel_ = i;
        if (sel_ < 0 && !filter_.empty() && Count()) sel_ = 0;
        top_ = 0;
        EnsureVisible();
        Refresh();
        if (onChange) onChange();
    }
    tf::Id Selected() const { return sel_ >= 0 && sel_ < Count() ? shown_[sel_].id : tf::kNoId; }
    wxString SelectedLabel() const { return sel_ >= 0 && sel_ < Count() ? shown_[sel_].label : wxString(); }
    int Count() const { return static_cast<int>(shown_.size()); }
    bool Key(int k) {
        int n = Count();
        if (!n) return false;
        switch (k) {
            case WXK_DOWN: Select(sel_ < 0 ? 0 : std::min(n - 1, sel_ + 1)); return true;
            case WXK_UP: Select(sel_ < 0 ? 0 : std::max(0, sel_ - 1)); return true;
            case WXK_PAGEDOWN: Select(std::min(n - 1, std::max(0, sel_) + Rows() - 1)); return true;
            case WXK_PAGEUP: Select(std::max(0, sel_ - Rows() + 1)); return true;
            default: return false;
        }
    }
    void Select(int i) {
        if (i < 0 || i >= Count()) return;
        sel_ = i;
        EnsureVisible();
        Refresh();
        if (onChange) onChange();
    }
    std::function<void()> onChange, onActivate;
    wxWindow* forcedFocusLook = nullptr;

private:
    static constexpr int kRowH = 32;
    int Rows() const { return std::max(1, (GetClientSize().y - 2) / kRowH); }
    wxRect RowRect(int i) const { return wxRect(1, 1 + (i - top_) * kRowH, GetClientSize().x - 2, kRowH); }
    int RowAt(const wxPoint& p) const {
        int r = (p.y - 1) / kRowH + top_;
        return p.y >= 1 && r >= 0 && r < Count() ? r : -1;
    }
    void EnsureVisible() {
        if (sel_ < 0) return;
        if (sel_ < top_) top_ = sel_;
        if (sel_ >= top_ + Rows()) top_ = sel_ - Rows() + 1;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect box = GetClientRect();
        bool focused = HasFocus() && theme::focusRings();
        theme::fillRoundRect(dc, box, theme::kRadius, c.surface, focused ? c.accent : c.borderStrong);
        wxDCClipper clip(dc, wxRect(1, 1, box.width - 2, box.height - 2));
        if (shown_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(filter_.empty() ? wxString("No other category can take them") : wxString::Format(L"Nothing matches %s", quoted(filter_)), 14, 9);
            return;
        }
        for (int i = top_; i < Count() && i < top_ + Rows() + 1; ++i) {
            wxRect r = RowRect(i);
            auto& it = shown_[i];
            bool sel = i == sel_;
            if (sel) {
                wxRect s = r;
                s.Deflate(4, 2);
                theme::fillRoundRect(dc, s, 5, c.accentSoft);
                theme::fillRoundRect(dc, wxRect(s.x, s.y + 6, 3, s.height - 12), 1, c.accent);
            } else if (i == hover_) {
                wxRect s = r;
                s.Deflate(4, 2);
                theme::fillRoundRect(dc, s, 5, c.rowHover);
            }
            dc.SetFont(theme::font(Font::Small));
            int rw = it.right.empty() ? 0 : dc.GetTextExtent(it.right).x + 20;
            dc.SetFont(theme::font(sel ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(sel ? theme::blend(c.accent, c.text, 0.4) : c.text);
            int th = dc.GetTextExtent("Ag").y;
            // parent path muted, leaf strong
            wxString leaf = it.label, path;
            int cut = it.label.Find(L'\x203A', true);
            if (cut != wxNOT_FOUND) { path = it.label.Left(static_cast<size_t>(cut) + 1) + " "; leaf = it.label.Mid(static_cast<size_t>(cut) + 2); }
            int x = r.x + 16;
            if (!path.empty()) {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(path, x, r.y + (r.height - th) / 2);
                x += dc.GetTextExtent(path).x;
            }
            dc.SetFont(theme::font(sel ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(sel ? theme::blend(c.accent, c.text, 0.4) : c.text);
            theme::drawTextEllipsized(dc, leaf, x, r.y + (r.height - th) / 2, r.GetRight() - rw - x - 8);
            int after = x + dc.GetTextExtent(leaf).x + 10;
            if (!it.tag.empty()) {
                dc.SetFont(theme::font(Font::SmallBold));
                auto ts = dc.GetTextExtent(it.tag);
                wxRect pill(after, r.y + (r.height - ts.y - 4) / 2, ts.x + 12, ts.y + 4);
                if (pill.GetRight() < r.GetRight() - rw) {
                    theme::fillRoundRect(dc, pill, pill.height / 2, c.surfaceAlt, c.border);
                    dc.SetTextForeground(c.textMuted);
                    dc.DrawText(it.tag, pill.x + 6, pill.y + 2);
                }
            }
            if (!it.right.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, it.right, r.GetRight() - 14, r.y + (r.height - dc.GetTextExtent("Ag").y) / 2);
            }
        }
    }
    wxString name_, filter_;
    std::vector<Item> all_, shown_;
    int sel_ = -1, top_ = 0, hover_ = -1;
};

// Replacement candidates: the source's siblings first (the likeliest home for its transactions),
// then the rest in tree order.
std::vector<CategoryPickList::Item> pickItems(const tf::Ledger& L, std::vector<const tf::Account*> accts, tf::Id parentOf) {
    auto* po = L.account(parentOf);
    bool group = po && po->parentId != tf::kNoId;
    std::stable_partition(accts.begin(), accts.end(), [&](const tf::Account* a) { return group && a->parentId == parentOf; });
    std::vector<CategoryPickList::Item> out;
    for (auto* a : accts) {
        CategoryPickList::Item it;
        it.id = a->id;
        it.label = PathLabel(L, a->id);
        int n = L.splitCount(a->id);
        it.right = n ? plural(n, "transaction", "transactions") : wxString("unused");
        if (a->id == parentOf) it.tag = "PARENT";
        else if (group && a->parentId == parentOf) it.tag = "SAME GROUP";
        out.push_back(std::move(it));
    }
    return out;
}

// ---------------------------------------------------------------- delete / merge

class ReassignDialog : public ModalCard {
public:
    enum class Mode { Delete, Merge };
    ReassignDialog(wxWindow* parent, AppContext& ctx, tf::Id id, Mode mode)
        : ModalCard(parent, mode == Mode::Delete ? "Delete category" : "Merge category", {}, 640), ctx_(ctx), id_(id), mode_(mode) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        const tf::Account& a = *L.account(id_);
        wxString nm = theme::u8(a.name);
        usage_ = tf::categoryUsage(L, id_);
        auto range = postingRange(L, id_);
        wxString facts = wxString(a.type == tf::AccountType::Income ? "Income" : "Expense") + wxString(L"  \x00B7  ") + PathLabel(L, id_);
        facts += wxString(L"  \x00B7  ") + plural(usage_.subtreeSplits, "transaction", "transactions");
        if (range.first.valid()) facts += wxString(L", ") + theme::date(range.first) + wxString(L" \x2013 ") + theme::date(range.second);
        SetHeading(mode_ == Mode::Delete ? wxString::Format(L"Delete %s?", quoted(nm)) : wxString::Format(L"Merge %s into\x2026", quoted(nm)), facts);

        auto* v = Content();
        wxString msg;
        if (mode_ == Mode::Delete) {
            msg = wxString::Format(L"%s is used by %s", nm, plural(usage_.subtreeSplits, "transaction", "transactions"));
            if (usage_.budgetCells) msg += wxString::Format(L" and has %s budgeted", theme::money(usage_.budgetTotal));
            msg += L". Choose the category that takes them over \x2014 nothing is left uncategorized.";
            if (usage_.descendants > 0) {
                wxString kids;
                int shown = 0;
                for (auto* k : L.children(id_)) {
                    if (shown++ == 3) { kids += L", \x2026"; break; }
                    kids += (kids.empty() ? "" : ", ") + theme::u8(k->name);
                }
                msg += wxString::Format(L" Its %s (%s) %s deleted with it.", plural(usage_.descendants, "subcategory", "subcategories"), kids,
                                        usage_.descendants == 1 ? "is" : "are");
            }
        } else {
            msg = wxString::Format(L"All %s", plural(usage_.ownSplits, "transaction", "transactions"));
            if (usage_.budgetCells) msg += wxString::Format(L" and %s of budget", theme::money(usage_.budgetTotal));
            msg += wxString::Format(L" in %s move to the category you choose, then %s is removed. Reports and budgets add up the same.", nm, nm);
        }
        auto* warn = B->AddNote(msg, mode_ == Mode::Delete ? theme::blend(c.warning, c.text, 0.35) : c.text);
        warn->SetFont(theme::font(Font::Body));
        warn->Wrap(640 - 56 - 2 * (FormPanel::kFieldPad + 4));
        if (mode_ == Mode::Delete) B->AddCallout(warn, c.warningSoft, theme::blend(c.warning, c.surface, 0.7));
        else B->AddCallout(warn, c.surfaceAlt, c.border);
        v->AddSpacer(FormPanel::kFieldPad);
        v->Add(warn, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
        v->AddSpacer(FormPanel::kFieldPad + 18);

        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* l1 = B->AddLabel(mode_ == Mode::Delete ? "&Move them to" : "&Merge into");
        l1->SetFont(theme::font(Font::BodyBold));
        row->Add(l1, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 14);
        search_ = B->AddText({}, 0, "Type to filter categories");
        row->Add(search_, 1, wxALL, FormPanel::kFieldPad);
        v->Add(row, 0, wxEXPAND);
        v->AddSpacer(4);
        list_ = new CategoryPickList(B, mode_ == Mode::Delete ? "Categories to move them to" : "Categories to merge into", 6);
        v->Add(list_, 0, wxEXPAND);
        auto* undo = B->AddNote(mode_ == Mode::Delete ? L"Ctrl+Z undoes the delete and puts every transaction and budget amount back."
                                                      : L"Ctrl+Z undoes the merge.",
                                c.textMuted);
        v->AddSpacer(8);
        v->Add(undo, 0);

        std::vector<const tf::Account*> choices = tf::replacementChoices(L, id_);
        if (mode_ == Mode::Merge) {
            choices.erase(std::remove_if(choices.begin(), choices.end(), [&](const tf::Account* t) { return !tf::checkMerge(L, id_, t->id).empty(); }),
                          choices.end());
        }
        tf::Id suggest = tf::suggestReplacement(L, id_);
        list_->SetItems(pickItems(L, choices, a.parentId), suggest);

        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->AddSpacer(6);
        v->Add(err_, 0, wxEXPAND);

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, "Delete", mode_ == Mode::Delete ? ButtonStyle::Danger : ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { list_->Filter(search_->GetValue()); });
        search_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (list_->Key(e.GetKeyCode())) return;
            e.Skip();
        });
        list_->onChange = [this] { Sync(); };
        list_->onActivate = [this] { Submit(); };
        initialFocus = search_;
        search_->SetFocus();
        Sync();
    }

    wxTextCtrl* Search() { return search_; }
    CategoryPickList* List() { return list_; }
    void Sync() {
        tf::Id to = list_->Selected();
        auto& L = *ctx_.ledger;
        wxString toName = to ? theme::u8(L.account(to)->name) : wxString();
        wxString lbl;
        if (mode_ == Mode::Delete) lbl = !to ? wxString("Delete") : usage_.subtreeSplits > 0 ? wxString::Format("Move %d and delete", usage_.subtreeSplits) : wxString("Move and delete");
        else lbl = to ? "Merge into " + toName : wxString("Merge");
        primary_->SetLabelText(lbl);
        primary_->SetAccessibleName(mode_ == Mode::Delete ? (to ? "Delete and move transactions to " + toName : wxString("Delete category"))
                                                          : lbl);
        primary_->SetEnabledLook(to != tf::kNoId);
        FooterRight()->Layout();
        Body()->Layout();
        Body()->Refresh();
    }

private:
    void Submit() {
        tf::Id to = list_->Selected();
        if (to == tf::kNoId) {
            Fail(list_->Count() ? wxString("Choose the category that takes them over (type part of its name, or use the arrow keys).")
                                : wxString("No other category can take them. Create one first."));
            search_->SetFocus();
            return;
        }
        auto& L = *ctx_.ledger;
        wxString nm = theme::u8(L.account(id_)->name);
        wxString toName = PathLabel(L, to);
        tf::Id id = id_;
        wxString err;
        tf::ReassignResult res;
        if (mode_ == Mode::Delete) {
            if (!runOp(this, ctx_, "Delete Category", [id, to, &res](tf::Ledger& l) { res = tf::deleteCategory(l, id, to); }, &err)) { Fail(err); return; }
            status(ctx_, wxString::Format(L"Deleted %s. %s moved to %s.  Ctrl+Z undoes this.", nm, plural(res.splits, "transaction", "transactions"), toName));
        } else {
            if (!runOp(this, ctx_, "Merge Category", [id, to, &res](tf::Ledger& l) { res = tf::mergeCategory(l, id, to); }, &err)) { Fail(err); return; }
            status(ctx_, wxString::Format(L"Merged %s into %s (%s).  Ctrl+Z undoes this.", nm, toName, plural(res.splits, "transaction", "transactions")));
        }
        target_ = to;
        Accept();
    }
    void Fail(const wxString& why) {
        err_->SetLabel(why);
        err_->Wrap(640 - 56);
        err_->Show();
        Body()->Layout();
        Refit();
    }

public:
    tf::Id Target() const { return target_; }

private:
    AppContext& ctx_;
    tf::Id id_;
    Mode mode_;
    tf::CategoryUsage usage_;
    wxTextCtrl* search_ = nullptr;
    CategoryPickList* list_ = nullptr;
    wxStaticText* err_ = nullptr;
    FlatButton* primary_ = nullptr;
    tf::Id target_ = tf::kNoId;
};

}  // namespace

tf::Id NewCategory(wxWindow* parent, AppContext& ctx, tf::AccountType type, tf::Id parentHint, const wxString& name) {
    CategoryFormDialog dlg(parent, ctx, tf::kNoId, type, parentHint, name);
    if (dlg.RunModal() != wxID_OK) return tf::kNoId;
    tf::Id id = dlg.CreatedId();
    if (ctx.ledger->account(id))
        status(ctx, wxString::Format(L"Created %s category %s.  Ctrl+Z undoes this.", typeWord(ctx.ledger->account(id)->type), PathLabel(*ctx.ledger, id)));
    return id;
}

tf::Id EditCategory(wxWindow* parent, AppContext& ctx, tf::Id id, bool focusParent) {
    if (!tf::isCategory(*ctx.ledger, id)) return tf::kNoId;
    int follow = 0;
    {
        CategoryFormDialog dlg(parent, ctx, id, tf::AccountType::Expense, tf::kNoId, {});
        if (focusParent) dlg.initialFocus = dlg.ParentCtrl();
        int rc = dlg.RunModal();
        follow = dlg.Follow();
        if (rc == wxID_OK) {
            status(ctx, wxString::Format(L"Saved %s.  Ctrl+Z undoes this.", PathLabel(*ctx.ledger, id)));
            return id;
        }
    }
    if (follow == 1) {
        if (tf::Id to = MergeCategory(parent, ctx, id); to != tf::kNoId) return to;
    } else if (follow == 2) {
        ToggleHidden(parent, ctx, id);
    } else if (follow == 3) {
        DeleteCategory(parent, ctx, id);
    }
    return id;
}

void DeleteCategory(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    if (!tf::isCategory(L, id)) return;
    wxString nm = theme::u8(L.account(id)->name);
    if (auto why = tf::categoryDeleteBlocker(L, id); !why.empty()) {
        wxMessageBox(theme::u8(why), "Delete category", wxICON_INFORMATION | wxOK, parent);
        return;
    }
    if (!tf::deleteNeedsReplacement(L, id)) {
        // Nothing is posted or budgeted here: one question, then delete (undoable).
        int kids = static_cast<int>(L.descendants(id, false).size());
        if (!ConfirmDelete(parent, nm, kids ? wxString::Format("Its %s go with it.", plural(kids, "subcategory", "subcategories")) : wxString("It is not used.")))
            return;
        if (runOp(parent, ctx, "Delete Category", [id](tf::Ledger& l) { tf::deleteCategory(l, id); }))
            status(ctx, kids ? wxString::Format(L"Deleted %s and its %s.  Ctrl+Z brings them back.", nm, plural(kids, "subcategory", "subcategories"))
                             : wxString::Format(L"Deleted %s.  Ctrl+Z brings it back.", nm));
        return;
    }
    ReassignDialog dlg(parent, ctx, id, ReassignDialog::Mode::Delete);
    dlg.RunModal();
}

tf::Id MergeCategory(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    if (!tf::isCategory(L, id)) return tf::kNoId;
    if (!L.children(id).empty()) {
        wxString nm = theme::u8(L.account(id)->name);
        wxMessageBox(wxString::Format(L"%s has subcategories. Merge or move them first, or delete %s to fold it and its subcategories into one category.", nm, nm),
                     "Merge category", wxICON_INFORMATION | wxOK, parent);
        return tf::kNoId;
    }
    ReassignDialog dlg(parent, ctx, id, ReassignDialog::Mode::Merge);
    if (dlg.RunModal() != wxID_OK) return tf::kNoId;
    return dlg.Target();
}

void ToggleHidden(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto& L = *ctx.ledger;
    if (!tf::isCategory(L, id)) return;
    bool hide = !L.account(id)->hidden;
    wxString nm = theme::u8(L.account(id)->name);
    if (runOp(parent, ctx, hide ? "Hide Category" : "Show Category", [id, hide](tf::Ledger& l) { tf::setCategoryHidden(l, id, hide); }))
        status(ctx, hide ? wxString::Format(L"Hid %s: it leaves the pickers and budget, its history stays.  Ctrl+Z undoes this.", nm)
                         : wxString::Format(L"%s is visible again.  Ctrl+Z undoes this.", nm));
}

void AppendCategoryItems(wxMenu& m, AppContext& ctx, tf::Id id, int base) {
    auto& L = *ctx.ledger;
    auto* a = L.account(id);
    bool cat = tf::isCategory(L, id);
    m.Append(base, "&New category...\tIns");
    if (a && tf::isCategoryType(a->type)) m.Append(base + 1, wxString::Format("New &subcategory of %s...\tShift+Ins", theme::u8(a->name)));
    if (!cat) return;
    m.AppendSeparator();
    m.Append(base + 2, "&Edit or rename...\tF2");
    m.Append(base + 3, "Mo&ve to...");
    m.Append(base + 4, "&Merge into another category...")->Enable(L.children(id).empty());
    m.Append(base + 5, a->hidden ? "S&how" : "&Hide\tCtrl+H");
    m.Append(base + 6, "&Delete...\tDel");
}

bool HandleCategoryItem(int choice, wxWindow* parent, AppContext& ctx, tf::Id id, int base, tf::Id* select) {
    if (choice < base || choice > base + 6) return false;
    auto* a = ctx.ledger->account(id);
    tf::AccountType t = a && tf::isCategoryType(a->type) ? a->type : tf::AccountType::Expense;
    tf::Id made = tf::kNoId;
    switch (choice - base) {
        case 0: made = NewCategory(parent, ctx, t, a && tf::isCategoryType(a->type) && a->parentId != tf::kNoId ? a->parentId : tf::kNoId); break;
        case 1: made = NewCategory(parent, ctx, t, id); break;
        case 2: made = EditCategory(parent, ctx, id); break;
        case 3: made = EditCategory(parent, ctx, id, true); break;
        case 4: made = MergeCategory(parent, ctx, id); break;
        case 5: ToggleHidden(parent, ctx, id); break;
        case 6: DeleteCategory(parent, ctx, id); break;
    }
    if (select) *select = made;
    return true;
}

// ---------------------------------------------------------------- tax summary

namespace {

// Tools > Tax Summary: totals of every tax-related category by form line, in form order, for
// this year to date or last year. Copy puts it on the clipboard as tab-separated text.
class TaxSummaryDialog : public ModalCard {
public:
    TaxSummaryDialog(wxWindow* parent, AppContext& ctx)
        : ModalCard(parent, "Tax summary", "Tax-related categories totalled by form and line", 640), ctx_(ctx) {
        auto& c = colors();
        auto* B = Body();
        tf::Date t = ctx_.today.valid() ? ctx_.today : tf::Date::today();
        year_ = t.year();
        years_ = new SegmentedControl(B, {wxString::Format("%d to date", year_), wxString::Format("%d", year_ - 1)});
        years_->SetName("Tax year");
        Content()->Add(years_, 0, wxBOTTOM, 12);
        list_ = new wxScrolledWindow(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 420), wxVSCROLL | wxTAB_TRAVERSAL);
        list_->SetBackgroundColour(c.surface);
        list_->SetScrollRate(0, 12);
        Content()->Add(list_, 1, wxEXPAND);
        auto* copy = new FlatButton(B, "Copy", ButtonStyle::Ghost);
        copy->SetAccessibleName("Copy tax summary");
        auto* edit = new FlatButton(B, "Map categories...", ButtonStyle::Ghost);
        edit->SetAccessibleName("Map categories to tax lines");
        auto* close = new FlatButton(B, "Close", ButtonStyle::Primary);
        FooterLeft()->Add(copy, 0);
        FooterLeft()->Add(edit, 0, wxLEFT, 4);
        FooterRight()->Add(close, 0);
        copy->onClick = [this] { Copy(); };
        edit->onClick = [this] {
            mapRequested_ = true;
            Cancel();
        };
        close->onClick = [this] { Accept(); };
        onAccept = [this] { Accept(); };
        years_->onChange = [this](int) { Fill(); };
        Fill();
        initialFocus = years_;
    }
    bool MapRequested() const { return mapRequested_; }

private:
    std::pair<tf::Date, tf::Date> Range() const {
        int y = years_->Selection() == 1 ? year_ - 1 : year_;
        tf::Date to = tf::Date::fromYMD(y, 12, 31);
        tf::Date t = ctx_.today.valid() ? ctx_.today : tf::Date::today();
        if (y == year_ && t < to) to = t;
        return {tf::Date::fromYMD(y, 1, 1), to};
    }
    void Fill() {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        list_->DestroyChildren();
        auto [from, to] = Range();
        rows_ = tf::taxSummary(L, from, to);
        auto* g = new wxFlexGridSizer(2, 4, 12);
        g->AddGrowableCol(0, 1);
        auto text = [&](const wxString& s, Font f, const wxColour& col, int flags = 0) {
            auto* t = new wxStaticText(list_, wxID_ANY, s, wxDefaultPosition, wxDefaultSize, flags);
            t->SetFont(theme::font(f));
            t->SetForegroundColour(col);
            t->SetBackgroundColour(c.surface);
            return t;
        };
        wxString lastForm;
        if (rows_.empty()) {
            g->Add(text("No category is marked tax related yet. Edit a category (F2) and pick its tax line.", Font::Body, c.textMuted), 0, wxTOP, 8);
            g->AddSpacer(1);
        }
        for (auto& r : rows_) {
            wxString form = r.line ? theme::u8(std::string(r.line->form)) : wxString("Tax related, no line assigned");
            if (form != lastForm) {
                lastForm = form;
                g->Add(text(theme::upper(form), Font::SmallBold, c.textMuted), 0, wxTOP, 10);
                g->AddSpacer(1);
            }
            wxString head = r.line ? theme::u8(tf::taxLineLabel(*r.line)).AfterFirst(',').Strip(wxString::both)
                                   : wxString("Categories to map");
            if (!head.empty()) head[0] = wxToupper(head[0]);
            g->Add(text(head, Font::BodyBold, c.text), 0, wxLEFT, 4);
            g->Add(text(theme::money(r.total), Font::NumericBold, c.text, wxALIGN_RIGHT), 0, wxALIGN_RIGHT);
            for (size_t k = 0; k < r.categories.size(); ++k) {
                g->Add(text(PathLabel(L, r.categories[k]), Font::Small, c.textMuted), 0, wxLEFT, 20);
                g->Add(text(theme::money(r.amounts[k]), Font::Numeric, c.textMuted, wxALIGN_RIGHT), 0, wxALIGN_RIGHT);
            }
        }
        auto* outer = new wxBoxSizer(wxVERTICAL);
        outer->Add(g, 0, wxEXPAND | wxRIGHT, 12);
        list_->SetSizer(outer);
        list_->FitInside();
        list_->Layout();
        Body()->Layout();
    }
    void Copy() {
        auto& L = *ctx_.ledger;
        wxString out = "Form\tLine\tCategory\tAmount\n";
        for (auto& r : rows_) {
            wxString form = r.line ? theme::u8(std::string(r.line->form)) : wxString("(no line)");
            wxString line = r.line ? theme::u8(std::string(r.line->line)) + " " + theme::u8(std::string(r.line->title)) : wxString();
            for (size_t k = 0; k < r.categories.size(); ++k)
                // a category name is book text: quoted (tabs, line breaks) and never a formula when pasted
                out += form + "\t" + line + "\t" + theme::u8(tf::csvField(tf::csvSafeText(theme::s8(PathLabel(L, r.categories[k]))), '\t')) + "\t" +
                       wxString(theme::u8(r.amounts[k].toPlain())) + "\n";
            out += form + "\t" + line + "\tTotal\t" + wxString(theme::u8(r.total.toPlain())) + "\n";
        }
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(out));
            wxTheClipboard->Close();
            status(ctx_, "Tax summary copied");
        }
    }
    AppContext& ctx_;
    int year_ = 0;
    SegmentedControl* years_ = nullptr;
    wxScrolledWindow* list_ = nullptr;
    std::vector<tf::TaxLineTotal> rows_;
    bool mapRequested_ = false;
};

}  // namespace

bool ShowTaxSummary(wxWindow* parent, AppContext& ctx) {
    TaxSummaryDialog d(parent, ctx);
    d.RunModal();
    return d.MapRequested();
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    if (which == "category_new") {
        const tf::Account* gig = L.findAccount("Expenses:Side Gig Costs");
        auto* d = new CategoryFormDialog(frame, ctx, tf::kNoId, tf::AccountType::Expense, gig ? gig->id : tf::kNoId, {});
        d->DescCtrl()->ChangeValue("Online ads, flyers and business cards");
        d->BudgetCtrl()->ChangeValue("75.00");
        d->SetTaxLine("SchC:8");
        d->NameCtrl()->SetValue("Advertising");  // fires the live summary
        d->ShowStatic();
        d->Body()->forcedFocus = d->NameCtrl();
        d->NameCtrl()->SetFocus();
        d->NameCtrl()->SetInsertionPointEnd();
        return d;
    }
    if (which == "tax_summary") {
        auto* d = new TaxSummaryDialog(frame, ctx);
        d->ShowStatic();
        return d;
    }
    if (which == "category_delete") {
        const tf::Account* g = L.findAccount("Expenses:Food:Groceries");
        const tf::Account* to = L.findAccount("Expenses:Food:Dining Out");
        if (!g) return nullptr;
        auto* d = new ReassignDialog(frame, ctx, g->id, ReassignDialog::Mode::Delete);
        if (to) d->List()->SetItems(pickItems(L, tf::replacementChoices(L, g->id), g->parentId), to->id);
        d->Sync();
        d->ShowStatic();
        d->Body()->forcedFocus = d->Search();
        return d;
    }
    return nullptr;
}

}  // namespace catui
