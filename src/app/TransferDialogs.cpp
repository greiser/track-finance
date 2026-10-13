#include "TransferDialogs.h"

#include <wx/msgdlg.h>
#include <wx/sizer.h>

#include <stdexcept>
#include <vector>

#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "Theme.h"
#include "Transfer.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace xferui {

namespace {

constexpr int kCardW = 600;
constexpr int kLabelW = 72;

tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }

tf::Date parseDate(const wxString& s) {
    auto d = tf::Date::parse(theme::s8(s));
    if (!d || !d->valid() || d->month() < 1 || d->month() > 12 || d->day() < 1 || d->day() > tf::Date::daysInMonth(d->year(), d->month()))
        return tf::Date();
    return *d;
}

// "Balance 14,671.28" for an asset, "Owes 1,079.16" (or "Credit 20.00") for a card or loan.
wxString balanceNote(const tf::Ledger& L, const tf::Account& a) {
    tf::Money raw = L.balance(a.id);
    if (a.type != tf::AccountType::Liability) return "Balance " + theme::money(raw);
    return raw.cents <= 0 ? "Owes " + theme::money(-raw) : "Credit " + theme::money(raw);
}

class TransferDialog : public ModalCard {
public:
    // payee != kNoId: the Pay form for that card or loan (amount = what it owes).
    TransferDialog(wxWindow* parent, AppContext& ctx, tf::Id current, tf::Id payee)
        : ModalCard(parent, "Transfer money", {}, kCardW), ctx_(ctx) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        for (auto* a : tf::transferAccounts(L)) accounts_.push_back(a->id);

        tf::TransferDefaults d = tf::transferDefaults(L, payee != tf::kNoId ? payee : current);
        if (payee != tf::kNoId) {
            const tf::Account& a = *L.account(payee);
            tf::Money owed = tf::amountOwed(L, payee);
            wxString sub = owed.isZero() ? wxString("Nothing owed right now.") : "Owes " + theme::money(owed) + ".";
            if (d.from != tf::kNoId) sub += " Paid from " + theme::u8(L.account(d.from)->name) + (PaidBefore(payee, d.from) ? " last time." : ".");
            SetHeading(wxString::Format(L"%s %s", a.kind == tf::AccountKind::CreditCard ? "Pay" : "Make a payment to", theme::u8(a.name)), sub);
        } else {
            SetHeading("Transfer money", "One entry: it shows in both registers and moves both balances.");
        }

