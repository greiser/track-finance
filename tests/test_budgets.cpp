// Multiple named budgets: migration, copy / scale, from actuals, independence, delete / undo,
// the remembered active budget.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <map>

#include "Budget.h"
#include "Budgets.h"
#include "CategoryOps.h"
#include "Commands.h"
#include "Fixture.h"
#include "Spending.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

std::string tempBook(const std::string& name) {
    auto p = std::filesystem::temp_directory_path() / ("tf_budgets_" + name + ".tfdb");
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(p.string() + suffix, ec);
    }
    return p.string();
}

// Every figure the budget view shows for a month, flattened.
struct Figures {
    Money toBudget, assigned, activity, available, carriedIn, income, overspentPrev, budgetCash;
    std::map<Id, std::array<Money, 4>> lines;  // carryIn, assigned, activity, available
    bool operator==(const Figures&) const = default;
};

Figures figures(const Ledger& l, int monthKey, Id budget = kNoId) {
    auto m = BudgetEngine(l, budget).month(monthKey);
    Figures f{m.toBudget, m.assigned, m.activity, m.available, m.carriedIn, m.income, m.overspentPrev, m.budgetCash, {}};
    for (auto& g : m.groups)
        for (auto& ln : g.lines) f.lines[ln.categoryId] = {ln.carryIn, ln.assigned, ln.activity, ln.available};
    return f;
}

// Turns a book back into the single-budget schema of earlier versions (what users' files hold).
void downgradeToSingleBudget(const std::string& path) {
    Db db(path);
    // exactly the table books made before named budgets hold (books are checked against it)
    db.exec("CREATE TEMP TABLE budget_old AS SELECT account_id, month, assigned FROM budget");
    db.exec("DROP TABLE budget");
    db.exec("CREATE TABLE budget(\n  account_id INTEGER NOT NULL REFERENCES accounts(id),\n  month INTEGER NOT NULL,\n  assigned INTEGER NOT NULL,\n"
            "  PRIMARY KEY(account_id, month))");
    db.exec("INSERT INTO budget SELECT account_id, month, assigned FROM budget_old");
    db.exec("DROP TABLE budget_old");
    db.exec("DROP TABLE budgets");
    db.exec("DELETE FROM meta WHERE key IN ('active_budget','default_budget')");
}

Id cat(const Ledger& l, const char* name) {
    auto a = l.findAccount(name);
    REQUIRE(a);
    return a->id;
}

}  // namespace

TEST_CASE("Migration: the single budget becomes \"2026 Budget\" with every figure unchanged") {
    std::string path = tempBook("migrate");
    buildFixture(path, kData);
    std::map<int, Figures> before;
    std::map<std::pair<Id, int>, Money> cells;
    {
        Ledger l(path);
        for (int m = 202601; m <= 202612; m = monthKeyAdd(m, 1)) before[m] = figures(l, m);
        cells = l.allBudgetAssignments();
        REQUIRE(cells.size() == 330);  // 348 cells in the CSV, 18 of them 0.00
    }
    downgradeToSingleBudget(path);
    {
        Db raw(path);
        auto st = raw.prepare("SELECT COUNT(*) FROM budget");
        REQUIRE(st.step());
        CHECK(st.i32(0) == 330);
    }
    Ledger l(path);  // migrates
    auto all = listBudgets(l);
    REQUIRE(all.size() == 1);
    CHECK(all[0].name == "2026 Budget");
    CHECK(all[0].startMonth == 202601);
    CHECK(all[0].months == 12);
    CHECK(l.activeBudget() == all[0].id);
    CHECK(defaultBudget(l) == all[0].id);
    CHECK(l.allBudgetAssignments() == cells);
    for (auto& [m, f] : before) CHECK(figures(l, m) == f);
    // September as the budget screen shows it
    auto sep = BudgetEngine(l).month(202609);
    CHECK(sep.assigned == Money(509700));
    CHECK(sep.toBudget == Money(3567950));
    CHECK(sep.line(cat(l, "Expenses:Food:Dining Out"))->available == Money(73790));
    // opening the migrated book again changes nothing
    Ledger again(path);
    CHECK(listBudgets(again).size() == 1);
    CHECK(again.allBudgetAssignments() == cells);
}

