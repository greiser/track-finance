#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

#include "AccountOps.h"
#include "Budget.h"
#include "Commands.h"
#include "Transfer.h"

using namespace tf;

namespace {

Id makeAccount(Ledger& l, const std::string& name, AccountType type, AccountKind kind, int64_t openingCents, bool onBudget = true) {
    NewAccountSpec s;
    s.name = name;
    s.type = type;
    s.kind = kind;
    s.onBudget = onBudget;
    s.openingBalance = Money(openingCents);
    s.openingDate = Date(20260901);
    return createAccount(l, s);
}

// Checking 5,000.00, Savings 2,000.00, Visa owing 1,079.16, Car Loan owing 12,000.00 (off budget),
// Brokerage (an investment account).
struct Book {
    Ledger l{":memory:"};
    Id checking, savings, visa, loan, brokerage;
    Book() {
        checking = makeAccount(l, "Checking", AccountType::Asset, AccountKind::Bank, 500000);
        savings = makeAccount(l, "Savings", AccountType::Asset, AccountKind::Bank, 200000);
        visa = makeAccount(l, "Visa", AccountType::Liability, AccountKind::CreditCard, 107916);
        loan = makeAccount(l, "Car Loan", AccountType::Liability, AccountKind::Loan, 1200000, false);
        brokerage = makeAccount(l, "Brokerage", AccountType::Asset, AccountKind::Investment, 0, false);
    }
    TransferSpec spec(Id from, Id to, int64_t cents) {
        TransferSpec s;
        s.from = from;
        s.to = to;
        s.amount = Money(cents);
        s.date = Date(20261013);
        s.payee = defaultTransferPayee(l, from, to);
        return s;
    }
};

}  // namespace

TEST_CASE("Transfer: one balanced transaction that moves both balances") {
    Book b;
    auto s = b.spec(b.checking, b.visa, 50000);
    REQUIRE(checkTransfer(b.l, s).empty());
    Transaction t = buildTransfer(b.l, s);
    CHECK(t.imbalance().isZero());
    REQUIRE(t.splits.size() == 2);
    CHECK(t.amountFor(b.checking) == Money(-50000));
    CHECK(t.amountFor(b.visa) == Money(50000));
    CHECK(t.payee == "Credit card payment");
    CHECK(t.date == Date(20261013));

    CommandStack cs(b.l);
    Money budgetCashBefore = BudgetEngine(b.l).month(202610).budgetCash;
    cs.run(makeAddTransaction(t));
    CHECK(b.l.balance(b.checking) == Money(450000));      // checking down 500.00
    CHECK(amountOwed(b.l, b.visa) == Money(57916));       // owed down 500.00
    // the register rows name each other as the transfer account
    auto rows = b.l.registerRows(b.visa);
    CHECK(rows.back().counterId == b.checking);
    CHECK(rows.back().amount == Money(50000));
    // not spending: both accounts are on budget, so no category and no budget cash changes
    auto m = BudgetEngine(b.l).month(202610);
    CHECK(m.activity.isZero());
    CHECK(m.budgetCash == budgetCashBefore);

    // one undo step removes it from both registers
    cs.undo();
    CHECK(b.l.balance(b.checking) == Money(500000));
    CHECK(amountOwed(b.l, b.visa) == Money(107916));
    CHECK(b.l.registerRows(b.visa).size() == 1);
}

TEST_CASE("Transfer: validation in plain words") {
    Book b;
    CHECK(checkTransfer(b.l, b.spec(kNoId, b.visa, 100)) == "Choose the account the money comes from.");
    CHECK(checkTransfer(b.l, b.spec(b.checking, kNoId, 100)) == "Choose the account the money goes to.");
    CHECK(checkTransfer(b.l, b.spec(b.checking, b.checking, 100)) == "Choose two different accounts.");
    CHECK(checkTransfer(b.l, b.spec(b.checking, b.visa, 0)) == "Enter an amount greater than zero.");
    CHECK(checkTransfer(b.l, b.spec(b.checking, b.visa, -500)) == "Enter an amount greater than zero.");
    auto noDate = b.spec(b.checking, b.visa, 100);
    noDate.date = Date();
    CHECK(checkTransfer(b.l, noDate) == "Enter the date as mm/dd/yyyy.");
    // investment cash moves through investment actions, never through this form
    CHECK_FALSE(checkTransfer(b.l, b.spec(b.checking, b.brokerage, 100)).empty());
    CHECK_THROWS_AS(buildTransfer(b.l, b.spec(b.checking, b.brokerage, 100)), std::invalid_argument);
    // a closed account takes no new transfers
    closeAccount(b.l, b.savings, b.checking, Date(20261001));
    CHECK_FALSE(checkTransfer(b.l, b.spec(b.checking, b.savings, 100)).empty());
}

