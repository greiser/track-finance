#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <stdexcept>

#include "AccountOps.h"
#include "BalanceSheet.h"
#include "Commands.h"
#include "Fixture.h"
#include "ImportLimits.h"
#include "Invest.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

constexpr int64_t Q(int64_t whole) { return whole * kQtyScale; }
constexpr int64_t P(int64_t cents) { return cents * (kPriceScale / 100); }  // price from cents

Id brokerage(Ledger& l, Money cash = Money(1000000), Date d = Date(20260101)) {
    NewAccountSpec s;
    s.name = "Brokerage";
    s.type = AccountType::Asset;
    s.kind = AccountKind::Investment;
    s.onBudget = false;
    s.openingBalance = cash;
    s.openingDate = d;
    return createAccount(l, s);
}

Id sec(Ledger& l, const std::string& sym, SecurityType t = SecurityType::Stock) {
    if (auto s = findSecurity(l, sym)) return s->id;
    Security s;
    s.symbol = sym;
    s.type = t;
    return createSecurity(l, s);
}

InvTxn buy(Id acct, Id security, int64_t qty, int64_t price, Money comm, Date d) {
    InvTxn t;
    t.accountId = acct;
    t.action = InvAction::Buy;
    t.securityId = security;
    t.qty = qty;
    t.price = price;
    t.commission = comm;
    t.date = d;
    return t;
}
InvTxn sell(Id acct, Id security, int64_t qty, int64_t price, Money comm, Date d) {
    InvTxn t = buy(acct, security, qty, price, comm, d);
    t.action = InvAction::Sell;
    return t;
}
InvTxn cashAction(Id acct, InvAction a, Money amt, Date d, Id security = kNoId, Id other = kNoId) {
    InvTxn t;
    t.accountId = acct;
    t.action = a;
    t.amount = amt;
    t.date = d;
    t.securityId = security;
    t.otherAccountId = other;
    return t;
}

// Every transaction balances and the whole book sums to zero, in currency.
void checkBooksBalance(Ledger& l) {
    auto st = l.db().prepare("SELECT COALESCE(SUM(amount),0) FROM splits");
    st.step();
    CHECK(st.i64(0) == 0);
    auto per = l.db().prepare("SELECT COUNT(*) FROM (SELECT txn_id FROM splits GROUP BY txn_id HAVING SUM(amount)<>0)");
    per.step();
    CHECK(per.i64(0) == 0);
}

const HoldingInfo* holding(const Portfolio& p, const std::string& sym) {
    for (auto& h : p.holdings)
        if (h.security.symbol == sym) return &h;
    return nullptr;
}

// The reference task: Brokerage with 10,000.00 cash; buy 10 AAPL at 150.00 + 4.95 on 10/01,
// 20 VTI at 220.00 on 10/02; AAPL price 175.00 on 10/05; 30.00 VTI dividend; sell 5 AAPL at
// 180.00 on 10/07.
struct Reference {
    Ledger l{":memory:"};
    Id acct, aapl, vti, buyAapl, buyVti, div, sale;
    Reference() {
        acct = brokerage(l);
        aapl = sec(l, "AAPL");
        vti = sec(l, "VTI", SecurityType::ETF);
        buyAapl = recordInvTxn(l, buy(acct, aapl, Q(10), P(15000), Money(495), Date(20261001)));
        buyVti = recordInvTxn(l, buy(acct, vti, Q(20), P(22000), Money(), Date(20261002)));
        setPrice(l, aapl, Date(20261005), P(17500));
        div = recordInvTxn(l, cashAction(acct, InvAction::Dividend, Money(3000), Date(20261006), vti));
        sale = recordInvTxn(l, sell(acct, aapl, Q(5), P(18000), Money(), Date(20261007)));
    }
};

}  // namespace

