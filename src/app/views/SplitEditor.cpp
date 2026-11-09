#include "views/SplitEditor.h"

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "Invest.h"
#include "Journal.h"
#include "Widgets.h"
#include "views/RegisterView.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kBoxH = 24;
constexpr int kFootH = SplitEditor::kRowH * SplitEditor::kFootRows;
constexpr wchar_t kGlyphClose = 0xE711;

const wxFont& glyphFont(double pt) {
    static std::map<int, wxFont> cache;
    int key = static_cast<int>(pt * 10);
    auto it = cache.find(key);
    if (it == cache.end()) it = cache.emplace(key, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

// The small "remove line" button at the end of a line.
class RemoveButton : public wxWindow {
public:
    RemoveButton(wxWindow* parent, const wxString& name) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(24, 24), wxBORDER_NONE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetCursor(wxCursor(wxCURSOR_HAND));
        SetToolTip(name + " (Ctrl+Delete)");
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            if (hover_) theme::fillRoundRect(dc, GetClientRect(), 5, c.negativeSoft);
            dc.SetFont(glyphFont(7));
            dc.SetTextForeground(hover_ ? c.negative : c.textFaint);
            wxString g(kGlyphClose);
            auto gs = dc.GetTextExtent(g);
            auto sz = GetClientSize();
            dc.DrawText(g, (sz.x - gs.x) / 2, (sz.y - gs.y) / 2);
        });
        Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { if (onClick) onClick(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return GetToolTipText(); };
        acc->role = [](int) { return wxROLE_SYSTEM_PUSHBUTTON; };
        acc->action = [this](int) { if (onClick) onClick(); };
        SetAccessible(acc);
    }
    std::function<void()> onClick;
    bool AcceptsFocusFromKeyboard() const override { return false; }

private:
    bool hover_ = false;
};
}  // namespace

SplitEditor::SplitEditor(wxWindow* parent, RegisterView* view, AppContext& ctx, bool inGrid)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 5 * kRowH), wxTAB_TRAVERSAL), view_(view), ctx_(ctx), inGrid_(inGrid) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(colors().surface);
    SetName(inGrid ? "Split editor" : "New split transaction");
    date_ = MakeField("Date", "mm/dd/yyyy");
    num_ = MakeField("Num", "Num");
    payee_ = MakeField("Payee", "Payee");
    memo_ = MakeField("Memo", "Memo");
    dateField_ = DateField::Attach(date_, ctx_, wxSize(2, 2));
    addLine_ = new FlatButton(this, "+ Add line", ButtonStyle::Ghost);
    addLine_->SetAccessibleName("Add a split line (Ctrl+Insert)");
    addLine_->onClick = [this] {
        AddLine(nullptr, false);
        Place();
        if (onSizeChanged) onSizeChanged();
        FocusLine(static_cast<int>(lines_.size()) - 1, FAcct);
    };
    balanceTo_ = new PickerBox(this, "Balance to account");
    balanceTo_->placeholder = wxString(L"Balance to\x2026");
    balanceBtn_ = new FlatButton(this, "Balance", ButtonStyle::Secondary);
    balanceBtn_->SetAccessibleName("Balance the transaction to the chosen account");
    balanceBtn_->onClick = [this] { BalanceTo(); };
    balanceTo_->onChange = [this](int) { BalanceTo(); };
    cancel_ = new FlatButton(this, "Cancel", ButtonStyle::Secondary);
    cancel_->SetAccessibleName("Cancel the split transaction (Esc)");
    cancel_->onClick = [this] {
        if (onCancel) onCancel();
    };
    save_ = new FlatButton(this, "Save", ButtonStyle::Primary);
    save_->SetAccessibleName("Save the split transaction (Enter)");
    save_->onClick = [this] { Commit(); };
    for (auto* t : {date_, num_, payee_, memo_}) {
        t->Bind(wxEVT_SET_FOCUS, [this, t](wxFocusEvent& e) { focused_ = t; Refresh(); e.Skip(); });
        t->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { focused_ = nullptr; Refresh(); e.Skip(); });
        t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Commit(); });
    }
    // QuickFill: a known payee on a new transaction brings back its last lines
    payee_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
        e.Skip();
        if (editing_ != tf::kNoId || filling_) return;
        bool untouched = true;
        for (auto& l : lines_)
            if (!l.own && (!l.acct->IsEmpty() || !l.out->IsEmpty() || !l.in->IsEmpty())) untouched = false;
        for (auto& l : lines_)
            if (l.own && (!l.out->IsEmpty() || !l.in->IsEmpty())) untouched = false;
        wxString p = payee_->GetValue().Strip(wxString::both);
        if (!untouched || p.empty()) return;
        auto rows = ctx_.ledger->registerRows(view_->AccountId());
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
            if (theme::u8(it->payee).Lower() != p.Lower()) continue;
            auto t = ctx_.ledger->transaction(it->txnId);
            if (!t || t->splits.size() < 3 || tf::isInvestmentTransaction(*ctx_.ledger, t->id)) break;
            CallAfter([this, tx = *t] {
                filling_ = true;
                ClearLines();
                std::vector<tf::Split> sp = tx.splits;
                std::stable_partition(sp.begin(), sp.end(), [this](const tf::Split& s) { return s.accountId == view_->AccountId(); });
                for (auto& s : sp) {
                    tf::Split copy;
                    copy.accountId = s.accountId;
                    copy.amount = s.amount;
                    copy.memo = s.memo;
                    AddLine(&copy, s.accountId == view_->AccountId());
                }
                if (memo_->IsEmpty()) memo_->ChangeValue(theme::u8(tx.memo));
                filling_ = false;
                EnsureBlankLine();
                Recalc();
                Place();
                if (onSizeChanged) onSizeChanged();
                if (ctx_.setStatus) ctx_.setStatus("Filled the lines of the last " + theme::u8(tx.payee) + " transaction. Change any amount, or Enter to save.");
            });
            break;
        }
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (k == WXK_ESCAPE) {
            if (dateField_ && dateField_->PopupShown()) { e.Skip(); return; }
            if (onCancel) onCancel();
            return;
        }
        if ((k == WXK_DELETE || k == WXK_NUMPAD_DELETE) && e.ControlDown()) {
            int f = 0;
            int i = LineOf(FindFocus(), &f);
            if (i >= 0) {
                // after the key returns: the focused field receiving it is among the windows destroyed
                CallAfter([this, i] { RemoveLine(i); });
                return;
            }
        }
        if ((k == WXK_INSERT || k == WXK_NUMPAD_INSERT) && e.ControlDown()) {
            addLine_->Click();
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_PAINT, &SplitEditor::OnPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); Refresh(); e.Skip(); });
    auto* acc = new SimpleAccessible(this);
    acc->name = [this](int) {
        tf::Money diff = debits_ - credits_;
        wxString s = wxString(inGrid_ ? "Split editor" : "New split transaction") + wxString::Format(", %d lines", ShownLines());
        if (journal_) s += ", debits " + theme::money(debits_) + ", credits " + theme::money(credits_);
        return s + (diff.isZero() ? wxString(", balanced") : ", off by " + theme::money(diff.abs()));
    };
    acc->role = [](int) { return wxROLE_SYSTEM_GROUPING; };
    SetAccessible(acc);
}

