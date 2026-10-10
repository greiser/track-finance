// General journal (Tools > General Journal, Ctrl+J): every transaction of the book in date order
// with all of its splits as debits and credits.
//
// Header: the period, the number of transactions and lines, total debits and credits and whether
// they agree. Toolbar: period presets (this month, last month, this quarter, year to date, all
// dates) with editable from / to dates, the accounts filter (a transaction is shown when one of
// its splits is in a chosen account or below it; that split is marked) and a search box.
// Table: one block per transaction (date, number, description, its memo) followed by its lines
// (account path with a colour for its type, memo, debit, credit); debits first, credits indented
// under them. The footer totals every line shown: debits = credits.
// Keys: Up / Down move between transactions, Enter opens the transaction in its register, Ctrl+F
// searches, Ctrl+E exports the journal shown.
#pragma once
#include "Journal.h"
#include "ViewBase.h"

class JournalGrid;
class JournalHeader;
class SegmentedControl;
class FlatButton;
class wxTextCtrl;

class JournalView : public ViewBase {
public:
    JournalView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    // "default", "month=yyyymm" (that month), "select=<payee>" (the first transaction with it)
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "General journal"; }
    tf::Id SelectedTransaction() const override;
    bool BuildExportDoc(tf::TableDoc& out) const override;

    void OpenSelected();     // the selected transaction in its register
    void ChooseAccounts();   // the accounts filter card

private:
    void ApplyPreset(int preset);
    void Refilter();
    tf::Date Today() const;

    tf::JournalSpec spec_;
    tf::Journal journal_;
    int preset_ = 0;
    JournalHeader* header_ = nullptr;
    SegmentedControl* period_ = nullptr;
    wxTextCtrl* from_ = nullptr;
    wxTextCtrl* to_ = nullptr;
    FlatButton* accounts_ = nullptr;
    wxTextCtrl* search_ = nullptr;
    JournalGrid* grid_ = nullptr;
    bool filling_ = false;
};
