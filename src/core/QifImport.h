// QIF import (Quicken Interchange Format), multi-account.
//
// Handles: !Account blocks (switch current account), !Type:Cat category lists (I/E),
// !Type:Bank/Cash/CCard/Oth A/Oth L registers, splits (S/E/$), transfers "[Account]",
// opening-balance records (payee "Opening Balance" with L[self]), cleared flags (X/R => reconciled,
// * / c => cleared), check numbers, classes ("Cat/Class" -> class ignored).
// Two-sided transfers (exported on both accounts, as Quicken does) are paired so each
// transfer is stored once.
//
// Account placement: Bank/Cash/Oth A -> "Assets:<name>", CCard/Oth L -> "Liabilities:<name>",
// categories -> "Income:<cat>" / "Expenses:<cat>", opening balances -> "Equity:Opening Balances".
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

// The characters a QIF reader may treat as a line break: LF, CR (alone or before LF), VT, FF,
// NUL, U+0085, U+2028 and U+2029. One definition for both directions: the exporter writes none of
// them inside a value (qifValue), and the importer splits lines on exactly these (qifLines).
std::vector<std::string> qifLines(const std::string& text);
std::string qifValue(const std::string& s);  // every break character replaced by a space

struct QifImportOptions {
    std::string defaultAccountName = "Imported";  // used if records appear before any !Account
    std::string defaultAccountType = "Bank";
};

struct QifImportResult {
    int recordsRead = 0;          // transaction records in the file
    int transactionsCreated = 0;  // after transfer pairing
    int transfersPaired = 0;      // mirror records skipped
    int accountsCreated = 0;
    int categoriesCreated = 0;
    std::vector<std::string> warnings;
};

// Imports into `ledger` inside a single DB transaction. Throws on I/O errors.
QifImportResult importQifFile(Ledger& ledger, const std::string& path, const QifImportOptions& opt = {});
QifImportResult importQifText(Ledger& ledger, const std::string& text, const QifImportOptions& opt = {});

}  // namespace tf
