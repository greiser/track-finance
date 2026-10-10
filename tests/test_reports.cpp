#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <map>

#include "Budgets.h"
#include "Fixture.h"
#include "Invest.h"
#include "Reports.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

// The reference fixture, built once into a temp file and opened per test.
const std::string& fixturePath() {
    static std::string path = [] {
        auto p = (std::filesystem::temp_directory_path() / "tf_reports_fixture.tfdb").string();
        buildFixture(p, kData);
        return p;
    }();
    return path;
}

int64_t sql1(const Ledger& l, const std::string& q) {
    auto st = l.db().prepare(q);
    st.step();
    return st.i64(0);
}

Id acct(const Ledger& l, const char* name) {
    auto* a = l.findAccount(name);
    REQUIRE(a != nullptr);
    return a->id;
}

const ReportRow* findRow(const ReportTable& t, const std::string& label, int col = 0) {
    for (auto& r : t.rows)
        if (r.cells.size() > static_cast<size_t>(col) && r.cells[col].text == label) return &r;
    return nullptr;
}

Money drillSum(const Ledger& l, const ReportTable& t, int drill) {
    REQUIRE(drill >= 0);
    Money s;
    for (auto& ln : drillDown(l, t.drills[drill])) s += ln.amount;
    return s;
}

ReportSpec custom(ReportKind k, int from, int to) {
    ReportSpec s = defaultReportSpec(k);
    s.period = PeriodPreset::Custom;
    s.from = Date(from);
    s.to = Date(to);
    return s;
}

const Date kToday(20260930);

}  // namespace

TEST_CASE("Income statement Jan-Sep 2026 matches SQL; net = change in equity excluding opening") {
    Ledger l(fixturePath());
    auto t = buildReport(l, custom(ReportKind::IncomeStatement, 20260101, 20260930), kToday);
    int64_t inc = -sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                           "WHERE a.type=2 AND t.date BETWEEN 20260101 AND 20260930");
    int64_t exp = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                          "WHERE a.type=3 AND t.date BETWEEN 20260101 AND 20260930");
    auto* ti = findRow(t, "Total income");
    auto* te = findRow(t, "Total expenses");
    auto* ni = findRow(t, "Net income");
    REQUIRE(ti);
    REQUIRE(te);
    REQUIRE(ni);
    CHECK(ti->cells[1].money == Money(inc));
    CHECK(te->cells[1].money == Money(exp));
    CHECK(ni->cells[1].money == Money(inc - exp));
    // equity roll-forward: change in (assets - liabilities) at cost, less what came in through equity
    int64_t nwEnd = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                            "WHERE a.type IN (0,1) AND t.date<=20260930");
    int64_t nwStart = sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                              "WHERE a.type IN (0,1) AND t.date<20260101");
    int64_t equityIn = -sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                                "WHERE a.type=4 AND t.date BETWEEN 20260101 AND 20260930");
    CHECK(ni->cells[1].money == Money(nwEnd - nwStart - equityIn));
    // the group rows sum their children; % of income on the expense total
    auto* food = findRow(t, "Food");
    REQUIRE(food);
    CHECK(food->kind == RowKind::Group);
    int64_t foodSql = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                              "WHERE a.parent_id=35 AND t.date BETWEEN 20260101 AND 20260930");
    CHECK(food->cells[1].money == Money(foodSql));
    // drill-down from a category figure lists transactions that add up to it
    auto* groc = findRow(t, "Groceries");
    REQUIRE(groc);
    CHECK(drillSum(l, t, groc->cells[1].drill) == groc->cells[1].money);
    CHECK(drillSum(l, t, ti->cells[1].drill) == ti->cells[1].money);
    CHECK(drillSum(l, t, ni->cells[1].drill) == ni->cells[1].money);
    REQUIRE(t.kpis.size() == 3);
    CHECK(t.kpis[2].value == Money(inc - exp));
}