TEST_CASE("Fixed-point shares and prices") {
    CHECK(valueOf(Q(10), P(15000)) == Money(150000));
    CHECK(valueOf(1364, P(22000)) == Money(3001));                  // 0.1364 x 220.00 = 30.008
    CHECK(valueOf(Q(3), 1234567) == Money(37037));                  // 3 x 123.4567 = 370.3701
    CHECK(priceOf(Money(150495), Q(10)) == 1504950);                // 150.495 a share
    CHECK(mulDivRound(150495, 5, 10) == 75248);                     // 752.475 rounds half away
    CHECK(mulDivRound(-150495, 5, 10) == -75248);
    CHECK(mulDivRound(4000000000000000000LL, 10, 20) == 2000000000000000000LL);  // 128-bit intermediate
    CHECK(formatQty(Q(10)) == "10");
    CHECK(formatQty(1650) == "0.165");
    CHECK(formatQty(Q(1250) + 5000) == "1,250.5");
    CHECK(formatPrice(P(15000)) == "150.00");
    CHECK(formatPrice(1504950) == "150.495");
    CHECK(parseQty("10") == Q(10));
    CHECK(parseQty("1,250.5") == Q(1250) + 5000);
    CHECK(parseQty("0.16505") == 1651);
    // typed values have the import ceilings (1 billion shares, 10 million a share)
    CHECK(parseQty("1,000,000,000") == kMaxImportQty);
    CHECK_FALSE(parseQty("1,000,000,001"));
    CHECK(parsePrice("10000000") == kMaxImportPrice);
    CHECK_FALSE(parsePrice("10000000.01"));
    CHECK(parsePrice("$150") == P(15000));
    CHECK_FALSE(parseQty("abc").has_value());
    CHECK_FALSE(parseQty("1.2.3").has_value());
}

TEST_CASE("Securities: create with a known name, validate, rename follows the holding account") {
    Ledger l(":memory:");
    Security s;
    s.symbol = "aapl";
    Id id = createSecurity(l, s);
    auto got = security(l, id);
    REQUIRE(got);
    CHECK(got->symbol == "AAPL");
    CHECK(got->name == "Apple Inc.");  // offline lookup
    CHECK(lookupTicker("vti")->type == SecurityType::ETF);
    CHECK_THROWS_AS(createSecurity(l, s), std::invalid_argument);  // duplicate (case-insensitive)
    Security bad;
    CHECK_THROWS_AS(createSecurity(l, bad), std::invalid_argument);  // empty symbol

    Id acct = brokerage(l);
    recordInvTxn(l, buy(acct, id, Q(1), P(10000), Money(), Date(20261001)));
    Security edit = *got;
    edit.symbol = "APPL";
    edit.name = "Apple Incorporated";
    edit.type = SecurityType::Other;
    updateSecurity(l, edit);
    CHECK(security(l, id)->name == "Apple Incorporated");
    CHECK(l.findAccount("Assets:Brokerage:APPL") != nullptr);
}

TEST_CASE("Reference task: buys, price, dividend and a FIFO sale with commission") {
    Reference r;
    auto& l = r.l;
    auto p = portfolio(l, r.acct);
    // cash: 10,000 - 1,504.95 - 4,400 + 30 + 900
    CHECK(p.cash == Money(502505));
    auto* a = holding(p, "AAPL");
    auto* v = holding(p, "VTI");
    REQUIRE(a);
    REQUIRE(v);
    CHECK(a->qty == Q(5));
    CHECK(a->cost == Money(75247));         // 1,504.95 - 752.48
    CHECK(a->price == P(18000));            // the sale (10/07) is newer than the manual 175.00
    CHECK(a->value == Money(90000));
    CHECK(a->gain == Money(14753));
    CHECK(v->qty == Q(20));
    CHECK(v->cost == Money(440000));
    CHECK(v->value == Money(440000));
    CHECK(v->income == Money(3000));
    CHECK(p.value == Money(530000));
    CHECK(p.total == Money(1032505));
    CHECK(p.realized == Money(14752));      // 900.00 - 752.48
    // the gain is posted to Income:Capital Gains and the dividend to Income:Dividends
    CHECK(l.balance(l.findAccount("Income:Capital Gains")->id) == Money(-14752));
    CHECK(l.balance(l.findAccount("Income:Dividends")->id) == Money(-3000));
    // holding accounts carry cost basis and shares
    auto* h = l.findAccount("Assets:Brokerage:AAPL");
    REQUIRE(h);
    CHECK(h->kind == AccountKind::Security);
    CHECK(l.balance(h->id) == Money(75247));
    checkBooksBalance(l);

    // the sale preview shows proceeds, basis from the first lot, and the gain
    auto pv = previewInvTxn(l, sell(r.acct, r.aapl, Q(5), P(18000), Money(), Date(20261008)));
    REQUIRE(pv.ok());
    CHECK(pv.gross == Money(90000));
    CHECK(pv.basis == Money(75247));
    CHECK(pv.gain == Money(14753));
    CHECK(pv.sharesBefore == Q(5));
    CHECK(pv.sharesAfter == 0);
    REQUIRE(pv.lotsUsed.size() == 1);
    CHECK(pv.lotsUsed[0].txnId == r.buyAapl);

    // valuation: net worth counts market value; the balance sheet still balances
    CHECK(unrealizedGain(l) == Money(14753));
    auto bs = balanceSheet(l, Date(20261231));
    CHECK(bs.assets == Money(1032505));
    CHECK(bs.unrealizedGains == Money(14753));
    CHECK(bs.imbalance() == Money());
    auto vb = valuedBalances(l);
    CHECK(vb[h->id] == Money(90000));
}

