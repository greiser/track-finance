#include "Reconcile.h"

#include <stdexcept>

namespace tf {

ReconcileSession::ReconcileSession(Ledger& ledger, Id accountId, Date statementDate, Money statementBalance)
    : ledger_(ledger), account_(accountId), date_(statementDate), stmtBal_(statementBalance) {
    load();
}

void ReconcileSession::load() {
    opening_ = ledger_.reconciledBalance(account_);
    items_.clear();
    auto q = ledger_.db().prepare(
        "SELECT s.id,s.txn_id,t.date,t.num,COALESCE(p.name,''),s.amount,s.state FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "LEFT JOIN payees p ON p.id=t.payee_id WHERE s.account_id=? AND s.state<>'y' ORDER BY t.date,t.id,s.position");
    q.bind(1, account_);
    while (q.step()) {
        ReconcileItem it;
        it.splitId = q.i64(0);
        it.txnId = q.i64(1);
        it.date = Date(q.i32(2));
        it.num = q.str(3);
        it.payee = q.str(4);
        it.amount = Money(q.i64(5));
        it.afterStatement = it.date > date_;
        it.checked = q.str(6) == "c" && !it.afterStatement;
        items_.push_back(std::move(it));
    }
}

void ReconcileSession::setStatement(Date d, Money bal) {
    date_ = d;
    stmtBal_ = bal;
    for (auto& it : items_) it.afterStatement = it.date > date_;
}

void ReconcileSession::setChecked(size_t index, bool on) { items_.at(index).checked = on; }

void ReconcileSession::checkAllThrough(Date d) {
    for (auto& it : items_) it.checked = it.date <= d;
}

Money ReconcileSession::clearedBalance() const {
    Money m = opening_;
    for (auto& it : items_)
        if (it.checked) m += it.amount;
    return m;
}

Money ReconcileSession::checkedDeposits() const {
    Money m;
    for (auto& it : items_)
        if (it.checked && it.amount.cents > 0) m += it.amount;
    return m;
}

Money ReconcileSession::checkedWithdrawals() const {
    Money m;
    for (auto& it : items_)
        if (it.checked && it.amount.cents < 0) m += it.amount;
    return m;
}

Money ReconcileSession::outstandingDeposits() const {
    Money m;
    for (auto& it : items_)
        if (!it.checked && !it.afterStatement && it.amount.cents > 0) m += it.amount;
    return m;
}

Money ReconcileSession::outstandingWithdrawals() const {
    Money m;
    for (auto& it : items_)
        if (!it.checked && !it.afterStatement && it.amount.cents < 0) m += it.amount;
    return m;
}

int ReconcileSession::outstandingCount(bool deposits) const {
    int n = 0;
    for (auto& it : items_)
        if (!it.checked && !it.afterStatement && (deposits ? it.amount.cents > 0 : it.amount.cents < 0)) ++n;
    return n;
}

Money ReconcileSession::bookBalance() const { return ledger_.balance(account_, date_, false); }

// Finish and Finish later treat the items left unticked alike: one dated within the statement is
// not on it, so it is uncleared (a cleared item starts ticked, so unticking it said so); one dated
// after the statement keeps its state, as nobody looked at it for this statement.
void ReconcileSession::finish(bool force) {
    if (!balanced() && !force) throw std::logic_error("reconcile is out of balance by " + difference().format(true));
    DbTxn tx(ledger_.db());
    for (auto& it : items_) {
        if (it.checked) ledger_.setSplitState(it.splitId, ClearState::Reconciled, date_);
        else if (!it.afterStatement) ledger_.setSplitState(it.splitId, ClearState::Uncleared);
    }
    ledger_.recordReconciliation(account_, date_, stmtBal_);
    tx.commit();
    load();
}

void ReconcileSession::postpone() {
    DbTxn tx(ledger_.db());
    for (auto& it : items_) {
        if (it.checked) ledger_.setSplitState(it.splitId, ClearState::Cleared);
        else if (!it.afterStatement) ledger_.setSplitState(it.splitId, ClearState::Uncleared);
    }
    tx.commit();
}

std::optional<std::pair<Date, Money>> ReconcileSession::suggestedStatement(const Ledger& ledger, Id accountId) {
    auto v = ledger.meta("ofx_last_balance:" + std::to_string(accountId));
    auto sp = v.find(' ');
    if (sp == std::string::npos) return std::nullopt;
    auto bal = Money::parse(v.substr(sp + 1));
    if (!bal) return std::nullopt;
    return std::make_pair(Date(std::stoi(v.substr(0, sp))), *bal);
}

}  // namespace tf