TEST_CASE("Income statement compare, columns by month and show-zero") {
    Ledger l(fixturePath());
    auto s = custom(ReportKind::IncomeStatement, 20260701, 20260930);
    s.compare = CompareMode::PreviousPeriod;
    auto t = buildReport(l, s, kToday);
    REQUIRE(t.columns.size() == 6);  // category, Q3, % of income, Q2, change, % change
    CHECK(t.columns[3].title == "Apr " + std::string("\xE2\x80\x93") + " Jun 2026");
    auto* te = findRow(t, "Total expenses");
    REQUIRE(te);
    int64_t q3 = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                         "WHERE a.type=3 AND t.date BETWEEN 20260701 AND 20260930");
    int64_t q2 = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                         "WHERE a.type=3 AND t.date BETWEEN 20260401 AND 20260630");
    CHECK(te->cells[1].money == Money(q3));
    CHECK(te->cells[3].money == Money(q2));
    CHECK(te->cells[4].money == Money(q3 - q2));
    CHECK(std::abs(te->cells[5].pct - 100.0 * (q3 - q2) / q2) < 1e-9);

    // last year: nothing to compare with -> no compare columns, one line saying why
    s.compare = CompareMode::PreviousYear;
    auto ly = buildReport(l, s, kToday);
    REQUIRE(ly.columns.size() == 3);  // category, Q3, % of income
    auto* lte = findRow(ly, "Total expenses");
    REQUIRE(lte);
    CHECK(lte->cells[1].money == Money(q3));
    REQUIRE(ly.notes.size() == 1);
    CHECK(ly.notes[0].find("left out") != std::string::npos);
    CHECK(ly.subtitle.rfind("Nothing to compare", 0) == 0);
    CHECK(ly.kpis[0].sub.find("new") == std::string::npos);

    // a balance sheet compared with a date before the book starts: no compare column either
    auto bs = custom(ReportKind::BalanceSheet, 20260930, 20260930);
    bs.compare = CompareMode::CustomDate;
    bs.compareDate = Date(20200101);
    auto bt = buildReport(l, bs, kToday);
    CHECK(bt.balanced);
    CHECK(bt.subtitle.rfind("Nothing to compare", 0) == 0);
    for (auto& c : bt.columns) CHECK(c.title != "Change");

    // one column per month: the months add up to the total column
    auto m = custom(ReportKind::IncomeStatement, 20260101, 20260930);
    m.columns = ColumnMode::Months;
    auto mt = buildReport(l, m, kToday);
    REQUIRE(mt.columns.size() == 11);  // category + 9 months + total
    for (auto& r : mt.rows) {
        if (r.cells[10].kind != CellKind::Money) continue;
        Money sum;
        for (int c = 1; c <= 9; ++c) sum += r.cells[c].money;
        CHECK(sum == r.cells[10].money);
    }
    // depth 1: only the top-level categories
    auto d = custom(ReportKind::IncomeStatement, 20260101, 20260930);
    d.depth = 1;
    auto dt = buildReport(l, d, kToday);
    CHECK(findRow(dt, "Groceries") == nullptr);
    CHECK(findRow(dt, "Food") != nullptr);
    // show zero: a category with no activity appears
    auto z = custom(ReportKind::IncomeStatement, 20260901, 20260930);
    auto zt = buildReport(l, z, kToday);
    z.showZero = true;
    auto zt2 = buildReport(l, z, kToday);
    CHECK(zt2.rows.size() > zt.rows.size());
}

