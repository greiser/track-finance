#include <catch2/catch_test_macros.hpp>

#include "Fixture.h"
#include "Spending.h"

#include <algorithm>
#include <filesystem>

using namespace tf;

static const std::string kSpendData = TF_DATA_DIR;

namespace {
void post(Ledger& l, int ymd, std::vector<std::pair<Id, int64_t>> parts) {
    Transaction t;
    t.date = Date(ymd);
    for (auto& [id, c] : parts) t.splits.push_back({0, 0, id, Money(c)});
    l.addTransaction(t);
}

const SpendingLine* lineNamed(const SpendingReportData& d, const std::string& name) {
    for (auto& ln : d.lines)
        if (ln.name == name) return &ln;
    return nullptr;
}

// Every column of the table must add up: groups to the footer, subcategories to their group.
void checkFooting(const SpendingReportData& d) {
    Money total, last, avg, budget, budgetedSpent;
    std::vector<Money> months(d.chartMonths);
    for (int g : d.groups) {
        const auto& gl = d.lines[g];
        total += gl.total;
        last += gl.last;
        avg += gl.avg;
        budget += gl.budget;
        budgetedSpent += gl.budgetedSpent;
        for (int mi = 0; mi < d.chartMonths; ++mi) months[mi] += gl.months[mi];
        if (!gl.kids.empty()) {
            Money kt, ka, kb;
            for (int k : gl.kids) {
                kt += d.lines[k].total;
                ka += d.lines[k].avg;
                kb += d.lines[k].budget;
            }
            CHECK(kt == gl.total);
            CHECK(ka == gl.avg);
            CHECK(kb == gl.budget);
        }
    }
    CHECK(total == d.total);
    CHECK(last == d.last);
    CHECK(avg == d.avg);
    CHECK(budget == d.budget);
    CHECK(budgetedSpent == d.budgetedSpent);
    CHECK(months == d.monthTotals);
    CHECK(d.budgetedSpent + d.unbudgetedSpent == d.total);
}
}  // namespace

TEST_CASE("allocateRounded keeps rounded parts summing to the target") {
    // 3 x 100.00 / 9 months: each 11.111..., grand 33.33
    auto r = allocateRounded({Money(10000), Money(10000), Money(10000)}, 9, Money(3333));
    CHECK(r[0].cents + r[1].cents + r[2].cents == 3333);
    for (auto& m : r) CHECK((m.cents == 1111 || m.cents == 1112));
    auto n = allocateRounded({Money(-500), Money(1000)}, 3, Money(167));
    CHECK(n[0].cents + n[1].cents == 167);
    CHECK(allocateRounded({}, 3, Money(0)).empty());
}

