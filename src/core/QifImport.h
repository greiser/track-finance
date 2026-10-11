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
#include "OfxImport.h"

namespace tf {

// QIF text: one rule for both directions, so this app never sees different records than Quicken,
// GnuCash or a spreadsheet would.
//  - Lines end only at LF. CR LF and a lone CR are first normalized to LF (qifLines).
//  - Inside a value, every character any reader could take for a line or record break or a
//    terminator is a space (qifValue): every C0 control except tab (NUL, CR, LF, VT, FF, 0x1A EOF,
//    ...), DEL, every C1 control U+0080-U+009F (NEL U+0085 among them), U+2028 and U+2029. A CR LF
//    pair is one space. Bytes that are not well-formed UTF-8 are read as Windows-1252 (Quicken's
//    encoding), so a raw 0x85 is "\u2026", never NEL, and the result is always well-formed UTF-8.
// The exporter passes every value through qifValue and the whole output through qifLines; the
// importer reads only qifLines, whose lines have been through qifValue. A value can therefore
// never end a record, start a header or hide a control character.
std::string qifValue(const std::string& s);
std::vector<std::string> qifLines(const std::string& text);  // split at LF; each line through qifValue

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

// A QIF that is one register's statement (one !Type:Bank / Cash / CCard / Oth A / Oth L section,
// no !Account blocks, category lists or split lines) as bank items, so it is reviewed and matched
// like an OFX or CSV file into an account the user picks. Each record gets a stable id
// ("qif:<hash>" of its date, amount, payee and check number, and its occurrence), so importing the
// same file again is recognised. CCard amounts keep QIF's sign (a charge is negative: more owed).
// nullopt for anything else (a whole book), which importQifText imports as before.
std::optional<OfxStatement> qifAsStatement(const std::string& text);

}  // namespace tf