TEST_CASE("Balance sheet 09/30/2026 balances; assets at market match SQL") {
    Ledger l(fixturePath());
    auto s = custom(ReportKind::BalanceSheet, 20260101, 20260930);
    auto t = buildReport(l, s, kToday);
    CHECK(t.balanced);
    auto* ta = findRow(t, "Total assets");
    auto* tl = findRow(t, "Total liabilities");
    auto* teq = findRow(t, "Total equity");
    auto* tle = findRow(t, "Total liabilities & equity");
    REQUIRE(ta);
    REQUIRE(tl);
    REQUIRE(teq);
    REQUIRE(tle);
    CHECK(ta->cells[1].money == tl->cells[1].money + teq->cells[1].money);
    CHECK(tle->cells[1].money == ta->cells[1].money);
    // assets: cash at cost + holdings at shares x latest price on or before the date
    int64_t cash = sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                           "WHERE a.type=0 AND a.kind<>6 AND t.date<=20260930");
    int64_t holdings = 0;
    {
        auto st = l.db().prepare(
            "SELECT a.security_id, SUM(s.quantity) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
            "WHERE a.kind=6 AND t.date<=20260930 GROUP BY a.id");
        while (st.step()) {
            auto lp = latestPrice(l, st.i64(0), Date(20260930));
            REQUIRE(lp);
            holdings += valueOf(st.i64(1), lp->price).cents;
        }
    }
    CHECK(ta->cells[1].money == Money(cash + holdings));
    int64_t liab = -sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                            "WHERE a.type=1 AND t.date<=20260930");
    CHECK(tl->cells[1].money == Money(liab));
    // drill on a bank account adds up
    auto* chk = findRow(t, "Checking");
    REQUIRE(chk);
    CHECK(drillSum(l, t, chk->cells[1].drill) == chk->cells[1].money);
    // compare with another date: still balanced in both columns
    s.compare = CompareMode::CustomDate;
    s.compareDate = Date(20260630);
    auto c = buildReport(l, s, kToday);
    CHECK(c.balanced);
    auto* ca = findRow(c, "Total assets");
    auto* cle = findRow(c, "Total liabilities & equity");
    REQUIRE(ca);
    REQUIRE(cle);
    CHECK(ca->cells[2].money == cle->cells[2].money);
    CHECK(ca->cells[3].money == ca->cells[1].money - ca->cells[2].money);
}

TEST_CASE("Trial balance: debits = credits, and match the raw balances") {
    Ledger l(fixturePath());
    auto t = buildReport(l, custom(ReportKind::TrialBalance, 20260101, 20260930), kToday);
    CHECK(t.balanced);
    auto* tot = findRow(t, "Total");
    REQUIRE(tot);
    CHECK(tot->cells[1].money == tot->cells[2].money);
    int64_t dr = sql1(l, "SELECT SUM(b) FROM (SELECT SUM(s.amount) b FROM splits s JOIN transactions t ON t.id=s.txn_id "
                         "WHERE t.date<=20260930 GROUP BY s.account_id) WHERE b>0");
    CHECK(tot->cells[1].money == Money(dr));
}

TEST_CASE("General journal: debits = credits over the period") {
    Ledger l(fixturePath());
    auto t = buildReport(l, custom(ReportKind::GeneralJournal, 20260901, 20260930), kToday);
    CHECK(t.balanced);
    auto* tot = findRow(t, "Total");
    REQUIRE(tot);
    CHECK(tot->cells[5].money == tot->cells[6].money);
    CHECK(t.detailRows == sql1(l, "SELECT COUNT(*) FROM transactions WHERE date BETWEEN 20260901 AND 20260930"));
}

TEST_CASE("Capital gains 2026 = the realized gain splits; lots and terms") {
    Ledger l(fixturePath());
    auto t = buildReport(l, custom(ReportKind::CapitalGains, 20260101, 20261231), kToday);
    int64_t booked = -sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                              "WHERE a.type=2 AND a.name='Capital Gains' AND t.date BETWEEN 20260101 AND 20261231");
    auto* tot = findRow(t, "Total realized");
    REQUIRE(tot);
    CHECK(tot->cells[7].money == Money(booked));
    CHECK(tot->cells[5].money - tot->cells[6].money == tot->cells[7].money);
    CHECK(t.balanced);
    CHECK(drillSum(l, t, tot->cells[7].drill) == Money(booked));
    // every detail row: proceeds - basis = gain
    int details = 0;
    for (auto& r : t.rows)
        if (r.kind == RowKind::Detail) {
            ++details;
            CHECK(r.cells[5].money - r.cells[6].money == r.cells[7].money);
        }
    CHECK(details >= 2);
}

