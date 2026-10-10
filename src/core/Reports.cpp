#include "Reports.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "BalanceSheet.h"
#include "Budgets.h"
#include "Invest.h"

namespace tf {

// ---------------------------------------------------------------- names

namespace {
struct KindInfo {
    ReportKind kind;
    const char* key;
    const char* name;
    const char* description;
    bool asOf;
};
const KindInfo kKinds[] = {
    {ReportKind::IncomeStatement, "income_statement", "Income statement", "Income and expenses by category, with subtotals, compare and % change", false},
    {ReportKind::BalanceSheet, "balance_sheet", "Balance sheet", "What you own and owe on a date; investments at market value", true},
    {ReportKind::CashFlow, "cash_flow", "Cash flow", "Money in and out of your accounts, by category and by account", false},
    {ReportKind::Transactions, "transactions", "Transaction report", "Filter, group and subtotal any transactions; running totals and splits", false},
    {ReportKind::BudgetVsActual, "budget_vs_actual", "Budget vs actual", "Budgeted, actual, difference and % used for the month and year to date", false},
    {ReportKind::Portfolio, "portfolio", "Investment portfolio", "Shares, price, value, cost and unrealized gain per holding", true},
    {ReportKind::CapitalGains, "capital_gains", "Capital gains", "Realized gains per sale and lot, short and long term", false},
    {ReportKind::AccountSummary, "account_summary", "Account summary", "Opening, change and closing balance of every account", false},
    {ReportKind::AverageBalance, "average_balance", "Average daily balance", "Average, lowest and highest end-of-day balance per account", false},
    {ReportKind::TrialBalance, "trial_balance", "Trial balance", "Every account as a debit or credit; debits equal credits", true},
    {ReportKind::GeneralJournal, "general_journal", "General journal", "Every transaction with all of its splits as debits and credits", false},
    {ReportKind::IncomeExpenseChart, "income_expense_chart", "Income vs expense", "Income and expenses by month as bars, with net and savings rate", false},
    {ReportKind::ExpenseDonut, "expense_donut", "Expenses by category", "Where the money went, as a donut with each category's share", false},
    {ReportKind::NetWorthChart, "net_worth_chart", "Net worth over time", "Assets, liabilities and net worth at each month end", false},
};
const KindInfo& info(ReportKind k) {
    for (auto& i : kKinds)
        if (i.kind == k) return i;
    return kKinds[0];
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
const char* kMonthShort[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* kMonthLong[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
// Month names for a date, bounds-checked: dates read from a book file may not be real calendar days.
const char* monthShort(Date d) { int m = d.month(); return m >= 1 && m <= 12 ? kMonthShort[m - 1] : "???"; }
const char* monthLong(Date d) { int m = d.month(); return m >= 1 && m <= 12 ? kMonthLong[m - 1] : "???"; }
std::string mdy(Date d) { return std::string(monthShort(d)) + " " + std::to_string(d.day()) + ", " + std::to_string(d.year()); }
std::string md(Date d) { return std::string(monthShort(d)) + " " + std::to_string(d.day()); }
const std::string kDash = "\xE2\x80\x93";  // en dash
}  // namespace

const char* reportKindName(ReportKind k) { return info(k).name; }
const char* reportKindKey(ReportKind k) { return info(k).key; }
const char* reportKindDescription(ReportKind k) { return info(k).description; }
bool reportIsAsOf(ReportKind k) { return info(k).asOf; }
std::optional<ReportKind> reportKindFromKey(const std::string& key) {
    for (auto& i : kKinds)
        if (key == i.key) return i.kind;
    return std::nullopt;
}

const std::vector<ReportGroup>& reportGroups() {
    static const std::vector<ReportGroup> g = {
        {"Income & spending", {ReportKind::IncomeStatement, ReportKind::CashFlow, ReportKind::BudgetVsActual, ReportKind::Transactions}},
        {"Net worth & accounts", {ReportKind::BalanceSheet, ReportKind::AccountSummary, ReportKind::AverageBalance}},
        {"Investments", {ReportKind::Portfolio, ReportKind::CapitalGains}},
        {"Accounting", {ReportKind::TrialBalance, ReportKind::GeneralJournal}},
        {"Charts", {ReportKind::IncomeExpenseChart, ReportKind::ExpenseDonut, ReportKind::NetWorthChart}},
    };
    return g;
}

const char* periodPresetLabel(PeriodPreset p) {
    switch (p) {
        case PeriodPreset::ThisMonth: return "This month";
        case PeriodPreset::LastMonth: return "Last month";
        case PeriodPreset::ThisQuarter: return "This quarter";
        case PeriodPreset::LastQuarter: return "Last quarter";
        case PeriodPreset::YearToDate: return "Year to date";
        case PeriodPreset::ThisYear: return "This year";
        case PeriodPreset::LastYear: return "Last year";
        case PeriodPreset::Last12Months: return "Last 12 months";
        case PeriodPreset::AllDates: return "All dates";
        case PeriodPreset::Custom: return "Custom dates";
    }
    return "";
}
const char* asOfPresetLabel(PeriodPreset p) {
    switch (p) {
        case PeriodPreset::YearToDate: return "Today";
        case PeriodPreset::ThisMonth: return "End of this month";
        case PeriodPreset::LastMonth: return "End of last month";
        case PeriodPreset::LastQuarter: return "End of last quarter";
        case PeriodPreset::LastYear: return "End of last year";
        case PeriodPreset::Custom: return "Custom date";
        default: return periodPresetLabel(p);
    }
}
const std::vector<PeriodPreset>& asOfPresets() {
    static const std::vector<PeriodPreset> v = {PeriodPreset::YearToDate, PeriodPreset::LastMonth, PeriodPreset::LastQuarter,
                                                PeriodPreset::LastYear, PeriodPreset::Custom};
    return v;
}
const char* compareModeLabel(CompareMode m, bool asOf) {
    switch (m) {
        case CompareMode::None: return "No comparison";
        case CompareMode::PreviousPeriod: return asOf ? "End of the month before" : "Previous period";
        case CompareMode::PreviousYear: return asOf ? "A year earlier" : "Same period last year";
        case CompareMode::CustomDate: return "Another date";
    }
    return "";
}
const char* columnModeLabel(ColumnMode m) {
    switch (m) {
        case ColumnMode::Total: return "One total";
        case ColumnMode::Months: return "Each month";
        case ColumnMode::Quarters: return "Each quarter";
    }
    return "";
}
const char* groupByLabel(GroupBy g) {
    switch (g) {
        case GroupBy::None: return "No grouping";
        case GroupBy::Category: return "Category";
        case GroupBy::Account: return "Account";
        case GroupBy::Payee: return "Payee";
        case GroupBy::Month: return "Month";
        case GroupBy::Week: return "Week";
    }
    return "";
}
const char* sortByLabel(SortBy s) {
    switch (s) {
        case SortBy::Date: return "Date";
        case SortBy::Amount: return "Amount";
        case SortBy::Payee: return "Payee";
        case SortBy::Account: return "Account";
        case SortBy::Category: return "Category";
    }
    return "";
}

ReportSpec defaultReportSpec(ReportKind k) {
    ReportSpec s;
    s.kind = k;
    switch (k) {
        case ReportKind::BalanceSheet:
        case ReportKind::Portfolio:
        case ReportKind::TrialBalance: s.period = PeriodPreset::YearToDate; break;  // "Today"
        case ReportKind::BudgetVsActual: s.period = PeriodPreset::ThisMonth; break;
        case ReportKind::CashFlow:
        case ReportKind::GeneralJournal: s.period = PeriodPreset::ThisMonth; break;
        case ReportKind::ExpenseDonut: s.depth = 1; break;
        case ReportKind::Transactions: s.groupBy = GroupBy::None; break;
        default: break;
    }
    return s;
}

namespace {
Date quarterStart(Date d) { return Date::fromYMD(d.year(), (d.month() - 1) / 3 * 3 + 1, 1); }
}  // namespace

std::pair<Date, Date> resolvePeriod(const Ledger& l, const ReportSpec& s, Date today) {
    Date som = today.firstOfMonth();
    switch (s.period) {
        case PeriodPreset::ThisMonth: return {som, today.lastOfMonth()};
        case PeriodPreset::LastMonth: {
            Date f = som.addMonths(-1);
            return {f, f.lastOfMonth()};
        }
        case PeriodPreset::ThisQuarter: {
            Date q = quarterStart(today);
            return {q, q.addMonths(2).lastOfMonth()};
        }
        case PeriodPreset::LastQuarter: {
            Date q = quarterStart(today).addMonths(-3);
            return {q, q.addMonths(2).lastOfMonth()};
        }
        case PeriodPreset::YearToDate: return {Date::fromYMD(today.year(), 1, 1), today};
        case PeriodPreset::ThisYear: return {Date::fromYMD(today.year(), 1, 1), Date::fromYMD(today.year(), 12, 31)};
        case PeriodPreset::LastYear: return {Date::fromYMD(today.year() - 1, 1, 1), Date::fromYMD(today.year() - 1, 12, 31)};
        case PeriodPreset::Last12Months: return {som.addMonths(-11), today};
        case PeriodPreset::AllDates: {
            Date f = l.firstTransactionDate();
            Date t = std::max(today, l.lastTransactionDate());
            return {f.valid() ? f : Date::fromYMD(today.year(), 1, 1), t};
        }
        case PeriodPreset::Custom: {
            Date f = s.from.valid() ? s.from : Date::fromYMD(today.year(), 1, 1);
            Date t = s.to.valid() ? s.to : today;
            if (t < f) std::swap(f, t);
            return {f, t};
        }
    }
    return {Date::fromYMD(today.year(), 1, 1), today};
}

std::optional<std::pair<Date, Date>> comparePeriod(const ReportSpec& s, Date from, Date to) {
    bool asOf = reportIsAsOf(s.kind);
    switch (s.compare) {
        case CompareMode::None: return std::nullopt;
        case CompareMode::PreviousYear: return std::make_pair(from.addMonths(-12), to.addMonths(-12));
        case CompareMode::CustomDate: {
            Date d = s.compareDate.valid() ? s.compareDate : to.addMonths(-12);
            return std::make_pair(d, d);
        }
        case CompareMode::PreviousPeriod: {
            if (asOf) {
                Date d = to.firstOfMonth().addDays(-1);
                if (to == to.lastOfMonth()) d = to.addMonths(-1).lastOfMonth();
                return std::make_pair(d, d);
            }
            if (from.day() == 1 && to == to.lastOfMonth()) {
                int n = (to.year() - from.year()) * 12 + to.month() - from.month() + 1;
                Date f = from.addMonths(-n);
                return std::make_pair(f, from.addDays(-1));
            }
            int days = to.toDays() - from.toDays() + 1;
            return std::make_pair(from.addDays(-days), from.addDays(-1));
        }
    }
    return std::nullopt;
}

std::string periodText(Date from, Date to) {
    if (!from.valid() || !to.valid()) return "";
    bool fullMonths = from.day() == 1 && to == to.lastOfMonth();
    if (fullMonths && from.year() == to.year()) {
        if (from.month() == to.month()) return std::string(monthLong(from)) + " " + std::to_string(from.year());
        if (from.month() == 1 && to.month() == 12) return std::to_string(from.year());
        return std::string(monthShort(from)) + " " + kDash + " " + monthShort(to) + " " + std::to_string(to.year());
    }
    if (from == to) return mdy(from);
    if (from.year() == to.year()) return md(from) + " " + kDash + " " + mdy(to);
    return mdy(from) + " " + kDash + " " + mdy(to);
}
std::string asOfText(Date d) { return "As of " + mdy(d); }

// ---------------------------------------------------------------- spec text

namespace {
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') continue;
        else o += c;
    }
    return o;
}
std::string unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            o += s[i] == 'n' ? '\n' : s[i];
        } else {
            o += s[i];
        }
    }
    return o;
}
std::string ids(const std::vector<Id>& v) {
    std::string o;
    for (Id i : v) o += (o.empty() ? "" : ",") + std::to_string(i);
    return o;
}
// Saved specs come from the book file: a date that is not a real calendar day is dropped (left
// unset) so later month-name lookups can never index outside the month tables.
Date specDate(const std::string& v) {
    auto d = Date::parse(trim(v));
    return d ? *d : Date();
}
std::vector<Id> parseIds(const std::string& s) {
    std::vector<Id> out;
    std::stringstream ss(s);
    std::string part;
    while (std::getline(ss, part, ','))
        if (!trim(part).empty()) out.push_back(std::stoll(trim(part)));
    return out;
}
}  // namespace

std::string serializeReportSpec(const ReportSpec& s) {
    std::ostringstream o;
    o << "kind=" << reportKindKey(s.kind) << "\n";
    o << "period=" << static_cast<int>(s.period) << "\n";
    if (s.from.valid()) o << "from=" << s.from.ymd << "\n";
    if (s.to.valid()) o << "to=" << s.to.ymd << "\n";
    o << "compare=" << static_cast<int>(s.compare) << "\n";
    if (s.compareDate.valid()) o << "compare_date=" << s.compareDate.ymd << "\n";
    o << "columns=" << static_cast<int>(s.columns) << "\n";
    o << "depth=" << s.depth << "\n";
    o << "show_zero=" << (s.showZero ? 1 : 0) << "\n";
    if (!s.accounts.empty()) o << "accounts=" << ids(s.accounts) << "\n";
    if (!s.categories.empty()) o << "categories=" << ids(s.categories) << "\n";
    for (auto& p : s.payees) o << "payee=" << esc(p) << "\n";
    if (s.amountMin) o << "amount_min=" << s.amountMin->cents << "\n";
    if (s.amountMax) o << "amount_max=" << s.amountMax->cents << "\n";
    if (!s.text.empty()) o << "text=" << esc(s.text) << "\n";
    o << "status=" << (s.uncleared ? "n" : "") << (s.cleared ? "c" : "") << (s.reconciled ? "y" : "") << "\n";
    o << "group=" << static_cast<int>(s.groupBy) << "\n";
    o << "subtotals=" << (s.subtotals ? 1 : 0) << "\n";
    o << "sort=" << static_cast<int>(s.sortBy) << "\n";
    o << "sort_desc=" << (s.sortDesc ? 1 : 0) << "\n";
    o << "running=" << (s.runningTotal ? 1 : 0) << "\n";
    o << "splits=" << (s.showSplits ? 1 : 0) << "\n";
    if (s.budgetId != kNoId) o << "budget=" << s.budgetId << "\n";
    return o.str();
}

