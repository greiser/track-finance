#include <catch2/catch_test_macros.hpp>

#include <sqlite3.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "AccountOps.h"
#include "InvImport.h"
#include "Invest.h"
#include "OfxImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

constexpr int64_t Q(int64_t whole) { return whole * kQtyScale; }
constexpr int64_t P(int64_t cents) { return cents * (kPriceScale / 100); }

Id newBrokerage(Ledger& l, const std::string& name = "Brokerage") {
    NewAccountSpec s;
    s.name = name;
    s.type = AccountType::Asset;
    s.kind = AccountKind::Investment;
    s.onBudget = false;
    return createAccount(l, s);
}

Id newChecking(Ledger& l, Money opening = Money(2000000)) {
    NewAccountSpec s;
    s.name = "Checking";
    s.type = AccountType::Asset;
    s.kind = AccountKind::Bank;
    s.openingBalance = opening;
    s.openingDate = Date(20260801);
    return createAccount(l, s);
}

const HoldingInfo* holding(const Portfolio& p, const std::string& sym) {
    for (auto& h : p.holdings)
        if (h.security.symbol == sym) return &h;
    return nullptr;
}

int64_t totalChanges(Ledger& l) { return sqlite3_total_changes(l.db().handle()); }

Money accountBalance(Ledger& l, const std::string& name) {
    auto* a = l.findAccount(name);
    return a ? l.balance(a->id) : Money();
}

InvStatement brokerageOfx() {
    auto sts = parseOfxInvestments(readFile(kData + "/brokerage_sep.ofx"));
    REQUIRE(sts.size() == 1);
    return sts[0];
}

void checkBooksBalance(Ledger& l) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM (SELECT txn_id FROM splits GROUP BY txn_id HAVING SUM(amount)<>0)");
    st.step();
    CHECK(st.i64(0) == 0);
}

}  // namespace

