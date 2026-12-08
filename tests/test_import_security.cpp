// Imported files are untrusted: anyone can hand a user an OFX, QIF or CSV file. These tests feed
// crafted files (and crafted books) to the import paths and check that a file can never rewrite
// an existing transaction behind the user's back, re-point the book's remembered identities
// (account ids, CUSIPs), rename a security, or overflow the arithmetic.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>

#include "AccountOps.h"
#include "Commands.h"
#include "CsvImport.h"
#include "InvImport.h"
#include "Invest.h"
#include "OfxImport.h"
#include "QifImport.h"

using namespace tf;

namespace {

Id makeAccount(Ledger& l, const char* name, AccountType t, AccountKind k, int64_t opening = 0, const char* number = "") {
    NewAccountSpec s;
    s.name = name;
    s.type = t;
    s.kind = k;
    s.number = number;
    s.openingBalance = Money(opening);
    s.openingDate = Date(20260101);
    return createAccount(l, s);
}

struct Books {
    Ledger l{":memory:"};
    Id chk = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank, 500000);
    Id card = makeAccount(l, "Visa", AccountType::Liability, AccountKind::CreditCard);
    Id unc = l.ensureAccount("Expenses:Uncategorized", AccountType::Expense);
};

// The checking side of a card payment, as a checking import or a hand entry left it.
Id addPayment(Ledger& l, Id from, Id category, int64_t cents, int ymd, const std::string& payee = "Card Services Autopay",
              ClearState st = ClearState::Cleared) {
    Transaction t;
    t.date = Date(ymd);
    t.payee = payee;
    t.num = "1042";
    t.memo = "monthly";
    Split a;
    a.accountId = from;
    a.amount = Money(-cents);
    a.fitid = "CHK-" + std::to_string(ymd);
    a.state = st;
    Split b;
    b.accountId = category;
    b.amount = Money(cents);
    t.splits = {a, b};
    return l.addTransaction(t);
}

// A one-item card statement: the payment of `cents` posted on `ymd`.
OfxStatement cardStatement(int64_t cents, int ymd, const std::string& acctId = "4000123456783391") {
    OfxStatement st;
    st.creditCard = true;
    st.acctType = "CREDITCARD";
    st.acctId = acctId;
    OfxTxn p;
    p.type = "PAYMENT";
    p.posted = Date(ymd);
    p.amount = Money(cents);
    p.fitid = "VISA-" + std::to_string(ymd);
    p.name = "PAYMENT THANK YOU";
    st.txns = {p};
    st.start = st.end = Date(ymd);
    return st;
}

// (by value: a range-for over transaction(id)->splits would outlive the optional it reads)
std::vector<Split> splitsOf(const Ledger& l, Id txn) { return l.transaction(txn).value().splits; }

const OfxPlanItem* onlyItem(const OfxPlan& plan) {
    REQUIRE(plan.items.size() == 1);
    return &plan.items[0];
}

}  // namespace

// ---------------------------------------------------------------- 1. rewriting a transaction

TEST_CASE("Import rewrite: an Uncategorized payment becomes the transfer, changing only its category, undoably") {
    Books b;
    Id txn = addPayment(b.l, b.chk, b.unc, 50000, 20260911);
    auto before = *b.l.transaction(txn);
    auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
    auto* it = onlyItem(plan);
    CHECK(it->action == OfxAction::Match);
    CHECK(it->transfer);
    CHECK(it->transferUncategorized);
    CHECK(it->transferCategory == b.unc);
    CHECK(it->include);  // on by default: it was Uncategorized
    CHECK(plan.countRewrites() == 1);

    CommandStack cmds(b.l);
    OfxApplyResult r;
    cmds.run(makeSnapshot("Import visa.ofx", [&](Ledger& L) { r = applyOfxImport(L, plan); }));
    CHECK(r.rewritten == 1);
    auto after = *b.l.transaction(txn);
    // the same transaction: date, payee, number, memo and amounts as they were
    CHECK(after.date == before.date);
    CHECK(after.payee == before.payee);
    CHECK(after.num == before.num);
    CHECK(after.memo == before.memo);
    REQUIRE(after.splits.size() == 2);
    CHECK(after.amountFor(b.chk) == Money(-50000));
    CHECK(after.amountFor(b.card) == Money(50000));  // the category line moved to the card
    CHECK(after.amountFor(b.unc).isZero());
    for (auto& s : after.splits)
        if (s.accountId == b.chk) CHECK(s.fitid == "CHK-20260911");  // the checking side untouched

    cmds.undo();
    auto undone = *b.l.transaction(txn);
    CHECK(undone.amountFor(b.unc) == Money(50000));
    CHECK(undone.amountFor(b.card).isZero());
    CHECK(b.l.balance(b.card).isZero());
}

TEST_CASE("Import rewrite: a payment under another category is offered, but off until the user ticks it") {
    Books b;
    Id bills = b.l.ensureAccount("Expenses:Bills", AccountType::Expense);
    Id txn = addPayment(b.l, b.chk, bills, 50000, 20260911);
    auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
    auto* it = onlyItem(plan);
    CHECK(it->transfer);
    CHECK_FALSE(it->transferUncategorized);
    CHECK_FALSE(it->include);
    int n = b.l.transactionCount();
    auto r = applyOfxImport(b.l, plan);  // as reviewed: left unticked
    CHECK(r.rewritten == 0);
    CHECK(b.l.transactionCount() == n);
    CHECK(b.l.transaction(txn)->amountFor(bills) == Money(50000));
    // ticked: the category becomes the transfer
    plan.items[0].include = true;
    applyOfxImport(b.l, plan);
    CHECK(b.l.transaction(txn)->amountFor(b.card) == Money(50000));
    CHECK(b.l.transaction(txn)->amountFor(bills).isZero());
}

