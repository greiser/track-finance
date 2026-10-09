// Multiple named budgets (UI-independent, tested).
//
// A book holds any number of named budgets ("2026 Budget", "Lean 2026", "2027 draft"). Each one
// is a complete, separate set of budgeted amounts per (category, month), stored in `budget` under
// its own budget_id. Transactions, categories, balances and the funds that reach the budget are
// shared: they are the book's. So each budget's envelopes, carry-over, Available and To Budget are
// computed from its own amounts only (BudgetEngine(ledger, budgetId)), and changing one budget
// never moves a figure in another.
//
//   active  : the budget the Budget view shows and edits (Ledger::activeBudget()), remembered in
//             the book, so reopening the book opens it again.
//   default : the book's main budget (marked in lists). It becomes active when the active budget
//             is deleted, and it is what reports start with when nothing else was chosen.
//
// Period: a budget covers `months` months from `startMonth` (12 by default: a calendar or fiscal
// year). New budgets are filled only inside their period; envelope math still runs over every
// month that has amounts.
//
// New budget sources:
//   Blank                 every amount 0.00
//   Copy                  another budget's amounts, moved to the new period (same period: an exact
//                         copy of every amount), optionally scaled by a percentage (scaled amounts
//                         are rounded to whole units)
//   AverageMonths         per category, the average monthly envelope spending of the N full months
//                         before `asOfMonth`, rounded to whole units, in every month of the period
//   SameMonthsLastYear    per category and month, the envelope spending of the same month one year
//                         earlier, rounded to whole units
// Spending is envelope spending (Budget.h envelopeSpending): payroll withholding is left out and
// refunds are netted; a category whose net spending is negative gets nothing.
// Only the chosen categories receive amounts (empty list: every category).
#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Ledger.h"

namespace tf {

struct BudgetInfo {
    Id id = kNoId;
    std::string name;
    int startMonth = 0;  // yyyymm
    int months = 12;
    std::string notes;
    int created = 0;     // yyyymmdd
    int sortOrder = 0;
    int endMonth() const { return monthKeyAdd(startMonth, months - 1); }
    bool covers(int monthKey) const { return monthKey >= startMonth && monthKey <= endMonth(); }
};

std::vector<BudgetInfo> listBudgets(const Ledger& l);  // in display order
std::optional<BudgetInfo> getBudget(const Ledger& l, Id id);
std::optional<BudgetInfo> findBudget(const Ledger& l, const std::string& name);  // case-insensitive
Id defaultBudget(const Ledger& l);
void setDefaultBudget(Ledger& l, Id id);

// "" when `name` can be used (for budget `except`, when renaming), else why not.
std::string budgetNameProblem(const Ledger& l, const std::string& name, Id except = kNoId);
// `base` if free, else "base 2", "base 3", ...
std::string suggestBudgetName(const Ledger& l, const std::string& base);

// The mutations below throw std::runtime_error with a plain-language message. The app runs them
// inside makeSnapshot (undoable).
void renameBudget(Ledger& l, Id id, const std::string& name);
void updateBudgetInfo(Ledger& l, const BudgetInfo& b);  // name, period, notes
// Exact copy of every amount, same period. Returns the new budget (not made active).
Id duplicateBudget(Ledger& l, Id source, const std::string& name, int created = 0);
// Deletes a budget and its amounts. The last budget cannot be deleted. When the active (or
// default) budget goes, the default (or the first remaining one) takes over.
void deleteBudget(Ledger& l, Id id);

enum class BudgetSource { Blank = 0, Copy = 1, AverageMonths = 2, SameMonthsLastYear = 3 };

struct NewBudgetSpec {
    std::string name;
    int startMonth = 0;  // yyyymm
    int months = 12;
    BudgetSource source = BudgetSource::Blank;
    Id copyFrom = kNoId;      // Copy
    int scalePercent = 100;   // Copy and actuals: 90 = 90% of the source amounts
    int avgMonths = 3;        // AverageMonths: N full months before asOfMonth
    int asOfMonth = 0;        // AverageMonths: the current month (yyyymm); the average ends the month before
    std::vector<Id> categories;  // only these categories get amounts; empty = every category
    std::string notes;
    int created = 0;          // yyyymmdd (0 = today)
};

// The months an average covers: [first, last] (yyyymm).
std::pair<int, int> averageWindow(const NewBudgetSpec& s);
// Every amount the new budget would get, before the category filter: (category, month) -> amount.
std::map<std::pair<Id, int>, Money> planBudget(const Ledger& l, const NewBudgetSpec& s);
// "" when the spec can be created, else why not.
std::string newBudgetProblem(const Ledger& l, const NewBudgetSpec& s);
// Creates the budget and its amounts (not made active). Returns its id.
Id createBudget(Ledger& l, const NewBudgetSpec& s);

struct BudgetSummary {
    int categories = 0;   // categories with an amount in the period
    Money total;          // budgeted over the period
    Money perMonth;       // total / months, to the cent
};
BudgetSummary summarizeBudget(const Ledger& l, Id id);

// "Jan – Dec 2026", "Jul 2026 – Jun 2027"
std::string periodLabel(int startMonth, int months);

}  // namespace tf