TEST_CASE("Parse brokerage_sep.ofx") {
    std::string text = readFile(kData + "/brokerage_sep.ofx");
    auto k = ofxKinds(text);
    CHECK(k.investment);
    CHECK_FALSE(k.bank);
    CHECK_FALSE(k.creditCard);
    auto kb = ofxKinds(readFile(kData + "/checking_sep.ofx"));
    CHECK(kb.bank);
    CHECK_FALSE(kb.investment);
    CHECK_FALSE(kb.creditCard);
    CHECK_THROWS_AS(parseOfxInvestments(readFile(kData + "/checking_sep.ofx")), std::runtime_error);

    auto st = brokerageOfx();
    CHECK(st.acctId == "7731-4402");
    CHECK(st.brokerId == "example-broker.com");
    CHECK(st.currency == "USD");
    CHECK(st.start == Date(20260901));
    CHECK(st.end == Date(20260930));
    CHECK(st.asOf == Date(20260930));
    REQUIRE(st.availCash);
    CHECK(*st.availCash == Money(481970));
    CHECK(st.notes.empty());
    REQUIRE(st.securities.size() == 3);
    auto* aapl = st.security("037833100");
    REQUIRE(aapl);
    CHECK(aapl->ticker == "AAPL");
    CHECK(aapl->name == "Apple Inc.");
    CHECK(aapl->uniqueIdType == "CUSIP");
    CHECK(aapl->price == P(17120));
    REQUIRE(st.items.size() == 10);
    auto& it = st.items;

    CHECK(it[0].action == InvAction::TransferIn);
    CHECK(it[0].fitid == "B0901-1");
    CHECK(it[0].date == Date(20260901));
    CHECK(it[0].amount == Money(1000000));
    CHECK(it[0].total == Money(1000000));
    CHECK(it[0].name == "TRANSFER FROM CHECKING");
    CHECK(it[0].rawType == "INVBANKTRAN CREDIT");
    CHECK(it[0].secKey.empty());

    CHECK(it[1].action == InvAction::Buy);
    CHECK(it[1].secKey == "922908769");
    CHECK(it[1].qty == Q(20));
    CHECK(it[1].price == P(25000));
    CHECK(it[1].commission == Money(0));
    CHECK(it[1].total == Money(-500000));
    CHECK(it[1].date == Date(20260903));
    CHECK(it[1].rawType == "BUYSTOCK");

    CHECK(it[2].action == InvAction::Buy);
    CHECK(it[2].secKey == "037833100");
    CHECK(it[2].qty == Q(10));
    CHECK(it[2].price == P(15000));
    CHECK(it[2].commission == Money(495));
    CHECK(it[2].total == Money(-150495));

    CHECK(it[3].action == InvAction::AddShares);
    CHECK(it[3].secKey == "594918104");
    CHECK(it[3].qty == Q(3));
    CHECK(it[3].amount == Money(90000));
    CHECK(it[3].total == Money(0));

    CHECK(it[4].action == InvAction::Buy);
    CHECK(it[4].qty == Q(5));
    CHECK(it[4].price == P(16000));
    CHECK(it[4].total == Money(-80495));

    CHECK(it[5].action == InvAction::Dividend);
    CHECK(it[5].secKey == "037833100");
    CHECK(it[5].amount == Money(390));
    CHECK(it[5].total == Money(390));
    CHECK(it[5].incomeKind == "DIV");

    CHECK(it[6].action == InvAction::Sell);
    CHECK(it[6].qty == Q(12));
    CHECK(it[6].price == P(17500));
    CHECK(it[6].commission == Money(495));
    CHECK(it[6].total == Money(209505));
    CHECK(it[6].rawType == "SELLSTOCK");

    CHECK(it[7].action == InvAction::Reinvest);
    CHECK(it[7].secKey == "922908769");
    CHECK(it[7].amount == Money(3000));
    CHECK(it[7].qty == 1176);
    CHECK(it[7].price == P(25510));
    CHECK(it[7].total == Money(0));

    CHECK(it[8].action == InvAction::Interest);
    CHECK(it[8].amount == Money(125));
    CHECK(it[8].total == Money(125));
    CHECK(it[8].fitid == "B0928-1");

    CHECK(it[9].action == InvAction::Dividend);
    CHECK(it[9].amount == Money(2940));
    CHECK(it[9].fitid == "D0929-1");

    Money cash;
    for (auto& x : it) cash += x.total;
    CHECK(cash == *st.availCash);
}