wxTextCtrl* SplitEditor::MakeField(const wxString& name, const wxString& hint, long style) {
    auto* label = new wxStaticText(this, wxID_ANY, name, wxPoint(0, 0), wxSize(0, 0));
    label->SetForegroundColour(colors().surface);
    auto* t = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER | style);
    t->SetName(name);
    labels_[t] = label;
    t->SetHint(hint);
    t->SetFont(theme::font(Font::Body));
    t->SetBackgroundColour(colors().surface);
    t->SetForegroundColour(colors().text);
    return t;
}

void SplitEditor::Rename(wxTextCtrl* t, const wxString& name) {
    t->SetName(name);
    if (auto it = labels_.find(t); it != labels_.end()) it->second->SetLabel(name);
}

void SplitEditor::DestroyField(wxWindow* w) {
    if (!w) return;
    if (auto it = labels_.find(static_cast<wxTextCtrl*>(w)); it != labels_.end()) {
        it->second->Destroy();
        labels_.erase(it);
    }
    w->Destroy();
}

void SplitEditor::ClearLines() {
    for (auto& l : lines_) {
        for (wxWindow* w : {static_cast<wxWindow*>(l.acct), static_cast<wxWindow*>(l.memo), static_cast<wxWindow*>(l.out),
                            static_cast<wxWindow*>(l.in)})
            DestroyField(w);
        if (l.del) l.del->Destroy();
    }
    lines_.clear();
}

void SplitEditor::AddLine(const tf::Split* s, bool own) {
    Line l;
    if (s) l.split = *s;
    l.own = own;
    int n = static_cast<int>(lines_.size()) + 1;
    l.acct = MakeField(wxString::Format("Line %d account", n), s && s->accountId != tf::kNoId ? wxString() : wxString("Account or category"));
    l.memo = MakeField(wxString::Format("Line %d memo", n), s ? wxString() : wxString("Memo"));
    l.out = MakeField(wxString::Format("Line %d payment", n), "", wxTE_RIGHT);
    l.in = MakeField(wxString::Format("Line %d deposit", n), "", wxTE_RIGHT);
    auto* del = new RemoveButton(this, wxString::Format("Remove line %d", n));
    l.del = del;
    // keep the footer buttons after the lines in tab order
    l.in->MoveBeforeInTabOrder(addLine_);
    l.out->MoveBeforeInTabOrder(l.in);
    l.memo->MoveBeforeInTabOrder(l.out);
    l.acct->MoveBeforeInTabOrder(l.memo);
    filling_ = true;
    if (s) {
        if (s->accountId != tf::kNoId) l.acct->ChangeValue(LabelOf(s->accountId));
        l.memo->ChangeValue(theme::u8(s->memo));
        SetLineAmount(l, s->amount);
    }
    filling_ = false;
    lines_.push_back(l);
    for (size_t k = 0; k < lines_.size(); ++k) NameLine(k);
    BindLine(static_cast<int>(lines_.size()) - 1);
}

void SplitEditor::BindLine(int i) {
    Line& l = lines_[static_cast<size_t>(i)];
    wxTextCtrl* fields[] = {l.acct, l.memo, l.out, l.in};
    for (auto* t : fields) {
        t->Bind(wxEVT_SET_FOCUS, [this, t](wxFocusEvent& e) {
            focused_ = t;
            int f = 0;
            int li = LineOf(t, &f);
            if (li >= 0 && (f == FOut || f == FIn) && !t->IsEmpty()) CallAfter([t] { t->SelectAll(); });
            Refresh();
            e.Skip();
        });
        t->Bind(wxEVT_KILL_FOCUS, [this, t](wxFocusEvent& e) {
            focused_ = nullptr;
            int f = 0;
            int li = LineOf(t, &f);
            if (li >= 0 && f == FAcct) FillRemainder(li);
            Refresh();
            e.Skip();
        });
        t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Commit(); });
        t->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            e.Skip();
            if (filling_) return;
            error_.clear();
            Recalc();
            size_t before = lines_.size();
            EnsureBlankLine();
            if (lines_.size() != before) {
                Place();
                if (onSizeChanged) onSizeChanged();
            }
            Refresh();
        });
    }
    // inline completion of the account: the first account or category starting with what is typed
    l.acct->Bind(wxEVT_CHAR_HOOK, [this, t = l.acct](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (k == WXK_BACK || k == WXK_DELETE) {
            // remove the completed part first, then delete as usual
            long from, to;
            t->GetSelection(&from, &to);
            if (from != to && to == t->GetLastPosition() && k == WXK_BACK) {
                filling_ = true;
                t->Remove(from, to);
                filling_ = false;
            }
            t->SetClientData(reinterpret_cast<void*>(1));  // no completion on this change
        } else if (k == WXK_DOWN && e.AltDown()) {
            // every match in a menu
            wxString q = t->GetValue().Lower();
            wxMenu m;
            std::vector<wxString> shown;
            for (auto& c : choices_)
                if (q.empty() || c.Lower().Contains(q)) {
                    shown.push_back(c);
                    m.Append(static_cast<int>(shown.size()), c);
                    if (shown.size() >= 30) break;
                }
            if (!shown.empty()) {
                int id = t->GetPopupMenuSelectionFromUser(m, wxPoint(0, t->GetSize().y));
                if (id >= 1 && id <= static_cast<int>(shown.size())) {
                    t->ChangeValue(shown[static_cast<size_t>(id) - 1]);
                    t->SetInsertionPointEnd();
                    Recalc();
                }
            }
            return;
        } else {
            t->SetClientData(nullptr);
        }
        e.Skip();
    });
    l.acct->Bind(wxEVT_TEXT, [this, t = l.acct](wxCommandEvent& e) {
        e.Skip();
        if (filling_ || t->GetClientData()) return;
        wxString q = t->GetValue();
        if (q.empty() || t->GetInsertionPoint() != t->GetLastPosition()) return;
        wxString lq = q.Lower();
        for (auto& c : choices_) {
            if (c.length() > q.length() && c.Lower().StartsWith(lq)) {
                filling_ = true;
                t->ChangeValue(q + c.Mid(q.length()));
                t->SetSelection(static_cast<long>(q.length()), -1);
                filling_ = false;
                return;
            }
        }
    });
    static_cast<RemoveButton*>(l.del)->onClick = [this, acct = l.acct] {
        int li = LineOf(acct);
        if (li >= 0) CallAfter([this, li] { RemoveLine(li); });
    };
}

