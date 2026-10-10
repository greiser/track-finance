// Lot editor (reassigning a sale's lots, holding periods, lot methods), split editing checks and
// the general journal.
#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

#include "AccountOps.h"
#include "Commands.h"
#include "Invest.h"
#include "Journal.h"

using namespace tf;

namespace {

constexpr int64_t Q(int64_t whole) { return whole * kQtyScale; }
constexpr int64_t P(int64_t cents) { return cents * (kPriceScale / 100); }

Id newAccount(Ledger& l, const char* name, AccountKind kind, Money opening, Date d = Date(20260101)) {
    NewAccountSpec s;
    s.name = name;
    s.type = AccountType::Asset;
    s.kind = kind;
    s.onBudget = kind != AccountKind::Investment;
    s.openingBalance = opening;
    s.openingDate = d;
    return createAccount(l, s);
}

Id aaplSec(Ledger& l) {
    Security s;
    s.symbol = "AAPL";
    return createSecurity(l, s);
}

InvTxn trade(Id acct, InvAction a, Id sec, int64_t qty, int64_t price, Date d, Money comm = Money()) {
    InvTxn t;
    t.accountId = acct;
    t.action = a;
    t.securityId = sec;
    t.qty = qty;
    t.price = price;
    t.commission = comm;
    t.date = d;
    return t;
}

// The hands-on scenario: 10 @150 on 10/01, 10 @170 on 10/03, sell 5 @180 on 10/07 (FIFO).
struct Book {
    Ledger l{":memory:"};
    Id brokerage = kNoId, aapl = kNoId, lot1 = kNoId, lot2 = kNoId, sale = kNoId, holding = kNoId;
    Book() {
        brokerage = newAccount(l, "Brokerage", AccountKind::Investment, Money(1000000), Date(20260930));
        aapl = aaplSec(l);
        lot1 = recordInvTxn(l, trade(brokerage, InvAction::Buy, aapl, Q(10), P(15000), Date(20261001)));
        lot2 = recordInvTxn(l, trade(brokerage, InvAction::Buy, aapl, Q(10), P(17000), Date(20261003)));
        sale = recordInvTxn(l, trade(brokerage, InvAction::Sell, aapl, Q(5), P(18000), Date(20261007)));
        holding = *findHoldingAccount(l, brokerage, aapl);
    }
    Money split(Id txn, Id account) {
        auto t = l.transaction(txn);
        Money m;
        for (auto& s : t->splits)
            if (s.accountId == account) m += s.amount;
        return m;
    }
};

}  // namespace

TEST_CASE("lots: FIFO sale, then reassigned to the second lot", "[lots]") {
    Book b;
    auto h = holdingLots(b.l, b.holding);
    REQUIRE(h.lots.size() == 2);
    CHECK(h.lots[0].qty == Q(5));
    CHECK(h.lots[0].remainingCost == Money(75000));
    CHECK(h.lots[1].qty == Q(10));
    CHECK(h.lots[1].remainingCost == Money(170000));
    CHECK(h.realized == Money(15000));
    REQUIRE(h.sales.size() == 1);
    CHECK(h.sales[0].method == LotMethod::FIFO);
    CHECK(h.lots[0].sales.size() == 1);
    CHECK(h.lots[0].sales[0].gain == Money(15000));
    CHECK_FALSE(h.lots[0].sales[0].longTerm);
    Money cashBefore = b.l.balance(b.brokerage, std::nullopt, false);

    auto pv = previewLotReassign(b.l, b.sale, {{b.lot2, Q(5)}}, LotMethod::Specific);
    REQUIRE(pv.ok());
    CHECK(pv.changed);
    CHECK(pv.gainBefore == Money(15000));
    CHECK(pv.gainAfter == Money(5000));
    CHECK(pv.basisAfter == Money(85000));
    REQUIRE(pv.available.size() == 2);
    CHECK(pv.available[0].qty == Q(10));
    // the preview writes nothing
    CHECK(holdingLots(b.l, b.holding).realized == Money(15000));

    auto cmd = makeSnapshot("Reassign lots", [&](Ledger& l) { reassignLots(l, b.sale, {{b.lot2, Q(5)}}, LotMethod::Specific); });
    CommandStack stack(b.l);
    stack.run(std::move(cmd));
    h = holdingLots(b.l, b.holding);
    CHECK(h.lots[0].qty == Q(10));
    CHECK(h.lots[0].remainingCost == Money(150000));
    CHECK(h.lots[1].qty == Q(5));
    CHECK(h.lots[1].remainingCost == Money(85000));
    CHECK(h.realized == Money(5000));
    CHECK(h.sales[0].specific);
    // the sale's splits: cash +900, holding -850, capital gains -50; cash unchanged
    CHECK(b.split(b.sale, b.brokerage) == Money(90000));
    CHECK(b.split(b.sale, b.holding) == Money(-85000));
    CHECK(b.split(b.sale, capitalGainsAccount(b.l)) == Money(-5000));
    CHECK(b.l.transaction(b.sale)->imbalance().isZero());
    CHECK(b.l.balance(b.brokerage, std::nullopt, false) == cashBefore);
    // stored with the sale
    auto stored = invTxn(b.l, b.sale, b.brokerage);
    REQUIRE(stored);
    REQUIRE(stored->picks.size() == 1);
    CHECK(stored->picks[0].lotTxnId == b.lot2);
    // the capital gains preview of the sale follows the picks
    CHECK(previewInvTxn(b.l, *stored).gain == Money(5000));

    stack.undo();
    h = holdingLots(b.l, b.holding);
    CHECK(h.realized == Money(15000));
    CHECK(h.lots[0].qty == Q(5));
    CHECK(b.split(b.sale, b.holding) == Money(-75000));
}