TEST_CASE("Investment OFX: plan and apply into a new account") {
    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    auto st = brokerageOfx();

    CHECK(invImportRefusal(l, inv).empty());
    auto refusal = invImportRefusal(l, chk);
    CHECK(refusal.find("Checking is a bank account") == 0);
    CHECK(refusal.find("investment account") != std::string::npos);
    CHECK_THROWS_AS(planInvImport(l, chk, st), std::invalid_argument);

    int64_t changes = totalChanges(l);
    auto rev = l.revision();
    int txns = l.transactionCount();
    size_t accts = l.accounts().size();
    auto plan = planInvImport(l, inv, st);
    CHECK(totalChanges(l) == changes);
    CHECK(l.revision() == rev);
    CHECK(l.transactionCount() == txns);
    CHECK(l.accounts().size() == accts);
    CHECK(securities(l).empty());

    CHECK(plan.accountId == inv);
    CHECK(plan.count(InvImportAction::New) == 10);
    CHECK(plan.count(InvImportAction::Duplicate) == 0);
    REQUIRE(plan.securities.size() == 3);
    for (auto& s : plan.securities) {
        CHECK(s.securityId == kNoId);
        CHECK(s.matchedBy.empty());
    }
    CHECK(plan.securities[0].symbol == "VTI");
    CHECK(plan.securities[0].type == SecurityType::ETF);  // known ticker beats STOCKINFO
    CHECK(plan.securities[0].name == "Vanguard Total Stock Market ETF");
    CHECK(plan.securities[1].symbol == "AAPL");
    CHECK(plan.securities[2].symbol == "MSFT");
    CHECK(plan.securities[2].name == "Microsoft Corp.");
    for (auto& i : plan.items) CHECK(i.error.empty());
    CHECK(plan.items[0].otherAccountId == chk);  // "TRANSFER FROM CHECKING"

    auto res = applyInvImport(l, plan);
    CHECK(res.added == 10);
    CHECK(res.securitiesCreated == 3);
    CHECK(res.duplicates == 0);
    CHECK(res.matched == 0);
    checkBooksBalance(l);

    auto p = portfolio(l, inv);
    CHECK(p.cash == Money(481970));
    auto* vti = holding(p, "VTI");
    auto* aapl = holding(p, "AAPL");
    auto* msft = holding(p, "MSFT");
    REQUIRE(vti);
    REQUIRE(aapl);
    REQUIRE(msft);
    CHECK(vti->qty == Q(20) + 1176);
    CHECK(vti->cost == Money(503000));
    CHECK(aapl->qty == Q(3));
    CHECK(aapl->cost == Money(48297));
    CHECK(msft->qty == Q(3));
    CHECK(msft->cost == Money(90000));
    CHECK(p.realized == Money(26812));
    CHECK(accountBalance(l, "Income:Dividends") == Money(-6330));
    CHECK(accountBalance(l, "Income:Interest") == Money(-125));
    CHECK(accountBalance(l, "Income:Capital Gains") == Money(-26812));
    CHECK(l.balance(chk) == Money(1000000));

    auto h = findHoldingAccount(l, inv, findSecurity(l, "AAPL")->id);
    REQUIRE(h);
    auto lots = holdingLots(l, *h);
    CHECK(lots.realized == Money(26812));

    // CUSIPs remembered; FITIDs stamped and cleared
    CHECK(l.meta("sec_uid:CUSIP:037833100") == std::to_string(findSecurity(l, "AAPL")->id));
    auto cashSplit = l.findSplitByFitid(inv, "T0922-1");
    REQUIRE(cashSplit);
    auto stq = l.db().prepare("SELECT state FROM splits WHERE id=?");
    stq.bind(1, *cashSplit);
    REQUIRE(stq.step());
    CHECK(stq.str(0) == "c");
    // a reinvestment has no cash split: the FITID sits on the holding split
    auto vh = findHoldingAccount(l, inv, findSecurity(l, "VTI")->id);
    REQUIRE(vh);
    CHECK(l.findSplitByFitid(*vh, "R0925-1"));

    SECTION("re-importing the same file finds every item") {
        int before = l.transactionCount();
        auto again = planInvImport(l, inv, st);
        CHECK(again.count(InvImportAction::Duplicate) == 10);
        for (auto& i : again.items) {
            CHECK(i.matchedBy == "FITID");
            CHECK_FALSE(i.include);
        }
        for (auto& s : again.securities) CHECK(s.securityId != kNoId);
        auto r2 = applyInvImport(l, again);
        CHECK(r2.added == 0);
        CHECK(r2.duplicates == 10);
        CHECK(r2.securitiesCreated == 0);
        CHECK(l.transactionCount() == before);
    }
}

TEST_CASE("Investment OFX: a dividend entered by hand is a duplicate") {
    Ledger l(":memory:");
    newChecking(l);
    Id inv = newBrokerage(l);
    Security s;
    s.symbol = "VTI";
    Id vti = createSecurity(l, s);
    InvTxn t;
    t.accountId = inv;
    t.action = InvAction::Dividend;
    t.securityId = vti;
    t.amount = Money(2940);
    t.date = Date(20260929);
    recordInvTxn(l, t, true);

    auto plan = planInvImport(l, inv, brokerageOfx());
    CHECK(plan.count(InvImportAction::Duplicate) == 1);
    CHECK(plan.count(InvImportAction::New) == 9);
    auto& d = plan.items[9];
    CHECK(d.action == InvImportAction::Duplicate);
    CHECK(d.matchedBy == "same date, action, security, shares and amount");
    CHECK_FALSE(d.include);
    // VTI exists: matched by its ticker
    CHECK(plan.securities[0].securityId == vti);
    CHECK(plan.securities[0].matchedBy == "ticker");

    auto r = applyInvImport(l, plan);
    CHECK(r.added == 9);
    CHECK(r.duplicates == 1);
    CHECK(r.securitiesCreated == 2);
    CHECK(accountBalance(l, "Income:Dividends") == Money(-6330));
    CHECK(portfolio(l, inv).cash == Money(481970));
}

