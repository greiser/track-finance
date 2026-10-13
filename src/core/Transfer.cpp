#include "Transfer.h"

#include <stdexcept>

namespace tf {

namespace {

// Far above any real transfer; keeps every balance computed from it clear of overflow.
constexpr int64_t kMaxTransferCents = 1'000'000'000'000'000LL;  // 10 trillion

bool isAssetOrLiability(AccountType t) { return t == AccountType::Asset || t == AccountType::Liability; }

}  // namespace

bool isTransferAccount(const Ledger& l, const Account& a) {
    if (!isAssetOrLiability(a.type) || a.parentId == kNoId || a.hidden || a.placeholder) return false;
    if (a.kind == AccountKind::Investment || a.kind == AccountKind::Security) return false;
    return l.children(a.id).empty();  // a group of accounts is not posted to
}

std::vector<const Account*> transferAccounts(const Ledger& l) {
    std::vector<const Account*> out;
    for (auto& a : l.accounts())
        if (isTransferAccount(l, a)) out.push_back(&a);
    return out;
}

Money amountOwed(const Ledger& l, Id account) {
    const Account* a = l.account(account);
    if (!a || a->type != AccountType::Liability) return Money();
    Money owed = -l.balance(account);
    return owed.isNegative() ? Money() : owed;
}

Id paymentSource(const Ledger& l, Id payee) {
    // newest first: the last payment into the card names the account it is usually paid from
    auto rows = l.registerRows(payee);
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        if (it->amount.cents <= 0 || it->counterId == kNoId) continue;  // a charge, or a split
        const Account* src = l.account(it->counterId);
        if (src && src->type == AccountType::Asset && (src->kind == AccountKind::Bank || src->kind == AccountKind::Cash) &&
            isTransferAccount(l, *src))
            return src->id;
    }
    for (auto* a : transferAccounts(l))
        if (a->type == AccountType::Asset && a->kind == AccountKind::Bank) return a->id;
    return kNoId;
}

TransferDefaults transferDefaults(const Ledger& l, Id current) {
    TransferDefaults d;
    const Account* a = l.account(current);
    if (!a || !isTransferAccount(l, *a)) {
        // from elsewhere: start from the first bank account, the usual source
        for (auto* t : transferAccounts(l))
            if (t->type == AccountType::Asset && t->kind == AccountKind::Bank) { d.from = t->id; break; }
        return d;
    }
    if (isPayable(*a)) {
        d.to = a->id;
        d.from = paymentSource(l, a->id);
    } else {
        d.from = a->id;
    }
    return d;
}

std::string defaultTransferPayee(const Ledger& l, Id from, Id to) {
    (void)from;
    const Account* t = l.account(to);
    if (t && t->type == AccountType::Liability) return t->kind == AccountKind::CreditCard ? "Credit card payment" : "Loan payment";
    return "Transfer";
}

std::string checkTransfer(const Ledger& l, const TransferSpec& s) {
    const Account* f = l.account(s.from);
    const Account* t = l.account(s.to);
    if (!f) return "Choose the account the money comes from.";
    if (!t) return "Choose the account the money goes to.";
    if (s.from == s.to) return "Choose two different accounts.";
    if (!isTransferAccount(l, *f)) return f->name + " can't be used for a transfer here.";
    if (!isTransferAccount(l, *t)) return t->name + " can't be used for a transfer here.";
    if (s.amount.cents <= 0) return "Enter an amount greater than zero.";
    if (s.amount.cents > kMaxTransferCents) return "That amount is too large.";
    if (!s.date.valid()) return "Enter the date as mm/dd/yyyy.";
    return {};
}

Transaction buildTransfer(const Ledger& l, const TransferSpec& s) {
    if (auto why = checkTransfer(l, s); !why.empty()) throw std::invalid_argument(why);
    Transaction t;
    t.date = s.date;
    t.payee = s.payee;
    t.memo = s.memo;
    t.splits = {Split{kNoId, kNoId, s.from, -s.amount}, Split{kNoId, kNoId, s.to, s.amount}};
    return t;
}

std::string describeTransfer(const Ledger& l, const TransferSpec& s) {
    const Account* f = l.account(s.from);
    const Account* t = l.account(s.to);
    if (!f || !t || s.from == s.to || s.amount.cents <= 0) return {};
    std::string out = "Moves " + s.amount.format() + " from " + f->name + " to " + t->name;
    if (s.date.valid()) out += " on " + s.date.us();
    out += ": ";
    out += f->type == AccountType::Liability ? "the amount owed on " + f->name + " goes up" : f->name + " goes down";
    out += " and ";
    out += t->type == AccountType::Liability ? "the amount owed on " + t->name + " goes down" : t->name + " goes up";
    out += ".";
    if (f->onBudget == t->onBudget) out += " Not spending: no budget category changes.";
    else if (f->onBudget) out += " " + t->name + " is off budget, so this money leaves your budget.";
    else out += " " + f->name + " is off budget, so this money comes into your budget to assign.";
    return out;
}

}  // namespace tf