int SplitEditor::LineOf(wxWindow* w, int* field) const {
    for (size_t i = 0; i < lines_.size(); ++i) {
        const Line& l = lines_[i];
        wxWindow* f[] = {l.acct, l.memo, l.out, l.in};
        for (int k = 0; k < 4; ++k)
            if (f[k] == w) {
                if (field) *field = k;
                return static_cast<int>(i);
            }
    }
    return -1;
}

void SplitEditor::RemoveLine(int i) {
    if (i < 0 || i >= static_cast<int>(lines_.size())) return;
    Line l = lines_[static_cast<size_t>(i)];
    lines_.erase(lines_.begin() + i);
    for (wxWindow* w : {static_cast<wxWindow*>(l.acct), static_cast<wxWindow*>(l.memo), static_cast<wxWindow*>(l.out),
                        static_cast<wxWindow*>(l.in)})
        DestroyField(w);
    l.del->Destroy();
    // names follow the new line numbers
    for (size_t k = 0; k < lines_.size(); ++k) NameLine(k);
    EnsureBlankLine();
    FollowSelf();
    Recalc();
    Place();
    if (onSizeChanged) onSizeChanged();
    FocusLine(std::min(i, static_cast<int>(lines_.size()) - 1), FAcct);
    Refresh();
}

void SplitEditor::EnsureBlankLine() {
    auto blank = [](const Line& l) { return l.acct->IsEmpty() && l.out->IsEmpty() && l.in->IsEmpty() && l.memo->IsEmpty(); };
    if (lines_.empty() || !blank(lines_.back())) AddLine(nullptr, false);
}

void SplitEditor::StartNew() {
    editing_ = tf::kNoId;
    before_ = tf::Transaction();
    error_.clear();
    journal_ = view_->Mode() == RegisterMode::Journal;
    filling_ = true;
    tf::Date d = lastDate_.valid() ? lastDate_ : view_->Today();
    date_->ChangeValue(theme::date(d));
    num_->ChangeValue("");
    payee_->ChangeValue("");
    memo_->ChangeValue("");
    ClearLines();
    tf::Split own;
    own.accountId = view_->AccountId();
    AddLine(&own, true);
    filling_ = false;
    EnsureBlankLine();
    Relayout();
    Recalc();
    Place();
    Refresh();
}

bool SplitEditor::Load(tf::Id txnId) {
    auto& L = *ctx_.ledger;
    auto t = L.transaction(txnId);
    if (!t) return false;
    if (tf::isInvestmentTransaction(L, txnId)) {
        if (ctx_.setStatus) ctx_.setStatus("This is an investment action: change it in its investment account (Holdings), where shares and lots follow.");
        wxBell();
        return false;
    }
    editing_ = txnId;
    before_ = *t;
    error_.clear();
    journal_ = view_->Mode() == RegisterMode::Journal;
    filling_ = true;
    date_->ChangeValue(theme::date(t->date));
    num_->ChangeValue(theme::u8(t->num));
    payee_->ChangeValue(theme::u8(t->payee));
    memo_->ChangeValue(theme::u8(t->memo));
    ClearLines();
    // the register's own line first, then the debits, then the credits (the journal's order)
    std::vector<tf::Split> sp = t->splits;
    // (the account's view: the lines on this account's side first, e.g. a paycheck's salary before its deductions)
    tf::Money own;
    for (auto& s : sp)
        if (s.accountId == view_->AccountId()) own += s.amount;
    bool debitsFirst = journal_ || own.cents <= 0;
    std::stable_sort(sp.begin(), sp.end(), [this, debitsFirst](const tf::Split& a, const tf::Split& b) {
        bool ao = a.accountId == view_->AccountId(), bo = b.accountId == view_->AccountId();
        if (ao != bo) return ao;
        return debitsFirst ? (a.amount.cents >= 0) > (b.amount.cents >= 0) : (a.amount.cents < 0) > (b.amount.cents < 0);
    });
    for (auto& s : sp) AddLine(&s, s.accountId == view_->AccountId());
    filling_ = false;
    EnsureBlankLine();
    Relayout();
    Recalc();
    Place();
    Refresh();
    return true;
}

void SplitEditor::Relayout() {
    // completion list: categories and accounts (as the register names them) + this account
    choices_ = view_->CategoryChoices();
    if (auto* a = ctx_.ledger->account(view_->AccountId())) choices_.Insert(theme::u8(a->name), 0);
    // balance-to picker: the same accounts
    balanceIds_.clear();
    std::vector<wxString> items;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || a.parentId == tf::kNoId || a.kind == tf::AccountKind::Security) continue;
        balanceIds_.push_back(a.id);
        items.push_back(a.id == view_->AccountId() ? theme::u8(a.name) + " (this account)" : LabelOf(a.id));
    }
    balanceTo_->SetItems(items, -1);
    Place();
}

wxString SplitEditor::LabelOf(tf::Id id) const {
    if (id == view_->AccountId()) {
        auto* a = ctx_.ledger->account(id);
        return a ? theme::u8(a->name) : wxString();
    }
    wxString s = view_->CategoryLabel(id);
    if (s.empty())
        if (auto* a = ctx_.ledger->account(id)) s = theme::u8(a->fullName);
    return s;
}

