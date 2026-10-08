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

TEST_CASE("Paycheck withholding is netted from income, not overspending") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
    Id ob = l.ensureAccount("Equity:Opening Balances", AccountType::Equity);
    Id pay = l.ensureAccount("Income:Salary", AccountType::Income);
    Id fed = l.ensureAccount("Expenses:Taxes:Federal", AccountType::Expense);
    Id ins = l.ensureAccount("Expenses:Health:Insurance", AccountType::Expense);
    Id food = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);

    // opening balance 500 counts as funds
    spend(l, ob, chk, 20260101, 50000);
    // paycheck: gross 1000, federal 150, insurance 50 withheld, net 800 to checking
    Transaction p;
    p.date = Date(20260115);
    p.splits = {{0, 0, chk, Money(80000)}, {0, 0, pay, Money(-100000)}, {0, 0, fed, Money(15000)}, {0, 0, ins, Money(5000)}};
    l.addTransaction(p);
    l.setBudgetAssigned(food, 202601, Money(30000));
    spend(l, chk, food, 20260120, 20000);

    BudgetEngine b(l);
    auto jan = b.month(202601);
    CHECK(jan.grossIncome == Money(100000));
    CHECK(jan.withheld == Money(20000));
    CHECK(jan.startingBalances == Money(50000));
    CHECK(jan.income == Money(130000));  // 500 opening + 800 take-home
    REQUIRE(jan.withheldBy.size() == 2);
    CHECK(jan.withheldBy[0].categoryId == fed);
    CHECK(jan.withheldBy[0].amount == Money(15000));
    REQUIRE(jan.incomeBy.size() == 1);
    CHECK(jan.incomeBy[0].categoryId == pay);
    // withholding-only categories are not envelopes, so nothing is overspent
    CHECK(jan.line(fed) == nullptr);
    CHECK(jan.line(ins) == nullptr);
    CHECK(jan.line(food)->available == Money(10000));
    CHECK(jan.toBudget == Money(100000));  // 1300 - 300 budgeted
    CHECK(jan.budgetCash == Money(110000));
    CHECK(jan.toBudget + jan.available == jan.budgetCash);
    auto feb = b.month(202602);
    CHECK(feb.overspentPrev == Money(0));
    CHECK(feb.carriedIn == Money(100000));
}

TEST_CASE("Fixture budget: cash identity holds every month, take-home pay is funds") {
    auto path = (std::filesystem::temp_directory_path() / "tf_test_fixture_id.db").string();
    buildFixture(path, kData);
    Ledger l(path);
    BudgetEngine b(l);
    for (int m = 202601; m <= 202612; m = monthKeyAdd(m, 1)) {
        auto bm = b.month(m);
        INFO("month " << m);
        CHECK(bm.toBudget + bm.available == bm.budgetCash);
        CHECK(bm.toBudget == bm.carriedIn + bm.income - bm.assigned - bm.overspentPrev);
        Money gs;
        for (auto& g : bm.groups) {
            Money a, s, v;
            for (auto& ln : g.lines) {
                CHECK(ln.available == ln.carryIn + ln.assigned + ln.activity);
                a += ln.assigned; s += ln.activity; v += ln.available;
            }
            CHECK(a == g.assigned);
            CHECK(s == g.activity);
            CHECK(v == g.available);
        }
    }
    auto sep = b.month(202609);
    // budget cash = Checking + Savings + Credit Card at Sep 30
    Money accts = l.balance(l.findAccount("Assets:Checking")->id, Date(20260930)) + l.balance(l.findAccount("Assets:Savings")->id, Date(20260930)) +
                  l.balance(l.findAccount("Liabilities:Credit Card")->id, Date(20260930));
    CHECK(sep.budgetCash == accts);
    CHECK(sep.line(l.findAccount("Expenses:Taxes:Federal")->id) == nullptr);
    CHECK(sep.withheld.cents > 0);
    CHECK(sep.grossIncome - sep.withheld == sep.income - sep.startingBalances - sep.offBudget);
    for (auto& g : sep.groups)
        CHECK(g.name != "Taxes");
    Money inc;
    for (auto& i : sep.incomeBy) inc += i.amount;
    CHECK(inc == sep.grossIncome);
    Money wh;
    for (auto& w : sep.withheldBy) wh += w.amount;
    CHECK(wh == sep.withheld);
}