TEST_CASE("Import rewrite: reconciled, closed-account and split transactions are possible matches, never changed") {
    SECTION("reconciled") {
        Books b;
        Id txn = addPayment(b.l, b.chk, b.unc, 50000, 20260911);
        for (auto& s : splitsOf(b.l, txn))
            if (s.accountId == b.chk) b.l.setSplitState(s.id, ClearState::Reconciled, Date(20260930));
        auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
        auto* it = onlyItem(plan);
        CHECK(it->action == OfxAction::New);
        CHECK_FALSE(it->transfer);
        CHECK(it->possibleTxnId == txn);
        CHECK(it->possibleWhy == "it is reconciled");
        CHECK_FALSE(it->include);  // left out until the user decides
        applyOfxImport(b.l, plan);
        CHECK(b.l.transaction(txn)->amountFor(b.unc) == Money(50000));
    }
    SECTION("closed account") {
        Books b;
        Id txn = addPayment(b.l, b.chk, b.unc, 50000, 20260911);
        Account a = *b.l.account(b.chk);
        a.hidden = true;
        b.l.updateAccount(a);
        auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
        auto* it = onlyItem(plan);
        CHECK(it->action == OfxAction::New);
        CHECK(it->possibleTxnId == txn);
        CHECK(it->possibleWhy == "Checking is closed");
    }
    SECTION("split transaction") {
        Books b;
        Id fees = b.l.ensureAccount("Expenses:Fees", AccountType::Expense);
        Transaction t;
        t.date = Date(20260911);
        t.payee = "Visa payment";
        t.splits = {Split{0, 0, b.chk, Money(-50000)}, Split{0, 0, b.unc, Money(49000)}, Split{0, 0, fees, Money(1000)}};
        Id txn = b.l.addTransaction(t);
        auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
        auto* it = onlyItem(plan);
        CHECK(it->action == OfxAction::New);
        CHECK(it->possibleTxnId == txn);
        CHECK(it->possibleWhy == "it is a split transaction");
        applyOfxImport(b.l, plan);
        CHECK(b.l.transaction(txn)->splits.size() == 3);
        CHECK(b.l.transaction(txn)->amountFor(b.unc) == Money(49000));
    }
}

TEST_CASE("Import rewrite: an investment transaction is never rewritten") {
    Books b;
    Id inv = makeAccount(b.l, "Brokerage", AccountType::Asset, AccountKind::Investment);
    InvTxn t;
    t.accountId = inv;
    t.action = InvAction::Interest;
    t.date = Date(20260911);
    t.amount = Money(1200);
    Id txn = recordInvTxn(b.l, t);
    Id incomeSplit = kNoId;
    for (auto& s : splitsOf(b.l, txn))
        if (s.accountId != inv) incomeSplit = s.id;
    REQUIRE(incomeSplit != kNoId);
    CHECK(transferRewriteRefusal(b.l, incomeSplit, b.card) == "it is an investment transaction");
}

TEST_CASE("Import rewrite: checked again when applied; a book changed since the review writes nothing") {
    SECTION("reconciled after the review") {
        Books b;
        Id txn = addPayment(b.l, b.chk, b.unc, 50000, 20260911);
        auto st = cardStatement(50000, 20260912);
        OfxTxn charge;
        charge.posted = Date(20260913);
        charge.amount = Money(-2599);
        charge.fitid = "VISA-C1";
        charge.name = "BOOKSTORE";
        st.txns.push_back(charge);
        auto plan = planOfxImport(b.l, b.card, st);
        REQUIRE(plan.countRewrites() == 1);
        for (auto& s : splitsOf(b.l, txn))
            if (s.accountId == b.chk) b.l.setSplitState(s.id, ClearState::Reconciled, Date(20260930));
        int n = b.l.transactionCount();
        CHECK_THROWS_AS(applyOfxImport(b.l, plan), std::invalid_argument);
        CHECK(b.l.transactionCount() == n);  // the new charge was rolled back too
        CHECK(b.l.balance(b.card).isZero());
        CHECK(b.l.transaction(txn)->amountFor(b.unc) == Money(50000));
    }
    SECTION("recategorized after the review") {
        Books b;
        Id txn = addPayment(b.l, b.chk, b.unc, 50000, 20260911);
        auto plan = planOfxImport(b.l, b.card, cardStatement(50000, 20260912));
        Id gifts = b.l.ensureAccount("Expenses:Gifts", AccountType::Expense);
        auto t = *b.l.transaction(txn);
        for (auto& s : t.splits)
            if (s.accountId == b.unc) s.accountId = gifts;
        b.l.updateTransaction(t);
        CHECK_THROWS_AS(applyOfxImport(b.l, plan), std::invalid_argument);
        CHECK(b.l.transaction(txn)->amountFor(gifts) == Money(50000));
    }
}

// ---------------------------------------------------------------- 2. remembered identities

