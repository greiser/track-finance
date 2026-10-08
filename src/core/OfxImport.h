// OFX/QFX bank & credit card statement import (OFX 1.x SGML and 2.x XML).
//
// Two-phase so the UI can preview: parseOfx() -> planOfxImport() -> applyOfxImport().
// Matching rules per statement item, against the target account:
//   1. Duplicate: a split in the account already carries this FITID -> skip.
//   2. Match: an existing, not yet reconciled split without FITID, same amount, date within +/- matchWindowDays
//      (using DTUSER and DTPOSTED), check number equal if both present. Best = check number match,
//      then smallest date distance. Each existing split matches at most one item.
//      Applying stamps the FITID and marks the split Cleared (if it was Uncleared).
//   3. New: create a transaction; counter-account guessed from the payee's history
//      (exact payee name, then fuzzy token match), else Expenses:Uncategorized. Marked Cleared.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

struct OfxTxn {
    std::string type;  // TRNTYPE
    Date posted;
    Date user;         // DTUSER (may be invalid)
    Money amount;
    std::string fitid;
    std::string checkNum;
    std::string name;
    std::string memo;
};

struct OfxStatement {
    std::string bankId;
    std::string acctId;
    std::string acctType;  // CHECKING / SAVINGS / CREDITCARD...
    bool creditCard = false;
    std::string currency;
    Date start, end;
    std::optional<Money> ledgerBalance;
    Date ledgerBalanceDate;
    std::vector<OfxTxn> txns;
};

std::vector<OfxStatement> parseOfxText(const std::string& text);

// The bank's own arithmetic for a statement: opening + deposits + withdrawals (negative) = closing.
// OFX carries only the closing LEDGERBAL, so the opening balance is implied from it and the
// statement's items. A bookkeeper ties `opening` to the last reconciled balance.
struct OfxStatementTotals {
    Money deposits;                 // sum of positive items
    Money withdrawals;              // sum of negative items (<= 0)
    Money net() const { return deposits + withdrawals; }
    std::optional<Money> opening;   // closing - net, when the file has LEDGERBAL
    std::optional<Money> closing;
};
OfxStatementTotals statementTotals(const OfxStatement& st);
std::vector<OfxStatement> parseOfxFile(const std::string& path);

enum class OfxAction { New, Match, Duplicate };

struct OfxPlanItem {
    OfxTxn src;
    OfxAction action = OfxAction::New;
    Id matchedSplitId = kNoId;   // Match/Duplicate: existing split
    Id matchedTxnId = kNoId;
    Id counterAccountId = kNoId; // New: proposed category
    std::string payee;           // New: proposed (cleaned) payee name
    bool include = true;         // user can untick New items in preview
};

struct OfxPlan {
    Id accountId = kNoId;
    OfxStatement stmt;
    std::vector<OfxPlanItem> items;
    int count(OfxAction a) const {
        int n = 0;
        for (auto& i : items) n += (i.action == a);
        return n;
    }
};

struct OfxImportOptions {
    int matchWindowDays = 5;
};

// Finds the ledger account for a statement: by stored ofx_acct_id, else nullopt.
std::optional<Id> findAccountForStatement(const Ledger& ledger, const OfxStatement& st);
OfxPlan planOfxImport(const Ledger& ledger, Id accountId, const OfxStatement& st, const OfxImportOptions& opt = {});

struct OfxApplyResult {
    int added = 0, matched = 0, duplicates = 0;
};
// Applies the plan in one DB transaction; also remembers st.acctId on the account for next time.
OfxApplyResult applyOfxImport(Ledger& ledger, const OfxPlan& plan);

// "DEBIT WALGREENS #4412" -> "Walgreens"; used for payee proposals.
std::string cleanBankPayee(const std::string& raw);

}  // namespace tf
