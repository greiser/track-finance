#include "Invest.h"

#include "ImportLimits.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "AccountOps.h"

namespace tf {

namespace {

[[noreturn]] void fail(const std::string& why) { throw std::invalid_argument(why); }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string groupDigits(uint64_t v) {
    std::string d = std::to_string(v), out;
    int n = static_cast<int>(d.size());
    for (int i = 0; i < n; ++i) {
        out += d[i];
        int left = n - 1 - i;
        if (left > 0 && left % 3 == 0) out += ',';
    }
    return out;
}

// fixed point with 4 decimals -> text with minDec..4 decimals
std::string formatFixed4(int64_t v, int minDec, bool sep) {
    bool neg = v < 0;
    uint64_t u = neg ? static_cast<uint64_t>(-(v + 1)) + 1 : static_cast<uint64_t>(v);
    uint64_t whole = u / 10000, frac = u % 10000;
    std::string f = std::to_string(frac);
    f = std::string(4 - f.size(), '0') + f;
    while (static_cast<int>(f.size()) > minDec && f.back() == '0') f.pop_back();
    std::string out = (neg ? "-" : "") + (sep ? groupDigits(whole) : std::to_string(whole));
    if (!f.empty()) out += "." + f;
    return out;
}

std::optional<int64_t> parseFixed4(const std::string& raw) {
    std::string s;
    bool neg = false, paren = false;
    for (char c : raw) {
        if (c == ',' || c == '$' || std::isspace(static_cast<unsigned char>(c))) continue;
        if (c == '(') { paren = true; continue; }
        if (c == ')') continue;
        s += c;
    }
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
        neg = s[0] == '-';
        s.erase(0, 1);
    }
    if (paren) neg = true;
    if (s.empty()) return std::nullopt;
    int64_t whole = 0, frac = 0;
    int fracDigits = 0;
    bool dot = false, any = false;
    int roundDigit = -1;
    for (char c : s) {
        if (c == '.') {
            if (dot) return std::nullopt;
            dot = true;
            continue;
        }
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        any = true;
        int d = c - '0';
        if (!dot) {
            if (whole > (INT64_MAX / 10 - 10) / 10000) return std::nullopt;
            whole = whole * 10 + d;
        } else if (fracDigits < 4) {
            frac = frac * 10 + d;
            ++fracDigits;
        } else if (roundDigit < 0) {
            roundDigit = d;
        }
    }
    if (!any) return std::nullopt;
    while (fracDigits < 4) { frac *= 10; ++fracDigits; }
    int64_t v = whole * 10000 + frac;
    if (roundDigit >= 5) ++v;
    return neg ? -v : v;
}

}  // namespace

// ---------------------------------------------------------------- fixed point

int64_t mulDivRound(int64_t a, int64_t b, int64_t d) {
    if (d == 0) return 0;
    bool neg = ((a < 0) != (b < 0)) != (d < 0);
    auto absu = [](int64_t x) { return x < 0 ? static_cast<uint64_t>(-(x + 1)) + 1 : static_cast<uint64_t>(x); };
    uint64_t ua = absu(a), ub = absu(b), ud = absu(d);
#if defined(_MSC_VER)
    uint64_t hi = 0;
    uint64_t lo = _umul128(ua, ub, &hi);
    uint64_t half = ud / 2;
    uint64_t lo2 = lo + half;
    if (lo2 < lo) ++hi;
    if (hi >= ud) throw std::overflow_error("amount too large");
    uint64_t rem = 0;
    uint64_t q = _udiv128(hi, lo2, ud, &rem);
#else
    unsigned __int128 x = static_cast<unsigned __int128>(ua) * ub + ud / 2;
    unsigned __int128 q128 = x / ud;
    if (q128 > static_cast<unsigned __int128>(INT64_MAX)) throw std::overflow_error("amount too large");
    uint64_t q = static_cast<uint64_t>(q128);
#endif
    if (q > static_cast<uint64_t>(INT64_MAX)) throw std::overflow_error("amount too large");
    return neg ? -static_cast<int64_t>(q) : static_cast<int64_t>(q);
}

Money valueOf(int64_t qty, int64_t price) { return Money(mulDivRound(qty, price, kQtyScale * kPriceScale / 100)); }

int64_t priceOf(Money m, int64_t qty) {
    if (qty == 0) return 0;
    return mulDivRound(m.cents, kQtyScale * kPriceScale / 100, qty);
}

std::string formatQty(int64_t q, bool sep) { return formatFixed4(q, 0, sep); }
std::string formatPrice(int64_t p, bool sep) { return formatFixed4(p, 2, sep); }
// Typed quantities and prices have the import ceilings, which a book is checked against when
// opened (checkBookValues): a value beyond them could overflow a holding's value.
std::optional<int64_t> parseQty(const std::string& s) {
    auto v = parseFixed4(s);
    if (v && (*v > kMaxImportQty || *v < -kMaxImportQty)) return std::nullopt;
    return v;
}
std::optional<int64_t> parsePrice(const std::string& s) {
    auto v = parseFixed4(s);
    if (v && (*v > kMaxImportPrice || *v < -kMaxImportPrice)) return std::nullopt;
    return v;
}

// ---------------------------------------------------------------- securities

const char* securityTypeName(SecurityType t) {
    switch (t) {
        case SecurityType::Stock: return "Stock";
        case SecurityType::ETF: return "ETF";
        case SecurityType::MutualFund: return "Mutual fund";
        case SecurityType::Bond: return "Bond";
        case SecurityType::Other: return "Other";
    }
    return "Other";
}

std::optional<KnownTicker> lookupTicker(const std::string& symbol) {
    using T = SecurityType;
    static const KnownTicker table[] = {
        // stocks
        {"AAPL", "Apple Inc.", T::Stock}, {"MSFT", "Microsoft Corporation", T::Stock},
        {"AMZN", "Amazon.com, Inc.", T::Stock}, {"GOOGL", "Alphabet Inc. Class A", T::Stock},
        {"GOOG", "Alphabet Inc. Class C", T::Stock}, {"META", "Meta Platforms, Inc.", T::Stock},
        {"NVDA", "NVIDIA Corporation", T::Stock}, {"TSLA", "Tesla, Inc.", T::Stock},
        {"BRK.B", "Berkshire Hathaway Inc. Class B", T::Stock}, {"JPM", "JPMorgan Chase & Co.", T::Stock},
        {"V", "Visa Inc.", T::Stock}, {"MA", "Mastercard Incorporated", T::Stock},
        {"JNJ", "Johnson & Johnson", T::Stock}, {"WMT", "Walmart Inc.", T::Stock},
        {"PG", "Procter & Gamble Company", T::Stock}, {"XOM", "Exxon Mobil Corporation", T::Stock},
        {"UNH", "UnitedHealth Group Incorporated", T::Stock}, {"HD", "Home Depot, Inc.", T::Stock},
        {"KO", "Coca-Cola Company", T::Stock}, {"PEP", "PepsiCo, Inc.", T::Stock},
        {"COST", "Costco Wholesale Corporation", T::Stock}, {"DIS", "Walt Disney Company", T::Stock},
        {"NFLX", "Netflix, Inc.", T::Stock}, {"INTC", "Intel Corporation", T::Stock},
        {"AMD", "Advanced Micro Devices, Inc.", T::Stock}, {"CSCO", "Cisco Systems, Inc.", T::Stock},
        {"ORCL", "Oracle Corporation", T::Stock}, {"CRM", "Salesforce, Inc.", T::Stock},
        {"ADBE", "Adobe Inc.", T::Stock}, {"IBM", "International Business Machines", T::Stock},
        {"T", "AT&T Inc.", T::Stock}, {"VZ", "Verizon Communications Inc.", T::Stock},
        {"PFE", "Pfizer Inc.", T::Stock}, {"MRK", "Merck & Co., Inc.", T::Stock},
        {"ABBV", "AbbVie Inc.", T::Stock}, {"LLY", "Eli Lilly and Company", T::Stock},
        {"CVX", "Chevron Corporation", T::Stock}, {"BAC", "Bank of America Corporation", T::Stock},
        {"WFC", "Wells Fargo & Company", T::Stock}, {"C", "Citigroup Inc.", T::Stock},
        {"GS", "Goldman Sachs Group, Inc.", T::Stock}, {"MCD", "McDonald's Corporation", T::Stock},
        {"NKE", "NIKE, Inc.", T::Stock}, {"SBUX", "Starbucks Corporation", T::Stock},
        {"BA", "Boeing Company", T::Stock}, {"CAT", "Caterpillar Inc.", T::Stock},
        {"GE", "GE Aerospace", T::Stock}, {"MMM", "3M Company", T::Stock},
        {"ABNB", "Airbnb, Inc.", T::Stock}, {"UBER", "Uber Technologies, Inc.", T::Stock},
        {"PYPL", "PayPal Holdings, Inc.", T::Stock}, {"SHOP", "Shopify Inc.", T::Stock},
        {"AVGO", "Broadcom Inc.", T::Stock}, {"QCOM", "QUALCOMM Incorporated", T::Stock},
        {"TXN", "Texas Instruments Incorporated", T::Stock}, {"MTCH", "Match Group, Inc.", T::Stock},
        {"DLTR", "Dollar Tree, Inc.", T::Stock}, {"MGM", "MGM Resorts International", T::Stock},
        {"F", "Ford Motor Company", T::Stock}, {"GM", "General Motors Company", T::Stock},
        {"SPOT", "Spotify Technology S.A.", T::Stock}, {"PLTR", "Palantir Technologies Inc.", T::Stock},
        // ETFs
        {"VTI", "Vanguard Total Stock Market ETF", T::ETF}, {"VOO", "Vanguard S&P 500 ETF", T::ETF},
        {"VXUS", "Vanguard Total International Stock ETF", T::ETF}, {"BND", "Vanguard Total Bond Market ETF", T::ETF},
        {"BNDX", "Vanguard Total International Bond ETF", T::ETF}, {"VEA", "Vanguard FTSE Developed Markets ETF", T::ETF},
        {"VWO", "Vanguard FTSE Emerging Markets ETF", T::ETF}, {"VIG", "Vanguard Dividend Appreciation ETF", T::ETF},
        {"VYM", "Vanguard High Dividend Yield ETF", T::ETF}, {"VNQ", "Vanguard Real Estate ETF", T::ETF},
        {"VGT", "Vanguard Information Technology ETF", T::ETF}, {"SPY", "SPDR S&P 500 ETF Trust", T::ETF},
        {"IVV", "iShares Core S&P 500 ETF", T::ETF}, {"QQQ", "Invesco QQQ Trust", T::ETF},
        {"IWM", "iShares Russell 2000 ETF", T::ETF}, {"AGG", "iShares Core U.S. Aggregate Bond ETF", T::ETF},
        {"SCHD", "Schwab U.S. Dividend Equity ETF", T::ETF}, {"SCHB", "Schwab U.S. Broad Market ETF", T::ETF},
        {"SCHX", "Schwab U.S. Large-Cap ETF", T::ETF}, {"DIA", "SPDR Dow Jones Industrial Average ETF", T::ETF},
        {"GLD", "SPDR Gold Shares", T::ETF}, {"IAU", "iShares Gold Trust", T::ETF},
        {"TLT", "iShares 20+ Year Treasury Bond ETF", T::ETF}, {"SHY", "iShares 1-3 Year Treasury Bond ETF", T::ETF},
        {"IEFA", "iShares Core MSCI EAFE ETF", T::ETF}, {"IEMG", "iShares Core MSCI Emerging Markets ETF", T::ETF},
        {"XLK", "Technology Select Sector SPDR Fund", T::ETF}, {"ARKK", "ARK Innovation ETF", T::ETF},
        {"VUG", "Vanguard Growth ETF", T::ETF}, {"VTV", "Vanguard Value ETF", T::ETF},
        // mutual funds
        {"VTSAX", "Vanguard Total Stock Market Index Fund Admiral", T::MutualFund},
        {"VFIAX", "Vanguard 500 Index Fund Admiral", T::MutualFund},
        {"VTIAX", "Vanguard Total International Stock Index Fund Admiral", T::MutualFund},
        {"VBTLX", "Vanguard Total Bond Market Index Fund Admiral", T::MutualFund},
        {"VFFVX", "Vanguard Target Retirement 2055 Fund", T::MutualFund},
        {"VTTSX", "Vanguard Target Retirement 2060 Fund", T::MutualFund},
        {"FXAIX", "Fidelity 500 Index Fund", T::MutualFund}, {"FSKAX", "Fidelity Total Market Index Fund", T::MutualFund},
        {"FZROX", "Fidelity ZERO Total Market Index Fund", T::MutualFund},
        {"SWPPX", "Schwab S&P 500 Index Fund", T::MutualFund},
        {"SWTSX", "Schwab Total Stock Market Index Fund", T::MutualFund},
    };
    std::string u = upper(trim(symbol));
    for (auto& k : table)
        if (u == k.symbol) return k;
    return std::nullopt;
}