TEST_CASE("ACCTID memory: remembered only on commit, never replaced unless the user says so") {
    Books b;
    auto first = planOfxImport(b.l, b.card, cardStatement(-1000, 20260905, "4000000000003391"));
    CHECK(first.acctIdCheck.state == AcctIdMemory::New);
    CHECK(first.rememberAcctId);
    CHECK(b.l.account(b.card)->ofxAcctId.empty());  // planning writes nothing
    applyOfxImport(b.l, first);
    CHECK(b.l.account(b.card)->ofxAcctId == "4000000000003391");

    // a file naming another account id, imported into the same card: asked, just this time by default
    auto other = planOfxImport(b.l, b.card, cardStatement(-2000, 20260906, "5500000000005512"));
    CHECK(other.acctIdCheck.state == AcctIdMemory::Conflict);
    CHECK(other.acctIdCheck.remembered == "4000000000003391");
    CHECK_FALSE(other.rememberAcctId);
    applyOfxImport(b.l, other);
    CHECK(b.l.account(b.card)->ofxAcctId == "4000000000003391");
    CHECK(guessAccountForStatement(b.l, "5500000000005512").id == std::nullopt);

    // ticked "remember": replaced
    auto third = planOfxImport(b.l, b.card, cardStatement(-3000, 20260907, "5500000000005512"));
    third.rememberAcctId = true;
    applyOfxImport(b.l, third);
    CHECK(b.l.account(b.card)->ofxAcctId == "5500000000005512");
}

TEST_CASE("ACCTID memory: an id another account remembers is not taken over silently") {
    Books b;
    Account c = *b.l.account(b.chk);
    c.ofxAcctId = "111222333";
    b.l.updateAccount(c);
    auto plan = planOfxImport(b.l, b.card, cardStatement(-1000, 20260905, "111222333"));
    CHECK(plan.acctIdCheck.state == AcctIdMemory::Conflict);
    CHECK(plan.acctIdCheck.otherAccount == b.chk);
    CHECK_FALSE(plan.rememberAcctId);
    applyOfxImport(b.l, plan);
    CHECK(b.l.account(b.chk)->ofxAcctId == "111222333");
    CHECK(b.l.account(b.card)->ofxAcctId.empty());
    // the user ticks "remember": one account per id
    auto again = planOfxImport(b.l, b.card, cardStatement(-2000, 20260906, "111222333"));
    again.rememberAcctId = true;
    applyOfxImport(b.l, again);
    CHECK(b.l.account(b.card)->ofxAcctId == "111222333");
    CHECK(b.l.account(b.chk)->ofxAcctId.empty());
}

TEST_CASE("ACCTID memory: a plan made before another account took the id writes nothing") {
    Books b;
    auto plan = planOfxImport(b.l, b.card, cardStatement(-1000, 20260905, "777"));
    REQUIRE(plan.rememberAcctId);
    Account c = *b.l.account(b.chk);
    c.ofxAcctId = "777";
    b.l.updateAccount(c);
    applyOfxImport(b.l, plan);
    CHECK(b.l.account(b.card)->ofxAcctId.empty());
    CHECK(b.l.account(b.chk)->ofxAcctId == "777");
}

TEST_CASE("Account guess: two accounts ending in 3391 are never guessed between") {
    Ledger l(":memory:");
    Id a = makeAccount(l, "Visa", AccountType::Liability, AccountKind::CreditCard, 0, "3391");
    Id b = makeAccount(l, "Visa Business", AccountType::Liability, AccountKind::CreditCard, 0, "3391");
    auto g = guessAccountForStatement(l, "4000123456783391");
    CHECK_FALSE(g.id);
    CHECK(g.ambiguous == 2);
    // close one: the other is the only open match
    Account x = *l.account(b);
    x.hidden = true;
    l.updateAccount(x);
    CHECK(guessAccountForStatement(l, "4000123456783391").id == a);
    // open again with its full number: the exact number wins over a last-four match
    x.hidden = false;
    x.number = "4000123456783391";
    l.updateAccount(x);
    CHECK(guessAccountForStatement(l, "4000123456783391").id == b);
    // a crafted book where two open accounts remember the same id
    Ledger m(":memory:");
    Id p = makeAccount(m, "One", AccountType::Asset, AccountKind::Bank);
    Id q = makeAccount(m, "Two", AccountType::Asset, AccountKind::Bank);
    for (Id id : {p, q}) {
        Account y = *m.account(id);
        y.ofxAcctId = "123";
        m.updateAccount(y);
    }
    auto g2 = guessAccountForStatement(m, "123");
    CHECK_FALSE(g2.id);
    CHECK(g2.ambiguous == 2);
}

// ---------------------------------------------------------------- 2b. securities

