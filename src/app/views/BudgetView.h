// Envelope budget for one month.
//
// Layout (all custom-drawn in BudgetCanvas):
//   header   : title, month subtitle, month strip for the year (click a month), prev/next, "This month"
//   table    : groups (collapsible) and categories with Carried in / Budgeted (click to edit) /
//              Spent / Available, plus a per-category "used" bar; column totals in the sticky header
//   side rail: To Budget with its derivation (live preview while a budget is being typed),
//              overspent categories with one-click Cover, the month's income from gross pay to
//              take-home (payroll withholding netted out), a cash check proving
//              budget accounts == category balances + To Budget, and quick-budget fills
// Every mutation is a command (undoable).
#pragma once
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Budget.h"
#include "ViewBase.h"

class BudgetCanvas;

class BudgetView : public ViewBase {
public:
    BudgetView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // "default", "edit" (budgeted editor open), "yyyymm"
    wxString Title() const override { return "Budget"; }

    int Month() const { return month_; }
    int TodayMonth() const;
    int FirstMonth() const { return firstMonth_; }
    void SetMonth(int monthKey);
    const tf::BudgetMonth& Data() const { return data_; }
    // Previous month's budgeted amounts, and spending (positive = spent) averaged over the
    // previous three months, per category.
    const std::unordered_map<tf::Id, tf::Money>& PrevAssigned() const { return prevAssigned_; }
    const std::unordered_map<tf::Id, tf::Money>& AvgSpent3() const { return avgSpent3_; }
    tf::Money PrevAssignedTotal() const { return prevAssignedTotal_; }
    tf::Money AvgSpent3Total() const { return avgSpent3Total_; }
    // On-budget accounts and their balances at the end of the month (sum == Data().budgetCash).
    struct CashAccount {
        wxString name;
        tf::Money balance;
    };
    const std::vector<CashAccount>& CashAccounts() const { return cash_; }

    void CommitAssigned(tf::Id categoryId, tf::Money amount);
    void CoverOverspending(tf::Id categoryId);  // budgeted += -available
    void CoverAll();
    void FillFromLastMonth();
    void FillFromAverage();

private:
    void SetMany(const std::string& label, const std::vector<std::pair<tf::Id, tf::Money>>& values);

    int month_ = 0;
    int firstMonth_ = 0;
    tf::BudgetMonth data_;
    std::unordered_map<tf::Id, tf::Money> prevAssigned_, avgSpent3_;
    tf::Money prevAssignedTotal_, avgSpent3Total_;
    std::vector<CashAccount> cash_;
    BudgetCanvas* canvas_;
};
