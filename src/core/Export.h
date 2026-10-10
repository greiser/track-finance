// Export: one printable / exportable table model (TableDoc) built from whatever the user is looking
// at (a report, a register, find results, holdings, a budget month, the account list), and the
// writers that turn it into files: CSV (UTF-8, optional BOM, formatted or raw numbers), HTML
// (standalone, styled like the app) and, through PrintLayout.h, paginated PDF and print pages.
//
// Whole-book exports live here too: every split of every transaction as CSV (one row per split,
// with the account's full path) and the account list as CSV. QIF is in QifExport.h.
//
// Numbers. A cell keeps its display text ("1,234.56", "12.5%", "09/30/2026") and a raw value
// ("1234.56", "12.5", "2026-09-30") for spreadsheets; CsvOptions::rawNumbers picks the raw one.
// Money text uses an ASCII hyphen for minus so every program reads it back.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "Budget.h"
#include "Find.h"
#include "Invest.h"
#include "Ledger.h"
#include "Reports.h"

namespace tf {

enum class DocAlign { Left = 0, Right, Center };

struct DocColumn {
    std::string title;
    std::string band;        // header band over adjacent columns ("September 2026")
    DocAlign align = DocAlign::Left;
    bool numeric = false;    // money / percent / shares: right aligned, tabular
    int minChars = 0;        // width hint
    bool wide = false;       // takes the remaining width (labels, payees, memos)
    bool csvOnly = false;    // in files only (e.g. a signed Amount next to Payment / Deposit)
    bool printOnly = false;  // on paper only
};

enum class DocRowKind { Section = 0, Group, Detail, Split, Subtotal, Total, Check, Note };

struct DocCell {
    std::string text;  // as shown
    std::string raw;   // machine value ("" = same as text)
    int tone = 0;      // 1 good (green), -1 bad (red)
};

struct DocRow {
    DocRowKind kind = DocRowKind::Detail;
    int depth = 0;
    std::vector<DocCell> cells;  // one per column
};

struct DocKpi {
    std::string label, value, sub;
    int tone = 0;
};

struct TableDoc {
    std::string book;      // book name shown in the header ("fixture")
    std::string title;     // "Income statement", "Checking register"
    std::string period;    // "Jan 1 – Sep 30, 2026"
    std::string subtitle;  // "Compared with ...", "491 transactions"
    std::string fileStem;  // default file name without extension
    std::vector<DocColumn> columns;
    std::vector<DocRow> rows;
    std::vector<DocKpi> kpis;
    std::vector<std::string> notes;
    bool hasSplitRows = false;  // Split rows exist (exports may leave them out)
    bool landscapeHint = false; // many columns: landscape reads better
    int rowCount(DocRowKind k) const;
};

// The book's display name: the file name without folder and extension ("fixture").
std::string bookDisplayName(const Ledger& l);
// A file-name-safe version of s (no \ / : * ? " < > |, trimmed).
std::string safeFileStem(std::string s);

// ---- builders ----
TableDoc docFromReport(const Ledger& l, const ReportTable& t);
// The register of one account, oldest first, with the running balance. Split transactions get
// their lines as Split rows under them.
TableDoc docFromRegister(const Ledger& l, Id account);
TableDoc docFromFind(const Ledger& l, const FindResult& r, const std::string& what);
TableDoc docFromPortfolio(const Ledger& l, const Portfolio& p, Date asOf);
TableDoc docFromBudget(const Ledger& l, const BudgetMonth& m, const std::string& budgetName);
TableDoc docAccountList(const Ledger& l, Date asOf);

// ---- CSV ----
struct CsvOptions {
    char delimiter = ',';
    bool bom = true;           // UTF-8 byte order mark (Excel opens UTF-8 correctly with it)
    bool rawNumbers = false;   // 1234.56 / -1234.56 / 2026-09-30 instead of the formatted text
    bool splitRows = true;     // include Split rows
    bool header = true;
    bool indent = true;        // formatted: indent labels by depth (two spaces per level)
    // Text from the book (payees, memos, names) that a spreadsheet would run as a formula (it
    // starts with = + - @ tab or CR, also after spaces) gets a leading ' so it shows as text.
    // Numbers, dates and amounts are never changed. On by default: the CSV is meant for spreadsheets.
    bool neutralizeFormulas = true;
};
// The text cell as a spreadsheet must read it: a leading ' when it would start a formula.
std::string csvSafeText(const std::string& s);
// One field, quoted when it holds the delimiter, a quote, a line break or edge spaces; quotes doubled.
std::string csvField(std::string_view s, char delimiter = ',');
std::string toCsv(const TableDoc& d, const CsvOptions& o = {});
std::string toHtml(const TableDoc& d);

// Whole book: one row per split, every transaction, oldest first.
// Columns: Date, Transaction ID, Num, Payee, Notes, Account, Account type, Amount, Memo, Status,
// Reconciled on, Shares.
std::string bookSplitsCsv(const Ledger& l, const CsvOptions& o = {});
int bookSplitRowCount(const Ledger& l);
// Account list: Account, Name, Type, Kind, Description, Balance, Closed, Placeholder.
std::string accountListCsv(const Ledger& l, const CsvOptions& o = {});

// Writes bytes to a file (binary). Throws std::runtime_error on failure.
std::string writeFile(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect = {});  // returns writeFileSafely's note

}  // namespace tf