TEST_CASE("Investment OFX: a remembered CUSIP of a renamed security asks the user, then matches") {
    Ledger l(":memory:");
    newChecking(l);
    Id inv = newBrokerage(l);
    Security s;
    s.symbol = "APPLE-OLD";
    s.name = "Something else";
    Id id = createSecurity(l, s);
    l.setMeta("sec_uid:CUSIP:037833100", std::to_string(id));
    auto plan = planInvImport(l, inv, brokerageOfx());
    const InvPlanSecurity* aapl = nullptr;
    for (auto& ps : plan.securities)
        if (ps.key == "037833100") aapl = &ps;
    REQUIRE(aapl);
    // the file's ticker (AAPL) is not the remembered security's symbol: the id never wins on its own
    CHECK(aapl->securityId == kNoId);
    CHECK(aapl->candidates == std::vector<Id>{id});
    int k = static_cast<int>(aapl - plan.securities.data());
    CHECK(chooseInvSecurity(l, plan, k, id).empty());
    CHECK(plan.securities[static_cast<size_t>(k)].securityId == id);
    CHECK(plan.securities[static_cast<size_t>(k)].symbol == "APPLE-OLD");
    CHECK(plan.securities[static_cast<size_t>(k)].uidMemory == InvUidMemory::Known);
}

TEST_CASE("Investment OFX: a transfer already entered from checking is matched") {
    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    InvTxn t;
    t.accountId = inv;
    t.action = InvAction::TransferIn;
    t.amount = Money(1000000);
    t.otherAccountId = chk;
    t.date = Date(20260902);
    Id txn = recordInvTxn(l, t, true);

    auto plan = planInvImport(l, inv, brokerageOfx());
    CHECK(plan.count(InvImportAction::Match) == 1);
    CHECK(plan.items[0].action == InvImportAction::Match);
    CHECK(plan.items[0].matchedTxnId == txn);
    auto r = applyInvImport(l, plan);
    CHECK(r.matched == 1);
    CHECK(r.added == 9);
    CHECK(l.findSplitByFitid(inv, "B0901-1") == plan.items[0].matchedSplitId);
    CHECK(portfolio(l, inv).cash == Money(481970));
    CHECK(l.balance(chk) == Money(1000000));
}

TEST_CASE("Investment import: a holding resolves to its account; other accounts are refused") {
    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    auto plan = planInvImport(l, inv, brokerageOfx());
    applyInvImport(l, plan);
    auto h = findHoldingAccount(l, inv, findSecurity(l, "AAPL")->id);
    REQUIRE(h);
    CHECK(invImportRefusal(l, *h).empty());
    CHECK(planInvImport(l, *h, brokerageOfx()).accountId == inv);
    CHECK_FALSE(invImportRefusal(l, chk).empty());
    CHECK_FALSE(invImportRefusal(l, l.findAccount("Income:Dividends")->id).empty());
    InvPlan wrong = plan;
    wrong.accountId = chk;
    CHECK_THROWS_AS(applyInvImport(l, wrong), std::invalid_argument);
}

