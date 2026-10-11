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
    std::string category;  // CSV only: the bank's category text (may name a category to use or create)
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
    // New, CSV only: no category matched the bank's category text, so applying creates this one
    // ("Expenses:Groceries"); counterAccountId stays kNoId.
    std::string newCategoryPath;
    // Match of a transfer: the item is already in the book from the other account's side (a card
    // payment imported with the checking statement, still filed under a category). matchedSplitId
    // is that category split; applying moves it into this account (bank id stamped, cleared), so
    // the payment becomes one transfer instead of a duplicate.
    bool transfer = false;
    Id transferFrom = kNoId;     // the account the payment came from (or went to)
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

// Finds the ledger account for a statement: by stored ofx_acct_id (remembered from the last
// import), else by the account number in the account's details (in full, else a unique last-four
// match), else by "...1234" in an account's description; nullopt when none.
std::optional<Id> findAccountForStatement(const Ledger& ledger, const OfxStatement& st);
OfxPlan planOfxImport(const Ledger& ledger, Id accountId, const OfxStatement& st, const OfxImportOptions& opt = {});
// Turns New items that are transfers already in the book from the other side into Match items
// (OfxPlanItem::transfer): a two-split transaction in another bank, card or loan account for the
// opposite amount, dated within the window, whose other split is a category that is
// Uncategorized or reads like a payment / transfer. Called by planOfxImport and planCsvImport.
void matchTransfers(const Ledger& ledger, OfxPlan& plan, const OfxImportOptions& opt = {});

// "" when a bank / card statement may go into `accountId`, else a plain explanation: a credit card
// statement goes into a card (or another liability), never into a bank or asset account; nothing
// but an investment statement goes into an investment account's holdings. (A bank statement or CSV
// into an investment account posts to its cash; the review says so.)
std::string statementRefusal(const Ledger& ledger, Id accountId, const OfxStatement& st);

struct OfxApplyResult {
    int added = 0, matched = 0, duplicates = 0;
};
// Applies the plan in one DB transaction; also remembers st.acctId on the account for next time.
OfxApplyResult applyOfxImport(Ledger& ledger, const OfxPlan& plan);

// "DEBIT WALGREENS #4412" -> "Walgreens"; used for payee proposals.
std::string cleanBankPayee(const std::string& raw);

// Significant upper-case words of a bank description or payee ("WALGREENS", not "DEBIT"/"POS").
std::vector<std::string> payeeTokens(const std::string& s);
// Number of words of `a` that are like a word of `b` (equal, or one a prefix of the other).
int payeeSimilarity(const std::vector<std::string>& a, const std::vector<std::string>& b);

// Proposes a payee and category for a new bank item from the book's history: the closest known
// payee (token match) and the category last used with it, else a category whose name matches the
// description ("ATM FEE REBATE" -> Bank Fees), else none. Shared by OFX and CSV import.
class PayeeSuggester {
public:
    explicit PayeeSuggester(const Ledger& ledger);
    struct Suggestion {
        std::string payee;             // a known payee, else the cleaned bank text
        bool knownPayee = false;
        Id counterAccountId = kNoId;   // from the payee's history (or a name match when allowNameMatch)
        bool fromHistory = false;
    };
    Suggestion suggest(const std::string& name, const std::string& memo, Id accountId, bool allowNameMatch = true) const;

private:
    struct Hist {
        std::string name;
        std::vector<std::string> toks;
    };
    const Ledger& ledger_;
    std::vector<Hist> hist_;
};

}  // namespace tf