TEST_CASE("Reference task: edit one transaction and delete one, everything recalculates") {
    Reference r;
    auto& l = r.l;
    // edit: the VTI purchase was 25 shares, not 20
    auto e = invTxn(l, r.buyVti, r.acct);
    REQUIRE(e);
    CHECK(e->action == InvAction::Buy);
    e->qty = Q(25);
    editInvTxn(l, *e);
    // delete: the dividend
    deleteInvTxn(l, r.div);
    auto p = portfolio(l, r.acct);
    CHECK(p.cash == Money(389505));               // reference: 3,895.05
    CHECK(holding(p, "VTI")->qty == Q(25));
    CHECK(holding(p, "VTI")->value == Money(550000));
    CHECK(holding(p, "AAPL")->value == Money(90000));
    CHECK(p.total == Money(1029505));             // reference: 10,295.05
    CHECK(l.balance(l.findAccount("Income:Dividends")->id) == Money());
    checkBooksBalance(l);
}

TEST_CASE("FIFO across lots, commissions on both sides, and a specific lot") {
    Ledger l(":memory:");
    Id acct = brokerage(l, Money(10000000));
    Id x = sec(l, "MSFT");
    Id lot1 = recordInvTxn(l, buy(acct, x, Q(10), P(10000), Money(), Date(20260105)));
    Id lot2 = recordInvTxn(l, buy(acct, x, Q(10), P(12000), Money(1000), Date(20260205)));  // cost 1,210.00
    // FIFO: 15 shares = all of lot 1 (1,000.00) + half of lot 2 (605.00)
    auto pv = previewInvTxn(l, sell(acct, x, Q(15), P(13000), Money(500), Date(20260305)));
    REQUIRE(pv.ok());
    CHECK(pv.gross == Money(195000));
    CHECK(pv.cashEffect == Money(194500));        // net of the 5.00 commission
    CHECK(pv.basis == Money(160500));
    CHECK(pv.gain == Money(34000));               // 1,945.00 - 1,605.00
    REQUIRE(pv.lotsUsed.size() == 2);
    CHECK(pv.lotsUsed[0].txnId == lot1);
    CHECK(pv.lotsUsed[1].qty == Q(5));

    // specific lot: 5 shares from lot 2 only
    auto spec = sell(acct, x, Q(5), P(13000), Money(), Date(20260305));
    spec.lotTxnId = lot2;
    auto ps = previewInvTxn(l, spec);
    REQUIRE(ps.ok());
    CHECK(ps.basis == Money(60500));
    CHECK(ps.gain == Money(4500));
    Id s = recordInvTxn(l, spec);
    auto p = portfolio(l, acct);
    REQUIRE(p.holdings.size() == 1);
    REQUIRE(p.holdings[0].lots.size() == 2);
    CHECK(p.holdings[0].lots[0].qty == Q(10));    // lot 1 untouched
    CHECK(p.holdings[0].lots[1].qty == Q(5));
    CHECK(p.holdings[0].cost == Money(160500));
    // a lot that can't cover the sale is refused
    auto tooMuch = sell(acct, x, Q(6), P(13000), Money(), Date(20260306));
    tooMuch.lotTxnId = lot2;
    CHECK_FALSE(previewInvTxn(l, tooMuch).ok());
    (void)s;
    checkBooksBalance(l);
}

