#include <catch2/catch_test_macros.hpp>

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