tf::Id SplitEditor::Resolve(const wxString& textIn, wxString* newName) const {
    auto& L = *ctx_.ledger;
    wxString text = textIn.Strip(wxString::both);
    if (newName) newName->clear();
    if (text.empty()) return tf::kNoId;
    if (auto* own = L.account(view_->AccountId()); own && theme::u8(own->name).CmpNoCase(text) == 0) return own->id;
    if (tf::Id id = view_->CategoryFromLabel(text)) return id;
    if (auto* a = L.findAccount(theme::s8(text))) return a->id;
    wxString t = text;
    if (t.Lower().StartsWith("transfer")) {
        t = t.Mid(8).Strip(wxString::both);
        if (t.StartsWith(":")) t = t.Mid(1).Strip(wxString::both);
        for (auto& a : L.accounts())
            if ((a.type == tf::AccountType::Asset || a.type == tf::AccountType::Liability) && theme::u8(a.name).CmpNoCase(t) == 0) return a.id;
    }
    // a unique leaf name ("Federal" for Expenses:Taxes:Federal)
    tf::Id found = tf::kNoId;
    int n = 0;
    for (auto& a : L.accounts())
        if (!a.placeholder && a.parentId != tf::kNoId && theme::u8(a.name).CmpNoCase(text) == 0) {
            found = a.id;
            ++n;
        }
    if (n == 1) return found;
    if (newName) *newName = text;
    return tf::kNoId;
}

std::optional<tf::Money> SplitEditor::Amount(wxTextCtrl* t, bool* bad) const {
    wxString s = t->GetValue().Strip(wxString::both);
    if (bad) *bad = false;
    if (s.empty()) return std::nullopt;
    auto m = tf::Money::parse(theme::s8(s));
    if (!m) {
        if (bad) *bad = true;
        return std::nullopt;
    }
    return m->abs();
}

bool SplitEditor::IsSelf(const Line& l) const { return Resolve(l.acct->GetValue()) == view_->AccountId(); }

// Deposit - Payment is this account's change on its own line; on any other line it is the
// opposite of that line's split (a category paid for out of this account is debited).
tf::Money SplitEditor::LineAmount(const Line& l) const {
    tf::Money v = Amount(l.in).value_or(tf::Money()) - Amount(l.out).value_or(tf::Money());
    return journal_ || IsSelf(l) ? v : -v;
}

void SplitEditor::SetLineAmount(Line& l, tf::Money amount) {
    tf::Money v = journal_ || IsSelf(l) ? amount : -amount;
    bool was = filling_;
    filling_ = true;
    l.in->ChangeValue(v.cents > 0 ? theme::money(v) : wxString());
    l.out->ChangeValue(v.cents < 0 ? theme::money(-v) : wxString());
    filling_ = was;
}

void SplitEditor::FollowSelf() {
    int a = Anchor();
    if (a < 0 || !Hidden(static_cast<size_t>(a))) return;
    tf::Money others;
    for (size_t k = 0; k < lines_.size(); ++k)
        if (static_cast<int>(k) != a) others += LineAmount(lines_[k]);
    Line& self = lines_[static_cast<size_t>(a)];
    if (LineAmount(self) != -others) SetLineAmount(self, -others);
}

int SplitEditor::Anchor() const {
    for (size_t k = 0; k < lines_.size(); ++k)
        if (lines_[k].own && IsSelf(lines_[k])) return static_cast<int>(k);
    return -1;
}

bool SplitEditor::Hidden(size_t i) const { return !journal_ && static_cast<int>(i) == Anchor(); }

int SplitEditor::RowOf(size_t i) const {
    if (Hidden(i)) return 0;
    int a = journal_ ? -1 : Anchor();
    return static_cast<int>(i) + 1 - (a >= 0 && a < static_cast<int>(i) ? 1 : 0);
}

int SplitEditor::ShownLines() const { return static_cast<int>(lines_.size()) - (!journal_ && Anchor() >= 0 ? 1 : 0); }

int SplitEditor::Num(size_t i) const {
    int r = RowOf(i);
    return r ? r : static_cast<int>(i) + 1;
}

wxString SplitEditor::OffMessage() const {
    tf::Money self, others;
    for (auto& l : lines_) (IsSelf(l) ? self : others) += LineAmount(l);
    tf::Money diff = self + others;
    auto* a = ctx_.ledger->account(view_->AccountId());
    wxString name = a ? theme::u8(a->name) : wxString("this account");
    // both as this account sees them: its own change, and what the other lines add up to
    return wxString::Format("the other lines add up to %s, %s shows %s; off by %s", theme::money((-others).abs()), name, theme::money(self.abs()),
                            theme::money(diff.abs()));
}

void SplitEditor::NameLine(size_t k) {
    Line& l = lines_[k];
    if (Hidden(k)) {
        // not shown: named apart, so the shown lines keep their numbers
        Rename(l.acct, "This account's line account");
        Rename(l.memo, "This account's line memo");
        Rename(l.out, "This account's line payment");
        Rename(l.in, "This account's line deposit");
        return;
    }
    int n = RowOf(k);
    Rename(l.acct, wxString::Format("Line %d account", n));
    Rename(l.memo, wxString::Format("Line %d memo", n));
    Rename(l.out, wxString::Format(journal_ ? "Line %d credit" : "Line %d payment", n));
    Rename(l.in, wxString::Format(journal_ ? "Line %d debit" : "Line %d deposit", n));
    l.del->SetToolTip(wxString::Format("Remove line %d (Ctrl+Delete)", n));
}

void SplitEditor::SyncMode() {
    bool j = view_->Mode() == RegisterMode::Journal;
    if (j == journal_) return;
    // this account's lines read the same both ways; any other line's amount changes column
    // (its text as typed, so an amount that is not a number yet is kept too)
    for (auto& l : lines_)
        if (!IsSelf(l)) {
            wxString o = l.out->GetValue(), i = l.in->GetValue();
            filling_ = true;
            l.out->ChangeValue(i);
            l.in->ChangeValue(o);
            filling_ = false;
        }
    journal_ = j;
    for (size_t k = 0; k < lines_.size(); ++k) NameLine(k);
    error_.clear();
    Recalc();  // back in the account's view, this account's line takes the others' total again
    Place();
    if (onSizeChanged) onSizeChanged();  // its row comes or goes
}

void SplitEditor::Recalc() {
    FollowSelf();
    debits_ = credits_ = tf::Money();
    for (auto& l : lines_) {
        tf::Money a = LineAmount(l);
        (a.cents > 0 ? debits_ : credits_) += a.abs();
    }
    bool off = debits_ != credits_;
    if (balanceTo_->IsShown() != off || balanceBtn_->IsShown() != off) {
        balanceTo_->Show(off);
        balanceBtn_->Show(off);
        Place();
    }
    Refresh();
}