TEST_CASE("Investment import is all or nothing") {
    Ledger l(":memory:");
    newChecking(l);
    Id inv = newBrokerage(l);
    auto plan = planInvImport(l, inv, brokerageOfx());
    plan.securities[2].symbol = "";  // MSFT: no symbol
    revalidateInvPlan(l, plan);
    CHECK_FALSE(plan.items[3].error.empty());
    CHECK(plan.items[2].error.empty());
    int txns = l.transactionCount();
    size_t accts = l.accounts().size();
    CHECK_THROWS_AS(applyInvImport(l, plan), std::invalid_argument);
    CHECK(l.transactionCount() == txns);
    CHECK(l.accounts().size() == accts);
    CHECK(securities(l).empty());

    // a failure in the middle of writing (a sale of shares that are not there) rolls everything back
    auto plan2 = planInvImport(l, inv, brokerageOfx());
    plan2.items[2].include = false;  // the first AAPL buy: the sale of 12 now oversells
    plan2.items[4].include = false;
    try {
        applyInvImport(l, plan2);
        FAIL("expected a refusal");
    } catch (const std::invalid_argument& e) {
        CHECK(std::string(e.what()).find("09/22/2026 Sell 12 AAPL: ") == 0);
    }
    CHECK(l.transactionCount() == txns);
    CHECK(l.accounts().size() == accts);
    CHECK(securities(l).empty());
    CHECK(l.meta("sec_uid:CUSIP:037833100").empty());
}

TEST_CASE("QIF investment register: brokerage_sep.qif") {
    std::string text = readFile(kData + "/brokerage_sep.qif");
    CHECK(qifIsInvestment(text));
    CHECK_FALSE(qifIsInvestment(readFile(kData + "/sample.qif")));
    auto st = parseQifInvestments(text);
    CHECK(st.acctId == "Rollover IRA");
    REQUIRE(st.items.size() == 9);
    CHECK(st.notes.empty());
    REQUIRE(st.securities.size() == 2);
    CHECK(st.securities[0].ticker == "VTI");
    CHECK(st.securities[0].type == SecurityType::ETF);
    CHECK(st.items[0].action == InvAction::TransferIn);
    CHECK(st.items[0].transferAccount == "Checking");
    CHECK(st.items[0].amount == Money(500000));
    CHECK(st.items[1].action == InvAction::Buy);
    CHECK(st.items[1].secKey == "Vanguard Total Stock Market ETF");
    CHECK(st.items[1].total == Money(-250000));
    CHECK(st.items[2].commission == Money(495));
    CHECK(st.items[4].action == InvAction::Sell);
    CHECK(st.items[4].total == Money(69505));
    CHECK(st.items[5].action == InvAction::Reinvest);
    CHECK(st.items[5].qty == 588);
    CHECK(st.items[7].action == InvAction::Fee);
    CHECK(st.items[8].action == InvAction::TransferOut);
    CHECK(st.items[8].total == Money(-50000));
    for (auto& i : st.items) CHECK(i.fitid.rfind("qif:", 0) == 0);
    CHECK(st.items[0].fitid.size() == 20);
    // stable ids: parsing again gives the same
    auto st2 = parseQifInvestments(text);
    for (size_t i = 0; i < st.items.size(); ++i) CHECK(st.items[i].fitid == st2.items[i].fitid);

    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l, "Rollover IRA");
    auto plan = planInvImport(l, inv, st);
    CHECK(plan.count(InvImportAction::New) == 9);
    REQUIRE(plan.securities.size() == 2);
    CHECK(plan.securities[0].symbol == "VTI");
    CHECK(plan.securities[1].symbol == "AAPL");
    CHECK(plan.items[0].otherAccountId == chk);
    CHECK(plan.items[8].otherAccountId == chk);
    auto r = applyInvImport(l, plan);
    CHECK(r.added == 9);
    checkBooksBalance(l);
    auto p = portfolio(l, inv);
    CHECK(p.cash == Money(118355));
    auto* aapl = holding(p, "AAPL");
    auto* vti = holding(p, "VTI");
    REQUIRE(aapl);
    REQUIRE(vti);
    CHECK(aapl->qty == Q(6));
    CHECK(aapl->cost == Money(90297));
    CHECK(vti->qty == Q(10) + 588);
    CHECK(vti->cost == Money(251500));
    CHECK(p.realized == Money(9307));
    CHECK(accountBalance(l, "Income:Dividends") == Money(-1760));
    CHECK(accountBalance(l, "Income:Interest") == Money(-85));
    CHECK(accountBalance(l, "Expenses:Investment Fees") == Money(1000));
    CHECK(l.balance(chk) == Money(2000000 - 500000 + 50000));

    auto again = planInvImport(l, inv, parseQifInvestments(text));
    CHECK(again.count(InvImportAction::Duplicate) == 9);
}

