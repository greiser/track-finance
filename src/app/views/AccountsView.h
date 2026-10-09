// Chart of accounts overview.
//
// Header: title + key figures laid out as the accounting identity (assets - liabilities owed =
// net worth, with this month's change) and net income for the fiscal year with savings rate.
// Toolbar: live filter (name, path or description), scope (all / balance sheet / income &
// expense), expand all / collapse all, import.
// Table: the whole account tree, grouped by root, with a trend sparkline (month-end balance for
// balance-sheet accounts, monthly activity for income/expense), this month's change, share of
// the section total, reconciled balance and balance. Parents roll up their subtree.
// Sections run in accounting order (Assets, Liabilities, Equity, Income, Expenses). Everything is
// as of "today": balance-sheet rows show balances, income/expense rows fiscal-year-to-date
// totals. Because income and expenses are never closed into equity, Equity carries computed
// rows (retained earnings of earlier years, net income this year; see core BalanceSheet.h) so
// its total equals Assets - Liabilities, which a badge on the Equity row confirms.
//
// Keyboard: Up/Down/Home/End/PgUp/PgDn move, Left/Right collapse/expand (or go to parent/child),
// Enter opens the register, typing jumps to the next account starting with the typed text,
// Ctrl+F focuses the filter, F2 edits, Delete deletes (or explains why not and offers Close).
// Right-click (or the menu key) offers Open register / Reconcile / New / Edit / Close or Reopen /
// Delete / expand / collapse. Closed accounts stay listed, dimmed with a CLOSED tag.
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
    void Navigate(const NavRequest& req) override;
    tf::Id SelectedAccount() const override;
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Accounts"; }
    bool BuildExportDoc(tf::TableDoc& out) const override;

private:
    HeaderBar* header_;
    AccountsKpiStrip* kpis_;
    AccountsSearchBox* search_;
    SegmentedControl* scope_;
    AccountTreeCanvas* canvas_;
};
