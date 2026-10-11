// Investment statement import: OFX/QFX investment statements (INVSTMTRS, 1.x SGML and 2.x XML) and
// Quicken QIF investment registers (!Type:Invst with !Type:Security lists).
//
// Three phases, like the bank import (OfxImport.h), so the UI can show a review first:
//   parseOfxInvestments() / parseQifInvestments() -> InvStatement   (the file, nothing matched)
//   planInvImport()  -> InvPlan    (reads the book only: securities matched or proposed, every item
//                                   New / Duplicate / Match, the other account of transfers proposed)
//   applyInvImport() -> writes everything in one DbTxn (all or nothing).
//
// Matching, per item, against the investment account and its holdings:
//   1. Duplicate: a split carries the item's FITID (QIF items get a stable synthetic FITID).
//   2. Match (transfers only): a cash split of the same signed amount, without FITID, not reconciled,
//      dated within 5 days (e.g. the transfer was entered from the checking register): applying
//      stamps the FITID and marks it Cleared.
//   3. Duplicate: a register row with the same date, action, security, shares and amount (each row
//      used once).
//   4. New.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "Invest.h"
#include "OfxImport.h"

namespace tf {

struct InvSecurityInfo {
    std::string uniqueId;      // CUSIP (OFX UNIQUEID), "" for QIF
    std::string uniqueIdType;  // "CUSIP", ...
    std::string ticker;        // OFX TICKER / QIF S line
    std::string name;          // SECNAME / QIF N line
    SecurityType type = SecurityType::Stock;  // STOCKINFO->Stock, MFINFO->MutualFund, DEBTINFO->Bond, OPTINFO/OTHERINFO->Other
    int64_t price = 0;         // UNITPRICE if any (kPriceScale)
};

struct InvStmtItem {
    std::string fitid;         // OFX FITID; QIF: synthetic "qif:<16 hex>" (date|action|security|qty|amount|occurrence)
    Date date;                 // OFX DTTRADE (else DTSETTLE / DTPOSTED); QIF D
    InvAction action = InvAction::Buy;
    std::string secKey;        // key into InvStatement::securities; "" for cash-only
    int64_t qty = 0;           // shares, positive (kQtyScale)
    int64_t price = 0;         // per share (kPriceScale)
    Money commission;          // COMMISSION+FEES+TAXES+LOAD (QIF O)
    Money amount;              // Dividend/Interest/Fee/Transfer/Reinvest amount; AddShares/RemoveShares: cost basis if known
    Money total;               // the statement's signed effect on CASH (+ in, - out); 0 for share-only actions
    int64_t splitNum = 0, splitDen = 0;
    std::string incomeKind;    // INCOME/REINVEST: "DIV","INTEREST","CGLONG","CGSHORT","MISC"
    std::string transferAccount; // QIF L[...] account name for XIn/XOut/X variants (without brackets); OFX ""
    std::string name, memo;    // OFX NAME/MEMO; QIF P/M
    std::string rawType;       // what the file said: "BUYSTOCK","SELLMF","INCOME","INVBANKTRAN CREDIT","BuyX",...
    int group = -1;            // QIF X variants expand to two items with the same group number (else -1)
    std::string problem;       // what the file itself gets wrong (the total disagrees, negative income); "" when fine
};

struct InvStatement {
    std::string brokerId, acctId, currency;
    Date start, end, asOf;
    std::optional<Money> availCash;            // OFX INVBAL/AVAILCASH
    std::vector<InvSecurityInfo> securities;   // SECLIST / !Type:Security + any referenced by items but not listed
    std::vector<InvStmtItem> items;            // file order
    std::vector<std::string> notes;            // plain sentences for anything skipped
    const InvSecurityInfo* security(const std::string& key) const;
};

// The key an item's secKey refers to: OFX the UNIQUEID, QIF the security's name (or the Y text).
std::string invSecurityKey(const InvSecurityInfo& s);

// What kind of statements an OFX text holds (cheap scan of aggregate tags).
struct OfxKinds { bool bank = false, creditCard = false, investment = false; };
OfxKinds ofxKinds(const std::string& text);
// Throws std::runtime_error with a plain message when there is no INVSTMTRS.
std::vector<InvStatement> parseOfxInvestments(const std::string& text);
// True when the file's transaction sections are !Type:Invst (with optional !Account and !Type:Security
// lists) and none are bank/cash/ccard/oth.
bool qifIsInvestment(const std::string& text);
// acctId = the !Account N name if present.
InvStatement parseQifInvestments(const std::string& text);

enum class InvImportAction { New, Duplicate, Match };

// Matching a file's security to the book's never trusts the file to rename anything: an existing
// security is matched only by an exact identifier (the CUSIP remembered from an earlier import, else
// the ticker; a security's name only when the file gives neither, as a QIF does), and nothing the
// file says changes an existing security's symbol, name or CUSIP. When the CUSIP names one security
// and the ticker another, it is a conflict: shown in the review, never resolved by the import.
struct InvPlanSecurity {
    std::string key;           // InvStmtItem::secKey
    InvSecurityInfo info;
    Id securityId = kNoId;     // matched existing security
    std::string matchedBy;     // "ticker", "CUSIP", "name", "your choice" or "" (new)
    // when securityId == kNoId the import creates it with these (editable before applying):
    std::string symbol, name;
    SecurityType type = SecurityType::Stock;
    // Conflict (securityId stays kNoId and nothing is created until the user picks one of
    // `candidates` in the review; its rows can't be imported before): plain words for the review.
    std::string conflict;
    std::vector<Id> candidates;
};

struct InvPlanItem {
    InvStmtItem src;
    InvImportAction action = InvImportAction::New;
    bool include = true;
    Id matchedTxnId = kNoId;   // Duplicate / Match
    Id matchedSplitId = kNoId; // Match: the cash split stamped
    std::string matchedBy;     // "FITID", "same date, action, security, shares and amount", ...
    int security = -1;         // index into InvPlan::securities, -1 for cash-only
    Id otherAccountId = kNoId; // Transfer: the proposed other account; user-changeable
    std::string error;         // why it can't be applied as is, "" when fine; recompute via revalidateInvPlan
};

struct InvPlan {
    Id accountId = kNoId;
    InvStatement stmt;
    std::vector<InvPlanSecurity> securities;
    std::vector<InvPlanItem> items;
    int count(InvImportAction a) const;
};

// "" when `accountId` can take an investment statement (an investment account, or one of its
// holdings), else a plain explanation.
std::string invImportRefusal(const Ledger& l, Id accountId);
// Plans against investment account `accountId` (a holding resolves to its parent). Throws
// std::invalid_argument with invImportRefusal's text when it can't. Reads only.
InvPlan planInvImport(const Ledger& l, Id accountId, const InvStatement& st);
// Recomputes item.error for every included New item (e.g. after the user edited a security symbol
// or a transfer account); clears it on the others.
void revalidateInvPlan(const Ledger& l, InvPlan& plan);
// The user's pick in the review: an existing security for plan.securities[sec] (a conflict's
// candidate, or the security a new one's typed symbol names). "" when done, else why not.
std::string chooseInvSecurity(const Ledger& l, InvPlan& plan, int sec, Id securityId);

struct InvApplyResult { int added = 0, matched = 0, duplicates = 0, securitiesCreated = 0; };
// All or nothing in one DbTxn: creates the missing securities used by included New items, remembers
// "sec_uid:<type>:<uniqueId>" = security id in meta when no security is remembered for that id yet
// (an existing different mapping is never replaced), records every included New item (date order;
// on a day transfers in and acquisitions before disposals) and stamps its FITID (cash split, else
// the holding split) marked Cleared; Match items: FITID + Cleared on the matched split. Throws
// std::invalid_argument naming the item ("09/22/2026 Sell 12 AAPL: <reason>"); nothing is written then.
InvApplyResult applyInvImport(Ledger& l, const InvPlan& plan);

// "09/22/2026 Sell 12 AAPL", "09/15/2026 Dividend AAPL 3.90" (for messages and the review list).
std::string describeInvItem(const InvStmtItem& it, const std::string& symbol);

}  // namespace tf
