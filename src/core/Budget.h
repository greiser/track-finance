// Envelope budgeting math (Actual/YNAB style) on top of Ledger's budget table.
//
// The budget is cash based. "Budget cash" is the balance of the on-budget Asset/Liability accounts
// (Account::onBudget). Only transactions that touch budget cash matter; each one is split into:
//   * category activity: Expense splits, except in paychecks (below). activity(c,m) = -(sum), so
//     spending is negative and refunds positive.
//   * funds: everything else that moved budget cash, i.e. money that arrived without a job:
//       - income: -(Income splits)                       (gross pay, interest, bonus, ...)
//       - withheld: Expense splits inside a transaction that also has an Income split are payroll
//         deductions (taxes, benefit premiums). That money never reached the budget accounts, so
//         it is netted against income ("take-home pay") instead of showing as overspending.
//       - starting balances: -(Equity splits)            (opening balances count as funds)
//       - off-budget transfers: -(off-budget Asset/Liability splits)
//     funds(m) = income - withheld + starting + offBudget
//
// Per leaf expense category c and month m:
//   carryIn(c,m)   = available(c,m-1) if > 0, or if carryNegative(c); else 0
//   available(c,m) = carryIn + assigned + activity
// Overspending in a non-carry category (available < 0) is absorbed by "To Budget" next month.
//   toBudget(m)  = sum_{k<=m} funds(k) - sum_{k<=m} assigned(k) - sum_{k<m} overspent(k)
//
// Identity (checked by tests):  toBudget(m) + sum_c available(c,m) == budget cash at the end of m.
#pragma once
#include <map>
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
    bool hidden = false;  // hidden category that still carries history (listed only while it matters)
};

struct BudgetGroup {
    Id groupId = kNoId;
    std::string name;  // "Food" (group path relative to Expenses)
    Money assigned, activity, available;
    std::vector<BudgetLine> lines;
};

struct WithheldLine {
    Id categoryId = kNoId;
    Money amount;  // positive = deducted from pay this month
};

struct BudgetMonth {
    int monthKey = 0;
    // Funds added to the budget this month (see header comment) and their parts.
    Money income;            // = grossIncome - withheld + startingBalances + offBudget
    Money grossIncome;       // Income-account credits in transactions that reached budget cash
    Money withheld;          // payroll deductions netted out of grossIncome (positive)
    Money startingBalances;  // opening balances of budget accounts
    Money offBudget;         // net transfers in from off-budget accounts (negative = moved out)
    std::vector<WithheldLine> withheldBy;  // per category, largest first
    std::vector<WithheldLine> incomeBy;    // grossIncome per Income account (categoryId = account), largest first

    Money carriedIn;         // To Budget left over at the end of the previous month
    Money assigned;          // total this month
    Money activity;          // total this month (negative = spent)
    Money available;         // total available across categories
    Money overspentPrev;     // overspending from last month absorbed this month
    Money toBudget;          // money left to assign (negative = over-assigned)
    Money budgetCash;        // balance of on-budget accounts at the end of the month
    std::vector<BudgetGroup> groups;
    const BudgetLine* line(Id categoryId) const;
};

class BudgetEngine {
public:
    // budgetId: which named budget's amounts (kNoId = the active budget). Funds, spending and the
    // cash check are the book's; only the budgeted amounts (and so carry-over, available and To
    // Budget) differ between budgets.
    explicit BudgetEngine(const Ledger& ledger, Id budgetId = kNoId)
        : ledger_(ledger), budget_(budgetId == kNoId ? ledger.activeBudget() : budgetId) {}
    Id budgetId() const { return budget_; }
    // Computes month `monthKey`, accumulating from the earliest month with budget or activity.
    // Categories whose only postings ever are payroll withholding (and that were never budgeted)
    // are not envelopes and are left out of `groups`; they appear in `withheldBy` instead.
    BudgetMonth month(int monthKey) const;
    // Earliest month with transactions or budget data (yyyymm), 0 if none.
    int firstMonth() const;

private:
    const Ledger& ledger_;
    Id budget_;
};

// Envelope spending per (category, month) over [fromKey, toKey]: expense postings in transactions
// that move budget cash, payroll withholding left out (as BudgetEngine counts activity), positive
// = spent, refunds netted. Used to build a budget from actual spending.
std::map<std::pair<Id, int>, Money> envelopeSpending(const Ledger& ledger, int fromKey, int toKey);

}  // namespace tf
