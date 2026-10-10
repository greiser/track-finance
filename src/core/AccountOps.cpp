#include "AccountOps.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "QifImport.h"
#include "Schedule.h"

namespace tf {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

[[noreturn]] void fail(const std::string& why) { throw std::invalid_argument(why); }

const Account& need(const Ledger& l, Id id) {
    auto* a = l.account(id);
    if (!a) fail("That account no longer exists.");
    return *a;
}

bool isBalanceSheetCash(AccountType t) { return t == AccountType::Asset || t == AccountType::Liability; }

bool inSubtree(const Ledger& l, Id root, Id id) {
    for (Id p = id; p != kNoId;) {
        if (p == root) return true;
        auto* a = l.account(p);
        p = a ? a->parentId : kNoId;
    }
    return false;
}

Id resolveParent(Ledger& l, Id parentId, AccountType t) {
    if (parentId == kNoId) return rootAccount(l, t);
    return parentId;
}

}  // namespace

const std::vector<PresetInfo>& accountPresets() {
    static const std::vector<PresetInfo> p = {
        {AccountPreset::Bank, "Bank account", "Checking or savings",
         "Money you keep at a bank. Deposits raise the balance and payments lower it.",
         AccountType::Asset, AccountKind::Bank, true, true},
        {AccountPreset::Cash, "Cash", "Wallet or petty cash",
         "Physical money you carry. Track it to see where cash goes.",
         AccountType::Asset, AccountKind::Cash, true, true},
        {AccountPreset::Investment, "Investment", "Brokerage, 401(k), IRA",
         "Cash plus the stocks, ETFs and funds it holds. Enter the cash now, then buy or add holdings. Usually off budget: it counts toward net worth.",
         AccountType::Asset, AccountKind::Investment, false, true},
        {AccountPreset::Property, "Property", "House, car, other asset",
         "Something valuable you own. Record its value; update it when the value changes.",
         AccountType::Asset, AccountKind::Generic, false, true},
        {AccountPreset::CreditCard, "Credit card", "Card balance you owe",
         "Money you owe the card issuer. Enter what you owe today; it is recorded as debt.",
         AccountType::Liability, AccountKind::CreditCard, true, true},
        {AccountPreset::Loan, "Loan", "Mortgage, car or student loan",
         "Money you borrowed. Enter what you still owe; payments bring it down.",
         AccountType::Liability, AccountKind::Loan, false, true},
        {AccountPreset::Expense, "Spending category", "Groceries, rent, fun",
         "A budget category for money going out. It has no balance of its own.",
         AccountType::Expense, AccountKind::Generic, true, false},
        {AccountPreset::Income, "Income source", "Salary, interest, gifts",
         "Where money comes from. Totals show up in reports and budget funding.",
         AccountType::Income, AccountKind::Generic, true, false},
    };
    return p;
}

const PresetInfo& presetInfo(AccountPreset p) {
    for (auto& i : accountPresets())
        if (i.preset == p) return i;
    return accountPresets().front();
}

AccountPreset presetFor(const Account& a) {
    switch (a.type) {
        case AccountType::Asset:
            switch (a.kind) {
                case AccountKind::Bank: return AccountPreset::Bank;
                case AccountKind::Cash: return AccountPreset::Cash;
                case AccountKind::Investment: return AccountPreset::Investment;
                default: return AccountPreset::Property;
            }
        case AccountType::Liability: return a.kind == AccountKind::CreditCard ? AccountPreset::CreditCard : AccountPreset::Loan;
        case AccountType::Income: return AccountPreset::Income;
        case AccountType::Expense:
        case AccountType::Equity: return AccountPreset::Expense;
    }
    return AccountPreset::Bank;
}

Money openingRaw(AccountType t, Money shown) { return isDebitNormal(t) ? shown : -shown; }

std::string validateAccountName(const Ledger& l, Id parentId, const std::string& rawName, Id self) {
    std::string name = trim(rawName);
    if (name.empty()) return "Enter a name for the account.";
    if (name.find(':') != std::string::npos) return "A name can't contain a colon (:).";
    // QIF (export, and Quicken / GnuCash) gives these a meaning inside category and transfer fields
    if (name.find_first_of("[]/|") != std::string::npos) return "A name can't contain [ ] / or |.";
    // a line break or control character of any kind (the QIF rule, QifImport.h) would split the
    // name across lines or records in an export
    if (qifValue(name) != name) return "A name can't contain a line break or control character.";
    if (name.size() > 120) return "That name is too long (120 characters at most).";
    auto ln = lower(name);
    for (auto& a : l.accounts()) {
        if (a.id == self || a.parentId != parentId) continue;
        if (lower(a.name) == ln) {
            const Account* p = l.account(parentId);
            std::string where = p ? p->fullName : std::string("the top level");
            return "\"" + a.name + "\" already exists in " + where + (a.hidden ? " (closed)." : ".");
        }
    }
    return {};
}