std::optional<ReportSpec> parseReportSpec(const std::string& text) {
    ReportSpec s;
    bool haveKind = false;
    std::stringstream ss(text);
    std::string line;
    auto clampEnum = [](int v, int lo, int hi) { return std::clamp(v, lo, hi); };
    try {
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            auto num = [&] { return std::stoll(v); };
            if (k == "kind") {
                auto kk = reportKindFromKey(v);
                if (!kk) return std::nullopt;
                s.kind = *kk;
                haveKind = true;
            } else if (k == "period") s.period = static_cast<PeriodPreset>(clampEnum(static_cast<int>(num()), 0, kPeriodPresetCount - 1));
            else if (k == "from") s.from = specDate(v);
            else if (k == "to") s.to = specDate(v);
            else if (k == "compare") s.compare = static_cast<CompareMode>(clampEnum(static_cast<int>(num()), 0, 3));
            else if (k == "compare_date") s.compareDate = specDate(v);
            else if (k == "columns") s.columns = static_cast<ColumnMode>(clampEnum(static_cast<int>(num()), 0, 2));
            else if (k == "depth") s.depth = std::clamp(static_cast<int>(std::clamp<long long>(num(), 0, 99)), 0, 99);
            else if (k == "show_zero") s.showZero = num() != 0;
            else if (k == "accounts") s.accounts = parseIds(v);
            else if (k == "categories") s.categories = parseIds(v);
            else if (k == "payee") {
                // a spec comes from a book, which may be crafted: bounded
                if (s.payees.size() < 500) s.payees.push_back(unesc(v.substr(0, 500)));
            }
            else if (k == "amount_min") s.amountMin = Money(num());
            else if (k == "amount_max") s.amountMax = Money(num());
            else if (k == "text") s.text = unesc(v.substr(0, 1000));
            else if (k == "status") {
                s.uncleared = v.find('n') != std::string::npos;
                s.cleared = v.find('c') != std::string::npos;
                s.reconciled = v.find('y') != std::string::npos;
            } else if (k == "group") s.groupBy = static_cast<GroupBy>(clampEnum(static_cast<int>(num()), 0, 5));
            else if (k == "subtotals") s.subtotals = num() != 0;
            else if (k == "sort") s.sortBy = static_cast<SortBy>(clampEnum(static_cast<int>(num()), 0, 4));
            else if (k == "sort_desc") s.sortDesc = num() != 0;
            else if (k == "running") s.runningTotal = num() != 0;
            else if (k == "splits") s.showSplits = num() != 0;
            else if (k == "budget") s.budgetId = num();
        }
    } catch (...) {
        return std::nullopt;
    }
    if (!haveKind) return std::nullopt;
    return s;
}

// ---------------------------------------------------------------- builder helpers

namespace {

ReportCell textCell(std::string s) {
    ReportCell c;
    c.kind = CellKind::Text;
    c.text = std::move(s);
    return c;
}
ReportCell moneyCell(Money m, int drill = -1) {
    ReportCell c;
    c.kind = CellKind::Money;
    c.money = m;
    c.drill = drill;
    return c;
}
ReportCell pctCell(Money part, Money whole) {
    ReportCell c;
    c.kind = CellKind::Percent;
    if (whole.isZero()) c.na = true;
    else c.pct = 100.0 * static_cast<double>(part.cents) / static_cast<double>(whole.cents);
    return c;
}
ReportCell pctValue(double v, bool na = false) {
    ReportCell c;
    c.kind = CellKind::Percent;
    c.pct = v;
    c.na = na;
    return c;
}
ReportCell dateCell(Date d) {
    ReportCell c;
    c.kind = CellKind::Date;
    c.date = d;
    return c;
}
ReportCell qtyCell(int64_t q, CellKind k = CellKind::Shares) {
    ReportCell c;
    c.kind = k;
    c.qty = q;
    return c;
}

Money sumOf(const std::unordered_map<Id, Money>& m, Id id) {
    auto it = m.find(id);
    return it == m.end() ? Money() : it->second;
}

struct Builder {
    const Ledger& l;
    const ReportSpec& s;
    Date today;
    Date from, to;
    ReportTable t;
    std::unordered_map<Id, std::vector<Id>> kids;  // display order

    Builder(const Ledger& L, const ReportSpec& S, Date td) : l(L), s(S), today(td) {
        auto p = resolvePeriod(l, s, today);
        from = p.first;
        to = p.second;
        for (auto& a : l.accounts()) kids[a.parentId].push_back(a.id);
        t.kind = s.kind;
        t.title = reportKindName(s.kind);
        t.period = reportIsAsOf(s.kind) ? asOfText(to) : periodText(from, to);
    }