namespace {

std::string invOfx(const std::string& cusip, const std::string& ticker, const std::string& secname, const std::string& units = "10",
                   const std::string& price = "100", const std::string& total = "-1000", const std::string& tag = "BUYSTOCK") {
    std::string agg = tag.rfind("BUY", 0) == 0 ? "INVBUY" : "INVSELL";
    return "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><DTASOF>20261031</DTASOF><CURDEF>USD</CURDEF>"
           "<INVACCTFROM><BROKERID>b.com</BROKERID><ACCTID>99</ACCTID></INVACCTFROM>"
           "<INVTRANLIST><DTSTART>20261001</DTSTART><DTEND>20261031</DTEND>"
           "<" + tag + "><" + agg + "><INVTRAN><FITID>B1</FITID><DTTRADE>20261001</DTTRADE></INVTRAN>"
           "<SECID><UNIQUEID>" + cusip + "</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>"
           "<UNITS>" + units + "</UNITS><UNITPRICE>" + price + "</UNITPRICE><COMMISSION>0</COMMISSION><TOTAL>" + total + "</TOTAL></" + agg + ">"
           "</" + tag + "></INVTRANLIST></INVSTMTRS></INVSTMTTRNRS></INVSTMTMSGSRSV1>"
           "<SECLISTMSGSRSV1><SECLIST><STOCKINFO><SECINFO><SECID><UNIQUEID>" + cusip + "</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>" +
           (secname.empty() ? std::string() : "<SECNAME>" + secname + "</SECNAME>") +
           (ticker.empty() ? std::string() : "<TICKER>" + ticker + "</TICKER>") +
           "</SECINFO></STOCKINFO></SECLIST></SECLISTMSGSRSV1></OFX>";
}

struct InvBooks {
    Ledger l{":memory:"};
    Id chk = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank, 5000000);
    Id inv = makeAccount(l, "Brokerage", AccountType::Asset, AccountKind::Investment, 0);
    Id aapl, msft;
    InvBooks() {
        Security a;
        a.symbol = "AAPL";
        a.name = "Apple Inc.";
        aapl = createSecurity(l, a);
        Security m;
        m.symbol = "MSFT";
        m.name = "Microsoft Corporation";
        msft = createSecurity(l, m);
    }
};

}  // namespace

TEST_CASE("Securities: a file never renames an existing security") {
    InvBooks b;
    auto st = parseOfxInvestments(invOfx("037833100", "AAPL", "Evil Corp"))[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities.size() == 1);
    CHECK(plan.securities[0].securityId == b.aapl);
    CHECK(plan.securities[0].matchedBy == "ticker");
    applyInvImport(b.l, plan);
    auto s = security(b.l, b.aapl);
    CHECK(s->symbol == "AAPL");
    CHECK(s->name == "Apple Inc.");
    CHECK(securities(b.l).size() == 2);
    // the CUSIP was free: now remembered for the security its rows went to
    CHECK(b.l.meta("sec_uid:CUSIP:037833100") == std::to_string(b.aapl));
}

TEST_CASE("Securities: CUSIP and ticker naming two securities is a conflict the user resolves") {
    InvBooks b;
    b.l.setMeta("sec_uid:CUSIP:594918104", std::to_string(b.msft));  // MSFT's CUSIP, from an earlier import
    // a crafted file pairs MSFT's CUSIP with the ticker AAPL
    auto st = parseOfxInvestments(invOfx("594918104", "AAPL", "Apple Inc."))[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities.size() == 1);
    auto& ps = plan.securities[0];
    CHECK(ps.securityId == kNoId);
    CHECK(ps.candidates == std::vector<Id>{b.msft, b.aapl});
    CHECK(ps.conflict.find("594918104") != std::string::npos);
    REQUIRE(plan.items.size() == 1);
    CHECK(plan.items[0].error.find("Security conflict") == 0);
    CHECK_THROWS_AS(applyInvImport(b.l, plan), std::invalid_argument);
    CHECK(portfolio(b.l, b.inv).holdings.empty());

    CHECK_FALSE(chooseInvSecurity(b.l, plan, 0, kNoId + 999).empty());  // not a candidate
    CHECK(chooseInvSecurity(b.l, plan, 0, b.aapl).empty());
    CHECK(plan.items[0].error.empty());
    applyInvImport(b.l, plan);
    CHECK(portfolio(b.l, b.inv).holdings.size() == 1);
    // the remembered CUSIP still names MSFT: the file did not re-point it
    CHECK(b.l.meta("sec_uid:CUSIP:594918104") == std::to_string(b.msft));
    CHECK(security(b.l, b.msft)->name == "Microsoft Corporation");
}

namespace {
// the holding (symbol -> shares) of the brokerage account
std::map<std::string, int64_t> shares(const Ledger& l, Id inv) {
    std::map<std::string, int64_t> out;
    for (auto& h : portfolio(l, inv).holdings) out[h.security.symbol] = h.qty;
    return out;
}
// the same statement with another FITID (a later file)
std::string fitid(std::string ofx, const std::string& id) {
    ofx.replace(ofx.find("<FITID>B1"), 9, "<FITID>" + id);
    return ofx;
}
}  // namespace