namespace {
Security readSecurity(Stmt& st) {
    Security s;
    s.id = st.i64(0);
    s.symbol = st.str(1);
    s.name = st.str(2);
    s.type = static_cast<SecurityType>(st.i32(3));
    s.notes = st.str(4);
    return s;
}
}  // namespace

std::vector<Security> securities(const Ledger& l) {
    std::vector<Security> out;
    auto st = l.db().prepare("SELECT id,symbol,name,type,notes FROM securities ORDER BY symbol COLLATE NOCASE");
    while (st.step()) out.push_back(readSecurity(st));
    return out;
}

std::optional<Security> security(const Ledger& l, Id id) {
    auto st = l.db().prepare("SELECT id,symbol,name,type,notes FROM securities WHERE id=?");
    st.bind(1, id);
    if (st.step()) return readSecurity(st);
    return std::nullopt;
}

std::optional<Security> findSecurity(const Ledger& l, const std::string& symbol) {
    auto st = l.db().prepare("SELECT id,symbol,name,type,notes FROM securities WHERE symbol=? COLLATE NOCASE");
    st.bind(1, trim(symbol));
    if (st.step()) return readSecurity(st);
    return std::nullopt;
}

std::string validateSecurity(const Ledger& l, const Security& s, Id self) {
    std::string sym = trim(s.symbol);
    if (sym.empty()) return "Enter the ticker symbol, e.g. AAPL.";
    if (sym.size() > 24) return "That symbol is too long (24 characters at most).";
    if (sym.find(':') != std::string::npos) return "A symbol can't contain a colon (:).";
    if (auto other = findSecurity(l, sym); other && other->id != self)
        return other->symbol + " already exists (" + other->name + ").";
    if (trim(s.name).size() > 120) return "That name is too long (120 characters at most).";
    return {};
}

Id createSecurity(Ledger& l, Security s) {
    if (auto why = validateSecurity(l, s); !why.empty()) fail(why);
    s.symbol = upper(trim(s.symbol));
    s.name = trim(s.name);
    if (s.name.empty()) {
        if (auto k = lookupTicker(s.symbol)) s.name = k->name;
        else s.name = s.symbol;
    }
    auto st = l.db().prepare("INSERT INTO securities(symbol,name,type,notes) VALUES(?,?,?,?)");
    st.bindAll(s.symbol, s.name, static_cast<int>(s.type), s.notes);
    st.run();
    Id id = l.db().lastInsertId();
    // bonds and "other" (private, 401(k) funds...) have no public quote: online quotes start off
    if (s.type == SecurityType::Bond || s.type == SecurityType::Other) {
        auto off = l.db().prepare("UPDATE securities SET quote_on=0 WHERE id=?");
        off.bind(1, id);
        off.run();
    }
    l.touch();
    return id;
}

void updateSecurity(Ledger& l, const Security& s) {
    auto old = security(l, s.id);
    if (!old) fail("That security no longer exists.");
    if (auto why = validateSecurity(l, s, s.id); !why.empty()) fail(why);
    DbTxn tx(l.db());
    std::string sym = upper(trim(s.symbol));
    std::string name = trim(s.name).empty() ? sym : trim(s.name);
    auto st = l.db().prepare("UPDATE securities SET symbol=?,name=?,type=?,notes=? WHERE id=?");
    st.bindAll(sym, name, static_cast<int>(s.type), s.notes, s.id);
    st.run();
    if (sym != old->symbol) {
        // holding accounts named after the symbol follow it
        std::vector<Account> rename;
        for (auto& a : l.accounts())
            if (isSecurityAccount(a) && a.securityId == s.id && a.name == old->symbol) rename.push_back(a);
        for (auto a : rename) {
            a.name = sym;
            l.updateAccount(a);
        }
    }
    tx.commit();
    l.touch();
}

// ---------------------------------------------------------------- prices

void setPrice(Ledger& l, Id securityId, Date date, int64_t price) {
    if (!security(l, securityId)) fail("That security no longer exists.");
    if (!date.valid()) fail("Enter the date of the price.");
    if (price <= 0) fail("Enter a price above zero.");
    // a price typed by hand is manual (source ''), also when it replaces an online price
    auto st = l.db().prepare("INSERT INTO prices(security_id,date,price,source,fetched) VALUES(?,?,?,'',0) "
                             "ON CONFLICT(security_id,date) DO UPDATE SET price=excluded.price,source='',fetched=0");
    st.bindAll(securityId, date.ymd, price);
    st.run();
    l.touch();
}

void deletePrice(Ledger& l, Id securityId, Date date) {
    auto st = l.db().prepare("DELETE FROM prices WHERE security_id=? AND date=?");
    st.bindAll(securityId, date.ymd);
    st.run();
    l.touch();
}

std::vector<PricePoint> priceHistory(const Ledger& l, Id securityId) {
    std::vector<PricePoint> out;
    {
        auto st = l.db().prepare("SELECT date,price,source,fetched FROM prices WHERE security_id=?");
        st.bind(1, securityId);
        while (st.step()) out.push_back({Date(st.i32(0)), st.i64(1), true, kNoId, st.str(2), st.i64(3)});
    }
    {
        auto st = l.db().prepare(
            "SELECT t.date,i.price,i.txn_id,i.action FROM inv_txn i JOIN transactions t ON t.id=i.txn_id "
            "WHERE i.security_id=? AND i.price>0 AND i.action IN (0,1,3,8)");
        st.bind(1, securityId);
        while (st.step()) {
            PricePoint p{Date(st.i32(0)), st.i64(1), false, st.i64(2)};
            p.action = st.i32(3);
            out.push_back(p);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const PricePoint& a, const PricePoint& b) {
        if (a.date != b.date) return a.date > b.date;
        if (a.manual != b.manual) return a.manual;  // manual first on the same day
        return a.txnId > b.txnId;
    });
    return out;
}

std::optional<PricePoint> latestPrice(const Ledger& l, Id securityId, std::optional<Date> asOf) {
    int lim = asOf ? asOf->ymd : 99991231;
    std::optional<PricePoint> best;
    {
        auto st = l.db().prepare("SELECT date,price,source,fetched FROM prices WHERE security_id=? AND date<=? ORDER BY date DESC LIMIT 1");
        st.bindAll(securityId, lim);
        if (st.step()) best = PricePoint{Date(st.i32(0)), st.i64(1), true, kNoId, st.str(2), st.i64(3)};
    }
    {
        auto st = l.db().prepare(
            "SELECT t.date,i.price,i.txn_id FROM inv_txn i JOIN transactions t ON t.id=i.txn_id "
            "WHERE i.security_id=? AND i.price>0 AND i.action IN (0,1,3,8) AND t.date<=? ORDER BY t.date DESC, t.id DESC LIMIT 1");
        st.bindAll(securityId, lim);
        if (st.step()) {
            PricePoint p{Date(st.i32(0)), st.i64(1), false, st.i64(2)};
            if (!best || p.date > best->date) best = p;
        }
    }
    return best;
}

// ---------------------------------------------------------------- accounts

Id investmentAccountOf(const Ledger& l, Id accountId) {
    auto* a = l.account(accountId);
    if (!a) return kNoId;
    if (isInvestmentAccount(*a)) return a->id;
    if (isSecurityAccount(*a)) {
        auto* p = l.account(a->parentId);
        if (p && isInvestmentAccount(*p)) return p->id;
    }
    return kNoId;
}

std::optional<Id> findHoldingAccount(const Ledger& l, Id inv, Id securityId) {
    for (auto& a : l.accounts())
        if (a.parentId == inv && isSecurityAccount(a) && a.securityId == securityId) return a.id;
    return std::nullopt;
}