TEST_CASE("Budget vs actual for September: budget - actual per category") {
    Ledger l(fixturePath());
    auto s = custom(ReportKind::BudgetVsActual, 20260901, 20260930);
    auto t = buildReport(l, s, kToday);
    CHECK(t.subtitle == "2026 Budget");
    for (const char* name : {"Groceries", "Dining Out", "Rent"}) {
        auto* r = findRow(t, name);
        REQUIRE(r);
        Id id = acct(l, (std::string(name) == "Rent" ? "Expenses:Housing:Rent" : ("Expenses:Food:" + std::string(name)).c_str()));
        int64_t actual = sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" +
                                     std::to_string(id) + " AND t.date BETWEEN 20260901 AND 20260930");
        int64_t budget = sql1(l, "SELECT COALESCE(SUM(assigned),0) FROM budget WHERE budget_id=1 AND account_id=" + std::to_string(id) + " AND month=202609");
        int64_t ytdA = sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" +
                                   std::to_string(id) + " AND t.date BETWEEN 20260101 AND 20260930");
        int64_t ytdB = sql1(l, "SELECT COALESCE(SUM(assigned),0) FROM budget WHERE budget_id=1 AND account_id=" + std::to_string(id) +
                                   " AND month BETWEEN 202601 AND 202609");
        CHECK(r->cells[1].money == Money(budget));
        CHECK(r->cells[2].money == Money(actual));
        CHECK(r->cells[3].money == Money(budget - actual));
        CHECK(std::abs(r->cells[4].pct - 100.0 * actual / budget) < 1e-9);
        CHECK(r->cells[5].money == Money(ytdB));
        CHECK(r->cells[6].money == Money(ytdA));
        CHECK(r->cells[7].money == Money(ytdB - ytdA));
        CHECK(drillSum(l, t, r->cells[2].drill) == Money(actual));
    }
    // every expense is either budgeted or not budgeted: the total is all expenses
    auto* tot = findRow(t, "Total expenses");
    REQUIRE(tot);
    CHECK(tot->cells[2].money == Money(sql1(l, "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
                                               "WHERE a.type=3 AND t.date BETWEEN 20260901 AND 20260930")));
}

TEST_CASE("Transaction report: Dining + Groceries by month; subtotals sum to the total") {
    Ledger l(fixturePath());
    auto s = custom(ReportKind::Transactions, 20260101, 20260930);
    Id dining = acct(l, "Expenses:Food:Dining Out"), groc = acct(l, "Expenses:Food:Groceries");
    s.categories = {dining, groc};
    s.groupBy = GroupBy::Month;
    s.subtotals = true;
    auto t = buildReport(l, s, kToday);
    Money sum;
    int subtotals = 0;
    std::map<int, int64_t> byMonth;
    {
        auto st = l.db().prepare("SELECT t.date/100, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id IN (" +
                                 std::to_string(dining) + "," + std::to_string(groc) + ") AND t.date BETWEEN 20260101 AND 20260930 GROUP BY 1");
        while (st.step()) byMonth[st.i32(0)] = st.i64(1);
    }
    const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September"};
    for (int m = 1; m <= 9; ++m) {
        auto* r = findRow(t, std::string("Total for ") + months[m - 1] + " 2026");
        REQUIRE(r);
        CHECK(r->cells[6].money == Money(byMonth[202600 + m]));
        CHECK(drillSum(l, t, r->cells[6].drill) == r->cells[6].money);
        sum += r->cells[6].money;
        ++subtotals;
    }
    CHECK(subtotals == 9);
    auto* tot = findRow(t, "Total");
    REQUIRE(tot);
    CHECK(tot->cells[6].money == sum);
    int64_t all = 0;
    for (auto& [k, v] : byMonth) all += v;
    CHECK(sum == Money(all));
    // running totals and sorting by amount keep the total
    s.runningTotal = true;
    s.sortBy = SortBy::Amount;
    s.sortDesc = true;
    s.groupBy = GroupBy::None;
    auto r2 = buildReport(l, s, kToday);
    auto* tot2 = findRow(r2, "Total");
    REQUIRE(tot2);
    CHECK(tot2->cells[6].money == sum);
    const ReportRow* last = nullptr;
    Money prev(INT64_MAX);
    for (auto& r : r2.rows)
        if (r.kind == RowKind::Detail) {
            CHECK(r.cells[6].money <= prev);
            prev = r.cells[6].money;
            last = &r;
        }
    REQUIRE(last);
    CHECK(last->cells[7].money == sum);
    // payee and text filters
    s.payees = {"Trader Joe's"};
    auto r3 = buildReport(l, s, kToday);
    for (auto& r : r3.rows)
        if (r.kind == RowKind::Detail) CHECK(r.cells[2].text == "Trader Joe's");
    // grouping by category: two groups that add up to the same total
    s.payees.clear();
    s.groupBy = GroupBy::Category;
    auto r4 = buildReport(l, s, kToday);
    auto* gd = findRow(r4, "Total for Food:Dining Out");
    auto* gg = findRow(r4, "Total for Food:Groceries");
    REQUIRE(gd);
    REQUIRE(gg);
    CHECK(gd->cells[6].money + gg->cells[6].money == sum);
}

