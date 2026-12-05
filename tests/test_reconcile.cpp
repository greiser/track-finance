#include <catch2/catch_test_macros.hpp>

#include "OfxImport.h"
#include "QifImport.h"
#include "Reconcile.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

TEST_CASE("Reconcile September after OFX import") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    Id chk = l.findAccount("Assets:Checking")->id;
    auto st = parseOfxFile(kData + "/checking_sep.ofx")[0];
    applyOfxImport(l, planOfxImport(l, chk, st));

    auto sug = ReconcileSession::suggestedStatement(l, chk);
    REQUIRE(sug);
    CHECK(sug->first == Date(20260930));
    CHECK(sug->second == Money(1482428));

    ReconcileSession s(l, chk, sug->first, sug->second);
    CHECK(s.opening() == Money(1429602));
    // OFX-matched/added items start checked => balanced immediately
    CHECK(s.difference().isZero());
    CHECK(s.checkedDeposits() == Money(693308));
    CHECK(s.checkedWithdrawals() == Money(-640482));
    // the outstanding check #1051 is offered but unchecked
    bool found1051 = false;
    for (auto& it : s.items())
        if (it.num == "1051") {
            found1051 = true;
            CHECK_FALSE(it.checked);
            CHECK(it.amount == Money(-15000));
        }
    CHECK(found1051);
    // bank-to-book proof: statement 14,824.28 - outstanding #1051 150.00 = register 14,674.28
    CHECK(s.outstandingWithdrawals() == Money(-15000));
    CHECK(s.outstandingDeposits() == Money(0));
    CHECK(s.outstandingCount(false) == 1);
    CHECK(s.outstandingCount(true) == 0);
    CHECK(s.bookBalance() == Money(1467428));
    CHECK(s.adjustedBankBalance() == s.bookBalance());
    CHECK(l.balance(chk) == Money(1467428));
    s.finish();
    CHECK(l.reconciledBalance(chk) == Money(1482428));
    CHECK(l.lastReconciliation(chk)->second == Money(1482428));
    // only #1051 remains unreconciled
    CHECK(s.items().size() == 1);
}

TEST_CASE("Manual reconcile without OFX") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    Id chk = l.findAccount("Assets:Checking")->id;
    // statement excludes the rebate (not in register) => target = 14824.28 - 3.00
    ReconcileSession s(l, chk, Date(20260930), Money(1482128));
    CHECK(s.opening() == Money(1429602));
    CHECK(s.difference() == Money(1482128 - 1429602));
    s.checkAllThrough(Date(20260930));
    // all September register items checked includes the outstanding check
    CHECK(s.difference() == Money(1482128) - Money(1467128));  // = +150.00, the outstanding check
    for (size_t i = 0; i < s.items().size(); ++i)
        if (s.items()[i].num == "1051") s.setChecked(i, false);
    CHECK(s.balanced());
    CHECK_THROWS(ReconcileSession(l, chk, Date(20260930), Money(1)).finish());
    s.finish();
    CHECK(l.reconciledBalance(chk) == Money(1482128));
}

TEST_CASE("Finish and Finish later treat unticked items alike") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    Id chk = l.findAccount("Assets:Checking")->id;
    auto stateOf = [&](Id split) {
        auto q = l.db().prepare("SELECT state FROM splits WHERE id=?");
        q.bind(1, split);
        q.step();
        return q.str(0);
    };
    // every unreconciled split cleared, then reconcile through mid-September
    {
        ReconcileSession all(l, chk, Date(20260930), Money(0));
        for (auto& it : all.items()) l.setSplitState(it.splitId, ClearState::Cleared);
    }
    for (int pass = 0; pass < 2; ++pass) {
        ReconcileSession s(l, chk, Date(20260915), Money(0));
        Id unticked = kNoId, after = kNoId;
        for (size_t i = 0; i < s.items().size(); ++i) {
            auto& it = s.items()[i];
            if (it.afterStatement) {
                CHECK_FALSE(it.checked);  // cleared, but after the statement: starts unticked
                after = it.splitId;
            } else if (unticked == kNoId) {
                CHECK(it.checked);  // cleared within the statement: starts ticked
                unticked = it.splitId;
                s.setChecked(i, false);
            }
        }
        REQUIRE(unticked != kNoId);
        REQUIRE(after != kNoId);
        if (pass == 0) s.postpone();
        else s.finish(true);
        CHECK(stateOf(unticked) == "n");  // unticked within the statement: not on it
        CHECK(stateOf(after) == "c");     // after the statement: left as it was
        l.setSplitState(unticked, ClearState::Cleared);
    }
}
