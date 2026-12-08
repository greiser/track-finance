// CSV / delimited-text bank export import.
//
//   bytes --detect()--> Detection (a complete Mapping guessed from the file, how sure it is)
//   bytes + Mapping --parse()--> Parsed (every row with its parsed values and per-cell errors)
//   Parsed --toStatement()--> OfxStatement (rows as bank items with stable synthetic ids)
//   OfxStatement --planCsvImport()--> OfxPlan, applied with applyOfxImport() like an OFX file.
//
// Detection covers: encoding (UTF-8, UTF-8 with BOM, UTF-16 with BOM, else Windows-1252),
// delimiter (, ; tab |), quote character, junk lines before the table and after it, the header
// row, what each column holds (by header name in English, German, French, Dutch, Spanish and
// Italian, then by content), date order (MDY / DMY / YMD with / - . or no separator, 2-digit
// years, month names), number style (1,234.56 or 1.234,56) and negative styles (-12.34,
// (12.34), 12.34-, 12.34 DR, a CR/DR column, separate debit and credit columns). A running
// balance column is used to check every row and, when the amounts are the wrong way round, to
// flip them.
//
// Mapping profiles: the mapping that worked for a file is stored in the book under the file's
// header signature, so the next file in the same format imports with no mapping at all.
//
// Brokerage activity exports (Fidelity, Schwab, Vanguard, E*TRADE "History" CSVs) are read with a
// second set of roles (Mapping::investment): Date, Action, Symbol, Security name, Quantity, Price,
// Commission, Fees and Amount. Each row's action text is classified (classifyAction) into a buy,
// sale, dividend, reinvestment, interest, fee, transfer or shares in / out; a row whose action is
// unknown is left out with the reason, never guessed. A reinvestment row and the dividend row it
// reinvests become one reinvestment. toInvStatement() turns the rows into an InvStatement with
// stable synthetic FITIDs, planned and applied like an OFX investment statement (InvImport.h).
// Such a mapping is stored under its own signature ("inv:..."), apart from the bank one.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "InvImport.h"
#include "Ledger.h"
#include "OfxImport.h"

