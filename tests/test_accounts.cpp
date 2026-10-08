#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

#include "AccountOps.h"
#include "Budget.h"
#include "Commands.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {
NewAccountSpec jointChecking() {
    NewAccountSpec s;
    s.name = "Joint Checking";
    s.type = AccountType::Asset;
    s.kind = AccountKind::Bank;
    s.openingBalance = Money(250000);
    s.openingDate = Date(20261001);
    return s;
}
}  // namespace

TEST_CASE("Create account with opening balance against Equity:Opening Balances") {
    Ledger l(":memory:");
    Id id = createAccount(l, jointChecking());
    auto* a = l.account(id);
    REQUIRE(a);
    CHECK(a->fullName == "Assets:Joint Checking");
    CHECK(a->kind == AccountKind::Bank);
    CHECK(a->onBudget);
    CHECK(l.balance(id) == Money(250000));
    auto* ob = l.findAccount("Equity:Opening Balances");
    REQUIRE(ob);
    CHECK(l.balance(ob->id) == Money(-250000));
    CHECK(displayBalance(AccountType::Equity, l.balance(ob->id)) == Money(250000));
    auto rows = l.registerRows(id);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].date == Date(20261001));
    CHECK(rows[0].payee == "Opening Balance");
    CHECK(rows[0].state == ClearState::Cleared);
    // Opening balances count as budget funds (cash basis) for an on-budget account.
    CHECK(l.balance(id, Date(20260930)).isZero());
}

TEST_CASE("Liability opening balance is entered as amount owed and stored as a credit") {
    Ledger l(":memory:");
    NewAccountSpec s;
    s.name = "Visa";
    s.type = AccountType::Liability;
    s.kind = AccountKind::CreditCard;
    s.openingBalance = Money(120050);  // owe 1,200.50
    s.openingDate = Date(20261001);
    Id id = createAccount(l, s);
    CHECK(l.balance(id) == Money(-120050));
    CHECK(displayBalance(AccountType::Liability, l.balance(id)) == Money(120050));
    CHECK(l.balance(l.findAccount("Equity:Opening Balances")->id) == Money(120050));
    CHECK(l.account(id)->fullName == "Liabilities:Visa");
}

TEST_CASE("Create: zero balance makes no transaction; categories ignore balances; placement") {
    Ledger l(":memory:");
    NewAccountSpec s;
    s.name = "Wallet";
    s.kind = AccountKind::Cash;
    Id w = createAccount(l, s);
    CHECK(l.transactionCount() == 0);
    CHECK(l.findAccount("Equity:Opening Balances") == nullptr);
    CHECK(l.account(w)->fullName == "Assets:Wallet");

    Id food = l.ensureAccount("Expenses:Food", AccountType::Expense);
    NewAccountSpec c;
    c.name = "Groceries";
    c.type = AccountType::Expense;
    c.kind = AccountKind::Generic;
    c.parentId = food;
    c.openingBalance = Money(999);  // ignored for categories
    Id g = createAccount(l, c);
    CHECK(l.account(g)->fullName == "Expenses:Food:Groceries");
    CHECK(l.transactionCount() == 0);
    auto cats = l.budgetCategories();
    CHECK(std::find_if(cats.begin(), cats.end(), [&](auto* a) { return a->id == g; }) != cats.end());

    // wrong-type parent is rejected
    NewAccountSpec bad = c;
    bad.name = "Misplaced";
    bad.type = AccountType::Income;
    CHECK_THROWS_AS(createAccount(l, bad), std::invalid_argument);

    // off budget is honored for balance-sheet accounts
    NewAccountSpec inv;
    inv.name = "Brokerage";
    inv.kind = AccountKind::Investment;
    inv.onBudget = false;
    CHECK_FALSE(l.account(createAccount(l, inv))->onBudget);
}

TEST_CASE("Name validation: empty, colon, duplicates (case-insensitive, per parent)") {
    Ledger l(":memory:");
    Id assets = rootAccount(l, AccountType::Asset);
    CHECK_FALSE(validateAccountName(l, assets, "  ").empty());
    CHECK_FALSE(validateAccountName(l, assets, "A:B").empty());
    createAccount(l, jointChecking());
    CHECK_FALSE(validateAccountName(l, assets, "joint checking").empty());
    CHECK_FALSE(validateAccountName(l, assets, " Joint Checking ").empty());
    CHECK_THROWS_AS(createAccount(l, jointChecking()), std::invalid_argument);
    CHECK(validateAccountName(l, rootAccount(l, AccountType::Liability), "Joint Checking").empty());
    // opening balance without a date
    NewAccountSpec s = jointChecking();
    s.name = "No Date";
    s.openingDate = Date();
    CHECK_THROWS_AS(createAccount(l, s), std::invalid_argument);
    CHECK(l.findAccount("Assets:No Date") == nullptr);
}

