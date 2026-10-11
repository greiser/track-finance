#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <stdexcept>

#include "AccountOps.h"
#include "OfxImport.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

TEST_CASE("Parse checking_sep.ofx") {
    auto sts = parseOfxFile(kData + "/checking_sep.ofx");
    REQUIRE(sts.size() == 1);
    auto& s = sts[0];
    CHECK(s.acctId == "5550004417");
    CHECK(s.acctType == "CHECKING");
    CHECK(s.txns.size() == 17);
    REQUIRE(s.ledgerBalance);
    CHECK(*s.ledgerBalance == Money(1482428));
    CHECK(s.ledgerBalanceDate == Date(20260930));
    CHECK(s.txns[0].checkNum == "1049");
    CHECK(s.txns[0].posted == Date(20260903));
    CHECK(s.txns[0].user == Date(20260901));
    Money credits, debits;
    for (auto& t : s.txns) (t.amount.cents > 0 ? credits : debits) += t.amount;
    CHECK(credits == Money(693308));
    CHECK(debits == Money(-640482));
}

TEST_CASE("OFX import matches register items and dedupes by FITID") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    auto st = parseOfxFile(kData + "/checking_sep.ofx")[0];
    Id chk = l.findAccount("Assets:Checking")->id;

    // description "...4417" maps the statement automatically
    auto mapped = findAccountForStatement(l, st);
    REQUIRE(mapped);
    CHECK(*mapped == chk);

    auto plan = planOfxImport(l, chk, st);
    CHECK(plan.count(OfxAction::Match) == 16);
    CHECK(plan.count(OfxAction::New) == 1);
    CHECK(plan.count(OfxAction::Duplicate) == 0);
    for (auto& it : plan.items)
        if (it.action == OfxAction::New) {
            CHECK(it.src.name == "ATM FEE REBATE");
            REQUIRE(it.counterAccountId != kNoId);
            CHECK(l.account(it.counterAccountId)->fullName == "Expenses:Bank Fees");
        }
    int before = l.transactionCount();
    auto res = applyOfxImport(l, plan);
    CHECK(res.matched == 16);
    CHECK(res.added == 1);
    CHECK(l.transactionCount() == before + 1);
    CHECK(l.balance(chk) == Money(1467128 + 300));
    CHECK(l.account(chk)->ofxAcctId == "5550004417");

    // second import of the same file: everything is a duplicate
    auto plan2 = planOfxImport(l, chk, st);
    CHECK(plan2.count(OfxAction::Duplicate) == 17);
    auto res2 = applyOfxImport(l, plan2);
    CHECK(res2.added == 0);
    CHECK(res2.duplicates == 17);
    CHECK(l.transactionCount() == before + 1);
    // and the statement now maps by stored ACCTID
    CHECK(findAccountForStatement(l, st) == chk);
}

TEST_CASE("cleanBankPayee") {
    CHECK(cleanBankPayee("DEBIT WALGREENS #4412") == "Walgreens");
    CHECK(cleanBankPayee("COMCAST XFINITY 800-266-2278") == "Comcast Xfinity");
    CHECK(cleanBankPayee("ROSE CITY CLIMBING ACH") == "Rose City Climbing");
    CHECK(cleanBankPayee("ATM FEE REBATE") == "ATM Fee Rebate");
    CHECK(cleanBankPayee("ATMOSPHERE CAFE") == "Atmosphere Cafe");
}

TEST_CASE("Statement totals tie the implied opening balance to the last reconciled balance") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    auto st = parseOfxFile(kData + "/checking_sep.ofx")[0];
    Id chk = l.findAccount("Assets:Checking")->id;
    auto t = statementTotals(st);
    CHECK(t.deposits == Money(693308));
    CHECK(t.withdrawals == Money(-640482));
    CHECK(t.net() == Money(52826));
    REQUIRE(t.closing);
    REQUIRE(t.opening);
    CHECK(*t.closing == Money(1482428));
    CHECK(*t.opening == Money(1429602));
    // the bank's opening equals what we reconciled through Aug 31
    CHECK(*t.opening == l.reconciledBalance(chk));
}

