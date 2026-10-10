// General journal and split editing (UI-independent, tested).
//
// General journal: every transaction in a period with all of its splits as debits and credits,
// optionally only the transactions that touch chosen accounts (their sub-accounts included) or
// match a word. Within a transaction the debit lines come first, then the credits, each in the
// order they were entered. Totals add every shown split: debits always equal credits, because
// every transaction balances.
//
// Split editing: a draft transaction's split lines are checked before saving (every line with an
// amount needs an account, at least two lines, no share-carrying holding accounts, debits equal to
// credits). balanceSplits() offers the explicit way out of an imbalance: the difference goes to a
// chosen account (an existing line of it is adjusted, else a line is added).
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

struct JournalLine {
    Id splitId = kNoId;
    Id accountId = kNoId;
    std::string account;   // full path "Expenses:Food:Groceries"
    std::string memo;
    Money debit, credit;   // one of them is zero
    ClearState state = ClearState::Uncleared;
    bool filtered = false; // the line is in one of the chosen accounts
};

struct JournalEntry {
    Id txnId = kNoId;
    Date date;
    std::string num, description, memo;  // description: the payee (else the memo)
    std::vector<JournalLine> lines;       // debits first, then credits
    Money total;                          // sum of the debits (= sum of the credits)
};

struct JournalSpec {
    Date from, to = Date(99991231);   // inclusive
    std::vector<Id> accounts;         // empty: every transaction; else touching these (subtrees)
    std::string text;                 // in payee, memo, number or a split's memo / account (any case)
};

struct Journal {
    std::vector<JournalEntry> entries;  // date order (then the order they were entered)
    Money debits, credits;
    int lines = 0;
    bool balanced() const { return debits == credits; }
};

Journal generalJournal(const Ledger& l, const JournalSpec& spec);

// ---- split editing ----
struct SplitCheck {
    Money debits, credits;     // of the lines with an account or an amount
    Money imbalance;           // debits - credits (0 when balanced)
    int lines = 0;             // lines that will be saved (an amount or an account)
    std::string error;         // "" when it can be saved
    int errorLine = -1;        // the line it is about (index into the draft), -1 none
    bool balanced() const { return imbalance.isZero(); }
    bool ok() const { return error.empty(); }
};
// Checks a draft's splits. Empty lines (no account, no amount) are ignored.
SplitCheck checkSplits(const Ledger& l, const std::vector<Split>& splits);
// Drops empty lines (no account and no amount; or an account with a zero amount when the
// transaction has more than two lines).
std::vector<Split> cleanSplits(const std::vector<Split>& splits);
// Makes the splits sum to zero with `accountId`: its existing line (the last one) is adjusted,
// else a new line is added with memo `memo`.
void balanceSplits(std::vector<Split>& splits, Id accountId, const std::string& memo = "");
// True when a transaction is an investment action (edited in its investment account only).
bool isInvestmentTransaction(const Ledger& l, Id txnId);

}  // namespace tf
