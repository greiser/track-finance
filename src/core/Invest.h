// Investments: securities, prices, holdings and investment transactions.
//
// Data model (GnuCash style, sound double entry):
//   * An investment account (AccountKind::Investment, an Asset) holds CASH: its own splits.
//   * Each security it holds is a child account of kind Security ("Brokerage:AAPL") whose
//     splits carry a share `quantity` (1/10000 share units) next to their money `amount`. The
//     money balance of a holding account is its remaining COST BASIS, never its market value.
//   * Market value = shares x latest price (manual prices, or the price of the latest trade) and
//     is computed, not posted. Unrealized gain = market value - cost basis; reports add it to
//     assets and show it as a computed equity line so the accounting identity still holds.
//   * Every investment action is one ordinary balanced transaction plus a row in `inv_txn` that
//     keeps what the user entered (action, security, shares, price, commission, amount...). The
//     splits are derived from that row:
//       Buy        holding +cost (shares +q)            cash -cost          cost = q x p + commission
//       Sell       cash +net    holding -basis (-q)     Income:Capital Gains -(net - basis)
//                  net = q x p - commission; basis comes from the lots (FIFO, or a chosen lot)
//       Dividend   cash +amount                         Income:Dividends -amount
//       Reinvest   holding +amount (shares +q)          Income:Dividends -amount
//       Interest   cash +amount                         Income:Interest -amount
//       Fee        cash -amount                         Expenses:Investment Fees +amount
//       Transfer   cash +/-amount                       the other account -/+amount
//       Add shares holding +basis (shares +q)           Equity:Opening Balances -basis (or chosen)
//       Remove     holding -basis (shares -q)           Equity:Opening Balances +basis (or chosen)
//       Split      holding 0 (shares + (new - old))     -- (every lot's shares scale by num/den)
//   * Lots are never stored: they are replayed from the holding's transactions in date order
//     (acquisitions before disposals on the same day). Whenever a transaction is recorded,
//     edited or deleted, every later disposal and split of that holding is re-derived, so cost
//     basis and realized gains always follow the history. A change that would leave a later sale
//     selling shares that are no longer there is refused (nothing is written).
//
//   * Which lots a disposal uses: the shares chosen lot by lot (specific identification, stored with
//     the sale as `picks`), else one chosen lot (`lotTxnId`), else the sale's method: first in first
//     out, last in first out, highest cost or lowest cost first. A new sale takes the investment
//     account's default method (FIFO unless changed); changing the default later never changes a
//     past sale. reassignLots() changes the lots of a past sale and re-derives its splits.
//
// All mutating functions throw std::invalid_argument with a plain-language reason and leave the
// book untouched on failure (they run inside one DbTxn). UI code wraps them in makeSnapshot().
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Ledger.h"

