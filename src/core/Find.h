// Find across all accounts: the query engine behind Edit > Find (Ctrl+Shift+F) and saved searches.
//
// What a result row is
//   One row per transaction per *register account* it touches (every Asset or Liability account,
//   holdings included), exactly as the row appears in that account's register: the amount is that
//   account's side of the transaction (raw sign: money in positive, money out negative; a card
//   charge is negative, as the card register shows it). A transfer between two of your accounts is
//   therefore two rows, one in each account, and their net is zero. A transaction that touches no
//   register account (a journal between categories) is one row on its first split's account.
//
// Criteria (one FindCriteria; each part is inactive until set)
//   text        words (or "quoted phrases"), case-insensitive; every word must appear in one of the
//               enabled fields: payee, memo (the transaction memo and every split memo), category
//               (the full names of the other accounts in the transaction, every split), num.
//   amount      equals / between / greater than / less than, against |amount| (default) or the
//               signed amount (money out negative).
//   date        a preset relative to today (this month, last month, year to date, this year, last
//               year, last 12 months) or a custom from/to (either end may be open).
//   accounts    any of the chosen register accounts (a parent includes its children).
//   categories  any split in one of the chosen categories (subcategories included by default).
//               Split-level: when categories are chosen, a split transaction contributes only its
//               matching lines, so the row's amount, the amount test and the totals are the money
//               in those categories (a paycheck searched for Health:Insurance shows -186.40, not the
//               whole deposit).
//   status      uncleared / cleared / reconciled (the row account's split); none ticked = any.
//   kind        transfer (two or more of your accounts, not an investment action) / split (more
//               than two splits) / investment (an investment action or a holding); none = any.
//   attachment  has at least one attachment / has none (a receipt is missing).
//   matchAny    false: every active part must match (AND); true: at least one (OR). With nothing
//               active every row matches (the all-accounts register).
//
// Refine
//   A FindSpec is a stack of stages. A row is a result only when it matches every stage, so
//   "Refine" starts a new, empty stage that narrows the current results. Every stage is
//   re-evaluated against the current data each time (nothing is frozen), so a saved search is live.
//
// Saved searches live in the book (table saved_searches, created when an older book is opened).
// Changing them goes through commands so it is undoable like everything else.
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Commands.h"
#include "Ledger.h"

namespace tf {

enum class AmountOp : int { Any = 0, Equal, Between, Greater, Less };
enum class DatePreset : int { Any = 0, ThisMonth, LastMonth, YearToDate, ThisYear, LastYear, Last12Months, Custom };

const char* datePresetLabel(DatePreset p);  // "Year to date", ...
const char* amountOpLabel(AmountOp op);     // "Between", ...

struct FindCriteria {
    std::string text;
    bool inPayee = true, inMemo = true, inCategory = true, inNum = true;

    AmountOp amountOp = AmountOp::Any;
    Money amountA, amountB;  // Between uses both (either order); the others use amountA
    bool amountSigned = false;

    DatePreset datePreset = DatePreset::Any;
    Date from, to;  // Custom (either may be unset = open)

    std::vector<Id> accounts;    // empty = all
    std::vector<Id> categories;  // empty = any
    bool includeSubcategories = true;

    bool uncleared = false, cleared = false, reconciled = false;          // none = any
    bool kindTransfer = false, kindSplit = false, kindInvestment = false;  // none = any
    // Attachments (receipts, statements...): 0 any, 1 has at least one, 2 has none (missing receipt).
    int attachments = 0;

    bool matchAny = false;