Id holdingAccount(Ledger& l, Id inv, Id securityId) {
    if (auto h = findHoldingAccount(l, inv, securityId)) {
        auto* a = l.account(*h);
        if (a && a->hidden) {  // a closed position that is traded again shows up again
            Account c = *a;
            c.hidden = false;
            l.updateAccount(c);
        }
        return *h;
    }
    auto* parent = l.account(inv);
    auto sec = security(l, securityId);
    if (!parent || !sec) fail("That account or security no longer exists.");
    Account a;
    a.parentId = inv;
    a.name = sec->symbol;
    for (auto& s : l.accounts())
        if (s.parentId == inv && lower(s.name) == lower(a.name)) { a.name += " (holding)"; break; }
    a.type = AccountType::Asset;
    a.kind = AccountKind::Security;
    a.onBudget = parent->onBudget;
    a.securityId = securityId;
    a.description = sec->name;
    return l.addAccount(a);
}

namespace {
Id ensureIncome(Ledger& l, const char* name) {
    std::string full = std::string(Ledger::rootName(AccountType::Income)) + ":" + name;
    if (auto* a = l.findAccount(full)) return a->id;
    rootAccount(l, AccountType::Income);
    return l.ensureAccount(full, AccountType::Income);
}
}  // namespace

Id capitalGainsAccount(Ledger& l) { return ensureIncome(l, "Capital Gains"); }
Id dividendsAccount(Ledger& l) { return ensureIncome(l, "Dividends"); }
Id interestAccount(Ledger& l) { return ensureIncome(l, "Interest"); }
Id investmentFeesAccount(Ledger& l) {
    std::string full = std::string(Ledger::rootName(AccountType::Expense)) + ":Investment Fees";
    if (auto* a = l.findAccount(full)) return a->id;
    rootAccount(l, AccountType::Expense);
    return l.ensureAccount(full, AccountType::Expense);
}

// ---------------------------------------------------------------- actions

const char* invActionName(InvAction a) {
    switch (a) {
        case InvAction::Buy: return "Buy";
        case InvAction::Sell: return "Sell";
        case InvAction::Dividend: return "Dividend";
        case InvAction::Reinvest: return "Reinvest";
        case InvAction::Interest: return "Interest";
        case InvAction::Fee: return "Fee";
        case InvAction::TransferIn: return "Transfer in";
        case InvAction::TransferOut: return "Transfer out";
        case InvAction::AddShares: return "Add shares";
        case InvAction::RemoveShares: return "Remove shares";
        case InvAction::Split: return "Stock split";
    }
    return "?";
}

bool actionUsesSecurity(InvAction a) {
    switch (a) {
        case InvAction::Buy: case InvAction::Sell: case InvAction::Dividend: case InvAction::Reinvest:
        case InvAction::AddShares: case InvAction::RemoveShares: case InvAction::Split: return true;
        default: return false;
    }
}
bool actionUsesShares(InvAction a) {
    return a == InvAction::Buy || a == InvAction::Sell || a == InvAction::Reinvest || a == InvAction::AddShares ||
           a == InvAction::RemoveShares;
}
bool isAcquisition(InvAction a) { return a == InvAction::Buy || a == InvAction::Reinvest || a == InvAction::AddShares; }
bool isDisposal(InvAction a) { return a == InvAction::Sell || a == InvAction::RemoveShares; }

namespace {

// ---- stored rows ----
std::optional<InvTxn> loadStored(const Ledger& l, Id txnId) {
    auto st = l.db().prepare(
        "SELECT i.account_id,i.action,i.security_id,i.qty,i.price,i.commission,i.amount,i.other_account_id,i.split_num,"
        "i.split_den,i.lot_txn_id,t.date,t.memo,i.lot_method,i.lot_picks FROM inv_txn i JOIN transactions t ON t.id=i.txn_id "
        "WHERE i.txn_id=?");
    st.bind(1, txnId);
    if (!st.step()) return std::nullopt;
    InvTxn t;
    t.txnId = txnId;
    t.accountId = st.i64(0);
    t.action = static_cast<InvAction>(st.i32(1));
    t.securityId = st.i64(2);
    t.qty = st.i64(3);
    t.price = st.i64(4);
    t.commission = Money(st.i64(5));
    t.amount = Money(st.i64(6));
    t.otherAccountId = st.i64(7);
    t.splitNum = st.i64(8);
    t.splitDen = st.i64(9);
    t.lotTxnId = st.i64(10);
    t.date = Date(st.i32(11));
    t.memo = st.str(12);
    t.lotMethod = st.i32(13);
    t.picks = parseLotPicks(st.str(14));
    return t;
}

void storeRow(Ledger& l, const InvTxn& t) {
    auto st = l.db().prepare(
        "INSERT INTO inv_txn(txn_id,account_id,action,security_id,qty,price,commission,amount,other_account_id,split_num,"
        "split_den,lot_txn_id,lot_method,lot_picks) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(txn_id) DO UPDATE SET "
        "account_id=excluded.account_id,action=excluded.action,security_id=excluded.security_id,qty=excluded.qty,"
        "price=excluded.price,commission=excluded.commission,amount=excluded.amount,other_account_id=excluded.other_account_id,"
        "split_num=excluded.split_num,split_den=excluded.split_den,lot_txn_id=excluded.lot_txn_id,"
        "lot_method=excluded.lot_method,lot_picks=excluded.lot_picks");
    bool disposal = isDisposal(t.action);
    st.bindAll(t.txnId, t.accountId, static_cast<int>(t.action), t.securityId, t.qty, t.price, t.commission.cents,
               t.amount.cents, t.otherAccountId, t.splitNum, t.splitDen, disposal ? t.lotTxnId : kNoId,
               disposal ? std::max(0, t.lotMethod) : 0, disposal ? formatLotPicks(t.picks) : std::string());
    st.run();
}

// ---- replay ----
struct HEvent {
    Id txnId = kNoId;
    Date date;
    int order = 1;               // 0 acquisitions, 1 neutral/split, 2 disposals (same day)
    std::optional<InvTxn> inv;   // stored action
    int64_t qty = 0;             // actual share change in the holding
    Money amount;                // actual money change in the holding
    bool synthetic = false;      // the transaction being previewed
    bool probe = false;          // a dividend: only asks how many shares are held then
};

int orderOf(const std::optional<InvTxn>& inv, int64_t qty) {
    if (inv) {
        if (isAcquisition(inv->action)) return 0;
        if (isDisposal(inv->action)) return 2;
        return 1;
    }
    return qty > 0 ? 0 : qty < 0 ? 2 : 1;
}

bool eventLess(const HEvent& a, const HEvent& b) {
    if (a.date != b.date) return a.date < b.date;
    if (a.order != b.order) return a.order < b.order;
    Id ia = a.txnId == kNoId ? INT64_MAX : a.txnId, ib = b.txnId == kNoId ? INT64_MAX : b.txnId;
    return ia < ib;
}

std::vector<HEvent> holdingEvents(const Ledger& l, Id holding, Id exclude, std::optional<Date> asOf = std::nullopt) {
    std::vector<HEvent> ev;
    auto st = l.db().prepare(
        "SELECT t.id,t.date,SUM(s.quantity),SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "WHERE s.account_id=? AND t.date<=? GROUP BY t.id");
    st.bindAll(holding, asOf ? asOf->ymd : 99991231);
    while (st.step()) {
        HEvent e;
        e.txnId = st.i64(0);
        if (e.txnId == exclude) continue;
        e.date = Date(st.i32(1));
        e.qty = st.i64(2);
        e.amount = Money(st.i64(3));
        ev.push_back(e);
    }
    for (auto& e : ev) {
        e.inv = loadStored(l, e.txnId);
        e.order = orderOf(e.inv, e.qty);
    }
    std::sort(ev.begin(), ev.end(), eventLess);
    return ev;
}

int64_t lotShares(const std::vector<Lot>& lots) {
    int64_t s = 0;
    for (auto& x : lots) s += x.qty;
    return s;
}

// Cost per share comparison without rounding: a.cost / a.qty <=> b.cost / b.qty.
int compareCostPerShare(const Lot& a, const Lot& b) {
    if (a.qty <= 0 || b.qty <= 0) return a.qty <= 0 ? (b.qty <= 0 ? 0 : -1) : 1;
#if defined(_MSC_VER)
    int64_t xh, yh;
    uint64_t xl = static_cast<uint64_t>(_mul128(a.cost.cents, b.qty, &xh));
    uint64_t yl = static_cast<uint64_t>(_mul128(b.cost.cents, a.qty, &yh));
    if (xh != yh) return xh < yh ? -1 : 1;
    return xl < yl ? -1 : xl > yl ? 1 : 0;
#else
    __int128 x = static_cast<__int128>(a.cost.cents) * b.qty, y = static_cast<__int128>(b.cost.cents) * a.qty;
    return x < y ? -1 : x > y ? 1 : 0;
#endif
}

// Takes `need` shares from the lots: the picks of `rule` when it has some (specific
// identification), else its one chosen lot, else by its method (FIFO when rule is null).
// Returns false (and a reason) when there are not enough shares.
bool consume(std::vector<Lot>& lots, int64_t need, const InvTxn* rule, Money& basis, std::vector<Lot>& used, std::string& why) {
    basis = Money();
    used.clear();
    if (need <= 0) return true;
    auto take = [&](Lot& lot, int64_t n) {
        Money part = n == lot.qty ? lot.cost : Money(mulDivRound(lot.cost.cents, n, lot.qty));
        lot.qty -= n;
        lot.cost -= part;
        basis += part;
        used.push_back({lot.txnId, lot.date, n, part});
    };
    auto findLot = [&](Id id) { return std::find_if(lots.begin(), lots.end(), [&](const Lot& x) { return x.txnId == id; }); };
    if (rule && !rule->picks.empty()) {
        int64_t sum = 0;
        for (auto& p : rule->picks) {
            if (p.qty <= 0) { why = "Each lot needs a number of shares above zero."; return false; }
            sum += p.qty;
        }
        if (sum != need) {
            why = "The lots chosen add up to " + formatQty(sum) + " shares, but the sale is " + formatQty(need) + ".";
            return false;
        }
        for (auto& p : rule->picks) {
            auto it = findLot(p.lotTxnId);
            if (it == lots.end()) { why = "A chosen lot is not held on that date."; return false; }
            if (it->qty < p.qty) {
                why = "The lot bought " + it->date.us() + " holds only " + formatQty(it->qty) + " shares then.";
                return false;
            }
        }
        for (auto& p : rule->picks) take(*findLot(p.lotTxnId), p.qty);
    } else if (rule && rule->lotTxnId != kNoId) {
        auto it = findLot(rule->lotTxnId);
        if (it == lots.end()) {
            why = "The chosen lot is no longer held.";
            return false;
        }
        if (it->qty < need) {
            why = "The chosen lot holds only " + formatQty(it->qty) + " shares.";
            return false;
        }
        take(*it, need);
    } else {
        if (lotShares(lots) < need) {
            why = "only " + formatQty(lotShares(lots)) + " held";
            return false;
        }
        LotMethod m = rule && rule->lotMethod > 0 && rule->lotMethod < kLotMethodCount ? static_cast<LotMethod>(rule->lotMethod) : LotMethod::FIFO;
        std::vector<size_t> order(lots.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        if (m == LotMethod::LIFO) std::reverse(order.begin(), order.end());
        else if (m == LotMethod::HighestCost)
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return compareCostPerShare(lots[a], lots[b]) > 0; });
        else if (m == LotMethod::LowestCost)
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return compareCostPerShare(lots[a], lots[b]) < 0; });
        int64_t left = need;
        for (size_t i : order) {
            if (left == 0) break;
            int64_t n = std::min(left, lots[i].qty);
            if (n > 0) take(lots[i], n);
            left -= n;
        }
    }
    lots.erase(std::remove_if(lots.begin(), lots.end(), [](const Lot& x) { return x.qty == 0 && x.cost.isZero(); }), lots.end());
    return true;
}