TEST_CASE("Selling more than is held is refused; a later sale guards earlier edits and deletes") {
    Ledger l(":memory:");
    Id acct = brokerage(l);
    Id x = sec(l, "AAPL");
    Id b = recordInvTxn(l, buy(acct, x, Q(10), P(15000), Money(495), Date(20261001)));
    auto over = previewInvTxn(l, sell(acct, x, Q(11), P(18000), Money(), Date(20261007)));
    CHECK_FALSE(over.ok());
    CHECK(over.error.find("You hold 10 AAPL") != std::string::npos);
    CHECK_THROWS_AS(recordInvTxn(l, sell(acct, x, Q(11), P(18000), Money(), Date(20261007))), std::invalid_argument);
    // selling before the purchase date is refused too
    CHECK_FALSE(previewInvTxn(l, sell(acct, x, Q(1), P(18000), Money(), Date(20260930))).ok());

    Id s = recordInvTxn(l, sell(acct, x, Q(8), P(18000), Money(), Date(20261007)));
    int before = l.transactionCount();
    // deleting the purchase would leave the sale without shares: refused, nothing changes
    CHECK_THROWS_AS(deleteInvTxn(l, b), std::invalid_argument);
    CHECK(l.transactionCount() == before);
    // editing the purchase down to 5 shares too
    auto e = *invTxn(l, b, acct);
    e.qty = Q(5);
    CHECK_FALSE(previewInvTxn(l, e).ok());
    CHECK_THROWS_AS(editInvTxn(l, e), std::invalid_argument);
    CHECK(portfolio(l, acct).holdings[0].qty == Q(2));
    // deleting the sale first, then the purchase, works
    deleteInvTxn(l, s);
    deleteInvTxn(l, b);
    CHECK(portfolio(l, acct).holdings.empty());
    CHECK(portfolio(l, acct).cash == Money(1000000));
    checkBooksBalance(l);
}

TEST_CASE("Editing an earlier purchase re-derives the later sale's basis and gain") {
    Ledger l(":memory:");
    Id acct = brokerage(l);
    Id x = sec(l, "AAPL");
    Id b = recordInvTxn(l, buy(acct, x, Q(10), P(15000), Money(495), Date(20261001)));
    Id s = recordInvTxn(l, sell(acct, x, Q(5), P(18000), Money(), Date(20261007)));
    Id cg = l.findAccount("Income:Capital Gains")->id;
    CHECK(l.balance(cg) == Money(-14752));
    auto e = *invTxn(l, b, acct);
    e.price = P(16000);
    e.commission = Money();
    editInvTxn(l, e);  // cost now 1,600.00: half is 800.00, gain 100.00
    CHECK(l.balance(cg) == Money(-10000));
    auto sr = l.transaction(s);
    REQUIRE(sr);
    CHECK(sr->amountFor(l.findAccount("Assets:Brokerage:AAPL")->id) == Money(-80000));
    // and with an earlier lot inserted before it, FIFO takes that one
    recordInvTxn(l, buy(acct, x, Q(5), P(10000), Money(), Date(20260901)), true);  // before the cash arrived
    CHECK(l.balance(cg) == Money(-40000));  // 900 - 500
    checkBooksBalance(l);
}