void SplitEditor::FillRemainder(int i) {
    if (i < 0 || i >= static_cast<int>(lines_.size())) return;
    Line& l = lines_[static_cast<size_t>(i)];
    if (l.acct->GetValue().Strip(wxString::both).empty() || !l.out->IsEmpty() || !l.in->IsEmpty()) return;
    tf::Money sum;  // debits - credits of the other lines
    for (size_t k = 0; k < lines_.size(); ++k)
        if (static_cast<int>(k) != i) sum += LineAmount(lines_[k]);
    if (sum.isZero()) return;
    SetLineAmount(l, -sum);
    Recalc();
}

void SplitEditor::BalanceTo() {
    int s = balanceTo_->Selection();
    if (s < 0 || s >= static_cast<int>(balanceIds_.size())) {
        balanceTo_->SetFocus();
        if (ctx_.setStatus) ctx_.setStatus("Choose the account that takes the difference, then Balance.");
        return;
    }
    tf::Id id = balanceIds_[static_cast<size_t>(s)];
    tf::Money sum;
    for (auto& l : lines_) sum += LineAmount(l);
    if (sum.isZero()) return;
    // that account's last line takes the difference, else the empty line at the end
    int target = -1;
    for (int k = static_cast<int>(lines_.size()) - 1; k >= 0 && target < 0; --k)
        if (Resolve(lines_[static_cast<size_t>(k)].acct->GetValue()) == id) target = k;
    if (target < 0) {
        EnsureBlankLine();
        target = static_cast<int>(lines_.size()) - 1;
        filling_ = true;
        lines_.back().acct->ChangeValue(LabelOf(id));
        filling_ = false;
    }
    Line& l = lines_[static_cast<size_t>(target)];
    tf::Money now = LineAmount(l) - sum;
    SetLineAmount(l, now);
    error_.clear();
    EnsureBlankLine();
    Recalc();
    Place();
    if (onSizeChanged) onSizeChanged();
    balanceTo_->SetSelection(-1);
    if (ctx_.setStatus) ctx_.setStatus("Balanced to " + LabelOf(id) + ". Enter saves.");
    FocusLine(target, l.out->IsEmpty() ? FIn : FOut);
}

void SplitEditor::Fail(const wxString& msg, wxWindow* focus) {
    error_ = msg;
    if (ctx_.setStatus) ctx_.setStatus(msg);
    wxBell();
    if (focus) focus->SetFocus();
    Refresh();
}

void SplitEditor::Commit() {
    auto& L = *ctx_.ledger;
    // a line whose account was just typed takes what is left
    int f = 0;
    int cur = LineOf(FindFocus(), &f);
    if (cur >= 0 && f == FAcct) FillRemainder(cur);
    auto d = tf::Date::parse(theme::s8(date_->GetValue()));
    if (!d) return Fail("Enter the date as mm/dd/yyyy.", date_);
    struct Draft {
        int line;
        tf::Split split;
        wxString newName;
    };
    std::vector<Draft> drafts;
    for (size_t i = 0; i < lines_.size(); ++i) {
        const Line& l = lines_[i];
        bool badI = false, badO = false;
        auto in = Amount(l.in, &badI);
        auto out = Amount(l.out, &badO);
        if (badI) return Fail(wxString::Format("Line %d: the amount is not a number.", Num(i)), l.in);
        if (badO) return Fail(wxString::Format("Line %d: the amount is not a number.", Num(i)), l.out);
        if (in && out && !in->isZero() && !out->isZero())
            return Fail(wxString::Format(journal_ ? "Line %d has both a debit and a credit; keep one." : "Line %d has an amount in both columns; keep one.",
                                         Num(i)),
                        l.in);
        tf::Money amt = LineAmount(l);
        wxString text = l.acct->GetValue().Strip(wxString::both);
        if (text.empty() && amt.isZero()) continue;
        if (text.empty()) return Fail(wxString::Format("Line %d has an amount but no account. Choose one, or clear the amount.", Num(i)), l.acct);
        Draft dft;
        dft.line = static_cast<int>(i);
        dft.split = l.split;
        dft.split.txnId = editing_;
        dft.split.amount = amt;
        dft.split.memo = theme::s8(l.memo->GetValue());
        dft.split.accountId = Resolve(text, &dft.newName);
        if (dft.split.accountId != l.split.accountId) {
            // another account: a new split (no cleared state, no bank id carried over)
            dft.split.id = tf::kNoId;
            dft.split.state = tf::ClearState::Uncleared;
            dft.split.reconcileDate = tf::Date();
            dft.split.fitid.clear();
            dft.split.quantity = 0;
        }
        if (auto* a = L.account(dft.split.accountId); a && a->kind == tf::AccountKind::Security)
            return Fail(wxString::Format("Line %d is a holding (%s): shares move only through investment actions in its investment account.",
                                         Num(i), theme::u8(a->name)),
                        l.acct);
        if (auto* a = L.account(dft.split.accountId); a && a->placeholder && a->parentId == tf::kNoId)
            return Fail(wxString::Format("Line %d: choose an account under %s, not the group itself.", Num(i), theme::u8(a->name)), l.acct);
        drafts.push_back(dft);
    }
    // zero lines are dropped once the transaction has more than two
    if (drafts.size() > 2)
        drafts.erase(std::remove_if(drafts.begin(), drafts.end(), [](const Draft& x) { return x.split.amount.isZero(); }), drafts.end());
    if (drafts.size() < 2) {
        if (int a = Anchor(); !journal_ && a >= 0)
            return Fail("Enter a category (or account) and its amount on line 1.", lines_.size() > 1 ? lines_[a == 0 ? 1 : 0].acct : payee_);
        return Fail("A transaction needs at least two lines: where the money comes from and where it goes.", lines_.size() > 1 ? lines_[1].acct : payee_);
    }
    tf::Money dr, cr;
    for (auto& x : drafts) (x.split.amount.cents > 0 ? dr : cr) += x.split.amount.abs();
    if (dr != cr) {
        Recalc();
        if (journal_)
            return Fail("Not saved: debits " + theme::money(dr) + ", credits " + theme::money(cr) + ", off by " + theme::money((dr - cr).abs()) +
                            ". Change an amount or use Balance to.",
                        balanceTo_);
        return Fail("Not saved: " + OffMessage() + ". Change an amount or use Balance to.", balanceTo_);
    }
    bool touchesSelf = false;
    for (auto& x : drafts)
        if (x.split.accountId == view_->AccountId()) touchesSelf = true;
    tf::Transaction t = editing_ != tf::kNoId ? before_ : tf::Transaction();
    t.date = *d;
    t.num = theme::s8(num_->GetValue().Strip(wxString::both));
    t.payee = theme::s8(payee_->GetValue().Strip(wxString::both));
    t.memo = theme::s8(memo_->GetValue());
    t.splits.clear();
    std::vector<std::pair<size_t, std::string>> toCreate;  // split index -> full path
    std::vector<tf::AccountType> types;
    for (auto& x : drafts) {
        if (x.split.accountId == tf::kNoId) {
            std::string name = theme::s8(x.newName);
            bool income = x.split.amount.cents < 0;
            std::string path = name;
            auto lower = wxString(name).Lower();
            bool rooted = lower.StartsWith("income:") || lower.StartsWith("expenses:");
            if (!rooted) path = std::string(income ? "Income:" : "Expenses:") + name;
            toCreate.push_back({t.splits.size(), path});
            types.push_back(wxString(path).Lower().StartsWith("income:") ? tf::AccountType::Income : tf::AccountType::Expense);
        }
        t.splits.push_back(x.split);
    }
    bool newPayee = false;
    if (!t.payee.empty()) {
        newPayee = true;
        wxString lp = theme::u8(t.payee).Lower();
        for (auto& p : L.payees())
            if (theme::u8(p).Lower() == lp) { newPayee = false; break; }
    }
    bool edit = editing_ != tf::kNoId;
    tf::Id savedId = editing_;
    try {
        if (!toCreate.empty() || newPayee) {
            auto made = std::make_shared<tf::Id>(tf::kNoId);
            ctx_.run(tf::makeSnapshot(edit ? "Edit Split Transaction" : "Add Split Transaction", [t, toCreate, types, edit, made](tf::Ledger& l) mutable {
                for (size_t k = 0; k < toCreate.size(); ++k) t.splits[toCreate[k].first].accountId = l.ensureAccount(toCreate[k].second, types[k]);
                if (edit) l.updateTransaction(t);
                else {
                    t.id = tf::kNoId;
                    l.addTransaction(t);
                }
                *made = t.id;
            }));
            savedId = *made;
        } else if (edit) {
            ctx_.run(tf::makeEditTransaction(before_, t));
        } else {
            t.id = tf::kNoId;
            ctx_.run(tf::makeAddTransaction(t));
            auto st = L.db().prepare("SELECT MAX(id) FROM transactions");
            if (st.step()) savedId = st.i64(0);
        }
    } catch (const std::exception& e) {
        return Fail(theme::u8(e.what()));
    }
    lastDate_ = *d;
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(journal_ ? "Saved %s: %d lines, debits = credits = " : "Saved %s: %d lines, total ",
                                        theme::u8(t.payee.empty() ? std::string("transaction") : t.payee),
                                        static_cast<int>(t.splits.size()) - (journal_ || Anchor() < 0 ? 0 : 1)) +
                       theme::money(dr) + (touchesSelf ? wxString() : wxString(" (not in this account)")) + ".  Ctrl+Z undoes it.");
    if (onSaved) onSaved(savedId);
}

