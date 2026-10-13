// Register inline entry row: the always-ready new-transaction editor at the top of the register.
//
// * Payee QuickFill: typing opens a suggestion panel (prefix, word-start, substring and fuzzy
//   matches, ranked by use in this account). The highlighted payee's last category and amount
//   are previewed as ghost text in the row; Tab/Enter fills them. The side panel shows the
//   payee's recent history, and clicking a past amount uses it.
// * Category completion lists categories with this month's available budget (or the transfer
//   account's balance) right in the list.
// * The assist strip under the row shows the effect of this entry before it is saved: the
//   category's available budget after the payment and the register balance after it.
// * Keyboard: Date is a DateField: +/- (day), PgUp/PgDn (month), t (today), Alt+Down / F4 (or
//   its button) for the month calendar. Num takes + (next check number). Enter saves, Esc
//   closes the open list or calendar, else clears the row.
#pragma once
#include <map>
#include <optional>
#include <vector>

#include <wx/panel.h>

#include "AppContext.h"
#include "Attachments.h"
#include "Budget.h"
#include "Theme.h"

class RegisterView;
class wxTextCtrl;
class FlatButton;
class DateField;
class EntrySuggestPopup;
class EntryClipButton;

class RegisterEntryRow : public wxPanel {
public:
    RegisterEntryRow(wxWindow* parent, RegisterView* view, AppContext& ctx);

    void Reset();                         // after a ledger reload: rebuild payee stats, clear the row
    void Clear();                         // empty row, today's date
    void Load(const tf::Transaction& t);  // edit an existing two-split transaction
    void Demo();                          // screenshot state: "ATM" typed, QuickFill list open
    void DemoCalendar();                  // screenshot state: the date's calendar open
    void FocusPayee();
    tf::Id EditingTxn() const { return editing_; }
    // The row's paperclip (Ctrl+Shift+A while typing a new transaction): the transaction being
    // edited opens its attachments; a new one collects files that are attached when it is saved.
    void AttachClicked();
    // Ctrl+Shift+V while typing a new transaction: the clipboard is attached when it is saved.
    void PasteForNew();
    int PendingCount() const { return static_cast<int>(pending_.size()); }
    void AddPending(const wxArrayString& paths);

    struct PayeeStats {
        wxString name;
        int count = 0;  // uses in this account
        tf::Date lastDate;
        tf::Id lastCounter = tf::kNoId;
        tf::Money lastAmount;  // signed, this account's side
        wxString lastMemo;
        tf::Money total;
        tf::Money absTotal;  // sum of |amount| over every use in this account
        struct Hist {
            tf::Date date;
            tf::Money amount;
            tf::Id counter = tf::kNoId;
            wxString memo;
            int splits = 2;
        };
        std::vector<Hist> recent;  // newest first, at most 6
    };

private:
    enum class Mode { None, Payee, Category };
    enum Field { FDate, FNum, FPayee, FCat, FMemo, FOut, FIn, FCount };

    wxTextCtrl* MakeField(const wxString& hint, long style = 0);
    void Place();
    void OnPaint(wxPaintEvent&);
    wxRect FieldRect(int f) const;

    void BuildStats();
    void ShowPayeeSuggestions(bool force = false);
    void ShowCategorySuggestions();
    void HidePopup();
    void RepositionPopup();
    void OnSuggestSel(int i);
    void AcceptSuggestion(int i);
    void UpdateGhosts();
    void UpdateAssist();
    void OnFieldKey(int field, wxKeyEvent& e);
    wxString RepeatMemo(const PayeeStats& p) const;

    std::optional<tf::Money> TypedAmount() const;  // signed (this account), nullopt if empty/invalid
    tf::Money PreviewAmount() const;               // typed, else ghost
    tf::Id PreviewCategory() const;                // typed, else ghost
    const tf::BudgetMonth* BudgetFor(int monthKey);
    tf::Date EntryDate() const;
    wxString NextCheckNumber() const;
    void Commit();
    void Fail(const wxString& msg);
    // Popup rows that create the typed category (ids in shownCats_).
    // kUnhide*: the typed path is an existing hidden category; it is shown again, not duplicated.
    static constexpr tf::Id kCreateExpense = -11, kCreateIncome = -12, kCreateChoose = -13, kUnhideExpense = -14, kUnhideIncome = -15;
    void CreateCategoryHere(tf::Id code);
    // After a category is chosen or created: the amount field it implies (Deposit for income,
    // Payment / Charge otherwise) while no amount is entered, else Memo.
    void FocusAfterCategory(tf::Id cat);

    RegisterView* view_;
    AppContext& ctx_;
    wxTextCtrl* f_[FCount] = {};
    DateField* date_ = nullptr;
    FlatButton* save_;
    FlatButton* cancel_;
    EntryClipButton* clip_ = nullptr;
    std::vector<tf::AttachmentRecord> pending_;  // attached once the new transaction is saved
    EntrySuggestPopup* popup_ = nullptr;
    Mode mode_ = Mode::None;
    int focus_ = -1;
    tf::Id editing_ = tf::kNoId;
    tf::Transaction editTxn_;

    std::vector<PayeeStats> payees_;
    std::map<tf::Id, int> categoryUse_;
    std::vector<int> shownPayees_;      // popup row -> payees_ index (-1 = create row)
    std::vector<tf::Id> shownCats_;     // popup row -> category id
    int ghostPayee_ = -1;               // payees_ index whose QuickFill is previewed
    tf::Money balance_;                 // register balance now
    std::optional<tf::BudgetMonth> budget_;
    int budgetKey_ = 0;
    bool suppress_ = false;             // ignore text events while filling programmatically
    wxString catHint_ = "Category";     // the Category placeholder that fits (Place)

    // assist strip, drawn in OnPaint
    struct Run {
        wxString text;
        theme::Font font;
        wxColour colour;
        bool chip = false;
        wxColour chipBg;
    };
    std::vector<Run> assist_;
    wxString balanceAfter_;
};