TEST_CASE("Edit: rename, notes, move, type change only when empty") {
    Ledger l(":memory:");
    Id jc = createAccount(l, jointChecking());
    auto e = currentEdit(l, jc);
    e.name = "Joint Checking - Ally";
    e.description = "Shared household account";
    editAccount(l, jc, e);
    CHECK(l.account(jc)->fullName == "Assets:Joint Checking - Ally");
    CHECK(l.account(jc)->description == "Shared household account");
    CHECK(l.balance(jc) == Money(250000));  // history kept

    // rename to a sibling's name is rejected
    NewAccountSpec s;
    s.name = "Savings";
    Id sav = createAccount(l, s);
    auto dup = currentEdit(l, sav);
    dup.name = "JOINT CHECKING - ALLY";
    CHECK_FALSE(checkAccountEdit(l, sav, dup).empty());
    CHECK_THROWS_AS(editAccount(l, sav, dup), std::invalid_argument);

    // type change: blocked with transactions, allowed when empty (moves under the new root)
    CHECK_FALSE(canChangeType(l, jc));
    auto t = currentEdit(l, jc);
    t.type = AccountType::Liability;
    t.parentId = kNoId;
    CHECK_THROWS_AS(editAccount(l, jc, t), std::invalid_argument);
    CHECK(canChangeType(l, sav));
    auto t2 = currentEdit(l, sav);
    t2.type = AccountType::Liability;
    t2.kind = AccountKind::CreditCard;
    t2.parentId = kNoId;
    editAccount(l, sav, t2);
    CHECK(l.account(sav)->fullName == "Liabilities:Savings");
    CHECK(l.account(sav)->type == AccountType::Liability);

    // move a category under another parent; never into itself
    Id food = l.ensureAccount("Expenses:Food", AccountType::Expense);
    Id dining = l.ensureAccount("Expenses:Dining", AccountType::Expense);
    auto m = currentEdit(l, dining);
    m.parentId = food;
    editAccount(l, dining, m);
    CHECK(l.account(dining)->fullName == "Expenses:Food:Dining");
    auto loop = currentEdit(l, food);
    loop.parentId = dining;
    CHECK_THROWS_AS(editAccount(l, food, loop), std::invalid_argument);

    // roots can't be renamed
    Id assets = rootAccount(l, AccountType::Asset);
    auto r = currentEdit(l, assets);
    r.name = "Stuff";
    CHECK_THROWS_AS(editAccount(l, assets, r), std::invalid_argument);
}

TEST_CASE("Close: requires a transfer for a nonzero balance, hides, keeps history; reopen") {
    Ledger l(":memory:");
    Id jc = createAccount(l, jointChecking());
    NewAccountSpec s;
    s.name = "Checking";
    s.openingBalance = Money(10000);
    s.openingDate = Date(20260901);
    Id chk = createAccount(l, s);

    CHECK(closeNeedsTransfer(l, jc));
    CHECK(suggestTransferTarget(l, jc) == chk);
    CHECK_THROWS_AS(closeAccount(l, jc), std::invalid_argument);
    CHECK_FALSE(l.account(jc)->hidden);

    closeAccount(l, jc, chk, Date(20261008));
    CHECK(l.account(jc)->hidden);
    CHECK(l.balance(jc).isZero());
    CHECK(l.balance(chk) == Money(260000));
    CHECK(l.registerRows(jc).size() == 2);  // opening + closing transfer, history preserved
    CHECK(l.registerRows(jc).back().payee == "Closing balance");
    // closed accounts leave the pickers
    for (auto* a : transferTargets(l, chk)) CHECK(a->id != jc);
    for (auto* a : parentChoices(l, AccountType::Asset)) CHECK(a->id != jc);
    CHECK_FALSE(closeBlocker(l, jc).empty());  // already closed

    reopenAccount(l, jc);
    CHECK_FALSE(l.account(jc)->hidden);
    CHECK_THROWS_AS(reopenAccount(l, jc), std::invalid_argument);

    // zero-balance and category accounts close without a transfer
    Id fun = l.ensureAccount("Expenses:Fun", AccountType::Expense);
    CHECK_FALSE(closeNeedsTransfer(l, fun));
    closeAccount(l, fun);
    CHECK(l.account(fun)->hidden);
    auto cats = l.budgetCategories();
    CHECK(std::find_if(cats.begin(), cats.end(), [&](auto* a) { return a->id == fun; }) == cats.end());

    // a group with open children can't be closed; roots can't be closed
    Id food = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);
    CHECK_FALSE(closeBlocker(l, l.account(food)->parentId).empty());
    CHECK_FALSE(closeBlocker(l, rootAccount(l, AccountType::Asset)).empty());
}