std::vector<const Account*> parentChoices(const Ledger& l, AccountType t, Id self) {
    std::vector<const Account*> out;
    for (auto& a : l.accounts()) {
        if (a.type != t || a.hidden) continue;
        if (self != kNoId && inSubtree(l, self, a.id)) continue;
        if (a.parentId == kNoId) out.insert(out.begin(), &a);
        else out.push_back(&a);
    }
    return out;
}

Id rootAccount(Ledger& l, AccountType t) {
    for (auto& a : l.accounts())
        if (a.parentId == kNoId && a.type == t && a.name == Ledger::rootName(t)) return a.id;
    for (auto& a : l.accounts())
        if (a.parentId == kNoId && a.type == t) return a.id;
    Account a;
    a.name = Ledger::rootName(t);
    a.type = t;
    a.placeholder = true;
    return l.addAccount(a);
}

Id openingBalancesAccount(Ledger& l) {
    if (auto* a = l.findAccount("Equity:Opening Balances")) return a->id;
    Account a;
    a.parentId = rootAccount(l, AccountType::Equity);
    a.name = "Opening Balances";
    a.type = AccountType::Equity;
    return l.addAccount(a);
}

Id createAccount(Ledger& l, const NewAccountSpec& s) {
    Id parent = resolveParent(l, s.parentId, s.type);
    const Account& p = need(l, parent);
    if (p.type != s.type) fail("A " + std::string(accountTypeName(s.type)) + " account can't be placed inside " + p.fullName + ".");
    if (auto why = validateAccountName(l, parent, s.name); !why.empty()) fail(why);
    bool hasBalance = isBalanceSheetCash(s.type);
    if (hasBalance && !s.openingBalance.isZero() && !s.openingDate.valid()) fail("Enter the date of the opening balance.");

    DbTxn tx(l.db());
    Account a;
    a.parentId = parent;
    a.name = trim(s.name);
    a.type = s.type;
    a.kind = s.kind;
    a.description = s.description;
    a.onBudget = hasBalance ? s.onBudget : true;
    Id id = l.addAccount(a);
    if (hasBalance && !s.openingBalance.isZero()) {
        Id ob = openingBalancesAccount(l);
        Money raw = openingRaw(s.type, s.openingBalance);
        Transaction t;
        t.date = s.openingDate;
        t.payee = "Opening Balance";
        Split mine;
        mine.accountId = id;
        mine.amount = raw;
        mine.state = ClearState::Cleared;
        Split eq;
        eq.accountId = ob;
        eq.amount = -raw;
        t.splits = {mine, eq};
        l.addTransaction(t);
    }
    tx.commit();
    return id;
}

AccountEdit currentEdit(const Ledger& l, Id id) {
    const Account& a = need(l, id);
    AccountEdit e;
    e.name = a.name;
    e.parentId = a.parentId;
    e.type = a.type;
    e.kind = a.kind;
    e.onBudget = a.onBudget;
    e.description = a.description;
    return e;
}

AccountUsage accountUsage(const Ledger& l, Id id) {
    const Account& a = need(l, id);
    AccountUsage u;
    u.isRoot = a.parentId == kNoId;
    u.ownSplits = l.splitCount(id);
    for (Id d : l.descendants(id, true)) u.subtreeSplits += d == id ? u.ownSplits : l.splitCount(d);
    for (auto* c : l.children(id)) {
        u.children++;
        if (!c->hidden) u.openChildren++;
    }
    u.balance = l.balance(id, std::nullopt, false);
    auto st = const_cast<Ledger&>(l).db().prepare(
        "SELECT MIN(t.date), MAX(t.date) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=?");
    st.bind(1, id);
    if (st.step() && !st.isNull(0)) {
        u.first = Date(static_cast<int>(st.i64(0)));
        u.last = Date(static_cast<int>(st.i64(1)));
    }
    return u;
}

bool canChangeType(const Ledger& l, Id id) {
    auto u = accountUsage(l, id);
    return !u.isRoot && u.subtreeSplits == 0;
}