TEST_CASE("A new book has one empty budget, active and default") {
    Ledger l(":memory:");
    auto all = listBudgets(l);
    REQUIRE(all.size() == 1);
    CHECK(l.activeBudget() == all[0].id);
    CHECK(all[0].name == std::to_string(Date::today().year()) + " Budget");
    CHECK(l.allBudgetAssignments().empty());
}

TEST_CASE("Copy a budget: exact, scaled, and moved to another year") {
    Ledger l(":memory:");
    Id dining = l.ensureAccount("Expenses:Food:Dining Out", AccountType::Expense);
    Id rent = l.ensureAccount("Expenses:Housing:Rent", AccountType::Expense);
    Id orig = l.activeBudget();
    renameBudget(l, orig, "2026 Budget");
    auto info = *getBudget(l, orig);
    info.startMonth = 202601;
    updateBudgetInfo(l, info);
    for (int m = 1; m <= 12; ++m) {
        l.setBudgetAssigned(dining, 202600 + m, Money(35000));
        l.setBudgetAssigned(rent, 202600 + m, Money(215055));
    }
    l.setBudgetAssigned(dining, 202512, Money(1234));  // outside the source's period

    NewBudgetSpec s;
    s.name = "Lean 2026";
    s.startMonth = 202601;
    s.source = BudgetSource::Copy;
    s.copyFrom = orig;
    Id lean = createBudget(l, s);
    CHECK(l.allBudgetAssignments(lean) == l.allBudgetAssignments(orig));  // same period: every amount

    s.name = "Ninety";
    s.scalePercent = 90;
    Id ninety = createBudget(l, s);
    CHECK(l.budgetAssignedIn(ninety, dining, 202603) == Money(31500));
    CHECK(l.budgetAssignedIn(ninety, rent, 202603) == Money(193500));  // 1,935.495 -> whole units

    s.name = "2027 draft";
    s.startMonth = 202701;
    s.scalePercent = 100;
    Id next = createBudget(l, s);
    CHECK(l.budgetAssignedIn(next, dining, 202701) == Money(35000));
    CHECK(l.budgetAssignedIn(next, rent, 202712) == Money(215055));
    CHECK(l.budgetAssignedIn(next, dining, 202612).isZero());  // the out-of-period amount stays behind
    CHECK(l.allBudgetAssignments(next).size() == 24);

    s.name = "Only rent";
    s.categories = {rent};
    Id onlyRent = createBudget(l, s);
    CHECK(l.budgetAssignedIn(onlyRent, dining, 202701).isZero());
    CHECK(l.budgetAssignedIn(onlyRent, rent, 202701) == Money(215055));

    // duplicate = exact copy, same period
    Id dup = duplicateBudget(l, orig, suggestBudgetName(l, "2026 Budget"));
    CHECK(getBudget(l, dup)->name == "2026 Budget 2");
    CHECK(l.allBudgetAssignments(dup) == l.allBudgetAssignments(orig));
    // names are unique, ignoring case
    CHECK_FALSE(budgetNameProblem(l, "lean 2026").empty());
    CHECK_THROWS(renameBudget(l, dup, "LEAN 2026"));
    CHECK(periodLabel(202601, 12) == "Jan \xE2\x80\x93 Dec 2026");
    CHECK(periodLabel(202607, 12) == "Jul 2026 \xE2\x80\x93 Jun 2027");
}

