#include "AccountOps.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>

#include "Invest.h"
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

// "" when the number / APR / limit fit an account of this type and kind.
std::string checkAccountDetails(AccountType t, AccountKind k, const std::string& number, const std::optional<int>& apr,
                                const std::optional<Money>& limit) {
    if (auto why = validateAccountNumber(number); !why.empty()) return why;
    // an APR or limit on a type that has none is dropped when stored (a retyped account), not refused
    if (apr && accountHasApr(t, k) && (*apr < 0 || *apr > 100000)) return "Enter the APR as a percentage from 0 to 100, e.g. 24.99.";
    if (limit && accountHasCreditLimit(t, k) && limit->isNegative()) return "The credit limit can't be negative.";
    if (limit && accountHasCreditLimit(t, k) && limit->cents > kMaxCreditLimitCents) return "That credit limit is too large.";
    return {};
}

}  // namespace

// ---------------------------------------------------------------- number, APR, limit

std::string normalizeAccountNumber(const std::string& typed) {
    std::string out;
    for (char c : typed)
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string validateAccountNumber(const std::string& typed) {
    for (char c : typed) {
        auto u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != ' ' && c != '-' && c != '.')
            return "An account number holds only letters and digits (spaces and dashes are fine).";
    }
    if (normalizeAccountNumber(typed).size() > kMaxAccountNumber) return "An account number has at most 34 letters and digits.";
    return {};
}

std::string maskAccountNumber(const std::string& number) {
    if (number.empty()) return {};
    std::string tail = number.size() > 4 ? number.substr(number.size() - 4) : number;
    return "\xE2\x80\xA2\xE2\x80\xA2" + tail;  // U+2022 U+2022
}

bool accountNumberMatches(const std::string& number, const std::string& id) {
    std::string a = normalizeAccountNumber(number), b = normalizeAccountNumber(id);
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    auto endsWith = [](const std::string& s, const std::string& tail) {
        return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
    };
    // the bank sends the full number and the book keeps the last four, or the other way round
    if (a.size() >= 4 && b.size() > a.size() && endsWith(b, a)) return true;
    if (b.size() >= 4 && a.size() > b.size() && endsWith(a, b)) return true;
    return false;
}

std::optional<int> parseApr(const std::string& typed, std::string* why) {
    auto bad = [&](const char* w) -> std::optional<int> {
        if (why) *why = w;
        return std::nullopt;
    };
    std::string s = trim(typed);
    if (!s.empty() && s.back() == '%') s = trim(s.substr(0, s.size() - 1));
    if (s.empty()) return bad("Enter the APR as a percentage, e.g. 24.99.");
    int64_t whole = 0, frac = 0;
    int fracDigits = 0;
    bool dot = false, digits = false;
    for (char c : s) {
        if (c == '.' && !dot) { dot = true; continue; }
        if (!std::isdigit(static_cast<unsigned char>(c))) return bad("Enter the APR as a percentage, e.g. 24.99.");
        digits = true;
        if (dot) {
            if (++fracDigits > 3) return bad("The APR can have at most 3 decimals, e.g. 7.125.");
            frac = frac * 10 + (c - '0');
        } else {
            whole = whole * 10 + (c - '0');
            if (whole > 1000) return bad("The APR is a percentage from 0 to 100.");
        }
    }
    if (!digits) return bad("Enter the APR as a percentage, e.g. 24.99.");
    while (fracDigits < 3) { frac *= 10; ++fracDigits; }
    int64_t milli = whole * 1000 + frac;
    if (milli > 100000) return bad("The APR is a percentage from 0 to 100.");
    if (why) why->clear();
    return static_cast<int>(milli);
}

std::string formatApr(int aprMilli) {
    aprMilli = std::clamp(aprMilli, 0, 100000);  // a crafted value displays as the nearest real one
    int whole = aprMilli / 1000, frac = aprMilli % 1000;
    std::string s = std::to_string(whole);
    if (frac) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "%03d", frac);
        std::string f = buf;
        while (!f.empty() && f.back() == '0') f.pop_back();
        if (f.size() == 1) f += '0';  // 24.9 -> "24.90"
        s += "." + f;
    }
    return s + "%";
}

bool accountHasApr(AccountType t, AccountKind k) {
    (void)k;
    return t == AccountType::Liability;
}