TEST_CASE("lots: reassigning refuses picks that do not add up or are not there", "[lots]") {
    Book b;
    CHECK_FALSE(previewLotReassign(b.l, b.sale, {{b.lot2, Q(4)}}, LotMethod::Specific).ok());
    CHECK_FALSE(previewLotReassign(b.l, b.sale, {{b.lot2, Q(11)}}, LotMethod::Specific).ok());
    CHECK_FALSE(previewLotReassign(b.l, b.sale, {}, LotMethod::Specific).ok());
    auto split = previewLotReassign(b.l, b.sale, {{b.lot1, Q(2)}, {b.lot2, Q(3)}}, LotMethod::Specific);
    REQUIRE(split.ok());
    // 2 x 150 + 3 x 170 = 810; proceeds 900
    CHECK(split.basisAfter == Money(81000));
    CHECK(split.gainAfter == Money(9000));
    CHECK_THROWS_AS(reassignLots(b.l, b.sale, {{b.lot2, Q(4)}}, LotMethod::Specific), std::invalid_argument);
    // a buy cannot be reassigned
    CHECK_FALSE(previewLotReassign(b.l, b.lot1, {}, LotMethod::FIFO).ok());
    // a later sale that needs the shares refuses a reassignment that would oversell it
    recordInvTxn(b.l, trade(b.brokerage, InvAction::Sell, b.aapl, Q(10), P(18000), Date(20261008), Money()));
    // now: FIFO took lot1 5 + 5, later sale 10 took lot1 5 + lot2 5 ... picks of lot2 only are fine
    CHECK(previewLotReassign(b.l, b.sale, {{b.lot2, Q(5)}}, LotMethod::Specific).ok());
}

