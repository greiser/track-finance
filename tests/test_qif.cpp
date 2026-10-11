#include <catch2/catch_test_macros.hpp>

#include <chrono>

#include "AccountOps.h"
#include "CsvImport.h"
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

TEST_CASE("Net worth roll-forward on sample.qif ties to income, expenses and opening balances") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    auto net = [&](const std::unordered_map<Id, Money>& own) {
        Money n;
        for (auto& [id, m] : own) {
            auto* a = l.account(id);
            if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) n += m;  // liabilities raw negative
        }
        return n;
    };
    auto flows = [&](const std::unordered_map<Id, Money>& from, const std::unordered_map<Id, Money>& to, AccountType t) {
        Money s;
        for (auto& a : l.accounts()) {
            if (a.type != t) continue;
            auto i = to.find(a.id), j = from.find(a.id);
            s += (i == to.end() ? Money() : i->second) - (j == from.end() ? Money() : j->second);
        }
        return s;
    };

    // Opening position = the three opening balances only, not Jan 1's rent and card purchase.
    auto open = l.balancesBroughtForward(Date(20260101));
    CHECK(net(open) == Money(421837 + 1250000 - 61240));  // 16,105.97
    CHECK(net(l.allBalances(Date(20260101))) == Money(1388549));  // end of Jan 1 includes rent 2,150 + 70.48
    CHECK(open[l.findAccount("Assets:Checking")->id] == Money(421837));
    CHECK(open[l.findAccount("Liabilities:Credit Card")->id] == Money(-61240));

    // A mid-year period opens at the prior month end (no opening entries on Jul 1).
    CHECK(net(l.balancesBroughtForward(Date(20260701))) == net(l.allBalances(Date(20260630))));

    // Every month: change in net worth == income - expenses (no further equity entries).
    auto prev = open;
    Money totalIncome, totalExpense;
    for (int k = 202601; k <= 202609; k = monthKeyAdd(k, 1)) {
        auto cur = l.allBalances(Date(k * 100 + 1).lastOfMonth());
        Money income = -flows(prev, cur, AccountType::Income);
        Money expense = flows(prev, cur, AccountType::Expense);
        Money equity = -flows(prev, cur, AccountType::Equity);
        INFO("month " << k);
        CHECK(equity.isZero());
        CHECK(net(cur) - net(prev) == income - expense);
        totalIncome += income;
        totalExpense += expense;
        prev = cur;
    }
    CHECK(net(prev) == Money(4024239));                         // Sep 30 net worth 40,242.39
    CHECK(net(prev) - net(open) == Money(2413642));             // YTD change 24,136.42
    CHECK(totalIncome - totalExpense == Money(2413642));
    // January: 9,654.44 income - 7,320.16 expenses (2,312.50 of it payroll tax) = +2,334.28
    auto jan = l.allBalances(Date(20260131));
    CHECK(net(jan) - net(open) == Money(233428));
}

TEST_CASE("A one-register QIF card statement is reviewed like OFX: charges owed, payment reduces, re-import recognised") {
    const std::string text =
        "!Type:CCard\n"
        "D9/02/2026\nT-45.20\nPSHELL OIL\n^\n"
        "D9/12/2026\nT500.00\nPPAYMENT THANK YOU\n^\n"
        "D9/15/2026\nT-14.99\nPNETFLIX.COM\nLEntertainment\n^\n"
        "D9/15/2026\nT-14.99\nPNETFLIX.COM\n^\n";
    auto st = qifAsStatement(text);
    REQUIRE(st);
    CHECK(st->creditCard);
    REQUIRE(st->txns.size() == 4);
    CHECK(st->txns[0].amount == Money(-4520));
    CHECK(st->txns[1].amount == Money(50000));
    CHECK(st->txns[2].category == "Entertainment");
    CHECK(st->txns[2].fitid != st->txns[3].fitid);  // the 2nd identical record is another item
    CHECK(st->start == Date(20260902));
    CHECK(st->end == Date(20260915));
    CHECK(qifAsStatement(text) ->txns[3].fitid == st->txns[3].fitid);  // stable

    // whole books, split records and investment registers are not statements
    CHECK_FALSE(qifAsStatement("!Account\nNChecking\nTBank\n^\n!Type:Bank\nD9/1/2026\nT-1.00\n^\n"));
    CHECK_FALSE(qifAsStatement("!Type:Bank\nD9/1/2026\nT-10.00\nSFood\n$-10.00\n^\n"));
    CHECK_FALSE(qifAsStatement("!Type:Invst\nD9/1/2026\nNBuy\n^\n"));
    CHECK_FALSE(qifAsStatement("!Type:Bank\nD9/1/2026\nT-1.00\n^\n!Type:CCard\nD9/1/2026\nT-1.00\n^\n"));

    Ledger l(":memory:");
    NewAccountSpec s;
    s.name = "Visa";
    s.type = AccountType::Liability;
    s.kind = AccountKind::CreditCard;
    Id card = createAccount(l, s);
    auto plan = csv::planCsvImport(l, card, *st);
    CHECK(plan.count(OfxAction::New) == 4);
    applyOfxImport(l, plan);
    CHECK(l.balance(card) == Money(-4520 + 50000 - 1499 - 1499));
    CHECK(csv::planCsvImport(l, card, *st).count(OfxAction::Duplicate) == 4);
}
