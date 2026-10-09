// Balance-sheet summary: the accounting equation as of a date.
//
//   Assets - Liabilities  =  Equity accounts + Retained earnings + Net income (fiscal YTD)
//
// Income and expense accounts are never closed into equity in this book, so the earnings that
// belong to equity are computed: everything before the start of the fiscal year containing
// `asOf` is retained earnings, everything from that start through `asOf` is current-year net
// income. Transactions dated after `asOf` are ignored. For a balanced book imbalance() is zero.
//
// Investment holdings count in assets at MARKET value (shares x latest price on asOf, see
// Invest.h). Their ledger balance is cost basis, so the difference is shown as a computed
// equity line, unrealized gains, and the identity still holds.
#pragma once
#include "Ledger.h"

namespace tf {

struct BalanceSheetSummary {
    Date asOf;
    Date fiscalYearStart;
    Money assets;            // display sign (what you own)
    Money liabilities;       // display sign (what you owe, positive when owed)
    Money equityAccounts;    // display sign, e.g. Opening Balances
    Money retainedEarnings;  // net income of all periods before fiscalYearStart
    Money incomeYtd;         // fiscalYearStart..asOf, positive = earned
    Money expenseYtd;        // fiscalYearStart..asOf, positive = spent
    Money unrealizedGains;   // market value - cost basis of all holdings on asOf

    Money netIncomeYtd() const { return incomeYtd - expenseYtd; }
    Money netWorth() const { return assets - liabilities; }
    Money totalEquity() const { return equityAccounts + retainedEarnings + netIncomeYtd() + unrealizedGains; }
    Money imbalance() const { return netWorth() - totalEquity(); }
};

// First day of the fiscal year containing d (fiscal years start on the 1st of fyStartMonth).
Date fiscalYearStart(Date d, int fyStartMonth = 1);

BalanceSheetSummary balanceSheet(const Ledger& ledger, Date asOf, int fyStartMonth = 1);

}  // namespace tf
