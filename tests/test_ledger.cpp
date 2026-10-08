#include <catch2/catch_test_macros.hpp>

#include "Ledger.h"

using namespace tf;

TEST_CASE("New ledger has the five roots and enforces balance") {
    Ledger l(":memory:");
    CHECK(l.findAccount("Assets"));
    CHECK(l.findAccount("liabilities"));
    CHECK(l.findAccount("Equity"));
    Id chk = l.ensureAccount("Assets:Bank:Checking", AccountType::Asset, AccountKind::Bank);
    Id food = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);
    CHECK(l.account(chk)->fullName == "Assets:Bank:Checking");
    CHECK(l.account(l.account(chk)->parentId)->name == "Bank");

    Transaction bad;
    bad.date = Date(20260101);
    bad.splits = {{0, 0, chk, Money(-100)}, {0, 0, food, Money(99)}};
    CHECK_THROWS(l.addTransaction(bad));

    Transaction t;
    t.date = Date(20260105);
    t.payee = "Safeway";
    t.splits = {{0, 0, chk, Money(-4250)}, {0, 0, food, Money(4250)}};
    l.addTransaction(t);
    CHECK(t.id != 0);
    CHECK(t.splits[0].id != 0);
    CHECK(l.balance(chk).cents == -4250);
    CHECK(l.balance(l.findAccount("Expenses")->id).cents == 4250);  // subtree roll-up
    CHECK(l.balance(chk, Date(20260104)).cents == 0);

    auto rows = l.registerRows(chk);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].counterName == "Expenses:Food:Groceries");
    CHECK(rows[0].payee == "Safeway");
    CHECK(l.lastCounterAccountForPayee("safeway", chk) == food);
}