namespace tf::csv {

// ---------------------------------------------------------------- text
enum class Encoding { Utf8, Utf8Bom, Utf16LE, Utf16BE, Windows1252 };
const char* encodingLabel(Encoding e);  // "UTF-8", "UTF-8 (BOM)", "Windows-1252", ...
Encoding detectEncoding(std::string_view bytes);
// To UTF-8 (BOM removed). Windows-1252 maps 0x80-0x9F through the code page (0x80 = euro sign).
std::string decode(std::string_view bytes, Encoding e);
// Imported text made safe to show: invalid UTF-8 becomes U+FFFD; control characters (other than
// tab, CR and LF), and the invisible direction and zero-width marks that can make a payee read
// as another (U+202E and friends), are removed; line and paragraph separators become spaces.
std::string cleanText(std::string_view utf8);
// An OFX / QFX file's text as clean UTF-8: decoded from Windows-1252 when its header says so
// (CHARSET:1252, an ISO-8859 or windows-1252 XML encoding) or when it is not valid UTF-8.
std::string ofxText(std::string_view raw);

struct Record {
    std::vector<std::string> fields;
    int line = 0;  // 1-based line in the file where the record starts
};
// RFC 4180 with the usual bank quirks: quoted fields may hold the delimiter, doubled quotes and
// line breaks; CR, LF and CRLF all end a record; whitespace around a quoted field is dropped.
// Blank lines are skipped.
std::vector<Record> parseRecords(std::string_view text, char delimiter, char quote = '"');
char detectDelimiter(std::string_view text);  // ',', ';', '\t' or '|'
char detectQuote(std::string_view text, char delimiter);  // '"' or '\''

// ---------------------------------------------------------------- values
enum class DateOrder { MDY, DMY, YMD };
const char* dateOrderLabel(DateOrder o);  // "Month Day Year"
// One date in the given field order. Accepts / - . space or no separator, 2- or 4-digit years
// (00-69 -> 20xx), month names or abbreviations in any position ("05-Jan-2026", "Jan 5, 2026"),
// and a trailing time ("2026-01-05 13:45", "1/5/2026 12:00:00 AM", ISO "T"). Strict otherwise:
// "Total" or "01.09.2026 - 30.09.2026" are not dates.
std::optional<Date> parseDate(std::string_view s, DateOrder o);
// How the dates in a column are written, as a pattern: "MM/DD/YYYY", "DD.MM.YYYY", "YYYY-MM-DD",
// "DD-Mon-YYYY", "M/D/YY". `order` decides the field names for numeric dates.
std::string datePattern(const std::vector<std::string>& samples, DateOrder o);

struct DateGuess {
    DateOrder order = DateOrder::MDY;
    int parsed = 0;           // non-empty values that parse with `order`
    int total = 0;            // non-empty values
    bool ambiguous = false;   // another order also parses every value (every day <= 12)
};
DateGuess detectDateOrder(const std::vector<std::string>& values);

enum class NumberStyle { DotDecimal, CommaDecimal };  // 1,234.56 | 1.234,56
const char* numberStyleLabel(NumberStyle s);          // "1,234.56"
// Amount text to money: thousands separators (, . ' space), currency symbols and codes, signs
// before or after, parentheses, a CR (+) or DR (-) suffix, the Unicode minus. nullopt when the
// text is not a number; blank text is nullopt too (check blank separately).
std::optional<Money> parseAmount(std::string_view s, NumberStyle style);
NumberStyle detectNumberStyle(const std::vector<std::string>& values);
// "CR"/"credit"/"C" -> +1, "DR"/"debit"/"D" -> -1, else 0.
int creditDebitSign(std::string_view s);

// ---------------------------------------------------------------- mapping
// Bank roles first, then the brokerage ones (Date, Amount, Memo and Ignore serve both).
enum class Role {
    Ignore, Date, Payee, Amount, Debit, Credit, Memo, Category, CheckNum, Balance, DrCr,
    Action, Symbol, Security, Quantity, Price, Commission, Fees,
};
constexpr int kRoleCount = 18;
const char* roleLabel(Role r);  // "Date", "Payee / description", "Amount (signed)", ...
const char* roleShort(Role r);  // "Date", "Payee", "Amount", ...
// The roles a column can take, in menu order: a bank export's, or a brokerage export's.
const std::vector<Role>& rolesFor(bool investment);

struct Mapping {
    Encoding encoding = Encoding::Utf8;
    char delimiter = ',';
    char quote = '"';
    int skipLeading = 0;      // records before the table (the header row, if any, comes next)
    int skipTrailing = 0;     // records after the table
    bool header = true;       // the first table record names the columns
    DateOrder dateOrder = DateOrder::MDY;
    NumberStyle numbers = NumberStyle::DotDecimal;
    bool flipSign = false;    // amounts are from the other side (a card company's "charges positive")
    bool investment = false;  // a brokerage export: the brokerage roles (rolesFor(true))
    std::vector<Role> roles;  // one per column

