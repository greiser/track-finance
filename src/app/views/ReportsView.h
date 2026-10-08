// Reports: spending by category, income vs expense, net worth. Charts are drawn with
// wxGraphicsContext (no chart library).
#pragma once
#include "ViewBase.h"

class HeaderBar;
class SegmentedControl;
class ChartCanvas;
class NetWorthReport;

class ReportsView : public ViewBase {
public:
    enum class Kind { Spending = 0, IncomeExpense = 1, NetWorth = 2 };
    ReportsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // "spending", "income_expense", "networth"
    wxString Title() const override { return "Reports"; }
    void SetKind(Kind k);

private:
    HeaderBar* header_;
    SegmentedControl* seg_;
    ChartCanvas* canvas_;
    NetWorthReport* netWorth_;
    Kind kind_ = Kind::Spending;
};
