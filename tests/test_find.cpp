#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>

#include "Commands.h"
#include "Find.h"
#include "Fixture.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

std::string tempBook(const std::string& name) {
    auto p = std::filesystem::temp_directory_path() / ("tf_find_" + name + ".tfdb");
    std::error_code ec;
    for (auto ext : {"", "-wal", "-shm"}) std::filesystem::remove(p.string() + ext, ec);
    return p.string();
}

// The fixture book, opened from a fresh file.
std::unique_ptr<Ledger> fixture() {
    auto path = tempBook("fixture");
    buildFixture(path, kData);
    auto l = std::make_unique<Ledger>(":memory:");
    Db src(path);
    l->db().restoreFrom(src);
    l->upgradeAndReload();
    return l;
}

// Independent SQL: register rows (txn, asset/liability account) = sum of that account's splits.
struct Expect {
    int count = 0;
    int64_t net = 0;
};
Expect sql(const Ledger& l, const std::string& where) {
    std::string q =
        "SELECT COUNT(*), COALESCE(SUM(amt),0) FROM (SELECT t.id, s.account_id, SUM(s.amount) AS amt, MIN(s.state) AS st, t.date AS d, "
        "COALESCE(p.name,'') AS payee, t.memo AS memo FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "LEFT JOIN payees p ON p.id=t.payee_id JOIN accounts a ON a.id=s.account_id WHERE a.type IN (0,1) "
        "GROUP BY t.id, s.account_id) WHERE " + where;
    auto st = l.db().prepare(q);
    st.step();
    return {st.i32(0), st.i64(1)};
}

Id acct(const Ledger& l, const char* name) {
    auto a = l.findAccount(name);
    REQUIRE(a);
    return a->id;
}

const Date kToday(20260930);

}  // namespace

TEST_CASE("Find: text, amount range and year across all accounts matches SQL") {
    auto l = fixture();
    FindSpec s;
    auto& c = s.current();
    c.text = "insurance";
    c.inCategory = false;  // payee or memo
    c.amountOp = AmountOp::Between;
    c.amountA = Money(1000);
    c.amountB = Money(20000);
    c.datePreset = DatePreset::YearToDate;
    auto r = runFind(*l, s, kToday);
    auto e = sql(*l, "(lower(payee) LIKE '%insurance%' OR lower(memo) LIKE '%insurance%' OR EXISTS(SELECT 1 FROM splits x WHERE x.txn_id=id "
                     "AND lower(x.memo) LIKE '%insurance%')) AND abs(amt) BETWEEN 1000 AND 20000 AND d BETWEEN 20260101 AND 20260930");
    CHECK(static_cast<int>(r.hits.size()) == e.count);
    CHECK(r.net.cents == e.net);
    CHECK(r.hits.size() == 9);              // Lemonade Insurance, monthly
    CHECK(r.net == Money(-12600));
    CHECK(r.out == Money(12600));
    CHECK(r.in.isZero());
    // newest first
    CHECK(r.hits.front().date == Date(20260903));
    CHECK(r.hits.back().date == Date(20260103));

    // with category names too, Geico (Auto:Insurance) joins; paychecks (Health:Insurance line) are
    // far outside 10..200 as whole deposits
    c.inCategory = true;
    auto r2 = runFind(*l, s, kToday);
    CHECK(r2.hits.size() == 18);
    CHECK(r2.net == Money(-12600 - 9 * 14250));
}

TEST_CASE("Find: match all vs match any; accounts are OR within") {
    auto l = fixture();
    Id chk = acct(*l, "Assets:Checking"), card = acct(*l, "Liabilities:Credit Card");
    FindSpec s;
    auto& c = s.current();
    c.uncleared = true;
    c.amountOp = AmountOp::Greater;
    c.amountA = Money(10000);
    c.accounts = {chk, card};
    auto all = runFind(*l, s, kToday);
    auto e = sql(*l, "st='n' AND abs(amt) > 10000 AND account_id IN (" + std::to_string(chk) + "," + std::to_string(card) + ")");
    CHECK(static_cast<int>(all.hits.size()) == e.count);
    CHECK(all.net.cents == e.net);
    CHECK(all.hits.size() == 16);

    c.matchAny = true;
    auto any = runFind(*l, s, kToday);
    auto e2 = sql(*l, "st='n' OR abs(amt) > 10000 OR account_id IN (" + std::to_string(chk) + "," + std::to_string(card) + ")");
    CHECK(static_cast<int>(any.hits.size()) == e2.count);
    CHECK(any.net.cents == e2.net);
    CHECK(any.hits.size() > all.hits.size());
}