    // Stored in a profile as "key=value;..." text; unknown keys are ignored when read back.
    std::string serialize() const;
    static std::optional<Mapping> deserialize(const std::string& s);
    bool operator==(const Mapping&) const = default;
};

// What a mapping must have before it can import: a date, an amount (or a debit or credit
// column) and a payee. Empty when complete, else a plain sentence of what is missing.
// A brokerage mapping needs a date and an action column (or, for the cash only, an amount).
std::string missingRoles(const Mapping& m);
// A brokerage mapping with an Action column: rows import as trades, income and transfers. A
// brokerage mapping without one imports each row's amount into the account's cash only.
bool tradesMapped(const Mapping& m);

struct Detection {
    Mapping mapping;
    std::vector<std::string> headers;  // column names (the header row, or "Column 1", ...)
    std::string signature;             // profile key
    std::string formatName;            // a known bank format ("Chase checking"), else ""
    bool confident = false;            // header names matched, dates unambiguous, no row errors
    bool dateAmbiguous = false;
    bool flipFromBalance = false;      // the balance column showed the amounts the wrong way round
    bool brokerage = false;            // the header reads like a brokerage activity export
    std::vector<std::string> notes;    // why it is not confident, in plain words
};
// Text settings the user fixed on the mapping screen; detection works out the rest under them.
struct TextOverrides {
    std::optional<Encoding> encoding;
    std::optional<char> delimiter;
    std::optional<int> skipLeading, skipTrailing;
    std::optional<bool> header;
    // read with the brokerage roles (true) or the bank ones (false); unset: brokerage when the
    // header reads like a brokerage export (Detection::brokerage)
    std::optional<bool> investment;
};
Detection detect(std::string_view bytes, const TextOverrides& fixed = {});

// Header signature: what identifies a bank's file format, independent of its rows. Normalized
// header names joined with '|' (plus the delimiter); a file without a header row is keyed on its
// column count and the kind of value in each column.
std::string signatureOf(const std::vector<Record>& table, bool header, char delimiter);

// What a brokerage row's action text means. qtySign / amountSign (-1, 0, +1) are the row's own
// quantity and amount: they say which way a transfer goes, and whether a "reinvest" row is the
// share purchase (it has shares) or the dividend paid out to be reinvested (it has none).
struct ActionClass {
    std::optional<InvAction> action;  // nullopt: the row is not imported (`reason` says why)
    std::string incomeKind;           // Dividend / Reinvest: "DIV", "CGLONG", "CGSHORT"; Interest: "INTEREST"
    std::string reason;
};
// Words, not positions: "YOU BOUGHT APPLE INC (AAPL)", "Buy", "Sell", "REINVESTMENT", "Reinvest
// Shares", "DIVIDEND RECEIVED", "Qualified Dividend", "Capital gain (LT)", "INTEREST EARNED", "Fee",
// "Margin Interest", "Foreign Tax Paid", "Journal", "MoneyLink Transfer", "Funds Received",
// "Electronic Funds Transfer Received", "Qty Added", "Shares In", ... The earliest action word in
// the text wins, so a fund named "... Dividend Growth" bought with "YOU BOUGHT" is a buy.
ActionClass classifyAction(std::string_view text, int qtySign, int amountSign);

// ---------------------------------------------------------------- parse with a mapping
struct CellError {
    int column = -1;      // -1: the row as a whole
    std::string message;  // "Not a date in Month Day Year order", ...
};
struct Row {
    int line = 0;                  // source line
    std::vector<std::string> raw;  // fields as in the file
    Date date;
    Money amount;                  // signed, after debit/credit, CR/DR and flip
    std::string payee, memo, category, num;
    std::optional<Money> balance;
    bool balanceChecked = false, balanceOk = true;  // agrees with the previous row's balance + amount
    // brokerage mapping with an Action column (amount above: the row's effect on the cash)
    std::string action;            // the action text as in the file
    std::optional<InvAction> inv;  // what the row imports as (ok rows)
    std::string incomeKind;        // ActionClass::incomeKind
    std::string symbol, security;  // ticker (upper case) and the security's name
    int64_t qty = 0, price = 0;    // shares and price per share, positive (kQtyScale / kPriceScale)
    Money commission;              // commission + fees, positive
    Money value;                   // the amount as a positive figure (else shares x price, +/- the commission)
    bool hasAmount = false;        // the file gives the amount (else worked out from shares x price)
    int pairedWith = -1;           // a reinvestment and the dividend row it reinvests (index in Parsed::rows)
    std::string note;              // how the row was read, when not plain ("no dividend row to pair: a buy")
    std::vector<CellError> errors;
    bool ok() const { return errors.empty(); }
    bool cellError(int col) const {
        for (auto& e : errors)
            if (e.column == col) return true;
        return false;
    }
};
struct Parsed {
    Mapping mapping;
    std::vector<std::string> headers;
    int columns = 0;
    std::vector<Record> skippedLeading, skippedTrailing;
    int headerLine = 0;            // source line of the header row (0: none)
    std::vector<Row> rows;
    int okRows = 0, errorRows = 0;
    Money deposits, withdrawals;   // ok rows
    Date first, last;              // ok rows
    bool newestFirst = false;      // the file lists the newest row first
    // balance column
    bool hasBalance = false;
    int balanceChecked = 0, balanceMismatches = 0;
    std::optional<Money> closingBalance;  // on the newest row
    Date closingDate;
    std::string missing;           // missingRoles()
    // brokerage rows (ok ones): buys (with reinvestments), sales, income received (dividends and
    // interest, reinvested or not)
    int buys = 0, sells = 0;
    Money income;
};
Parsed parse(std::string_view bytes, const Mapping& m);

// Bank items for planning. Each ok row gets a stable id "csv:<hash>" of its date, amount,
// description and occurrence (the 2nd identical coffee on a day is a different item), so a
// re-import of the same rows is recognised exactly. The closing balance is used only when the
// balance column agrees on every row.
OfxStatement toStatement(const Parsed& p);

// A brokerage mapping's rows as an investment statement (tradesMapped): one item per ok row, a
// reinvestment and its dividend row as one item. Each gets a stable id "csv:<hash>" of its date,
// action, security, shares and amount and its occurrence, so a re-import is recognised exactly.
// The rows left out are named in the notes, with their line, action text and reason.
InvStatement toInvStatement(const Parsed& p);

// Duplicate matching against the register of `accountId`:
//   1. a split already carrying the row's id -> Duplicate (imported before)
//   2. an existing split with the same amount, dated within matchWindowDays, with a similar
//      payee (or within 2 days, or the same check number): if it came from the bank already
//      (it has a bank id) or is reconciled -> Duplicate; otherwise -> Match (cleared, id stamped).
//      Opening balances never match.
//   3. else New, with the payee cleaned up and a category learned from history, else the file's
//      category column (an existing category of that name, else created on import), else a
//      category whose name matches the description.
OfxPlan planCsvImport(const Ledger& ledger, Id accountId, const OfxStatement& st, const OfxImportOptions& opt = {});
// A new payee from bank text: "KROGER #1234" -> "Kroger"; text that is not all capitals is kept as
// written ("Transfer from Checking").
std::string tidyPayee(const std::string& raw);

// ---------------------------------------------------------------- profiles
struct Profile {
    Id id = kNoId;
    std::string name;
    std::string signature;
    Mapping mapping;
    Id accountId = kNoId;
    int64_t lastUsed = 0;   // ordinal; larger = more recent
    int useCount = 0;
};
std::vector<Profile> profiles(const Ledger& l);  // most recently used first
std::optional<Profile> profileBySignature(const Ledger& l, const std::string& signature);
std::optional<Profile> profileById(const Ledger& l, Id id);
// Inserts or updates the profile for p.signature (keeping its id and name when it exists and
// p.name is empty); bumps use. Returns the id.
Id saveProfile(Ledger& l, const Profile& p);
// Plain-language problem with a new name, or "" when fine (empty, duplicate).
std::string checkProfileName(const Ledger& l, const std::string& name, Id self);
void renameProfile(Ledger& l, Id id, const std::string& name);
void deleteProfile(Ledger& l, Id id);

// The name a new profile gets: the known format's name when it fits the account the rows go to
// ("Chase checking" into a bank account), the bank and the account when it does not (a "Chase
// credit card" layout imported into Checking is "Chase Checking"), else the file name.
std::string suggestProfileName(const std::string& formatName, const std::string& fileStem, const Account* target);

// Applies a stored profile to a freshly detected file: roles, date order, number style, flip and
// the header flag come from the profile; text settings (encoding, delimiter, junk lines) stay as
// detected, since they can differ between two exports of the same format.
Mapping overlayProfile(const Mapping& detected, const Mapping& profile);

}  // namespace tf::csv