TEST_CASE("lots: LIFO, highest and lowest cost selection", "[lots]") {
    Ledger l(":memory:");
    Id acct = newAccount(l, "Brokerage", AccountKind::Investment, Money(10000000));
    Id sec = aaplSec(l);
    Id a = recordInvTxn(l, trade(acct, InvAction::Buy, sec, Q(10), P(10000), Date(20260201)));  // 100
    Id b = recordInvTxn(l, trade(acct, InvAction::Buy, sec, Q(10), P(30000), Date(20260301)));  // 300
    Id c = recordInvTxn(l, trade(acct, InvAction::Buy, sec, Q(10), P(20000), Date(20260401)));  // 200
    Id h = *findHoldingAccount(l, acct, sec);

    SECTION("account default LIFO applies to new sales only") {
        Id early = recordInvTxn(l, trade(acct, InvAction::Sell, sec, Q(1), P(25000), Date(20260501)));
        setAccountLotMethod(l, acct, LotMethod::LIFO);
        CHECK(accountLotMethod(l, acct) == LotMethod::LIFO);
        Id s = recordInvTxn(l, trade(acct, InvAction::Sell, sec, Q(12), P(25000), Date(20260502)));
        auto lots = holdingLots(l, h);
        // the earlier sale stayed FIFO (lot a), the new one took c (10) then b (2)
        CHECK(lots.sale(early)->method == LotMethod::FIFO);
        CHECK(lots.lot(a)->qty == Q(9));
        CHECK(lots.lot(c)->qty == 0);
        CHECK(lots.lot(b)->qty == Q(8));
        CHECK(lots.sale(s)->method == LotMethod::LIFO);
        // 12 x 250 = 3000 - (2000 + 600) = 400
        CHECK(lots.sale(s)->gain == Money(40000));
    }
    SECTION("highest cost first") {
        auto t = trade(acct, InvAction::Sell, sec, Q(15), P(25000), Date(20260502));
        t.lotMethod = static_cast<int>(LotMethod::HighestCost);
        auto pv = previewInvTxn(l, t);
        REQUIRE(pv.ok());
        REQUIRE(pv.lotsUsed.size() == 2);
        CHECK(pv.lotsUsed[0].txnId == b);
        CHECK(pv.lotsUsed[1].txnId == c);
        CHECK(pv.lotsUsed[1].qty == Q(5));
        CHECK(pv.basis == Money(400000));  // 3000 + 1000
        CHECK(pv.lotMethod == LotMethod::HighestCost);
    }
    SECTION("lowest cost first, and reassigning a sale's method") {
        Id s = recordInvTxn(l, trade(acct, InvAction::Sell, sec, Q(15), P(25000), Date(20260502)));
        CHECK(holdingLots(l, h).sale(s)->basis == Money(250000));  // FIFO: a 10 x 100 + b 5 x 300
        reassignLots(l, s, {}, LotMethod::LowestCost);              // a 10 x 100 + c 5 x 200
        auto lots = holdingLots(l, h);
        CHECK(lots.sale(s)->basis == Money(200000));
        CHECK(lots.sale(s)->gain == Money(375000 - 200000));
        CHECK(lots.lot(c)->qty == Q(5));
        CHECK(lots.lot(b)->qty == Q(10));
        reassignLots(l, s, {}, LotMethod::HighestCost);  // b 10 x 300 + c 5 x 200
        CHECK(holdingLots(l, h).sale(s)->basis == Money(400000));
        CHECK(l.transaction(s)->imbalance().isZero());
    }
    SECTION("editing a sale keeps its hand-picked lots while the shares match") {
        Id s = recordInvTxn(l, trade(acct, InvAction::Sell, sec, Q(5), P(25000), Date(20260502)));
        reassignLots(l, s, {{c, Q(5)}}, LotMethod::Specific);
        auto edit = trade(acct, InvAction::Sell, sec, Q(5), P(26000), Date(20260502));
        edit.txnId = s;
        editInvTxn(l, edit);
        auto lots = holdingLots(l, h);
        CHECK(lots.lot(c)->qty == Q(5));
        CHECK(lots.sale(s)->gain == Money(130000 - 100000));
    }
}

TEST_CASE("lots: holding period", "[lots]") {
    CHECK(longTermFrom(Date(20261001)) == Date(20271002));
    CHECK_FALSE(isLongTerm(Date(20261001), Date(20271001)));
    CHECK(isLongTerm(Date(20261001), Date(20271002)));
    CHECK(longTermFrom(Date(20240229)) == Date(20250301));
    CHECK_FALSE(isLongTerm(Date(20261001), Date(20261007)));

    Ledger l(":memory:");
    Id acct = newAccount(l, "Brokerage", AccountKind::Investment, Money(10000000), Date(20240101));
    Id sec = aaplSec(l);
    Id old = recordInvTxn(l, trade(acct, InvAction::Buy, sec, Q(10), P(10000), Date(20240315)));
    Id young = recordInvTxn(l, trade(acct, InvAction::Buy, sec, Q(10), P(12000), Date(20250301)));
    Id s = recordInvTxn(l, trade(acct, InvAction::Sell, sec, Q(15), P(15000), Date(20250320)));
    auto h = holdingLots(l, *findHoldingAccount(l, acct, sec));
    REQUIRE(h.lot(old)->sales.size() == 1);
    CHECK(h.lot(old)->sales[0].longTerm);
    CHECK_FALSE(h.lot(young)->sales[0].longTerm);
    CHECK(h.lot(young)->longTermDate == Date(20260302));
    CHECK(h.realizedLong == Money(50000));   // 10 x (150 - 100)
    CHECK(h.realizedShort == Money(15000));  // 5 x (150 - 120)
    CHECK(h.sale(s)->gain == Money(65000));
}

TEST_CASE("lots: picks round-trip as text", "[lots]") {
    std::vector<LotPick> p{{12, Q(5)}, {40, 12345}};
    CHECK(parseLotPicks(formatLotPicks(p)) == p);
    CHECK(parseLotPicks("").empty());
    CHECK(parseLotPicks("x:1,5:").empty());
}

