// Reconcile session: compare the register against a bank statement.
//
//   opening    = sum of already-reconciled splits in the account
//   cleared    = opening + sum(amount of checked items)
//   difference = statementBalance - cleared        (finish allowed only when 0)
// Items offered = every non-reconciled split in the account dated <= statementDate
// (+ later-dated items so the user can see them; they start unchecked).
// Items already Cleared (e.g. matched by OFX import) start checked.
// finish() marks checked items Reconciled and records the reconciliation.
#pragma once
#include <vector>

#include "Ledger.h"

namespace tf {

struct ReconcileItem {
    Id splitId = kNoId;
    Id txnId = kNoId;
    Date date;
    std::string num;
    std::string payee;
    Money amount;      // raw, on the account
    bool checked = false;
    bool afterStatement = false;
};

class ReconcileSession {
public:
    ReconcileSession(Ledger& ledger, Id accountId, Date statementDate, Money statementBalance);

    Id accountId() const { return account_; }
    Date statementDate() const { return date_; }
    Money statementBalance() const { return stmtBal_; }
    void setStatement(Date d, Money bal);

    const std::vector<ReconcileItem>& items() const { return items_; }
    void setChecked(size_t index, bool on);
    void toggle(size_t index) { setChecked(index, !items_.at(index).checked); }
    void checkAllThrough(Date d);  // check every item dated <= d

    Money opening() const { return opening_; }
    Money clearedBalance() const;
    Money difference() const { return stmtBal_ - clearedBalance(); }
    Money checkedDeposits() const;     // sum of positive checked
    Money checkedWithdrawals() const;  // sum of negative checked (negative number)
    bool balanced() const { return difference().isZero(); }

    // Bank-to-book proof (the classic bank reconciliation):
    //   statement balance + outstanding deposits + outstanding withdrawals (negative)
    //   = adjusted bank balance, which must equal the book (register) balance at the statement date.
    // Outstanding = unchecked items dated on or before the statement date.
    Money outstandingDeposits() const;     // sum of positive unchecked (deposits in transit)
    Money outstandingWithdrawals() const;  // sum of negative unchecked (outstanding checks/payments), negative
    int outstandingCount(bool deposits) const;
    Money adjustedBankBalance() const { return stmtBal_ + outstandingDeposits() + outstandingWithdrawals(); }
    // Register balance of the account as of the statement date, read from the ledger (independent of the session).
    Money bookBalance() const;

    // Persists: checked -> Reconciled; unchecked items that were Cleared stay Cleared.
    // Throws std::logic_error if not balanced and !force.
    void finish(bool force = false);
    // Saves checked state as Cleared without reconciling ("finish later").
    void postpone();

    // Statement suggestion from the last OFX import of this account (date, balance).
    static std::optional<std::pair<Date, Money>> suggestedStatement(const Ledger& ledger, Id accountId);

private:
    void load();
    Ledger& ledger_;
    Id account_;
    Date date_;
    Money stmtBal_;
    Money opening_;
    std::vector<ReconcileItem> items_;
};

}  // namespace tf