namespace tf {

// ---- fixed-point quantities ----
constexpr int64_t kQtyScale = 10000;    // shares in 1/10000
constexpr int64_t kPriceScale = 10000;  // price per share in 1/10000 dollar

// round(a * b / d), half away from zero, with a 128-bit intermediate.
int64_t mulDivRound(int64_t a, int64_t b, int64_t d);
// shares x price, in cents
Money valueOf(int64_t qty, int64_t price);
// money / shares, as a price
int64_t priceOf(Money m, int64_t qty);
// "10", "0.165", "1,250.5" (up to 4 decimals, trailing zeros dropped)
std::string formatQty(int64_t q, bool separators = true);
// "150.00", "150.495" (2 to 4 decimals)
std::string formatPrice(int64_t p, bool separators = true);
// Parses "10", "1,250.5", "$150.495", "0.1650" into fixed point (4 decimals, rounded). nullopt on garbage.
std::optional<int64_t> parseQty(const std::string& s);
std::optional<int64_t> parsePrice(const std::string& s);

// ---- securities ----
enum class SecurityType : int { Stock = 0, ETF = 1, MutualFund = 2, Bond = 3, Other = 4 };
const char* securityTypeName(SecurityType t);  // "Stock", "ETF", "Mutual fund", "Bond", "Other"

struct Security {
    Id id = kNoId;
    std::string symbol;  // "AAPL" (unique, case-insensitive)
    std::string name;    // "Apple Inc."
    SecurityType type = SecurityType::Stock;
    std::string notes;
};

// A few hundred well-known US tickers, so typing a symbol fills its name and type without a
// network. nullopt when unknown.
struct KnownTicker {
    const char* symbol;
    const char* name;
    SecurityType type;
};
std::optional<KnownTicker> lookupTicker(const std::string& symbol);

std::vector<Security> securities(const Ledger& l);  // by symbol
std::optional<Security> security(const Ledger& l, Id id);
std::optional<Security> findSecurity(const Ledger& l, const std::string& symbol);
// "" when the symbol/name are acceptable (self = the security being edited).
std::string validateSecurity(const Ledger& l, const Security& s, Id self = kNoId);
Id createSecurity(Ledger& l, Security s);
// Renames symbol/name/type; holding accounts named after the old symbol follow.
void updateSecurity(Ledger& l, const Security& s);

// ---- prices ----
struct PricePoint {
    Date date;
    int64_t price = 0;
    bool manual = true;     // true: a stored price (typed by hand or downloaded); false: the price of a trade
    Id txnId = kNoId;       // trade it came from
    std::string source;     // stored prices: "" typed by hand, else the quote provider ("yahoo", "nasdaq")
    int64_t fetched = 0;    // downloaded prices: when (unix seconds)
    int action = -1;        // trades: the InvAction (Buy, Sell, Reinvest, AddShares)
    bool online() const { return manual && !source.empty(); }
    bool typed() const { return manual && source.empty(); }
};
// Price typed by hand on a date (replaces that day's stored price, also a downloaded one, and is
// marked manual). price must be > 0.
void setPrice(Ledger& l, Id securityId, Date date, int64_t price);
void deletePrice(Ledger& l, Id securityId, Date date);
// Manual and trade prices, newest first.
std::vector<PricePoint> priceHistory(const Ledger& l, Id securityId);
// Latest price on or before asOf (all dates when nullopt). On the same day a manual price wins.
std::optional<PricePoint> latestPrice(const Ledger& l, Id securityId, std::optional<Date> asOf = std::nullopt);

// ---- accounts ----
inline bool isInvestmentAccount(const Account& a) { return a.kind == AccountKind::Investment && a.type == AccountType::Asset; }
inline bool isSecurityAccount(const Account& a) { return a.kind == AccountKind::Security; }
// The investment account an account belongs to: itself, or a holding's parent. kNoId otherwise.
Id investmentAccountOf(const Ledger& l, Id accountId);
// Holding account of `securityId` inside `investmentAccount` (created when missing).
Id holdingAccount(Ledger& l, Id investmentAccount, Id securityId);
std::optional<Id> findHoldingAccount(const Ledger& l, Id investmentAccount, Id securityId);

// ---- investment transactions ----
enum class InvAction : int {
    Buy = 0, Sell = 1, Dividend = 2, Reinvest = 3, Interest = 4, Fee = 5,
    TransferIn = 6, TransferOut = 7, AddShares = 8, RemoveShares = 9, Split = 10,
};
const char* invActionName(InvAction a);  // "Buy", "Sell", "Dividend", "Reinvest", ... "Stock split"
bool actionUsesSecurity(InvAction a);
bool actionUsesShares(InvAction a);      // Buy, Sell, Reinvest, AddShares, RemoveShares
bool isAcquisition(InvAction a);         // Buy, Reinvest, AddShares
bool isDisposal(InvAction a);            // Sell, RemoveShares

// How a disposal chooses lots when no lot is picked by hand.
enum class LotMethod : int { FIFO = 0, LIFO = 1, HighestCost = 2, LowestCost = 3, Specific = 4 };
constexpr int kLotMethodCount = 5;
const char* lotMethodName(LotMethod m);   // "First in, first out (FIFO)", ...
const char* lotMethodShort(LotMethod m);  // "FIFO", "LIFO", "Highest cost", "Lowest cost", "Specific lots"
// Shares taken from one lot (the acquisition transaction) by a disposal.
struct LotPick {
    Id lotTxnId = kNoId;
    int64_t qty = 0;
    bool operator==(const LotPick&) const = default;
};
// "123:50000,456:50000" <-> picks (stored in inv_txn.lot_picks)
std::string formatLotPicks(const std::vector<LotPick>& p);
std::vector<LotPick> parseLotPicks(const std::string& s);

struct InvTxn {
    Id txnId = kNoId;            // existing transaction (edit), or kNoId (new)
    Id accountId = kNoId;        // the investment account
    InvAction action = InvAction::Buy;
    Date date;
    Id securityId = kNoId;
    int64_t qty = 0;             // shares, always positive
    int64_t price = 0;           // per share (Buy, Sell; Reinvest/AddShares optional)
    Money commission;            // Buy, Sell
    Money amount;                // Dividend, Reinvest, Interest, Fee, Transfer, AddShares (cost basis)
    Id otherAccountId = kNoId;   // Transfer: the other account. Add/Remove shares: the offset
                                 // (default Equity:Opening Balances). Income/fee: override.
    int64_t splitNum = 0, splitDen = 0;  // Split: num new shares for every den old ones
    Id lotTxnId = kNoId;         // Sell/Remove: sell from this acquisition's lot (else the method)
    int lotMethod = -1;          // Sell/Remove: a LotMethod; -1 = the account's default (new) or
                                 // what the sale already uses (edit)
    std::vector<LotPick> picks;  // Sell/Remove: shares from each lot (specific identification);
                                 // they must add up to qty. Empty: lotTxnId, else the method.
    std::string memo;
    std::string newSymbol;       // preview only: a security that is not in the book yet
};

struct Lot {
    Id txnId = kNoId;   // the acquisition
    Date date;
    int64_t qty = 0;    // shares still held from it
    Money cost;         // their remaining cost basis
};

// Everything the form needs to show before saving: the postings, the basis and gain, the
// effect on cash and shares, and why it can't be saved (error) or should be confirmed (warning).
struct InvPreview {
    std::string error;            // blocks saving
    std::string warning;          // e.g. cash would go negative: needs confirmation
    struct Line {                 // one posting of the transaction that would be written
        std::string account;      // full account name
        Money amount;             // debit positive
        int64_t qty = 0;          // shares (holding lines)
    };
    std::vector<Line> lines;
    std::string description;      // "Buy 10 AAPL @ 150.00"
    Money gross;                  // shares x price
    Money cashEffect;             // + into cash, - out of cash
    Money basis;                  // Sell/Remove: cost basis of the shares; Buy/Add/Reinvest: added basis
    Money gain;                   // Sell: realized gain (net proceeds - basis)
    int64_t sharesBefore = 0, sharesAfter = 0;  // in the holding, on that date
    Money cashBefore, cashAfter;  // cash on that date (before and after this transaction)
    Money cashLowest;             // lowest cash balance from that date on, after the change
    Date cashLowestDate;
    std::vector<Lot> lotsUsed;    // Sell/Remove: the shares and basis taken from each lot
    std::vector<Lot> lotsAvailable;  // Sell/Remove: lots held on that date (for a lot picker)
    LotMethod lotMethod = LotMethod::FIFO;  // Sell/Remove: the method used when no lot is picked
    bool lotsPicked = false;      // Sell/Remove: lots picked by hand (picks, kept from the sale being edited)
    bool ok() const { return error.empty(); }
};

// Validates `t` against the book (as if it replaced t.txnId when set) and computes its effect.
InvPreview previewInvTxn(const Ledger& l, const InvTxn& t);
// Records a new investment transaction. Throws when previewInvTxn reports an error, or a
// warning while allowWarning is false. Returns the transaction id.
Id recordInvTxn(Ledger& l, InvTxn t, bool allowWarning = false);
// Replaces transaction t.txnId with `t` (any action), re-deriving later sales.
void editInvTxn(Ledger& l, InvTxn t, bool allowWarning = false);
// Deletes an investment transaction (or any transaction of an investment account) and
// re-derives the holding's later sales. Refused when a later sale would oversell.
void deleteInvTxn(Ledger& l, Id txnId);
// "" when deleteInvTxn(txnId) would go through, else the reason it would give.
std::string deleteInvTxnRefusal(const Ledger& l, Id txnId);
// A dividend or reinvested dividend that a change would leave on a date when the account holds
// none of that security, though it holds some there now (e.g. the buy before it is deleted).
// The books still balance; the income just has no shares behind it, so the UI asks first.
struct OrphanedIncome {
    Id txnId = kNoId;
    Date date;
    InvAction action = InvAction::Dividend;  // Dividend or Reinvest
    Id securityId = kNoId;
    std::string symbol;
    Money amount;
};
// For saving `t` (an edit of t.txnId, or a new transaction when t.txnId is kNoId). The changed
// transaction itself is never listed. Oldest first.
std::vector<OrphanedIncome> incomeOrphanedBy(const Ledger& l, const InvTxn& t);
// For deleting transaction txnId.
std::vector<OrphanedIncome> incomeOrphanedByDelete(const Ledger& l, Id txnId);
// The stored action of a transaction, or one inferred from its splits for transactions made
// elsewhere (an opening balance, a transfer from a checking register). nullopt when the
// transaction does not touch investment account `accountId`.
std::optional<InvTxn> invTxn(const Ledger& l, Id txnId, Id accountId);
// Re-derives every disposal and split of one holding account from its history (rewrites only
// what changed). Throws when the history oversells.
void rebuildHolding(Ledger& l, Id holdingAccountId);

// ---- lots ----
// Holding period: long term when sold more than one year after acquiring (the day after the
// anniversary), e.g. bought 10/01/2026: short term through 10/01/2027, long term from 10/02/2027.
Date longTermFrom(Date acquired);
inline bool isLongTerm(Date acquired, Date sold) { return sold >= longTermFrom(acquired); }

// The investment account's default lot method for new sales (FIFO when never set).
LotMethod accountLotMethod(const Ledger& l, Id investmentAccount);
void setAccountLotMethod(Ledger& l, Id investmentAccount, LotMethod m);

// One disposal's use of one lot.
struct LotSale {
    Id saleTxnId = kNoId;
    Date date;
    InvAction action = InvAction::Sell;  // Sell or RemoveShares (or a removal made elsewhere)
    int64_t qty = 0;
    Money proceeds;                      // net of commission, allocated by shares; removals: = basis
    Money basis;
    Money gain;                          // proceeds - basis (0 for removals)
    bool longTerm = false;
};

// One acquisition (a buy, reinvestment or shares added) and what became of it.
struct LotDetail {
    Id txnId = kNoId;
    Date acquired;
    InvAction action = InvAction::Buy;
    int64_t qtyAcquired = 0;     // shares as acquired
    Money cost;                  // cost basis as acquired (commission included)
    Money commission;
    int64_t qty = 0;             // shares still held (after splits)
    Money remainingCost;         // their basis
    int64_t costPerShare = 0;    // remainingCost / qty (or cost / qtyAcquired when sold out), as a price
    Money value;                 // qty x latest price
    Money unrealized;            // value - remainingCost
    Date longTermDate;           // longTermFrom(acquired)
    std::vector<LotSale> sales;  // oldest first
    Money realized;              // sum of the sales' gains
    int64_t qtySold = 0;
    bool open() const { return qty > 0; }
};

// One disposal with every lot it used.
struct SaleDetail {
    Id txnId = kNoId;
    Date date;
    InvAction action = InvAction::Sell;
    bool stored = true;          // false: a removal made elsewhere (always FIFO)
    int64_t qty = 0;
    int64_t price = 0;
    Money commission;
    Money proceeds, basis, gain;
    LotMethod method = LotMethod::FIFO;
    bool specific = false;       // lots picked by hand (picks or one chosen lot)
    std::vector<LotPick> picks;  // as stored (specific)
    std::vector<Lot> used;       // shares and basis taken from each lot
};

struct HoldingLots {
    Id holdingAccount = kNoId;
    Id investmentAccount = kNoId;
    Security security;
    std::string error;           // the history oversells (cannot happen in a consistent book)
    int64_t price = 0;
    Date priceDate;
    bool priced = false;
    int64_t qty = 0;
    Money cost, value, unrealized, realized;
    Money realizedShort, realizedLong;
    std::vector<LotDetail> lots;  // every acquisition, oldest first (sold-out lots included)
    std::vector<SaleDetail> sales;  // every disposal, oldest first
    const LotDetail* lot(Id txnId) const;
    const SaleDetail* sale(Id txnId) const;
};
// Replays a holding account (kind Security) with its lots. `asOf`: prices for market value.
HoldingLots holdingLots(const Ledger& l, Id holdingAccount, std::optional<Date> asOf = std::nullopt);

// Changing which lots a past disposal used.
struct LotReassign {
    std::string error;           // why it can't be saved (picks don't add up, a later sale oversells)
    Id saleTxnId = kNoId;
    int64_t qty = 0;             // shares the sale disposes of
    std::vector<Lot> available;  // lots held just before the sale (qty and basis on that date)
    Money basisBefore, gainBefore;
    std::vector<Lot> usedBefore;
    Money basisAfter, gainAfter; // with the new choice
    std::vector<Lot> usedAfter;
    HoldingLots after;           // the whole holding with the new choice
    bool changed = false;        // the choice differs from what the sale uses now
    bool ok() const { return error.empty(); }
};
// picks empty: by `method` (no hand-picked lots). Otherwise the picks must add up to the sale's shares.
LotReassign previewLotReassign(const Ledger& l, Id saleTxnId, const std::vector<LotPick>& picks, LotMethod method);
// Writes the new choice and re-derives the sale's splits (and every later disposal). Throws with
// the preview's error. UI code wraps it in makeSnapshot() for undo.
void reassignLots(Ledger& l, Id saleTxnId, const std::vector<LotPick>& picks, LotMethod method);
// The holding account a disposal belongs to (kNoId when txnId is not a disposal of shares).
Id holdingOfSale(const Ledger& l, Id txnId);

// ---- views ----
struct InvRegisterRow {
    Id txnId = kNoId;
    Date date;
    InvAction action = InvAction::TransferIn;
    bool stored = false;          // true: an investment action; false: inferred
    Id securityId = kNoId;
    std::string symbol, description;
    int64_t qty = 0;              // signed change in shares
    int64_t price = 0;
    Money commission;
    Money amount;                 // dividend / interest / fee / transfer amount
    Money cashEffect;             // signed change in cash
    Money cashBalance;            // running cash after this row
    Money gain;                   // realized gain (sells)
    Id otherAccountId = kNoId;
};
// Oldest first.
std::vector<InvRegisterRow> investmentRegister(const Ledger& l, Id investmentAccount);

struct HoldingInfo {
    Id accountId = kNoId;         // holding account
    Security security;
    int64_t qty = 0;
    Money cost;                   // remaining cost basis
    int64_t price = 0;            // latest price (or average cost when never priced)
    Date priceDate;
    bool priced = false;          // a manual or trade price exists
    Money value;                  // qty x price
    Money gain;                   // value - cost
    Money income;                 // dividends credited from this holding (all time)
    Money realized;               // realized gains from its sales (all time)
    std::vector<Lot> lots;
};

struct Portfolio {
    Id accountId = kNoId;
    Money cash;
    std::vector<HoldingInfo> holdings;  // shares held (closed positions dropped), by value desc
    Money value;                  // sum of holding values
    Money cost;
    Money gain;                   // unrealized
    Money total;                  // cash + value
    Money realized, income;       // all time
    Money realizedYear, incomeYear;  // calendar year of `year`
    int year = 0;
};
// asOf: holdings, prices and cash on that date (all dates when nullopt). `year` for the YTD sums
// (0 = asOf's year, or the latest transaction's year).
Portfolio portfolio(const Ledger& l, Id investmentAccount, std::optional<Date> asOf = std::nullopt, int year = 0);

// Market value of every holding account on asOf (shares x latest price on or before it).
std::unordered_map<Id, Money> marketValues(const Ledger& l, std::optional<Date> asOf = std::nullopt);
// Own raw balances (like Ledger::allBalances) with every holding account at market value.
std::unordered_map<Id, Money> valuedBalances(const Ledger& l, std::optional<Date> asOf = std::nullopt);
// Book-wide market value - cost basis of all holdings on asOf.
Money unrealizedGain(const Ledger& l, std::optional<Date> asOf = std::nullopt);

// Standard income/expense accounts used by investment actions (created when missing).
Id capitalGainsAccount(Ledger& l);   // Income:Capital Gains
Id dividendsAccount(Ledger& l);      // Income:Dividends
Id interestAccount(Ledger& l);       // Income:Interest
Id investmentFeesAccount(Ledger& l); // Expenses:Investment Fees

}  // namespace tf