TEST_CASE("Spending: payroll deductions are separated, refunds netted, budgets compared per leaf") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
    Id sal = l.ensureAccount("Income:Salary", AccountType::Income);
    Id fed = l.ensureAccount("Expenses:Taxes:Federal", AccountType::Expense);
    Id hins = l.ensureAccount("Expenses:Health:Insurance", AccountType::Expense);
    Id gym = l.ensureAccount("Expenses:Health:Gym", AccountType::Expense);
    Id food = l.ensureAccount("Expenses:Food", AccountType::Expense);
    Id gifts = l.ensureAccount("Expenses:Gifts", AccountType::Expense);

    // Gross 1000 paycheck: 200 federal, 50 health insurance withheld, 750 net to checking.
    post(l, 20260115, {{chk, 75000}, {sal, -100000}, {fed, 20000}, {hins, 5000}});
    post(l, 20260120, {{chk, -3000}, {gym, 3000}});
    post(l, 20260121, {{chk, -12000}, {food, 12000}});
    post(l, 20260125, {{chk, 2000}, {food, -2000}});  // refund
    post(l, 20260210, {{chk, -4000}, {food, 4000}});
    l.setBudgetAssigned(food, 202601, Money(10000));
    l.setBudgetAssigned(food, 202602, Money(10000));
    l.setBudgetAssigned(gym, 202601, Money(5000));
    l.setBudgetAssigned(gifts, 202602, Money(2500));  // budgeted, nothing spent

    SpendingQuery q;
    q.fromKey = 202601;
    q.toKey = 202602;
    auto d = buildSpendingReport(l, q);
    CHECK(d.rangeMonths == 2);
    CHECK(d.allExpenses == Money(42000));
    CHECK(d.payroll == Money(25000));
    CHECK(d.total == Money(17000));  // 30 + 120 - 20 + 40
    CHECK(d.total + d.payroll == d.allExpenses);
    CHECK(d.refunds == Money(2000));
    CHECK(d.transactions == 4);
    CHECK(d.budget == Money(27500));
    CHECK(d.budgetedSpent == Money(17000));
    CHECK(d.unbudgetedSpent.isZero());
    CHECK(d.overBudget == 0);
    CHECK(d.budgetedCategories == 3);
    REQUIRE(d.payrollItems.size() == 2);
    CHECK(d.payrollItems[0].name == "Taxes");
    CHECK(d.payrollItems[0].amount == Money(20000));
    CHECK(d.payrollItems[1].name == "Health: Insurance");
    CHECK(d.payrollItems[1].amount == Money(5000));
    CHECK(lineNamed(d, "Taxes")->total.isZero());
    // The budgeted-but-unspent group still shows, so the Budget column adds up.
    auto g = lineNamed(d, "Gifts");
    REQUIRE(g);
    CHECK(std::find(d.groups.begin(), d.groups.end(), static_cast<int>(g - d.lines.data())) != d.groups.end());
    checkFooting(d);

    q.scope = SpendScope::AllExpenses;
    auto a = buildSpendingReport(l, q);
    CHECK(a.total == Money(42000));
    CHECK(a.unbudgetedSpent == Money(25000));
    CHECK(lineNamed(a, "Health")->total == Money(8000));
    CHECK(lineNamed(a, "Health")->budgetedSpent == Money(3000));
    checkFooting(a);

    // Overspending is counted per leaf.
    post(l, 20260211, {{chk, -9000}, {food, 9000}});
    q.scope = SpendScope::OutOfPocket;
    auto o = buildSpendingReport(l, q);
    CHECK(o.overBudget == 1);
    CHECK(lineNamed(o, "Food")->overBudgetLeaves == 1);
}

TEST_CASE("Spending: reference fixture ties to the expense ledger") {
    auto path = (std::filesystem::temp_directory_path() / "tf_spending_fixture.tfdb").string();
    buildFixture(path, kSpendData);
    {
    Ledger l(path);

    SpendingQuery q;
    q.fromKey = 202601;
    q.toKey = 202609;
    q.chartFromKey = 202601;
    q.asOf = Date(20260930);
    auto d = buildSpendingReport(l, q);

    // Every expense posting in the period, as the ledger's own activity reports it.
    Money ledgerExpenses;
    for (auto& [id, amt] : l.activity(Date(20260101), Date(20260930))) {
        auto a = l.account(id);
        if (a && a->type == AccountType::Expense) ledgerExpenses += amt;
    }
    CHECK(d.allExpenses == ledgerExpenses);
    CHECK(d.allExpenses == Money(6936513));
    CHECK(d.payroll == Money(2561070));  // taxes 22,255.50 + health insurance 3,355.20
    CHECK(d.total == Money(4375443));
    CHECK(d.refunds == Money(4999));
    CHECK(d.avg == Money(486160));
    CHECK(d.budget == Money(4768300));
    Money mb;
    for (auto& b : d.monthBudgets) mb += b;
    CHECK(mb == d.budget);
    CHECK(d.budgetedSpent == d.total);  // all out-of-pocket spending is in budgeted categories
    CHECK(d.budgetedCategories == 29);
    CHECK(d.overBudget == 3);  // Entertainment, Auto: Maintenance, Shopping: Online
    REQUIRE(d.payrollItems.size() == 2);
    CHECK(d.payrollItems[0].name == "Taxes");
    CHECK(d.payrollItems[0].amount == Money(2225550));
    CHECK(d.payrollItems[1].name == "Health: Insurance");
    CHECK(d.payrollItems[1].amount == Money(335520));
    checkFooting(d);

    q.scope = SpendScope::AllExpenses;
    auto a = buildSpendingReport(l, q);
    CHECK(a.total == Money(6936513));
    CHECK(a.unbudgetedSpent == Money(2561070));
    checkFooting(a);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
