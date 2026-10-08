#include <catch2/catch_test_macros.hpp>

#include <chrono>

#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

TEST_CASE("Import data/sample.qif: counts and ending balances") {
    Ledger l(":memory:");
    auto t0 = std::chrono::steady_clock::now();
    auto r = importQifFile(l, kData + "/sample.qif");
    auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    INFO("import took " << secs << " s");
    CHECK(r.warnings.empty());
    CHECK(r.recordsRead == 511);
    CHECK(r.transfersPaired == 20);
    CHECK(r.transactionsCreated == 491);
    CHECK(l.transactionCount() == 491);

    auto* chk = l.findAccount("Assets:Checking");
    auto* sav = l.findAccount("Assets:Savings");
    auto* cc = l.findAccount("Liabilities:Credit Card");
    REQUIRE(chk);
    REQUIRE(sav);
    REQUIRE(cc);
    CHECK(chk->kind == AccountKind::Bank);
    CHECK(cc->kind == AccountKind::CreditCard);
    CHECK(l.balance(chk->id) == Money(1467128));
    CHECK(l.balance(sav->id) == Money(2665027));
    CHECK(l.balance(cc->id) == Money(-107916));
    CHECK(l.splitCount(chk->id) == 149);
    CHECK(l.splitCount(sav->id) == 21);
    CHECK(l.splitCount(cc->id) == 341);

    // opening balances land in equity
    auto* ob = l.findAccount("Equity:Opening Balances");
    REQUIRE(ob);
    CHECK(l.balance(ob->id) == Money(-(421837 + 1250000 - 61240)));

    // categories got Income:/Expenses: prefixes
    CHECK(l.findAccount("Expenses:Food:Groceries"));
    CHECK(l.findAccount("Income:Salary"));
    CHECK(l.findAccount("Expenses:Taxes:Federal"));
    CHECK(l.account(l.findAccount("Income:Salary")->id)->type == AccountType::Income);

    // lowest point checking: 1418.68 on Jan 12
    Money low(1LL << 40);
    Date lowDate;
    for (auto& row : l.registerRows(chk->id))
        if (row.balance < low) { low = row.balance; lowDate = row.date; }
    CHECK(low == Money(141868));
    CHECK(lowDate == Date(20260112));

    // reconciled through Aug 31 = September statement opening balance
    CHECK(l.reconciledBalance(chk->id) == Money(1429602));

    // paycheck split: 6 splits (checking + salary + 4 taxes + health) = 7
    auto rows = l.registerRows(chk->id);
    bool foundPay = false;
    for (auto& row : rows)
        if (row.payee == "Northwind Analytics" && row.date == Date(20260115)) {
            foundPay = true;
            CHECK(row.splitCount == 7);
            CHECK(row.counterName == "-- Split Transaction --");
        }
    CHECK(foundPay);

    // books balance overall
    Money total;
    for (auto& [id, m] : l.allBalances()) total += m;
    CHECK(total.isZero());
}

TEST_CASE("QIF transfer pairing and splits from text") {
    const char* qif =
        "!Account\nNChk\nTBank\n^\n!Type:Bank\n"
        "D1/2/2026\nT-100.00\nPMove\nL[Sav]\n^\n"
        "D1/3/2026\nT-60.00\nPStore\nSFood\n$-40.00\nSHome\nEbulbs\n$-20.00\n^\n"
        "!Account\nNSav\nTBank\n^\n!Type:Bank\n"
        "D1/2/2026\nT100.00\nPMove\nCX\nL[Chk]\n^\n";
    Ledger l(":memory:");
    auto r = importQifText(l, qif);
    CHECK(r.transactionsCreated == 2);
    CHECK(r.transfersPaired == 1);
    CHECK(l.balance(l.findAccount("Assets:Chk")->id) == Money(-16000));
    CHECK(l.balance(l.findAccount("Assets:Sav")->id) == Money(10000));
    CHECK(l.balance(l.findAccount("Expenses:Home")->id) == Money(2000));
    // mirror's cleared flag applied to the savings split
    auto sav = l.findAccount("Assets:Sav")->id;
    CHECK(l.registerRows(sav)[0].state == ClearState::Reconciled);
}
