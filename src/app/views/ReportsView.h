// Reports: spending by category, income vs expense, net worth. Charts are drawn with
// wxGraphicsContext (no chart library).
#pragma once
#include "ViewBase.h"

class HeaderBar;
class SegmentedControl;
class ChartCanvas;
class SpendingReport;
class NetWorthReport;

class ReportsView : public ViewBase {
public:
    enum class Kind { Spending = 0, IncomeExpense = 1, NetWorth = 2 };
    ReportsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // "spending", "income_expense", "networth"
    wxString Title() const override { return "Reports"; }
    // the dashboard's figures as the matching standard report (spending: expenses by category)
    bool BuildExportDoc(tf::TableDoc& out) const override;
    void SetKind(Kind k);

private:
    HeaderBar* header_;
    SegmentedControl* seg_;
    ChartCanvas* canvas_;
    SpendingReport* spending_ = nullptr;  // owns the Spending tab (views/SpendingReport.*)
    NetWorthReport* netWorth_;
    Kind kind_ = Kind::Spending;
};