TEST_CASE("QIF investment: X actions expand to a transfer and the action") {
    std::string text =
        "!Type:Invst\n"
        "D9/3/2026\nNBuyX\nYVTI\nI250.00\nQ4\nT1,000.00\nL[Checking]\n$1,000.00\n^\n"
        "D9/20/2026\nNDivX\nYVTI\nT12.00\nL[Checking]\n$12.00\n^\n"
        "D9/21/2026\nNGrant\nYVTI\n^\n";
    CHECK(qifIsInvestment(text));
    auto st = parseQifInvestments(text);
    REQUIRE(st.items.size() == 4);
    CHECK(st.items[0].action == InvAction::TransferIn);
    CHECK(st.items[0].amount == Money(100000));
    CHECK(st.items[0].transferAccount == "Checking");
    CHECK(st.items[1].action == InvAction::Buy);
    CHECK(st.items[1].qty == Q(4));
    CHECK(st.items[0].group == st.items[1].group);
    CHECK(st.items[0].group >= 0);
    CHECK(st.items[0].fitid != st.items[1].fitid);
    CHECK(st.items[2].action == InvAction::Dividend);
    CHECK(st.items[3].action == InvAction::TransferOut);
    CHECK(st.items[3].group == st.items[2].group);
    CHECK(st.items[2].group != st.items[0].group);
    REQUIRE(st.notes.size() == 1);
    CHECK(st.notes[0].find("Grant") != std::string::npos);

    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    auto plan = planInvImport(l, inv, st);
    REQUIRE(plan.securities.size() == 1);
    CHECK(plan.securities[0].symbol == "VTI");  // a ticker-looking Y
    CHECK(plan.securities[0].name == "Vanguard Total Stock Market ETF");
    applyInvImport(l, plan);
    auto p = portfolio(l, inv);
    CHECK(p.cash == Money(0));
    CHECK(l.balance(chk) == Money(2000000 - 100000 + 1200));
    REQUIRE(holding(p, "VTI"));
    CHECK(holding(p, "VTI")->qty == Q(4));
}

