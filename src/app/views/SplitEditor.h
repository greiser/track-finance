// Inline split editor of the register (Auto-split and Transaction journal modes, and any split
// transaction in the basic ledger): one transaction with all of its lines, edited in place.
//
// Layout follows the register's columns at its row pitch: a header row (date, number, payee,
// transaction memo), one row per line (account, memo, an amount under Payment or Deposit, a remove
// button) with an empty line always at the end, and a footer with "Add line", the live balance,
// "Balance to [account]" while it is off, and Cancel / Save.
//
// The amount columns read two ways:
// * Basic and Auto-split (the account's view): the lines are the categories (and other accounts)
//   only, each read as this register does. A payment of 100 for Groceries 60 and Household 40 is
//   two lines, both under Payment; this account's own line is not shown and always takes their
//   total, so the transaction balances by itself (the header shows this account's amount).
// * Transaction journal: Payment is the line's credit and Deposit its debit; debits = credits.
// Either way the transaction saved is the same; switching modes moves the typed amounts across.
//
// * The first line of a new transaction is the register's own account.
// * Choosing an account on an empty line fills it with what is left to balance, selected, so
//   typing replaces it and Enter on the last line saves a balanced transaction.
// * Accounts are typed (completion over the categories and accounts; "Income:Salary", "Salary" and
//   "Transfer : Savings" all work); a name that does not exist yet becomes a new category when
//   saving (Income for a credit, Expenses for a debit), in the same undoable step.
// * Saving refuses an unbalanced transaction (the footer says by how much and offers Balance to);
//   nothing is written until it balances. Enter saves, Esc cancels, Ctrl+Delete removes the
//   current line, Ctrl+Insert adds one.
#pragma once
#include <functional>
#include <map>
#include <vector>

#include <wx/panel.h>

#include "AppContext.h"
#include "Theme.h"

class RegisterView;
class wxTextCtrl;
class FlatButton;
class PickerBox;
class DateField;

class SplitEditor : public wxPanel {
public:
    static constexpr int kRowH = 28;   // the register grid's row pitch
    static constexpr int kFootRows = 2;

    SplitEditor(wxWindow* parent, RegisterView* view, AppContext& ctx, bool inGrid);

    // A new transaction: today's date (or the last one saved), the register's account on line 1.
    void StartNew();
    // Edits an existing transaction. False (with a status message) for investment actions.
    bool Load(tf::Id txnId);
    tf::Id EditingTxn() const { return editing_; }
    bool IsNew() const { return editing_ == tf::kNoId; }
    // Header + lines + footer, in grid rows.
    int RowsNeeded() const { return 1 + ShownLines() + kFootRows; }
    int HeightNeeded() const { return RowsNeeded() * kRowH; }
    void FocusPayee();
    void FocusLine(int line, int field);  // field: 0 account, 1 memo, 2 Payment, 3 Deposit
    bool HasFocusInside() const;
    void Relayout();  // the register's columns changed
    void SyncMode();  // the register's mode changed: the typed amounts move to the new reading

    std::function<void()> onSizeChanged;     // a line was added or removed
    std::function<void(tf::Id)> onSaved;     // the transaction id
    std::function<void()> onCancel;

    // Screenshot: line `line`'s field focused with the caret at the end.
    void DemoFocus(int line, int field);

private:
    struct Line {
        tf::Split split;            // id / state / fitid of an existing split (kept on save)
        wxTextCtrl* acct = nullptr;
        wxTextCtrl* memo = nullptr;
        wxTextCtrl* out = nullptr;    // under Payment
        wxTextCtrl* in = nullptr;     // under Deposit
        wxWindow* del = nullptr;
        bool own = false;           // the register's account
    };
    enum Field { FAcct = 0, FMemo, FOut, FIn };

    // A borderless field named `name` for screen readers (and UI tests): a zero-size label is
    // created right before it, which is what Windows names an edit box by.
    wxTextCtrl* MakeField(const wxString& name, const wxString& hint, long style = 0);
    void Rename(wxTextCtrl* t, const wxString& name);
    void DestroyField(wxWindow* w);
    std::map<wxTextCtrl*, wxWindow*> labels_;
    void AddLine(const tf::Split* s, bool own);
    void RemoveLine(int i);
    void ClearLines();
    void EnsureBlankLine();
    void Place();
    void OnPaint(wxPaintEvent&);
    void Recalc();
    void FillRemainder(int line);
    void BalanceTo();
    void Commit();
    void Fail(const wxString& msg, wxWindow* focus = nullptr);
    void BindLine(int i);
    int LineOf(wxWindow* w, int* field = nullptr) const;
    // Resolves a typed account: its id, or kNoId (and *newName set) for a name to create.
    tf::Id Resolve(const wxString& text, wxString* newName = nullptr) const;
    wxString LabelOf(tf::Id id) const;
    std::optional<tf::Money> Amount(wxTextCtrl* t, bool* bad = nullptr) const;
    tf::Money LineAmount(const Line& l) const;  // the split's amount, debit positive (0 when empty or invalid)
    void SetLineAmount(Line& l, tf::Money amount);  // shows a split amount in the line's columns
    bool IsSelf(const Line& l) const;            // the line is this register's account
    void FollowSelf();                           // account's view: the hidden own line takes the total of the others
    int Anchor() const;                          // the register's own line (the first), or -1
    bool Hidden(size_t i) const;                 // account's view: the own line is not shown
    int RowOf(size_t i) const;                   // the line's row under the header (1-based), 0 when hidden
    int ShownLines() const;
    int Num(size_t i) const;                     // the line's number as shown
    void NameLine(size_t k);                     // accessible names, by line number and mode
    wxString OffMessage() const;                 // account's view: why it does not balance
    wxRect FieldRect(int row, int col) const;   // col: a RegisterColumns column (or -1 for the account span)

    RegisterView* view_;
    AppContext& ctx_;
    bool inGrid_;
    tf::Id editing_ = tf::kNoId;
    tf::Transaction before_;
    wxTextCtrl* date_ = nullptr;
    DateField* dateField_ = nullptr;
    wxTextCtrl* num_ = nullptr;
    wxTextCtrl* payee_ = nullptr;
    wxTextCtrl* memo_ = nullptr;
    std::vector<Line> lines_;
    FlatButton* addLine_ = nullptr;
    PickerBox* balanceTo_ = nullptr;
    FlatButton* balanceBtn_ = nullptr;
    FlatButton* cancel_ = nullptr;
    FlatButton* save_ = nullptr;
    std::vector<tf::Id> balanceIds_;
    wxArrayString choices_;
    tf::Money debits_, credits_;
    bool journal_ = false;  // the amounts read as credit / debit (Transaction journal)
    wxString error_;
    wxWindow* focused_ = nullptr;
    bool filling_ = false;
    tf::Date lastDate_;
};
