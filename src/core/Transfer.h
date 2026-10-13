// Transfers between your own accounts: paying a credit card from checking, moving money to
// savings, a loan payment. A transfer is ONE ordinary balanced transaction with two splits (the
// same shape the register entry row writes for "Transfer : <account>"), so it shows in both
// registers, moves both balances and never counts as budget spending (no category is touched).
//
// The UI (the Transfer form, the card header's Pay button) asks this file for its defaults and
// its summary sentence, builds the transaction with buildTransfer() and saves it with
// makeAddTransaction(), which makes it undoable in one step.
//
// Investment accounts are left out: cash moves in and out of a brokerage account through its
// investment actions (Transfer in / Transfer out), which also keep the action's inv_txn row.
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

// Open, posting balance-sheet leaves: bank, cash, cards, loans, property and other assets or
// liabilities. Not closed (hidden), placeholder, group or built-in root accounts, and not
// investment accounts or their holdings.
bool isTransferAccount(const Ledger& l, const Account& a);
std::vector<const Account*> transferAccounts(const Ledger& l);  // display order

// A card or loan (any liability): money is usually paid INTO it.
inline bool isPayable(const Account& a) { return a.type == AccountType::Liability; }

// What is owed on a liability, positive; zero when nothing is owed (or it holds a credit) and for
// assets.
Money amountOwed(const Ledger& l, Id account);

// Where a payment into `payee` (a card or loan) most likely comes from: the asset account of its
// most recent payment (a transfer into it from an open bank or cash account), else the first open
// Bank account, else kNoId.
Id paymentSource(const Ledger& l, Id payee);

struct TransferDefaults {
    Id from = kNoId;
    Id to = kNoId;
};
// The form's accounts when opened from the register of `current` (kNoId: from elsewhere). A card
// or loan register is the To side, with paymentSource() as From; any other transfer account is the
// From side and To is left for the user to choose.
TransferDefaults transferDefaults(const Ledger& l, Id current);

// "Credit card payment" into a card, "Loan payment" into a loan or other liability, else
// "Transfer".
std::string defaultTransferPayee(const Ledger& l, Id from, Id to);

struct TransferSpec {
    Id from = kNoId;
    Id to = kNoId;
    Money amount;          // positive: leaves `from`, arrives in `to`
    Date date;
    std::string payee;
    std::string memo;
};
// "" when the transfer can be saved, else the reason in plain words.
std::string checkTransfer(const Ledger& l, const TransferSpec& s);
// The one balanced transaction: `from` -amount (money leaves), `to` +amount. Raw debit-positive
// amounts, so an asset goes down and a liability's amount owed goes down when paid into. Throws
// std::invalid_argument with checkTransfer()'s reason when the spec is not valid.
Transaction buildTransfer(const Ledger& l, const TransferSpec& s);

// "Moves 500.00 from Checking to Credit Card on 10/13/2026: Checking goes down and the amount
// owed on Credit Card goes down." plus a budget note. Empty until both accounts and a positive
// amount are known (a missing date leaves out "on ...").
std::string describeTransfer(const Ledger& l, const TransferSpec& s);

}  // namespace tf