std::string checkAccountEdit(const Ledger& l, Id id, const AccountEdit& e) {
    const Account& a = need(l, id);
    bool root = a.parentId == kNoId;
    if (root) {
        if (trim(e.name) != a.name || e.parentId != kNoId || e.type != a.type)
            return a.name + " is a built-in group; it can't be renamed or moved.";
        return {};
    }
    if (e.type != a.type && !canChangeType(l, id))
        return "The type can't change because transactions are already posted here. Close it and create a new account instead.";
    Id parent = e.parentId;
    if (parent == kNoId) {
        // the root of the (new) type
        for (auto& r : l.accounts())
            if (r.parentId == kNoId && r.type == e.type) { parent = r.id; break; }
    }
    const Account* p = l.account(parent);
    if (!p) return "Choose where the account belongs.";
    if (p->type != e.type) return "It can't be placed inside " + p->fullName + " because that holds a different type of account.";
    if (inSubtree(l, id, parent)) return "An account can't be placed inside itself.";
    return validateAccountName(l, parent, e.name, id);
}

void editAccount(Ledger& l, Id id, const AccountEdit& e) {
    if (auto why = checkAccountEdit(l, id, e); !why.empty()) fail(why);
    Account a = need(l, id);
    bool root = a.parentId == kNoId;
    DbTxn tx(l.db());
    AccountType oldType = a.type;
    if (!root) {
        a.name = trim(e.name);
        a.parentId = resolveParent(l, e.parentId, e.type);
        a.type = e.type;
    }
    a.kind = e.kind;
    a.onBudget = e.onBudget;
    a.description = e.description;
    l.updateAccount(a);
    if (a.type != oldType) {
        for (Id d : l.descendants(id, false)) {
            Account c = *l.account(d);
            c.type = a.type;
            l.updateAccount(c);
        }
    }
    tx.commit();
}

bool closeNeedsTransfer(const Ledger& l, Id id) {
    const Account& a = need(l, id);
    return isBalanceSheetCash(a.type) && !l.balance(id, std::nullopt, false).isZero();
}

std::string closeBlocker(const Ledger& l, Id id) {
    const Account& a = need(l, id);
    if (a.parentId == kNoId) return a.name + " is a built-in group; it can't be closed.";
    if (a.hidden) return a.name + " is already closed.";
    auto u = accountUsage(l, id);
    if (u.openChildren > 0) return a.name + " still has open sub-accounts. Close those first.";
    return {};
}

std::vector<const Account*> transferTargets(const Ledger& l, Id from) {
    const Account& f = need(l, from);
    std::vector<const Account*> out;
    for (auto& a : l.accounts()) {
        if (a.id == from || a.hidden || a.parentId == kNoId) continue;
        if (a.kind == AccountKind::Security) continue;  // holdings move only through investment actions
        if (!l.children(a.id).empty() && a.kind != AccountKind::Investment) continue;  // leaves (and investment cash)
        bool sameClass = isBalanceSheetCash(f.type) ? isBalanceSheetCash(a.type) : a.type == f.type;
        if (sameClass) out.push_back(&a);
    }
    return out;
}

std::vector<const Account*> closeTargets(const Ledger& l, Id from) {
    const Account& f = need(l, from);
    auto out = transferTargets(l, from);
    if (!isBalanceSheetCash(f.type)) return out;
    // Also allow writing the balance off: to equity (e.g. Opening Balances) or to a category,
    // so a lone checking account never has to be swept into a credit card.
    for (AccountType t : {AccountType::Equity, AccountType::Income, AccountType::Expense}) {
        for (auto& a : l.accounts()) {
            if (a.type != t || a.id == from || a.hidden || a.parentId == kNoId) continue;
            if (!l.children(a.id).empty()) continue;
            out.push_back(&a);
        }
    }
    return out;
}

Id suggestTransferTarget(const Ledger& l, Id from) {
    const Account& f = need(l, from);
    auto targets = transferTargets(l, from);
    auto bal = l.allBalances();
    auto rank = [&](const Account* a) {
        int r = 0;
        if (a->type == f.type) r += 4;
        if (a->kind == f.kind) r += 2;
        if (a->onBudget == f.onBudget) r += 1;
        return r;
    };
    const Account* best = nullptr;
    for (auto* a : targets) {
        if (!best) { best = a; continue; }
        int ra = rank(a), rb = rank(best);
        if (ra > rb || (ra == rb && bal[a->id].abs() > bal[best->id].abs())) best = a;
    }
    // Only suggest an account of the same type: sweeping a checking balance into a credit card
    // (or a card's debt into checking) by just pressing Enter is never a safe default.
    return best && best->type == f.type ? best->id : kNoId;
}