TEST_CASE("Stock split, reinvested dividend, interest, fee, transfers, add and remove shares") {
    Ledger l(":memory:");
    Id chk = createAccount(l, [] {
        NewAccountSpec s;
        s.name = "Checking";
        s.openingBalance = Money(500000);
        s.openingDate = Date(20260101);
        return s;
    }());
    Id acct = brokerage(l, Money(), Date());
    Id x = sec(l, "NVDA");
    Id v = sec(l, "VTI", SecurityType::ETF);
    // transfer in 3,000 from checking
    recordInvTxn(l, cashAction(acct, InvAction::TransferIn, Money(300000), Date(20260102), kNoId, chk));
    CHECK(l.balance(chk) == Money(200000));
    recordInvTxn(l, buy(acct, x, Q(10), P(10000), Money(), Date(20260105)));
    // 2-for-1 split: 20 shares, same cost
    InvTxn sp;
    sp.accountId = acct;
    sp.action = InvAction::Split;
    sp.securityId = x;
    sp.splitNum = 2;
    sp.splitDen = 1;
    sp.date = Date(20260601);
    auto pv = previewInvTxn(l, sp);
    REQUIRE(pv.ok());
    CHECK(pv.sharesAfter == Q(20));
    recordInvTxn(l, sp);
    auto p = portfolio(l, acct);
    CHECK(holding(p, "NVDA")->qty == Q(20));
    CHECK(holding(p, "NVDA")->cost == Money(100000));
    // a sale after the split takes the split-adjusted basis: 5 of 20 = 250.00
    auto ps = previewInvTxn(l, sell(acct, x, Q(5), P(6000), Money(), Date(20260701)));
    REQUIRE(ps.ok());
    CHECK(ps.basis == Money(25000));
    CHECK(ps.gain == Money(5000));
    // editing the purchase before the split re-derives the split's share change
    recordInvTxn(l, sell(acct, x, Q(5), P(6000), Money(), Date(20260701)));
    Id firstBuy = investmentRegister(l, acct)[1].txnId;
    auto eb = *invTxn(l, firstBuy, acct);
    REQUIRE(eb.action == InvAction::Buy);
    eb.qty = Q(12);
    editInvTxn(l, eb);
    CHECK(holding(portfolio(l, acct), "NVDA")->qty == Q(19));  // 24 after the split - 5

    // reinvested dividend: 30.00 at 220.00 buys 0.1364 shares
    recordInvTxn(l, buy(acct, v, Q(2), P(22000), Money(), Date(20260301)));
    InvTxn re = cashAction(acct, InvAction::Reinvest, Money(3000), Date(20260331), v);
    re.price = P(22000);
    recordInvTxn(l, re);
    p = portfolio(l, acct);
    CHECK(holding(p, "VTI")->qty == Q(2) + 1364);
    CHECK(holding(p, "VTI")->cost == Money(47000));
    CHECK(holding(p, "VTI")->income == Money(3000));
    CHECK(l.balance(l.findAccount("Income:Dividends")->id) == Money(-3000));

    Money cashBefore = portfolio(l, acct).cash;
    recordInvTxn(l, cashAction(acct, InvAction::Interest, Money(1240), Date(20260801)));
    recordInvTxn(l, cashAction(acct, InvAction::Fee, Money(2500), Date(20260802)));
    recordInvTxn(l, cashAction(acct, InvAction::TransferOut, Money(10000), Date(20260803), kNoId, chk));
    CHECK(portfolio(l, acct).cash == cashBefore + Money(1240) - Money(2500) - Money(10000));
    CHECK(l.balance(l.findAccount("Expenses:Investment Fees")->id) == Money(2500));
    CHECK(l.balance(l.findAccount("Income:Interest")->id) == Money(-1240));
    CHECK(l.balance(chk) == Money(210000));

    // add shares (an opening position, no cash) and remove some
    Id vx = sec(l, "VXUS", SecurityType::ETF);
    InvTxn add;
    add.accountId = acct;
    add.action = InvAction::AddShares;
    add.securityId = vx;
    add.qty = Q(25);
    add.amount = Money(145000);
    add.date = Date(20260310);
    Money cashNow = portfolio(l, acct).cash;
    recordInvTxn(l, add);
    CHECK(portfolio(l, acct).cash == cashNow);
    CHECK(holding(portfolio(l, acct), "VXUS")->cost == Money(145000));
    Id ob = l.findAccount("Equity:Opening Balances")->id;
    Money obBefore = l.balance(ob);
    InvTxn rem = add;
    rem.action = InvAction::RemoveShares;
    rem.qty = Q(5);
    rem.amount = Money();
    rem.date = Date(20260901);
    recordInvTxn(l, rem);
    CHECK(holding(portfolio(l, acct), "VXUS")->qty == Q(20));
    CHECK(holding(portfolio(l, acct), "VXUS")->cost == Money(116000));
    CHECK(l.balance(ob) == obBefore + Money(29000));
    checkBooksBalance(l);
}