bool accountHasCreditLimit(AccountType t, AccountKind k) { return t == AccountType::Liability && k != AccountKind::Loan; }

Money estimatedMonthlyInterest(Money owed, int aprMilli) {
    if (owed.cents <= 0 || aprMilli <= 0) return Money();
    aprMilli = std::min(aprMilli, 100000);  // 100%: a larger rate is not one the book can hold
    return Money(mulDivRound(owed.cents, aprMilli, 100000LL * 12));
}

CreditStatus creditStatus(const Account& a, Money rawBalance) {
    CreditStatus s;
    // The balance and the account's details come from the book, which may be crafted: everything
    // here saturates instead of overflowing (an INT64_MIN balance, a limit of 1 cent, APR 10^9).
    auto neg = [](int64_t v) { return v == INT64_MIN ? INT64_MAX : -v; };
    s.owed = Money(isDebitNormal(a.type) ? (rawBalance.cents == INT64_MIN ? -INT64_MAX : rawBalance.cents) : neg(rawBalance.cents));
    if (a.creditLimit && accountHasCreditLimit(a.type, a.kind) && !a.creditLimit->isNegative() && a.creditLimit->cents <= kMaxCreditLimitCents) {
        s.hasLimit = true;
        s.limit = *a.creditLimit;
        // limit - owed, saturating (owed may be a huge credit balance)
        s.available = s.owed.cents < s.limit.cents - INT64_MAX ? Money(INT64_MAX) : s.limit - s.owed;
        s.overLimit = s.owed > s.limit;
        if (s.owed.cents > 0) {
            if (s.limit.cents <= 0 || s.owed.cents / s.limit.cents >= 100) s.utilizationBp = 1000000;
            else s.utilizationBp = static_cast<int>(mulDivRound(s.owed.cents, 10000, s.limit.cents));
        }
        if (s.overLimit || s.utilizationBp > 9000) s.level = CreditStatus::Level::High;
        else if (s.utilizationBp > 3000) s.level = CreditStatus::Level::Warn;
    }
    if (a.aprMilli && accountHasApr(a.type, a.kind) && *a.aprMilli >= 0 && *a.aprMilli <= 100000) {
        s.hasApr = true;
        s.aprMilli = *a.aprMilli;
        s.monthlyInterest = estimatedMonthlyInterest(s.owed, s.aprMilli);
    }
    return s;
}

std::string formatUtilization(int bp) {
    char buf[32];
    int tenths = (bp + 5) / 10;
    if (tenths < 100 && tenths % 10 != 0) std::snprintf(buf, sizeof buf, "%d.%d%%", tenths / 10, tenths % 10);
    else std::snprintf(buf, sizeof buf, "%d%%", (bp + 50) / 100);
    return buf;
}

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
    if (auto why = checkAccountDetails(s.type, s.kind, s.number, s.aprMilli, s.creditLimit); !why.empty()) fail(why);

    DbTxn tx(l.db());
    Account a;
    a.parentId = parent;
    a.name = trim(s.name);
    a.type = s.type;
    a.kind = s.kind;
    a.description = s.description;
    a.onBudget = hasBalance ? s.onBudget : true;
    a.number = normalizeAccountNumber(s.number);
    if (accountHasApr(s.type, s.kind) && s.aprMilli) {
        a.aprMilli = s.aprMilli;
        a.aprDate = s.aprDate;
    }
    if (accountHasCreditLimit(s.type, s.kind)) a.creditLimit = s.creditLimit;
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
    e.number = a.number;
    e.aprMilli = a.aprMilli;
    e.aprDate = a.aprDate;
    e.creditLimit = a.creditLimit;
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
    if (auto why = checkAccountDetails(e.type, e.kind, e.number, e.aprMilli, e.creditLimit); !why.empty()) return why;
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
    a.number = normalizeAccountNumber(e.number);
    bool apr = accountHasApr(a.type, a.kind) && e.aprMilli;
    a.aprMilli = apr ? e.aprMilli : std::nullopt;
    a.aprDate = apr ? e.aprDate : Date();
    a.creditLimit = accountHasCreditLimit(a.type, a.kind) ? e.creditLimit : std::nullopt;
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
                            "DELETE FROM account_info WHERE account_id=?",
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