        auto* grid = new wxFlexGridSizer(2, 12, 14);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s);
            l->SetMinSize(wxSize(kLabelW, -1));
            grid->Add(l, 0, wxTOP, 9);
            return l;
        };
        auto pickerRow = [&](const wxString& name, PickerBox*& picker, wxStaticText*& note, wxStaticText*& err) {
            auto* col = new wxBoxSizer(wxVERTICAL);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            picker = new PickerBox(B, name);
            picker->SetMinSize(wxSize(250, 36));
            row->Add(picker, 0, wxALIGN_CENTER_VERTICAL);
            note = B->AddNote({}, c.textMuted);
            row->Add(note, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
            col->Add(row, 0, wxEXPAND);
            err = B->AddNote({}, c.negative);
            err->Hide();
            col->Add(err, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
        };

        label("&From");
        pickerRow("From account", from_, fromNote_, fromErr_);
        label("&To");
        pickerRow("To account", to_, toNote_, toErr_);

        label("&Amount");
        {
            auto* col = new wxBoxSizer(wxVERTICAL);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            amount_ = B->AddText({}, wxTE_RIGHT, "0.00");
            amount_->SetName("Amount");
            amount_->SetMinSize(wxSize(140, -1));
            row->Add(amount_, 0, wxALL, FormPanel::kFieldPad);
            owedBtn_ = new FlatButton(B, "Balance owed", ButtonStyle::Ghost);
            owedBtn_->onClick = [this] {
                amount_->SetValue(theme::money(tf::amountOwed(*ctx_.ledger, ToId())));
                amount_->SetFocus();
                amount_->SelectAll();
            };
            row->Add(owedBtn_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
            row->AddStretchSpacer(1);
            col->Add(row, 0, wxEXPAND);
            amountErr_ = B->AddNote({}, c.negative);
            amountErr_->Hide();
            col->Add(amountErr_, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
        }

        label("&Date");
        {
            auto* col = new wxBoxSizer(wxVERTICAL);
            date_ = B->AddText(theme::date(todayOf(ctx_)), 0, "mm/dd/yyyy");
            date_->SetName("Date");
            date_->SetMinSize(wxSize(110, -1));
            DateField::Attach(date_, ctx_);
            col->Add(date_, 0, wxALL, FormPanel::kFieldPad);
            dateErr_ = B->AddNote({}, c.negative);
            dateErr_->Hide();
            col->Add(dateErr_, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
        }

        label("&Payee");
        payee_ = B->AddText({}, 0, "Who or what it is for");
        payee_->SetName("Payee");
        grid->Add(payee_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);

        label("&Memo");
        memo_ = B->AddText({}, 0, "Optional");
        memo_->SetName("Memo");
        grid->Add(memo_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        Content()->Add(grid, 0, wxEXPAND);

        summary_ = B->AddNote({}, c.text);
        summary_->SetFont(theme::font(Font::Body));
        B->AddCallout(summary_, c.surfaceAlt, c.border);
        Content()->AddSpacer(FormPanel::kFieldPad + 14);
        Content()->Add(summary_, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
        Content()->AddSpacer(FormPanel::kFieldPad);

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, payee != tf::kNoId ? "Make payment" : "Transfer", ButtonStyle::Primary);
        primary_->SetAccessibleName(payee != tf::kNoId ? "Make the payment" : "Save the transfer");
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        // pickers: names, or the full path where two accounts share a name
        std::vector<wxString> labels;
        for (tf::Id id : accounts_) {
            const tf::Account& a = *L.account(id);
            int same = 0;
            for (tf::Id o : accounts_) same += L.account(o)->name == a.name;
            wxString s = theme::u8(same > 1 ? a.fullName : a.name);
            s.Replace(":", wxString(L" \x203A "));
            labels.push_back(s);
        }
        from_->SetItems(labels, IndexOf(d.from));
        to_->SetItems(labels, IndexOf(d.to));
        if (payee != tf::kNoId) {
            tf::Money owed = tf::amountOwed(L, payee);
            if (!owed.isZero()) amount_->ChangeValue(theme::money(owed));
        }
        payee_->ChangeValue(theme::u8(tf::defaultTransferPayee(L, FromId(), ToId())));
        autoPayee_ = payee_->GetValue();

        from_->onChange = [this](int) { AccountsChanged(); };
        to_->onChange = [this](int) { AccountsChanged(); };
        for (wxTextCtrl* t : {amount_, date_}) t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        amount_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            // normalize "500" -> "500.00"
            if (auto m = tf::Money::parse(theme::s8(amount_->GetValue())); m && !amount_->GetValue().empty())
                amount_->ChangeValue(theme::money(*m));
            e.Skip();
        });
        AccountsChanged();

        // focus the first thing left to fill: the other account, else the amount
        wxWindow* first = amount_;
        if (FromId() == tf::kNoId) first = from_;
        else if (ToId() == tf::kNoId) first = to_;
        first->SetFocus();
        initialFocus = first;
    }

    tf::Id SavedId() const { return saved_; }
    wxTextCtrl* AmountCtrl() { return amount_; }
    void SetTo(tf::Id id) {
        to_->SetSelection(IndexOf(id));
        AccountsChanged();
    }

private:
    int IndexOf(tf::Id id) const {
        for (size_t i = 0; i < accounts_.size(); ++i)
            if (accounts_[i] == id) return static_cast<int>(i);
        return -1;
    }
    tf::Id Pick(const PickerBox* p) const {
        int s = p->Selection();
        return s >= 0 && s < static_cast<int>(accounts_.size()) ? accounts_[s] : tf::kNoId;
    }
    tf::Id FromId() const { return Pick(from_); }
    tf::Id ToId() const { return Pick(to_); }

    bool PaidBefore(tf::Id payee, tf::Id from) const {
        for (auto& r : ctx_.ledger->registerRows(payee))
            if (r.amount.cents > 0 && r.counterId == from) return true;
        return false;
    }

    void AccountsChanged() {
        auto& L = *ctx_.ledger;
        const tf::Account* f = L.account(FromId());
        const tf::Account* t = L.account(ToId());
        fromNote_->SetLabel(f ? balanceNote(L, *f) : wxString());
        toNote_->SetLabel(t ? balanceNote(L, *t) : wxString());
        // the payee follows the accounts until the user types their own
        if (payee_->GetValue() == autoPayee_) {
            autoPayee_ = theme::u8(tf::defaultTransferPayee(L, FromId(), ToId()));
            payee_->ChangeValue(autoPayee_);
        }
        tf::Money owed = tf::amountOwed(L, ToId());
        owedBtn_->Show(!owed.isZero());
        if (!owed.isZero()) {
            owedBtn_->SetLabelText("Balance owed " + theme::money(owed));
            owedBtn_->SetAccessibleName("Use the balance owed, " + theme::money(owed));
            owedBtn_->SetToolTip("Pay off everything " + theme::u8(t->name) + " owes now");
        }
        Revalidate();
    }

    tf::TransferSpec Spec(wxString* amountWhy) const {
        tf::TransferSpec s;
        s.from = FromId();
        s.to = ToId();
        wxString a = amount_->GetValue().Strip(wxString::both);
        if (!a.empty()) {
            if (auto m = tf::Money::parse(theme::s8(a))) s.amount = *m;
            else if (amountWhy) *amountWhy = "Enter an amount like 500.00.";
        }
        s.date = parseDate(date_->GetValue());
        s.payee = theme::s8(payee_->GetValue().Strip(wxString::both));
        s.memo = theme::s8(memo_->GetValue().Strip(wxString::both));
        return s;
    }

    // Live validation, inline under each field. A blank amount is only an error on Submit.
    bool Revalidate(bool showAll = false) {
        auto& L = *ctx_.ledger;
        wxString amountWhy;
        tf::TransferSpec s = Spec(&amountWhy);
        wxString fromWhy, toWhy, dateWhy;
        if (s.from == tf::kNoId) fromWhy = "Choose the account the money comes from.";
        if (s.to == tf::kNoId) toWhy = "Choose the account the money goes to.";
        else if (s.from == s.to) toWhy = "Choose two different accounts.";
        bool blank = amount_->GetValue().Strip(wxString::both).empty();
        if (amountWhy.empty() && (!blank || showAll) && s.amount.cents <= 0) amountWhy = "Enter an amount greater than zero.";
        if (!s.date.valid()) dateWhy = "Enter the date as mm/dd/yyyy.";
        wxString core = theme::u8(tf::checkTransfer(L, s));
        bool ok = core.empty() && amountWhy.empty();
        if (!ok && fromWhy.empty() && toWhy.empty() && amountWhy.empty() && dateWhy.empty() && !blank) amountWhy = core;  // e.g. too large

        auto show = [&](wxStaticText* err, wxWindow* field, const wxString& why, bool visible) {
            err->SetLabel(why);
            err->Show(visible && !why.empty());
            Body()->SetError(field, visible && !why.empty());
        };
        show(fromErr_, from_, fromWhy, showAll);
        show(toErr_, to_, toWhy, showAll || (s.to != tf::kNoId && s.from == s.to));
        show(amountErr_, amount_, amountWhy, true);
        show(dateErr_, date_, dateWhy, true);

        wxString sum = theme::u8(tf::describeTransfer(L, s));
        if (sum.empty()) sum = "Choose both accounts and enter an amount to see what this transfer does.";
        summary_->SetLabel(sum);
        summary_->Wrap(kCardW - 56 - 2 * (FormPanel::kFieldPad + 4));
        primary_->SetEnabledLook(ok);
        Body()->Layout();
        Body()->Refresh();
        if (IsShown()) GrowToFit();
        return ok;
    }

    void Submit() {
        if (!Revalidate(true)) {
            if (fromErr_->IsShown()) from_->SetFocus();
            else if (toErr_->IsShown()) to_->SetFocus();
            else if (amountErr_->IsShown()) { amount_->SetFocus(); amount_->SelectAll(); }
            else if (dateErr_->IsShown()) date_->SetFocus();
            if (IsShown()) Refit();
            wxBell();
            return;
        }
        auto& L = *ctx_.ledger;
        tf::TransferSpec s = Spec(nullptr);
        try {
            tf::Transaction t = tf::buildTransfer(L, s);
            // As the register entry row saves: a payee that is new is created inside the same
            // undoable step (a snapshot), so Ctrl+Z removes it together with the transfer.
            bool newPayee = !s.payee.empty();
            wxString lp = theme::u8(s.payee).Lower();
            for (auto& p : L.payees())
                if (theme::u8(p).Lower() == lp) { newPayee = false; break; }
            if (newPayee) ctx_.run(tf::makeSnapshot("Transfer", [t](tf::Ledger& l) mutable { l.addTransaction(t); }));
            else ctx_.run(tf::makeAddTransaction(t));
        } catch (const std::exception& e) {
            ctx_.ledger->reload();
            amountErr_->SetLabel(theme::u8(e.what()));
            amountErr_->Show();
            Body()->Layout();
            Refit();
            return;
        }
        // the new transaction has the highest id (ids are never reused while it exists)
        auto st = L.db().prepare("SELECT MAX(id) FROM transactions");
        if (st.step()) saved_ = st.i64(0);
        if (ctx_.setStatus)
            ctx_.setStatus(wxString::Format(L"Moved %s from %s to %s on %s.  Ctrl+Z undoes it.", theme::money(s.amount),
                                            theme::u8(L.account(s.from)->name), theme::u8(L.account(s.to)->name), theme::date(s.date)));
        Accept();
    }

    AppContext& ctx_;
    std::vector<tf::Id> accounts_;
    PickerBox *from_ = nullptr, *to_ = nullptr;
    wxStaticText *fromNote_ = nullptr, *toNote_ = nullptr, *fromErr_ = nullptr, *toErr_ = nullptr;
    wxTextCtrl *amount_ = nullptr, *date_ = nullptr, *payee_ = nullptr, *memo_ = nullptr;
    wxStaticText *amountErr_ = nullptr, *dateErr_ = nullptr, *summary_ = nullptr;
    FlatButton* owedBtn_ = nullptr;
    FlatButton* primary_ = nullptr;
    wxString autoPayee_;
    tf::Id saved_ = tf::kNoId;
};

tf::Id run(wxWindow* parent, AppContext& ctx, tf::Id current, tf::Id payee) {
    if (tf::transferAccounts(*ctx.ledger).size() < 2) {
        wxMessageBox("A transfer needs two open accounts (bank, cash, card or loan). Add another account first (File > New Account).",
                     "Transfer", wxOK | wxICON_INFORMATION, parent);
        return tf::kNoId;
    }
    TransferDialog d(parent, ctx, current, payee);
    return d.RunModal() == wxID_OK ? d.SavedId() : tf::kNoId;
}

}  // namespace

tf::Id Transfer(wxWindow* parent, AppContext& ctx, tf::Id current) { return run(parent, ctx, current, tf::kNoId); }

tf::Id Pay(wxWindow* parent, AppContext& ctx, tf::Id payee) {
    auto* a = ctx.ledger->account(payee);
    if (!a || !tf::isTransferAccount(*ctx.ledger, *a) || !tf::isPayable(*a)) return tf::kNoId;
    return run(parent, ctx, payee, payee);
}

wxString PayLabel(const tf::Account& a) { return a.kind == tf::AccountKind::CreditCard ? "Pay card" : "Make payment"; }

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    const tf::Account* chk = L.findAccount("Assets:Checking");
    const tf::Account* card = L.findAccount("Liabilities:Credit Card");
    if (!chk || !card) return nullptr;
    TransferDialog* d = nullptr;
    if (which == "transfer") {
        // from the Checking register: 500.00 to the credit card
        d = new TransferDialog(frame, ctx, chk->id, tf::kNoId);
        d->SetTo(card->id);
        d->AmountCtrl()->SetValue("500.00");
    } else if (which == "pay_card") {
        // the card header's Pay card: the balance owed, from Checking (its last payment)
        d = new TransferDialog(frame, ctx, card->id, card->id);
    } else {
        return nullptr;
    }
    d->ShowStatic();
    d->Body()->forcedFocus = d->AmountCtrl();
    d->AmountCtrl()->SetFocus();
    d->AmountCtrl()->SetInsertionPointEnd();
    return d;
}

}  // namespace xferui
