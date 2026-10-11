#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <stdexcept>

#include "AccountOps.h"
#include "Budget.h"
#include "Commands.h"
#include "OfxImport.h"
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

// ---------------------------------------------------------------- number, APR, credit limit

TEST_CASE("Account number: letters and digits up to 34, normalized, masked, matched to a bank's id") {
    CHECK(validateAccountNumber("") == "");
    CHECK(validateAccountNumber("4000 1234-5678 3391") == "");
    CHECK(normalizeAccountNumber("4000 1234-5678 3391") == "4000123456783391");
    CHECK(validateAccountNumber("GB82 WEST 1234 5698 7654 32") == "");  // an IBAN
    CHECK(validateAccountNumber(std::string(34, '7')) == "");
    CHECK_FALSE(validateAccountNumber(std::string(35, '7')).empty());
    CHECK_FALSE(validateAccountNumber("1234/5678").empty());
    CHECK_FALSE(validateAccountNumber("12345; DROP").empty());
    CHECK(maskAccountNumber("4000123456783391") == "\xE2\x80\xA2\xE2\x80\xA2" "3391");
    CHECK(maskAccountNumber("77") == "\xE2\x80\xA2\xE2\x80\xA2" "77");
    CHECK(maskAccountNumber("") == "");
    CHECK(accountNumberMatches("4000123456783391", "4000123456783391"));
    CHECK(accountNumberMatches("4000-1234-5678-3391", "4000123456783391"));
    CHECK(accountNumberMatches("3391", "4000123456783391"));   // book keeps the last four
    CHECK(accountNumberMatches("4000123456783391", "3391"));   // bank sends the last four
    CHECK_FALSE(accountNumberMatches("4000123456783391", "4000123456789999"));
    CHECK_FALSE(accountNumberMatches("391", "4000123456783391"));  // fewer than four is no match
    CHECK_FALSE(accountNumberMatches("", "3391"));
}

TEST_CASE("APR: 0 to 100 percent with up to 3 decimals, stored exactly in thousandths") {
    std::string why;
    CHECK(parseApr("24.99") == 24990);
    CHECK(parseApr("24.99%") == 24990);
    CHECK(parseApr(" 7.125 ") == 7125);
    CHECK(parseApr("0") == 0);
    CHECK(parseApr("100") == 100000);
    CHECK(parseApr(".5") == 500);
    CHECK_FALSE(parseApr("100.001", &why));
    CHECK_FALSE(why.empty());
    CHECK_FALSE(parseApr("1.2345", &why));
    CHECK(why.find("3 decimals") != std::string::npos);
    CHECK_FALSE(parseApr("-1"));
    CHECK_FALSE(parseApr("abc"));
    CHECK_FALSE(parseApr(""));
    CHECK_FALSE(parseApr("."));
    CHECK(formatApr(24990) == "24.99%");
    CHECK(formatApr(7125) == "7.125%");
    CHECK(formatApr(0) == "0%");
    CHECK(formatApr(24900) == "24.90%");
    CHECK(formatApr(100000) == "100%");
}