void SplitEditor::FocusPayee() { payee_->SetFocus(); }

void SplitEditor::FocusLine(int line, int field) {
    if (line >= 0 && line < static_cast<int>(lines_.size()) && Hidden(static_cast<size_t>(line)))
        line = line + 1 < static_cast<int>(lines_.size()) ? line + 1 : line - 1;
    if (line < 0 || line >= static_cast<int>(lines_.size())) return;
    Line& l = lines_[static_cast<size_t>(line)];
    wxTextCtrl* f[] = {l.acct, l.memo, l.out, l.in};
    f[std::clamp(field, 0, 3)]->SetFocus();
}

bool SplitEditor::HasFocusInside() const {
    for (wxWindow* w = wxWindow::FindFocus(); w; w = w->GetParent())
        if (w == this) return true;
    return false;
}

void SplitEditor::DemoFocus(int line, int field) {
    if (line < 0 || line >= static_cast<int>(lines_.size())) return;
    Line& l = lines_[static_cast<size_t>(line)];
    wxTextCtrl* f[] = {l.acct, l.memo, l.out, l.in};
    wxTextCtrl* t = f[std::clamp(field, 0, 3)];
    t->SetFocus();
    t->SetInsertionPointEnd();
    focused_ = t;
    Refresh();
}

wxRect SplitEditor::FieldRect(int row, int col) const {
    auto& cols = view_->Columns();
    int y = row * kRowH + (kRowH - kBoxH) / 2;
    if (col < 0) {
        // a line's account: from the payee column to the end of the category column, indented
        int x = cols.x[RegisterColumns::Payee] + 22;
        int r = cols.x[RegisterColumns::Category] + cols.w[RegisterColumns::Category] - 4;
        return wxRect(x, y, r - x, kBoxH);
    }
    return wxRect(cols.x[col] + 4, y, cols.w[col] - 8, kBoxH);
}

void SplitEditor::Place() {
    auto place = [](wxTextCtrl* t, const wxRect& r) {
        int h = t->GetBestSize().y;
        t->SetSize(r.x + 6, r.y + (r.height - h) / 2, std::max(10, r.width - 12), h);
    };
    {
        // the date box reaches closer to its edges, so the date clears the calendar button
        wxRect r = FieldRect(0, RegisterColumns::Date);
        int h = date_->GetBestSize().y;
        date_->SetSize(r.x + 4, r.y + (r.height - h) / 2, std::max(10, r.width - 5), h);
    }
    place(num_, FieldRect(0, RegisterColumns::Num));
    place(payee_, FieldRect(0, RegisterColumns::Payee));
    {
        // the transaction memo takes the category and memo columns
        wxRect a = FieldRect(0, RegisterColumns::Memo);
        place(memo_, a);
    }
    auto& cols = view_->Columns();
    for (size_t i = 0; i < lines_.size(); ++i) {
        int row = RowOf(i);
        auto& l = lines_[i];
        for (wxWindow* w : {static_cast<wxWindow*>(l.acct), static_cast<wxWindow*>(l.memo), static_cast<wxWindow*>(l.out),
                            static_cast<wxWindow*>(l.in), l.del})
            w->Show(row > 0);
        if (row == 0) continue;
        place(l.acct, FieldRect(row, -1));
        place(l.memo, FieldRect(row, RegisterColumns::Memo));
        place(l.out, FieldRect(row, RegisterColumns::Out));
        place(l.in, FieldRect(row, RegisterColumns::In));
        int cx = cols.x[RegisterColumns::Cleared] + cols.w[RegisterColumns::Cleared] / 2;
        l.del->SetSize(cx - 12, row * kRowH + 2, 24, 24);
    }
    int fy = (1 + ShownLines()) * kRowH;
    int by = fy + kRowH + 1;
    const int bh = 26;
    auto bs = addLine_->GetBestSize();
    addLine_->SetSize(cols.x[RegisterColumns::Payee] + 10, by, bs.x, bh);
    int right = cols.right - 12;
    auto sv = save_->GetBestSize();
    int sw = std::max(sv.x, 76);
    save_->SetSize(right - sw, by, sw, bh);
    right -= sw + 8;
    auto cb = cancel_->GetBestSize();
    cancel_->SetSize(right - cb.x, by, cb.x, bh);
    right -= cb.x + 16;
    if (balanceBtn_->IsShown()) {
        auto bb = balanceBtn_->GetBestSize();
        balanceBtn_->SetSize(right - bb.x, by, bb.x, bh);
        right -= bb.x + 6;
        balanceTo_->SetSize(right - 230, by - 1, 230, bh + 2);
    }
}