    Id root(AccountType ty) const {
        for (auto& a : l.accounts())
            if (a.parentId == kNoId && a.type == ty) return a.id;
        return kNoId;
    }
    std::vector<Id> subtree(Id id) const { return l.descendants(id, true); }
    std::vector<Id> allOfType(AccountType ty) const {
        std::vector<Id> v;
        for (auto& a : l.accounts())
            if (a.type == ty) v.push_back(a.id);
        return v;
    }
    std::string name(Id id) const {
        auto* a = l.account(id);
        return a ? a->name : std::string();
    }
    std::string fullName(Id id) const {
        auto* a = l.account(id);
        if (!a) return {};
        auto p = a->fullName.find(':');
        return p == std::string::npos ? a->fullName : a->fullName.substr(p + 1);  // without the root
    }
    void col(std::string title, CellKind k, int minChars = 0, bool wide = false, std::string band = {}) {
        ReportColumn c;
        c.title = std::move(title);
        c.kind = k;
        c.minChars = minChars;
        c.wide = wide;
        c.band = std::move(band);
        t.columns.push_back(std::move(c));
    }
    ReportRow& row(RowKind k, int depth, const std::string& label, Id acct = kNoId) {
        ReportRow r;
        r.kind = k;
        r.depth = depth;
        r.accountId = acct;
        r.cells.resize(t.columns.size());
        if (!t.columns.empty()) r.cells[0] = textCell(label);
        t.rows.push_back(std::move(r));
        return t.rows.back();
    }
    int drill(Drill d) {
        t.drills.push_back(std::move(d));
        return static_cast<int>(t.drills.size()) - 1;
    }
    int drillAccounts(std::string title, std::vector<Id> accts, Date f, Date tt, bool negate, std::string note = {}) {
        Drill d;
        d.title = std::move(title);
        d.accounts = std::move(accts);
        d.from = f;
        d.to = tt;
        d.negate = negate;
        d.note = std::move(note);
        return drill(std::move(d));
    }
    int drillSplits(std::string title, std::vector<Id> splits, bool negate, std::string note = {}) {
        Drill d;
        d.title = std::move(title);
        d.splits = std::move(splits);
        d.negate = negate;
        d.note = std::move(note);
        if (d.splits.empty()) return -1;
        return drill(std::move(d));
    }
    void kpi(std::string label, Money v, std::string sub = {}, int tone = 0, int drillIdx = -1) {
        t.kpis.push_back(ReportKpi{std::move(label), v, std::move(sub), tone, drillIdx});
    }
    bool hasSecurity(Id id) const {
        for (Id d : l.descendants(id, true))
            if (auto* a = l.account(d); a && isSecurityAccount(*a)) return true;
        return false;
    }
};

// One value column of an account tree: rolled-up and own raw amounts, the date range behind it
// (for drill-down), and the table column it goes in.
struct TreeCol {
    std::unordered_map<Id, Money> own, rolled;
    Date from, to;
    int column = 1;
    std::string label;  // drill title suffix
};

// Emits the account tree under `parent` (not the parent itself) as Group / Detail rows.
// sign: +1 debit-normal display, -1 flipped. finish(row, values) fills derived columns.
void emitTree(Builder& b, Id parent, int depth, int sign, std::vector<TreeCol>& cols,
              const std::function<void(ReportRow&, const std::vector<Money>&)>& finish, int parentRow = -1) {
    auto it = b.kids.find(parent);
    if (it == b.kids.end()) return;
    int maxDepth = b.s.depth;  // levels shown below the section root (0 = all)
    for (Id id : it->second) {
        auto* a = b.l.account(id);
        if (!a) continue;
        std::vector<Money> vals;
        bool any = false;
        for (auto& c : cols) {
            Money v = sumOf(c.rolled, id);
            vals.push_back(sign > 0 ? v : -v);
            if (!v.isZero()) any = true;
        }
        if (!any && (!b.s.showZero || a->hidden)) continue;
        bool canExpand = (maxDepth == 0 || depth + 1 < maxDepth) && b.kids.count(id) && !b.kids.at(id).empty();
        // children that would show
        bool kidsShow = false;
        if (canExpand)
            for (Id k : b.kids.at(id)) {
                auto* ka = b.l.account(k);
                if (!ka) continue;
                bool kany = false;
                for (auto& c : cols)
                    if (!sumOf(c.rolled, k).isZero()) kany = true;
                if (kany || (b.s.showZero && !ka->hidden)) { kidsShow = true; break; }
            }
        auto& r = b.row(kidsShow ? RowKind::Group : RowKind::Detail, depth, a->name, id);
        r.parent = parentRow;
        r.hasChildren = kidsShow;
        int myRow = static_cast<int>(b.t.rows.size()) - 1;
        auto sub = b.subtree(id);
        std::string note = b.hasSecurity(id) ? "Holdings are valued at market; their transactions add up to the cost basis." : "";
        for (size_t c = 0; c < cols.size(); ++c) {
            int d = b.drillAccounts(a->name + ", " + cols[c].label, sub, cols[c].from, cols[c].to, sign < 0, note);
            b.t.rows[myRow].cells[cols[c].column] = moneyCell(vals[c], d);
        }
        if (finish) finish(b.t.rows[myRow], vals);
        if (kidsShow) {
            // postings made directly to a parent that has children
            std::vector<Money> ownVals;
            bool ownAny = false;
            for (auto& c : cols) {
                Money v = sumOf(c.own, id);
                ownVals.push_back(sign > 0 ? v : -v);
                if (!v.isZero()) ownAny = true;
            }
            emitTree(b, id, depth + 1, sign, cols, finish, myRow);
            if (ownAny) {
                auto& o = b.row(RowKind::Detail, depth + 1, isInvestmentAccount(*a) ? std::string("Cash") : a->name + " (other)", id);
                o.parent = myRow;
                int oRow = static_cast<int>(b.t.rows.size()) - 1;
                for (size_t c = 0; c < cols.size(); ++c) {
                    int d = b.drillAccounts(a->name + " (other), " + cols[c].label, {id}, cols[c].from, cols[c].to, sign < 0);
                    b.t.rows[oRow].cells[cols[c].column] = moneyCell(ownVals[c], d);
                }
                if (finish) finish(b.t.rows[oRow], ownVals);
            }
        }
    }
}

std::unordered_map<Id, Money> subtotalsOf(const Ledger& l, const std::unordered_map<Id, Money>& own) { return l.rollUp(own); }

ReportCell changePct(Money cur, Money prev) {
    ReportCell c;
    c.kind = CellKind::Percent;
    if (prev.isZero()) {
        c.na = true;
        if (!cur.isZero()) c.text = "new";
        return c;
    }
    c.pct = 100.0 * static_cast<double>((cur - prev).cents) / std::fabs(static_cast<double>(prev.cents));
    return c;
}

std::string shortPeriod(Date f, Date t) { return periodText(f, t); }

// ---------------------------------------------------------------- income statement

void buildIncomeStatement(Builder& b) {
    struct Span {
        Date from, to;
        std::string title;
    };
    std::vector<Span> spans;
    bool multi = b.s.columns != ColumnMode::Total;
    if (multi) {
        Date cur = b.from;
        while (cur <= b.to) {
            Date end;
            std::string title;
            if (b.s.columns == ColumnMode::Months) {
                end = std::min(cur.lastOfMonth(), b.to);
                title = std::string(monthShort(cur)) + (cur.year() != b.to.year() ? " " + std::to_string(cur.year() % 100) : "");
            } else {
                end = std::min(quarterStart(cur).addMonths(2).lastOfMonth(), b.to);
                title = "Q" + std::to_string((cur.month() - 1) / 3 + 1) + " " + std::to_string(cur.year());
            }
            spans.push_back({cur, end, title});
            cur = end.addDays(1);
            if (spans.size() > 60) break;
        }
        spans.push_back({b.from, b.to, "Total"});
    } else {
        spans.push_back({b.from, b.to, shortPeriod(b.from, b.to)});
    }
    auto cmp = multi ? std::nullopt : comparePeriod(b.s, b.from, b.to);
    if (cmp) {
        // a comparison period with no income or expense at all would only fill the columns with
        // 0.00 and "new": say so in one line instead and leave the columns out
        bool empty = true;
        for (auto& [id, m] : b.l.activity(cmp->first, cmp->second))
            if (auto* a = b.l.account(id); a && (a->type == AccountType::Income || a->type == AccountType::Expense) && !m.isZero()) empty = false;
        if (empty) {
            std::string p = shortPeriod(cmp->first, cmp->second);
            b.t.subtitle = "Nothing to compare: no income or expenses in " + p;
            b.t.notes.push_back("The comparison columns are left out: there are no income or expense transactions in " + p + ".");
            cmp.reset();
        }
    }
    b.col("Category", CellKind::Text, 24, true);
    std::vector<TreeCol> cols;
    for (auto& sp : spans) {
        b.col(sp.title, CellKind::Money, 10);
        TreeCol c;
        c.own = b.l.activity(sp.from, sp.to);
        c.rolled = b.l.rollUp(c.own);
        c.from = sp.from;
        c.to = sp.to;
        c.column = static_cast<int>(b.t.columns.size()) - 1;
        c.label = shortPeriod(sp.from, sp.to);
        cols.push_back(std::move(c));
    }
    int mainCol = cols.back().column;  // the period total
    int pctCol = -1, cmpCol = -1, chgCol = -1, chgPctCol = -1;
    if (!multi) {
        b.col("% of income", CellKind::Percent, 7);
        pctCol = static_cast<int>(b.t.columns.size()) - 1;
    }
    if (cmp) {
        b.col(shortPeriod(cmp->first, cmp->second), CellKind::Money, 10);
        TreeCol c;
        c.own = b.l.activity(cmp->first, cmp->second);
        c.rolled = b.l.rollUp(c.own);
        c.from = cmp->first;
        c.to = cmp->second;
        c.column = static_cast<int>(b.t.columns.size()) - 1;
        c.label = shortPeriod(cmp->first, cmp->second);
        cmpCol = c.column;
        cols.push_back(std::move(c));
        b.col("Change", CellKind::Money, 10);
        chgCol = static_cast<int>(b.t.columns.size()) - 1;
        b.col("% change", CellKind::Percent, 7);
        chgPctCol = static_cast<int>(b.t.columns.size()) - 1;
        b.t.subtitle = "Compared with " + shortPeriod(cmp->first, cmp->second);
    }
    size_t mainIdx = spans.size() - 1, cmpIdx = spans.size();
    Id incRoot = b.root(AccountType::Income), expRoot = b.root(AccountType::Expense);
    Money totalIncome = -sumOf(cols[mainIdx].rolled, incRoot);
    bool incomeSection = true;
    auto finish = [&](ReportRow& r, const std::vector<Money>& v) {
        if (pctCol >= 0) r.cells[pctCol] = pctCell(v[mainIdx], totalIncome);
        if (cmp) {
            Money d = v[mainIdx] - v[cmpIdx];
            r.cells[chgCol] = moneyCell(d);
            r.cells[chgCol].good = incomeSection ? d.cents > 0 : d.cents < 0;
            r.cells[chgCol].bad = incomeSection ? d.cents < 0 : d.cents > 0;
            r.cells[chgPctCol] = changePct(v[mainIdx], v[cmpIdx]);
        }
    };
    auto totalsRow = [&](RowKind k, const std::string& label, const std::vector<Id>& accts, int sign, bool section) {
        std::vector<Money> v;
        auto& r = b.row(k, 0, label);
        int idx = static_cast<int>(b.t.rows.size()) - 1;
        for (size_t c = 0; c < cols.size(); ++c) {
            Money m;
            for (Id a : accts) m += sumOf(cols[c].own, a);
            v.push_back(sign > 0 ? m : -m);
        }
        (void)r;
        for (size_t c = 0; c < cols.size(); ++c) {
            int d = b.drillAccounts(label + ", " + cols[c].label, accts, cols[c].from, cols[c].to, sign < 0);
            b.t.rows[idx].cells[cols[c].column] = moneyCell(v[c], d);
        }
        bool keep = incomeSection;
        incomeSection = section;
        finish(b.t.rows[idx], v);
        incomeSection = keep;
        return v;
    };
    auto incAccts = b.allOfType(AccountType::Income), expAccts = b.allOfType(AccountType::Expense);
    b.row(RowKind::Section, 0, "Income");
    incomeSection = true;
    emitTree(b, incRoot, 0, -1, cols, finish);
    auto inc = totalsRow(RowKind::Subtotal, "Total income", incAccts, -1, true);
    b.row(RowKind::Section, 0, "Expenses");
    incomeSection = false;
    emitTree(b, expRoot, 0, +1, cols, finish);
    auto exp = totalsRow(RowKind::Subtotal, "Total expenses", expAccts, +1, false);
    std::vector<Id> both = incAccts;
    both.insert(both.end(), expAccts.begin(), expAccts.end());
    auto net = totalsRow(RowKind::Total, "Net income", both, -1, true);
    auto& nr = b.t.rows.back();
    for (auto& c : cols) {
        nr.cells[c.column].good = nr.cells[c.column].money.cents > 0;
        nr.cells[c.column].bad = nr.cells[c.column].money.cents < 0;
    }
    if (pctCol >= 0) {
        // savings rate on the net line
        nr.cells[pctCol] = pctCell(net[mainIdx], inc[mainIdx]);
    }
    int incD = b.t.rows[b.t.rows.size() - 3].cells[mainCol].drill;
    int expD = b.t.rows[b.t.rows.size() - 2].cells[mainCol].drill;
    std::string vs;
    if (cmp) {
        auto pc = [&](Money a, Money p) -> std::string {
            if (p.isZero()) return a.isZero() ? "" : "new vs " + shortPeriod(cmp->first, cmp->second);
            double v = 100.0 * static_cast<double>((a - p).cents) / std::fabs(static_cast<double>(p.cents));
            char buf[64];
            std::snprintf(buf, sizeof buf, "%+.1f%% vs ", v);
            return buf + shortPeriod(cmp->first, cmp->second);
        };
        b.kpi("Total income", inc[mainIdx], pc(inc[mainIdx], inc[cmpIdx]), 0, incD);
        b.kpi("Total expenses", exp[mainIdx], pc(exp[mainIdx], exp[cmpIdx]), 0, expD);
    } else {
        b.kpi("Total income", inc[mainIdx], std::to_string(static_cast<int>(incAccts.size()) - 1) + " income categories", 0, incD);
        b.kpi("Total expenses", exp[mainIdx], "", 0, expD);
    }
    char rate[64] = "";
    if (!inc[mainIdx].isZero())
        std::snprintf(rate, sizeof rate, "%.1f%% of income saved", 100.0 * static_cast<double>(net[mainIdx].cents) / static_cast<double>(inc[mainIdx].cents));
    b.kpi("Net income", net[mainIdx], rate, net[mainIdx].cents >= 0 ? 1 : -1, nr.cells[mainCol].drill);
}

// ---------------------------------------------------------------- balance sheet

void buildBalanceSheet(Builder& b) {
    Date asOf = b.to;
    auto cmp = comparePeriod(b.s, b.from, b.to);
    if (cmp) {
        // nothing in the book yet on the compare date: one line instead of a column of zeros
        bool empty = true;
        for (auto& [id, m] : valuedBalances(b.l, cmp->second))
            if (!m.isZero()) empty = false;
        if (empty) {
            b.t.subtitle = "Nothing to compare: no balances on " + mdy(cmp->second);
            b.t.notes.push_back("The comparison column is left out: no account had a balance on " + mdy(cmp->second) + ".");
            cmp.reset();
        }
    }
    std::vector<Date> dates{asOf};
    if (cmp) dates.push_back(cmp->second);
    b.col("Account", CellKind::Text, 26, true);
    std::vector<TreeCol> cols;
    for (size_t i = 0; i < dates.size(); ++i) {
        b.col(md(dates[i]) + ", " + std::to_string(dates[i].year()), CellKind::Money, 11);
        TreeCol c;
        c.own = valuedBalances(b.l, dates[i]);
        c.rolled = b.l.rollUp(c.own);
        c.from = Date();
        c.to = dates[i];
        c.column = static_cast<int>(b.t.columns.size()) - 1;
        c.label = "as of " + mdy(dates[i]);
        cols.push_back(std::move(c));
    }
    int chgCol = -1;
    if (cmp) {
        b.col("Change", CellKind::Money, 10);
        chgCol = static_cast<int>(b.t.columns.size()) - 1;
        b.t.subtitle = "Compared with " + mdy(cmp->second);
    }
    bool assetSection = true;
    auto finish = [&](ReportRow& r, const std::vector<Money>& v) {
        if (chgCol >= 0) {
            Money d = v[0] - v[1];
            r.cells[chgCol] = moneyCell(d);
            r.cells[chgCol].good = assetSection ? d.cents > 0 : d.cents < 0;
            r.cells[chgCol].bad = assetSection ? d.cents < 0 : d.cents > 0;
        }
    };
    std::vector<BalanceSheetSummary> sum;
    for (Date d : dates) sum.push_back(balanceSheet(b.l, d));
    auto valueRow = [&](RowKind k, int depth, const std::string& label, std::vector<Money> v, std::vector<int> drills) -> ReportRow& {
        auto& r = b.row(k, depth, label);
        for (size_t c = 0; c < cols.size(); ++c) r.cells[cols[c].column] = moneyCell(v[c], c < drills.size() ? drills[c] : -1);
        finish(r, v);
        return r;
    };
    auto typeDrills = [&](AccountType ty, const std::string& label, bool negate) {
        std::vector<int> d;
        for (auto& c : cols)
            d.push_back(b.drillAccounts(label + ", " + c.label, b.allOfType(ty), Date(), c.to, negate,
                                        ty == AccountType::Asset ? "Holdings are valued at market; their transactions add up to the cost basis." : ""));
        return d;
    };
    // assets
    b.row(RowKind::Section, 0, "Assets");
    assetSection = true;
    emitTree(b, b.root(AccountType::Asset), 0, +1, cols, finish);
    std::vector<Money> assets, liabs, equity;
    for (auto& s : sum) assets.push_back(s.assets);
    valueRow(RowKind::Subtotal, 0, "Total assets", assets, typeDrills(AccountType::Asset, "Assets", false));
    // liabilities
    b.row(RowKind::Section, 0, "Liabilities");
    assetSection = false;
    emitTree(b, b.root(AccountType::Liability), 0, -1, cols, finish);
    for (auto& s : sum) liabs.push_back(s.liabilities);
    valueRow(RowKind::Subtotal, 0, "Total liabilities", liabs, typeDrills(AccountType::Liability, "Liabilities", true));
    // equity
    b.row(RowKind::Section, 0, "Equity");
    assetSection = true;
    emitTree(b, b.root(AccountType::Equity), 0, -1, cols, finish);
    auto ie = b.allOfType(AccountType::Income);
    for (Id e : b.allOfType(AccountType::Expense)) ie.push_back(e);
    {
        std::vector<Money> v;
        std::vector<int> d;
        for (size_t i = 0; i < sum.size(); ++i) {
            v.push_back(sum[i].retainedEarnings);
            d.push_back(b.drillAccounts("Retained earnings, before " + mdy(sum[i].fiscalYearStart), ie, Date(), sum[i].fiscalYearStart.addDays(-1), true));
        }
        bool any = false;
        for (auto& m : v) any |= !m.isZero();
        if (any || b.s.showZero) valueRow(RowKind::Detail, 0, "Retained earnings", v, d);
    }
    {
        std::vector<Money> v;
        std::vector<int> d;
        for (size_t i = 0; i < sum.size(); ++i) {
            v.push_back(sum[i].netIncomeYtd());
            d.push_back(b.drillAccounts("Net income, " + periodText(sum[i].fiscalYearStart, sum[i].asOf), ie, sum[i].fiscalYearStart, sum[i].asOf, true));
        }
        valueRow(RowKind::Detail, 0, "Net income this year", v, d);
    }
    {
        std::vector<Money> v;
        for (auto& s : sum) v.push_back(s.unrealizedGains);
        bool any = false;
        for (auto& m : v) any |= !m.isZero();
        if (any || b.s.showZero) valueRow(RowKind::Detail, 0, "Unrealized gains (market value - cost)", v, {});
    }
    for (auto& s : sum) equity.push_back(s.totalEquity());
    valueRow(RowKind::Subtotal, 0, "Total equity", equity, {});
    std::vector<Money> le;
    for (size_t i = 0; i < sum.size(); ++i) le.push_back(liabs[i] + equity[i]);
    valueRow(RowKind::Total, 0, "Total liabilities & equity", le, {});
    bool ok = true;
    for (auto& s : sum) ok &= s.imbalance().isZero();
    b.t.balanced = ok;
    {
        auto& r = b.row(RowKind::Check, 0, ok ? "Assets = Liabilities + Equity" : "Out of balance: Assets - (Liabilities + Equity)");
        for (size_t c = 0; c < cols.size(); ++c) {
            r.cells[cols[c].column] = moneyCell(sum[c].imbalance());
            r.cells[cols[c].column].good = ok;
            r.cells[cols[c].column].bad = !ok;
        }
    }
    auto& s0 = sum[0];
    int ad = b.drillAccounts("Assets, as of " + mdy(asOf), b.allOfType(AccountType::Asset), Date(), asOf, false,
                             "Holdings are valued at market; their transactions add up to the cost basis.");
    int ld = b.drillAccounts("Liabilities, as of " + mdy(asOf), b.allOfType(AccountType::Liability), Date(), asOf, true);
    b.kpi("Total assets", s0.assets, "investments at market value", 0, ad);
    b.kpi("Total liabilities", s0.liabilities, "", 0, ld);
    b.kpi("Net worth", s0.netWorth(), ok ? "balanced: assets = liabilities + equity" : "out of balance", s0.netWorth().cents >= 0 ? 1 : -1);
    if (cmp) b.kpi("Change", s0.netWorth() - sum[1].netWorth(), "since " + mdy(cmp->second), (s0.netWorth() - sum[1].netWorth()).cents >= 0 ? 1 : -1);
}

// ---------------------------------------------------------------- cash flow

std::vector<Id> defaultCashAccounts(const Ledger& l) {
    std::vector<Id> v;
    for (auto& a : l.accounts())
        if (!a.hidden && (a.kind == AccountKind::Bank || a.kind == AccountKind::Cash || a.kind == AccountKind::CreditCard)) v.push_back(a.id);
    if (v.empty())
        for (auto& a : l.accounts())
            if ((a.type == AccountType::Asset || a.type == AccountType::Liability) && a.parentId != kNoId && !isSecurityAccount(a) && !isInvestmentAccount(a))
                v.push_back(a.id);
    return v;
}

std::vector<Id> expandAccounts(const Ledger& l, const std::vector<Id>& sel) {
    std::vector<Id> out;
    std::unordered_set<Id> seen;
    for (Id id : sel)
        for (Id d : l.descendants(id, true))
            if (seen.insert(d).second && l.account(d)) out.push_back(d);
    return out;
}

void buildCashFlow(Builder& b) {
    auto selected = b.s.accounts.empty() ? defaultCashAccounts(b.l) : b.s.accounts;
    auto S = expandAccounts(b.l, selected);
    std::unordered_set<Id> inS(S.begin(), S.end());
    b.col("Category or account", CellKind::Text, 26, true);
    b.col("Money in", CellKind::Money, 11);
    b.col("Money out", CellKind::Money, 11);
    b.col("Net", CellKind::Money, 11);
    struct Flow {
        Money in, out;
        std::vector<Id> inSplits, outSplits;
    };
    std::map<Id, Flow> byCounter;   // counter account -> flow
    std::map<Id, Flow> byAccount;   // selected account -> flow (its own splits)
    Money totIn, totOut;
    std::vector<Id> totInSplits, totOutSplits;
    int txns = 0;
    for (auto& t : b.l.transactions(b.from, b.to)) {
        Money sAmt;
        for (auto& sp : t.splits)
            if (inS.count(sp.accountId)) sAmt += sp.amount;
        // per selected account (transfers between them included)
        std::map<Id, Money> per;
        for (auto& sp : t.splits)
            if (inS.count(sp.accountId)) per[sp.accountId] += sp.amount;
        for (auto& [acct, m] : per) {
            auto& f = byAccount[acct];
            for (auto& sp : t.splits)
                if (sp.accountId == acct) (m.cents > 0 ? f.inSplits : f.outSplits).push_back(sp.id);
            if (m.cents > 0) f.in += m;
            else f.out -= m;
        }
        if (sAmt.isZero()) continue;
        ++txns;
        bool in = sAmt.cents > 0;
        if (in) totIn += sAmt;
        else totOut -= sAmt;
        for (auto& sp : t.splits) {
            if (inS.count(sp.accountId)) {
                (in ? totInSplits : totOutSplits).push_back(sp.id);
                continue;
            }
            auto& f = byCounter[sp.accountId];
            if (in) {
                f.in -= sp.amount;
                f.inSplits.push_back(sp.id);
            } else {
                f.out += sp.amount;
                f.outSplits.push_back(sp.id);
            }
        }
    }
    auto flowRow = [&](RowKind k, int depth, const std::string& label, const Flow& f, Id acct, bool counter) {
        auto& r = b.row(k, depth, label, acct);
        int idx = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        int di = -1, dout = -1, dnet = -1;
        if (counter) {
            di = b.drillSplits(label + ", money in, " + b.t.period, f.inSplits, true);
            dout = b.drillSplits(label + ", money out, " + b.t.period, f.outSplits, false);
            std::vector<Id> all = f.inSplits;
            all.insert(all.end(), f.outSplits.begin(), f.outSplits.end());
            dnet = b.drillSplits(label + ", net, " + b.t.period, all, true);
        } else {
            di = b.drillSplits(label + ", money in, " + b.t.period, f.inSplits, false);
            dout = b.drillSplits(label + ", money out, " + b.t.period, f.outSplits, true);
            std::vector<Id> all = f.inSplits;
            all.insert(all.end(), f.outSplits.begin(), f.outSplits.end());
            dnet = b.drillSplits(label + ", net, " + b.t.period, all, false);
        }
        auto& rr = b.t.rows[idx];
        rr.cells[1] = moneyCell(f.in, di);
        rr.cells[2] = moneyCell(f.out, dout);
        rr.cells[3] = moneyCell(f.in - f.out, dnet);
        rr.cells[3].good = (f.in - f.out).cents > 0;
        rr.cells[3].bad = (f.in - f.out).cents < 0;
    };
    auto section = [&](const std::string& title, bool categories) {
        std::vector<std::pair<Id, Flow*>> v;
        for (auto& [id, f] : byCounter) {
            auto* a = b.l.account(id);
            if (!a) continue;
            bool cat = a->type == AccountType::Income || a->type == AccountType::Expense;
            if (cat == categories) v.push_back({id, &f});
        }
        if (v.empty()) return;
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) {
            Money nx = x.second->in - x.second->out, ny = y.second->in - y.second->out;
            return nx > ny;
        });
        b.row(RowKind::Section, 0, title);
        Flow tot;
        for (auto& [id, f] : v) {
            flowRow(RowKind::Detail, 0, b.fullName(id), *f, id, true);
            tot.in += f->in;
            tot.out += f->out;
            tot.inSplits.insert(tot.inSplits.end(), f->inSplits.begin(), f->inSplits.end());
            tot.outSplits.insert(tot.outSplits.end(), f->outSplits.begin(), f->outSplits.end());
        }
        flowRow(RowKind::Subtotal, 0, "Total " + lower(title), tot, kNoId, true);
    };
    section("Income & expense categories", true);
    section("Transfers and other accounts", false);
    Flow total;
    total.in = totIn;
    total.out = totOut;
    total.inSplits = totInSplits;
    total.outSplits = totOutSplits;
    flowRow(RowKind::Total, 0, "Net cash flow", total, kNoId, false);
    // per account
    b.row(RowKind::Section, 0, selected.size() == 1 ? "Account" : "By account");
    Money opening, closing;
    auto before = b.l.allBalances(b.from.addDays(-1));
    auto after = b.l.allBalances(b.to);
    for (Id id : S) {
        auto* a = b.l.account(id);
        if (!a) continue;
        Money o = sumOf(before, id), c = sumOf(after, id);
        opening += o;
        closing += c;
        auto it = byAccount.find(id);
        if (it == byAccount.end() && o.isZero() && c.isZero()) continue;
        Flow f = it == byAccount.end() ? Flow{} : it->second;
        flowRow(RowKind::Detail, 0, b.fullName(id), f, id, false);
    }
    {
        auto& r = b.row(RowKind::Detail, 0, "Balance on " + mdy(b.from.addDays(-1)));
        r.cells[3] = moneyCell(opening, b.drillAccounts("Balance on " + mdy(b.from.addDays(-1)), S, Date(), b.from.addDays(-1), false));
    }
    {
        auto& r = b.row(RowKind::Detail, 0, "Balance on " + mdy(b.to));
        r.cells[3] = moneyCell(closing, b.drillAccounts("Balance on " + mdy(b.to), S, Date(), b.to, false));
    }
    {
        Money diff = (closing - opening) - (totIn - totOut);
        auto& r = b.row(RowKind::Check, 0, diff.isZero() ? "Net cash flow = change in balance" : "Difference from the change in balance");
        r.cells[3] = moneyCell(closing - opening);
        r.cells[3].good = diff.isZero();
        r.cells[3].bad = !diff.isZero();
        b.t.balanced = diff.isZero();
    }
    std::string names;
    for (size_t i = 0; i < selected.size() && i < 4; ++i) names += (i ? ", " : "") + b.name(selected[i]);
    if (selected.size() > 4) names += " +" + std::to_string(selected.size() - 4);
    b.t.subtitle = names;
    b.kpi("Money in", totIn, std::to_string(txns) + " transactions", 1, b.drillSplits("Money in, " + b.t.period, totInSplits, false));
    b.kpi("Money out", totOut, names, 0, b.drillSplits("Money out, " + b.t.period, totOutSplits, true));
    std::vector<Id> all = totInSplits;
    all.insert(all.end(), totOutSplits.begin(), totOutSplits.end());
    b.kpi("Net cash flow", totIn - totOut, "balance " + Money(opening).format() + " to " + closing.format(), (totIn - totOut).cents >= 0 ? 1 : -1,
          b.drillSplits("Net cash flow, " + b.t.period, all, false));
}

