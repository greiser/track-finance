// Account management: create (with an opening balance), edit/rename/move, close (hide while
// keeping history, optionally sweeping the balance to another account), reopen, delete (only
// when nothing posts to it) and moving transactions between accounts.
//
// Every function validates its input and throws std::invalid_argument with a plain-language
// message when the operation is not allowed, so the UI can show the reason verbatim. UI code
// wraps each call in makeSnapshot() (Commands.h), which makes it undoable.
//
// "Closed" is stored as Account::hidden: the account disappears from the sidebar, register
// pickers and budget categories, but its transactions stay in every report and it can be
// reopened. The Accounts screen still lists it (dimmed) so its history stays reachable.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

// What the user picks in the "new account" dialog. Each preset maps onto a (type, kind) pair
// and carries sensible defaults; the text explains it in plain language.
enum class AccountPreset { Bank, Cash, Investment, Property, CreditCard, Loan, Expense, Income };

struct PresetInfo {
    AccountPreset preset;
    const char* label;       // "Bank account"
    const char* hint;        // short line under the label: "Checking or savings"
    const char* explain;     // one or two plain-language sentences
    AccountType type;
    AccountKind kind;
    bool onBudget;           // default for the "on budget" switch
    bool hasBalance;         // balance-sheet account (opening balance, on/off budget apply)
};
const std::vector<PresetInfo>& accountPresets();
const PresetInfo& presetInfo(AccountPreset p);
AccountPreset presetFor(const Account& a);

// Converts the opening balance as the user reads it (assets: money held; liabilities: amount
// owed, positive) into the raw debit-positive amount posted to the account.
Money openingRaw(AccountType t, Money shown);

// "" when `name` is acceptable for an account under `parentId`, else the reason. `self` is the
// account being renamed (ignored in the duplicate check).
std::string validateAccountName(const Ledger& l, Id parentId, const std::string& name, Id self = kNoId);

// Accounts that can hold a new/moved account of type `t`: the type's root first, then every
// open account of that type, excluding `self` and its subtree. Display order.
std::vector<const Account*> parentChoices(const Ledger& l, AccountType t, Id self = kNoId);
// Top-level account for type t (Assets, Liabilities, ...), created if missing.
Id rootAccount(Ledger& l, AccountType t);
// Equity:Opening Balances, created if missing.
Id openingBalancesAccount(Ledger& l);

// ---- account number, APR and credit limit ----
// The account number is optional: letters and digits only, up to 34 (an IBAN). Spaces, dashes and
// dots typed for readability are dropped; anything else is refused.
constexpr size_t kMaxAccountNumber = 34;
std::string normalizeAccountNumber(const std::string& typed);  // "4000 1234-5678 3391" -> "4000123456783391"
std::string validateAccountNumber(const std::string& typed);   // "" when acceptable (empty is)
// "••3391": two bullets and the last four characters (all of a shorter number); "" for none.
std::string maskAccountNumber(const std::string& number);
// The OFX ACCTID (or any bank's id for an account) names this account number: equal ignoring
// case, spaces and dashes, or `id` ends with the account's last four (when the number is at least
// four long) or the number ends with the id's last four.
bool accountNumberMatches(const std::string& number, const std::string& id);

// APR as typed ("24.99", "24.99%", "7.125") -> thousandths of a percent (24990, 7125). nullopt
// with a plain reason when it is not a number from 0 to 100 with up to 3 decimals.
std::optional<int> parseApr(const std::string& typed, std::string* why = nullptr);
std::string formatApr(int aprMilli);  // 24990 -> "24.99%", 7125 -> "7.125%", 0 -> "0%"
// Which accounts carry the fields: an APR on every liability (cards, lines of credit, loans); a
// credit limit on cards and lines of credit (liabilities other than loans).
bool accountHasApr(AccountType t, AccountKind k);
bool accountHasCreditLimit(AccountType t, AccountKind k);

// Interest a month on what is owed at the APR: owed x APR / 12, rounded to the cent (an
// estimate: cards charge on the average daily balance). Zero when nothing is owed.
Money estimatedMonthlyInterest(Money owed, int aprMilli);