void SplitEditor::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    auto sz = GetClientSize();
    auto& cols = view_->Columns();
    dc.SetBackground(wxBrush(inGrid_ ? c.surface : c.appBg));
    dc.Clear();
    wxRect card(cols.left, 0, cols.right - cols.left, sz.y);
    if (!inGrid_) card = wxRect(cols.left, 2, cols.right - cols.left, sz.y - 6);
    theme::fillRoundRect(dc, card, inGrid_ ? 2 : theme::kRadius + 2, c.surface, c.accent);
    // left accent edge
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(c.accent));
    dc.DrawRectangle(card.x, card.y + 1, 3, card.height - 2);
    // header row band
    int headBottom = kRowH;
    dc.SetBrush(wxBrush(theme::blend(c.accentSoft, c.surface, 0.55)));
    dc.DrawRectangle(card.x + 3, card.y + 1, card.width - 4, headBottom - card.y - 1);
    // footer band
    int fy = (1 + ShownLines()) * kRowH;
    dc.SetBrush(wxBrush(c.surfaceAlt));
    dc.DrawRectangle(card.x + 3, fy, card.width - 4, card.GetBottom() - fy);
    dc.SetPen(wxPen(c.border));
    dc.DrawLine(card.x + 3, fy, card.GetRight(), fy);
    dc.DrawLine(card.x + 3, headBottom, card.GetRight(), headBottom);
    const wxColour hair = theme::blend(c.border, c.surface, 0.4);
    for (int i = 1; i < ShownLines(); ++i) {
        int y = (1 + i) * kRowH;
        dc.SetPen(wxPen(hair));
        dc.DrawLine(cols.x[RegisterColumns::Payee], y, card.GetRight() - 1, y);
    }
    // field boxes
    auto box = [&](wxTextCtrl* t, const wxRect& r) {
        bool focus = t == focused_;
        if (focus) {
            wxRect halo = r;
            halo.Inflate(2);
            theme::fillRoundRect(dc, halo, 6, theme::blend(c.surface, c.accent, 0.16));
            theme::fillRoundRect(dc, r, 5, c.surface, c.accent);
        } else {
            theme::fillRoundRect(dc, r, 5, c.surface, c.border);
        }
    };
    box(date_, FieldRect(0, RegisterColumns::Date));
    box(num_, FieldRect(0, RegisterColumns::Num));
    box(payee_, FieldRect(0, RegisterColumns::Payee));
    box(memo_, FieldRect(0, RegisterColumns::Memo));
    // header: "Split" and this account's side
    dc.SetFont(theme::font(Font::Body));
    int ty = (kRowH - dc.GetCharHeight()) / 2;
    int catX = cols.x[RegisterColumns::Category] + 12;
    dc.SetTextForeground(c.accent);
    dc.SetFont(theme::font(Font::BodyBold));
    wxString title = editing_ != tf::kNoId ? wxString("Editing split") : wxString("New split");
    dc.DrawText(title, catX, ty);
    int tx = catX + dc.GetTextExtent(title).x;
    dc.SetFont(theme::font(Font::Body));
    dc.SetTextForeground(c.textMuted);
    int filled = 0;
    for (size_t i = 0; i < lines_.size(); ++i)
        if (!Hidden(i) && (!lines_[i].acct->IsEmpty() || !lines_[i].out->IsEmpty() || !lines_[i].in->IsEmpty())) ++filled;
    // up to the memo box, never under it (narrow windows)
    int roomLines = FieldRect(0, RegisterColumns::Memo).x - 8 - tx;
    if (roomLines > 12)
        theme::drawTextEllipsized(dc, wxString::Format(filled == 1 ? L"  \x00B7  %d line" : L"  \x00B7  %d lines", filled), tx, ty, roomLines);
    tf::Money self;
    for (auto& l : lines_)
        if (Resolve(l.acct->GetValue()) == view_->AccountId()) self += LineAmount(l);
    dc.SetFont(theme::font(Font::NumericBold));
    if (self.cents < 0) {
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, theme::money(-self), cols.x[RegisterColumns::Out] + cols.w[RegisterColumns::Out] - 12, ty);
    } else if (self.cents > 0) {
        dc.SetTextForeground(c.positive);
        theme::drawTextRight(dc, theme::money(self), cols.x[RegisterColumns::In] + cols.w[RegisterColumns::In] - 12, ty);
    }
    // each shown line's share of its side (debits or credits), under Balance, once a side has two
    int nDebit = 0, nCredit = 0;
    tf::Money sideDr, sideCr;
    for (size_t i = 0; i < lines_.size(); ++i) {
        if (Hidden(i)) continue;
        tf::Money a = LineAmount(lines_[i]);
        if (a.cents > 0) ++nDebit, sideDr += a;
        if (a.cents < 0) ++nCredit, sideCr -= a;
    }
    // lines
    for (size_t i = 0; i < lines_.size(); ++i) {
        int row = RowOf(i);
        if (row == 0) continue;
        auto& l = lines_[i];
        int ly = row * kRowH;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        wxString n = wxString::Format("%d", row);
        theme::drawTextRight(dc, n, cols.x[RegisterColumns::Payee] + 14, ly + (kRowH - dc.GetCharHeight()) / 2);
        box(l.acct, FieldRect(row, -1));
        box(l.memo, FieldRect(row, RegisterColumns::Memo));
        box(l.out, FieldRect(row, RegisterColumns::Out));
        box(l.in, FieldRect(row, RegisterColumns::In));
        {
            tf::Money a = LineAmount(l);
            wxString share = a.cents > 0 && nDebit >= 2    ? theme::u8(tf::formatShare(a, sideDr))
                             : a.cents < 0 && nCredit >= 2 ? theme::u8(tf::formatShare(-a, sideCr))
                                                           : wxString();
            if (!share.empty()) {
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, share, cols.x[RegisterColumns::Balance] + cols.w[RegisterColumns::Balance] - 12,
                                     ly + (kRowH - dc.GetCharHeight()) / 2);
            }
        }
        // what the typed account resolves to: a dot in its type's colour, or "new" for a name to create
        wxString text = l.acct->GetValue().Strip(wxString::both);
        if (!text.empty()) {
            wxString nn;
            tf::Id id = Resolve(text, &nn);
            wxRect ar = FieldRect(row, -1);
            if (id == tf::kNoId) {
                dc.SetFont(theme::font(Font::SmallBold));
                bool income = LineAmount(l).cents < 0;
                wxString tag = income ? "new income category" : "new category";
                auto ts = dc.GetTextExtent(tag);
                wxRect chip(ar.GetRight() - ts.x - 18, ar.y + 4, ts.x + 12, ar.height - 8);
                theme::fillRoundRect(dc, chip, chip.height / 2, c.warningSoft);
                dc.SetTextForeground(theme::blend(c.warning, c.text, 0.35));
                dc.DrawText(tag, chip.x + 6, chip.y + (chip.height - ts.y) / 2);
            }
        }
        if (l.own) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
        }
    }
    // footer, first row: the balance state and the totals under the amounts (journal: debits and
    // credits; account's view: what the other lines add up to, to compare with this account's
    // amount in the header). The message gets the room left of the grey label, wrapped onto two
    // lines when it needs them, so it never runs under the label or into the totals.
    tf::Money diff = debits_ - credits_;
    int sx = FieldRect(1, -1).x + 4;  // under the account boxes: the widest room left of the label
    dc.SetFont(theme::font(Font::Small));
    bool follows = !journal_ && Anchor() >= 0;
    wxString totalsLabel = journal_ ? wxString("totals") : follows ? wxString("total") : wxString("other lines");
    int lw = dc.GetTextExtent(totalsLabel).x;
    int totalsX = cols.x[RegisterColumns::Out] - lw - 2;
    dc.DrawText(totalsLabel, totalsX, fy + (kRowH - dc.GetCharHeight()) / 2);
    dc.SetFont(theme::font(Font::SmallBold));
    int limit = std::max(40, totalsX - 14 - sx);
    auto drawMessage = [&](const wxString& msg) {
        // greedy word wrap into at most two lines; the second is ellipsized
        int lh = dc.GetCharHeight();
        wxString first, rest = msg;
        if (dc.GetTextExtent(msg).x > limit) {
            wxString cur;
            size_t i = 0;
            wxArrayString words = wxSplit(msg, ' ', 0);
            for (; i < words.size(); ++i) {
                wxString t = cur.empty() ? words[i] : cur + " " + words[i];
                if (dc.GetTextExtent(t).x > limit && !cur.empty()) break;
                cur = t;
            }
            first = cur;
            rest.clear();
            for (; i < words.size(); ++i) rest += (rest.empty() ? "" : " ") + words[i];
        }
        if (first.empty()) {
            theme::drawTextEllipsized(dc, msg, sx, fy + (kRowH - lh) / 2, limit);
            return;
        }
        int top = fy + (kRowH - 2 * lh - 1) / 2;
        theme::drawTextEllipsized(dc, first, sx, top, limit);
        theme::drawTextEllipsized(dc, rest, sx, top + lh + 1, limit);
    };
    if (!error_.empty()) {
        dc.SetTextForeground(c.negative);
        drawMessage(error_);
    } else if (diff.isZero()) {
        dc.SetTextForeground(debits_.isZero() ? c.textMuted : c.positive);
        if (journal_)
            drawMessage(debits_.isZero() ? wxString("Each line: an account and a credit or a debit") : wxString(L"\x2713  Balanced: debits = credits"));
        else {
            auto* a = ctx_.ledger->account(view_->AccountId());
            wxString name = a ? theme::u8(a->name) : wxString("This account");
            if (follows)
                drawMessage(debits_.isZero() ? wxString("Each line: a category (or account) and its amount. ") + name + " takes the total."
                                             : wxString(L"\x2713  ") + name + " takes the total of the lines");
            else
                drawMessage(debits_.isZero() ? wxString("Each line: a category or account and its amount, as this account sees it")
                                             : wxString(L"\x2713  Balanced: the lines add up"));
        }
    } else {
        dc.SetTextForeground(c.negative);
        if (journal_)
            drawMessage(wxString(L"Off by ") + theme::money(diff.abs()) + (diff.cents > 0 ? ": needs a credit" : ": needs a debit") +
                        wxString(L"  \x00B7  saving is refused until it balances"));
        else
            drawMessage(wxString(L"Not balanced: ") + OffMessage());
    }
    dc.SetFont(theme::font(Font::NumericBold));
    int r1n = fy + (kRowH - dc.GetCharHeight()) / 2;
    dc.SetTextForeground(diff.isZero() ? c.textMuted : c.negative);
    if (journal_) {
        theme::drawTextRight(dc, theme::money(credits_), cols.x[RegisterColumns::Out] + cols.w[RegisterColumns::Out] - 12, r1n);
        theme::drawTextRight(dc, theme::money(debits_), cols.x[RegisterColumns::In] + cols.w[RegisterColumns::In] - 12, r1n);
    } else {
        tf::Money others;  // as this account sees them: what its own line should be
        for (auto& l : lines_)
            if (!IsSelf(l)) others -= LineAmount(l);
        int col = others.cents < 0 ? RegisterColumns::Out : RegisterColumns::In;
        theme::drawTextRight(dc, theme::money(others.abs()), cols.x[col] + cols.w[col] - 12, r1n);
    }
    // second row: the keys, between Add line and the buttons
    dc.SetFont(theme::font(Font::Small));
    dc.SetTextForeground(c.textFaint);
    int kx = addLine_->GetRect().GetRight() + 18;
    int kr = (balanceTo_->IsShown() ? balanceTo_->GetPosition().x : cancel_->GetPosition().x) - 16;
    theme::drawTextEllipsized(dc, wxString(L"Enter saves  \x00B7  Esc cancels  \x00B7  Ctrl+Del removes a line  \x00B7  Alt+\x2193 lists accounts"), kx,
                              fy + kRowH + (kRowH - dc.GetCharHeight()) / 2, kr - kx);
}
