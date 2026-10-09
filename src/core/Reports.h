// The report set (UI-independent, tested): every standard report is built here as a table model
// (columns, rows with hierarchy, subtotals and totals, a drill-down behind every figure, optional
// KPIs and chart series), so the app only draws it and a later piece can export or print it.
//
// Reports
//   Balance sheet          as of a date: assets / liabilities / equity as account trees (depth
//                          control), holdings at MARKET value (shares x latest price on or before the
//                          date) with the unrealized gain as a computed equity line, retained earnings
//                          and current-year net income computed (BalanceSheet.h); optional compare date.
//   Income statement       a period: income and expense category trees with subtotals, % of income,
//                          optional compare (previous period / same period last year: $ and % change),
//                          or one column per month / quarter; show-zero toggle; net income.
//   Cash flow              money in / out of the chosen accounts by category and by transfer account,
//                          then per account with opening and closing balances (net = balance change).
//   Transaction report     filters (dates, accounts, categories, payees, amount, text, status), group
//                          and subtotal by category / account / payee / month / week, sort, running
//                          totals, the other splits under each row.
//   Budget vs actual       one budget, one month and the year to date: budgeted, actual, difference
//                          (budget - actual) and % used per category; unbudgeted spending apart.
//   Investment portfolio   per account and holding: shares, price, value, cost, unrealized gain; cash.
//   Capital gains          realized gains per sale and lot: acquired, sold, shares, proceeds, basis,
//                          gain, short / long term (held more than one year).
//   Account summary        opening, change and closing balance of every asset and liability account.
//   Average daily balance  per account: opening, average of the end-of-day balances, low, high, closing.
//   Trial balance          every account's balance as a debit or a credit; debits = credits.
//   General journal        every transaction with all of its splits as debits and credits.
//   Charts                 income vs expense by month (bars), expense by category (donut), net worth
//                          by month end (line), each with its table.
//
// Signs. Money cells use the report's natural reading: income earned and expenses spent are
// positive in the income statement; liabilities owed and equity are positive on the balance sheet.
// The transaction report and the journal show raw split amounts (debit positive: an expense or a
// deposit is positive, a payment out of an account negative), so they add up with SQL directly.
//
// Drill-down. Every figure carries an index into ReportTable::drills; drillDown() lists the splits
// behind it, and their amounts (in the same sign as the cell) always add up to the figure, except
// for market values, whose transactions add up to the cost basis (the drill says so).
//
// Saved reports live in the book (table saved_reports, created when an older book is opened). The
// spec is stored as text ("key=value" lines; unknown keys are ignored, so newer specs stay
// readable). Saving, renaming, duplicating and deleting go through undoable commands.
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Commands.h"
#include "Ledger.h"