// ---------------------------------------------------------------- transaction report

struct TxLine {
    Id txnId = kNoId, splitId = kNoId;
    Date date;
    std::string num, payee, memo;
    Id account = kNoId;   // the account side (asset / liability), or kNoId when several
    Id category = kNoId;  // the other side, or kNoId when several
    std::string accountName, categoryName;
    Money amount;
    ClearState state = ClearState::Uncleared;
    const Transaction* txn = nullptr;
    Id rowAccount = kNoId;
};

void buildTransactions(Builder& b) {
    auto& s = b.s;
    std::unordered_set<Id> cats, accts;
    for (Id id : expandAccounts(b.l, s.categories)) cats.insert(id);
    for (Id id : expandAccounts(b.l, s.accounts)) accts.insert(id);
    bool catScope = !cats.empty();
    std::vector<std::string> payees;
    for (auto& p : s.payees)
        if (!trim(p).empty()) payees.push_back(lower(trim(p)));
    std::string text = lower(trim(s.text));
    bool anyStatus = !(s.uncleared || s.cleared || s.reconciled);
    auto isReg = [&](Id id) {
        auto* a = b.l.account(id);
        return a && (a->type == AccountType::Asset || a->type == AccountType::Liability);
    };
    auto txns = b.l.transactions(b.from, b.to);
    std::vector<TxLine> lines;
    for (auto& t : txns) {
        bool touchesAcct = accts.empty();
        if (!accts.empty())
            for (auto& sp : t.splits)
                if (accts.count(sp.accountId)) touchesAcct = true;
        if (!touchesAcct) continue;
        if (!payees.empty() && std::find(payees.begin(), payees.end(), lower(t.payee)) == payees.end()) continue;
        for (auto& sp : t.splits) {
            bool inScope = catScope ? cats.count(sp.accountId) > 0 : (!accts.empty() ? accts.count(sp.accountId) > 0 : isReg(sp.accountId));
            if (!inScope) continue;
            if (!anyStatus) {
                bool ok = (sp.state == ClearState::Uncleared && s.uncleared) || (sp.state == ClearState::Cleared && s.cleared) ||
                          (sp.state == ClearState::Reconciled && s.reconciled);
                if (!ok) continue;
            }
            Money a = sp.amount.abs();
            if (s.amountMin && a < *s.amountMin) continue;
            if (s.amountMax && a > *s.amountMax) continue;
            if (!text.empty()) {
                std::string hay = lower(t.payee + "\n" + t.memo + "\n" + t.num);
                for (auto& o : t.splits) hay += "\n" + lower(o.memo);
                if (hay.find(text) == std::string::npos) continue;
            }
            TxLine ln;
            ln.txnId = t.id;
            ln.splitId = sp.id;
            ln.date = t.date;
            ln.num = t.num;
            ln.payee = t.payee;
            ln.memo = !sp.memo.empty() ? sp.memo : t.memo;
            ln.amount = sp.amount;
            ln.state = sp.state;
            ln.txn = &t;
            ln.rowAccount = sp.accountId;
            // the two sides of the row
            std::vector<Id> others;
            for (auto& o : t.splits)
                if (o.id != sp.id && o.accountId != sp.accountId) others.push_back(o.accountId);
            std::sort(others.begin(), others.end());
            others.erase(std::unique(others.begin(), others.end()), others.end());
            if (isReg(sp.accountId)) {
                ln.account = sp.accountId;
                if (others.size() == 1) ln.category = others[0];
            } else {
                ln.category = sp.accountId;
                std::vector<Id> regs;
                for (Id o : others)
                    if (isReg(o)) regs.push_back(o);
                if (regs.size() == 1) ln.account = regs[0];
                else if (regs.empty() && others.size() == 1) ln.account = others[0];
            }
            ln.accountName = ln.account != kNoId ? b.fullName(ln.account) : "Split";
            ln.categoryName = ln.category != kNoId ? b.fullName(ln.category) : (others.empty() ? "" : "Split");
            if (isReg(sp.accountId) && ln.category != kNoId && isReg(ln.category)) ln.categoryName = "Transfer: " + b.fullName(ln.category);
            lines.push_back(std::move(ln));
        }
    }
    // sort
    auto key = [&](const TxLine& x, const TxLine& y) {
        int c = 0;
        switch (s.sortBy) {
            case SortBy::Date: c = x.date < y.date ? -1 : x.date > y.date ? 1 : 0; break;
            case SortBy::Amount: c = x.amount < y.amount ? -1 : x.amount > y.amount ? 1 : 0; break;
            case SortBy::Payee: c = lower(x.payee).compare(lower(y.payee)); break;
            case SortBy::Account: c = lower(x.accountName).compare(lower(y.accountName)); break;
            case SortBy::Category: c = lower(x.categoryName).compare(lower(y.categoryName)); break;
        }
        if (c == 0) c = x.date < y.date ? -1 : x.date > y.date ? 1 : (x.txnId < y.txnId ? -1 : x.txnId > y.txnId ? 1 : (x.splitId < y.splitId ? -1 : 1));
        else if (s.sortDesc) c = -c;
        return c < 0;
    };
    std::stable_sort(lines.begin(), lines.end(), key);
    // group
    auto groupKey = [&](const TxLine& x) -> std::pair<std::string, std::string> {  // (sort key, label)
        switch (s.groupBy) {
            case GroupBy::None: return {"", ""};
            case GroupBy::Category: return {lower(x.categoryName), x.categoryName.empty() ? "(none)" : x.categoryName};
            case GroupBy::Account: return {lower(x.accountName), x.accountName};
            case GroupBy::Payee: return {lower(x.payee), x.payee.empty() ? "(no payee)" : x.payee};
            case GroupBy::Month: {
                char k[16];
                std::snprintf(k, sizeof k, "%06d", x.date.monthKey());
                return {k, std::string(monthLong(x.date)) + " " + std::to_string(x.date.year())};
            }
            case GroupBy::Week: {
                Date mon = x.date.addDays(-((x.date.weekday() + 6) % 7));
                char k[16];
                std::snprintf(k, sizeof k, "%08d", mon.ymd);
                return {k, "Week of " + mdy(mon)};
            }
        }
        return {"", ""};
    };
    std::map<std::string, std::pair<std::string, std::vector<size_t>>> groups;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto [k, label] = groupKey(lines[i]);
        auto& g = groups[k];
        g.first = label;
        g.second.push_back(i);
    }
    bool descGroups = s.sortBy == SortBy::Date && s.sortDesc && (s.groupBy == GroupBy::Month || s.groupBy == GroupBy::Week);
    // columns
    b.col("Date", CellKind::Date, 10);
    b.col("Num", CellKind::Text, 5);
    b.col("Payee", CellKind::Text, 18, true);
    b.col(catScope ? "Paid from" : "Account", CellKind::Text, 14);
    b.col(catScope ? "Category" : "Category / transfer", CellKind::Text, 18);
    b.col("Memo", CellKind::Text, 14, true);
    b.col("Amount", CellKind::Money, 11);
    int runCol = -1;
    if (s.runningTotal) {
        b.col("Running total", CellKind::Money, 11);
        runCol = static_cast<int>(b.t.columns.size()) - 1;
    }
    const int amtCol = 6;
    Money grand;
    std::vector<Id> grandSplits;
    std::vector<std::pair<std::string, Money>> groupTotals;
    auto emitLines = [&](const std::vector<size_t>& idx, int depth, int parentRow, Money& total, std::vector<Id>& splits) {
        Money run;
        for (size_t i : idx) {
            auto& ln = lines[i];
            auto& r = b.row(RowKind::Detail, depth, "");
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            auto& rr = b.t.rows[ri];
            rr.txnId = ln.txnId;
            rr.accountId = ln.rowAccount;
            rr.parent = parentRow;
            rr.cells[0] = dateCell(ln.date);
            rr.cells[1] = textCell(ln.num);
            rr.cells[2] = textCell(ln.payee);
            rr.cells[3] = textCell(ln.accountName);
            rr.cells[4] = textCell(ln.categoryName);
            rr.cells[5] = textCell(ln.memo);
            int d = b.drillSplits(ln.payee.empty() ? mdy(ln.date) : ln.payee + ", " + mdy(ln.date), {ln.splitId}, false);
            rr.cells[amtCol] = moneyCell(ln.amount, d);
            run += ln.amount;
            if (runCol >= 0) b.t.rows[ri].cells[runCol] = moneyCell(run);
            total += ln.amount;
            splits.push_back(ln.splitId);
            ++b.t.detailRows;
            if (s.showSplits && ln.txn) {
                for (auto& o : ln.txn->splits) {
                    if (o.id == ln.splitId) continue;
                    auto& sr = b.row(RowKind::Split, depth + 1, "");
                    int si = static_cast<int>(b.t.rows.size()) - 1;
                    (void)sr;
                    b.t.rows[si].parent = parentRow;
                    b.t.rows[si].txnId = ln.txnId;
                    b.t.rows[si].cells[4] = textCell(b.fullName(o.accountId));
                    b.t.rows[si].cells[5] = textCell(o.memo);
                    b.t.rows[si].cells[amtCol] = moneyCell(o.amount, b.drillSplits(b.fullName(o.accountId), {o.id}, false));
                }
            }
        }
    };
    if (s.groupBy == GroupBy::None) {
        std::vector<size_t> all(lines.size());
        for (size_t i = 0; i < lines.size(); ++i) all[i] = i;
        emitLines(all, 0, -1, grand, grandSplits);
    } else {
        std::vector<std::pair<std::string, std::pair<std::string, std::vector<size_t>>>> ordered(groups.begin(), groups.end());
        if (descGroups) std::reverse(ordered.begin(), ordered.end());
        for (auto& [k, g] : ordered) {
            auto& h = b.row(RowKind::Section, 0, "");
            int hi = static_cast<int>(b.t.rows.size()) - 1;
            (void)h;
            b.t.rows[hi].cells[0] = textCell(g.first);
            b.t.rows[hi].hasChildren = true;
            Money tot;
            std::vector<Id> splits;
            emitLines(g.second, 1, hi, tot, splits);
            if (s.subtotals) {
                auto& st = b.row(RowKind::Subtotal, 0, "");
                int sti = static_cast<int>(b.t.rows.size()) - 1;
                (void)st;
                b.t.rows[sti].parent = hi;
                b.t.rows[sti].cells[0] = textCell("Total for " + g.first);
                b.t.rows[sti].cells[2] = textCell(std::to_string(g.second.size()) + (g.second.size() == 1 ? " transaction" : " transactions"));
                b.t.rows[sti].cells[amtCol] = moneyCell(tot, b.drillSplits(g.first + ", " + b.t.period, splits, false));
            }
            // the group heading carries its total too (visible when collapsed)
            b.t.rows[hi].cells[amtCol] = moneyCell(tot, b.drillSplits(g.first + ", " + b.t.period, splits, false));
            grand += tot;
            grandSplits.insert(grandSplits.end(), splits.begin(), splits.end());
            groupTotals.push_back({g.first, tot});
        }
    }
    {
        auto& tr = b.row(RowKind::Total, 0, "");
        int ti = static_cast<int>(b.t.rows.size()) - 1;
        (void)tr;
        b.t.rows[ti].cells[0] = textCell("Total");
        b.t.rows[ti].cells[2] = textCell(std::to_string(lines.size()) + (lines.size() == 1 ? " transaction" : " transactions"));
        b.t.rows[ti].cells[amtCol] = moneyCell(grand, b.drillSplits("Total, " + b.t.period, grandSplits, false));
    }
    // describe the filter
    std::vector<std::string> parts;
    if (!s.categories.empty()) {
        std::string c;
        for (size_t i = 0; i < s.categories.size(); ++i) c += (i ? " + " : "") + b.name(s.categories[i]);
        parts.push_back(c);
    }
    if (!s.accounts.empty()) {
        std::string c;
        for (size_t i = 0; i < s.accounts.size(); ++i) c += (i ? " + " : "") + b.name(s.accounts[i]);
        parts.push_back((catScope ? "paid from " : "") + c);
    }
    if (!payees.empty()) parts.push_back(std::to_string(payees.size()) + (payees.size() == 1 ? " payee" : " payees"));
    if (!text.empty()) parts.push_back("\"" + trim(s.text) + "\"");
    if (s.groupBy != GroupBy::None) parts.push_back("by " + lower(groupByLabel(s.groupBy)));
    std::string sub;
    for (size_t i = 0; i < parts.size(); ++i) sub += (i ? " \xC2\xB7 " : "") + parts[i];
    b.t.subtitle = sub.empty() ? (accts.empty() ? "All accounts" : "") : sub;
    // KPIs
    b.kpi("Total", grand, std::to_string(lines.size()) + " transactions", 0, b.drillSplits("Total, " + b.t.period, grandSplits, false));
    if (!groupTotals.empty() && s.groupBy != GroupBy::None) {
        Money avg = Money(grand.cents / static_cast<int64_t>(groupTotals.size()));
        b.kpi(std::string("Average per ") + (s.groupBy == GroupBy::Month ? "month" : s.groupBy == GroupBy::Week ? "week" : "group"), avg,
              std::to_string(groupTotals.size()) + " " + lower(groupByLabel(s.groupBy)) + (groupTotals.size() == 1 ? "" : "s"));
        auto mx = std::max_element(groupTotals.begin(), groupTotals.end(), [](auto& x, auto& y) { return x.second.abs() < y.second.abs(); });
        b.kpi("Largest", mx->second, mx->first);
    } else if (!lines.empty()) {
        Money avg = Money(grand.cents / static_cast<int64_t>(lines.size()));
        b.kpi("Average", avg, "per transaction");
    }
    // a chart of the groups (months / weeks read as bars)
    if (s.groupBy == GroupBy::Month || s.groupBy == GroupBy::Week) {
        b.t.chart.kind = ReportChart::Bars;
        b.t.chart.series = {"Total"};
        b.t.chart.values.resize(1);
        auto gt = groupTotals;
        if (descGroups) std::reverse(gt.begin(), gt.end());
        for (auto& [label, m] : gt) {
            b.t.chart.labels.push_back(label);
            b.t.chart.values[0].push_back(m);
        }
    }
}

