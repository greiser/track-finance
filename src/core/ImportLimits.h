// Limits for files from outside: anyone can hand a user an OFX, QIF or CSV file, so every import
// path (bank and card OFX, investment OFX, the QIF statement, investment and whole-book paths, CSV,
// the budget CSV) reads through these, and none is left without them:
//   - the file's size (readImportFile), its transactions (checkImportItemCount) and every other
//     record that costs memory or an account (checkImportRecordCount),
//   - one line or value (checkImportLine), splits on one transaction, columns of one CSV row,
//     statements and elements of one OFX file, securities, accounts and categories one file names,
//   - every amount, share quantity and price (importAmount / importQty / importPrice): a value that
//     can't be read ("1E5", "12.3.4", overflow) or is beyond any real statement is never taken as
//     0.00, it is reported (ImportSkips phrases the notes the same way everywhere).
// Refusals throw std::runtime_error with a plain sentence for the user; nothing is written then.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Money.h"

namespace tf {

// A bank, card or brokerage export is kilobytes; a whole-book QIF a few megabytes.
constexpr size_t kMaxImportBytes = 64u << 20;
// Transactions (statement items, CSV rows, QIF records) one file may hold.
constexpr size_t kMaxImportItems = 200000;
// Records of any kind (transactions, accounts, categories, securities, budget rows) one file may
// hold: the transactions plus room for the lists around them.
constexpr size_t kMaxImportRecords = kMaxImportItems + 50000;
// The largest amount one imported item may carry: 100 billion (in cents). At most kMaxImportItems
// of them sum to far less than Money's range, so no statement total or balance can overflow.
constexpr int64_t kMaxImportCents = 10'000'000'000'000LL;
// A billion shares, and ten million a share (both in 1/10000, Invest.h's kQtyScale / kPriceScale).
constexpr int64_t kMaxImportQty = 1'000'000'000LL * 10000;
constexpr int64_t kMaxImportPrice = 10'000'000LL * 10000;
// One QIF or CSV line (a CSV row with its quoted line breaks), or one OFX value.
constexpr size_t kMaxImportLineBytes = 64u << 10;
// Split lines on one QIF transaction (Quicken allows 250).
constexpr size_t kMaxImportSplits = 1000;
// Columns of one CSV row.
constexpr size_t kMaxImportColumns = 256;
// Statements in one OFX file, and elements (tags) in it: counted before anything is built
// (checkImportElements), as a real statement has a dozen tags a transaction.
constexpr size_t kMaxImportStatements = 100;
constexpr size_t kMaxImportElements = 3'000'000;
// Securities one investment file names, and accounts and categories one QIF may create (each is an
// account in the book), and the levels of one name ("Expenses:Car:Fuel" has 3).
constexpr size_t kMaxImportSecurities = 10000;
constexpr size_t kMaxImportAccounts = 5000;
constexpr size_t kMaxImportDepth = 10;

// Reads a file to import; throws std::runtime_error with a plain message when it can't be opened
// or is larger than kMaxImportBytes.
std::string readImportFile(const std::string& path);
// Throws std::runtime_error when a file holds more than kMaxImportItems transactions.
void checkImportItemCount(size_t n);
// Throws when a file holds more than kMaxImportRecords records of any kind.
void checkImportRecordCount(size_t n);
// Throws when line `lineNo` (1-based; 0: a value, not a line) is longer than kMaxImportLineBytes.
void checkImportLine(size_t bytes, size_t lineNo);
// Throws when an OFX text holds more than kMaxImportElements tags ("<"), before any is parsed.
void checkImportElements(std::string_view text);
// Throws `what` ("statements", "securities", ...) when n is more than max.
void checkImportCount(size_t n, size_t max, const char* what);

// What an amount, a quantity or a price in a file says.
enum class ImportValue {
    Ok,
    Missing,     // empty: the file gives none
    Unreadable,  // not a number this app reads: "1E5", "12.3.4", "abc", or beyond int64
    TooLarge,    // a number beyond any real statement (kMaxImportCents / kMaxImportQty / kMaxImportPrice)
};
struct ImportAmount {
    ImportValue status = ImportValue::Missing;
    Money value;  // Ok only
    bool ok() const { return status == ImportValue::Ok; }
};
struct ImportFixed {
    ImportValue status = ImportValue::Missing;
    int64_t value = 0;  // Ok only (signed, in 1/10000)
    bool ok() const { return status == ImportValue::Ok; }
};
// Money::parse with the bounds.
ImportAmount importAmount(std::string_view text);
// The bounds for an amount a parser read its own way (CSV number styles): nullopt is Unreadable.
ImportAmount importAmount(std::string_view text, const std::optional<Money>& parsed);
bool importableCents(Money m);  // within +-kMaxImportCents
// parseQty / parsePrice with the bounds (the magnitude: a negative within bounds is Ok).
ImportFixed importQty(std::string_view text);
ImportFixed importPrice(std::string_view text);

// The things a file holds that an import skips, counted by reason, phrased once for every path:
// "Skipped 2 transactions: the amount can't be read."
class ImportSkips {
public:
    void add(const std::string& reason, size_t n = 1);
    void amount(ImportValue v);  // "the amount can't be read" / "the amount is too large"
    size_t total() const;
    // in the order first added
    std::vector<std::string> notes(const char* noun = "transaction") const;

private:
    std::vector<std::pair<std::string, size_t>> counts_;
};

}  // namespace tf