TEST_CASE("From actuals: average of the last N months and same months last year, whole units") {
    std::string path = tempBook("actuals");
    buildFixture(path, kData);
    Ledger l(path);
    Id dining = cat(l, "Expenses:Food:Dining Out");
    Id groceries = cat(l, "Expenses:Food:Groceries");
    Id fuel = cat(l, "Expenses:Auto:Fuel");
    Id federal = cat(l, "Expenses:Taxes:Federal");

    // reference: plain SQL over the splits (Jul-Sep 2026), averaged and rounded to whole dollars
    auto sqlAvg = [&](Id c) {
        auto st = l.db().prepare("SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id "
                                 "WHERE s.account_id=? AND t.date BETWEEN 20260701 AND 20260930");
        st.bind(1, c);
        REQUIRE(st.step());
        int64_t sum = st.i64(0);
        return Money((sum + 150) / 300 * 100);
    };

    NewBudgetSpec s;
    s.name = "From actuals";
    s.startMonth = 202610;
    s.months = 12;
    s.source = BudgetSource::AverageMonths;
    s.avgMonths = 3;
    s.asOfMonth = 202610;
    CHECK(averageWindow(s) == std::pair<int, int>{202607, 202609});
    Id b = createBudget(l, s);
    for (Id c : {dining, groceries, fuel}) {
        Money expect = sqlAvg(c);
        CHECK(expect.cents > 0);
        CHECK(expect.cents % 100 == 0);
        CHECK(l.budgetAssignedIn(b, c, 202610) == expect);
        CHECK(l.budgetAssignedIn(b, c, 202709) == expect);
        CHECK(l.budgetAssignedIn(b, c, 202609).isZero());
    }
    // payroll withholding is not spending: no envelope amount for taxes
    CHECK(l.budgetAssignedIn(b, federal, 202610).isZero());

    // same months last year: next year's budget from this year's months
    NewBudgetSpec y;
    y.name = "2027 from 2026";
    y.startMonth = 202701;
    y.source = BudgetSource::SameMonthsLastYear;
    Id by = createBudget(l, y);
    auto spent = envelopeSpending(l, 202601, 202612);
    Money mar = spent[{dining, 202603}];
    REQUIRE(mar.cents > 0);
    CHECK(l.budgetAssignedIn(by, dining, 202703) == Money((mar.cents + 50) / 100 * 100));
}

TEST_CASE("Budgets are independent: amounts, carry-over and To Budget") {
    std::string path = tempBook("independent");
    buildFixture(path, kData);
    Ledger l(path);
    Id orig = l.activeBudget();
    Id dining = cat(l, "Expenses:Food:Dining Out");
    std::map<int, Figures> before;
    for (int m = 202609; m <= 202612; ++m) before[m] = figures(l, m, orig);

    NewBudgetSpec s;
    s.name = "Lean 2026";
    s.startMonth = 202601;
    s.source = BudgetSource::Copy;
    s.copyFrom = orig;
    Id lean = createBudget(l, s);
    CHECK(figures(l, 202610, lean) == before[202610]);  // a copy computes the same

    CommandStack cs(l);
    l.setActiveBudget(lean);
    Money was = l.budgetAssigned(dining, 202610);
    REQUIRE(was == l.budgetAssignedIn(orig, dining, 202610));
    cs.run(makeSetBudget(dining, 202610, was, Money(10000)));
    CHECK(l.budgetAssignedIn(lean, dining, 202610) == Money(10000));
    CHECK(l.budgetAssignedIn(orig, dining, 202610) == was);
    for (auto& [m, f] : before) CHECK(figures(l, m, orig) == f);  // the original never moves

    auto o = BudgetEngine(l, orig).month(202610);
    auto n = BudgetEngine(l, lean).month(202610);
    Money diff = was - Money(10000);
    CHECK(n.toBudget == o.toBudget + diff);
    CHECK(n.assigned == o.assigned - diff);
    CHECK(n.line(dining)->available == o.line(dining)->available - diff);
    // November: Dining's smaller October carries into November (still positive), To Budget keeps the difference
    auto o11 = BudgetEngine(l, orig).month(202611);
    auto n11 = BudgetEngine(l, lean).month(202611);
    CHECK(n11.toBudget == o11.toBudget + diff);
    CHECK(n11.line(dining)->carryIn == o11.line(dining)->carryIn - diff);
    // both satisfy the cash identity
    CHECK(n.toBudget + n.available == n.budgetCash);
    CHECK(o.toBudget + o.available == o.budgetCash);

    // undo from the other budget switches back to the one it changed
    l.setActiveBudget(orig);
    cs.undo();
    CHECK(l.activeBudget() == lean);
    CHECK(l.budgetAssignedIn(lean, dining, 202610) == was);

    // reports compare against the chosen budget
    l.setBudgetAssignedIn(lean, dining, 202609, Money(5000));
    SpendingQuery q;
    q.fromKey = q.toKey = q.chartFromKey = 202609;
    q.budgetId = orig;
    auto ro = buildSpendingReport(l, q);
    q.budgetId = lean;
    auto rl = buildSpendingReport(l, q);
    CHECK(ro.budget - rl.budget == l.budgetAssignedIn(orig, dining, 202609) - Money(5000));
}