// ---------------------------------------------------------------- budget vs actual

void buildBudgetVsActual(Builder& b) {
    Id budget = b.s.budgetId;
    auto info = budget != kNoId ? getBudget(b.l, budget) : std::nullopt;
    if (!info) {
        budget = defaultBudget(b.l);
        info = getBudget(b.l, budget);
    }
    if (!info) {
        auto all = listBudgets(b.l);
        if (!all.empty()) {
            info = all.front();
            budget = info->id;
        }
    }
    int month = b.to.monthKey();
    Date mFrom = Date(month * 100 + 1), mTo = mFrom.lastOfMonth();
    Date yFrom = Date::fromYMD(mFrom.year(), 1, 1);
    std::string mLabel = std::string(monthLong(mFrom)) + " " + std::to_string(mFrom.year());
    std::string yLabel = "Year to date (" + periodText(yFrom, mTo) + ")";
    b.t.period = mLabel;
    b.t.subtitle = info ? info->name : "No budget";
    b.col("Category", CellKind::Text, 22, true);
    b.col("Budgeted", CellKind::Money, 10, false, mLabel);
    b.col("Actual", CellKind::Money, 10, false, mLabel);
    b.col("Difference", CellKind::Money, 10, false, mLabel);
    b.col("% used", CellKind::Percent, 7, false, mLabel);
    b.col("Budgeted", CellKind::Money, 10, false, yLabel);
    b.col("Actual", CellKind::Money, 10, false, yLabel);
    b.col("Difference", CellKind::Money, 10, false, yLabel);
    b.col("% used", CellKind::Percent, 7, false, yLabel);
    std::map<std::pair<Id, int>, Money> assign;
    if (info) assign = b.l.allBudgetAssignments(budget);
    std::unordered_map<Id, Money> bm, by;
    for (auto& [k, v] : assign) {
        if (k.second == month) bm[k.first] += v;
        if (k.second >= yFrom.monthKey() && k.second <= month) by[k.first] += v;
    }
    auto am = b.l.activity(mFrom, mTo), ay = b.l.activity(yFrom, mTo);
    struct Fig {
        Money bm, am, by, ay;
    };
    auto fill = [&](ReportRow& r, const Fig& f, int dm, int dy, bool budgeted) {
        r.cells[1] = budgeted ? moneyCell(f.bm) : ReportCell{};
        r.cells[2] = moneyCell(f.am, dm);
        if (budgeted) {
            r.cells[3] = moneyCell(f.bm - f.am);
            r.cells[3].good = (f.bm - f.am).cents >= 0 && !f.bm.isZero();
            r.cells[3].bad = (f.bm - f.am).cents < 0;
            r.cells[4] = pctCell(f.am, f.bm);
            r.cells[4].bad = !f.bm.isZero() && f.am > f.bm;
        }
        r.cells[5] = budgeted ? moneyCell(f.by) : ReportCell{};
        r.cells[6] = moneyCell(f.ay, dy);
        if (budgeted) {
            r.cells[7] = moneyCell(f.by - f.ay);
            r.cells[7].good = (f.by - f.ay).cents >= 0 && !f.by.isZero();
            r.cells[7].bad = (f.by - f.ay).cents < 0;
            r.cells[8] = pctCell(f.ay, f.by);
            r.cells[8].bad = !f.by.isZero() && f.ay > f.by;
        }
    };
    // budgeted leaves: those with an amount this year; the rest with spending are "not budgeted"
    Id expRoot = b.root(AccountType::Expense);
    std::unordered_set<Id> budgeted;
    for (auto& [id, v] : by)
        if (!v.isZero()) budgeted.insert(id);
    for (auto& [id, v] : bm)
        if (!v.isZero()) budgeted.insert(id);
    std::function<Fig(Id)> figOf = [&](Id id) {
        Fig f;
        for (Id d : b.l.descendants(id, true)) {
            if (!budgeted.count(d)) continue;
            f.bm += sumOf(bm, d);
            f.by += sumOf(by, d);
            f.am += sumOf(am, d);
            f.ay += sumOf(ay, d);
        }
        return f;
    };
    std::function<bool(Id)> hasBudgeted = [&](Id id) {
        for (Id d : b.l.descendants(id, true))
            if (budgeted.count(d)) return true;
        return false;
    };
    std::vector<Id> budgetedIds(budgeted.begin(), budgeted.end());
    std::function<void(Id, int, int)> walk = [&](Id parent, int depth, int parentRow) {
        auto it = b.kids.find(parent);
        if (it == b.kids.end()) return;
        for (Id id : it->second) {
            if (!hasBudgeted(id)) continue;
            auto* a = b.l.account(id);
            bool group = false;
            for (Id k : b.kids.count(id) ? b.kids.at(id) : std::vector<Id>{})
                if (hasBudgeted(k)) group = true;
            if (b.s.depth > 0 && depth + 1 >= b.s.depth) group = false;
            auto& r = b.row(group ? RowKind::Group : RowKind::Detail, depth, a->name, id);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            b.t.rows[ri].parent = parentRow;
            b.t.rows[ri].hasChildren = group;
            std::vector<Id> sub;
            for (Id d : b.l.descendants(id, true))
                if (budgeted.count(d)) sub.push_back(d);
            Fig f = figOf(id);
            int dm = b.drillAccounts(a->name + ", " + mLabel, sub, mFrom, mTo, false);
            int dy = b.drillAccounts(a->name + ", " + periodText(yFrom, mTo), sub, yFrom, mTo, false);
            fill(b.t.rows[ri], f, dm, dy, true);
            if (group) walk(id, depth + 1, ri);
        }
    };
    b.row(RowKind::Section, 0, "Budgeted categories");
    walk(expRoot, 0, -1);
    Fig tot;
    for (Id id : budgetedIds) {
        tot.bm += sumOf(bm, id);
        tot.by += sumOf(by, id);
        tot.am += sumOf(am, id);
        tot.ay += sumOf(ay, id);
    }
    {
        auto& r = b.row(RowKind::Subtotal, 0, "Total budgeted");
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        fill(b.t.rows[ri], tot, b.drillAccounts("Budgeted categories, " + mLabel, budgetedIds, mFrom, mTo, false),
             b.drillAccounts("Budgeted categories, " + periodText(yFrom, mTo), budgetedIds, yFrom, mTo, false), true);
    }
    // not budgeted
    std::vector<Id> other;
    for (auto& a : b.l.accounts()) {
        if (a.type != AccountType::Expense || budgeted.count(a.id)) continue;
        if (sumOf(am, a.id).isZero() && sumOf(ay, a.id).isZero()) continue;
        other.push_back(a.id);
    }
    Fig otot;
    if (!other.empty()) {
        b.row(RowKind::Section, 0, "Not budgeted");
        for (Id id : other) {
            Fig f;
            f.am = sumOf(am, id);
            f.ay = sumOf(ay, id);
            otot.am += f.am;
            otot.ay += f.ay;
            auto& r = b.row(RowKind::Detail, 0, b.fullName(id), id);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            fill(b.t.rows[ri], f, b.drillAccounts(b.fullName(id) + ", " + mLabel, {id}, mFrom, mTo, false),
                 b.drillAccounts(b.fullName(id) + ", " + periodText(yFrom, mTo), {id}, yFrom, mTo, false), false);
        }
        auto& r = b.row(RowKind::Subtotal, 0, "Total not budgeted");
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        fill(b.t.rows[ri], otot, b.drillAccounts("Not budgeted, " + mLabel, other, mFrom, mTo, false),
             b.drillAccounts("Not budgeted, " + periodText(yFrom, mTo), other, yFrom, mTo, false), false);
    }
    {
        Fig all = tot;
        all.am += otot.am;
        all.ay += otot.ay;
        auto& r = b.row(RowKind::Total, 0, "Total expenses");
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        auto ex = b.allOfType(AccountType::Expense);
        fill(b.t.rows[ri], all, b.drillAccounts("Expenses, " + mLabel, ex, mFrom, mTo, false),
             b.drillAccounts("Expenses, " + periodText(yFrom, mTo), ex, yFrom, mTo, false), false);
    }
    char used[64];
    std::snprintf(used, sizeof used, "%.1f%% of the budget used", tot.bm.isZero() ? 0.0 : 100.0 * tot.am.cents / static_cast<double>(tot.bm.cents));
    b.kpi("Budgeted, " + std::string(monthShort(mFrom)), tot.bm, std::to_string(budgeted.size()) + " categories");
    b.kpi("Spent, " + std::string(monthShort(mFrom)), tot.am, used, 0, b.t.rows[b.t.rows.size() - 1].cells[2].drill);
    b.kpi("Left, " + std::string(monthShort(mFrom)), tot.bm - tot.am, (tot.bm - tot.am).cents >= 0 ? "under budget" : "over budget",
          (tot.bm - tot.am).cents >= 0 ? 1 : -1);
    b.kpi("Left, year to date", tot.by - tot.ay, "budgeted " + tot.by.format(), (tot.by - tot.ay).cents >= 0 ? 1 : -1);
}

// ---------------------------------------------------------------- portfolio

void buildPortfolio(Builder& b) {
    Date asOf = b.to;
    b.col("Holding", CellKind::Text, 24, true);
    b.col("Shares", CellKind::Shares, 9);
    b.col("Price", CellKind::Price, 9);
    b.col("Market value", CellKind::Money, 11);
    b.col("Cost basis", CellKind::Money, 11);
    b.col("Unrealized gain", CellKind::Money, 11);
    b.col("Gain %", CellKind::Percent, 7);
    b.col("% of total", CellKind::Percent, 7);
    std::vector<Portfolio> ps;
    Money grandTotal;
    for (auto& a : b.l.accounts())
        if (isInvestmentAccount(a)) {
            ps.push_back(portfolio(b.l, a.id, asOf));
            grandTotal += ps.back().total;
        }
    Money gv, gc, gg, gcash;
    for (auto& p : ps) {
        auto* acct = b.l.account(p.accountId);
        if (p.holdings.empty() && p.cash.isZero() && !b.s.showZero) continue;
        auto& g = b.row(RowKind::Group, 0, acct->name, p.accountId);
        int gi = static_cast<int>(b.t.rows.size()) - 1;
        (void)g;
        b.t.rows[gi].hasChildren = true;
        auto fillRow = [&](int ri, Money value, Money cost, int dv, int dc) {
            auto& r = b.t.rows[ri];
            r.cells[3] = moneyCell(value, dv);
            r.cells[4] = moneyCell(cost, dc);
            r.cells[5] = moneyCell(value - cost);
            r.cells[5].good = (value - cost).cents > 0;
            r.cells[5].bad = (value - cost).cents < 0;
            r.cells[6] = pctCell(value - cost, cost);
            r.cells[7] = pctCell(value, grandTotal);
        };
        int dAcct = b.drillAccounts(acct->name + ", as of " + mdy(asOf), b.subtree(p.accountId), Date(), asOf, false,
                                    "Holdings are valued at market; their transactions add up to the cost basis.");
        fillRow(gi, p.total, p.cost + p.cash, -1, dAcct);
        for (auto& h : p.holdings) {
            std::string label = h.security.symbol + (h.security.name.empty() ? "" : " \xC2\xB7 " + h.security.name);
            auto& r = b.row(RowKind::Detail, 1, label, h.accountId);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            b.t.rows[ri].parent = gi;
            b.t.rows[ri].cells[1] = qtyCell(h.qty);
            b.t.rows[ri].cells[2] = qtyCell(h.price, CellKind::Price);
            int dc = b.drillAccounts(h.security.symbol + " cost basis, as of " + mdy(asOf), {h.accountId}, Date(), asOf, false);
            fillRow(ri, h.value, h.cost, -1, dc);
        }
        {
            auto& r = b.row(RowKind::Detail, 1, "Cash", p.accountId);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            b.t.rows[ri].parent = gi;
            int d = b.drillAccounts(acct->name + " cash, as of " + mdy(asOf), {p.accountId}, Date(), asOf, false);
            fillRow(ri, p.cash, p.cash, d, d);
            b.t.rows[ri].cells[5] = ReportCell{};
            b.t.rows[ri].cells[6] = ReportCell{};
        }
        gv += p.total;
        gc += p.cost + p.cash;
        gg += p.gain;
        gcash += p.cash;
    }
    {
        auto& r = b.row(RowKind::Total, 0, "Total");
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        b.t.rows[ri].cells[3] = moneyCell(gv);
        b.t.rows[ri].cells[4] = moneyCell(gc);
        b.t.rows[ri].cells[5] = moneyCell(gv - gc);
        b.t.rows[ri].cells[5].good = (gv - gc).cents > 0;
        b.t.rows[ri].cells[5].bad = (gv - gc).cents < 0;
        b.t.rows[ri].cells[6] = pctCell(gv - gc, gc - gcash);
        b.t.rows[ri].cells[7] = pctCell(gv, grandTotal);
    }
    Money realized, income;
    for (auto& p : ps) {
        realized += p.realizedYear;
        income += p.incomeYear;
    }
    b.kpi("Market value", gv, "cash " + gcash.format() + " included");
    b.kpi("Cost basis", gc - gcash, "holdings");
    b.kpi("Unrealized gain", gv - gc, "", (gv - gc).cents >= 0 ? 1 : -1);
    b.kpi("Realized + income " + std::to_string(asOf.year()), realized + income, "gains " + realized.format() + " \xC2\xB7 dividends " + income.format(),
          (realized + income).cents >= 0 ? 1 : -1);
}