TEST_CASE("split editing: balance checks", "[splits]") {
    Ledger l(":memory:");
    Id chk = newAccount(l, "Checking", AccountKind::Bank, Money(2000000));
    Id salary = l.ensureAccount("Income:Salary", AccountType::Income);
    Id tax = l.ensureAccount("Expenses:Taxes:Federal", AccountType::Expense);
    Id ben = l.ensureAccount("Expenses:Benefits", AccountType::Expense);
    auto line = [](Id a, int64_t cents) {
        Split s;
        s.accountId = a;
        s.amount = Money(cents);
        return s;
    };
    std::vector<Split> pay{line(chk, 200000), line(salary, -260000), line(tax, 45000), line(ben, 15000)};
    auto c = checkSplits(l, pay);
    CHECK(c.ok());
    CHECK(c.balanced());
    CHECK(c.debits == Money(260000));
    CHECK(c.credits == Money(260000));
    CHECK(c.lines == 4);

    pay[3].amount = Money(10000);
    c = checkSplits(l, pay);
    CHECK_FALSE(c.ok());
    CHECK(c.imbalance == Money(-5000));
    // explicit balancing to a chosen account: an existing line is adjusted
    auto fixed = pay;
    balanceSplits(fixed, ben);
    CHECK(fixed.size() == 4);
    CHECK(fixed[3].amount == Money(15000));
    CHECK(checkSplits(l, fixed).ok());
    // ... or a new line added
    Id misc = l.ensureAccount("Expenses:Misc", AccountType::Expense);
    fixed = pay;
    balanceSplits(fixed, misc, "rounding");
    REQUIRE(fixed.size() == 5);
    CHECK(fixed[4].amount == Money(5000));
    CHECK(fixed[4].memo == "rounding");
    CHECK(checkSplits(l, fixed).ok());

    std::vector<Split> noAcct{line(chk, -1000), line(kNoId, 1000)};
    c = checkSplits(l, noAcct);
    CHECK_FALSE(c.ok());
    CHECK(c.errorLine == 1);
    std::vector<Split> one{line(chk, 0), line(kNoId, 0)};
    CHECK_FALSE(checkSplits(l, one).ok());
    std::vector<Split> withBlank{line(chk, -1000), line(tax, 1000), line(kNoId, 0), line(ben, 0)};
    CHECK(checkSplits(l, withBlank).ok());
    CHECK(cleanSplits(withBlank).size() == 2);

    // a saved split transaction sums to zero
    Transaction t;
    t.date = Date(20261015);
    t.payee = "Northwind";
    t.splits = cleanSplits({line(chk, 200000), line(salary, -260000), line(tax, 45000), line(ben, 15000)});
    l.addTransaction(t);
    CHECK(l.transaction(t.id)->imbalance().isZero());
    CHECK(l.transaction(t.id)->splits.size() == 4);
}

TEST_CASE("general journal: debits equal credits, filters", "[journal]") {
    Book b;
    Id chk = newAccount(b.l, "Checking", AccountKind::Bank, Money(2000000), Date(20260930));
    Transaction xfer;
    xfer.date = Date(20261002);
    xfer.payee = "Transfer to Brokerage";
    Split s1, s2;
    s1.accountId = chk;
    s1.amount = Money(-50000);
    s2.accountId = b.brokerage;
    s2.amount = Money(50000);
    xfer.splits = {s1, s2};
    b.l.addTransaction(xfer);

    JournalSpec oct;
    oct.from = Date(20261001);
    oct.to = Date(20261031);
    auto j = generalJournal(b.l, oct);
    CHECK(j.balanced());
    REQUIRE(j.entries.size() == 4);
    CHECK(j.entries[0].date == Date(20261001));
    // SQL: the sum of positive split amounts in October
    auto st = b.l.db().prepare(
        "SELECT SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.amount>0 AND t.date BETWEEN 20261001 AND 20261031");
    REQUIRE(st.step());
    CHECK(j.debits == Money(st.i64(0)));
    CHECK(j.credits == j.debits);
    // debits first in every entry
    for (auto& e : j.entries) {
        bool credit = false;
        for (auto& ln : e.lines) {
            if (!ln.credit.isZero()) credit = true;
            else CHECK_FALSE(credit);
        }
    }
    // the sale: cash 900 Dr, holding 750 Cr, gains 150 Cr
    auto& sale = j.entries[3];
    CHECK(sale.txnId == b.sale);
    CHECK(sale.total == Money(90000));
    REQUIRE(sale.lines.size() == 3);
    CHECK(sale.lines[0].debit == Money(90000));

    JournalSpec onlyChk = oct;
    onlyChk.accounts = {chk};
    j = generalJournal(b.l, onlyChk);
    REQUIRE(j.entries.size() == 1);
    CHECK(j.entries[0].lines.size() == 2);
    CHECK(j.balanced());
    CHECK(j.debits == Money(50000));

    JournalSpec assets = oct;  // the Assets root takes in its sub-accounts
    assets.accounts = {b.l.findAccount("Assets")->id};
    CHECK(generalJournal(b.l, assets).entries.size() == 4);

    JournalSpec text = oct;
    text.text = "transfer";
    CHECK(generalJournal(b.l, text).entries.size() == 1);
}
