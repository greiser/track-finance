#include "Spending.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <unordered_map>

namespace tf {

int monthSpan(int fromKey, int toKey) { return (toKey / 100 - fromKey / 100) * 12 + (toKey % 100) - (fromKey % 100) + 1; }

static int64_t floorDiv(int64_t a, int64_t b) {
    int64_t q = a / b, r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? q - 1 : q;
}

std::vector<Money> allocateRounded(const std::vector<Money>& values, int divisor, Money target) {
    std::vector<Money> out(values.size());
    if (values.empty()) return out;
    if (divisor <= 0) divisor = 1;
    std::vector<int64_t> rem(values.size());
    int64_t sum = 0;
    for (size_t i = 0; i < values.size(); ++i) {
        int64_t f = floorDiv(values[i].cents, divisor);
        out[i] = Money(f);
        rem[i] = values[i].cents - f * divisor;  // 0 .. divisor-1
        sum += f;
    }
    int64_t k = target.cents - sum;
    std::vector<size_t> order(values.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return rem[a] > rem[b]; });
    for (size_t j = 0; k > 0; j = (j + 1) % order.size(), --k) out[order[j]].cents += 1;
    for (size_t j = order.size(); k < 0; --k) {
        j = j == 0 ? order.size() - 1 : j - 1;
        out[order[j]].cents -= 1;
    }
    return out;
}

static Money roundDiv(Money m, int n) {
    if (n <= 1) return m;
    return Money(static_cast<int64_t>(std::llround(static_cast<double>(m.cents) / n)));
}