// Owed / limit / available / utilization of a credit account, from its raw balance.
struct CreditStatus {
    Money owed;                  // what is owed (raw balance negated); negative = a credit balance
    bool hasLimit = false;
    Money limit;
    Money available;             // limit - owed (negative when over the limit)
    int utilizationBp = 0;       // owed / limit in basis points (10000 = 100%); 0 when nothing owed
    bool overLimit = false;      // owed > limit
    enum class Level { Ok, Warn, High } level = Level::Ok;  // Warn above 30%, High above 90% or over the limit
    bool hasApr = false;
    int aprMilli = 0;
    Money monthlyInterest;       // estimatedMonthlyInterest(owed, apr)
};
CreditStatus creditStatus(const Account& a, Money rawBalance);
// "21%" / "21.4%" (one decimal below 10%, whole percent above)
std::string formatUtilization(int bp);

struct NewAccountSpec {
    std::string name;
    Id parentId = kNoId;              // kNoId = the type's root
    AccountType type = AccountType::Asset;
    AccountKind kind = AccountKind::Bank;
    bool onBudget = true;
    std::string description;          // notes
    Money openingBalance;             // shown sign (see openingRaw); ignored for income/expense
    Date openingDate;                 // required when openingBalance != 0
    std::string number;               // account number (validateAccountNumber)
    std::optional<int> aprMilli;      // liabilities only
    Date aprDate;
    std::optional<Money> creditLimit; // cards and lines of credit only; >= 0
};
// Creates the account and, for a nonzero opening balance, a cleared "Opening Balance"
// transaction against Equity:Opening Balances. Returns the new id.
Id createAccount(Ledger& l, const NewAccountSpec& s);

struct AccountEdit {
    std::string name;
    Id parentId = kNoId;              // kNoId = the type's root
    AccountType type = AccountType::Asset;
    AccountKind kind = AccountKind::Generic;
    bool onBudget = true;
    std::string description;
    std::string number;
    std::optional<int> aprMilli;
    Date aprDate;
    std::optional<Money> creditLimit;
};
AccountEdit currentEdit(const Ledger& l, Id id);
// True when the account's type (Asset/Liability/...) may change: nothing posts to its subtree.
bool canChangeType(const Ledger& l, Id id);
// "" when the edit is allowed, else the reason.
std::string checkAccountEdit(const Ledger& l, Id id, const AccountEdit& e);
// Applies a checked edit. A type change also retypes the subtree.
void editAccount(Ledger& l, Id id, const AccountEdit& e);

struct AccountUsage {
    int ownSplits = 0;        // splits posted directly to the account
    int subtreeSplits = 0;    // including sub-accounts
    int children = 0;         // direct sub-accounts
    int openChildren = 0;     // direct sub-accounts that are not closed
    Money balance;            // raw own balance (all dates)
    Date first, last;         // date range of own postings
    bool isRoot = false;
};
AccountUsage accountUsage(const Ledger& l, Id id);
// Closing needs a transfer target when a balance-sheet account still holds money.
bool closeNeedsTransfer(const Ledger& l, Id id);
// "" when the account can be closed (given a transfer target if one is needed), else the reason.
std::string closeBlocker(const Ledger& l, Id id);
// Best guess for where a closing balance should go: an open account of the same type and kind
// (largest balance first), else any open account of the same type.
Id suggestTransferTarget(const Ledger& l, Id from);
// Open accounts that can receive a closing balance or moved transactions from `from`.
std::vector<const Account*> transferTargets(const Ledger& l, Id from);
// Where a closing balance may go: transferTargets first, then equity, income and expense leaves
// (writing the balance off).
std::vector<const Account*> closeTargets(const Ledger& l, Id from);
// Hides the account. If it is a balance-sheet account with a nonzero balance, `transferTo` is
// required and a "Closing balance" transfer dated `date` brings it to zero first.
void closeAccount(Ledger& l, Id id, Id transferTo = kNoId, Date date = Date());
// Shows a closed account again (and any closed ancestors).
void reopenAccount(Ledger& l, Id id);

// "" when the account can be deleted outright (no transactions, no sub-accounts, not a root).
std::string deleteBlocker(const Ledger& l, Id id);
void deleteAccount(Ledger& l, Id id);
// Re-points every split of `from` to `to`; returns how many moved. Budget amounts move too
// when both are budget categories.
int moveTransactions(Ledger& l, Id from, Id to);

}  // namespace tf
