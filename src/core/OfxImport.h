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

// ---- limits for files from outside (anyone can hand a user an OFX, QIF or CSV file) ----
// A bank, card or brokerage export is kilobytes; a whole-book QIF a few megabytes.
constexpr size_t kMaxImportBytes = 64u << 20;
// Transactions (statement items, CSV rows, QIF records) one file may hold.
constexpr size_t kMaxImportItems = 200000;
// The largest amount one imported item may carry: 100 billion (in cents). At most kMaxImportItems
// of them sum to far less than Money's range, so no statement total or balance can overflow.
constexpr int64_t kMaxImportCents = 10'000'000'000'000LL;
// Reads a file to import; throws std::runtime_error with a plain message when it can't be opened
// or is larger than kMaxImportBytes.
std::string readImportFile(const std::string& path);
// Throws std::runtime_error when a file holds more than kMaxImportItems transactions.
void checkImportItemCount(size_t n);
// A bank's transaction id as stored (splits.fitid): kept as is when it is at most 255 bytes of
// printable text (the OFX limit), else "h:" + the SHA-256 of what the file said, so a crafted id
// (megabytes long, control characters) is stored at a fixed size and still never collides.
std::string normalizeFitid(const std::string& raw);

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
    std::vector<std::string> notes;  // plain sentences for items the parser skipped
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
    // is that category split; applying changes only its category to this account (bank id stamped,
    // cleared), so the payment becomes one transfer instead of a duplicate. This rewrites an
    // existing transaction, so the review lists it on its own and `include` starts on only when the
    // category is Uncategorized (transferUncategorized).
    bool transfer = false;
    Id transferFrom = kNoId;     // the account the payment came from (or went to)
    Id transferCategory = kNoId; // the category the existing transaction is filed under now
    bool transferUncategorized = false;
    // New: a transaction in another account that looks like this item's other side but may not be
    // changed (reconciled, in a closed account, a split or investment transaction): shown as a
    // possible match, never rewritten. The item starts left out; ticking it adds it as new.
    Id possibleTxnId = kNoId;
    Id possibleFrom = kNoId;
    std::string possibleWhy;     // "reconciled", "a split transaction", ...
};

// What importing does with the file's account id (OFX ACCTID) for the target account.
enum class AcctIdMemory {
    None,      // the file names no account id
    Same,      // already remembered for this account
    New,       // nothing remembered for it anywhere: remembered when the import is committed
    Conflict,  // this account remembers another id, or another account remembers this one
};
struct AcctIdCheck {
    AcctIdMemory state = AcctIdMemory::None;
    std::string fileId;          // what the file says
    std::string remembered;      // Conflict: the id the target account remembers ("" when none)
    Id otherAccount = kNoId;     // Conflict: another account that remembers fileId
};
AcctIdCheck checkAcctIdMemory(const Ledger& ledger, Id accountId, const std::string& fileAcctId);

struct OfxPlan {
    Id accountId = kNoId;
    OfxStatement stmt;
    std::vector<OfxPlanItem> items;
    // Remember stmt.acctId for accountId on apply: on for AcctIdMemory::New, off for a Conflict
    // until the user ticks "remember" in the review (unticked = just this time).
    AcctIdCheck acctIdCheck;
    bool rememberAcctId = false;
    int countRewrites() const {
        int n = 0;
        for (auto& i : items) n += (i.action == OfxAction::Match && i.transfer);
        return n;
    }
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
// import), else by the account number in the account's details (in full, else a last-four
// match), else by "...1234" in an account's description. Every step needs exactly one open
// account: two accounts ending in 3391 are not guessed between (`ambiguous` counts them and the
// review asks). nullopt when none.
struct AccountGuess {
    std::optional<Id> id;
    int ambiguous = 0;           // > 1: that many accounts fit equally well, none chosen
};
AccountGuess guessAccountForStatement(const Ledger& ledger, const std::string& acctId);
std::optional<Id> findAccountForStatement(const Ledger& ledger, const OfxStatement& st);
// "" when the existing transaction holding `categorySplitId` may become a transfer into
// `targetAccountId` by changing only that split's category, else why not ("it is reconciled", ...).
// The same rules as editing it by hand: exactly two lines, a category on one and an open bank,
// card or loan account on the other, nothing reconciled, not an investment transaction, and the
// target an open account.
std::string transferRewriteRefusal(const Ledger& ledger, Id categorySplitId, Id targetAccountId);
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
    int added = 0, matched = 0, duplicates = 0, rewritten = 0;
};
// Applies the plan in one DB transaction; remembers st.acctId on the account only when
// plan.rememberAcctId (never replacing a different id silently: the plan's check must still hold).
// Each included transfer rewrite is checked again (transferRewriteRefusal, and the transaction
// still as planned) and goes through Ledger::updateTransaction like an edit by hand, changing only
// the category line; otherwise std::invalid_argument is thrown and nothing is written.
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