TEST_CASE("Find: amount operators, absolute and signed") {
    auto l = fixture();
    FindSpec s;
    auto& c = s.current();
    c.amountOp = AmountOp::Equal;
    c.amountA = Money(1400);
    CHECK(runFind(*l, s, kToday).hits.size() == static_cast<size_t>(sql(*l, "abs(amt)=1400").count));
    c.amountSigned = true;
    CHECK(runFind(*l, s, kToday).hits.empty());  // they are payments: -14.00
    c.amountA = Money(-1400);
    CHECK(runFind(*l, s, kToday).hits.size() == static_cast<size_t>(sql(*l, "amt=-1400").count));

    c.amountOp = AmountOp::Less;
    c.amountA = Money(-100000);  // money out over 1,000.00
    CHECK(static_cast<int>(runFind(*l, s, kToday).hits.size()) == sql(*l, "amt < -100000").count);
    c.amountOp = AmountOp::Greater;
    c.amountA = Money(300000);  // deposits over 3,000.00
    auto big = runFind(*l, s, kToday);
    CHECK(static_cast<int>(big.hits.size()) == sql(*l, "amt > 300000").count);
    for (auto& h : big.hits) CHECK(h.amount.cents > 300000);

    c.amountSigned = false;
    c.amountOp = AmountOp::Between;
    c.amountA = Money(20000);  // reversed bounds are fine
    c.amountB = Money(5000);
    CHECK(static_cast<int>(runFind(*l, s, kToday).hits.size()) == sql(*l, "abs(amt) BETWEEN 5000 AND 20000").count);
}

TEST_CASE("Find: date presets resolve against today") {
    FindCriteria c;
    c.datePreset = DatePreset::ThisMonth;
    CHECK(resolveDates(c, Date(20260930)) == std::make_pair(Date(20260901), Date(20260930)));
    c.datePreset = DatePreset::LastMonth;
    CHECK(resolveDates(c, Date(20260115)) == std::make_pair(Date(20251201), Date(20251231)));
    c.datePreset = DatePreset::YearToDate;
    CHECK(resolveDates(c, Date(20261009)) == std::make_pair(Date(20260101), Date(20261009)));
    c.datePreset = DatePreset::LastYear;
    CHECK(resolveDates(c, Date(20261009)) == std::make_pair(Date(20250101), Date(20251231)));
    c.datePreset = DatePreset::Last12Months;
    CHECK(resolveDates(c, Date(20260930)) == std::make_pair(Date(20251001), Date(20260930)));
    c.datePreset = DatePreset::Custom;
    c.from = Date(20260301);
    CHECK(resolveDates(c, Date(20260930)) == std::make_pair(Date(20260301), Date(99991231)));

    auto l = fixture();
    FindSpec s;
    s.current().datePreset = DatePreset::LastMonth;
    auto r = runFind(*l, s, Date(20260930));
    CHECK(static_cast<int>(r.hits.size()) == sql(*l, "d BETWEEN 20260801 AND 20260831").count);
}

TEST_CASE("Find: categories match split lines, with subcategories") {
    auto l = fixture();
    Id healthIns = acct(*l, "Expenses:Health:Insurance");
    Id health = acct(*l, "Expenses:Health");
    FindSpec s;
    auto& c = s.current();
    c.categories = {healthIns};
    auto r = runFind(*l, s, kToday);
    // every paycheck carries a Health:Insurance line; the row shows only that line
    auto st = l->db().prepare("SELECT COUNT(*), SUM(amount) FROM splits WHERE account_id=?");
    st.bind(1, healthIns);
    st.step();
    CHECK(static_cast<int>(r.hits.size()) == st.i32(0));
    CHECK(r.net.cents == -st.i64(1));
    for (auto& h : r.hits) {
        CHECK(h.partial);
        CHECK(h.categoryId == healthIns);
        CHECK(h.amount == Money(-18640));
        CHECK(h.fullAmount.cents > 300000);
    }
    // amount tests the matching lines, not the whole deposit
    c.amountOp = AmountOp::Between;
    c.amountA = Money(1000);
    c.amountB = Money(20000);
    CHECK(runFind(*l, s, kToday).hits.size() == r.hits.size());

    // the parent includes its subcategories; without them it matches only direct postings
    c.amountOp = AmountOp::Any;
    c.categories = {health};
    auto withSub = runFind(*l, s, kToday);
    CHECK(withSub.hits.size() > r.hits.size());
    c.includeSubcategories = false;
    CHECK(runFind(*l, s, kToday).hits.empty());

    // text reaches split memos too
    FindSpec t;
    t.current().text = "medical/dental";
    t.current().inPayee = false;
    t.current().inCategory = false;
    CHECK(runFind(*l, t, kToday).hits.size() == r.hits.size());
}