TEST_CASE("CUSIP memory: a crafted first file can't make a later genuine file post to the wrong security") {
    SECTION("the book has no AAPL yet: the genuine file's AAPL is a conflict, never MSFT") {
        Ledger l(":memory:");
        Id inv = makeAccount(l, "Brokerage", AccountType::Asset, AccountKind::Investment, 0);
        Security m;
        m.symbol = "MSFT";
        m.name = "Microsoft Corporation";
        Id msft = createSecurity(l, m);
        // the crafted file, imported first: ticker MSFT with Apple's CUSIP
        auto crafted = parseOfxInvestments(invOfx("037833100", "MSFT", "Microsoft Corporation", "1", "100", "-100"))[0];
        auto p1 = planInvImport(l, inv, crafted);
        REQUIRE(p1.securities.size() == 1);
        CHECK(p1.securities[0].securityId == msft);  // matched by its ticker
        applyInvImport(l, p1);

        // the genuine Apple statement
        auto st = parseOfxInvestments(fitid(invOfx("037833100", "AAPL", "Apple Inc.", "10", "200", "-2000"), "G1"))[0];
        auto plan = planInvImport(l, inv, st);
        REQUIRE(plan.securities.size() == 1);
        auto& ps = plan.securities[0];
        CHECK(ps.securityId == kNoId);  // not MSFT
        CHECK(ps.candidates == std::vector<Id>{msft});
        CHECK(ps.conflict.find("037833100") != std::string::npos);
        CHECK(ps.conflict.find("AAPL") != std::string::npos);
        CHECK(plan.items[0].error.find("Security conflict") == 0);
        CHECK_THROWS_AS(applyInvImport(l, plan), std::invalid_argument);
        CHECK(shares(l, inv) == std::map<std::string, int64_t>{{"MSFT", 1 * kQtyScale}});

        // the user says it is a new security: AAPL, as the file names it
        CHECK(chooseInvSecurity(l, plan, 0, kNoId).empty());
        CHECK(plan.securities[0].symbol == "AAPL");
        CHECK(plan.securities[0].name == "Apple Inc.");
        CHECK(plan.securities[0].uidMemory == InvUidMemory::Ask);  // remembered for MSFT: not re-pointed on its own
        CHECK_FALSE(plan.securities[0].rememberUid);
        CHECK(plan.items[0].error.empty());
        applyInvImport(l, plan);
        CHECK(shares(l, inv) == std::map<std::string, int64_t>{{"AAPL", 10 * kQtyScale}, {"MSFT", 1 * kQtyScale}});
    }
    SECTION("the book has both: the genuine file's conflict offers both, and the import waits for the user") {
        InvBooks b;
        auto crafted = parseOfxInvestments(invOfx("037833100", "MSFT", "Microsoft Corporation", "1", "100", "-100"))[0];
        applyInvImport(b.l, planInvImport(b.l, b.inv, crafted));
        auto st = parseOfxInvestments(fitid(invOfx("037833100", "AAPL", "Apple Inc.", "10", "200", "-2000"), "G1"))[0];
        auto plan = planInvImport(b.l, b.inv, st);
        CHECK(plan.securities[0].securityId == kNoId);
        CHECK(plan.securities[0].candidates == std::vector<Id>{b.msft, b.aapl});
        CHECK(chooseInvSecurity(b.l, plan, 0, b.aapl).empty());
        CHECK(plan.securities[0].uidMemory == InvUidMemory::Ask);
        applyInvImport(b.l, plan);
        CHECK(shares(b.l, b.inv)["AAPL"] == 10 * kQtyScale);
        CHECK(shares(b.l, b.inv)["MSFT"] == 1 * kQtyScale);
    }
    SECTION("a file without a ticker, matched by the user's choice, plants nothing unless the user ticks it") {
        InvBooks b;
        auto crafted = parseOfxInvestments(invOfx("037833100", "", "Totally Microsoft", "1", "100", "-100"))[0];
        auto p1 = planInvImport(b.l, b.inv, crafted);
        REQUIRE(p1.securities[0].securityId == kNoId);  // a new security: no ticker, no remembered id
        CHECK(chooseInvSecurity(b.l, p1, 0, b.msft).empty());
        CHECK(p1.securities[0].uidMemory == InvUidMemory::Ask);
        applyInvImport(b.l, p1);
        CHECK(b.l.meta("sec_uid:CUSIP:037833100").empty());
        // the genuine file then matches Apple by its ticker
        auto st = parseOfxInvestments(fitid(invOfx("037833100", "AAPL", "Apple Inc.", "10", "200", "-2000"), "G1"))[0];
        auto plan = planInvImport(b.l, b.inv, st);
        CHECK(plan.securities[0].securityId == b.aapl);
        CHECK(plan.securities[0].uidMemory == InvUidMemory::Auto);
        applyInvImport(b.l, plan);
        CHECK(b.l.meta("sec_uid:CUSIP:037833100") == std::to_string(b.aapl));
    }
}

TEST_CASE("CUSIP memory: a ticker that is not the remembered security's symbol is a conflict, never a silent match") {
    InvBooks b;
    b.l.setMeta("sec_uid:CUSIP:037833100", std::to_string(b.msft));  // planted earlier
    // the ticker names no security in the book
    auto st = parseOfxInvestments(invOfx("037833100", "AAPLX", "Apple Inc. class X"))[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities.size() == 1);
    auto& ps = plan.securities[0];
    CHECK(ps.securityId == kNoId);
    CHECK(ps.matchedBy.empty());
    CHECK(ps.candidates == std::vector<Id>{b.msft});
    CHECK(ps.conflict == "CUSIP 037833100 is remembered for MSFT in your book, but the file calls it AAPLX");
    CHECK(ps.uidMemory == InvUidMemory::None);
    CHECK(plan.items[0].error.find("Security conflict") == 0);
    CHECK_THROWS_AS(applyInvImport(b.l, plan), std::invalid_argument);
    CHECK(portfolio(b.l, b.inv).holdings.empty());
    // choosing the remembered one is the user's call; the file still re-points nothing
    CHECK(chooseInvSecurity(b.l, plan, 0, b.msft).empty());
    CHECK(plan.securities[0].uidMemory == InvUidMemory::Known);
    // the same ticker as the remembered security (any case) matches it
    auto same = parseOfxInvestments(invOfx("037833100", "msft", "Microsoft"))[0];
    auto sp = planInvImport(b.l, b.inv, same);
    CHECK(sp.securities[0].securityId == b.msft);
    CHECK(sp.securities[0].matchedBy == "CUSIP");
    // no ticker at all: the remembered id is the only identifier, and it matches
    auto bare = parseOfxInvestments(invOfx("037833100", "", ""))[0];
    CHECK(planInvImport(b.l, b.inv, bare).securities[0].securityId == b.msft);
}

