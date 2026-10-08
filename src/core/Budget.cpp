#include "Budget.h"

#include <algorithm>
#include <map>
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
    for (auto& [k, v] : ledger_.allBudgetAssignments())
        if (first == 0 || k.second < first) first = k.second;
    return first;
}

BudgetMonth BudgetEngine::month(int monthKey) const {
    BudgetMonth out;
    out.monthKey = monthKey;
    auto cats = ledger_.budgetCategories();
    int start = firstMonth();
    if (start == 0 || start > monthKey) start = monthKey;

    // activity per (category, month) and income per month, in one query each.
    std::map<std::pair<Id, int>, Money> act;
    std::map<int, Money> income;
    {
        auto st = const_cast<Ledger&>(ledger_).db().prepare(
            "SELECT s.account_id, t.date/100 AS mk, a.type, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
            "JOIN accounts a ON a.id=s.account_id WHERE a.type IN (2,3) AND t.date/100 BETWEEN ? AND ? GROUP BY s.account_id, mk");
        st.bindAll(start, monthKey);
        while (st.step()) {
            Money v(st.i64(3));
            if (static_cast<AccountType>(st.i32(2)) == AccountType::Income) income[st.i32(1)] += -v;
            else act[{st.i64(0), st.i32(1)}] = -v;
        }
    }
    auto assignedAll = ledger_.allBudgetAssignments();
    std::unordered_map<Id, bool> carryNeg;
    for (auto c : cats) carryNeg[c->id] = ledger_.carryNegative(c->id);

    std::unordered_map<Id, Money> avail;  // available at end of previous month
    Money cumIncome, cumAssigned, cumOverspent;
    Money overspentLast;
    for (int k = start; k <= monthKey; k = monthKeyAdd(k, 1)) {
        Money overspentThis;
        bool last = (k == monthKey);
        cumIncome += income[k];
        cumOverspent += overspentLast;
        if (last) {
            out.income = income[k];
            out.overspentPrev = overspentLast;
        }
        std::unordered_map<Id, Money> next;
        for (auto c : cats) {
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
    out.toBudget = cumIncome - cumAssigned - cumOverspent;
    return out;
}

}  // namespace tf
