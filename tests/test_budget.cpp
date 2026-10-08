#include <catch2/catch_test_macros.hpp>

#include "Budget.h"
#include "Fixture.h"

#include <filesystem>

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {
void spend(Ledger& l, Id from, Id cat, int ymd, int64_t cents) {
    Transaction t;
    t.date = Date(ymd);
    t.splits = {{0, 0, from, Money(-cents)}, {0, 0, cat, Money(cents)}};
    l.addTransaction(t);
}
}  // namespace

TEST_CASE("Envelope math: rollover, overspending, to-budget") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
    Id pay = l.ensureAccount("Income:Salary", AccountType::Income);
    Id food = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);
    Id fun = l.ensureAccount("Expenses:Fun", AccountType::Expense);
    Id car = l.ensureAccount("Expenses:Auto:Repairs", AccountType::Expense);
    l.setCarryNegative(car, true);

    // Jan: earn 1000, assign 300 food, 100 fun; spend 250 food, 150 fun (overspent 50)
    spend(l, pay, chk, 20260101, 100000);  // income: debit checking, credit salary
    l.setBudgetAssigned(food, 202601, Money(30000));
    l.setBudgetAssigned(fun, 202601, Money(10000));
    spend(l, chk, food, 20260110, 25000);
    spend(l, chk, fun, 20260112, 15000);
    spend(l, chk, car, 20260115, 2000);  // unbudgeted, carries negative

    BudgetEngine b(l);
    auto jan = b.month(202601);
    CHECK(jan.income == Money(100000));
    CHECK(jan.assigned == Money(40000));
    CHECK(jan.line(food)->available == Money(5000));
    CHECK(jan.line(fun)->available == Money(-5000));
    CHECK(jan.line(fun)->activity == Money(-15000));
    CHECK(jan.toBudget == Money(60000));

    // Feb: nothing assigned; food carries +50, fun resets to 0 and the 50 overspend hits to-budget,
    // car carries -20.
    auto feb = b.month(202602);
    CHECK(feb.line(food)->carryIn == Money(5000));
    CHECK(feb.line(food)->available == Money(5000));
    CHECK(feb.line(fun)->carryIn == Money(0));
    CHECK(feb.line(fun)->available == Money(0));
    CHECK(feb.line(car)->available == Money(-2000));
    CHECK(feb.overspentPrev == Money(5000));
    CHECK(feb.toBudget == Money(55000));

    // refunds are positive activity
    Transaction refund;
    refund.date = Date(20260205);
    refund.splits = {{0, 0, chk, Money(1000)}, {0, 0, food, Money(-1000)}};
    l.addTransaction(refund);
    CHECK(b.month(202602).line(food)->activity == Money(1000));
    CHECK(b.month(202602).line(food)->available == Money(6000));
}

TEST_CASE("Fixture budget: CSV assigned values and September activity") {
    auto path = (std::filesystem::temp_directory_path() / "tf_test_fixture.db").string();
    auto info = buildFixture(path, kData);
    CHECK(info.transactions == 491);
    CHECK(info.budgetCells == 29 * 12);
    Ledger l(path);
    BudgetEngine b(l);
    auto sep = b.month(202609);
    Id groceries = l.findAccount("Expenses:Food:Groceries")->id;
    Id rent = l.findAccount("Expenses:Housing:Rent")->id;
    REQUIRE(sep.line(groceries));
    CHECK(sep.line(groceries)->assigned == Money(80000));
    CHECK(sep.line(rent)->assigned == Money(215000));
    CHECK(sep.line(rent)->activity == Money(-215000));
    CHECK(sep.line(rent)->available == Money(0));
    // group totals equal sum of lines
    for (auto& g : sep.groups) {
        Money s;
        for (auto& ln : g.lines) s += ln.available;
        CHECK(s == g.available);
    }
    CHECK(sep.income.cents > 0);
}