TEST_CASE("Cash flow for Checking in September: in, out, net = balance change") {
    Ledger l(fixturePath());
    auto s = custom(ReportKind::CashFlow, 20260901, 20260930);
    Id chk = acct(l, "Assets:Checking");
    s.accounts = {chk};
    auto t = buildReport(l, s, kToday);
    std::string c = std::to_string(chk);
    int64_t in = sql1(l, "SELECT COALESCE(SUM(a),0) FROM (SELECT SUM(s.amount) a FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" + c +
                             " AND t.date BETWEEN 20260901 AND 20260930 GROUP BY t.id) WHERE a>0");
    int64_t out = -sql1(l, "SELECT COALESCE(SUM(a),0) FROM (SELECT SUM(s.amount) a FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" + c +
                               " AND t.date BETWEEN 20260901 AND 20260930 GROUP BY t.id) WHERE a<0");
    int64_t b0 = sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" + c + " AND t.date<20260901");
    int64_t b1 = sql1(l, "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=" + c + " AND t.date<=20260930");
    auto* net = findRow(t, "Net cash flow");
    REQUIRE(net);
    CHECK(net->cells[1].money == Money(in));
    CHECK(net->cells[2].money == Money(out));
    CHECK(net->cells[3].money == Money(in - out));
    CHECK(Money(in - out) == Money(b1 - b0));
    CHECK(t.balanced);
    CHECK(drillSum(l, t, net->cells[1].drill) == Money(in));
    CHECK(drillSum(l, t, net->cells[2].drill) == Money(out));
    // category rows add up to the totals, and each drill ties
    Money sin, sout;
    for (auto& r : t.rows)
        if (r.kind == RowKind::Subtotal) {
            sin += r.cells[1].money;
            sout += r.cells[2].money;
        }
    CHECK(sin == Money(in));
    CHECK(sout == Money(out));
    for (auto& r : t.rows)
        if (r.kind == RowKind::Detail && r.cells[1].drill >= 0) CHECK(drillSum(l, t, r.cells[1].drill) == r.cells[1].money);
}