TEST_CASE("OFX never matches a bank item to an already reconciled register split") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    Id chk = l.findAccount("Assets:Checking")->id;
    // Aug 31 payroll (3,465.04) is reconciled; a Sep 2 deposit of the same amount is new money.
    const std::string ofx =
        "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><CURDEF>USD<BANKACCTFROM><BANKID>1<ACCTID>5550004417"
        "<ACCTTYPE>CHECKING</BANKACCTFROM><BANKTRANLIST><DTSTART>20260901<DTEND>20260903"
        "<STMTTRN><TRNTYPE>CREDIT<DTPOSTED>20260902<TRNAMT>3465.04<FITID>X1<NAME>BONUS DEPOSIT</STMTTRN>"
        "</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    auto st = parseOfxText(ofx)[0];
    auto plan = planOfxImport(l, chk, st);
    REQUIRE(plan.items.size() == 1);
    CHECK(plan.items[0].action == OfxAction::New);
}

TEST_CASE("OFX: impossible dates are not dates; a transaction without one is skipped") {
    std::string ofx = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKACCTFROM><ACCTID>1</BANKACCTFROM><BANKTRANLIST>"
                      "<STMTTRN><TRNAMT>-1.00<DTPOSTED>20255001<FITID>a<NAME>Month fifty</STMTTRN>"
                      "<STMTTRN><TRNAMT>-2.00<DTPOSTED>20261399<FITID>b<NAME>Month thirteen</STMTTRN>"
                      "<STMTTRN><TRNAMT>-3.00<DTPOSTED>00000000<FITID>c<NAME>Year zero</STMTTRN>"
                      "<STMTTRN><TRNAMT>-4.00<DTPOSTED>20260231<FITID>d<NAME>Feb 31</STMTTRN>"
                      "<STMTTRN><TRNAMT>-5.00<DTPOSTED>20260931<DTUSER>20260930<FITID>e<NAME>User date</STMTTRN>"
                      "<STMTTRN><TRNAMT>-6.00<DTPOSTED>20260915120000<FITID>f<NAME>Fine</STMTTRN>"
                      "</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    auto st = parseOfxText(ofx).at(0);
    REQUIRE(st.txns.size() == 2);
    CHECK(st.txns[0].user == Date(20260930));
    CHECK(st.txns[1].posted == Date(20260915));
}

TEST_CASE("OFX: long values full of entities and deep nesting stay linear") {
    std::string amp;
    for (int i = 0; i < 13000; ++i) amp += "&amp;";  // 65,000 bytes: just within kMaxImportLineBytes
    std::string ofx = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST><STMTTRN><TRNAMT>-1.00<DTPOSTED>20260105<FITID>a<NAME>" + amp +
                      "</STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1>";
    for (int i = 0; i < 200000; ++i) ofx += "<A>";
    for (int i = 0; i < 200000; ++i) ofx += "</B>";
    ofx += "</OFX>";
    auto t0 = std::chrono::steady_clock::now();
    auto st = parseOfxText(ofx).at(0);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(st.txns.size() == 1);
    CHECK(st.txns[0].name == std::string(13000, '&'));
    CHECK(secs < 5.0);
    // a value longer than any statement holds (2 MB of entities) refuses the file, quickly
    for (int i = 0; i < 387000; ++i) amp += "&amp;";
    std::string huge = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST><STMTTRN><TRNAMT>-1.00<DTPOSTED>20260105<FITID>a<NAME>" + amp +
                       "</STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    CHECK_THROWS_AS(parseOfxText(huge), std::runtime_error);
}

// ---------------------------------------------------------------- credit cards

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
}  // namespace