TEST_CASE("Delete a budget and undo it; the last budget cannot be deleted") {
    std::string path = tempBook("delete");
    buildFixture(path, kData);
    Ledger l(path);
    CommandStack cs(l);
    Id orig = l.activeBudget();
    CHECK_THROWS(deleteBudget(l, orig));
    Id lean = duplicateBudget(l, orig, "Lean 2026");
    auto cells = l.allBudgetAssignments(lean);
    l.setActiveBudget(lean);
    cs.run(makeSnapshot("Delete Budget", [lean](Ledger& led) { deleteBudget(led, lean); }));
    CHECK_FALSE(getBudget(l, lean));
    CHECK(l.allBudgetAssignments(lean).empty());
    CHECK(l.activeBudget() == orig);  // the default takes over
    {
        auto st = l.db().prepare("SELECT COUNT(*) FROM budget WHERE budget_id=?");
        st.bind(1, lean);
        REQUIRE(st.step());
        CHECK(st.i32(0) == 0);
    }
    cs.undo();
    REQUIRE(getBudget(l, lean));
    CHECK(getBudget(l, lean)->name == "Lean 2026");
    CHECK(l.allBudgetAssignments(lean) == cells);
    CHECK(l.activeBudget() == lean);
    cs.redo();
    CHECK_FALSE(getBudget(l, lean));

    // deleting the default hands "default" to another budget
    Id b2 = duplicateBudget(l, orig, "B2");
    deleteBudget(l, orig);
    CHECK(defaultBudget(l) == b2);
    CHECK(l.activeBudget() == b2);
}

TEST_CASE("The active budget is remembered by the book") {
    std::string path = tempBook("active");
    buildFixture(path, kData);
    Id lean = kNoId, orig = kNoId;
    {
        Ledger l(path);
        orig = l.activeBudget();
        lean = duplicateBudget(l, orig, "Lean 2026");
        Id draft = duplicateBudget(l, orig, "2027 draft");
        setDefaultBudget(l, draft);
        l.setActiveBudget(lean);
    }
    {
        Ledger l(path);
        CHECK(l.activeBudget() == lean);
        CHECK(getBudget(l, defaultBudget(l))->name == "2027 draft");
        CHECK(listBudgets(l).size() == 3);
        l.setActiveBudget(orig);
    }
    Ledger l(path);
    CHECK(l.activeBudget() == orig);
    // the stored amounts are separate rows per budget
    auto st = l.db().prepare("SELECT COUNT(DISTINCT budget_id) FROM budget");
    REQUIRE(st.step());
    CHECK(st.i32(0) == 3);
}

TEST_CASE("Category changes follow every budget") {
    Ledger l(":memory:");
    Id a = l.ensureAccount("Expenses:A", AccountType::Expense);
    Id b = l.ensureAccount("Expenses:B", AccountType::Expense);
    Id first = l.activeBudget();
    l.setBudgetAssigned(a, 202609, Money(1000));
    l.setBudgetAssigned(b, 202609, Money(2000));
    Id second = duplicateBudget(l, first, "Second");
    l.setBudgetAssignedIn(second, a, 202609, Money(500));
    // merging A into B adds the amounts up in each budget separately
    mergeCategory(l, a, b);
    CHECK(l.budgetAssignedIn(first, b, 202609) == Money(3000));
    CHECK(l.budgetAssignedIn(second, b, 202609) == Money(2500));
}