void closeAccount(Ledger& l, Id id, Id transferTo, Date date) {
    if (auto why = closeBlocker(l, id); !why.empty()) fail(why);
    Account a = need(l, id);
    DbTxn tx(l.db());
    if (closeNeedsTransfer(l, id)) {
        if (transferTo == kNoId) fail(a.name + " still holds a balance. Choose an account to move it to.");
        const Account& to = need(l, transferTo);
        if (to.id == id || to.hidden || to.parentId == kNoId || !l.children(to.id).empty())
            fail("Choose an open account or category to receive the balance.");
        if (!date.valid()) fail("Enter the date of the closing transfer.");
        Money raw = l.balance(id, std::nullopt, false);
        Transaction t;
        t.date = date;
        t.payee = "Closing balance";
        t.memo = "Closed " + a.name;
        Split out;
        out.accountId = id;
        out.amount = -raw;
        out.state = ClearState::Cleared;
        Split in;
        in.accountId = transferTo;
        in.amount = raw;
        t.splits = {out, in};
        l.addTransaction(t);
    }
    a.hidden = true;
    l.updateAccount(a);
    tx.commit();
}

void reopenAccount(Ledger& l, Id id) {
    const Account& a0 = need(l, id);
    if (!a0.hidden) fail(a0.name + " is already open.");
    DbTxn tx(l.db());
    for (Id p = id; p != kNoId;) {
        Account a = need(l, p);
        if (a.hidden) {
            a.hidden = false;
            l.updateAccount(a);
        }
        p = a.parentId;
    }
    tx.commit();
}

std::string deleteBlocker(const Ledger& l, Id id) {
    const Account& a = need(l, id);
    if (a.parentId == kNoId) return a.name + " is a built-in group; it can't be deleted.";
    auto u = accountUsage(l, id);
    if (u.children > 0) return a.name + " has sub-accounts. Move or delete them first.";
    if (u.ownSplits > 0)
        return a.name + " has " + std::to_string(u.ownSplits) + (u.ownSplits == 1 ? " transaction" : " transactions") +
               ". Deleting it would erase that history.";
    if (int n = schedulesUsingAccount(l, id); n > 0)
        return a.name + " is used by " + std::to_string(n) + (n == 1 ? " scheduled transaction" : " scheduled transactions") +
               ". Change or delete " + (n == 1 ? "it" : "them") + " first (Bills & income).";
    return {};
}

void deleteAccount(Ledger& l, Id id) {
    if (auto why = deleteBlocker(l, id); !why.empty()) fail(why);
    DbTxn tx(l.db());
    for (const char* sql : {"DELETE FROM budget WHERE account_id=?", "DELETE FROM budget_category WHERE account_id=?",
                            "DELETE FROM category_meta WHERE account_id=?", "DELETE FROM reconciliations WHERE account_id=?",
                            "DELETE FROM accounts WHERE id=?"}) {
        auto st = l.db().prepare(sql);
        st.bind(1, id);
        st.run();
    }
    tx.commit();
    l.reload();
}

int moveTransactions(Ledger& l, Id from, Id to) {
    const Account& f = need(l, from);
    const Account& t = need(l, to);
    if (from == to) fail("Choose a different account to move the transactions to.");
    if (t.hidden) fail(t.name + " is closed. Reopen it first or choose another account.");
    if (!l.children(to).empty()) fail(t.fullName + " is a group. Choose one of its accounts.");
    bool bothCash = isBalanceSheetCash(f.type) && isBalanceSheetCash(t.type);
    if (!bothCash && f.type != t.type) fail("Transactions can only move to an account of the same kind.");
    DbTxn tx(l.db());
    auto st = l.db().prepare("UPDATE splits SET account_id=? WHERE account_id=?");
    st.bind(1, to).bind(2, from);
    st.run();
    int moved = l.db().changes();
    for (const char* sql : {"UPDATE schedule_splits SET account_id=? WHERE account_id=?", "UPDATE schedules SET account_id=? WHERE account_id=?",
                            "UPDATE schedules SET loan_liability=? WHERE loan_liability=?",
                            "UPDATE schedules SET loan_interest=? WHERE loan_interest=?",
                            "UPDATE schedules SET loan_escrow_acct=? WHERE loan_escrow_acct=?"}) {
        auto u = l.db().prepare(sql);
        u.bind(1, to).bind(2, from);
        u.run();
    }
    if (f.type == AccountType::Expense && t.type == AccountType::Expense) {
        auto mv = l.db().prepare(
            "INSERT INTO budget(budget_id,account_id,month,assigned) SELECT budget_id,?,month,assigned FROM budget WHERE account_id=? "
            "ON CONFLICT(budget_id,account_id,month) DO UPDATE SET assigned=assigned+excluded.assigned");
        mv.bind(1, to).bind(2, from);
        mv.run();
        auto del = l.db().prepare("DELETE FROM budget WHERE account_id=?");
        del.bind(1, from);
        del.run();
    }
    tx.commit();
    l.reload();
    return moved;
}

}  // namespace tf
