// Chart of accounts overview.
//
// Header: title + key figures (net worth with this month's change, assets, liabilities owed,
// net income for the year with savings rate).
// Toolbar: live filter (name, path or description), scope (all / balance sheet / income &
// expense), expand all / collapse all, import.
// Table: the whole account tree, grouped by root, with a trend sparkline (month-end balance for
// balance-sheet accounts, monthly activity for income/expense), this month's change, share of
// the section total, reconciled balance and balance. Parents roll up their subtree.
//
// Keyboard: Up/Down/Home/End/PgUp/PgDn move, Left/Right collapse/expand (or go to parent/child),
// Enter opens the register, typing jumps to the next account starting with the typed text,
// Ctrl+F focuses the filter. Right-click offers Open register / Reconcile / expand / collapse.
#pragma once
#include "ViewBase.h"

class HeaderBar;
class AccountTreeCanvas;
class AccountsKpiStrip;
class AccountsSearchBox;
class SegmentedControl;

class AccountsView : public ViewBase {
public:
    AccountsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Accounts"; }

private:
    HeaderBar* header_;
    AccountsKpiStrip* kpis_;
    AccountsSearchBox* search_;
    SegmentedControl* scope_;
    AccountTreeCanvas* canvas_;
};