TEST_CASE("Delete: blocked with transactions or sub-accounts, allowed when empty; move then delete") {
    Ledger l(":memory:");
    Id jc = createAccount(l, jointChecking());
    CHECK_FALSE(deleteBlocker(l, jc).empty());
    CHECK_THROWS_AS(deleteAccount(l, jc), std::invalid_argument);
    CHECK(l.account(jc));

    NewAccountSpec e;
    e.name = "Temp Empty";
    Id tmp = createAccount(l, e);
    CHECK(deleteBlocker(l, tmp).empty());
    deleteAccount(l, tmp);
    CHECK(l.account(tmp) == nullptr);
    CHECK(l.findAccount("Assets:Temp Empty") == nullptr);

    Id grp = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);
    Id food = l.account(grp)->parentId;
    CHECK_FALSE(deleteBlocker(l, food).empty());
    CHECK_FALSE(deleteBlocker(l, rootAccount(l, AccountType::Expense)).empty());

    // budget rows go with a deleted empty category
    l.setBudgetAssigned(grp, 202610, Money(5000));
    deleteAccount(l, grp);
    CHECK(l.allBudgetAssignments().empty());

    // moving transactions makes the account deletable; balances follow
    NewAccountSpec s;
    s.name = "Checking";
    Id chk = createAccount(l, s);
    int moved = moveTransactions(l, jc, chk);
    CHECK(moved == 1);
    CHECK(l.balance(chk) == Money(250000));
    CHECK(deleteBlocker(l, jc).empty());
    deleteAccount(l, jc);
    CHECK(l.account(jc) == nullptr);
    Id inc = l.ensureAccount("Income:Salary", AccountType::Income);
    CHECK_THROWS_AS(moveTransactions(l, chk, inc), std::invalid_argument);
}

TEST_CASE("Moving category transactions merges budget amounts") {
    Ledger l(":memory:");
    Id a = l.ensureAccount("Expenses:Dining", AccountType::Expense);
    Id b = l.ensureAccount("Expenses:Food", AccountType::Expense);
    l.setBudgetAssigned(a, 202609, Money(1000));
    l.setBudgetAssigned(b, 202609, Money(2000));
    l.setBudgetAssigned(a, 202610, Money(500));
    moveTransactions(l, a, b);
    CHECK(l.budgetAssigned(b, 202609) == Money(3000));
    CHECK(l.budgetAssigned(b, 202610) == Money(500));
    CHECK(l.budgetAssigned(a, 202609).isZero());
}