TEST_CASE("Negative cash needs confirmation") {
    Ledger l(":memory:");
    Id acct = brokerage(l, Money(100000), Date(20260101));  // 1,000.00
    Id x = sec(l, "AAPL");
    auto t = buy(acct, x, Q(10), P(15000), Money(495), Date(20261001));
    auto pv = previewInvTxn(l, t);
    REQUIRE(pv.ok());
    CHECK_FALSE(pv.warning.empty());
    CHECK(pv.cashAfter == Money(-50495));
    CHECK_THROWS_AS(recordInvTxn(l, t), std::invalid_argument);
    CHECK(l.transactionCount() == 1);
    recordInvTxn(l, t, true);
    CHECK(portfolio(l, acct).cash == Money(-50495));
    // a purchase that is covered gets no warning
    CHECK(previewInvTxn(l, cashAction(acct, InvAction::Interest, Money(100), Date(20261002))).warning.empty());
}

TEST_CASE("Prices: manual history, latest wins, a manual price beats a trade on the same day") {
    Ledger l(":memory:");
    Id acct = brokerage(l);
    Id x = sec(l, "AAPL");
    recordInvTxn(l, buy(acct, x, Q(10), P(15000), Money(), Date(20261001)));
    CHECK(latestPrice(l, x)->price == P(15000));
    setPrice(l, x, Date(20261005), P(17500));
    CHECK(latestPrice(l, x)->price == P(17500));
    CHECK(latestPrice(l, x, Date(20261004))->price == P(15000));
    setPrice(l, x, Date(20261001), P(14900));  // same day as the trade
    CHECK(latestPrice(l, x, Date(20261001))->price == P(14900));
    setPrice(l, x, Date(20261005), P(17600));  // replaces that day's price
    auto h = priceHistory(l, x);
    REQUIRE(h.size() == 3);
    CHECK(h[0].price == P(17600));
    CHECK(h[1].manual);
    CHECK_FALSE(h[2].manual);
    deletePrice(l, x, Date(20261005));
    CHECK(latestPrice(l, x)->price == P(14900));
    CHECK(portfolio(l, acct).value == Money(149000));
    CHECK_THROWS_AS(setPrice(l, x, Date(20261006), 0), std::invalid_argument);
}

TEST_CASE("Investment operations undo and redo through snapshot commands") {
    Ledger l(":memory:");
    CommandStack cmds(l);
    Id acct = brokerage(l);
    Id x = sec(l, "AAPL");
    int base = l.transactionCount();
    cmds.run(makeSnapshot("Buy", [&](Ledger& L) { recordInvTxn(L, buy(acct, x, Q(10), P(15000), Money(495), Date(20261001))); }));
    cmds.run(makeSnapshot("Sell", [&](Ledger& L) { recordInvTxn(L, sell(acct, x, Q(5), P(18000), Money(), Date(20261007))); }));
    cmds.run(makeSnapshot("Price", [&](Ledger& L) { setPrice(L, x, Date(20261008), P(19000)); }));
    CHECK(portfolio(l, acct).value == Money(95000));
    cmds.undo();
    CHECK(portfolio(l, acct).value == Money(90000));
    cmds.undo();
    CHECK(l.transactionCount() == base + 1);
    CHECK(portfolio(l, acct).holdings[0].qty == Q(10));
    cmds.undo();
    CHECK(l.transactionCount() == base);
    CHECK(portfolio(l, acct).holdings.empty());
    cmds.redo();
    cmds.redo();
    CHECK(portfolio(l, acct).cash == Money(1000000) - Money(150495) + Money(90000));
    CHECK(l.balance(l.findAccount("Income:Capital Gains")->id) == Money(-14752));
    // a refused operation leaves nothing behind and is not pushed
    Id last = investmentRegister(l, acct).front().txnId;
    (void)last;
    CHECK_THROWS(cmds.run(makeSnapshot("Sell", [&](Ledger& L) { recordInvTxn(L, sell(acct, x, Q(50), P(1), Money(), Date(20261009))); })));
    CHECK(cmds.undoLabel() == "Sell");
    checkBooksBalance(l);
}