TEST_CASE("Credit status: owed, available, utilization levels, over the limit, interest estimate") {
    Account card;
    card.type = AccountType::Liability;
    card.kind = AccountKind::CreditCard;
    card.creditLimit = Money(800000);
    card.aprMilli = 24990;

    auto s = creditStatus(card, Money(-167800));  // owes 1,678.00
    CHECK(s.owed == Money(167800));
    CHECK(s.hasLimit);
    CHECK(s.available == Money(632200));            // 8,000.00 - 1,678.00
    CHECK(s.utilizationBp == 2098);                  // 20.975% -> 20.98%
    CHECK(formatUtilization(s.utilizationBp) == "21%");
    CHECK(s.level == CreditStatus::Level::Ok);
    CHECK_FALSE(s.overLimit);
    CHECK(s.hasApr);
    CHECK(s.monthlyInterest == Money(3494));        // 1,678.00 x 24.99% / 12 = 34.9445

    s = creditStatus(card, Money(-250000));          // 31.25%
    CHECK(s.utilizationBp == 3125);
    CHECK(s.level == CreditStatus::Level::Warn);
    s = creditStatus(card, Money(-240000));          // exactly 30%: not above it
    CHECK(s.level == CreditStatus::Level::Ok);
    s = creditStatus(card, Money(-730000));          // 91.25%
    CHECK(s.level == CreditStatus::Level::High);
    s = creditStatus(card, Money(-810000));          // over the limit
    CHECK(s.overLimit);
    CHECK(s.available == Money(-10000));
    CHECK(s.utilizationBp == 10125);
    CHECK(s.level == CreditStatus::Level::High);
    CHECK(s.monthlyInterest == Money(16868));        // 8,100.00 x 24.99% / 12 = 168.6825

    s = creditStatus(card, Money(5000));             // a credit balance: nothing owed
    CHECK(s.owed == Money(-5000));
    CHECK(s.available == Money(805000));
    CHECK(s.utilizationBp == 0);
    CHECK(s.monthlyInterest.isZero());

    card.creditLimit = Money(0);                     // a zero limit with a balance is over it
    s = creditStatus(card, Money(-100));
    CHECK(s.overLimit);
    CHECK(s.level == CreditStatus::Level::High);

    CHECK(estimatedMonthlyInterest(Money(1000000), 6000) == Money(5000));  // 10,000 at 6%: 50.00 a month
    CHECK(estimatedMonthlyInterest(Money(-500), 24990).isZero());
    CHECK(formatUtilization(213) == "2.1%");
    CHECK(formatUtilization(295) == "3%");
    CHECK(formatUtilization(10125) == "101%");

    Account loan;
    loan.type = AccountType::Liability;
    loan.kind = AccountKind::Loan;
    CHECK(accountHasApr(loan.type, loan.kind));
    CHECK_FALSE(accountHasCreditLimit(loan.type, loan.kind));
    CHECK_FALSE(accountHasApr(AccountType::Asset, AccountKind::Bank));
}

TEST_CASE("Account number, APR and limit: created, edited, persisted, undone; cleared for other types") {
    auto path = (std::filesystem::temp_directory_path() / "tf_acct_details.tfdb").string();
    for (auto sfx : {"", "-wal", "-shm"}) std::filesystem::remove(path + sfx);
    Id card = kNoId;
    {
        Ledger l(path);
        NewAccountSpec s;
        s.name = "Visa";
        s.type = AccountType::Liability;
        s.kind = AccountKind::CreditCard;
        s.number = "4000 1234 5678 3391";
        s.aprMilli = 24990;
        s.aprDate = Date(20260101);
        s.creditLimit = Money(800000);
        card = createAccount(l, s);
        auto* a = l.account(card);
        CHECK(a->number == "4000123456783391");
        CHECK(a->aprMilli == 24990);
        CHECK(a->creditLimit == Money(800000));
        // a bank account's APR / limit are not kept
        NewAccountSpec b;
        b.name = "Checking";
        b.number = "5550004417";
        b.aprMilli = 100;
        b.creditLimit = Money(5);
        Id chk = createAccount(l, b);
        CHECK(l.account(chk)->number == "5550004417");
        CHECK_FALSE(l.account(chk)->aprMilli);
        CHECK_FALSE(l.account(chk)->creditLimit);
        // a bad number is refused with nothing written
        b.name = "Other";
        b.number = "12/34";
        size_t n = l.accounts().size();
        CHECK_THROWS_AS(createAccount(l, b), std::invalid_argument);
        CHECK(l.accounts().size() == n);
    }
    {
        Ledger l(path);  // persisted
        auto* a = l.account(card);
        REQUIRE(a);
        CHECK(a->number == "4000123456783391");
        CHECK(a->aprMilli == 24990);
        CHECK(a->aprDate == Date(20260101));
        CHECK(a->creditLimit == Money(800000));

        CommandStack cmds(l);
        auto e = currentEdit(l, card);
        e.aprMilli = 19990;
        e.creditLimit = Money(1000000);
        e.number = "";
        cmds.run(makeSnapshot("Edit Account", [card, e](Ledger& x) { editAccount(x, card, e); }));
        CHECK(l.account(card)->aprMilli == 19990);
        CHECK(l.account(card)->creditLimit == Money(1000000));
        CHECK(l.account(card)->number.empty());
        cmds.undo();
        CHECK(l.account(card)->aprMilli == 24990);
        CHECK(l.account(card)->creditLimit == Money(800000));
        CHECK(l.account(card)->number == "4000123456783391");
        cmds.redo();
        CHECK(l.account(card)->aprMilli == 19990);

        // a negative limit is refused
        e = currentEdit(l, card);
        e.creditLimit = Money(-1);
        CHECK_FALSE(checkAccountEdit(l, card, e).empty());
        // deleting the account removes its details row too
        cmds.run(makeSnapshot("Delete Account", [card](Ledger& x) { deleteAccount(x, card); }));
        auto q = l.db().prepare("SELECT COUNT(*) FROM account_info WHERE account_id=?");
        q.bind(1, card);
        q.step();
        CHECK(q.i64(0) == 0);
    }
    for (auto sfx : {"", "-wal", "-shm"}) std::filesystem::remove(path + sfx);
}