TEST_CASE("Find: words, phrases, status and kinds") {
    auto l = fixture();
    FindSpec s;
    auto& c = s.current();
    c.text = "lemonade insurance";  // both words, anywhere
    CHECK(runFind(*l, s, kToday).hits.size() == 9);
    c.text = "\"insurance lemonade\"";  // a phrase that does not occur
    CHECK(runFind(*l, s, kToday).hits.empty());
    c.text = "LEMONADE";
    c.reconciled = true;
    CHECK(runFind(*l, s, kToday).hits.size() == 8);  // September is not reconciled yet
    c.reconciled = false;
    c.uncleared = true;
    CHECK(runFind(*l, s, kToday).hits.size() == 1);

    FindSpec k;
    k.current().kindTransfer = true;
    auto tr = runFind(*l, k, kToday);
    CHECK(!tr.hits.empty());
    CHECK(tr.net.isZero());  // both sides of every transfer
    for (auto& h : tr.hits) CHECK(h.transfer);
    k.current().kindTransfer = false;
    k.current().kindSplit = true;
    for (auto& h : runFind(*l, k, kToday).hits) CHECK(h.splitCount > 2);
    k.current().kindSplit = false;
    k.current().kindInvestment = true;
    auto inv = runFind(*l, k, kToday);
    CHECK(!inv.hits.empty());
    for (auto& h : inv.hits) CHECK(h.investment);

    // nothing active: every register row
    FindSpec none;
    CHECK(static_cast<int>(runFind(*l, none, kToday).hits.size()) == sql(*l, "1=1").count);
}

TEST_CASE("Find: refine narrows within the previous results") {
    auto l = fixture();
    FindSpec s;
    s.current().text = "insurance";
    s.current().inCategory = false;
    CHECK(runFind(*l, s, kToday).hits.size() == 9);
    s.stages.emplace_back();
    s.current().datePreset = DatePreset::Custom;
    s.current().from = Date(20260701);
    auto r = runFind(*l, s, kToday);
    CHECK(r.hits.size() == 3);
    // a refine stage in match-any mode still only narrows
    s.current().matchAny = true;
    s.current().text = "geico";
    CHECK(runFind(*l, s, kToday).hits.size() == 3);
}

TEST_CASE("Find: amount input parsing") {
    auto p = parseAmountInput("10..200");
    REQUIRE(p);
    CHECK(p->op == AmountOp::Between);
    CHECK(p->a == Money(1000));
    CHECK(p->b == Money(20000));
    CHECK(parseAmountInput("200-10")->op == AmountOp::Between);
    CHECK(parseAmountInput("200-10")->a == Money(1000));
    CHECK(parseAmountInput("10 to 200")->b == Money(20000));
    CHECK(parseAmountInput(">100")->op == AmountOp::Greater);
    CHECK(parseAmountInput(">= 100")->a == Money(9999));
    CHECK(parseAmountInput("<50")->op == AmountOp::Less);
    CHECK(parseAmountInput("=14")->op == AmountOp::Equal);
    CHECK(parseAmountInput("14.00")->a == Money(1400));
    CHECK(parseAmountInput("-25")->a == Money(-2500));
    CHECK(parseAmountInput("")->op == AmountOp::Any);
    CHECK_FALSE(parseAmountInput("abc"));
}

TEST_CASE("Find: specs round-trip through text") {
    FindSpec s;
    auto& c = s.current();
    c.text = "a=b %20 \"x y\"\nline";
    c.inNum = false;
    c.amountOp = AmountOp::Between;
    c.amountA = Money(-500);
    c.amountB = Money(123456);
    c.amountSigned = true;
    c.datePreset = DatePreset::Custom;
    c.from = Date(20260101);
    c.to = Date(20261231);
    c.accounts = {6, 8};
    c.categories = {30};
    c.includeSubcategories = false;
    c.uncleared = c.reconciled = true;
    c.kindSplit = true;
    c.matchAny = true;
    s.stages.emplace_back();
    s.current().datePreset = DatePreset::LastYear;
    auto text = serializeSpec(s);
    auto back = parseSpec(text);
    REQUIRE(back);
    CHECK(*back == s);
    CHECK_FALSE(parseSpec("garbage"));
    // a crafted book: impossible dates are dropped, stages and text are bounded
    auto bad = parseSpec("v=1\nfrom=20261399\nto=-5\ndate=99\namt_op=42\nattach=7\n");
    REQUIRE(bad);
    CHECK_FALSE(bad->current().from.valid());
    CHECK_FALSE(bad->current().to.valid());
    CHECK(bad->current().amountOp == AmountOp::Any);
    CHECK(bad->current().attachments == 0);
    std::string many = "v=1\n";
    for (int i = 0; i < 1000; ++i) many += "--\n";
    CHECK_FALSE(parseSpec(many));
    auto longText = parseSpec("v=1\ntext=" + std::string(5000, 'x') + "\n");
    REQUIRE(longText);
    CHECK(longText->current().text.size() <= 1000);
}