TEST_CASE("CUSIP memory: a security the import creates remembers its CUSIP; a ticked choice is remembered, an unticked one not") {
    InvBooks b;
    auto st = parseOfxInvestments(invOfx("67066G104", "NVDA", "NVIDIA Corporation"))[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities[0].securityId == kNoId);
    CHECK(plan.securities[0].uidMemory == InvUidMemory::Auto);
    auto r = applyInvImport(b.l, plan);
    CHECK(r.securitiesCreated == 1);
    auto nvda = findSecurity(b.l, "NVDA");
    REQUIRE(nvda);
    CHECK(b.l.meta("sec_uid:CUSIP:67066G104") == std::to_string(nvda->id));
    // the next statement matches it by the remembered CUSIP
    auto again = planInvImport(b.l, b.inv, parseOfxInvestments(fitid(invOfx("67066G104", "NVDA", "NVIDIA Corporation", "2", "100", "-200"), "N2"))[0]);
    CHECK(again.securities[0].securityId == nvda->id);
    CHECK(again.securities[0].uidMemory == InvUidMemory::Known);

    // matched by the user's choice: remembered only when ticked
    auto other = parseOfxInvestments(fitid(invOfx("594918104", "", "Microsoft Corp"), "M1"))[0];
    auto p2 = planInvImport(b.l, b.inv, other);
    CHECK(chooseInvSecurity(b.l, p2, 0, b.msft).empty());
    REQUIRE(p2.securities[0].uidMemory == InvUidMemory::Ask);
    p2.securities[0].rememberUid = true;
    applyInvImport(b.l, p2);
    CHECK(b.l.meta("sec_uid:CUSIP:594918104") == std::to_string(b.msft));
}

TEST_CASE("CUSIP memory: remembered ids are listed per security, and Forget works and is undone") {
    InvBooks b;
    applyInvImport(b.l, planInvImport(b.l, b.inv, parseOfxInvestments(invOfx("037833100", "AAPL", "Apple Inc."))[0]));
    auto ids = rememberedSecurityIds(b.l, b.aapl);
    REQUIRE(ids.size() == 1);
    CHECK(ids[0].type == "CUSIP");
    CHECK(ids[0].id == "037833100");
    CHECK(rememberedSecurityIds(b.l, b.msft).empty());

    // forgetting it for another security does nothing
    forgetSecurityId(b.l, b.msft, ids[0]);
    CHECK(b.l.meta("sec_uid:CUSIP:037833100") == std::to_string(b.aapl));

    CommandStack cmds(b.l);
    cmds.run(makeSnapshot("Forget statement id", [&](Ledger& L) { forgetSecurityId(L, b.aapl, ids[0]); }));
    CHECK(b.l.meta("sec_uid:CUSIP:037833100").empty());
    CHECK(rememberedSecurityIds(b.l, b.aapl).empty());
    cmds.undo();
    CHECK(b.l.meta("sec_uid:CUSIP:037833100") == std::to_string(b.aapl));
    REQUIRE(rememberedSecurityIds(b.l, b.aapl).size() == 1);
    cmds.redo();
    CHECK(rememberedSecurityIds(b.l, b.aapl).empty());
}

TEST_CASE("Securities: only exact identifiers match; a name alone matches only in a QIF, and only one") {
    InvBooks b;
    // OFX: a CUSIP nobody knows, no ticker, the name of an existing security: a new one, not Apple
    auto st = parseOfxInvestments(invOfx("999999999", "", "Apple Inc."))[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities.size() == 1);
    CHECK(plan.securities[0].securityId == kNoId);
    CHECK_FALSE(plan.items[0].error.empty());  // it needs a symbol
    // the user types AAPL: chosen as the existing security, by the user
    CHECK(chooseInvSecurity(b.l, plan, 0, b.aapl).empty());
    CHECK(plan.securities[0].matchedBy == "your choice");

    // QIF: by name, when exactly one security has it
    auto q = parseQifInvestments("!Type:Invst\nD10/01/2026\nNBuy\nYApple Inc.\nI100\nQ1\nT100\n^\n");
    auto qp = planInvImport(b.l, b.inv, q);
    REQUIRE(qp.securities.size() == 1);
    CHECK(qp.securities[0].securityId == b.aapl);
    CHECK(qp.securities[0].matchedBy == "name");
    // two named the same: a conflict
    Security dup;
    dup.symbol = "AAPL.X";
    dup.name = "Apple Inc.";
    createSecurity(b.l, dup);
    auto qp2 = planInvImport(b.l, b.inv, q);
    CHECK(qp2.securities[0].securityId == kNoId);
    CHECK(qp2.securities[0].candidates.size() == 2);
}

TEST_CASE("Securities: an item naming a security missing from the SECLIST is never matched by a guess") {
    InvBooks b;
    std::string text = invOfx("037833100", "AAPL", "Apple Inc.");
    // the trade names CUSIP 111, which the SECLIST does not describe
    auto pos = text.find("<SECID><UNIQUEID>037833100");
    text.replace(pos, std::string("<SECID><UNIQUEID>037833100").size(), "<SECID><UNIQUEID>111");
    auto st = parseOfxInvestments(text)[0];
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.securities.size() == 1);
    CHECK(plan.securities[0].key == "111");
    CHECK(plan.securities[0].securityId == kNoId);
    CHECK_FALSE(plan.items[0].error.empty());
    CHECK_THROWS_AS(applyInvImport(b.l, plan), std::invalid_argument);
}