TEST_CASE("Portfolio, account summary, average balance and charts tie out") {
    Ledger l(fixturePath());
    auto p = buildReport(l, custom(ReportKind::Portfolio, 20260101, 20260930), kToday);
    auto* pt = findRow(p, "Total");
    REQUIRE(pt);
    Id brk = acct(l, "Assets:Brokerage");
    auto pf = portfolio(l, brk, Date(20260930));
    CHECK(pt->cells[3].money == pf.total);
    CHECK(pt->cells[5].money == pf.gain);

    auto bs = buildReport(l, custom(ReportKind::BalanceSheet, 20260101, 20260930), kToday);
    auto as = buildReport(l, custom(ReportKind::AccountSummary, 20260101, 20260930), kToday);
    auto* nw = findRow(as, "Net worth");
    REQUIRE(nw);
    CHECK(nw->cells[3].money == findRow(bs, "Total assets")->cells[1].money - findRow(bs, "Total liabilities")->cells[1].money);
    CHECK(nw->cells[1].money + nw->cells[2].money == nw->cells[3].money);

    auto ab = custom(ReportKind::AverageBalance, 20260901, 20260930);
    ab.accounts = {acct(l, "Assets:Checking")};
    auto at = buildReport(l, ab, kToday);
    auto* row = findRow(at, "Checking");
    REQUIRE(row);
    CHECK(row->cells[3].money <= row->cells[2].money);
    CHECK(row->cells[2].money <= row->cells[4].money);
    CHECK(drillSum(l, at, row->cells[5].drill) == row->cells[5].money);

    auto ie = buildReport(l, custom(ReportKind::IncomeExpenseChart, 20260101, 20260930), kToday);
    auto pl = buildReport(l, custom(ReportKind::IncomeStatement, 20260101, 20260930), kToday);
    auto* ieTot = findRow(ie, "Total");
    REQUIRE(ieTot);
    CHECK(ieTot->cells[1].money == findRow(pl, "Total income")->cells[1].money);
    CHECK(ieTot->cells[2].money == findRow(pl, "Total expenses")->cells[1].money);
    CHECK(ie.chart.kind == ReportChart::Bars);
    CHECK(ie.chart.labels.size() == 9);

    auto dn = buildReport(l, custom(ReportKind::ExpenseDonut, 20260101, 20260930), kToday);
    Money slices;
    for (auto& m : dn.chart.values[0]) slices += m;
    CHECK(slices == findRow(pl, "Total expenses")->cells[1].money);

    auto nwc = buildReport(l, custom(ReportKind::NetWorthChart, 20260101, 20260930), kToday);
    CHECK(nwc.chart.values[0].back() == nw->cells[3].money);
}

TEST_CASE("Report specs round-trip as text; periods resolve") {
    ReportSpec s = defaultReportSpec(ReportKind::Transactions);
    s.period = PeriodPreset::Custom;
    s.from = Date(20260101);
    s.to = Date(20260930);
    s.categories = {36, 46};
    s.accounts = {6};
    s.payees = {"Trader Joe's", "a\\b\nc"};
    s.amountMin = Money(1000);
    s.amountMax = Money(50000);
    s.text = "coffee = 2";
    s.cleared = true;
    s.groupBy = GroupBy::Month;
    s.subtotals = false;
    s.sortBy = SortBy::Amount;
    s.sortDesc = true;
    s.runningTotal = true;
    s.showSplits = true;
    s.budgetId = 3;
    s.depth = 2;
    s.compare = CompareMode::PreviousYear;
    auto back = parseReportSpec(serializeReportSpec(s));
    REQUIRE(back);
    CHECK(*back == s);
    CHECK_FALSE(parseReportSpec("period=1\n"));
    CHECK_FALSE(parseReportSpec("kind=nope\n"));
    auto unknown = parseReportSpec("kind=balance_sheet\nfuture_option=7\n");
    REQUIRE(unknown);
    CHECK(unknown->kind == ReportKind::BalanceSheet);
    // A saved spec is read from the book file: impossible dates are dropped, never trusted.
    auto bad = parseReportSpec("kind=income_statement\nfrom=20261399\nto=20269900\ncompare_date=-5\n");
    REQUIRE(bad);
    CHECK_FALSE(bad->from.valid());
    CHECK_FALSE(bad->to.valid());
    CHECK_FALSE(bad->compareDate.valid());
    // Damaged dates that still reach the formatters render as "???" instead of reading past the tables.
    CHECK(asOfText(Date(20261399)) == "As of ??? 99, 2026");
    CHECK(Date::daysInMonth(2026, 0) == 31);
    CHECK(Date::daysInMonth(2026, 13) == 31);

    Ledger l(":memory:");
    ReportSpec p;
    p.period = PeriodPreset::LastQuarter;
    auto [f, t] = resolvePeriod(l, p, Date(20260930));
    CHECK(f == Date(20260401));
    CHECK(t == Date(20260630));
    p.period = PeriodPreset::YearToDate;
    auto ytd = resolvePeriod(l, p, Date(20260930));
    CHECK(ytd.first == Date(20260101));
    auto prev = comparePeriod(ReportSpec{ReportKind::IncomeStatement, PeriodPreset::Custom, {}, {}, CompareMode::PreviousPeriod}, Date(20260101), Date(20260930));
    REQUIRE(prev);
    CHECK(prev->first == Date(20250401));
    CHECK(prev->second == Date(20251231));
    CHECK(periodText(Date(20260101), Date(20260930)) == "Jan \xE2\x80\x93 Sep 2026");
    CHECK(periodText(Date(20260901), Date(20260930)) == "September 2026");
}