TEST_CASE("OFX statements find their account by the account number (full or last four)") {
    Ledger l(":memory:");
    NewAccountSpec s;
    s.name = "Visa";
    s.type = AccountType::Liability;
    s.kind = AccountKind::CreditCard;
    s.number = "3391";
    Id card = createAccount(l, s);
    OfxStatement st;
    st.acctId = "4000123456783391";
    st.creditCard = true;
    auto found = findAccountForStatement(l, st);
    REQUIRE(found);
    CHECK(*found == card);
    // the full number beats another account's last four
    s.name = "Visa 2";
    s.number = "4000123456783391";
    Id card2 = createAccount(l, s);
    CHECK(*findAccountForStatement(l, st) == card2);
    // a card statement never goes into a bank account
    Id chk = createAccount(l, jointChecking());
    CHECK_FALSE(statementRefusal(l, chk, st).empty());
    CHECK(statementRefusal(l, card, st).empty());
}

namespace {
Id craftedCard(Ledger& l, const char* name) {
    NewAccountSpec s;
    s.name = name;
    s.type = AccountType::Liability;
    s.kind = AccountKind::CreditCard;
    return createAccount(l, s);
}
}  // namespace

TEST_CASE("A crafted book's APR, credit limit and number display safely") {
    Ledger l(":memory:");
    Id card = craftedCard(l, "Visa");
    Id card2 = craftedCard(l, "Visa 2");
    l.db().exec("INSERT OR REPLACE INTO account_info(account_id,number,apr,apr_date,credit_limit) VALUES(" + std::to_string(card) +
                ",'40001234\xE2\x80\xAE" "3391',1000000000,0,-5)");
    l.db().exec("INSERT OR REPLACE INTO account_info(account_id,number,apr,apr_date,credit_limit) VALUES(" + std::to_string(card2) +
                ",'3391',-7,0,9000000000000000000)");
    l.reload();
    auto* a = l.account(card);
    CHECK_FALSE(a->aprMilli);
    CHECK_FALSE(a->creditLimit);
    CHECK(a->number.empty());  // not letters and digits: not shown at all
    auto* b2 = l.account(card2);
    CHECK_FALSE(b2->aprMilli);
    CHECK_FALSE(b2->creditLimit);
    CHECK(b2->number == "3391");

    CHECK(formatApr(1000000000) == "100%");
    CHECK(formatApr(-5) == "0%");
    // a tiny limit against a vast balance, and the most negative balance there is
    Account x = *a;
    x.creditLimit = Money(1);
    x.aprMilli = 24990;
    CreditStatus s;
    CHECK_NOTHROW(s = creditStatus(x, Money(INT64_MIN)));
    CHECK(s.owed.cents == INT64_MAX);
    CHECK(s.utilizationBp == 1000000);
    CHECK(s.overLimit);
    CHECK_NOTHROW(s = creditStatus(x, Money(INT64_MAX)));
    CHECK(s.available.cents == INT64_MAX);  // a vast credit balance, saturated
    // the core refuses what the dialog would
    AccountEdit e = currentEdit(l, card2);
    e.creditLimit = Money(kMaxCreditLimitCents + 1);
    CHECK(checkAccountEdit(l, card2, e) == "That credit limit is too large.");
    e.creditLimit = Money(-1);
    CHECK(checkAccountEdit(l, card2, e) == "The credit limit can't be negative.");
    e.creditLimit.reset();
    e.aprMilli = 100001;
    CHECK_FALSE(checkAccountEdit(l, card2, e).empty());
}