TEST_CASE("Account operations are undoable through snapshot commands (fixture book)") {
    Ledger l(":memory:");
    importQifFile(l, kData + "/sample.qif");
    CommandStack cs(l);
    const int txns = l.transactionCount();
    const Id sav = l.findAccount("Assets:Savings")->id;
    const Money savBal = l.balance(sav);

    Id jc = kNoId;
    cs.run(makeSnapshot("New Account", [&](Ledger& led) { jc = createAccount(led, jointChecking()); }));
    CHECK(l.findAccount("Assets:Joint Checking"));
    CHECK(l.transactionCount() == txns + 1);
    cs.undo();
    CHECK(l.findAccount("Assets:Joint Checking") == nullptr);
    CHECK(l.transactionCount() == txns);
    cs.redo();
    CHECK(l.account(jc));

    cs.run(makeSnapshot("Rename Account", [&](Ledger& led) {
        auto e = currentEdit(led, sav);
        e.name = "High-Yield Savings";
        editAccount(led, sav, e);
    }));
    CHECK(l.account(sav)->name == "High-Yield Savings");
    cs.undo();
    CHECK(l.account(sav)->name == "Savings");
    cs.redo();

    // Savings has transactions: delete is blocked; close sweeps the balance and is undoable
    CHECK_FALSE(deleteBlocker(l, sav).empty());
    Id target = suggestTransferTarget(l, sav);
    REQUIRE(target != kNoId);
    CHECK(l.account(target)->kind == AccountKind::Bank);
    Money targetBal = l.balance(target);
    cs.run(makeSnapshot("Close Account", [&](Ledger& led) { closeAccount(led, sav, target, Date(20260930)); }));
    CHECK(l.account(sav)->hidden);
    CHECK(l.balance(target) == targetBal + savBal);
    cs.undo();
    CHECK_FALSE(l.account(sav)->hidden);
    CHECK(l.balance(sav) == savBal);
    CHECK(l.balance(target) == targetBal);

    NewAccountSpec e;
    e.name = "Temp Empty";
    Id tmp = kNoId;
    cs.run(makeSnapshot("New Account", [&](Ledger& led) { tmp = createAccount(led, e); }));
    cs.run(makeSnapshot("Delete Account", [&](Ledger& led) { deleteAccount(led, tmp); }));
    CHECK(l.account(tmp) == nullptr);
    cs.undo();
    CHECK(l.account(tmp) != nullptr);
}

TEST_CASE("Close: no balance-sweep default when only an account of another type is open") {
    Ledger l(":memory:");
    Id jc = createAccount(l, jointChecking());
    NewAccountSpec v;
    v.name = "Visa";
    v.type = AccountType::Liability;
    v.kind = AccountKind::CreditCard;
    v.openingBalance = Money(30000);
    v.openingDate = Date(20261001);
    Id visa = createAccount(l, v);

    // The card is a legal target (the user may pick it) but never the silent default.
    auto targets = transferTargets(l, jc);
    CHECK(std::any_of(targets.begin(), targets.end(), [&](const Account* a) { return a->id == visa; }));
    CHECK(suggestTransferTarget(l, jc) == kNoId);
    CHECK(suggestTransferTarget(l, visa) == kNoId);

    NewAccountSpec s;
    s.name = "Savings";
    Id sav = createAccount(l, s);
    CHECK(suggestTransferTarget(l, jc) == sav);
}

TEST_CASE("Close: a lone bank account can write its balance off to equity") {
    Ledger l(":memory:");
    Id jc = createAccount(l, jointChecking());
    const Account* obAcct = l.findAccount("Equity:Opening Balances");
    REQUIRE(obAcct != nullptr);
    Id ob = obAcct->id;
    auto targets = closeTargets(l, jc);
    CHECK(std::any_of(targets.begin(), targets.end(), [&](const Account* a) { return a->id == ob; }));
    for (auto* a : transferTargets(l, jc)) CHECK(a->type != AccountType::Equity);  // moving transactions stays same-class

    closeAccount(l, jc, ob, Date(20261031));
    CHECK(l.balance(jc, std::nullopt, false).isZero());
    CHECK(l.account(jc)->hidden);
}

TEST_CASE("Undo of a transaction that created its category and payee removes both") {
    Ledger l(":memory:");
    CommandStack cs(l);
    Id jc = createAccount(l, jointChecking());
    size_t accountsBefore = l.accounts().size();
    size_t payeesBefore = l.payees().size();

    // What the register entry row does for a new category + new payee: one snapshot command.
    cs.run(makeSnapshot("Add Transaction", [jc](Ledger& led) {
        Id cat = led.ensureAccount("Expenses:Uncategorized", AccountType::Expense);
        Transaction t;
        t.date = Date(20261005);
        t.payee = "ProbeClosed";
        t.splits = {Split{0, 0, jc, Money(-100)}, Split{0, 0, cat, Money(100)}};
        led.addTransaction(t);
    }));
    CHECK(l.findAccount("Expenses:Uncategorized"));
    CHECK(l.payees().size() == payeesBefore + 1);
    CHECK(l.balance(jc) == Money(249900));

    cs.undo();
    CHECK_FALSE(l.findAccount("Expenses:Uncategorized"));
    CHECK(l.accounts().size() == accountsBefore);
    CHECK(l.payees().size() == payeesBefore);
    CHECK(l.balance(jc) == Money(250000));

    cs.redo();
    CHECK(l.findAccount("Expenses:Uncategorized"));
    CHECK(l.balance(jc) == Money(249900));
}
