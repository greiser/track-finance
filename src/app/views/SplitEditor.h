// Inline split editor of the register (Auto-split and Transaction journal modes, and any split
// transaction in the basic ledger): one transaction with all of its lines, edited in place.
//
// Layout follows the register's columns at its row pitch: a header row (date, number, payee,
// transaction memo), one row per line (account, memo, credit under Payment, debit under Deposit,
// a remove button) with an empty line always at the end, and a footer with "Add line", the live
// balance (debits, credits, the difference and which side it needs), "Balance to [account]" while
// it is off, and Cancel / Save.
//
// * The first line of a new transaction is the register's own account.
// * Choosing an account on an empty line fills it with what is left to balance (credit or debit),
//   selected, so typing replaces it and Enter on the last line saves a balanced transaction.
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
    int RowsNeeded() const { return 1 + static_cast<int>(lines_.size()) + kFootRows; }
    int HeightNeeded() const { return RowsNeeded() * kRowH; }
    void FocusPayee();
    void FocusLine(int line, int field);  // field: 0 account, 1 memo, 2 credit, 3 debit
    bool HasFocusInside() const;
    void Relayout();  // the register's columns changed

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
        wxTextCtrl* credit = nullptr;
        wxTextCtrl* debit = nullptr;
        wxWindow* del = nullptr;
        bool own = false;           // the register's account
    };
    enum Field { FAcct = 0, FMemo, FCredit, FDebit };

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
    tf::Money LineAmount(const Line& l) const;  // debit - credit (0 when empty or invalid)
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
    wxString error_;
    wxWindow* focused_ = nullptr;
    bool filling_ = false;
    tf::Date lastDate_;
};