TEST_CASE("Saved searches persist, re-run live, and are undoable") {
    auto path = tempBook("saved");
    buildFixture(path, kData);
    FindSpec s;
    s.current().text = "insurance";
    s.current().inCategory = false;
    s.current().amountOp = AmountOp::Between;
    s.current().amountA = Money(1000);
    s.current().amountB = Money(20000);
    s.current().datePreset = DatePreset::YearToDate;
    {
        Ledger l(path);
        CommandStack cs(l);
        CHECK(savedSearches(l).empty());
        auto id = std::make_shared<Id>(kNoId);
        cs.run(makeSaveSearch("Insurance 2026", s, id));
        CHECK(*id != kNoId);
        CHECK(validateSearchName(l, "insurance 2026") != "");
        CHECK(validateSearchName(l, "insurance 2026", *id) == "");
        CHECK(validateSearchName(l, "  ") != "");
        cs.undo();
        CHECK(savedSearches(l).empty());
        cs.redo();
        REQUIRE(savedSearches(l).size() == 1);
        CHECK(savedSearches(l)[0].id == *id);
        auto before = savedSearches(l)[0];
        auto after = before;
        after.name = "Insurance";
        cs.run(makeUpdateSearch(before, after));
        CHECK(savedSearches(l)[0].name == "Insurance");
        cs.undo();
        CHECK(savedSearches(l)[0].name == "Insurance 2026");
        cs.run(makeDeleteSearch(savedSearches(l)[0]));
        CHECK(savedSearches(l).empty());
        cs.undo();
        CHECK(savedSearches(l).size() == 1);
        CHECK(savedSearches(l)[0].id == *id);
    }
    // reopen: the search is there and gives the same live answer
    {
        Ledger l(path);
        auto all = savedSearches(l);
        REQUIRE(all.size() == 1);
        CHECK(all[0].name == "Insurance 2026");
        CHECK(all[0].spec == s);
        auto r = runFind(l, all[0].spec, kToday);
        CHECK(r.hits.size() == 9);
        CHECK(r.net == Money(-12600));
        // live: a new matching transaction shows up when the search runs again
        Transaction t;
        t.date = Date(20260915);
        t.payee = "Lemonade Insurance";
        t.splits = {{0, 0, l.findAccount("Assets:Checking")->id, Money(-1400)},
                    {0, 0, l.findAccount("Expenses:Housing:Renters Insurance")->id, Money(1400)}};
        l.addTransaction(t);
        CHECK(runFind(l, all[0].spec, kToday).hits.size() == 10);
    }
}

TEST_CASE("Saved searches: an older book gains the table when opened") {
    auto path = tempBook("old");
    buildFixture(path, kData);
    int64_t balBefore = 0;
    int txBefore = 0;
    {
        Ledger l(path);
        l.db().exec("DROP TABLE saved_searches");  // as a book made before Find existed
        balBefore = l.balance(l.findAccount("Assets:Checking")->id).cents;
        txBefore = l.transactionCount();
    }
    {
        Db raw(path);
        auto st = raw.prepare("SELECT COUNT(*) FROM sqlite_master WHERE name='saved_searches'");
        st.step();
        CHECK(st.i32(0) == 0);
    }
    Ledger l(path);
    CHECK(savedSearches(l).empty());
    CHECK(l.transactionCount() == txBefore);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id).cents == balBefore);
    FindSpec s;
    s.current().text = "geico";
    insertSearch(l, SavedSearch{kNoId, "Car insurance", s, 0});
    CHECK(savedSearches(l).size() == 1);
}