    bool textActive() const;
    bool amountActive() const { return amountOp != AmountOp::Any; }
    bool dateActive() const { return datePreset != DatePreset::Any; }
    bool statusActive() const { return uncleared || cleared || reconciled; }
    bool kindActive() const { return kindTransfer || kindSplit || kindInvestment; }
    bool attachActive() const { return attachments == 1 || attachments == 2; }
    int activeCount() const;  // number of active parts
    bool empty() const { return activeCount() == 0; }
    bool operator==(const FindCriteria&) const = default;
};

struct FindSpec {
    std::vector<FindCriteria> stages{FindCriteria{}};  // never empty; back() is the one being edited
    FindCriteria& current() { return stages.back(); }
    const FindCriteria& current() const { return stages.back(); }
    bool operator==(const FindSpec&) const = default;
};

// The inclusive date range a criteria's date part covers on `today` ({0,0}-style open ends are
// Date() for "from" and Date(99991231) for "to"). Any: the whole range.
std::pair<Date, Date> resolveDates(const FindCriteria& c, Date today);

// Text form stored in the book: "key=value" lines, stages separated by a "--" line. Unknown keys
// are ignored, so newer books stay readable.
std::string serializeSpec(const FindSpec& s);
std::optional<FindSpec> parseSpec(const std::string& text);

// Parses what a user types in the amount box: "14", "10..200", "10-200", "10 to 200", ">100",
// ">= 100", "<50", "=14", "-25" (signed). Returns the op and values, or nullopt.
struct AmountInput {
    AmountOp op = AmountOp::Any;
    Money a, b;
};
std::optional<AmountInput> parseAmountInput(const std::string& s);

struct FindHit {
    Id txnId = kNoId;
    Id splitId = kNoId;    // first split of the row account
    Id accountId = kNoId;  // the register account this row is in
    Date date;
    std::string num, payee, memo;
    Money amount;          // the account's side (or, split-level, the matching lines' side)
    Money fullAmount;      // the account's whole side
    bool partial = false;  // amount is only the matching lines of a split transaction
    ClearState state = ClearState::Uncleared;
    int splitCount = 0;
    Id categoryId = kNoId;  // the single other account (or single matching category), else kNoId
    int categoryCount = 0;  // distinct other accounts (or matching categories)
    bool transfer = false, split = false, investment = false;
    int attachments = 0;    // files and links attached to the transaction
};

struct FindResult {
    std::vector<FindHit> hits;  // newest first (date, then transaction id, descending)
    Money in, out, net;         // in >= 0 (sum of positive amounts), out >= 0 (sum of negative, negated)
};

// Pre-digested rows of the whole book: build once per ledger revision, then every keystroke only
// filters in memory (10,000 transactions take a few milliseconds).
class FindIndex {
public:
    FindIndex();
    ~FindIndex();
    FindIndex(FindIndex&&) noexcept;
    FindIndex& operator=(FindIndex&&) noexcept;
    void build(const Ledger& l);
    bool fresh(const Ledger& l) const { return built_ && revision_ == l.revision(); }
    FindResult run(const FindSpec& spec, Date today) const;
    size_t rowCount() const;

private:
    struct Data;
    std::unique_ptr<Data> d_;
    uint64_t revision_ = 0;
    bool built_ = false;
};

FindResult runFind(const Ledger& l, const FindSpec& spec, Date today);

// ---- saved searches ----
struct SavedSearch {
    Id id = kNoId;
    std::string name;
    FindSpec spec;
    int sortOrder = 0;
};
std::vector<SavedSearch> savedSearches(const Ledger& l);  // in sort order, then name
std::optional<SavedSearch> savedSearch(const Ledger& l, Id id);
// Plain-language problem with a name ("" when fine): empty, too long, or used by another search.
std::string validateSearchName(const Ledger& l, const std::string& name, Id except = kNoId);
// Direct storage (commands below wrap these). insertSearch keeps s.id when set.
Id insertSearch(Ledger& l, const SavedSearch& s);
void updateSearch(Ledger& l, const SavedSearch& s);
void removeSearch(Ledger& l, Id id);

// Undoable. makeSaveSearch reports the new id through `createdId` once applied.
std::unique_ptr<Command> makeSaveSearch(std::string name, FindSpec spec, std::shared_ptr<Id> createdId = nullptr);
std::unique_ptr<Command> makeUpdateSearch(SavedSearch before, SavedSearch after);  // rename and/or new criteria
std::unique_ptr<Command> makeDeleteSearch(SavedSearch s);

// ---- bulk changes from the results (each one a single snapshot command in the UI) ----
struct RowRef {
    Id txnId = kNoId;
    Id accountId = kNoId;
};
struct BulkOutcome {
    int changed = 0;
    int skipped = 0;  // split or investment transactions (their lines are edited in the register)
};
// Moves each row's other side to `category` (two-split, non-investment transactions only).
BulkOutcome recategorize(Ledger& l, const std::vector<RowRef>& rows, Id category);
// Marks each row's splits in its account cleared (reconciled ones stay reconciled).
BulkOutcome markCleared(Ledger& l, const std::vector<RowRef>& rows, bool cleared = true);
// Deletes each row's transaction (once per transaction).
BulkOutcome deleteRows(Ledger& l, const std::vector<RowRef>& rows);

}  // namespace tf