// Acquisition cost of an action (what the holding's money balance grows by).
Money acquisitionCost(const InvTxn& t) {
    switch (t.action) {
        case InvAction::Buy: return valueOf(t.qty, t.price) + t.commission;
        case InvAction::Reinvest: return t.amount;
        case InvAction::AddShares: return !t.amount.isZero() || t.price == 0 ? t.amount : valueOf(t.qty, t.price);
        default: return Money();
    }
}

// The effect of one event during replay.
struct Applied {
    Money basis;                 // disposals: basis removed
    std::vector<Lot> used;
    int64_t splitDelta = 0;      // splits: share change
    int64_t sharesBefore = 0, sharesAfter = 0;
    std::vector<Lot> lotsBefore;
};

// Applies one event to the lots. False with a reason when it oversells.
bool applyEvent(const HEvent& e, std::vector<Lot>& lots, Applied& out, std::string& why) {
    out = Applied();
    out.sharesBefore = lotShares(lots);
    out.lotsBefore = lots;
    if (e.inv) {
        const InvTxn& t = *e.inv;
        if (isAcquisition(t.action)) {
            lots.push_back({e.txnId, e.date, e.synthetic ? t.qty : e.qty, e.synthetic ? acquisitionCost(t) : e.amount});
        } else if (isDisposal(t.action)) {
            if (!consume(lots, t.qty, &t, out.basis, out.used, why)) return false;
        } else if (t.action == InvAction::Split) {
            int64_t before = lotShares(lots);
            if (t.splitNum > 0 && t.splitDen > 0)
                for (auto& lot : lots) lot.qty = mulDivRound(lot.qty, t.splitNum, t.splitDen);
            out.splitDelta = lotShares(lots) - before;
        } else if (!e.amount.isZero() && !lots.empty()) {
            lots.back().cost += e.amount;
        }
    } else {
        // a transaction made elsewhere: follow its splits
        if (e.qty > 0) {
            lots.push_back({e.txnId, e.date, e.qty, e.amount});
        } else if (e.qty < 0) {
            std::string ignore;
            if (!consume(lots, -e.qty, nullptr, out.basis, out.used, ignore)) lots.clear();
            Money diff = -e.amount - out.basis;  // what it actually removed vs FIFO
            if (!lots.empty()) lots.front().cost -= diff;
        } else if (!e.amount.isZero() && !lots.empty()) {
            lots.back().cost += e.amount;
        }
    }
    out.sharesAfter = lotShares(lots);
    return true;
}

std::string describe(const Ledger& l, const InvTxn& t) {
    std::string sym = upper(trim(t.newSymbol));
    if (auto s = security(l, t.securityId)) sym = s->symbol;
    auto other = [&]() -> std::string {
        auto* a = l.account(t.otherAccountId);
        return a ? a->name : std::string("another account");
    };
    switch (t.action) {
        case InvAction::Buy: return "Buy " + formatQty(t.qty) + " " + sym + " @ " + formatPrice(t.price);
        case InvAction::Sell: return "Sell " + formatQty(t.qty) + " " + sym + " @ " + formatPrice(t.price);
        case InvAction::Dividend: return sym.empty() ? "Dividend" : "Dividend " + sym;
        case InvAction::Reinvest: return "Reinvest dividend " + formatQty(t.qty) + " " + sym;
        case InvAction::Interest: return "Interest";
        case InvAction::Fee: return "Fee";
        case InvAction::TransferIn: return "Transfer from " + other();
        case InvAction::TransferOut: return "Transfer to " + other();
        case InvAction::AddShares: return "Add " + formatQty(t.qty) + " " + sym;
        case InvAction::RemoveShares: return "Remove " + formatQty(t.qty) + " " + sym;
        case InvAction::Split:
            return "Stock split " + std::to_string(t.splitNum) + "-for-" + std::to_string(t.splitDen) + " " + sym;
    }
    return "";
}

// One posting by role, before account ids are known.
enum class Role { Cash, Holding, Gains, Dividends, Interest, Fees, Other, Offset };
struct Post {
    Role role;
    Money amount;
    int64_t qty = 0;
};

std::vector<Post> postsFor(const InvTxn& t, Money basis, int64_t splitDelta) {
    std::vector<Post> p;
    switch (t.action) {
        case InvAction::Buy: {
            Money cost = acquisitionCost(t);
            p = {{Role::Holding, cost, t.qty}, {Role::Cash, -cost}};
            break;
        }
        case InvAction::Sell: {
            Money net = valueOf(t.qty, t.price) - t.commission;
            Money gain = net - basis;
            p = {{Role::Cash, net}, {Role::Holding, -basis, -t.qty}};
            if (!gain.isZero()) p.push_back({Role::Gains, -gain});
            break;
        }
        case InvAction::Dividend: p = {{Role::Cash, t.amount}, {Role::Dividends, -t.amount}}; break;
        case InvAction::Reinvest: p = {{Role::Holding, t.amount, t.qty}, {Role::Dividends, -t.amount}}; break;
        case InvAction::Interest: p = {{Role::Cash, t.amount}, {Role::Interest, -t.amount}}; break;
        case InvAction::Fee: p = {{Role::Cash, -t.amount}, {Role::Fees, t.amount}}; break;
        case InvAction::TransferIn: p = {{Role::Cash, t.amount}, {Role::Other, -t.amount}}; break;
        case InvAction::TransferOut: p = {{Role::Cash, -t.amount}, {Role::Other, t.amount}}; break;
        case InvAction::AddShares: {
            Money cost = acquisitionCost(t);
            p = {{Role::Holding, cost, t.qty}, {Role::Offset, -cost}};
            break;
        }
        case InvAction::RemoveShares: p = {{Role::Holding, -basis, -t.qty}, {Role::Offset, basis}}; break;
        case InvAction::Split: p = {{Role::Holding, Money(), splitDelta}}; break;
    }
    return p;
}

Money cashEffectOf(const std::vector<Post>& p) {
    Money m;
    for (auto& x : p)
        if (x.role == Role::Cash) m += x.amount;
    return m;
}

// Resolves roles to accounts, creating holding/income accounts as needed.
Id roleAccount(Ledger& l, const InvTxn& t, Role r) {
    switch (r) {
        case Role::Cash: return t.accountId;
        case Role::Holding: return holdingAccount(l, t.accountId, t.securityId);
        case Role::Gains: return t.otherAccountId && t.action != InvAction::Sell ? t.otherAccountId : capitalGainsAccount(l);
        case Role::Dividends: return t.otherAccountId ? t.otherAccountId : dividendsAccount(l);
        case Role::Interest: return t.otherAccountId ? t.otherAccountId : interestAccount(l);
        case Role::Fees: return t.otherAccountId ? t.otherAccountId : investmentFeesAccount(l);
        case Role::Other: return t.otherAccountId;
        case Role::Offset: return t.otherAccountId ? t.otherAccountId : openingBalancesAccount(l);
    }
    return kNoId;
}

std::string roleName(const Ledger& l, const InvTxn& t, Role r) {
    auto named = [&](Id id, const char* fallback) {
        auto* a = l.account(id);
        return a ? a->fullName : std::string(fallback);
    };
    switch (r) {
        case Role::Cash: return named(t.accountId, "Cash") + " (cash)";
        case Role::Holding: {
            if (auto h = findHoldingAccount(l, t.accountId, t.securityId)) return named(*h, "");
            auto s = security(l, t.securityId);
            return named(t.accountId, "") + ":" + (s ? s->symbol : upper(trim(t.newSymbol)));
        }
        case Role::Gains: return "Income:Capital Gains";
        case Role::Dividends: return t.otherAccountId ? named(t.otherAccountId, "") : "Income:Dividends";
        case Role::Interest: return t.otherAccountId ? named(t.otherAccountId, "") : "Income:Interest";
        case Role::Fees: return t.otherAccountId ? named(t.otherAccountId, "") : "Expenses:Investment Fees";
        case Role::Other: return named(t.otherAccountId, "?");
        case Role::Offset: return t.otherAccountId ? named(t.otherAccountId, "") : "Equity:Opening Balances";
    }
    return "";
}

Transaction buildTxn(Ledger& l, const InvTxn& t, Money basis, int64_t splitDelta) {
    Transaction x;
    x.id = t.txnId;
    x.date = t.date;
    x.memo = t.memo;
    std::string desc = describe(l, t);
    for (auto& p : postsFor(t, basis, splitDelta)) {
        Split s;
        s.accountId = roleAccount(l, t, p.role);
        s.amount = p.amount;
        s.quantity = p.qty;
        s.memo = desc;
        x.splits.push_back(s);
    }
    return x;
}

// Same postings (accounts, amounts, quantities), ignoring order and memos.
bool samePostings(const Transaction& a, const Transaction& b) {
    auto key = [](const Transaction& t) {
        std::multiset<std::tuple<Id, int64_t, int64_t>> k;
        for (auto& s : t.splits) k.insert({s.accountId, s.amount.cents, s.quantity});
        return k;
    };
    return key(a) == key(b);
}

std::string dateText(Date d) { return d.us(); }

std::string symbolOf(const Ledger& l, Id sec) {
    auto s = security(l, sec);
    return s ? s->symbol : std::string("shares");
}