// ---------------------------------------------------------------- 3. numbers, limits, ids

TEST_CASE("Investment numbers: negative buys, huge values and exponents are problems, never overflow") {
    InvBooks b;
    auto neg = parseOfxInvestments(invOfx("037833100", "AAPL", "Apple Inc.", "-10"))[0];
    CHECK(neg.items[0].problem == "The statement shows a purchase of a negative number of shares.");
    auto big = parseOfxInvestments(invOfx("037833100", "AAPL", "Apple Inc.", "50000000000", "900000000", "-1"))[0];
    CHECK(big.items[0].problem == "The statement's numbers for this item are too large to be real.");
    auto bigTotal = parseOfxInvestments(invOfx("037833100", "AAPL", "Apple Inc.", "1", "1", "-900000000000000"))[0];
    CHECK_FALSE(bigTotal.items[0].problem.empty());
    auto expo = parseOfxInvestments(invOfx("037833100", "AAPL", "Apple Inc.", "1E5"))[0];
    CHECK(expo.items[0].qty == 0);
    CHECK(expo.items[0].problem == "The statement's numbers for this item can't be read.");
    auto plan = planInvImport(b.l, b.inv, expo);
    CHECK(plan.items[0].error == "The statement's numbers for this item can't be read.");
    auto bigPlan = planInvImport(b.l, b.inv, big);
    CHECK_FALSE(bigPlan.items[0].error.empty());
    CHECK_THROWS_AS(applyInvImport(b.l, bigPlan), std::invalid_argument);
    // QIF: a huge quantity times a price
    auto q = parseQifInvestments("!Type:Invst\nD10/01/2026\nNBuy\nYAAPL\nI900000000\nQ900000000000000\n^\n");
    REQUIRE(q.items.size() == 1);
    CHECK_FALSE(q.items[0].problem.empty());
}

TEST_CASE("Bank amounts: unreadable or huge amounts are skipped and said, never imported as 0.00") {
    std::string ofx =
        "<OFX><CREDITCARDMSGSRSV1><CCSTMTTRNRS><CCSTMTRS><CURDEF>USD</CURDEF><CCACCTFROM><ACCTID>3391</ACCTID></CCACCTFROM>"
        "<BANKTRANLIST>"
        "<STMTTRN><TRNTYPE>DEBIT</TRNTYPE><DTPOSTED>20260901</DTPOSTED><TRNAMT>1E5</TRNAMT><FITID>A</FITID></STMTTRN>"
        "<STMTTRN><TRNTYPE>DEBIT</TRNTYPE><DTPOSTED>20260901</DTPOSTED><TRNAMT>-900000000000000</TRNAMT><FITID>B</FITID></STMTTRN>"
        "<STMTTRN><TRNTYPE>DEBIT</TRNTYPE><DTPOSTED>20260901</DTPOSTED><FITID>C</FITID></STMTTRN>"
        "<STMTTRN><TRNTYPE>DEBIT</TRNTYPE><DTPOSTED>20260901</DTPOSTED><TRNAMT>-12.50</TRNAMT><FITID>D</FITID></STMTTRN>"
        "</BANKTRANLIST><LEDGERBAL><BALAMT>-99999999999999999</BALAMT><DTASOF>20260930</DTASOF></LEDGERBAL>"
        "</CCSTMTRS></CCSTMTTRNRS></CREDITCARDMSGSRSV1></OFX>";
    auto sts = parseOfxText(ofx);
    REQUIRE(sts[0].txns.size() == 1);
    CHECK(sts[0].txns[0].amount == Money(-1250));
    CHECK_FALSE(sts[0].ledgerBalance);
    REQUIRE(sts[0].notes.size() == 2);
    CHECK(sts[0].notes[0] == "Skipped 2 transactions: the amount can't be read.");
    CHECK(sts[0].notes[1] == "Skipped 1 transaction: the amount is too large.");
    // a CSV row too large is an error row, not an import
    auto parsed = csv::parse("Date,Description,Amount\n09/01/2026,X,99999999999999\n09/02/2026,Y,-3.00\n", csv::detect(
        "Date,Description,Amount\n09/01/2026,X,99999999999999\n09/02/2026,Y,-3.00\n").mapping);
    CHECK(parsed.errorRows == 1);
    CHECK(parsed.okRows == 1);
    // QIF statement
    auto q = qifAsStatement("!Type:CCard\nD09/01/2026\nT-99999999999999\nPX\n^\nD09/02/2026\nT-3.00\nPY\n^\n");
    REQUIRE(q);
    CHECK(q->txns.size() == 1);
    CHECK(q->notes.size() == 1);
}