namespace tf {

enum class ReportKind : int {
    IncomeStatement = 1,
    BalanceSheet,
    CashFlow,
    Transactions,
    BudgetVsActual,
    Portfolio,
    CapitalGains,
    AccountSummary,
    AverageBalance,
    TrialBalance,
    GeneralJournal,
    IncomeExpenseChart,
    ExpenseDonut,
    NetWorthChart,
};
constexpr int kReportKindFirst = 1, kReportKindLast = 14;

const char* reportKindName(ReportKind k);         // "Income statement"
const char* reportKindKey(ReportKind k);          // "income_statement" (stored in specs)
std::optional<ReportKind> reportKindFromKey(const std::string& key);
const char* reportKindDescription(ReportKind k);  // one line for Reports home
// Point-in-time reports take one "as of" date (the period's end) instead of a period.
bool reportIsAsOf(ReportKind k);

// Standard groups shown on Reports home, in order.
struct ReportGroup {
    const char* name;
    std::vector<ReportKind> kinds;
};
const std::vector<ReportGroup>& reportGroups();

enum class PeriodPreset : int {
    ThisMonth = 0, LastMonth, ThisQuarter, LastQuarter, YearToDate, ThisYear, LastYear, Last12Months, AllDates, Custom,
};
constexpr int kPeriodPresetCount = 10;
const char* periodPresetLabel(PeriodPreset p);       // "Year to date"
const char* asOfPresetLabel(PeriodPreset p);         // "Today", "End of last month", ...
// The presets an as-of report offers, in order.
const std::vector<PeriodPreset>& asOfPresets();

enum class CompareMode : int { None = 0, PreviousPeriod, PreviousYear, CustomDate };
enum class ColumnMode : int { Total = 0, Months, Quarters };
enum class GroupBy : int { None = 0, Category, Account, Payee, Month, Week };
enum class SortBy : int { Date = 0, Amount, Payee, Account, Category };
const char* compareModeLabel(CompareMode m, bool asOf);  // "Previous period" / "Same period last year" / "A year earlier"
const char* columnModeLabel(ColumnMode m);
const char* groupByLabel(GroupBy g);
const char* sortByLabel(SortBy s);

struct ReportSpec {
    ReportKind kind = ReportKind::IncomeStatement;
    PeriodPreset period = PeriodPreset::YearToDate;
    Date from, to;                     // Custom
    CompareMode compare = CompareMode::None;
    Date compareDate;                  // balance sheet: CustomDate
    ColumnMode columns = ColumnMode::Total;
    int depth = 0;                     // account levels shown (0 = all)
    bool showZero = false;
    std::vector<Id> accounts;          // cash flow, average balance, transaction report (empty = default set)
    std::vector<Id> categories;        // transaction report (subcategories included)
    std::vector<std::string> payees;   // transaction report (any of them, case-insensitive)
    std::optional<Money> amountMin, amountMax;  // transaction report, on |amount|
    std::string text;                  // transaction report: in payee, memo or number
    bool uncleared = false, cleared = false, reconciled = false;  // none = any
    GroupBy groupBy = GroupBy::None;
    bool subtotals = true;
    SortBy sortBy = SortBy::Date;
    bool sortDesc = false;
    bool runningTotal = false;
    bool showSplits = false;
    Id budgetId = kNoId;               // budget vs actual (kNoId = the default budget)
    bool operator==(const ReportSpec&) const = default;
};

ReportSpec defaultReportSpec(ReportKind k);
// The inclusive period of a spec on `today` (AllDates: the book's first transaction .. today).
std::pair<Date, Date> resolvePeriod(const Ledger& l, const ReportSpec& s, Date today);
// The comparison period / date ({} when compare is None).
std::optional<std::pair<Date, Date>> comparePeriod(const ReportSpec& s, Date from, Date to);
// "Jan 1 – Sep 30, 2026", "September 2026", "Jan – Sep 2026", "As of Sep 30, 2026"
std::string periodText(Date from, Date to);
std::string asOfText(Date d);

std::string serializeReportSpec(const ReportSpec& s);
std::optional<ReportSpec> parseReportSpec(const std::string& text);

// ---------------------------------------------------------------- table model

enum class CellKind : int { Empty = 0, Text, Money, Percent, Shares, Price, Date };
enum class RowKind : int {
    Section = 0,  // a heading ("Income", "Sep 2026")
    Group,        // a parent account with its subtotal; its children follow (depth + 1)
    Detail,       // an ordinary line
    Split,        // a split shown under a transaction (transaction report, journal)
    Subtotal,     // "Total Food", "Total for Sep 2026"
    Total,        // grand totals ("Net income", "Total assets")
    Check,        // an identity check line ("Assets = Liabilities + Equity")
    Note,         // a muted explanation
};

struct ReportCell {
    CellKind kind = CellKind::Empty;
    Money money;
    double pct = 0;      // Percent: 12.5 = 12.5 %
    bool na = false;     // Percent: not meaningful (division by zero) -> shown as a dash / "new"
    int64_t qty = 0;     // Shares (1/10000) / Price (1/10000 dollar)
    Date date;
    std::string text;
    int drill = -1;      // index into ReportTable::drills, -1 = none
    bool good = false, bad = false;  // emphasis (gain / loss, under / over budget)
};

struct ReportRow {
    RowKind kind = RowKind::Detail;
    int depth = 0;
    Id accountId = kNoId;
    Id txnId = kNoId;
    int parent = -1;              // Group row this row sits under (for collapsing), -1 none
    bool hasChildren = false;     // Group rows: children follow
    std::vector<ReportCell> cells;  // one per column
};

struct ReportColumn {
    std::string title;
    CellKind kind = CellKind::Text;
    std::string band;    // header band spanning adjacent columns with the same band ("September 2026")
    int minChars = 0;    // width hint in characters
    bool wide = false;   // takes the remaining width (labels, payees, memos)
};

struct Drill {
    std::string title;          // "Groceries, Jan 1 – Sep 30, 2026"
    std::vector<Id> accounts;   // splits in these accounts (already expanded to descendants) ...
    Date from, to;              // ... dated from..to (inclusive)
    bool negate = false;        // shown with the sign flipped (income, liabilities, equity)
    std::vector<Id> splits;     // or exactly these splits (when not empty)
    std::string note;           // e.g. "Market value 24,270.90; these transactions add up to the cost basis."
};

struct ReportKpi {
    std::string label;
    Money value;
    std::string sub;
    int tone = 0;    // 0 plain, 1 good, -1 bad
    int drill = -1;
};

struct ReportChart {
    enum Kind { None = 0, Bars, Donut, Line } kind = None;
    std::vector<std::string> labels;          // x labels (bars / line) or slices (donut)
    std::vector<std::string> series;          // series names
    std::vector<std::vector<Money>> values;   // [series][label]
    std::vector<int> drills;                  // [series * labels.size() + label] -> drill (or -1)
};

struct ReportTable {
    ReportKind kind = ReportKind::IncomeStatement;
    std::string title;      // "Income statement"
    std::string period;     // "Jan 1 – Sep 30, 2026" / "As of Sep 30, 2026"
    std::string subtitle;   // "Compared with Jan 1 – Sep 30, 2025"
    std::vector<ReportColumn> columns;
    std::vector<ReportRow> rows;
    std::vector<Drill> drills;
    std::vector<ReportKpi> kpis;
    ReportChart chart;
    std::vector<std::string> notes;   // shown under the table
    bool balanced = true;             // identity checks held (balance sheet, trial balance, journal)
    int detailRows = 0;               // transactions listed (transaction report, journal)
};

ReportTable buildReport(const Ledger& l, const ReportSpec& spec, Date today);

struct DrillLine {
    Id txnId = kNoId;
    Id splitId = kNoId;
    Date date;
    std::string num, payee, account, other, memo;
    Money amount;   // in the drill's sign
};
std::vector<DrillLine> drillDown(const Ledger& l, const Drill& d);

// Headline figures for Reports home tiles (cheap: one pass over the book).
struct ReportHeadlines {
    Date from, to;                     // year to date
    Money income, expense, net;        // year to date
    Money netWorth;                    // at market, on `to`
    Money assets, liabilities;
    Money portfolioValue, unrealized, realizedYtd;
    Money cashIn, cashOut;             // bank, cash and card accounts, year to date
    int transactions = 0;              // year to date
    std::vector<Money> incomeByMonth, expenseByMonth, netWorthByMonth;  // Jan .. to's month
    std::vector<std::pair<std::string, Money>> topExpenses;            // top-level groups, largest first
    Money budgetMonth, actualMonth;    // the default budget, to's month
};
ReportHeadlines reportHeadlines(const Ledger& l, Date today);

// ---------------------------------------------------------------- saved reports

struct SavedReport {
    Id id = kNoId;
    std::string name;
    ReportSpec spec;
    int sortOrder = 0;
    int created = 0;   // yyyymmdd
};
std::vector<SavedReport> savedReports(const Ledger& l);  // in sort order, then name
std::optional<SavedReport> savedReport(const Ledger& l, Id id);
std::optional<SavedReport> findSavedReport(const Ledger& l, const std::string& name);  // case-insensitive
// "" when the name can be used (for report `except` when renaming), else why not.
std::string validateReportName(const Ledger& l, const std::string& name, Id except = kNoId);
// `base` when free, else "base 2", "base 3", ...
std::string suggestReportName(const Ledger& l, const std::string& base);
// Direct storage (the commands below wrap these). insertReport keeps r.id when set.
Id insertReport(Ledger& l, const SavedReport& r);
void updateReport(Ledger& l, const SavedReport& r);
void removeReport(Ledger& l, Id id);

// Undoable. makeSaveReport reports the new id through `createdId` once applied.
std::unique_ptr<Command> makeSaveReport(std::string name, ReportSpec spec, std::shared_ptr<Id> createdId = nullptr, int created = 0);
std::unique_ptr<Command> makeUpdateReport(SavedReport before, SavedReport after);  // rename and/or new options
std::unique_ptr<Command> makeDeleteReport(SavedReport r);

}  // namespace tf
