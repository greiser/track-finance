// Envelope budgeting math (Actual/YNAB style) on top of Ledger's budget table.
//
// Per leaf expense category c and month m:
//   activity(c,m)  = -(sum of splits posted to c in m)    (spending is negative, refunds positive)
//   carryIn(c,m)   = available(c,m-1) if > 0, or if carryNegative(c); else 0
//   available(c,m) = carryIn + assigned + activity
// Overspending in a non-carry category (available < 0) is absorbed by "To Budget" next month.
// Month-level:
//   income(m)    = sum of Income-account activity in m (positive = earned)
//   toBudget(m)  = sum_{k<=m} income(k) - sum_{k<=m} assigned(k) - sum_{k<m} overspent(k)
#pragma once
#include <vector>

#include "Ledger.h"

namespace tf {

struct BudgetLine {
    Id categoryId = kNoId;
    Id groupId = kNoId;  // parent account (e.g. Expenses:Food)
    Money carryIn;
    Money assigned;
    Money activity;
    Money available;
};

struct BudgetGroup {
    Id groupId = kNoId;
    std::string name;  // "Food" (group path relative to Expenses)
    Money assigned, activity, available;
    std::vector<BudgetLine> lines;
};

struct BudgetMonth {
    int monthKey = 0;
    Money income;           // this month
    Money assigned;         // total this month
    Money activity;         // total this month (negative = spent)
    Money available;        // total available across categories
    Money overspentPrev;    // overspending from last month absorbed this month
    Money toBudget;         // money left to assign (negative = over-assigned)
    std::vector<BudgetGroup> groups;
    const BudgetLine* line(Id categoryId) const;
};

class BudgetEngine {
public:
    explicit BudgetEngine(const Ledger& ledger) : ledger_(ledger) {}
    // Computes month `monthKey`, accumulating from the earliest month with budget or activity.
    BudgetMonth month(int monthKey) const;
    // Earliest month with transactions or budget data (yyyymm), 0 if none.
    int firstMonth() const;

private:
    const Ledger& ledger_;
};

}  // namespace tf