// ---------------------------------------------------------------- capital gains

void buildCapitalGains(Builder& b) {
    b.col("Security", CellKind::Text, 16, true);
    b.col("Account", CellKind::Text, 12);
    b.col("Acquired", CellKind::Date, 10);
    b.col("Sold", CellKind::Date, 10);
    b.col("Shares", CellKind::Shares, 8);
    b.col("Proceeds", CellKind::Money, 11);
    b.col("Cost basis", CellKind::Money, 11);
    b.col("Gain", CellKind::Money, 11);
    b.col("Held", CellKind::Text, 9);
    struct Lotline {
        std::string sec, acct;
        Date acquired, sold;
        int64_t qty = 0;
        Money proceeds, basis, gain;
        bool longTerm = false;
        Id txnId = kNoId;
        int days = 0;
        bool single = true;
        Id gainSplit = kNoId, cashSplit = kNoId, holdSplit = kNoId;
    };
    std::vector<Lotline> rows;
    std::set<Id> sales;
    for (auto& a : b.l.accounts()) {
        if (!isInvestmentAccount(a)) continue;
        for (auto& r : investmentRegister(b.l, a.id)) {
            if (r.action != InvAction::Sell || r.date < b.from || r.date > b.to) continue;
            sales.insert(r.txnId);
            Money net = r.cashEffect;
            std::vector<Lot> lots;
            if (auto x = invTxn(b.l, r.txnId, a.id)) {
                auto p = previewInvTxn(b.l, *x);
                if (p.ok()) lots = p.lotsUsed;
            }
            Id gainSplit = kNoId, cashSplit = kNoId, holdSplit = kNoId;
            if (auto t = b.l.transaction(r.txnId))
                for (auto& sp : t->splits) {
                    auto* sa = b.l.account(sp.accountId);
                    if (!sa) continue;
                    if (sp.accountId == a.id) cashSplit = sp.id;
                    else if (isSecurityAccount(*sa)) holdSplit = sp.id;
                    else if (sa->type == AccountType::Income) gainSplit = sp.id;
                }
            int64_t qtyTotal = 0;
            for (auto& lt : lots) qtyTotal += lt.qty;
            if (lots.empty() || qtyTotal <= 0) {
                Lotline ln;
                ln.sec = r.symbol;
                ln.acct = a.name;
                ln.sold = r.date;
                ln.qty = -r.qty;
                ln.proceeds = net;
                ln.gain = r.gain;
                ln.basis = net - r.gain;
                ln.txnId = r.txnId;
                ln.gainSplit = gainSplit;
                ln.cashSplit = cashSplit;
                ln.holdSplit = holdSplit;
                rows.push_back(ln);
                continue;
            }
            Money allocated;
            for (size_t i = 0; i < lots.size(); ++i) {
                Lotline ln;
                ln.sec = r.symbol;
                ln.acct = a.name;
                ln.acquired = lots[i].date;
                ln.sold = r.date;
                ln.qty = lots[i].qty;
                ln.proceeds = i + 1 == lots.size() ? net - allocated : Money(mulDivRound(net.cents, lots[i].qty, qtyTotal));
                allocated += ln.proceeds;
                ln.basis = lots[i].cost;
                ln.gain = ln.proceeds - ln.basis;
                ln.txnId = r.txnId;
                ln.single = lots.size() == 1;
                ln.days = r.date.toDays() - lots[i].date.toDays();
                ln.longTerm = r.date > lots[i].date.addMonths(12);
                ln.gainSplit = gainSplit;
                ln.cashSplit = cashSplit;
                ln.holdSplit = holdSplit;
                rows.push_back(ln);
            }
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Lotline& x, const Lotline& y) {
        if (x.sold != y.sold) return x.sold < y.sold;
        return x.acquired < y.acquired;
    });
    Money gainTotal, procTotal, basisTotal;
    std::vector<Id> allGainSplits;
    for (int term = 0; term < 2; ++term) {
        bool lt = term == 1;
        std::vector<const Lotline*> v;
        for (auto& r : rows)
            if (r.longTerm == lt) v.push_back(&r);
        if (v.empty()) continue;
        b.row(RowKind::Section, 0, lt ? "Long term (held more than a year)" : "Short term (held a year or less)");
        Money p, c, g;
        for (auto* r : v) {
            auto& row = b.row(RowKind::Detail, 0, r->sec);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)row;
            auto& rr = b.t.rows[ri];
            rr.txnId = r->txnId;
            rr.cells[1] = textCell(r->acct);
            if (r->acquired.valid()) rr.cells[2] = dateCell(r->acquired);
            rr.cells[3] = dateCell(r->sold);
            rr.cells[4] = qtyCell(r->qty);
            rr.cells[5] = moneyCell(r->proceeds, r->single && r->cashSplit ? b.drillSplits(r->sec + " sale proceeds, " + mdy(r->sold), {r->cashSplit}, false) : -1);
            rr.cells[6] = moneyCell(r->basis, r->single && r->holdSplit ? b.drillSplits(r->sec + " cost basis sold, " + mdy(r->sold), {r->holdSplit}, true) : -1);
            rr.cells[7] = moneyCell(r->gain, r->single && r->gainSplit ? b.drillSplits(r->sec + " realized gain, " + mdy(r->sold), {r->gainSplit}, true) : -1);
            rr.cells[7].good = r->gain.cents > 0;
            rr.cells[7].bad = r->gain.cents < 0;
            if (r->acquired.valid()) {
                int d = r->days;
                rr.cells[8] = textCell(d >= 365 ? std::to_string(d / 365) + "y " + std::to_string((d % 365) / 30) + "m" : std::to_string(d) + " days");
            }
            p += r->proceeds;
            c += r->basis;
            g += r->gain;
        }
        auto& st = b.row(RowKind::Subtotal, 0, lt ? "Total long term" : "Total short term");
        int si = static_cast<int>(b.t.rows.size()) - 1;
        (void)st;
        b.t.rows[si].cells[5] = moneyCell(p);
        b.t.rows[si].cells[6] = moneyCell(c);
        b.t.rows[si].cells[7] = moneyCell(g);
        b.t.rows[si].cells[7].good = g.cents > 0;
        b.t.rows[si].cells[7].bad = g.cents < 0;
        gainTotal += g;
        procTotal += p;
        basisTotal += c;
    }
    for (auto& r : rows)
        if (r.gainSplit && std::find(allGainSplits.begin(), allGainSplits.end(), r.gainSplit) == allGainSplits.end()) allGainSplits.push_back(r.gainSplit);
    {
        auto& tr = b.row(RowKind::Total, 0, "Total realized");
        int ti = static_cast<int>(b.t.rows.size()) - 1;
        (void)tr;
        b.t.rows[ti].cells[5] = moneyCell(procTotal);
        b.t.rows[ti].cells[6] = moneyCell(basisTotal);
        b.t.rows[ti].cells[7] = moneyCell(gainTotal, b.drillSplits("Realized gains, " + b.t.period, allGainSplits, true));
        b.t.rows[ti].cells[7].good = gainTotal.cents > 0;
        b.t.rows[ti].cells[7].bad = gainTotal.cents < 0;
    }
    // tie to the capital gains booked in the ledger
    Money booked;
    std::vector<Id> gainAccts;
    for (auto& a : b.l.accounts())
        if (a.type == AccountType::Income && lower(a.name) == "capital gains") gainAccts.push_back(a.id);
    auto act = b.l.activity(b.from, b.to);
    for (Id id : gainAccts) booked -= sumOf(act, id);
    if (!gainAccts.empty()) {
        bool ok = booked == gainTotal;
        auto& r = b.row(RowKind::Check, 0, ok ? "Matches the gains booked to Income:Capital Gains" : "Booked to Income:Capital Gains (differs)");
        r.cells[7] = moneyCell(booked, b.drillAccounts("Income:Capital Gains, " + b.t.period, gainAccts, b.from, b.to, true));
        r.cells[7].good = ok;
        r.cells[7].bad = !ok;
        b.t.balanced = ok;
    }
    Money st, ltg;
    for (auto& r : rows) (r.longTerm ? ltg : st) += r.gain;
    b.kpi("Realized gain", gainTotal, std::to_string(sales.size()) + (sales.size() == 1 ? " sale" : " sales"), gainTotal.cents >= 0 ? 1 : -1,
          b.drillSplits("Realized gains, " + b.t.period, allGainSplits, true));
    b.kpi("Proceeds", procTotal, "net of commissions");
    b.kpi("Short term", st, "held a year or less", st.cents >= 0 ? 1 : -1);
    b.kpi("Long term", ltg, "held more than a year", ltg.cents >= 0 ? 1 : -1);
}

// ---------------------------------------------------------------- account summary

void buildAccountSummary(Builder& b) {
    Date before = b.from.addDays(-1);
    b.col("Account", CellKind::Text, 24, true);
    std::vector<TreeCol> cols(3);
    b.col("Balance " + md(before) + ", " + std::to_string(before.year()), CellKind::Money, 11);
    b.col("Change", CellKind::Money, 11);
    b.col("Balance " + md(b.to) + ", " + std::to_string(b.to.year()), CellKind::Money, 11);
    auto open = valuedBalances(b.l, before), close = valuedBalances(b.l, b.to);
    cols[0].own = open;
    cols[0].from = Date();
    cols[0].to = before;
    cols[0].column = 1;
    cols[0].label = "on " + mdy(before);
    for (auto& [id, m] : close) cols[1].own[id] += m;
    for (auto& [id, m] : open) cols[1].own[id] -= m;
    cols[1].from = b.from;
    cols[1].to = b.to;
    cols[1].column = 2;
    cols[1].label = b.t.period;
    cols[2].own = close;
    cols[2].from = Date();
    cols[2].to = b.to;
    cols[2].column = 3;
    cols[2].label = "on " + mdy(b.to);
    for (auto& c : cols) c.rolled = b.l.rollUp(c.own);
    auto finish = [&](ReportRow& r, const std::vector<Money>& v) {
        r.cells[2].good = v[1].cents > 0;
        r.cells[2].bad = v[1].cents < 0;
    };
    Id ar = b.root(AccountType::Asset), lr = b.root(AccountType::Liability);
    b.row(RowKind::Section, 0, "Assets");
    emitTree(b, ar, 0, +1, cols, finish);
    auto tot = [&](const std::string& label, Id r, int sign, RowKind k) {
        auto& row = b.row(k, 0, label);
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)row;
        std::vector<Money> v;
        for (auto& c : cols) v.push_back(sign > 0 ? sumOf(c.rolled, r) : -sumOf(c.rolled, r));
        for (size_t c = 0; c < cols.size(); ++c) b.t.rows[ri].cells[cols[c].column] = moneyCell(v[c]);
        return v;
    };
    auto a = tot("Total assets", ar, +1, RowKind::Subtotal);
    b.row(RowKind::Section, 0, "Liabilities");
    emitTree(b, lr, 0, -1, cols, nullptr);
    auto li = tot("Total liabilities", lr, -1, RowKind::Subtotal);
    auto& nw = b.row(RowKind::Total, 0, "Net worth");
    for (size_t c = 0; c < cols.size(); ++c) nw.cells[cols[c].column] = moneyCell(a[c] - li[c]);
    nw.cells[2].good = (a[1] - li[1]).cents > 0;
    nw.cells[2].bad = (a[1] - li[1]).cents < 0;
    b.kpi("Net worth on " + md(b.to), a[2] - li[2], "investments at market value", (a[2] - li[2]).cents >= 0 ? 1 : -1);
    b.kpi("Change", a[1] - li[1], b.t.period, (a[1] - li[1]).cents >= 0 ? 1 : -1);
    b.kpi("Assets", a[2], "");
    b.kpi("Liabilities", li[2], "");
}

// ---------------------------------------------------------------- average daily balance