// Cash (own splits) of an investment account: (date, txn id, amount) of every transaction.
struct CashMove {
    Date date;
    Id txnId;
    Money amount;
};
std::vector<CashMove> cashMoves(const Ledger& l, Id acct, Id exclude) {
    std::vector<CashMove> out;
    auto st = l.db().prepare(
        "SELECT t.date,t.id,SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=? "
        "GROUP BY t.id ORDER BY t.date,t.id");
    st.bind(1, acct);
    while (st.step()) {
        CashMove m{Date(st.i32(0)), st.i64(1), Money(st.i64(2))};
        if (m.txnId != exclude) out.push_back(m);
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------- preview

namespace {
// Fills in how a disposal chooses lots when the caller left it open (lotMethod -1): an edit keeps
// what the sale uses (its method, and its hand-picked lots while they still add up to the
// shares), a new sale takes the account's default. Other actions carry no lot choice.
void resolveLotChoice(const Ledger& l, InvTxn& t) {
    if (!isDisposal(t.action)) {
        t.lotTxnId = kNoId;
        t.lotMethod = 0;
        t.picks.clear();
        return;
    }
    if (t.lotMethod >= 0) return;
    if (t.txnId != kNoId) {
        if (auto old = loadStored(l, t.txnId); old && isDisposal(old->action) && old->accountId == t.accountId && old->securityId == t.securityId) {
            t.lotMethod = old->lotMethod;
            if (t.picks.empty() && t.lotTxnId == kNoId && !old->picks.empty()) {
                int64_t sum = 0;
                for (auto& x : old->picks) sum += x.qty;
                if (sum == t.qty) t.picks = old->picks;
            }
            return;
        }
    }
    t.lotMethod = static_cast<int>(accountLotMethod(l, t.accountId));
}
}  // namespace

InvPreview previewInvTxn(const Ledger& l, const InvTxn& tIn) {
    InvPreview p;
    InvTxn t = tIn;
    auto* acct = l.account(t.accountId);
    if (!acct || !isInvestmentAccount(*acct)) { p.error = "Choose an investment account."; return p; }
    resolveLotChoice(l, t);
    if (isDisposal(t.action)) {
        p.lotMethod = static_cast<LotMethod>(std::clamp(t.lotMethod, 0, kLotMethodCount - 1));
        p.lotsPicked = !t.picks.empty();
    }
    if (!t.date.valid()) { p.error = "Enter the date as mm/dd/yyyy."; return p; }
    std::optional<Security> sec;
    bool newSec = false;
    if (actionUsesSecurity(t.action)) {
        sec = security(l, t.securityId);
        if (!sec && !trim(t.newSymbol).empty()) {
            // a security that will be created with the transaction: nothing is held yet
            sec = Security{kNoId, upper(trim(t.newSymbol)), "", SecurityType::Stock, ""};
            newSec = true;
        }
        if (!sec) { p.error = "Enter the security's symbol, e.g. AAPL."; return p; }
    }
    switch (t.action) {
        case InvAction::Buy:
        case InvAction::Sell:
            if (t.qty <= 0) { p.error = "Enter how many shares."; return p; }
            if (t.price <= 0) { p.error = "Enter the price per share."; return p; }
            if (t.commission.isNegative()) { p.error = "The commission can't be negative."; return p; }
            break;
        case InvAction::Reinvest:
            if (t.amount.cents <= 0) { p.error = "Enter the dividend amount."; return p; }
            if (t.qty <= 0 && t.price > 0) t.qty = mulDivRound(t.amount.cents, kQtyScale * kPriceScale / 100, t.price);
            if (t.qty <= 0) { p.error = "Enter the shares bought (or the price per share)."; return p; }
            if (t.price <= 0) t.price = priceOf(t.amount, t.qty);
            break;
        case InvAction::Dividend:
        case InvAction::Interest:
        case InvAction::Fee:
        case InvAction::TransferIn:
        case InvAction::TransferOut:
            if (t.amount.cents <= 0) { p.error = "Enter the amount."; return p; }
            break;
        case InvAction::AddShares:
            if (t.qty <= 0) { p.error = "Enter how many shares."; return p; }
            if (t.amount.isNegative()) { p.error = "The cost basis can't be negative."; return p; }
            break;
        case InvAction::RemoveShares:
            if (t.qty <= 0) { p.error = "Enter how many shares."; return p; }
            break;
        case InvAction::Split:
            if (t.splitNum <= 0 || t.splitDen <= 0) { p.error = "Enter the split ratio, e.g. 2 for 1."; return p; }
            if (t.splitNum == t.splitDen) { p.error = "A split changes the number of shares: the two numbers must differ."; return p; }
            break;
    }
    if (t.action == InvAction::TransferIn || t.action == InvAction::TransferOut) {
        auto* o = l.account(t.otherAccountId);
        if (!o) { p.error = t.action == InvAction::TransferIn ? "Choose where the money comes from." : "Choose where the money goes."; return p; }
        if (o->id == t.accountId || investmentAccountOf(l, o->id) == t.accountId) { p.error = "Choose a different account."; return p; }
        if (isSecurityAccount(*o)) { p.error = "Transfer cash to or from a cash account, not a holding."; return p; }
    } else if (t.otherAccountId != kNoId && !l.account(t.otherAccountId)) {
        p.error = "That account no longer exists.";
        return p;
    }

    // ---- shares and basis: replay the holding with this transaction in place ----
    Money basis;
    int64_t splitDelta = 0;
    if (sec) {
        std::vector<HEvent> ev;
        if (auto h = newSec ? std::nullopt : findHoldingAccount(l, t.accountId, t.securityId)) ev = holdingEvents(l, *h, t.txnId);
        HEvent me;
        me.txnId = t.txnId;
        me.date = t.date;
        me.inv = t;
        me.synthetic = true;
        me.order = orderOf(me.inv, 0);
        ev.insert(std::upper_bound(ev.begin(), ev.end(), me, eventLess), me);
        std::vector<Lot> lots;
        bool mine = false;
        for (auto& e : ev) {
            Applied a;
            std::string why;
            bool ok = applyEvent(e, lots, a, why);
            if (e.synthetic) {
                mine = true;
                p.sharesBefore = a.sharesBefore;
                p.lotsAvailable = a.lotsBefore;
                if (!ok) {
                    if (t.lotTxnId != kNoId || !t.picks.empty()) p.error = why;
                    else
                        p.error = "You hold " + formatQty(a.sharesBefore) + " " + sec->symbol + " on " + dateText(t.date) +
                                  ", so you can't " + (t.action == InvAction::Sell ? "sell " : "remove ") + formatQty(t.qty) + ".";
                    return p;
                }
                basis = isDisposal(t.action) ? a.basis : acquisitionCost(t);
                p.lotsUsed = a.used;
                splitDelta = a.splitDelta;
                p.sharesAfter = a.sharesAfter;
                if (t.action == InvAction::Split && a.sharesBefore == 0) {
                    p.error = "No " + sec->symbol + " shares are held on " + dateText(t.date) + " to split.";
                    return p;
                }
                if (t.action == InvAction::Dividend || t.action == InvAction::Reinvest) {
                    // a dividend from a security not held is allowed (ex-date before a sale) but unusual
                }
                continue;
            }
            if (!ok && mine) {
                p.error = "This would leave the " + std::string(e.inv && e.inv->action == InvAction::RemoveShares ? "removal" : "sale") +
                          " on " + dateText(e.date) + " without enough " + sec->symbol + " shares (" + why +
                          "). Change or delete that one first.";
                return p;
            }
        }
    }
    // An edit that moves a transaction away from another holding must leave that one valid too.
    if (t.txnId != kNoId) {
        if (auto old = loadStored(l, t.txnId); old && actionUsesSecurity(old->action) &&
                                               (old->securityId != t.securityId || old->accountId != t.accountId)) {
            if (auto h = findHoldingAccount(l, old->accountId, old->securityId)) {
                std::vector<Lot> lots;
                for (auto& e : holdingEvents(l, *h, t.txnId)) {
                    Applied a;
                    std::string why;
                    if (!applyEvent(e, lots, a, why)) {
                        p.error = "Without this transaction the sale on " + dateText(e.date) + " would not have enough " +
                                  symbolOf(l, old->securityId) + " shares (" + why + ").";
                        return p;
                    }
                }
            }
        }
    }

    // ---- amounts ----
    auto posts = postsFor(t, basis, splitDelta);
    p.description = describe(l, t);
    p.gross = actionUsesShares(t.action) && t.price > 0 ? valueOf(t.qty, t.price) : Money();
    if (t.action == InvAction::Sell) {
        Money net = p.gross - t.commission;
        if (net.isNegative()) { p.error = "The commission is larger than the proceeds."; return p; }
        p.gain = net - basis;
    }
    p.basis = basis;
    p.cashEffect = cashEffectOf(posts);
    for (auto& x : posts) p.lines.push_back({roleName(l, t, x.role), x.amount, x.qty});

    // ---- cash on that date, and the lowest it goes from then on ----
    auto moves = cashMoves(l, t.accountId, t.txnId);
    Money run, runOld;
    Money lowNew(INT64_MAX), lowOld(INT64_MAX);
    Date lowDate;
    bool placed = false;
    auto settle = [&](Date d) {
        if (d < t.date) return;
        if (run < lowNew) { lowNew = run; lowDate = d; }
        if (runOld < lowOld) lowOld = runOld;
    };
    for (size_t i = 0; i < moves.size(); ++i) {
        auto& m = moves[i];
        if (!placed && m.date > t.date) {
            p.cashBefore = run;
            run += p.cashEffect;
            p.cashAfter = run;
            placed = true;
            settle(t.date);
        }
        run += m.amount;
        runOld += m.amount;
        if (i + 1 == moves.size() || moves[i + 1].date != m.date) settle(m.date);
    }
    if (!placed) {
        p.cashBefore = run;
        run += p.cashEffect;
        p.cashAfter = run;
        settle(t.date);
    }
    p.cashLowest = lowNew;
    p.cashLowestDate = lowDate;
    if (lowNew.isNegative() && lowNew < lowOld) {
        if (lowDate == t.date)
            p.warning = "Cash would go negative: " + p.cashAfter.format() + " after this on " + dateText(t.date) + ".";
        else
            p.warning = "Cash would go negative: " + lowNew.format() + " on " + dateText(lowDate) + ".";
        p.warning += " Record a transfer in first, or save it anyway.";
    }
    return p;
}

// ---------------------------------------------------------------- rebuild

namespace {
// Why replaying event `e` failed: "The sale on 10/07/2026 would sell 5 AAPL, but only 0 held."
std::string oversold(const HEvent& e, const std::string& sym, const std::string& why) {
    bool removal = e.inv && e.inv->action == InvAction::RemoveShares;
    return "The " + std::string(removal ? "removal" : "sale") + " on " + dateText(e.date) + " would " + (removal ? "remove " : "sell ") +
           formatQty(e.inv ? e.inv->qty : -e.qty) + " " + sym + ", but " +
           (why.rfind("only", 0) == 0 ? why : "the shares are not there (" + why + ")") + ".";
}
}  // namespace

void rebuildHolding(Ledger& l, Id holding) {
    auto* h = l.account(holding);
    if (!h || !isSecurityAccount(*h)) return;
    std::string sym = symbolOf(l, h->securityId);
    std::vector<Lot> lots;
    for (auto& e : holdingEvents(l, holding, kNoId)) {
        Applied a;
        std::string why;
        if (!applyEvent(e, lots, a, why)) fail(oversold(e, sym, why));
        if (!e.inv) continue;
        const InvTxn& t = *e.inv;
        if (!isDisposal(t.action) && t.action != InvAction::Split) continue;
        auto cur = l.transaction(e.txnId);
        if (!cur) continue;
        InvTxn tt = t;
        tt.date = cur->date;
        tt.memo = cur->memo;
        Transaction want = buildTxn(l, tt, a.basis, a.splitDelta);
        if (samePostings(*cur, want)) continue;
        want.num = cur->num;
        want.payee = cur->payee;
        l.updateTransaction(want);
    }
}

namespace {
std::vector<Id> holdingsTouched(const Ledger& l, Id txnId) {
    std::vector<Id> out;
    if (auto t = l.transaction(txnId))
        for (auto& s : t->splits)
            if (auto* a = l.account(s.accountId); a && isSecurityAccount(*a) &&
                                                   std::find(out.begin(), out.end(), a->id) == out.end())
                out.push_back(a->id);
    return out;
}

Id writeInvTxn(Ledger& l, InvTxn t, bool allowWarning, bool edit) {
    if (t.action == InvAction::Reinvest) {
        if (t.qty <= 0 && t.price > 0) t.qty = mulDivRound(t.amount.cents, kQtyScale * kPriceScale / 100, t.price);
        if (t.price <= 0 && t.qty > 0) t.price = priceOf(t.amount, t.qty);
    }
    if (t.action == InvAction::AddShares && t.amount.isZero() && t.price > 0) t.amount = valueOf(t.qty, t.price);
    if (!actionUsesSecurity(t.action)) t.securityId = kNoId;
    resolveLotChoice(l, t);
    InvPreview p = previewInvTxn(l, t);
    if (!p.ok()) fail(p.error);
    if (!p.warning.empty() && !allowWarning) fail(p.warning);
    DbTxn tx(l.db());
    std::vector<Id> rebuild;
    if (edit) {
        auto before = l.transaction(t.txnId);
        if (!before) fail("That transaction no longer exists.");
        rebuild = holdingsTouched(l, t.txnId);
        Transaction x = buildTxn(l, t, p.basis, 0);
        x.num = before->num;
        // keep the payee of a transfer entered elsewhere
        x.payee = before->payee;
        if (t.action == InvAction::Split) x = buildTxn(l, t, Money(), p.sharesAfter - p.sharesBefore);
        l.updateTransaction(x);
    } else {
        Transaction x = buildTxn(l, t, p.basis, t.action == InvAction::Split ? p.sharesAfter - p.sharesBefore : 0);
        x.id = kNoId;
        l.addTransaction(x);
        t.txnId = x.id;
    }
    storeRow(l, t);
    for (Id h : holdingsTouched(l, t.txnId))
        if (std::find(rebuild.begin(), rebuild.end(), h) == rebuild.end()) rebuild.push_back(h);
    for (Id h : rebuild) rebuildHolding(l, h);
    tx.commit();
    l.touch();
    return t.txnId;
}
}  // namespace

// A failed write rolled back in SQLite, but accounts created on the way are still in the
// Ledger's cache: re-read it before passing the error on.
template <class F>
auto guarded(Ledger& l, F&& f) -> decltype(f()) {
    try {
        return f();
    } catch (...) {
        l.reload();
        throw;
    }
}

Id recordInvTxn(Ledger& l, InvTxn t, bool allowWarning) {
    t.txnId = kNoId;
    return guarded(l, [&] { return writeInvTxn(l, t, allowWarning, false); });
}

void editInvTxn(Ledger& l, InvTxn t, bool allowWarning) {
    if (t.txnId == kNoId || !l.transaction(t.txnId)) fail("That transaction no longer exists.");
    guarded(l, [&] { writeInvTxn(l, t, allowWarning, true); });
}

namespace {
std::string deleteRefusal(const std::string& why) { return "It can't be deleted: " + why + " Delete or change that one first."; }
}  // namespace

std::string deleteInvTxnRefusal(const Ledger& l, Id txnId) {
    if (!l.transaction(txnId)) return "That transaction no longer exists.";
    for (Id h : holdingsTouched(l, txnId)) {
        auto* a = l.account(h);
        std::string sym = symbolOf(l, a ? a->securityId : kNoId);
        std::vector<Lot> lots;
        for (auto& e : holdingEvents(l, h, txnId)) {
            Applied ap;
            std::string why;
            if (!applyEvent(e, lots, ap, why)) return deleteRefusal(oversold(e, sym, why));
        }
    }
    return {};
}

void deleteInvTxn(Ledger& l, Id txnId) {
    if (!l.transaction(txnId)) fail("That transaction no longer exists.");
    auto touched = holdingsTouched(l, txnId);
    guarded(l, [&] {
        DbTxn tx(l.db());
        l.deleteTransaction(txnId);
        try {
            for (Id h : touched) rebuildHolding(l, h);
        } catch (const std::invalid_argument& e) {
            fail(deleteRefusal(e.what()));
        }
        tx.commit();
        l.touch();
    });
}

// ---------------------------------------------------------------- orphaned income

namespace {

// Shares of `sec` held in `inv` just before each of its dividends and reinvestments, replaying
// the holding without `exclude` and with `extra` (when it is a share event of that holding).
std::map<Id, int64_t> sharesAtIncome(const Ledger& l, Id inv, Id sec, Id exclude, const std::optional<InvTxn>& extra) {
    std::vector<HEvent> ev;
    if (auto h = findHoldingAccount(l, inv, sec)) ev = holdingEvents(l, *h, exclude);
    if (extra && extra->accountId == inv && extra->securityId == sec && extra->date.valid() &&
        (actionUsesShares(extra->action) || extra->action == InvAction::Split)) {
        InvTxn t = *extra;
        if (t.action == InvAction::Reinvest && t.qty <= 0 && t.price > 0)
            t.qty = mulDivRound(t.amount.cents, kQtyScale * kPriceScale / 100, t.price);
        HEvent me;
        me.txnId = t.txnId;
        me.date = t.date;
        me.inv = t;
        me.synthetic = true;
        me.order = orderOf(me.inv, 0);
        ev.push_back(me);
    }
    auto st = l.db().prepare("SELECT txn_id FROM inv_txn WHERE account_id=? AND security_id=? AND action=?");
    st.bindAll(inv, sec, static_cast<int>(InvAction::Dividend));
    std::vector<Id> divs;
    while (st.step()) divs.push_back(st.i64(0));
    for (Id id : divs) {
        if (id == exclude) continue;
        auto d = loadStored(l, id);
        if (!d) continue;
        HEvent e;
        e.txnId = id;
        e.date = d->date;
        e.inv = d;
        e.order = 1;
        e.probe = true;
        ev.push_back(e);
    }
    std::sort(ev.begin(), ev.end(), eventLess);
    std::map<Id, int64_t> out;
    std::vector<Lot> lots;
    for (auto& e : ev) {
        if (e.probe) { out[e.txnId] = lotShares(lots); continue; }
        if (!e.synthetic && e.inv && e.inv->action == InvAction::Reinvest) out[e.txnId] = lotShares(lots);
        Applied a;
        std::string why;
        applyEvent(e, lots, a, why);  // an oversell is refused elsewhere; here it just takes nothing
    }
    return out;
}

// Pairs (investment account, security) whose holding a transaction touches now.
std::set<std::pair<Id, Id>> holdingsOf(const Ledger& l, Id txnId) {
    std::set<std::pair<Id, Id>> out;
    if (txnId == kNoId) return out;
    if (auto old = loadStored(l, txnId); old && actionUsesSecurity(old->action) && old->securityId != kNoId)
        out.insert({old->accountId, old->securityId});
    for (Id h : holdingsTouched(l, txnId))
        if (auto* a = l.account(h)) out.insert({a->parentId, a->securityId});
    return out;
}

std::vector<OrphanedIncome> orphaned(const Ledger& l, const std::set<std::pair<Id, Id>>& pairs, Id exclude,
                                     const std::optional<InvTxn>& extra) {
    std::vector<OrphanedIncome> out;
    for (auto& [inv, sec] : pairs) {
        auto before = sharesAtIncome(l, inv, sec, kNoId, std::nullopt);
        auto after = sharesAtIncome(l, inv, sec, exclude, extra);
        for (auto& [id, held] : after) {
            auto it = before.find(id);
            if (held != 0 || it == before.end() || it->second <= 0) continue;
            auto t = loadStored(l, id);
            if (!t) continue;
            out.push_back({id, t->date, t->action, sec, symbolOf(l, sec), t->amount});
        }
    }
    std::sort(out.begin(), out.end(), [](const OrphanedIncome& a, const OrphanedIncome& b) {
        return a.date != b.date ? a.date < b.date : a.txnId < b.txnId;
    });
    return out;
}

}  // namespace

std::vector<OrphanedIncome> incomeOrphanedBy(const Ledger& l, const InvTxn& t) {
    auto pairs = holdingsOf(l, t.txnId);
    if (actionUsesSecurity(t.action) && t.securityId != kNoId) pairs.insert({t.accountId, t.securityId});
    return orphaned(l, pairs, t.txnId, t);
}

std::vector<OrphanedIncome> incomeOrphanedByDelete(const Ledger& l, Id txnId) {
    return orphaned(l, holdingsOf(l, txnId), txnId, std::nullopt);
}

// ---------------------------------------------------------------- reading

std::optional<InvTxn> invTxn(const Ledger& l, Id txnId, Id accountId) {
    auto t = l.transaction(txnId);
    if (!t) return std::nullopt;
    Money cash;
    bool touches = false;
    Id holding = kNoId;
    int64_t qty = 0;
    Money hAmt;
    for (auto& s : t->splits) {
        if (s.accountId == accountId) { cash += s.amount; touches = true; continue; }
        auto* a = l.account(s.accountId);
        if (a && isSecurityAccount(*a) && a->parentId == accountId) {
            touches = true;
            holding = a->id;
            qty += s.quantity;
            hAmt += s.amount;
        }
    }
    if (!touches) return std::nullopt;
    if (auto st = loadStored(l, txnId)) {
        st->date = t->date;
        st->memo = t->memo;
        // a transfer edited from the other register: its amount is what the splits say
        if (st->action == InvAction::TransferIn || st->action == InvAction::TransferOut) st->amount = cash.abs();
        return st;
    }
    InvTxn x;
    x.txnId = txnId;
    x.accountId = accountId;
    x.date = t->date;
    x.memo = t->memo;
    Id other = kNoId;
    for (auto& s : t->splits)
        if (s.accountId != accountId && s.accountId != holding) { other = s.accountId; break; }
    x.otherAccountId = other;
    if (holding != kNoId) {
        auto* h = l.account(holding);
        x.securityId = h ? h->securityId : kNoId;
        x.qty = qty < 0 ? -qty : qty;
        if (qty >= 0) {
            x.action = InvAction::AddShares;
            x.amount = hAmt;
        } else {
            x.action = InvAction::RemoveShares;
        }
        return x;
    }
    auto* o = l.account(other);
    x.amount = cash.abs();
    if (o && o->type == AccountType::Income && cash.cents > 0) {
        x.action = lower(o->name).find("div") != std::string::npos ? InvAction::Dividend : InvAction::Interest;
    } else if (o && o->type == AccountType::Expense && cash.cents < 0) {
        x.action = InvAction::Fee;
    } else {
        x.action = cash.cents >= 0 ? InvAction::TransferIn : InvAction::TransferOut;
    }
    return x;
}

std::vector<InvRegisterRow> investmentRegister(const Ledger& l, Id inv) {
    std::vector<InvRegisterRow> rows;
    auto* acct = l.account(inv);
    if (!acct) return rows;
    std::set<Id> accts{inv};
    for (auto& a : l.accounts())
        if (a.parentId == inv && isSecurityAccount(a)) accts.insert(a.id);
    std::string in;
    for (Id a : accts) in += (in.empty() ? "" : ",") + std::to_string(a);
    std::vector<Id> ids;
    {
        auto st = l.db().prepare("SELECT DISTINCT s.txn_id FROM splits s WHERE s.account_id IN (" + in + ")");
        while (st.step()) ids.push_back(st.i64(0));
    }
    for (Id id : ids) {
        auto t = l.transaction(id);
        auto x = invTxn(l, id, inv);
        if (!t || !x) continue;
        InvRegisterRow r;
        r.txnId = id;
        r.date = t->date;
        r.action = x->action;
        r.stored = loadStored(l, id).has_value();
        r.securityId = x->securityId;
        if (auto s = security(l, x->securityId)) r.symbol = s->symbol;
        r.price = x->price;
        r.commission = x->commission;
        r.amount = x->amount;
        r.otherAccountId = x->otherAccountId;
        Money hAmt;
        for (auto& s : t->splits) {
            if (s.accountId == inv) r.cashEffect += s.amount;
            else if (accts.count(s.accountId)) { r.qty += s.quantity; hAmt += s.amount; }
        }
        if (r.action == InvAction::Sell) r.gain = r.cashEffect + hAmt;
        if (r.action == InvAction::Reinvest || r.action == InvAction::AddShares) r.amount = hAmt;
        if (r.action == InvAction::Buy) r.amount = -r.cashEffect;
        if (r.action == InvAction::Sell) r.amount = r.cashEffect;
        r.description = r.stored ? describe(l, *x) : (t->payee.empty() ? (t->splits.empty() ? "" : t->splits.front().memo) : t->payee);
        if (r.description.empty()) r.description = describe(l, *x);
        if (!t->memo.empty() && r.stored) r.description += " \xC2\xB7 " + t->memo;
        rows.push_back(std::move(r));
    }
    std::sort(rows.begin(), rows.end(), [](const InvRegisterRow& a, const InvRegisterRow& b) {
        if (a.date != b.date) return a.date < b.date;
        int oa = isAcquisition(a.action) ? 0 : isDisposal(a.action) ? 2 : 1;
        int ob = isAcquisition(b.action) ? 0 : isDisposal(b.action) ? 2 : 1;
        // cash coming in sorts before what spends it on the same day
        if (a.cashEffect.isNegative() != b.cashEffect.isNegative()) return !a.cashEffect.isNegative();
        if (oa != ob) return oa < ob;
        return a.txnId < b.txnId;
    });
    Money bal;
    for (auto& r : rows) {
        bal += r.cashEffect;
        r.cashBalance = bal;
    }
    return rows;
}

Portfolio portfolio(const Ledger& l, Id inv, std::optional<Date> asOf, int year) {
    Portfolio p;
    p.accountId = inv;
    if (!l.account(inv)) return p;
    p.cash = l.balance(inv, asOf, false);
    if (year == 0) {
        Date ref = asOf ? *asOf : l.lastTransactionDate();
        year = ref.valid() ? ref.year() : Date::today().year();
    }
    p.year = year;
    auto reg = investmentRegister(l, inv);
    for (auto& a : l.accounts()) {
        if (a.parentId != inv || !isSecurityAccount(a)) continue;
        HoldingInfo h;
        h.accountId = a.id;
        if (auto s = security(l, a.securityId)) h.security = *s;
        else h.security.symbol = a.name;
        for (auto& e : holdingEvents(l, a.id, kNoId, asOf)) {
            Applied ap;
            std::string why;
            applyEvent(e, h.lots, ap, why);
            h.qty += e.qty;
            h.cost += e.amount;
        }
        for (auto& r : reg) {
            if (r.securityId != a.securityId || (asOf && r.date > *asOf)) continue;
            if (r.action == InvAction::Dividend || r.action == InvAction::Reinvest) {
                h.income += r.amount;
                p.income += r.amount;
                if (r.date.year() == year) p.incomeYear += r.amount;
            }
            if (r.action == InvAction::Sell) {
                h.realized += r.gain;
                p.realized += r.gain;
                if (r.date.year() == year) p.realizedYear += r.gain;
            }
        }
        if (auto lp = latestPrice(l, a.securityId, asOf)) {
            h.price = lp->price;
            h.priceDate = lp->date;
            h.priced = true;
        } else if (h.qty > 0) {
            h.price = priceOf(h.cost, h.qty);
        }
        h.value = valueOf(h.qty, h.price);
        h.gain = h.value - h.cost;
        if (h.qty == 0 && h.cost.isZero()) continue;  // closed position
        p.value += h.value;
        p.cost += h.cost;
        p.holdings.push_back(std::move(h));
    }
    for (auto& r : reg) {
        if (asOf && r.date > *asOf) continue;
        if (r.securityId == kNoId && r.action == InvAction::Interest) {
            p.income += r.amount;
            if (r.date.year() == year) p.incomeYear += r.amount;
        }
    }
    std::stable_sort(p.holdings.begin(), p.holdings.end(), [](const HoldingInfo& a, const HoldingInfo& b) { return a.value > b.value; });
    p.gain = p.value - p.cost;
    p.total = p.cash + p.value;
    return p;
}

std::unordered_map<Id, Money> marketValues(const Ledger& l, std::optional<Date> asOf) {
    std::unordered_map<Id, Money> out;
    std::unordered_map<Id, std::pair<int64_t, Money>> qc;  // holding -> (shares, cost)
    auto st = l.db().prepare(
        "SELECT s.account_id,SUM(s.quantity),SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "JOIN accounts a ON a.id=s.account_id WHERE a.kind=6 AND t.date<=? GROUP BY s.account_id");
    st.bind(1, asOf ? asOf->ymd : 99991231);
    while (st.step()) qc[st.i64(0)] = {st.i64(1), Money(st.i64(2))};
    for (auto& [id, v] : qc) {
        auto* a = l.account(id);
        if (!a) continue;
        auto lp = latestPrice(l, a->securityId, asOf);
        out[id] = lp ? valueOf(v.first, lp->price) : v.second;
    }
    return out;
}

std::unordered_map<Id, Money> valuedBalances(const Ledger& l, std::optional<Date> asOf) {
    auto bal = l.allBalances(asOf);
    for (auto& [id, mv] : marketValues(l, asOf)) bal[id] = mv;
    return bal;
}

Money unrealizedGain(const Ledger& l, std::optional<Date> asOf) {
    auto bal = l.allBalances(asOf);
    Money g;
    for (auto& [id, mv] : marketValues(l, asOf)) {
        auto it = bal.find(id);
        g += mv - (it == bal.end() ? Money() : it->second);
    }
    return g;
}

// ---------------------------------------------------------------- lots

const char* lotMethodName(LotMethod m) {
    switch (m) {
        case LotMethod::FIFO: return "First in, first out (FIFO)";
        case LotMethod::LIFO: return "Last in, first out (LIFO)";
        case LotMethod::HighestCost: return "Highest cost first";
        case LotMethod::LowestCost: return "Lowest cost first";
        case LotMethod::Specific: return "Specific lots (choose at each sale)";
    }
    return "";
}

const char* lotMethodShort(LotMethod m) {
    switch (m) {
        case LotMethod::FIFO: return "FIFO";
        case LotMethod::LIFO: return "LIFO";
        case LotMethod::HighestCost: return "Highest cost";
        case LotMethod::LowestCost: return "Lowest cost";
        case LotMethod::Specific: return "Specific lots";
    }
    return "";
}

std::string formatLotPicks(const std::vector<LotPick>& p) {
    std::string out;
    for (auto& x : p) {
        if (!out.empty()) out += ",";
        out += std::to_string(x.lotTxnId) + ":" + std::to_string(x.qty);
    }
    return out;
}

std::vector<LotPick> parseLotPicks(const std::string& s) {
    std::vector<LotPick> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t comma = s.find(',', i);
        std::string part = s.substr(i, comma == std::string::npos ? std::string::npos : comma - i);
        size_t colon = part.find(':');
        if (colon != std::string::npos) {
            try {
                LotPick p{std::stoll(part.substr(0, colon)), std::stoll(part.substr(colon + 1))};
                if (p.lotTxnId != kNoId && p.qty > 0) out.push_back(p);
            } catch (...) {
            }
        }
        if (comma == std::string::npos) break;
        i = comma + 1;
    }
    return out;
}

Date longTermFrom(Date acquired) { return acquired.addMonths(12).addDays(1); }

LotMethod accountLotMethod(const Ledger& l, Id inv) {
    std::string v = l.meta("lot_method:" + std::to_string(inv));
    if (v.empty()) return LotMethod::FIFO;
    int m = std::atoi(v.c_str());
    return m >= 0 && m < kLotMethodCount ? static_cast<LotMethod>(m) : LotMethod::FIFO;
}

void setAccountLotMethod(Ledger& l, Id inv, LotMethod m) {
    l.setMeta("lot_method:" + std::to_string(inv), std::to_string(static_cast<int>(m)));
    l.touch();
}

const LotDetail* HoldingLots::lot(Id txnId) const {
    for (auto& x : lots)
        if (x.txnId == txnId) return &x;
    return nullptr;
}

const SaleDetail* HoldingLots::sale(Id txnId) const {
    for (auto& x : sales)
        if (x.txnId == txnId) return &x;
    return nullptr;
}

namespace {
LotMethod methodOf(int m) { return m >= 0 && m < kLotMethodCount ? static_cast<LotMethod>(m) : LotMethod::FIFO; }

struct ReplayResult {
    HoldingLots h;
    Id errorTxn = kNoId;  // the event that failed
    std::string why;
    std::map<Id, std::vector<Lot>> available;  // disposal -> lots just before it
};

ReplayResult replayLots(const Ledger& l, Id holding, const std::vector<HEvent>& ev, std::optional<Date> asOf) {
    ReplayResult rr;
    HoldingLots& h = rr.h;
    h.holdingAccount = holding;
    auto* a = l.account(holding);
    if (!a) return rr;
    h.investmentAccount = a->parentId;
    if (auto s = security(l, a->securityId)) h.security = *s;
    else h.security.symbol = a->name;
    std::vector<Lot> lots;
    std::map<Id, size_t> idx;
    for (auto& e : ev) {
        Applied ap;
        std::string why;
        size_t before = lots.size();
        if (!applyEvent(e, lots, ap, why)) {
            rr.errorTxn = e.txnId;
            rr.why = why;
            h.error = oversold(e, h.security.symbol, why);
            break;
        }
        bool acq = e.inv ? isAcquisition(e.inv->action) : e.qty > 0;
        bool disp = e.inv ? isDisposal(e.inv->action) : e.qty < 0;
        if (acq && lots.size() > before) {
            LotDetail d;
            d.txnId = e.txnId;
            d.acquired = e.date;
            d.action = e.inv ? e.inv->action : InvAction::AddShares;
            d.qtyAcquired = lots.back().qty;
            d.cost = lots.back().cost;
            if (e.inv && e.inv->action == InvAction::Buy) d.commission = e.inv->commission;
            d.longTermDate = longTermFrom(e.date);
            idx[e.txnId] = h.lots.size();
            h.lots.push_back(d);
        }
        if (disp) {
            SaleDetail sd;
            sd.txnId = e.txnId;
            sd.date = e.date;
            sd.stored = e.inv.has_value();
            sd.action = e.inv ? e.inv->action : InvAction::RemoveShares;
            sd.qty = e.inv ? e.inv->qty : -e.qty;
            if (e.inv) {
                sd.price = e.inv->price;
                sd.commission = e.inv->commission;
                sd.method = methodOf(e.inv->lotMethod);
                sd.picks = e.inv->picks;
                sd.specific = !e.inv->picks.empty() || e.inv->lotTxnId != kNoId;
            }
            bool sell = sd.action == InvAction::Sell;
            sd.basis = ap.basis;
            sd.proceeds = sell ? valueOf(sd.qty, sd.price) - sd.commission : ap.basis;
            sd.gain = sell ? sd.proceeds - sd.basis : Money();
            sd.used = ap.used;
            rr.available[e.txnId] = ap.lotsBefore;
            int64_t total = 0;
            for (auto& u : ap.used) total += u.qty;
            Money allocated;
            for (size_t i = 0; i < ap.used.size(); ++i) {
                auto& u = ap.used[i];
                LotSale ls;
                ls.saleTxnId = e.txnId;
                ls.date = e.date;
                ls.action = sd.action;
                ls.qty = u.qty;
                ls.basis = u.cost;
                if (sell) {
                    ls.proceeds = i + 1 == ap.used.size() ? sd.proceeds - allocated : Money(mulDivRound(sd.proceeds.cents, u.qty, total));
                    allocated += ls.proceeds;
                    ls.gain = ls.proceeds - ls.basis;
                } else {
                    ls.proceeds = ls.basis;
                }
                ls.longTerm = isLongTerm(u.date, e.date);
                if (auto it = idx.find(u.txnId); it != idx.end()) {
                    auto& d = h.lots[it->second];
                    d.sales.push_back(ls);
                    d.realized += ls.gain;
                    d.qtySold += ls.qty;
                }
                if (ls.longTerm) h.realizedLong += ls.gain;
                else h.realizedShort += ls.gain;
            }
            h.realized += sd.gain;
            h.sales.push_back(std::move(sd));
        }
    }
    for (auto& lot : lots)
        if (auto it = idx.find(lot.txnId); it != idx.end()) {
            h.lots[it->second].qty = lot.qty;
            h.lots[it->second].remainingCost = lot.cost;
        }
    for (auto& d : h.lots) {
        h.qty += d.qty;
        h.cost += d.remainingCost;
    }
    if (auto lp = latestPrice(l, a->securityId, asOf)) {
        h.price = lp->price;
        h.priceDate = lp->date;
        h.priced = true;
    } else if (h.qty > 0) {
        h.price = priceOf(h.cost, h.qty);
    }
    for (auto& d : h.lots) {
        d.costPerShare = d.qty > 0 ? priceOf(d.remainingCost, d.qty) : d.qtyAcquired > 0 ? priceOf(d.cost, d.qtyAcquired) : 0;
        d.value = valueOf(d.qty, h.price);
        d.unrealized = d.value - d.remainingCost;
        h.value += d.value;
    }
    h.unrealized = h.value - h.cost;
    return rr;
}

std::vector<LotPick> normalizePicks(const std::vector<LotPick>& picks) {
    std::vector<LotPick> out;
    for (auto& p : picks) {
        if (p.qty <= 0 || p.lotTxnId == kNoId) continue;
        auto it = std::find_if(out.begin(), out.end(), [&](const LotPick& x) { return x.lotTxnId == p.lotTxnId; });
        if (it != out.end()) it->qty += p.qty;
        else out.push_back(p);
    }
    return out;
}
}  // namespace

HoldingLots holdingLots(const Ledger& l, Id holding, std::optional<Date> asOf) {
    auto* a = l.account(holding);
    if (!a || !isSecurityAccount(*a)) return {};
    return replayLots(l, holding, holdingEvents(l, holding, kNoId), asOf).h;
}

Id holdingOfSale(const Ledger& l, Id txnId) {
    auto t = l.transaction(txnId);
    if (!t) return kNoId;
    for (auto& s : t->splits)
        if (auto* a = l.account(s.accountId); a && isSecurityAccount(*a) && s.quantity < 0) return a->id;
    return kNoId;
}

LotReassign previewLotReassign(const Ledger& l, Id saleTxnId, const std::vector<LotPick>& picksIn, LotMethod method) {
    LotReassign r;
    r.saleTxnId = saleTxnId;
    Id holding = holdingOfSale(l, saleTxnId);
    if (holding == kNoId) {
        r.error = "That transaction does not sell or remove shares.";
        return r;
    }
    auto ev = holdingEvents(l, holding, kNoId);
    auto it = std::find_if(ev.begin(), ev.end(), [&](const HEvent& e) { return e.txnId == saleTxnId; });
    if (it == ev.end() || !it->inv || !isDisposal(it->inv->action)) {
        r.error = "Only sales and removals recorded as investment actions can use chosen lots.";
        return r;
    }
    r.qty = it->inv->qty;
    auto before = replayLots(l, holding, ev, std::nullopt);
    if (auto* sb = before.h.sale(saleTxnId)) {
        r.basisBefore = sb->basis;
        r.gainBefore = sb->gain;
        r.usedBefore = sb->used;
    }
    if (auto av = before.available.find(saleTxnId); av != before.available.end()) r.available = av->second;
    std::vector<LotPick> picks = normalizePicks(picksIn);
    InvTxn& x = *it->inv;
    bool changed = x.picks != picks || x.lotTxnId != kNoId || methodOf(x.lotMethod) != method;
    x.picks = picks;
    x.lotTxnId = kNoId;
    x.lotMethod = static_cast<int>(method);
    r.changed = changed;
    if (picks.empty() && method == LotMethod::Specific) {
        r.error = "Choose how many shares come from each lot.";
        r.after = before.h;
        return r;
    }
    auto after = replayLots(l, holding, ev, std::nullopt);
    r.after = after.h;
    if (!after.h.error.empty()) {
        if (after.errorTxn == saleTxnId) {
            r.error = after.why;
            if (!r.error.empty()) r.error[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(r.error[0])));
            if (!r.error.empty() && r.error.back() != '.') r.error += ".";
        } else {
            r.error = "This would leave a later sale without enough shares: " + after.h.error;
        }
        return r;
    }
    if (auto* sa = after.h.sale(saleTxnId)) {
        r.basisAfter = sa->basis;
        r.gainAfter = sa->gain;
        r.usedAfter = sa->used;
    }
    return r;
}

void reassignLots(Ledger& l, Id saleTxnId, const std::vector<LotPick>& picks, LotMethod method) {
    auto r = previewLotReassign(l, saleTxnId, picks, method);
    if (!r.ok()) fail(r.error);
    auto stored = loadStored(l, saleTxnId);
    if (!stored) fail("That sale no longer exists.");
    Id holding = holdingOfSale(l, saleTxnId);
    guarded(l, [&] {
        DbTxn tx(l.db());
        InvTxn t = *stored;
        t.picks = normalizePicks(picks);
        t.lotTxnId = kNoId;
        t.lotMethod = static_cast<int>(method);
        storeRow(l, t);
        rebuildHolding(l, holding);
        tx.commit();
        l.touch();
    });
}

}  // namespace tf