TEST_CASE("Investment register: actions, cash running balance, inferred rows") {
    Reference r;
    auto rows = investmentRegister(r.l, r.acct);
    REQUIRE(rows.size() == 5);  // opening cash, 2 buys, dividend, sale (a price is not a transaction)
    CHECK(rows[0].action == InvAction::TransferIn);  // the opening balance, inferred
    CHECK_FALSE(rows[0].stored);
    CHECK(rows[1].action == InvAction::Buy);
    CHECK(rows[1].qty == Q(10));
    CHECK(rows[1].cashEffect == Money(-150495));
    CHECK(rows[4].action == InvAction::Sell);
    CHECK(rows[4].gain == Money(14752));
    CHECK(rows.back().cashBalance == Money(502505));
    // an opening balance can be edited like a transfer in
    auto e = invTxn(r.l, rows[0].txnId, r.acct);
    REQUIRE(e);
    CHECK(e->amount == Money(1000000));
}

TEST_CASE("Old books gain the investment schema when opened") {
    namespace fs = std::filesystem;
    auto path = (fs::temp_directory_path() / "tf_invest_migrate.tfdb").string();
    for (auto sfx : {"", "-wal", "-shm"}) fs::remove(path + sfx);
    {
        Ledger l(path);
        importQifFile(l, kData + "/sample.qif");
        // make it look like a book from before investments existed
        l.db().exec("DROP TABLE inv_txn; DROP TABLE prices; DROP TABLE securities;");
        l.db().exec("ALTER TABLE splits DROP COLUMN quantity");
        l.db().exec("ALTER TABLE accounts DROP COLUMN security_id");
        l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    }
    Ledger l(path);
    CHECK(l.transactionCount() == 491);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(1467128));
    Id acct = brokerage(l);
    Id x = sec(l, "AAPL");
    recordInvTxn(l, buy(acct, x, Q(10), P(15000), Money(495), Date(20261001)));
    CHECK(portfolio(l, acct).holdings.size() == 1);
    checkBooksBalance(l);
}

TEST_CASE("Old books restored into memory (screenshot path) gain the investment schema") {
    namespace fs = std::filesystem;
    auto path = (fs::temp_directory_path() / "tf_invest_migrate_mem.tfdb").string();
    for (auto sfx : {"", "-wal", "-shm"}) fs::remove(path + sfx);
    {
        Ledger l(path);
        importQifFile(l, kData + "/sample.qif");
        l.db().exec("DROP TABLE inv_txn; DROP TABLE prices; DROP TABLE securities;");
        l.db().exec("ALTER TABLE splits DROP COLUMN quantity");
        l.db().exec("ALTER TABLE accounts DROP COLUMN security_id");
        l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    }
    Ledger l(":memory:");
    {
        Db src(path);
        l.db().restoreFrom(src);
    }
    l.upgradeAndReload();
    CHECK(l.transactionCount() == 491);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(1467128));
    Id acct = brokerage(l);
    recordInvTxn(l, buy(acct, sec(l, "AAPL"), Q(10), P(15000), Money(495), Date(20261001)));
    CHECK(portfolio(l, acct).holdings.size() == 1);
    checkBooksBalance(l);
    // the file itself was not touched
    Db file(path);
    auto cols = file.prepare("PRAGMA table_info(splits)");
    bool hasQty = false;
    while (cols.step())
        if (cols.str(1) == "quantity") hasQty = true;
    CHECK_FALSE(hasQty);
}

TEST_CASE("Fixture brokerage: cash, holdings and prices; other balances unchanged") {
    namespace fs = std::filesystem;
    auto path = (fs::temp_directory_path() / "tf_invest_fixture.tfdb").string();
    auto info = buildFixture(path, kData);
    CHECK(info.transactions == 491);
    Ledger l(path);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(1467128));
    CHECK(l.balance(l.findAccount("Assets:Savings")->id) == Money(2665027));
    CHECK(l.balance(l.findAccount("Liabilities:Credit Card")->id) == Money(-107916));
    auto* b = l.findAccount("Assets:Brokerage");
    REQUIRE(b);
    auto p = portfolio(l, b->id, Date(20260930));
    CHECK(p.holdings.size() >= 4);
    CHECK(p.cash.cents > 0);
    CHECK(p.total == p.cash + p.value);
    Money sum;
    for (auto& h : p.holdings) {
        CHECK(h.priced);
        CHECK(h.value == valueOf(h.qty, h.price));
        sum += h.value;
    }
    CHECK(sum == p.value);
    auto bs = balanceSheet(l, Date(20260930));
    CHECK(bs.imbalance() == Money());
    checkBooksBalance(l);
}

