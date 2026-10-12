// Investment account overview: what the account holds and what happened in it.
//
// Summary band: account total (cash + market value) as the hero number, then Cash, Holdings
// (market value and cost), Unrealized gain, Realized gain and income this year, and a value
// history sparkline.
// Holdings table: one row per security held (symbol and name, shares, latest price and its
// date, market value, cost basis, gain/loss in $ and %, % of account with a bar), then the
// Cash row and the Total row. Enter opens the security (name, type, price history, lots).
// Transactions table: every investment action, newest first, with action chips, shares, price,
// amount, realized gain and the running cash balance. Enter/F2 edits, Delete deletes (Ctrl+Z
// restores it), Insert starts a new one.
//
// Keys anywhere in the view: B buy, S sell, D dividend, P enter prices by hand, U update prices
// online (also F9 anywhere), H price history, N new transaction (any action); each starts from
// the selected holding. The note above the holdings says when prices were last updated online
// (and shows the progress while an update runs). All actions are also toolbar buttons and
// context-menu items, and every mutation is one undoable command.
#pragma once
#include <vector>

#include "Invest.h"
#include "ViewBase.h"

class HoldingsSummary;
class HoldingsTable;
class InvTxnTable;
class FlatButton;
class wxStaticText;

class HoldingsView : public ViewBase {
public:
    HoldingsView(wxWindow* parent, AppContext& ctx);
    ~HoldingsView() override;
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;
    wxString Title() const override;
    bool BuildExportDoc(tf::TableDoc& out) const override;
    tf::Id SelectedAccount() const override { return account_; }
    tf::Id SelectedTransaction() const override;
    tf::Id AccountId() const { return account_; }

    // Opens the transaction form for `a`, starting from the selected holding when it applies
    // (fromSelection false: with the symbol empty, as the toolbar's Buy does).
    void StartAction(tf::InvAction a, bool fromSelection = true);
    void UpdatePrices();         // typed by hand, one date
    void UpdatePricesOnline();   // F9 / U: every security with online quotes on
    void ShowPriceHistory();     // the selected holding's chart and prices (Enter, H)
    void ShowQuoteSettings();
    void EditSelectedSecurity();
    // The lots of the selected holding (L, the Lots button, Investments > Lots).
    void ShowLots();
    // The lots screen with this sale selected and its lots card open.
    void ChangeLotsOfSale(tf::Id saleTxnId);
    void EditTxn(tf::Id txnId);
    void DeleteTxn(tf::Id txnId);
    tf::Id SelectedSecurity() const;

private:
    void Layout_();
    void UpdateNote();
    // Fits the holdings toolbar to its width: the less used buttons (and then the note) fold into
    // More actions when there is no room for them.
    void FitToolbar();
    bool HandleKey(wxKeyEvent& e);
    // Where the keyboard goes back to once a form closes: a table and the row the change is about.
    struct Return {
        bool txns = false;       // the transactions table (else the holdings table)
        tf::Id txn = tf::kNoId;  // that transaction's row
        int txnRow = -1;         // ... or this row index when it is gone (deleted)
        tf::Id sec = tf::kNoId;  // the holding's row (holdings table)
        bool cash = false;       // the Cash row (holdings table)
    };
    // The table and row that have the keyboard now (before opening a form).
    Return Origin() const;
    // Selects the row and focuses its table, now and again once the closing form has handed the
    // frame back its activation (which would otherwise restore an unrelated focus).
    void Refocus(const Return& r);
    // After the transaction form: the saved transaction's holding (or the Cash row for a cash
    // action) when it is still held, else its row in the transactions table; back to `from` when
    // nothing was saved.
    void RefocusAfterTxn(const Return& from, tf::Id saved);

    tf::Id account_ = tf::kNoId;
    tf::Portfolio port_;
    HoldingsSummary* summary_ = nullptr;
    wxStaticText* holdTitle_ = nullptr;
    HoldingsTable* holdings_ = nullptr;
    InvTxnTable* txns_ = nullptr;
    FlatButton* buy_ = nullptr;
    FlatButton* sell_ = nullptr;
    FlatButton* online_ = nullptr;
    wxWindow* bar_ = nullptr;
    wxStaticText* holdNote_ = nullptr;
    struct Fold {
        FlatButton* button;
        wxString menuLabel;  // its More actions item while folded
    };
    std::vector<Fold> folds_;  // in the order they fold
};
