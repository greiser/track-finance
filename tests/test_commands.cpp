#include <catch2/catch_test_macros.hpp>

#include "Commands.h"
#include "OfxImport.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

TEST_CASE("Undo/redo fine-grained and snapshot commands") {
    Ledger l(":memory:");
    CommandStack cs(l);
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
    Id food = l.ensureAccount("Expenses:Food", AccountType::Expense);
    Transaction t;
    t.date = Date(20260301);
    t.payee = "Market";
    t.splits = {{0, 0, chk, Money(-500)}, {0, 0, food, Money(500)}};
    cs.run(makeAddTransaction(t));
    CHECK(l.transactionCount() == 1);
    cs.undo();
    CHECK(l.transactionCount() == 0);
    cs.redo();
    CHECK(l.transactionCount() == 1);
    CHECK(l.balance(chk) == Money(-500));

    cs.run(makeSetBudget(food, 202603, Money(), Money(20000)));
    CHECK(l.budgetAssigned(food, 202603) == Money(20000));
    cs.undo();
    CHECK(l.budgetAssigned(food, 202603).isZero());

    cs.run(makeSnapshot("Import QIF", [&](Ledger& led) { importQifFile(led, kData + "/sample.qif"); }));
    CHECK(l.transactionCount() == 492);
    cs.undo();
    CHECK(l.transactionCount() == 1);
    CHECK(l.findAccount("Assets:Savings") == nullptr);
    cs.redo();
    CHECK(l.transactionCount() == 492);
    CHECK(l.findAccount("Assets:Savings") != nullptr);
}