TEST_CASE("Saved reports: save, rename, duplicate, delete, undo; survive reopening") {
    auto path = (std::filesystem::temp_directory_path() / "tf_reports_saved.tfdb").string();
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(path + suffix, ec);
    }
    ReportSpec s = defaultReportSpec(ReportKind::Transactions);
    s.categories = {36, 46};
    s.groupBy = GroupBy::Month;
    {
        Ledger l(path);
        CommandStack cmds(l);
        CHECK(savedReports(l).empty());
        auto id = std::make_shared<Id>(kNoId);
        cmds.run(makeSaveReport("Food by month", s, id, 20260930));
        REQUIRE(*id != kNoId);
        CHECK(validateReportName(l, "food BY month") != "");
        CHECK(validateReportName(l, "food BY month", *id) == "");
        CHECK(suggestReportName(l, "Food by month") == "Food by month 2");
        auto saved = savedReport(l, *id);
        REQUIRE(saved);
        CHECK(saved->spec == s);
        // rename + undo
        auto renamed = *saved;
        renamed.name = "Groceries and dining";
        cmds.run(makeUpdateReport(*saved, renamed));
        CHECK(savedReport(l, *id)->name == "Groceries and dining");
        cmds.undo();
        CHECK(savedReport(l, *id)->name == "Food by month");
        // duplicate
        cmds.run(makeSaveReport(suggestReportName(l, "Food by month"), s));
        CHECK(savedReports(l).size() == 2);
        // delete + undo restores the same id and options
        cmds.run(makeDeleteReport(*saved));
        CHECK_FALSE(savedReport(l, *id));
        cmds.undo();
        auto back = savedReport(l, *id);
        REQUIRE(back);
        CHECK(back->spec == s);
        CHECK(back->name == "Food by month");
    }
    {
        Ledger l(path);  // reopened
        auto all = savedReports(l);
        REQUIRE(all.size() == 2);
        CHECK(all[0].name == "Food by month");
        CHECK(all[0].spec.groupBy == GroupBy::Month);
    }
}

TEST_CASE("Older books gain the saved reports table without other changes") {
    auto path = (std::filesystem::temp_directory_path() / "tf_reports_migrate.tfdb").string();
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(path + suffix, ec);
    }
    int64_t txns = 0;
    {
        Ledger l(path);
        Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
        Id ob = l.ensureAccount("Equity:Opening Balances", AccountType::Equity);
        Transaction t;
        t.date = Date(20260101);
        t.splits = {{0, 0, chk, Money(100000)}, {0, 0, ob, Money(-100000)}};
        l.addTransaction(t);
        l.db().exec("DROP TABLE saved_reports");
        txns = l.transactionCount();
    }
    Ledger l(path);
    CHECK(l.transactionCount() == txns);
    CHECK(savedReports(l).empty());
    CommandStack cmds(l);
    cmds.run(makeSaveReport("Balance", defaultReportSpec(ReportKind::BalanceSheet)));
    CHECK(savedReports(l).size() == 1);
}