void buildAverageBalance(Builder& b) {
    auto selected = b.s.accounts.empty() ? defaultCashAccounts(b.l) : b.s.accounts;
    b.col("Account", CellKind::Text, 22, true);
    b.col("Opening", CellKind::Money, 11);
    b.col("Average daily", CellKind::Money, 11);
    b.col("Lowest", CellKind::Money, 11);
    b.col("Highest", CellKind::Money, 11);
    b.col("Closing", CellKind::Money, 11);
    b.col("Days", CellKind::Text, 5);
    int days = b.to.toDays() - b.from.toDays() + 1;
    Money tOpen, tAvg, tClose;
    auto before = b.l.allBalances(b.from.addDays(-1));
    auto txns = b.l.transactions(b.from, b.to);
    for (Id id : selected) {
        auto* a = b.l.account(id);
        if (!a) continue;
        auto sub = b.subtree(id);
        std::unordered_set<Id> in(sub.begin(), sub.end());
        int sign = isDebitNormal(a->type) ? 1 : -1;
        Money bal;
        for (Id s : sub) bal += sumOf(before, s);
        std::map<int, Money> delta;
        for (auto& t : txns)
            for (auto& sp : t.splits)
                if (in.count(sp.accountId)) delta[t.date.toDays()] += sp.amount;
        Money open = bal;
        int64_t sum = 0;
        Money lo = bal, hi = bal;
        bool first = true;
        int d0 = b.from.toDays();
        for (int d = d0; d < d0 + days; ++d) {
            auto it = delta.find(d);
            if (it != delta.end()) bal += it->second;
            Money shown = sign > 0 ? bal : -bal;
            sum += shown.cents;
            if (first || shown < lo) lo = shown;
            if (first || shown > hi) hi = shown;
            first = false;
        }
        int64_t avg = days > 0 ? static_cast<int64_t>(sum / days) : 0;
        if (days > 0) {
            int64_t rem = sum % days;
            if (rem * 2 >= days) ++avg;
            else if (rem * 2 <= -days) --avg;
        }
        Money openShown = sign > 0 ? open : -open, closeShown = sign > 0 ? bal : -bal;
        if (!b.s.showZero && openShown.isZero() && closeShown.isZero() && delta.empty()) continue;
        auto& r = b.row(RowKind::Detail, 0, b.fullName(id), id);
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        b.t.rows[ri].cells[1] = moneyCell(openShown, b.drillAccounts(a->name + ", balance on " + mdy(b.from.addDays(-1)), sub, Date(), b.from.addDays(-1), sign < 0));
        b.t.rows[ri].cells[2] = moneyCell(Money(avg));
        b.t.rows[ri].cells[3] = moneyCell(lo);
        b.t.rows[ri].cells[4] = moneyCell(hi);
        b.t.rows[ri].cells[5] = moneyCell(closeShown, b.drillAccounts(a->name + ", balance on " + mdy(b.to), sub, Date(), b.to, sign < 0));
        b.t.rows[ri].cells[6] = textCell(std::to_string(days));
        tOpen += openShown;
        tAvg += Money(avg);
        tClose += closeShown;
    }
    auto& t = b.row(RowKind::Total, 0, "Total");
    t.cells[1] = moneyCell(tOpen);
    t.cells[2] = moneyCell(tAvg);
    t.cells[5] = moneyCell(tClose);
    b.t.notes.push_back("Average daily balance = the sum of each day's closing balance / " + std::to_string(days) +
                        " days. Card and loan balances are shown as amounts owed.");
    b.kpi("Average daily balance", tAvg, std::to_string(days) + " days, " + std::to_string(selected.size()) + " accounts");
    b.kpi("Opening", tOpen, mdy(b.from.addDays(-1)));
    b.kpi("Closing", tClose, mdy(b.to));
}

// ---------------------------------------------------------------- trial balance

void buildTrialBalance(Builder& b) {
    Date asOf = b.to;
    b.col("Account", CellKind::Text, 30, true);
    b.col("Debit", CellKind::Money, 12);
    b.col("Credit", CellKind::Money, 12);
    auto bal = b.l.allBalances(asOf);
    Money dr, cr;
    const AccountType order[] = {AccountType::Asset, AccountType::Liability, AccountType::Equity, AccountType::Income, AccountType::Expense};
    const char* names[] = {"Assets", "Liabilities", "Equity", "Income", "Expenses"};
    for (int i = 0; i < 5; ++i) {
        bool header = false;
        for (auto& a : b.l.accounts()) {
            if (a.type != order[i]) continue;
            Money m = sumOf(bal, a.id);
            if (m.isZero() && !(b.s.showZero && a.parentId != kNoId && !a.hidden)) continue;
            if (!header) {
                b.row(RowKind::Section, 0, names[i]);
                header = true;
            }
            auto& r = b.row(RowKind::Detail, 0, b.fullName(a.id), a.id);
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            if (m.cents >= 0) {
                b.t.rows[ri].cells[1] = moneyCell(m, b.drillAccounts(a.name + ", as of " + mdy(asOf), {a.id}, Date(), asOf, false));
                dr += m;
            } else {
                b.t.rows[ri].cells[2] = moneyCell(-m, b.drillAccounts(a.name + ", as of " + mdy(asOf), {a.id}, Date(), asOf, true));
                cr -= m;
            }
        }
    }
    auto& t = b.row(RowKind::Total, 0, "Total");
    t.cells[1] = moneyCell(dr);
    t.cells[2] = moneyCell(cr);
    bool ok = dr == cr;
    b.t.balanced = ok;
    auto& c = b.row(RowKind::Check, 0, ok ? "Debits = credits" : "Debits - credits (out of balance)");
    c.cells[1] = moneyCell(dr - cr);
    c.cells[1].good = ok;
    c.cells[1].bad = !ok;
    b.t.notes.push_back("Balances are at cost, as posted: investment holdings at their cost basis, income and expenses for all dates through " + mdy(asOf) + ".");
    b.kpi("Total debits", dr, "");
    b.kpi("Total credits", cr, "");
    b.kpi("Difference", dr - cr, ok ? "in balance" : "out of balance", ok ? 1 : -1);
}

// ---------------------------------------------------------------- general journal

void buildGeneralJournal(Builder& b) {
    b.col("Date", CellKind::Date, 10);
    b.col("Num", CellKind::Text, 5);
    b.col("Description", CellKind::Text, 18, true);
    b.col("Account", CellKind::Text, 20, true);
    b.col("Memo", CellKind::Text, 12);
    b.col("Debit", CellKind::Money, 11);
    b.col("Credit", CellKind::Money, 11);
    Money dr, cr;
    int n = 0;
    for (auto& t : b.l.transactions(b.from, b.to)) {
        bool first = true;
        ++n;
        int head = -1;
        for (auto& sp : t.splits) {
            auto& r = b.row(first ? RowKind::Detail : RowKind::Split, first ? 0 : 1, "");
            int ri = static_cast<int>(b.t.rows.size()) - 1;
            (void)r;
            auto& rr = b.t.rows[ri];
            rr.txnId = t.id;
            rr.accountId = sp.accountId;
            if (first) {
                rr.cells[0] = dateCell(t.date);
                rr.cells[1] = textCell(t.num);
                rr.cells[2] = textCell(t.payee.empty() ? t.memo : t.payee);
                head = ri;
            } else {
                rr.parent = head;
            }
            rr.cells[3] = textCell(b.fullName(sp.accountId));
            rr.cells[4] = textCell(sp.memo);
            int d = b.drillSplits(b.fullName(sp.accountId) + ", " + mdy(t.date), {sp.id}, sp.amount.cents < 0);
            if (sp.amount.cents >= 0) {
                rr.cells[5] = moneyCell(sp.amount, d);
                dr += sp.amount;
            } else {
                rr.cells[6] = moneyCell(-sp.amount, d);
                cr -= sp.amount;
            }
            first = false;
        }
    }
    b.t.detailRows = n;
    auto& tr = b.row(RowKind::Total, 0, "");
    tr.cells[0] = textCell("Total");
    tr.cells[2] = textCell(std::to_string(n) + " transactions");
    tr.cells[5] = moneyCell(dr);
    tr.cells[6] = moneyCell(cr);
    bool ok = dr == cr;
    b.t.balanced = ok;
    auto& c = b.row(RowKind::Check, 0, "");
    c.cells[0] = textCell(ok ? "Debits = credits" : "Out of balance");
    c.cells[5] = moneyCell(dr - cr);
    c.cells[5].good = ok;
    c.cells[5].bad = !ok;
    b.kpi("Transactions", Money(static_cast<int64_t>(n) * 100), "");
    b.t.kpis.back().sub = "count";
    b.kpi("Total debits", dr, "");
    b.kpi("Total credits", cr, ok ? "debits = credits" : "out of balance", ok ? 1 : -1);
}

// ---------------------------------------------------------------- charts

std::vector<std::pair<Date, Date>> monthsOf(Date from, Date to) {
    std::vector<std::pair<Date, Date>> v;
    Date cur = from;
    while (cur <= to && v.size() < 240) {
        Date end = std::min(cur.lastOfMonth(), to);
        v.push_back({cur, end});
        cur = end.addDays(1);
    }
    return v;
}
std::string monthLabel(Date d, bool withYear) {
    return std::string(monthShort(d)) + (withYear ? " " + std::to_string(d.year()) : "");
}

void buildIncomeExpenseChart(Builder& b) {
    b.col("Month", CellKind::Text, 12, true);
    b.col("Income", CellKind::Money, 11);
    b.col("Expenses", CellKind::Money, 11);
    b.col("Net", CellKind::Money, 11);
    b.col("Saved", CellKind::Percent, 7);
    auto inc = b.allOfType(AccountType::Income), exp = b.allOfType(AccountType::Expense);
    std::unordered_set<Id> isInc(inc.begin(), inc.end()), isExp(exp.begin(), exp.end());
    auto months = monthsOf(b.from, b.to);
    bool multiYear = b.from.year() != b.to.year();
    b.t.chart.kind = ReportChart::Bars;
    b.t.chart.series = {"Income", "Expenses"};
    b.t.chart.values.resize(2);
    Money ti, te;
    std::vector<int> di, de;
    for (auto& [f, t] : months) {
        Money i, e;
        for (auto& [id, m] : b.l.activity(f, t)) {
            if (isInc.count(id)) i -= m;
            else if (isExp.count(id)) e += m;
        }
        auto& r = b.row(RowKind::Detail, 0, monthLabel(f, true));
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        int d1 = b.drillAccounts("Income, " + periodText(f, t), inc, f, t, true);
        int d2 = b.drillAccounts("Expenses, " + periodText(f, t), exp, f, t, false);
        std::vector<Id> both = inc;
        both.insert(both.end(), exp.begin(), exp.end());
        b.t.rows[ri].cells[1] = moneyCell(i, d1);
        b.t.rows[ri].cells[2] = moneyCell(e, d2);
        b.t.rows[ri].cells[3] = moneyCell(i - e, b.drillAccounts("Net, " + periodText(f, t), both, f, t, true));
        b.t.rows[ri].cells[3].good = (i - e).cents > 0;
        b.t.rows[ri].cells[3].bad = (i - e).cents < 0;
        b.t.rows[ri].cells[4] = pctCell(i - e, i);
        b.t.chart.labels.push_back(monthLabel(f, multiYear));
        b.t.chart.values[0].push_back(i);
        b.t.chart.values[1].push_back(e);
        di.push_back(d1);
        de.push_back(d2);
        ti += i;
        te += e;
    }
    b.t.chart.drills = di;
    b.t.chart.drills.insert(b.t.chart.drills.end(), de.begin(), de.end());
    auto& tr = b.row(RowKind::Total, 0, "Total");
    std::vector<Id> both = inc;
    both.insert(both.end(), exp.begin(), exp.end());
    tr.cells[1] = moneyCell(ti, b.drillAccounts("Income, " + b.t.period, inc, b.from, b.to, true));
    b.t.rows.back().cells[2] = moneyCell(te, b.drillAccounts("Expenses, " + b.t.period, exp, b.from, b.to, false));
    b.t.rows.back().cells[3] = moneyCell(ti - te, b.drillAccounts("Net, " + b.t.period, both, b.from, b.to, true));
    b.t.rows.back().cells[4] = pctCell(ti - te, ti);
    int n = std::max<int>(1, static_cast<int>(months.size()));
    b.kpi("Income", ti, "average " + Money(ti.cents / n).format() + " a month", 0, b.t.rows.back().cells[1].drill);
    b.kpi("Expenses", te, "average " + Money(te.cents / n).format() + " a month", 0, b.t.rows.back().cells[2].drill);
    b.kpi("Net", ti - te, "", (ti - te).cents >= 0 ? 1 : -1, b.t.rows.back().cells[3].drill);
}

void buildExpenseDonut(Builder& b) {
    b.col("Category", CellKind::Text, 22, true);
    b.col("Amount", CellKind::Money, 11);
    b.col("Share", CellKind::Percent, 7);
    std::vector<TreeCol> cols(1);
    cols[0].own = b.l.activity(b.from, b.to);
    cols[0].rolled = b.l.rollUp(cols[0].own);
    cols[0].from = b.from;
    cols[0].to = b.to;
    cols[0].column = 1;
    cols[0].label = b.t.period;
    Id er = b.root(AccountType::Expense);
    Money total = sumOf(cols[0].rolled, er);
    auto finish = [&](ReportRow& r, const std::vector<Money>& v) { r.cells[2] = pctCell(v[0], total); };
    emitTree(b, er, 0, +1, cols, finish);
    auto exp = b.allOfType(AccountType::Expense);
    auto& tr = b.row(RowKind::Total, 0, "Total expenses");
    tr.cells[1] = moneyCell(total, b.drillAccounts("Expenses, " + b.t.period, exp, b.from, b.to, false));
    b.t.rows.back().cells[2] = pctCell(total, total);
    // donut: top-level groups, largest first; the eighth slice onwards as "Other"
    std::vector<std::pair<Money, size_t>> top;
    for (size_t i = 0; i < b.t.rows.size(); ++i) {
        auto& r = b.t.rows[i];
        if (r.depth == 0 && (r.kind == RowKind::Group || r.kind == RowKind::Detail) && r.cells[1].money.cents > 0) top.push_back({r.cells[1].money, i});
    }
    std::stable_sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.first > y.first; });
    b.t.chart.kind = ReportChart::Donut;
    b.t.chart.series = {"Spent"};
    b.t.chart.values.resize(1);
    Money other;
    for (size_t i = 0; i < top.size(); ++i) {
        if (i < 7) {
            b.t.chart.labels.push_back(b.t.rows[top[i].second].cells[0].text);
            b.t.chart.values[0].push_back(top[i].first);
            b.t.chart.drills.push_back(b.t.rows[top[i].second].cells[1].drill);
        } else {
            other += top[i].first;
        }
    }
    if (!other.isZero()) {
        b.t.chart.labels.push_back("Other");
        b.t.chart.values[0].push_back(other);
        b.t.chart.drills.push_back(-1);
    }
    b.kpi("Total expenses", total, std::to_string(top.size()) + " categories", 0, b.t.rows.back().cells[1].drill);
    if (!top.empty()) {
        char pct[32];
        std::snprintf(pct, sizeof pct, "%.1f%% of the total", total.isZero() ? 0.0 : 100.0 * top[0].first.cents / static_cast<double>(total.cents));
        b.kpi("Largest: " + b.t.rows[top[0].second].cells[0].text, top[0].first, pct);
    }
    int n = std::max<int>(1, static_cast<int>(monthsOf(b.from, b.to).size()));
    b.kpi("Monthly average", Money(total.cents / n), std::to_string(n) + " months");
}

