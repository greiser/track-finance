#include <catch2/catch_test_macros.hpp>

#include "BalanceSheet.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

TEST_CASE("Balance sheet of data/sample.qif balances on 2026-09-30") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    auto s = balanceSheet(l, Date(20260930));
    CHECK(s.fiscalYearStart == Date(20260101));
    CHECK(s.assets == Money(4132155));         // 14,671.28 + 26,650.27
    CHECK(s.liabilities == Money(107916));     // card owed
    CHECK(s.netWorth() == Money(4024239));
    CHECK(s.equityAccounts == Money(1610597)); // opening balances
    CHECK(s.retainedEarnings == Money(0));     // the book starts in 2026
    CHECK(s.incomeYtd == Money(9350155));
    CHECK(s.expenseYtd == Money(6936513));
    CHECK(s.netIncomeYtd() == Money(2413642));
    CHECK(s.totalEquity() == s.netWorth());
    CHECK(s.imbalance().isZero());

    // a month earlier: still balanced, net worth moved by exactly September's net income
    auto aug = balanceSheet(l, Date(20260831));
    CHECK(aug.imbalance().isZero());
    CHECK((s.netWorth() - aug.netWorth()) == (s.netIncomeYtd() - aug.netIncomeYtd()));
}

TEST_CASE("Balance sheet: prior-year earnings, future items and fiscal years") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
    Id card = l.ensureAccount("Liabilities:Card", AccountType::Liability, AccountKind::CreditCard);
    Id ob = l.ensureAccount("Equity:Opening Balances", AccountType::Equity);
    Id pay = l.ensureAccount("Income:Salary", AccountType::Income);
    Id food = l.ensureAccount("Expenses:Food", AccountType::Expense);
    auto add = [&](int ymd, Id a, int64_t amt, Id b) {
        Transaction t;
        t.date = Date(ymd);
        t.splits = {{0, 0, a, Money(amt)}, {0, 0, b, Money(-amt)}};
        l.addTransaction(t);
    };
    add(20250101, chk, 100000, ob);    // opening 1,000.00
    add(20251215, chk, 10000, pay);    // 2025 income 100.00
    add(20260201, food, 3000, card);   // 2026 expense 30.00 on the card
    add(20261201, chk, 5000, pay);     // future income, after asOf

    auto s = balanceSheet(l, Date(20260930));
    CHECK(s.assets == Money(110000));
    CHECK(s.liabilities == Money(3000));
    CHECK(s.equityAccounts == Money(100000));
    CHECK(s.retainedEarnings == Money(10000));
    CHECK(s.incomeYtd == Money(0));
    CHECK(s.expenseYtd == Money(3000));
    CHECK(s.netIncomeYtd() == Money(-3000));
    CHECK(s.imbalance().isZero());

    // fiscal year starting in July: Dec 2025 income is current-year, Feb 2026 too
    auto fy = balanceSheet(l, Date(20260630), 7);
    CHECK(fy.fiscalYearStart == Date(20250701));
    CHECK(fy.retainedEarnings == Money(0));
    CHECK(fy.netIncomeYtd() == Money(7000));
    CHECK(fy.imbalance().isZero());
    CHECK(fiscalYearStart(Date(20260930), 10) == Date(20251001));
}
