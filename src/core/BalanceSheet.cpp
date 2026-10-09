#include "BalanceSheet.h"

#include "Invest.h"

namespace tf {

Date fiscalYearStart(Date d, int fyStartMonth) {
    if (fyStartMonth < 1 || fyStartMonth > 12) fyStartMonth = 1;
    int y = d.month() >= fyStartMonth ? d.year() : d.year() - 1;
    return Date::fromYMD(y, fyStartMonth, 1);
}

BalanceSheetSummary balanceSheet(const Ledger& ledger, Date asOf, int fyStartMonth) {
    BalanceSheetSummary s;
    s.asOf = asOf;
    s.fiscalYearStart = fiscalYearStart(asOf, fyStartMonth);
    Money incomeAll, expenseAll;  // raw, through asOf
    for (auto& [id, raw] : ledger.allBalances(asOf)) {
        const Account* a = ledger.account(id);
        if (!a) continue;
        switch (a->type) {
            case AccountType::Asset: s.assets += raw; break;
            case AccountType::Liability: s.liabilities -= raw; break;
            case AccountType::Equity: s.equityAccounts -= raw; break;
            case AccountType::Income: incomeAll -= raw; break;
            case AccountType::Expense: expenseAll += raw; break;
        }
    }
    for (auto& [id, raw] : ledger.activity(s.fiscalYearStart, asOf)) {
        const Account* a = ledger.account(id);
        if (!a) continue;
        if (a->type == AccountType::Income) s.incomeYtd -= raw;
        else if (a->type == AccountType::Expense) s.expenseYtd += raw;
    }
    s.retainedEarnings = (incomeAll - expenseAll) - s.netIncomeYtd();
    s.unrealizedGains = unrealizedGain(ledger, asOf);
    s.assets += s.unrealizedGains;
    return s;
}

}  // namespace tf
