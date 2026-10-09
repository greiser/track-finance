// Spending report: KPI strip, category donut (groups + subcategory ring), stacked monthly
// columns with budget markers and a sortable, expandable category table with trend, average and
// budget vs actual. Numbers come from tf::buildSpendingReport (core/Spending.h).
// Hosted by ReportsView for the "Spending" tab; owns its own period selector and actions.
#pragma once
#include <functional>
#include <vector>
#include <wx/panel.h>

#include "AppContext.h"

class SegmentedControl;
class FlatButton;
class PickerBox;
class SpendingCanvas;

class SpendingReport : public wxPanel {
public:
    enum class Period { ThisMonth = 0, ThreeMonths = 1, YearToDate = 2, TwelveMonths = 3 };

    SpendingReport(wxWindow* parent, AppContext& ctx);
    void Load();                    // rebuild from the ledger
    void SetPeriod(Period p);
    Period GetPeriod() const { return period_; }
    void SetAllExpenses(bool all);  // include payroll deductions (taxes, benefits withheld from pay)
    wxString PeriodLabel() const;   // e.g. "Jan 1 - Sep 30, 2026"
    std::function<void()> onChanged;  // period or data changed (host updates its subtitle)

private:
    void ExportCsv();
    void UpdateExpandLabel();

    AppContext& ctx_;
    SegmentedControl* periodSeg_ = nullptr;
    SegmentedControl* scopeSeg_ = nullptr;   // out-of-pocket spending vs all expenses (incl. payroll deductions)
    FlatButton* expandBtn_ = nullptr;
    FlatButton* exportBtn_ = nullptr;
    PickerBox* budgetPick_ = nullptr;        // which named budget to compare with (2+ budgets)
    std::vector<tf::Id> budgetIds_;
    tf::Id budgetId_ = tf::kNoId;            // kNoId: the active budget
    SpendingCanvas* canvas_ = nullptr;
    Period period_ = Period::YearToDate;
    bool allExpenses_ = false;
};