TEST_CASE("Investment OFX: split and transfer out (XML 2.x)") {
    std::string text =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<?OFX OFXHEADER=\"200\" VERSION=\"220\"?>\n"
        "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><DTASOF>20261031</DTASOF><CURDEF>USD</CURDEF>"
        "<INVACCTFROM><BROKERID>b.com</BROKERID><ACCTID>99</ACCTID></INVACCTFROM>"
        "<INVTRANLIST><DTSTART>20261001</DTSTART><DTEND>20261031</DTEND>"
        "<BUYSTOCK><INVBUY><INVTRAN><FITID>X1</FITID><DTTRADE>20261001</DTTRADE><MEMO></MEMO></INVTRAN>"
        "<SECID><UNIQUEID>111</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>"
        "<UNITS>10</UNITS><UNITPRICE>100</UNITPRICE><COMMISSION>0</COMMISSION><TOTAL>-1000</TOTAL></INVBUY>"
        "<BUYTYPE>BUY</BUYTYPE></BUYSTOCK>"
        "<SPLIT><INVTRAN><FITID>X2</FITID><DTTRADE>20261010</DTTRADE></INVTRAN>"
        "<SECID><UNIQUEID>111</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>"
        "<OLDUNITS>10</OLDUNITS><NEWUNITS>20</NEWUNITS><NUMERATOR>2</NUMERATOR><DENOMINATOR>1</DENOMINATOR></SPLIT>"
        "<TRANSFER><INVTRAN><FITID>X3</FITID><DTTRADE>20261020</DTTRADE></INVTRAN>"
        "<SECID><UNIQUEID>111</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>"
        "<UNITS>-5</UNITS><TFERACTION>OUT</TFERACTION><POSTYPE>LONG</POSTYPE></TRANSFER>"
        "<CLOSUREOPT><INVTRAN><FITID>X4</FITID><DTTRADE>20260904</DTTRADE></INVTRAN></CLOSUREOPT>"
        "<INVBANKTRAN><STMTTRN><TRNTYPE>DEBIT</TRNTYPE><DTPOSTED>20261001</DTPOSTED><TRNAMT>-1000</TRNAMT>"
        "<FITID>X5</FITID><NAME>Wire &amp; transfer</NAME></STMTTRN></INVBANKTRAN>"
        "</INVTRANLIST></INVSTMTRS></INVSTMTTRNRS></INVSTMTMSGSRSV1>"
        "<SECLISTMSGSRSV1><SECLIST><STOCKINFO><SECINFO><SECID><UNIQUEID>111</UNIQUEID><UNIQUEIDTYPE>CUSIP</UNIQUEIDTYPE></SECID>"
        "<SECNAME>NVIDIA Corporation</SECNAME><TICKER>NVDA</TICKER></SECINFO></STOCKINFO></SECLIST></SECLISTMSGSRSV1></OFX>";
    auto k = ofxKinds(text);
    CHECK(k.investment);
    CHECK_FALSE(k.bank);
    auto sts = parseOfxInvestments(text);
    REQUIRE(sts.size() == 1);
    auto& st = sts[0];
    REQUIRE(st.items.size() == 4);
    CHECK(st.items[1].action == InvAction::Split);
    CHECK(st.items[1].splitNum == 2);
    CHECK(st.items[1].splitDen == 1);
    CHECK(st.items[2].action == InvAction::RemoveShares);
    CHECK(st.items[2].qty == Q(5));
    CHECK(st.items[3].action == InvAction::TransferOut);
    CHECK(st.items[3].name == "Wire & transfer");
    REQUIRE(st.notes.size() == 1);
    CHECK(st.notes[0] == "Skipped 1 option exercise (CLOSUREOPT) on 09/04/2026: not supported");

    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    auto plan = planInvImport(l, inv, st);
    CHECK(plan.items[3].otherAccountId == chk);  // the first bank account
    auto r = applyInvImport(l, plan);
    CHECK(r.added == 4);
    auto p = portfolio(l, inv);
    auto* h = holding(p, "NVDA");
    REQUIRE(h);
    CHECK(h->qty == Q(15));      // 10 bought, split 2-for-1 = 20, 5 transferred out
    CHECK(h->cost == Money(75000));  // 1,000 basis halved per share: 15 x 50
    CHECK(p.cash == Money(-200000));  // the buy and the wire out; nothing came in
    CHECK(l.balance(chk) == Money(2000000 + 100000));
    checkBooksBalance(l);
}

TEST_CASE("Investment parsers survive hostile input") {
    std::string deep;
    for (int i = 0; i < 5000; ++i) deep += "<A>";
    deep += "<INVSTMTRS><INVTRANLIST><BUYSTOCK><UNITS>1";
    CHECK_NOTHROW(parseOfxInvestments(deep));
    CHECK_THROWS_AS(parseOfxInvestments("<OFX><BANKMSGSRSV1><STMTRS></STMTRS>"), std::runtime_error);
    CHECK_THROWS_AS(parseOfxInvestments("garbage"), std::runtime_error);
    auto st = parseQifInvestments("!Type:Invst\nDnot a date\nNBuy\n^\nNWhatever\n^\n");
    CHECK(st.items.empty());
    CHECK(st.notes.size() == 2);
}