void buildNetWorthChart(Builder& b) {
    b.col("Month end", CellKind::Text, 12, true);
    b.col("Assets", CellKind::Money, 12);
    b.col("Liabilities", CellKind::Money, 12);
    b.col("Net worth", CellKind::Money, 12);
    b.col("Change", CellKind::Money, 11);
    auto months = monthsOf(b.from, b.to);
    bool multiYear = b.from.year() != b.to.year();
    b.t.chart.kind = ReportChart::Line;
    b.t.chart.series = {"Net worth"};
    b.t.chart.values.resize(1);
    auto assetsIds = b.allOfType(AccountType::Asset), liabIds = b.allOfType(AccountType::Liability);
    std::vector<Id> both = assetsIds;
    both.insert(both.end(), liabIds.begin(), liabIds.end());
    Money prev;
    bool havePrev = false;
    {
        Date before = b.from.addDays(-1);
        Money a0, l0;
        for (auto& [id, m] : valuedBalances(b.l, before)) {
            auto* a = b.l.account(id);
            if (!a) continue;
            if (a->type == AccountType::Asset) a0 += m;
            else if (a->type == AccountType::Liability) l0 -= m;
        }
        prev = a0 - l0;
        havePrev = true;
    }
    Money first = prev, lastNw;
    for (auto& [f, t] : months) {
        Money a0, l0;
        for (auto& [id, m] : valuedBalances(b.l, t)) {
            auto* a = b.l.account(id);
            if (!a) continue;
            if (a->type == AccountType::Asset) a0 += m;
            else if (a->type == AccountType::Liability) l0 -= m;
        }
        Money nw = a0 - l0;
        auto& r = b.row(RowKind::Detail, 0, mdy(t));
        int ri = static_cast<int>(b.t.rows.size()) - 1;
        (void)r;
        std::string note = "Holdings are valued at market; their transactions add up to the cost basis.";
        b.t.rows[ri].cells[1] = moneyCell(a0, b.drillAccounts("Assets, " + mdy(t), assetsIds, Date(), t, false, note));
        b.t.rows[ri].cells[2] = moneyCell(l0, b.drillAccounts("Liabilities, " + mdy(t), liabIds, Date(), t, true));
        int dn = b.drillAccounts("Net worth, " + mdy(t), both, Date(), t, false, note);
        b.t.rows[ri].cells[3] = moneyCell(nw, dn);
        if (havePrev) {
            b.t.rows[ri].cells[4] = moneyCell(nw - prev);
            b.t.rows[ri].cells[4].good = (nw - prev).cents > 0;
            b.t.rows[ri].cells[4].bad = (nw - prev).cents < 0;
        }
        prev = nw;
        lastNw = nw;
        b.t.chart.labels.push_back(monthLabel(f, multiYear));
        b.t.chart.values[0].push_back(nw);
        b.t.chart.drills.push_back(dn);
    }
    b.kpi("Net worth", lastNw, "on " + mdy(b.to) + ", at market value", lastNw.cents >= 0 ? 1 : -1);
    b.kpi("Change", lastNw - first, "since " + mdy(b.from.addDays(-1)), (lastNw - first).cents >= 0 ? 1 : -1);
    int n = std::max<int>(1, static_cast<int>(months.size()));
    b.kpi("Average monthly change", Money((lastNw - first).cents / n), std::to_string(n) + " months");
}

}  // namespace

ReportTable buildReport(const Ledger& l, const ReportSpec& spec, Date today) {
    Builder b(l, spec, today);
    switch (spec.kind) {
        case ReportKind::IncomeStatement: buildIncomeStatement(b); break;
        case ReportKind::BalanceSheet: buildBalanceSheet(b); break;
        case ReportKind::CashFlow: buildCashFlow(b); break;
        case ReportKind::Transactions: buildTransactions(b); break;
        case ReportKind::BudgetVsActual: buildBudgetVsActual(b); break;
        case ReportKind::Portfolio: buildPortfolio(b); break;
        case ReportKind::CapitalGains: buildCapitalGains(b); break;
        case ReportKind::AccountSummary: buildAccountSummary(b); break;
        case ReportKind::AverageBalance: buildAverageBalance(b); break;
        case ReportKind::TrialBalance: buildTrialBalance(b); break;
        case ReportKind::GeneralJournal: buildGeneralJournal(b); break;
        case ReportKind::IncomeExpenseChart: buildIncomeExpenseChart(b); break;
        case ReportKind::ExpenseDonut: buildExpenseDonut(b); break;
        case ReportKind::NetWorthChart: buildNetWorthChart(b); break;
    }
    return std::move(b.t);
}

// ---------------------------------------------------------------- drill-down

std::vector<DrillLine> drillDown(const Ledger& l, const Drill& d) {
    std::vector<DrillLine> out;
    std::string sql =
        "SELECT s.id,s.txn_id,t.date,t.num,COALESCE(p.name,''),t.memo,s.account_id,s.amount,s.memo FROM splits s "
        "JOIN transactions t ON t.id=s.txn_id LEFT JOIN payees p ON p.id=t.payee_id WHERE ";
    std::string in;
    if (!d.splits.empty()) {
        for (Id id : d.splits) in += (in.empty() ? "" : ",") + std::to_string(id);
        sql += "s.id IN (" + in + ")";
    } else {
        if (d.accounts.empty()) return out;
        for (Id id : d.accounts) in += (in.empty() ? "" : ",") + std::to_string(id);
        sql += "s.account_id IN (" + in + ") AND t.date BETWEEN " + std::to_string(d.from.ymd) + " AND " + std::to_string(d.to.valid() ? d.to.ymd : 99991231);
    }
    sql += " ORDER BY t.date,t.id,s.position,s.id";
    auto st = l.db().prepare(sql);
    std::vector<Id> txnIds;
    while (st.step()) {
        DrillLine ln;
        ln.splitId = st.i64(0);
        ln.txnId = st.i64(1);
        ln.date = Date(st.i32(2));
        ln.num = st.str(3);
        ln.payee = st.str(4);
        std::string tmemo = st.str(5);
        Id acct = st.i64(6);
        Money amt(st.i64(7));
        ln.memo = st.str(8).empty() ? tmemo : st.str(8);
        if (auto* a = l.account(acct)) {
            auto p = a->fullName.find(':');
            ln.account = p == std::string::npos ? a->fullName : a->fullName.substr(p + 1);
        }
        ln.amount = d.negate ? -amt : amt;
        ln.other = std::to_string(acct);  // resolved below
        out.push_back(std::move(ln));
    }
    // the other side of each line: the single other account, or "Split"
    for (auto& ln : out) {
        Id self = std::stoll(ln.other);
        ln.other.clear();
        auto os = l.db().prepare("SELECT DISTINCT account_id FROM splits WHERE txn_id=? AND account_id<>?");
        os.bindAll(ln.txnId, self);
        std::vector<Id> others;
        while (os.step()) others.push_back(os.i64(0));
        if (others.size() == 1) {
            if (auto* a = l.account(others[0])) {
                auto p = a->fullName.find(':');
                ln.other = p == std::string::npos ? a->fullName : a->fullName.substr(p + 1);
            }
        } else if (others.size() > 1) {
            ln.other = "Split (" + std::to_string(others.size()) + " accounts)";
        }
    }
    return out;
}

// ---------------------------------------------------------------- headlines

ReportHeadlines reportHeadlines(const Ledger& l, Date today) {
    ReportHeadlines h;
    h.from = Date::fromYMD(today.year(), 1, 1);
    h.to = today;
    std::unordered_map<Id, AccountType> type;
    for (auto& a : l.accounts()) type[a.id] = a.type;
    Id expRoot = kNoId;
    for (auto& a : l.accounts())
        if (a.parentId == kNoId && a.type == AccountType::Expense) expRoot = a.id;
    auto act = l.activity(h.from, h.to);
    std::unordered_map<Id, Money> groups;
    for (auto& [id, m] : act) {
        auto it = type.find(id);
        if (it == type.end()) continue;
        if (it->second == AccountType::Income) h.income -= m;
        if (it->second == AccountType::Expense) {
            h.expense += m;
            Id g = id;
            while (auto* a = l.account(g)) {
                if (a->parentId == expRoot || a->parentId == kNoId) break;
                g = a->parentId;
            }
            groups[g] += m;
        }
    }
    h.net = h.income - h.expense;
    for (auto& [id, m] : groups)
        if (m.cents > 0)
            if (auto* a = l.account(id)) h.topExpenses.push_back({a->name, m});
    std::sort(h.topExpenses.begin(), h.topExpenses.end(), [](auto& x, auto& y) { return x.second > y.second; });
    for (auto& [id, m] : valuedBalances(l, h.to)) {
        auto it = type.find(id);
        if (it == type.end()) continue;
        if (it->second == AccountType::Asset) h.assets += m;
        if (it->second == AccountType::Liability) h.liabilities -= m;
    }
    h.netWorth = h.assets - h.liabilities;
    for (auto& a : l.accounts())
        if (isInvestmentAccount(a)) {
            auto p = portfolio(l, a.id, h.to, h.to.year());
            h.portfolioValue += p.total;
            h.unrealized += p.gain;
            h.realizedYtd += p.realizedYear;
        }
    for (int m = 1; m <= h.to.month(); ++m) {
        Date f = Date::fromYMD(h.to.year(), m, 1), t = std::min(f.lastOfMonth(), h.to);
        Money i, e;
        for (auto& [id, v] : l.activity(f, t)) {
            auto it = type.find(id);
            if (it == type.end()) continue;
            if (it->second == AccountType::Income) i -= v;
            if (it->second == AccountType::Expense) e += v;
        }
        h.incomeByMonth.push_back(i);
        h.expenseByMonth.push_back(e);
        Money nw;
        for (auto& [id, v] : valuedBalances(l, t)) {
            auto it = type.find(id);
            if (it == type.end()) continue;
            if (it->second == AccountType::Asset || it->second == AccountType::Liability) nw += v;
        }
        h.netWorthByMonth.push_back(nw);
    }
    auto cash = defaultCashAccounts(l);
    std::unordered_set<Id> inS(cash.begin(), cash.end());
    auto txns = l.transactions(h.from, h.to);
    h.transactions = static_cast<int>(txns.size());
    for (auto& t : txns) {
        Money s;
        for (auto& sp : t.splits)
            if (inS.count(sp.accountId)) s += sp.amount;
        if (s.cents > 0) h.cashIn += s;
        else h.cashOut -= s;
    }
    Id bud = defaultBudget(l);
    int mk = h.to.monthKey();
    if (bud != kNoId) {
        std::unordered_set<Id> budgeted;
        for (auto& [k, v] : l.allBudgetAssignments(bud))
            if (k.second == mk && !v.isZero()) {
                h.budgetMonth += v;
                budgeted.insert(k.first);
            }
        for (auto& [id, m] : l.activity(Date(mk * 100 + 1), Date(mk * 100 + 1).lastOfMonth()))
            if (budgeted.count(id)) h.actualMonth += m;
    }
    return h;
}

// ---------------------------------------------------------------- saved reports

std::vector<SavedReport> savedReports(const Ledger& l) {
    std::vector<SavedReport> out;
    auto st = l.db().prepare("SELECT id,name,spec,sort_order,created FROM saved_reports ORDER BY sort_order,name COLLATE NOCASE,id");
    while (st.step()) {
        SavedReport r;
        r.id = st.i64(0);
        r.name = st.str(1);
        auto spec = parseReportSpec(st.str(2));
        if (!spec) continue;
        r.spec = *spec;
        r.sortOrder = st.i32(3);
        r.created = st.i32(4);
        out.push_back(std::move(r));
    }
    return out;
}

std::optional<SavedReport> savedReport(const Ledger& l, Id id) {
    for (auto& r : savedReports(l))
        if (r.id == id) return r;
    return std::nullopt;
}

std::optional<SavedReport> findSavedReport(const Ledger& l, const std::string& name) {
    std::string n = lower(trim(name));
    for (auto& r : savedReports(l))
        if (lower(r.name) == n) return r;
    return std::nullopt;
}

std::string validateReportName(const Ledger& l, const std::string& name, Id except) {
    std::string n = trim(name);
    if (n.empty()) return "Give the report a name.";
    if (n.size() > 80) return "Use a shorter name (80 characters at most).";
    for (auto& r : savedReports(l))
        if (r.id != except && lower(r.name) == lower(n)) return "There is already a saved report called \"" + r.name + "\".";
    return "";
}

std::string suggestReportName(const Ledger& l, const std::string& base) {
    if (validateReportName(l, base).empty()) return base;
    for (int i = 2; i < 1000; ++i) {
        std::string n = base + " " + std::to_string(i);
        if (validateReportName(l, n).empty()) return n;
    }
    return base;
}

Id insertReport(Ledger& l, const SavedReport& r) {
    int order = r.sortOrder;
    if (!order) {
        auto mx = l.db().prepare("SELECT COALESCE(MAX(sort_order),0)+1 FROM saved_reports");
        mx.step();
        order = mx.i32(0);
    }
    auto st = l.db().prepare("INSERT INTO saved_reports(id,name,kind,spec,sort_order,created) VALUES(?,?,?,?,?,?)");
    if (r.id != kNoId) st.bind(1, r.id);
    else st.bindNull(1);
    st.bind(2, trim(r.name)).bind(3, std::string(reportKindKey(r.spec.kind))).bind(4, serializeReportSpec(r.spec)).bind(5, order).bind(6, r.created);
    st.run();
    Id id = r.id != kNoId ? r.id : l.db().lastInsertId();
    l.touch();
    return id;
}

void updateReport(Ledger& l, const SavedReport& r) {
    auto st = l.db().prepare("UPDATE saved_reports SET name=?,kind=?,spec=? WHERE id=?");
    st.bind(1, trim(r.name)).bind(2, std::string(reportKindKey(r.spec.kind))).bind(3, serializeReportSpec(r.spec)).bind(4, r.id);
    st.run();
    l.touch();
}

void removeReport(Ledger& l, Id id) {
    auto st = l.db().prepare("DELETE FROM saved_reports WHERE id=?");
    st.bind(1, id);
    st.run();
    l.touch();
}

namespace {
class SaveReportCmd : public Command {
public:
    SaveReportCmd(std::string name, ReportSpec spec, std::shared_ptr<Id> out, int created) : out_(std::move(out)) {
        r_.name = std::move(name);
        r_.spec = std::move(spec);
        r_.created = created;
    }
    std::string label() const override { return "Save Report \"" + r_.name + "\""; }
    void apply(Ledger& l) override {
        r_.id = insertReport(l, r_);
        if (!r_.sortOrder)
            if (auto saved = savedReport(l, r_.id)) r_.sortOrder = saved->sortOrder;
        if (out_) *out_ = r_.id;
    }
    void revert(Ledger& l) override { removeReport(l, r_.id); }

private:
    SavedReport r_;
    std::shared_ptr<Id> out_;
};

class UpdateReportCmd : public Command {
public:
    UpdateReportCmd(SavedReport b, SavedReport a) : before_(std::move(b)), after_(std::move(a)) {}
    std::string label() const override {
        return before_.name != after_.name ? "Rename Report \"" + after_.name + "\"" : "Update Report \"" + after_.name + "\"";
    }
    void apply(Ledger& l) override { updateReport(l, after_); }
    void revert(Ledger& l) override { updateReport(l, before_); }

private:
    SavedReport before_, after_;
};

class DeleteReportCmd : public Command {
public:
    explicit DeleteReportCmd(SavedReport r) : r_(std::move(r)) {}
    std::string label() const override { return "Delete Report \"" + r_.name + "\""; }
    void apply(Ledger& l) override { removeReport(l, r_.id); }
    void revert(Ledger& l) override { insertReport(l, r_); }

private:
    SavedReport r_;
};
}  // namespace

std::unique_ptr<Command> makeSaveReport(std::string name, ReportSpec spec, std::shared_ptr<Id> createdId, int created) {
    return std::make_unique<SaveReportCmd>(std::move(name), std::move(spec), std::move(createdId), created);
}
std::unique_ptr<Command> makeUpdateReport(SavedReport before, SavedReport after) {
    return std::make_unique<UpdateReportCmd>(std::move(before), std::move(after));
}
std::unique_ptr<Command> makeDeleteReport(SavedReport r) { return std::make_unique<DeleteReportCmd>(std::move(r)); }

}  // namespace tf