TEST_CASE("Deleting or editing a buy that a later dividend depends on lists the orphaned dividends") {
    Reference r;
    auto& l = r.l;
    // the tester's case: deleting the VTI buy leaves the 10/06 VTI dividend with no VTI shares
    auto del = incomeOrphanedByDelete(l, r.buyVti);
    REQUIRE(del.size() == 1);
    CHECK(del[0].txnId == r.div);
    CHECK(del[0].date == Date(20261006));
    CHECK(del[0].action == InvAction::Dividend);
    CHECK(del[0].symbol == "VTI");
    CHECK(del[0].amount == Money(3000));
    // other deletions leave it alone: the AAPL buy (refused anyway: the sale), the sale, the dividend itself
    CHECK(incomeOrphanedByDelete(l, r.sale).empty());
    CHECK(incomeOrphanedByDelete(l, r.div).empty());

    // editing the buy: moving it after the dividend, or to another security, orphans it too
    auto e = *invTxn(l, r.buyVti, r.acct);
    CHECK(incomeOrphanedBy(l, e).empty());  // unchanged
    e.date = Date(20261008);
    auto moved = incomeOrphanedBy(l, e);
    REQUIRE(moved.size() == 1);
    CHECK(moved[0].txnId == r.div);
    e.date = Date(20261006);  // same day: the buy counts before the dividend
    CHECK(incomeOrphanedBy(l, e).empty());
    e.date = Date(20261002);
    e.securityId = r.aapl;
    CHECK(incomeOrphanedBy(l, e).size() == 1);
    e.securityId = r.vti;
    e.qty = Q(1);  // fewer shares are still shares
    CHECK(incomeOrphanedBy(l, e).empty());

    // a new sale of every VTI share before the dividend: also listed
    CHECK(incomeOrphanedBy(l, sell(r.acct, r.vti, Q(20), P(23000), Money(), Date(20261005))).size() == 1);
    CHECK(incomeOrphanedBy(l, sell(r.acct, r.vti, Q(19), P(23000), Money(), Date(20261005))).empty());

    // a dividend that already had no shares behind it is not newly orphaned
    Id early = recordInvTxn(l, cashAction(r.acct, InvAction::Dividend, Money(500), Date(20260915), r.vti));
    auto again = incomeOrphanedByDelete(l, r.buyVti);
    REQUIRE(again.size() == 1);
    CHECK(again[0].txnId == r.div);
    (void)early;

    // reinvested dividends count too; a later buy keeps the reinvestment's own shares alive
    Id re = recordInvTxn(l, [&] {
        auto t = cashAction(r.acct, InvAction::Reinvest, Money(2300), Date(20261010), r.vti);
        t.price = P(23000);
        return t;
    }());
    Id div2 = recordInvTxn(l, cashAction(r.acct, InvAction::Dividend, Money(100), Date(20261020), r.vti));
    auto both = incomeOrphanedByDelete(l, r.buyVti);
    REQUIRE(both.size() == 2);
    CHECK(both[0].txnId == r.div);
    CHECK(both[1].txnId == re);
    CHECK(both[1].action == InvAction::Reinvest);
    (void)div2;  // 10/20: the reinvested 0.1 share is still held

    // the UI asks only about deletions that would go through: the AAPL buy is refused (the sale)
    std::string why = deleteInvTxnRefusal(l, r.buyAapl);
    CHECK(why.find("sale on 10/07/2026") != std::string::npos);
    try {
        deleteInvTxn(l, r.buyAapl);
        FAIL("the AAPL buy was deleted");
    } catch (const std::invalid_argument& e) {
        CHECK(std::string(e.what()) == why);
    }
    CHECK(deleteInvTxnRefusal(l, r.buyVti).empty());
    CHECK(deleteInvTxnRefusal(l, r.div).empty());

    // the deletion itself still goes through (and balances); detection changes nothing
    int n = l.transactionCount();
    deleteInvTxn(l, r.buyVti);
    CHECK(l.transactionCount() == n - 1);
    checkBooksBalance(l);
}