TEST_CASE("FITIDs: long or control-character ids are stored as a fixed-size hash, stably") {
    CHECK(normalizeFitid("20260901-ABC.123") == "20260901-ABC.123");
    std::string longId(5000, 'X');
    auto h = normalizeFitid(longId);
    CHECK(h.size() == 2 + 64);
    CHECK(h.rfind("h:", 0) == 0);
    CHECK(normalizeFitid(longId) == h);
    CHECK(normalizeFitid(std::string(5000, 'Y')) != h);
    CHECK(normalizeFitid(std::string("A\nB")).rfind("h:", 0) == 0);
    CHECK(normalizeFitid(std::string("A\0B", 3)).rfind("h:", 0) == 0);

    std::string ofx = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKACCTFROM><ACCTID>1</ACCTID></BANKACCTFROM><BANKTRANLIST>"
                      "<STMTTRN><DTPOSTED>20260901</DTPOSTED><TRNAMT>-1.00</TRNAMT><FITID>" + longId +
                      "</FITID></STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    auto st = parseOfxText(ofx)[0];
    CHECK(st.txns[0].fitid == h);
    Ledger l(":memory:");
    Id chk = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank);
    applyOfxImport(l, planOfxImport(l, chk, st));
    CHECK(planOfxImport(l, chk, st).count(OfxAction::Duplicate) == 1);  // recognised again
}

TEST_CASE("Import limits: too many transactions or too large a file is refused before anything is read into the book") {
    std::string ofx = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST>";
    std::string one = "<STMTTRN><DTPOSTED>20260901<TRNAMT>-1.00</STMTTRN>";
    ofx.reserve(one.size() * (kMaxImportItems + 2) + 200);
    for (size_t i = 0; i <= kMaxImportItems; ++i) ofx += one;
    ofx += "</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    CHECK_THROWS_AS(parseOfxText(ofx), std::runtime_error);
    CHECK_NOTHROW(checkImportItemCount(kMaxImportItems));

    auto path = (std::filesystem::temp_directory_path() / "tf_import_too_big.ofx").string();
    {
        std::ofstream f(path, std::ios::binary);
        f.seekp(static_cast<std::streamoff>(kMaxImportBytes));
        f.put('x');
    }
    CHECK_THROWS_AS(readImportFile(path), std::runtime_error);
    CHECK_THROWS_AS(parseOfxFile(path), std::runtime_error);
    Ledger l(":memory:");
    CHECK_THROWS_AS(importQifFile(l, path), std::runtime_error);
    std::filesystem::remove(path);
}

TEST_CASE("Investment transfers: a closed account is never proposed nor accepted") {
    InvBooks b;
    Id old = makeAccount(b.l, "Old Checking", AccountType::Asset, AccountKind::Bank);
    Account a = *b.l.account(old);
    a.hidden = true;
    b.l.updateAccount(a);
    auto st = parseQifInvestments("!Type:Invst\nD10/01/2026\nNXIn\nT500\nL[Old Checking]\n^\n");
    auto plan = planInvImport(b.l, b.inv, st);
    REQUIRE(plan.items.size() == 1);
    CHECK(plan.items[0].otherAccountId == kNoId);
    CHECK_FALSE(plan.items[0].error.empty());
    plan.items[0].otherAccountId = old;
    revalidateInvPlan(b.l, plan);
    CHECK(plan.items[0].error == "Old Checking is closed. Choose an open account.");
}

TEST_CASE("Imported text: character sets honoured, invisible direction marks removed") {
    // OFX 1 with CHARSET:1252: the payee's e-acute is a Windows-1252 byte, not blank
    std::string ofx = "OFXHEADER:100\r\nDATA:OFXSGML\r\nCHARSET:1252\r\n\r\n<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><CURDEF>USD"
                      "<BANKACCTFROM><ACCTID>1</ACCTID></BANKACCTFROM><BANKTRANLIST>"
                      "<STMTTRN><TRNTYPE>DEBIT<DTPOSTED>20260901<TRNAMT>-5.00<FITID>A<NAME>Caf\xE9 Bleu</STMTTRN>"
                      "</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    auto sts = parseOfxText(ofx);
    REQUIRE(sts.size() == 1);
    REQUIRE(sts[0].txns.size() == 1);
    CHECK(sts[0].txns[0].name == "Caf\xC3\xA9 Bleu");
    // a UTF-8 OFX: a right-to-left override and a zero-width space are removed from the payee
    std::string utf8 = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><CURDEF>USD<BANKACCTFROM><ACCTID>1</ACCTID></BANKACCTFROM><BANKTRANLIST>"
                       "<STMTTRN><TRNTYPE>DEBIT<DTPOSTED>20260901<TRNAMT>-6.00<FITID>B<NAME>Shop\xE2\x80\xAE" "evil\xE2\x80\x8B</STMTTRN>"
                       "</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    auto u = parseOfxText(utf8);
    REQUIRE(u.size() == 1);
    REQUIRE(u[0].txns.size() == 1);
    CHECK(u[0].txns[0].name == "Shopevil");
    // CSV: a right-to-left override and a control character are removed
    std::string c = "Date,Description,Amount\n09/01/2026,Pay\xE2\x80\xAEpal\x07,-3.00\n";
    auto p = csv::parse(c, csv::detect(c).mapping);
    REQUIRE(p.rows.size() == 1);
    CHECK(csv::cleanText("a\xE2\x80\xAE" "b\x01" "c\xFF") == "abc\xEF\xBF\xBD");
    // UTF-8 checks are strict: an overlong form or a surrogate is not UTF-8
    CHECK(csv::detectEncoding("\xC0\xAF") == csv::Encoding::Windows1252);
    CHECK(csv::detectEncoding("\xED\xA0\x80") == csv::Encoding::Windows1252);
    CHECK(csv::detectEncoding("Caf\xC3\xA9") == csv::Encoding::Utf8);
}
