// Plain data types shared by storage, importers, and UI.
//
// Sign convention (GnuCash-style, debit positive):
//   split.amount > 0  => debit  (increases Asset/Expense)
//   split.amount < 0  => credit (increases Liability/Income/Equity)
// A transaction is balanced when the sum of its split amounts is zero.
// Raw account balance = sum of its splits. For display, use displayBalance()
// which flips the sign of Liability/Income/Equity so "amount owed" and "income earned"
// read as positive. (Exception: the register shows credit cards like the QIF/bank does,
// i.e. raw sign, negative = owed; see RegisterView.)
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Date.h"
#include "Money.h"

namespace tf {

using Id = int64_t;
constexpr Id kNoId = 0;

enum class AccountType : int { Asset = 0, Liability = 1, Income = 2, Expense = 3, Equity = 4 };

// UI/behavior hint within a type (bank vs credit card vs cash...).
// Investment: a brokerage/retirement account. Its own splits are its CASH; each security it holds
// is a child account of kind Security (see Invest.h) whose splits carry share quantities and
// whose money balance is the remaining cost basis.
enum class AccountKind : int { Generic = 0, Bank = 1, Cash = 2, CreditCard = 3, Investment = 4, Loan = 5, Security = 6 };

const char* accountTypeName(AccountType t);  // "Asset", ...
std::optional<AccountType> accountTypeFromName(const std::string& s);
inline bool isDebitNormal(AccountType t) { return t == AccountType::Asset || t == AccountType::Expense; }
inline Money displayBalance(AccountType t, Money raw) { return isDebitNormal(t) ? raw : -raw; }

// Cleared state: 'n' new/uncleared, 'c' cleared (bank confirmed, e.g. OFX match), 'y' reconciled.
enum class ClearState : char { Uncleared = 'n', Cleared = 'c', Reconciled = 'y' };

struct Account {
    Id id = kNoId;
    Id parentId = kNoId;  // kNoId for top-level
    std::string name;     // leaf name, e.g. "Groceries"
    std::string fullName; // "Expenses:Food:Groceries" (computed on load)
    AccountType type = AccountType::Asset;
    AccountKind kind = AccountKind::Generic;
    std::string description;
    std::string ofxAcctId;   // bank account id used to auto-map OFX files
    bool placeholder = false;  // grouping node, no direct postings expected
    bool hidden = false;
    bool onBudget = true;      // asset/liability: participates in envelope budget ("on budget" in Actual)
    int sortOrder = 0;
    Id securityId = kNoId;     // kind Security: the security this holding account holds
    // Stored in account_info (one row per account that has any of them; see Ledger.cpp).
    std::string number;        // account number: optional, letters and digits, up to 34 (IBAN); shown masked
    std::optional<int> aprMilli;       // APR in thousandths of a percent (24.99% = 24990); nullopt = not set
    Date aprDate;                      // when that APR took effect (optional)
    std::optional<Money> creditLimit;  // credit limit / line of credit (0 to kMaxCreditLimit); nullopt = not set
};
// The largest credit limit an account may carry (10 trillion): a book holding more (or a negative
// one) reads as "not set", so no limit arithmetic can overflow.
constexpr int64_t kMaxCreditLimitCents = 1'000'000'000'000'000LL;

struct Split {
    Id id = kNoId;
    Id txnId = kNoId;
    Id accountId = kNoId;
    Money amount;
    std::string memo;
    ClearState state = ClearState::Uncleared;
    Date reconcileDate;     // set when state == Reconciled
    std::string fitid;      // bank transaction id (OFX), for duplicate detection
    int64_t quantity = 0;   // share units (1/10000 share) on a Security account; 0 elsewhere
};

struct Transaction {
    Id id = kNoId;
    Date date;
    std::string num;      // check number / reference
    std::string payee;    // payee name (normalized into payees table)
    std::string memo;     // transaction-level notes
    std::vector<Split> splits;

    Money imbalance() const {
        Money s;
        for (auto& sp : splits) s += sp.amount;
        return s;
    }
    // The split(s) touching account a, summed.
    Money amountFor(Id accountId) const {
        Money s;
        for (auto& sp : splits)
            if (sp.accountId == accountId) s += sp.amount;
        return s;
    }
};

}  // namespace tf
