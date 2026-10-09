#include "Budget.h"

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

namespace tf {

const BudgetLine* BudgetMonth::line(Id categoryId) const {
    for (auto& g : groups)
        for (auto& l : g.lines)
            if (l.categoryId == categoryId) return &l;
    return nullptr;
}

int BudgetEngine::firstMonth() const {
    int first = 0;
    Date d = ledger_.firstTransactionDate();
    if (d.valid()) first = d.monthKey();
    for (auto& [k, v] : ledger_.allBudgetAssignments(budget_))
        if (first == 0 || k.second < first) first = k.second;
    return first;
}

namespace {

struct MonthFunds {
    Money gross, withheld, starting, offBudget;
    std::map<Id, Money> withheldBy, incomeBy;
    Money total() const { return gross - withheld + starting + offBudget; }
};

}  // namespace

BudgetMonth BudgetEngine::month(int monthKey) const {
    BudgetMonth out;
    out.monthKey = monthKey;
    auto cats = ledger_.budgetCategories(true);
    int start = firstMonth();
    if (start == 0 || start > monthKey) start = monthKey;

    // ---- classify every split of every transaction that touches budget cash
    std::map<std::pair<Id, int>, Money> act;  // envelope activity per (category, month)
    std::map<int, MonthFunds> funds;
    std::set<Id> envelopeUse;                 // categories with envelope activity at any date
    Money cash;                               // budget cash at the end of monthKey
    {
        struct S { Id acct; AccountType type; bool onBudget; Money amount; };
        auto st = const_cast<Ledger&>(ledger_).db().prepare(
            "SELECT s.txn_id, t.date/100, s.account_id, a.type, a.on_budget, s.amount FROM splits s "
            "JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id ORDER BY s.txn_id");
        std::vector<S> txn;
        Id cur = kNoId;
        int curMonth = 0;
        auto flush = [&]() {
            if (txn.empty()) return;
            bool touchesCash = false, paycheck = false;
            for (auto& s : txn) {
                bool isCash = (s.type == AccountType::Asset || s.type == AccountType::Liability) && s.onBudget;
                touchesCash |= isCash;
                paycheck |= s.type == AccountType::Income;
            }
            if (touchesCash) {
                bool inRange = curMonth <= monthKey;
                MonthFunds* f = inRange ? &funds[curMonth] : nullptr;
                for (auto& s : txn) {
                    switch (s.type) {
                        case AccountType::Asset:
                        case AccountType::Liability:
                            if (s.onBudget) { if (inRange) cash += s.amount; }
                            else if (f) f->offBudget += -s.amount;
                            break;
                        case AccountType::Income:
                            if (f) { f->gross += -s.amount; f->incomeBy[s.acct] += -s.amount; }
                            break;
                        case AccountType::Equity:
                            if (f) f->starting += -s.amount;
                            break;
                        case AccountType::Expense:
                            if (paycheck) {
                                if (f) { f->withheld += s.amount; f->withheldBy[s.acct] += s.amount; }
                            } else {
                                envelopeUse.insert(s.acct);
                                if (inRange) act[{s.acct, curMonth}] += -s.amount;
                            }
                            break;
                    }
                }
            }
            txn.clear();
        };
        while (st.step()) {
            Id id = st.i64(0);
            if (id != cur) { flush(); cur = id; curMonth = st.i32(1); }
            txn.push_back({st.i64(2), static_cast<AccountType>(st.i32(3)), st.i32(4) != 0, Money(st.i64(5))});
        }
        flush();
    }
    out.budgetCash = cash;

    auto assignedAll = ledger_.allBudgetAssignments(budget_);
    // Envelopes: categories that were ever budgeted or ever had (non-withholding) spending, plus
    // never-used categories (so a new category can be budgeted). Withholding-only ones are not.
    std::set<Id> withheldOnly;
    for (auto& [k, f] : funds)
        for (auto& [id, v] : f.withheldBy) withheldOnly.insert(id);
    for (auto& [k, v] : assignedAll) withheldOnly.erase(k.first);
    for (auto id : envelopeUse) withheldOnly.erase(id);
    // A hidden category stays an envelope while it holds history (activity or budget amounts), so
    // hiding one never makes money disappear from the budget; the view decides whether to list it.
    std::set<Id> budgeted;
    for (auto& [k, v] : assignedAll) budgeted.insert(k.first);
    std::vector<const Account*> envs;
    for (auto c : cats) {
        if (withheldOnly.count(c->id)) continue;
        if (c->hidden && !envelopeUse.count(c->id) && !budgeted.count(c->id)) continue;
        envs.push_back(c);
    }

    std::unordered_map<Id, bool> carryNeg;
    for (auto c : envs) carryNeg[c->id] = ledger_.carryNegative(c->id);

    std::unordered_map<Id, Money> avail;  // available at end of previous month
    Money cumFunds, cumAssigned, cumOverspent;
    Money overspentLast;
    for (int k = start; k <= monthKey; k = monthKeyAdd(k, 1)) {
        Money overspentThis;
        bool last = (k == monthKey);
        if (last) out.carriedIn = cumFunds - cumAssigned - cumOverspent;
        auto& f = funds[k];
        cumFunds += f.total();
        cumOverspent += overspentLast;
        if (last) {
            out.income = f.total();
            out.grossIncome = f.gross;
            out.withheld = f.withheld;
            out.startingBalances = f.starting;
            out.offBudget = f.offBudget;
            for (auto& [id, v] : f.withheldBy)
                if (!v.isZero()) out.withheldBy.push_back({id, v});
            for (auto& [id, v] : f.incomeBy)
                if (!v.isZero()) out.incomeBy.push_back({id, v});
            auto bigFirst = [](auto& a, auto& b) { return a.amount > b.amount; };
            std::stable_sort(out.withheldBy.begin(), out.withheldBy.end(), bigFirst);
            std::stable_sort(out.incomeBy.begin(), out.incomeBy.end(), bigFirst);
            out.overspentPrev = overspentLast;
        }
        std::unordered_map<Id, Money> next;
        for (auto c : envs) {
            Money prev = avail[c->id];
            Money carry = (prev.cents > 0 || carryNeg[c->id]) ? prev : Money();
            Money a;
            if (auto it = assignedAll.find({c->id, k}); it != assignedAll.end()) a = it->second;
            Money ac;
            if (auto it = act.find({c->id, k}); it != act.end()) ac = it->second;
            Money av = carry + a + ac;
            cumAssigned += a;
            if (av.cents < 0 && !carryNeg[c->id]) overspentThis += -av;
            next[c->id] = av;
            if (last) {
                BudgetLine l;
                l.categoryId = c->id;
                l.groupId = c->parentId;
                l.hidden = c->hidden;
                l.carryIn = carry;
                l.assigned = a;
                l.activity = ac;
                l.available = av;
                out.assigned += a;
                out.activity += ac;
                out.available += av;
                // group by parent
                auto git = std::find_if(out.groups.begin(), out.groups.end(), [&](auto& g) { return g.groupId == c->parentId; });
                if (git == out.groups.end()) {
                    BudgetGroup g;
                    g.groupId = c->parentId;
                    if (auto p = ledger_.account(c->parentId)) {
                        auto fn = p->fullName;
                        auto pos = fn.find(':');
                        g.name = pos == std::string::npos ? std::string("General") : fn.substr(pos + 1);
                    }
                    out.groups.push_back(std::move(g));
                    git = out.groups.end() - 1;
                }
                git->assigned += a;
                git->activity += ac;
                git->available += av;
                git->lines.push_back(l);
            }
        }
        avail = std::move(next);
        overspentLast = overspentThis;
    }
    out.toBudget = cumFunds - cumAssigned - cumOverspent;
    return out;
}

std::map<std::pair<Id, int>, Money> envelopeSpending(const Ledger& ledger, int fromKey, int toKey) {
    std::map<std::pair<Id, int>, Money> out;
    struct S { Id acct; AccountType type; bool onBudget; Money amount; };
    auto st = ledger.db().prepare(
        "SELECT s.txn_id, t.date/100, s.account_id, a.type, a.on_budget, s.amount FROM splits s "
        "JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
        "WHERE t.date >= ? AND t.date <= ? ORDER BY s.txn_id");
    st.bindAll(fromKey * 100 + 1, toKey * 100 + 31);
    std::vector<S> txn;
    Id cur = kNoId;
    int curMonth = 0;
    auto flush = [&]() {
        bool touchesCash = false, paycheck = false;
        for (auto& s : txn) {
            touchesCash |= (s.type == AccountType::Asset || s.type == AccountType::Liability) && s.onBudget;
            paycheck |= s.type == AccountType::Income;
        }
        if (touchesCash && !paycheck)
            for (auto& s : txn)
                if (s.type == AccountType::Expense) out[{s.acct, curMonth}] += s.amount;
        txn.clear();
    };
    while (st.step()) {
        Id id = st.i64(0);
        if (id != cur) { flush(); cur = id; curMonth = st.i32(1); }
        txn.push_back({st.i64(2), static_cast<AccountType>(st.i32(3)), st.i32(4) != 0, Money(st.i64(5))});
    }
    flush();
    return out;
}

}  // namespace tf