TEST_CASE("Credit card OFX: charges increase what is owed, payments reduce it; balance = the statement's") {
    auto sts = parseOfxFile(kData + "/visa_sep.ofx");
    REQUIRE(sts.size() == 1);
    auto& st = sts[0];
    CHECK(st.creditCard);
    CHECK(st.acctId == "4000123456783391");
    CHECK(st.txns.size() == 9);
    REQUIRE(st.ledgerBalance);
    CHECK(*st.ledgerBalance == Money(-14735));

    Ledger l(":memory:");
    Id chk = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank, 500000);
    Id card = makeAccount(l, "Visa", AccountType::Liability, AccountKind::CreditCard, 0, "3391");
    REQUIRE(findAccountForStatement(l, st) == card);  // by the account number's last four
    CHECK_FALSE(statementRefusal(l, chk, st).empty());

    auto plan = planOfxImport(l, card, st);
    CHECK(plan.count(OfxAction::New) == 9);
    applyOfxImport(l, plan);
    CHECK(l.balance(card) == Money(-14735));          // raw: negative = owed
    CHECK(displayBalance(AccountType::Liability, l.balance(card)) == Money(14735));  // owes 147.35
    // a charge raised what is owed, the payment lowered it
    bool sawCharge = false, sawPayment = false;
    for (auto& r : l.registerRows(card)) {
        if (r.payee.find("Costco") != std::string::npos) { sawCharge = true; CHECK(r.amount == Money(-12847)); }
        if (r.amount == Money(50000)) sawPayment = true;
    }
    CHECK(sawCharge);
    CHECK(sawPayment);
    CHECK(l.balance(chk) == Money(500000));  // the payment's source is not touched
}

TEST_CASE("A card payment already imported from checking matches as the transfer, not a duplicate") {
    Ledger l(":memory:");
    Id chk = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank, 500000);
    Id card = makeAccount(l, "Visa", AccountType::Liability, AccountKind::CreditCard);
    Id unc = l.ensureAccount("Expenses:Uncategorized", AccountType::Expense);
    {
        // what a checking import left: the payment filed under Uncategorized
        Transaction t;
        t.date = Date(20260911);
        t.payee = "Card Services Autopay";
        Split a;
        a.accountId = chk;
        a.amount = Money(-50000);
        a.fitid = "CHK-0911";
        a.state = ClearState::Cleared;
        Split b;
        b.accountId = unc;
        b.amount = Money(50000);
        t.splits = {a, b};
        l.addTransaction(t);
    }
    int txns = l.transactionCount();
    auto st = parseOfxFile(kData + "/visa_sep.ofx")[0];
    auto plan = planOfxImport(l, card, st);
    int transfers = 0;
    for (auto& it : plan.items)
        if (it.transfer) {
            ++transfers;
            CHECK(it.action == OfxAction::Match);
            CHECK(it.transferFrom == chk);
            CHECK(it.src.amount == Money(50000));
        }
    CHECK(transfers == 1);
    CHECK(plan.count(OfxAction::New) == 8);
    applyOfxImport(l, plan);
    CHECK(l.transactionCount() == txns + 8);         // the payment was not added again
    CHECK(l.balance(card) == Money(-14735));          // still the statement's balance
    CHECK(l.balance(chk) == Money(450000));
    {
        // it is a transfer now: checking -500.00, card +500.00, nothing left under Uncategorized
        auto sid = l.findSplitByFitid(chk, "CHK-0911");
        REQUIRE(sid);
        auto q = l.db().prepare("SELECT txn_id FROM splits WHERE id=?");
        q.bind(1, *sid);
        REQUIRE(q.step());
        auto t = l.transaction(q.i64(0));
        REQUIRE(t);
        CHECK(t->splits.size() == 2);
        CHECK(t->amountFor(card) == Money(50000));
        CHECK(t->amountFor(unc).isZero());
    }
    // and the same statement again: everything is already imported
    auto again = planOfxImport(l, card, st);
    CHECK(again.count(OfxAction::Duplicate) == 9);
}

TEST_CASE("A loan statement: payments reduce the balance owed") {
    Ledger l(":memory:");
    Id loan = makeAccount(l, "Car Loan", AccountType::Liability, AccountKind::Loan, 1500000);  // owes 15,000.00
    CHECK(l.balance(loan) == Money(-1500000));
    OfxStatement st;
    st.acctType = "CREDITLINE";
    OfxTxn p;
    p.type = "PAYMENT";
    p.posted = Date(20260928);
    p.amount = Money(38666);
    p.fitid = "LN-0928";
    p.name = "PAYMENT RECEIVED";
    st.txns = {p};
    CHECK(statementRefusal(l, loan, st).empty());
    applyOfxImport(l, planOfxImport(l, loan, st));
    CHECK(displayBalance(AccountType::Liability, l.balance(loan)) == Money(1500000 - 38666));
}
