#include "Fixture.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "AccountOps.h"
#include "CategoryOps.h"
#include "Invest.h"
#include "QifImport.h"

namespace tf {

namespace {
std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool q = false;
    for (char c : line) {
        if (c == '"') q = !q;
        else if (c == ',' && !q) { out.push_back(cur); cur.clear(); }
        else if (c != '\r') cur += c;
    }
    out.push_back(cur);
    return out;
}
// A brokerage account with cash, five holdings, trades, dividends and month-end prices, so the
// holdings screen has real data. Off budget; funded by an opening balance, so no existing
// account's balance changes.
void addBrokerage(Ledger& l) {
    NewAccountSpec b;
    b.name = "Brokerage";
    b.type = AccountType::Asset;
    b.kind = AccountKind::Investment;
    b.onBudget = false;
    b.description = "Fidelity individual brokerage ...7731";
    b.openingBalance = Money(2000000);
    b.openingDate = Date(20260102);
    Id acct = createAccount(l, b);
    auto sec = [&](const char* sym, SecurityType t) {
        Security s;
        s.symbol = sym;
        s.type = t;
        return createSecurity(l, s);
    };
    Id vti = sec("VTI", SecurityType::ETF), bnd = sec("BND", SecurityType::ETF), msft = sec("MSFT", SecurityType::Stock),
       vxus = sec("VXUS", SecurityType::ETF), nvda = sec("NVDA", SecurityType::Stock);
    auto q = [](const char* s) { return *parseQty(s); };
    auto px = [](const char* s) { return *parsePrice(s); };
    auto trade = [&](InvAction a, Id s, const char* qty, const char* price, int64_t comm, int ymd) {
        InvTxn t;
        t.accountId = acct;
        t.action = a;
        t.securityId = s;
        t.qty = q(qty);
        t.price = px(price);
        t.commission = Money(comm);
        t.date = Date(ymd);
        recordInvTxn(l, t);
    };
    auto cash = [&](InvAction a, Id s, int64_t cents, int ymd, const char* price = nullptr) {
        InvTxn t;
        t.accountId = acct;
        t.action = a;
        t.securityId = s;
        t.amount = Money(cents);
        t.date = Date(ymd);
        if (price) t.price = px(price);
        recordInvTxn(l, t);
    };
    trade(InvAction::Buy, vti, "30", "268.40", 0, 20260106);
    trade(InvAction::Buy, bnd, "40", "72.15", 0, 20260106);
    trade(InvAction::Buy, msft, "12", "412.30", 495, 20260210);
    {
        InvTxn t;  // moved in from an old 401(k) rollover: shares with their basis, no cash
        t.accountId = acct;
        t.action = InvAction::AddShares;
        t.securityId = vxus;
        t.qty = q("25");
        t.price = px("62.10");
        t.amount = Money(155250);
        t.date = Date(20260302);
        recordInvTxn(l, t);
    }
    cash(InvAction::Dividend, vti, 2790, 20260331);
    trade(InvAction::Buy, nvda, "8", "108.20", 495, 20260415);
    cash(InvAction::Reinvest, vti, 3120, 20260630, "289.10");
    cash(InvAction::Dividend, bnd, 2136, 20260630);
    trade(InvAction::Sell, bnd, "15", "73.40", 0, 20260715);
    trade(InvAction::Sell, msft, "4", "498.00", 495, 20260912);
    cash(InvAction::Dividend, vti, 2940, 20260929);
    for (auto [s, p] : {std::pair{vti, "301.15"}, {bnd, "73.62"}, {msft, "507.40"}, {vxus, "57.80"}, {nvda, "181.70"}}) {
        setPrice(l, s, Date(20260831), px(p) - px("4.00"));
        setPrice(l, s, Date(20260929), px(p));
    }
}

}  // namespace

int importBudgetCsv(Ledger& ledger, const std::string& path, int year) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::string line;
    std::getline(f, line);  // header
    int cells = 0;
    DbTxn tx(ledger.db());
    while (std::getline(f, line)) {
        auto cols = splitCsv(line);
        if (cols.size() < 13 || cols[0].empty()) continue;
        Id cat = ledger.ensureAccount(cols[0], AccountType::Expense);
        for (int m = 1; m <= 12; ++m) {
            auto v = Money::parse(cols[m]);
            if (!v) continue;
            ledger.setBudgetAssigned(cat, year * 100 + m, *v);
            ++cells;
        }
    }
    tx.commit();
    return cells;
}

FixtureInfo buildFixture(const std::string& dbPath, const std::string& dataDir) {
    namespace fs = std::filesystem;
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        fs::remove(dbPath + suffix, ec);
    }
    Ledger l(dbPath);
    importQifFile(l, (fs::path(dataDir) / "sample.qif").string());
    FixtureInfo info;
    info.budgetCells = importBudgetCsv(l, (fs::path(dataDir) / "budget_2026.csv").string(), 2026);
    info.transactions = l.transactionCount();
    // tax lines, as a user preparing a return would map them
    const char* map[][2] = {
        {"Income:Salary", "W2:1"},          {"Income:Bonus", "W2:1"},
        {"Income:Interest", "SchB:1"},      {"Expenses:Taxes:Federal", "W2:2"},
        {"Expenses:Taxes:State", "W2:17"},  {"Expenses:Taxes:Social Security", "W2:4"},
        {"Expenses:Taxes:Medicare", "W2:6"}, {"Expenses:Health:Medical", "SchA:1"},
        {"Expenses:Health:Pharmacy", "SchA:1"},
    };
    for (auto& m : map)
        if (auto* a = l.findAccount(m[0])) setCategoryTaxLine(l, a->id, m[1]);
    addBrokerage(l);
    l.setMeta("fixture", "sample.qif+budget_2026.csv");
    l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    return info;
}

}  // namespace tf