SpendingReportData buildSpendingReport(const Ledger& L, const SpendingQuery& q) {
    SpendingReportData d;
    d.query = q;
    if (d.query.chartFromKey == 0 || d.query.chartFromKey > q.fromKey) d.query.chartFromKey = q.fromKey;
    const int chartFrom = d.query.chartFromKey;
    d.rangeMonths = std::max(1, monthSpan(q.fromKey, q.toKey));
    d.chartMonths = std::max(1, monthSpan(chartFrom, q.toKey));
    d.fromDate = Date(q.fromKey * 100 + 1);
    Date monthEnd = Date(q.toKey * 100 + 1).lastOfMonth();
    d.toDate = q.asOf.valid() ? std::min(monthEnd, q.asOf) : monthEnd;
    const bool all = q.scope == SpendScope::AllExpenses;

    Id root = kNoId;
    if (auto e = L.findAccount("Expenses")) root = e->id;

    std::unordered_map<Id, int> lineOf;      // account id (negated for own-postings lines) -> line
    std::unordered_map<Id, std::pair<int, int>> resolved;  // posting account -> (group line, sub line)
    auto lineFor = [&](Id key, Id acct, bool own, int depth, int parent, const std::string& name) {
        auto it = lineOf.find(key);
        if (it != lineOf.end()) return it->second;
        SpendingLine ln;
        ln.accountId = acct;
        ln.ownPostings = own;
        ln.name = name;
        ln.depth = depth;
        ln.parent = parent;
        ln.months.assign(d.chartMonths, Money());
        d.lines.push_back(std::move(ln));
        int idx = static_cast<int>(d.lines.size()) - 1;
        if (parent >= 0) d.lines[parent].kids.push_back(idx);
        lineOf[key] = idx;
        return idx;
    };
    auto resolve = [&](Id id) -> std::pair<int, int> {
        auto it = resolved.find(id);
        if (it != resolved.end()) return it->second;
        std::vector<const Account*> chain;  // posting account .. group
        for (auto a = L.account(id); a; a = L.account(a->parentId)) {
            if (a->id == root) break;
            chain.push_back(a);
            if (a->parentId == root || a->parentId == kNoId) break;
        }
        std::pair<int, int> res{-1, -1};
        if (chain.empty()) {
            res.first = lineFor(id, id, false, 0, -1, "Uncategorized");
        } else {
            const Account* g = chain.back();
            res.first = lineFor(g->id, g->id, false, 0, -1, g->name);
            if (chain.size() >= 2) {
                const Account* s = chain[chain.size() - 2];  // deeper levels roll up into the subcategory
                res.second = lineFor(s->id, s->id, false, 1, res.first, s->name);
            } else if (!L.children(g->id).empty()) {
                res.second = lineFor(-g->id, g->id, true, 1, res.first, g->name + " (other)");
            }
        }
        resolved[id] = res;
        return res;
    };
    auto isExpense = [&](Id id) {
        auto a = L.account(id);
        return a && a->type == AccountType::Expense;
    };

    // Per-leaf (posting account) range spending, for budget comparison.
    std::unordered_map<Id, Money> leafSpent;
    // Payroll by posting account, for the tie-out list.
    std::map<Id, Money> payrollByAccount;
    std::unordered_map<int, Money> groupNonPayroll;  // group line -> non-payroll postings in range

    Date chartStart(chartFrom * 100 + 1);
    for (const auto& t : L.transactions(chartStart, d.toDate)) {
        bool payroll = false;
        for (const auto& s : t.splits) {
            auto a = L.account(s.accountId);
            if (a && a->type == AccountType::Income && s.amount.isNegative()) payroll = true;
        }
        int mi = monthSpan(chartFrom, t.date.monthKey()) - 1;
        if (mi < 0 || mi >= d.chartMonths) continue;
        bool inRange = d.inRange(mi);
        bool counted = false;
        for (const auto& s : t.splits) {
            if (!isExpense(s.accountId) || s.amount.isZero()) continue;
            auto [g, sub] = resolve(s.accountId);
            if (inRange) {
                d.allExpenses += s.amount;
                if (payroll) {
                    d.payroll += s.amount;
                    payrollByAccount[s.accountId] += s.amount;
                    d.lines[g].payroll += s.amount;
                    if (sub >= 0) d.lines[sub].payroll += s.amount;
                } else {
                    groupNonPayroll[g] += s.amount;
                }
            }
            if (payroll && !all) continue;
            d.lines[g].months[mi] += s.amount;
            if (sub >= 0) d.lines[sub].months[mi] += s.amount;
            if (inRange) {
                leafSpent[s.accountId] += s.amount;
                if (s.amount.isNegative()) d.refunds -= s.amount;
                counted = true;
            }
        }
        if (counted) d.transactions++;
    }

    for (auto& ln : d.lines) {
        for (int mi = d.chartMonths - d.rangeMonths; mi < d.chartMonths; ++mi) ln.total += ln.months[mi];
        ln.last = ln.months.back();
    }

    // Budget: assigned amounts in the report months, by leaf category.
    std::unordered_map<Id, Money> leafBudget;
    d.monthBudgets.assign(d.chartMonths, Money());
    for (const auto& [k, amt] : L.allBudgetAssignments(q.budgetId == kNoId ? L.activeBudget() : q.budgetId)) {
        int bmi = monthSpan(chartFrom, k.second) - 1;
        if (amt.cents > 0 && bmi >= 0 && bmi < d.chartMonths && isExpense(k.first)) d.monthBudgets[bmi] += amt;
        if (k.second < q.fromKey || k.second > q.toKey || amt.cents <= 0) continue;
        if (!isExpense(k.first)) continue;
        leafBudget[k.first] += amt;
    }
    for (const auto& [id, b] : leafBudget) {
        auto [g, sub] = resolve(id);
        Money spent = leafSpent.count(id) ? leafSpent[id] : Money();
        bool over = spent > b;
        for (int r : {g, sub}) {
            if (r < 0) continue;
            d.lines[r].budget += b;
            d.lines[r].budgetedSpent += spent;
            d.lines[r].budgetedLeaves++;
            if (over) d.lines[r].overBudgetLeaves++;
        }
        d.budget += b;
        d.budgetedSpent += spent;
        d.budgetedCategories++;
        if (over) d.overBudget++;
    }
    for (const auto& [id, spent] : leafSpent) {
        if (!spent.isZero()) d.categoriesWithSpending++;
        if (leafBudget.count(id) || spent.isZero()) continue;
        auto [g, sub] = resolve(id);
        d.lines[g].unbudgetedSpent += spent;
        if (sub >= 0) d.lines[sub].unbudgetedSpent += spent;
        d.unbudgetedSpent += spent;
    }

    // Visible groups: anything with spending or a budget, largest first.
    for (int i = 0; i < static_cast<int>(d.lines.size()); ++i) {
        const auto& ln = d.lines[i];
        if (ln.depth == 0 && (!ln.total.isZero() || ln.hasBudget())) d.groups.push_back(i);
    }
    std::stable_sort(d.groups.begin(), d.groups.end(), [&](int a, int b) {
        if (d.lines[a].total != d.lines[b].total) return d.lines[a].total > d.lines[b].total;
        return d.lines[a].name < d.lines[b].name;
    });
    d.monthTotals.assign(d.chartMonths, Money());
    for (int g : d.groups) {
        const auto& ln = d.lines[g];
        d.total += ln.total;
        d.last += ln.last;
        for (int mi = 0; mi < d.chartMonths; ++mi) d.monthTotals[mi] += ln.months[mi];
    }
    d.avg = roundDiv(d.total, d.rangeMonths);

    // Averages that add up: groups sum to the grand average, subcategories to their group's.
    {
        std::vector<Money> totals;
        for (int g : d.groups) totals.push_back(d.lines[g].total);
        auto avgs = allocateRounded(totals, d.rangeMonths, d.avg);
        for (size_t i = 0; i < d.groups.size(); ++i) {
            auto& gl = d.lines[d.groups[i]];
            gl.avg = avgs[i];
            std::vector<Money> kt;
            for (int k : gl.kids) kt.push_back(d.lines[k].total);
            auto ka = allocateRounded(kt, d.rangeMonths, gl.avg);
            for (size_t j = 0; j < gl.kids.size(); ++j) d.lines[gl.kids[j]].avg = ka[j];
        }
    }

    // Payroll tie-out items: whole group when the group has no other postings, else group: leaf.
    {
        std::map<std::string, Money> items;
        for (const auto& [id, amt] : payrollByAccount) {
            auto [g, sub] = resolve(id);
            bool wholeGroup = groupNonPayroll[g].isZero();
            std::string name = wholeGroup || sub < 0 ? d.lines[g].name : d.lines[g].name + ": " + d.lines[sub].name;
            items[name] += amt;
        }
        for (auto& [n, a] : items)
            if (!a.isZero()) d.payrollItems.push_back({n, a});
        std::stable_sort(d.payrollItems.begin(), d.payrollItems.end(), [](const PayrollItem& a, const PayrollItem& b) { return a.amount > b.amount; });
    }
    return d;
}

}  // namespace tf
