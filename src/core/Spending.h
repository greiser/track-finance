// Spending-by-category report model (UI-independent, tested).
//
// Scope. A paycheck recorded gross (Income:Salary credited, Checking debited with the net, and
// Expenses:Taxes:* / Expenses:Health:Insurance debited with the withholdings) puts payroll
// deductions into expense accounts. They are real expenses (they belong on the income statement,
// and a plain expense chart counts them), but they are not money the household spent from its
// accounts and they are never budgeted. The report therefore classifies every expense split:
//   * payroll deduction: the split sits in a transaction that also credits an Income account;
//   * spending: everything else (paid from a bank, card or cash account), net of refunds.
// SpendScope::OutOfPocket (the default) reports spending only and shows payroll deductions as a
// separate tie-out line, so  spending + payroll deductions = total expenses  for the period.
// SpendScope::AllExpenses includes the deductions in every figure (the plain accounting view).
//
// Budget vs actual compares each budgeted leaf category's spending with what was assigned to it in
// the report months. Parent rows sum their budgeted leaves; spending in leaves without a budget is
// reported separately as unbudgeted, never silently folded into "% used".
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

enum class SpendScope { OutOfPocket = 0, AllExpenses = 1 };

struct SpendingQuery {
    int fromKey = 0;       // first report month (yyyymm)
    int toKey = 0;         // last report month (yyyymm), inclusive
    int chartFromKey = 0;  // first month of the trend window (<= fromKey); 0 = fromKey
    Date asOf;             // last day counted; invalid = end of toKey
    SpendScope scope = SpendScope::OutOfPocket;
    Id budgetId = kNoId;   // which named budget to compare with (kNoId = the active budget)
};

struct SpendingLine {
    Id accountId = kNoId;   // the group or subcategory account
    bool ownPostings = false;  // "<group> (other)": postings made directly to a group that has children
    std::string name;
    int depth = 0;           // 0 = group (child of Expenses), 1 = subcategory
    int parent = -1;         // index into lines, -1 for groups
    std::vector<int> kids;   // subcategory lines, in account order
    std::vector<Money> months;  // in-scope spending per chart month
    Money total;             // in-scope spending over the report range (refunds netted)
    Money last;              // in-scope spending in the last report month
    Money avg;               // total / range months; rounded so siblings sum exactly to the parent / grand avg
    Money budget;            // assigned over the range, budgeted leaves only
    Money budgetedSpent;     // in-scope spending of those budgeted leaves
    Money unbudgetedSpent;   // in-scope spending of leaves with no budget in the range
    Money payroll;           // payroll deductions over the range (inside total only for AllExpenses)
    int overBudgetLeaves = 0;  // budgeted leaves (this line or below) whose spending exceeds the budget
    int budgetedLeaves = 0;
    bool hasBudget() const { return budget.cents > 0; }
};

struct PayrollItem {
    std::string name;  // "Taxes" when the whole group is withheld, else "Health: Insurance"
    Money amount;
};

struct SpendingReportData {
    SpendingQuery query;
    int rangeMonths = 1, chartMonths = 1;
    Date fromDate, toDate;
    std::vector<SpendingLine> lines;
    std::vector<int> groups;           // depth-0 lines with spending or a budget, by total desc then name
    std::vector<Money> monthTotals;    // in-scope spending per chart month
    std::vector<Money> monthBudgets;   // assigned per chart month (all expense categories)
    Money total, last, avg;            // in-scope spending over the range
    Money refunds;                     // credits to expense accounts netted inside total (positive number)
    Money payroll;                     // payroll deductions over the range
    Money allExpenses;                 // every expense posting over the range = spending + payroll
    std::vector<PayrollItem> payrollItems;  // what the deductions are, largest first
    Money budget, budgetedSpent, unbudgetedSpent;
    int budgetedCategories = 0, overBudget = 0;
    int transactions = 0;              // transactions with at least one in-scope expense split in range
    int categoriesWithSpending = 0;    // leaf categories with in-scope spending in range

    bool inRange(int monthIndex) const { return monthIndex >= chartMonths - rangeMonths; }
};

// Monthly count between two month keys, inclusive (202601..202609 -> 9).
int monthSpan(int fromKey, int toKey);

// Splits target cents across items in proportion to their exact share (value / divisor), so the
// rounded parts sum exactly to target (largest-remainder method).
std::vector<Money> allocateRounded(const std::vector<Money>& values, int divisor, Money target);

SpendingReportData buildSpendingReport(const Ledger& ledger, const SpendingQuery& q);

}  // namespace tf