TEST_CASE("Bulk recategorize, mark cleared and delete from results, undoable") {
    auto l = fixture();
    CommandStack cs(*l);
    Id chk = acct(*l, "Assets:Checking");
    Id renters = acct(*l, "Expenses:Housing:Renters Insurance");
    Id gifts = acct(*l, "Expenses:Gifts");
    FindSpec s;
    s.current().text = "lemonade";
    auto r = runFind(*l, s, kToday);
    REQUIRE(r.hits.size() == 9);
    std::vector<RowRef> two{{r.hits[0].txnId, r.hits[0].accountId}, {r.hits[1].txnId, r.hits[1].accountId}};
    Money chkBefore = l->balance(chk);
    BulkOutcome out;
    cs.run(makeSnapshot("Recategorize 2", [&](Ledger& L) { out = recategorize(L, two, gifts); }));
    CHECK(out.changed == 2);
    CHECK(l->transaction(two[0].txnId)->amountFor(gifts) == Money(1400));
    CHECK(l->balance(chk) == chkBefore);
    FindSpec g;
    g.current().categories = {renters};
    CHECK(runFind(*l, g, kToday).hits.size() == 7);
    cs.undo();
    CHECK(runFind(*l, g, kToday).hits.size() == 9);
    CHECK(l->transaction(two[0].txnId)->amountFor(renters) == Money(1400));

    // a split transaction is skipped, not half-changed
    FindSpec pay;
    pay.current().text = "northwind";
    auto p = runFind(*l, pay, kToday);
    REQUIRE(!p.hits.empty());
    BulkOutcome o2 = recategorize(*l, {{p.hits[0].txnId, p.hits[0].accountId}}, gifts);
    CHECK(o2.changed == 0);
    CHECK(o2.skipped == 1);

    // mark cleared: the uncleared September payment
    FindSpec un;
    un.current().text = "lemonade";
    un.current().uncleared = true;
    auto u = runFind(*l, un, kToday);
    REQUIRE(u.hits.size() == 1);
    cs.run(makeSnapshot("Mark cleared", [&](Ledger& L) { markCleared(L, {{u.hits[0].txnId, u.hits[0].accountId}}); }));
    CHECK(runFind(*l, un, kToday).hits.empty());
    cs.undo();
    CHECK(runFind(*l, un, kToday).hits.size() == 1);

    // delete
    int n = l->transactionCount();
    cs.run(makeSnapshot("Delete", [&](Ledger& L) { deleteRows(L, two); }));
    CHECK(l->transactionCount() == n - 2);
    CHECK(l->balance(chk) == chkBefore + Money(2800));
    cs.undo();
    CHECK(l->transactionCount() == n);
    CHECK(l->balance(chk) == chkBefore);
}

TEST_CASE("Find is fast on 10,000 transactions") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset, AccountKind::Bank);
    Id card = l.ensureAccount("Liabilities:Card", AccountType::Liability, AccountKind::CreditCard);
    std::vector<Id> cats;
    for (int i = 0; i < 40; ++i) cats.push_back(l.ensureAccount("Expenses:Group" + std::to_string(i % 8) + ":Cat" + std::to_string(i), AccountType::Expense));
    {
        DbTxn tx(l.db());
        for (int i = 0; i < 10000; ++i) {
            Transaction t;
            t.date = Date(20250101).addDays(i % 600);
            t.payee = "Payee " + std::to_string(i % 350) + (i % 97 == 0 ? " Insurance" : "");
            t.memo = i % 13 == 0 ? "note " + std::to_string(i) : "";
            Id from = i % 3 == 0 ? card : chk;
            Money amt(100 + (i * 37) % 50000);
            if (i % 10 == 0) {
                t.splits = {{0, 0, from, -amt - amt}, {0, 0, cats[i % 40], amt}, {0, 0, cats[(i + 7) % 40], amt}};
            } else {
                t.splits = {{0, 0, from, -amt}, {0, 0, cats[i % 40], amt}};
            }
            l.addTransaction(t);
        }
        tx.commit();
    }
    FindSpec s;
    auto& c = s.current();
    c.text = "insurance";
    c.amountOp = AmountOp::Between;
    c.amountA = Money(1000);
    c.amountB = Money(20000);
    c.datePreset = DatePreset::Last12Months;
    auto t0 = std::chrono::steady_clock::now();
    FindIndex ix;
    ix.build(l);
    auto t1 = std::chrono::steady_clock::now();
    FindResult r;
    for (int k = 0; k < 10; ++k) r = ix.run(s, Date(20260630));
    auto t2 = std::chrono::steady_clock::now();
    CHECK(ix.rowCount() == 10000);
    CHECK(!r.hits.empty());
    double buildMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double queryMs = std::chrono::duration<double, std::milli>(t2 - t1).count() / 10;
    INFO("build " << buildMs << " ms, query " << queryMs << " ms");
    CHECK(buildMs < 1500);
    CHECK(queryMs < 100);
    // an empty search (all 10,000 rows) is fast too
    auto t3 = std::chrono::steady_clock::now();
    auto all = ix.run(FindSpec{}, Date(20260630));
    CHECK(all.hits.size() == 10000);
    CHECK(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t3).count() < 200);
}
