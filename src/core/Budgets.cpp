#include "Budgets.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

#include "Budget.h"

namespace tf {

namespace {

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

BudgetInfo readRow(Stmt& st) {
    BudgetInfo b;
    b.id = st.i64(0);
    b.name = st.str(1);
    // from the book: a month outside Jan..Dec or an absurd year / length would index month tables
    // and loop over years; a damaged row shows as a 12-month budget starting in January
    b.startMonth = st.i32(2);
    b.months = std::clamp(st.i32(3), 1, 120);
    if (b.startMonth % 100 < 1 || b.startMonth % 100 > 12 || b.startMonth / 100 < 1900 || b.startMonth / 100 > 2200) {
        b.startMonth = std::clamp(b.startMonth / 100, 1900, 2200) * 100 + 1;
        b.months = 12;
    }
    b.notes = st.str(4);
    b.created = st.i32(5);
    b.sortOrder = st.i32(6);
    return b;
}

constexpr const char* kCols = "SELECT id,name,start_month,months,notes,created,sort_order FROM budgets";

// Rounds cents / divisor to whole units (100 cents), half away from zero.
Money wholeUnits(int64_t numerator, int64_t divisor) {
    // value in cents = numerator / divisor; whole units = round(numerator / (divisor * 100))
    int64_t den = divisor * 100;
    int64_t units = numerator >= 0 ? (numerator + den / 2) / den : -((-numerator + den / 2) / den);
    return Money(units * 100);
}

}  // namespace

std::vector<BudgetInfo> listBudgets(const Ledger& l) {
    std::vector<BudgetInfo> out;
    auto st = l.db().prepare(std::string(kCols) + " ORDER BY sort_order, id");
    while (st.step()) out.push_back(readRow(st));
    return out;
}

std::optional<BudgetInfo> getBudget(const Ledger& l, Id id) {
    auto st = l.db().prepare(std::string(kCols) + " WHERE id=?");
    st.bind(1, id);
    if (st.step()) return readRow(st);
    return std::nullopt;
}

std::optional<BudgetInfo> findBudget(const Ledger& l, const std::string& name) {
    auto st = l.db().prepare(std::string(kCols) + " WHERE name=? COLLATE NOCASE");
    st.bind(1, trim(name));
    if (st.step()) return readRow(st);
    return std::nullopt;
}

Id defaultBudget(const Ledger& l) {
    Id id = std::atoll(l.meta("default_budget").c_str());
    if (getBudget(l, id)) return id;
    auto all = listBudgets(l);
    return all.empty() ? kNoId : all.front().id;
}

void setDefaultBudget(Ledger& l, Id id) {
    if (!getBudget(l, id)) fail("That budget no longer exists.");
    l.setMeta("default_budget", std::to_string(id));
    l.touch();
}

std::string budgetNameProblem(const Ledger& l, const std::string& name, Id except) {
    std::string n = trim(name);
    if (n.empty()) return "Give the budget a name.";
    if (n.size() > 80) return "Use a shorter name (80 characters at most).";
    if (auto b = findBudget(l, n); b && b->id != except) return "There is already a budget called \"" + b->name + "\".";
    return {};
}

std::string suggestBudgetName(const Ledger& l, const std::string& base) {
    std::string b = trim(base);
    if (b.empty()) b = "Budget";
    if (!findBudget(l, b)) return b;
    for (int i = 2; i < 1000; ++i) {
        std::string n = b + " " + std::to_string(i);
        if (!findBudget(l, n)) return n;
    }
    return b + " (copy)";
}

void renameBudget(Ledger& l, Id id, const std::string& name) {
    auto b = getBudget(l, id);
    if (!b) fail("That budget no longer exists.");
    if (auto why = budgetNameProblem(l, name, id); !why.empty()) fail(why);
    auto st = l.db().prepare("UPDATE budgets SET name=? WHERE id=?");
    st.bindAll(trim(name), id);
    st.run();
    l.touch();
}

void updateBudgetInfo(Ledger& l, const BudgetInfo& b) {
    if (!getBudget(l, b.id)) fail("That budget no longer exists.");
    if (auto why = budgetNameProblem(l, b.name, b.id); !why.empty()) fail(why);
    if (b.startMonth < 190001 || b.startMonth % 100 < 1 || b.startMonth % 100 > 12) fail("Choose the month the budget starts.");
    if (b.months < 1 || b.months > 120) fail("A budget covers 1 to 120 months.");
    auto st = l.db().prepare("UPDATE budgets SET name=?,start_month=?,months=?,notes=? WHERE id=?");
    st.bindAll(trim(b.name), b.startMonth, b.months, b.notes, b.id);
    st.run();
    l.touch();
}

namespace {
Id insertBudget(Ledger& l, const std::string& name, int startMonth, int months, const std::string& notes, int created) {
    int order = 1;
    {
        auto st = l.db().prepare("SELECT COALESCE(MAX(sort_order),0)+1 FROM budgets");
        if (st.step()) order = st.i32(0);
    }
    auto st = l.db().prepare("INSERT INTO budgets(name,start_month,months,notes,created,sort_order) VALUES(?,?,?,?,?,?)");
    st.bindAll(trim(name), startMonth, months, notes, created ? created : Date::today().ymd, order);
    st.run();
    return l.db().lastInsertId();
}
}  // namespace

Id duplicateBudget(Ledger& l, Id source, const std::string& name, int created) {
    auto src = getBudget(l, source);
    if (!src) fail("That budget no longer exists.");
    if (auto why = budgetNameProblem(l, name); !why.empty()) fail(why);
    DbTxn tx(l.db());
    Id id = insertBudget(l, name, src->startMonth, src->months, src->notes, created);
    auto cp = l.db().prepare("INSERT INTO budget(budget_id,account_id,month,assigned) SELECT ?,account_id,month,assigned FROM budget WHERE budget_id=?");
    cp.bindAll(id, source);
    cp.run();
    tx.commit();
    l.touch();
    return id;
}

void deleteBudget(Ledger& l, Id id) {
    if (!getBudget(l, id)) fail("That budget no longer exists.");
    auto all = listBudgets(l);
    if (all.size() <= 1) fail("This is the book's only budget. Create another one before deleting it.");
    DbTxn tx(l.db());
    for (const char* sql : {"DELETE FROM budget WHERE budget_id=?", "DELETE FROM budgets WHERE id=?"}) {
        auto st = l.db().prepare(sql);
        st.bind(1, id);
        st.run();
    }
    Id def = std::atoll(l.meta("default_budget").c_str());
    if (def == id || !getBudget(l, def)) {
        def = kNoId;
        for (auto& b : all)
            if (b.id != id) { def = b.id; break; }
        l.setMeta("default_budget", std::to_string(def));
    }
    tx.commit();
    if (l.activeBudget() == id) l.setActiveBudget(def);
    l.touch();
}

std::pair<int, int> averageWindow(const NewBudgetSpec& s) {
    int n = std::max(1, s.avgMonths);
    return {monthKeyAdd(s.asOfMonth, -n), monthKeyAdd(s.asOfMonth, -1)};
}

std::map<std::pair<Id, int>, Money> planBudget(const Ledger& l, const NewBudgetSpec& s) {
    std::map<std::pair<Id, int>, Money> out;
    const int pct = std::max(0, s.scalePercent);
    const int months = std::max(1, s.months);
    std::set<Id> visible;
    for (auto* c : l.budgetCategories(false)) visible.insert(c->id);
    switch (s.source) {
        case BudgetSource::Blank: break;
        case BudgetSource::Copy: {
            auto src = getBudget(l, s.copyFrom);
            if (!src) break;
            int shift = 0;
            {
                int a = src->startMonth, b = s.startMonth;
                shift = (b / 100 - a / 100) * 12 + (b % 100 - a % 100);
            }
            BudgetInfo dest;
            dest.startMonth = s.startMonth;
            dest.months = months;
            for (auto& [k, v] : l.allBudgetAssignments(s.copyFrom)) {
                int m = monthKeyAdd(k.second, shift);
                if (shift != 0 && !dest.covers(m)) continue;  // another period: only the source's period moves
                Money amt = pct == 100 ? v : wholeUnits(v.cents * pct, 100);
                if (!amt.isZero()) out[{k.first, m}] = amt;
            }
            break;
        }
        case BudgetSource::AverageMonths: {
            auto [from, to] = averageWindow(s);
            int n = std::max(1, s.avgMonths);
            std::map<Id, int64_t> sum;
            for (auto& [k, v] : envelopeSpending(l, from, to)) sum[k.first] += v.cents;
            for (auto& [cat, cents] : sum) {
                if (!visible.count(cat) || cents <= 0) continue;
                Money avg = wholeUnits(cents * pct, static_cast<int64_t>(n) * 100);
                if (avg.isZero()) continue;
                for (int i = 0; i < months; ++i) out[{cat, monthKeyAdd(s.startMonth, i)}] = avg;
            }
            break;
        }
        case BudgetSource::SameMonthsLastYear: {
            int from = monthKeyAdd(s.startMonth, -12), to = monthKeyAdd(s.startMonth, months - 13);
            for (auto& [k, v] : envelopeSpending(l, from, to)) {
                if (!visible.count(k.first) || v.cents <= 0) continue;
                Money amt = wholeUnits(v.cents * pct, 100);
                if (!amt.isZero()) out[{k.first, monthKeyAdd(k.second, 12)}] = amt;
            }
            break;
        }
    }
    return out;
}

std::string newBudgetProblem(const Ledger& l, const NewBudgetSpec& s) {
    if (auto why = budgetNameProblem(l, s.name); !why.empty()) return why;
    if (s.startMonth < 190001 || s.startMonth % 100 < 1 || s.startMonth % 100 > 12) return "Choose the month the budget starts.";
    if (s.months < 1 || s.months > 120) return "A budget covers 1 to 120 months.";
    if (s.scalePercent < 0 || s.scalePercent > 1000) return "Use a percentage between 0 and 1000.";
    if (s.source == BudgetSource::Copy && !getBudget(l, s.copyFrom)) return "Choose the budget to copy.";
    if (s.source == BudgetSource::AverageMonths && (s.avgMonths < 1 || s.avgMonths > 36 || s.asOfMonth < 190001))
        return "Choose how many months to average.";
    return {};
}

Id createBudget(Ledger& l, const NewBudgetSpec& s) {
    if (auto why = newBudgetProblem(l, s); !why.empty()) fail(why);
    auto plan = planBudget(l, s);
    std::set<Id> only(s.categories.begin(), s.categories.end());
    DbTxn tx(l.db());
    Id id = insertBudget(l, s.name, s.startMonth, s.months, s.notes, s.created);
    auto ins = l.db().prepare("INSERT INTO budget(budget_id,account_id,month,assigned) VALUES(?,?,?,?)");
    for (auto& [k, v] : plan) {
        if (!only.empty() && !only.count(k.first)) continue;
        if (v.isZero()) continue;
        ins.reset();
        ins.bindAll(id, k.first, k.second, v.cents);
        ins.run();
    }
    tx.commit();
    l.touch();
    return id;
}

BudgetSummary summarizeBudget(const Ledger& l, Id id) {
    BudgetSummary s;
    auto b = getBudget(l, id);
    if (!b) return s;
    std::set<Id> cats;
    for (auto& [k, v] : l.allBudgetAssignments(id)) {
        if (!b->covers(k.second) || v.isZero()) continue;
        cats.insert(k.first);
        s.total += v;
    }
    s.categories = static_cast<int>(cats.size());
    int64_t n = std::max(1, b->months);
    s.perMonth = Money(s.total.cents >= 0 ? (s.total.cents + n / 2) / n : -((-s.total.cents + n / 2) / n));
    return s;
}

std::string periodLabel(int startMonth, int months) {
    static const char* kMon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int end = monthKeyAdd(startMonth, std::max(1, months) - 1);
    const std::string dash = " \xE2\x80\x93 ";
    auto mon = [&](int k) { return std::string(k % 100 >= 1 && k % 100 <= 12 ? kMon[(k % 100) - 1] : "?"); };
    if (months == 1) return mon(startMonth) + " " + std::to_string(startMonth / 100);
    if (startMonth / 100 == end / 100) return mon(startMonth) + dash + mon(end) + " " + std::to_string(end / 100);
    return mon(startMonth) + " " + std::to_string(startMonth / 100) + dash + mon(end) + " " + std::to_string(end / 100);
}

}  // namespace tf