TEST_CASE("Transfer: which accounts the form offers") {
    Book b;
    std::vector<Id> ids;
    for (auto* a : transferAccounts(b.l)) ids.push_back(a->id);
    auto has = [&](Id id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    CHECK(has(b.checking));
    CHECK(has(b.savings));
    CHECK(has(b.visa));
    CHECK(has(b.loan));
    CHECK_FALSE(has(b.brokerage));
    for (auto* a : transferAccounts(b.l)) {
        CHECK((a->type == AccountType::Asset || a->type == AccountType::Liability));
        CHECK(a->parentId != kNoId);
    }
}

TEST_CASE("Transfer: amount owed and where a card is paid from") {
    Book b;
    CHECK(amountOwed(b.l, b.visa) == Money(107916));
    CHECK(amountOwed(b.l, b.checking).isZero());  // an asset owes nothing
    // nothing paid yet: the first open bank account
    CHECK(paymentSource(b.l, b.visa) == b.checking);
    // the last payment came from Savings: Savings next time
    CommandStack cs(b.l);
    cs.run(makeAddTransaction(buildTransfer(b.l, b.spec(b.savings, b.visa, 20000))));
    CHECK(paymentSource(b.l, b.visa) == b.savings);
    // a later charge (not a payment) does not change it
    Transaction charge;
    charge.date = Date(20261014);
    Id groceries = b.l.ensureAccount("Expenses:Groceries", AccountType::Expense);
    charge.splits = {Split{0, 0, b.visa, Money(-4500)}, Split{0, 0, groceries, Money(4500)}};
    cs.run(makeAddTransaction(charge));
    CHECK(paymentSource(b.l, b.visa) == b.savings);
    // paid in full and then some: a credit balance owes nothing
    cs.run(makeAddTransaction(buildTransfer(b.l, b.spec(b.checking, b.visa, 200000))));
    CHECK(amountOwed(b.l, b.visa).isZero());
    CHECK(paymentSource(b.l, b.visa) == b.checking);
    // a closed source is skipped: back to the first open bank account
    closeAccount(b.l, b.checking, b.savings, Date(20261015));
    CHECK(paymentSource(b.l, b.visa) == b.savings);
}

TEST_CASE("Transfer: form defaults from a register") {
    Book b;
    // a bank register: it is the source, the destination is for the user to choose
    auto d = transferDefaults(b.l, b.savings);
    CHECK(d.from == b.savings);
    CHECK(d.to == kNoId);
    // a card register: you pay into it, from where it was paid from last
    d = transferDefaults(b.l, b.visa);
    CHECK(d.to == b.visa);
    CHECK(d.from == b.checking);
    d = transferDefaults(b.l, b.loan);
    CHECK(d.to == b.loan);
    CHECK(d.from == b.checking);
    // from elsewhere (no register): the first bank account
    d = transferDefaults(b.l, kNoId);
    CHECK(d.from == b.checking);
    CHECK(d.to == kNoId);
    CHECK(defaultTransferPayee(b.l, b.checking, b.loan) == "Loan payment");
    CHECK(defaultTransferPayee(b.l, b.checking, b.savings) == "Transfer");
}

TEST_CASE("Transfer: the summary sentence") {
    Book b;
    CHECK(describeTransfer(b.l, b.spec(b.checking, b.visa, 50000)) ==
          "Moves 500.00 from Checking to Visa on 10/13/2026: Checking goes down and the amount owed on Visa goes down. "
          "Not spending: no budget category changes.");
    CHECK(describeTransfer(b.l, b.spec(b.checking, b.savings, 123456)) ==
          "Moves 1,234.56 from Checking to Savings on 10/13/2026: Checking goes down and Savings goes up. "
          "Not spending: no budget category changes.");
    CHECK(describeTransfer(b.l, b.spec(b.visa, b.checking, 10000)) ==
          "Moves 100.00 from Visa to Checking on 10/13/2026: the amount owed on Visa goes up and Checking goes up. "
          "Not spending: no budget category changes.");
    CHECK(describeTransfer(b.l, b.spec(b.checking, b.loan, 30000)).find("Car Loan is off budget, so this money leaves your budget.") !=
          std::string::npos);
    // nothing to say until both accounts and an amount are known
    CHECK(describeTransfer(b.l, b.spec(b.checking, kNoId, 100)).empty());
    CHECK(describeTransfer(b.l, b.spec(b.checking, b.visa, 0)).empty());
}
