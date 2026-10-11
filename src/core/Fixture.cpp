#include "Fixture.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "AccountOps.h"
#include "Attachments.h"
#include "Budgets.h"
#include "CategoryOps.h"
#include "Invest.h"
#include "QifImport.h"
#include "Schedule.h"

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


// Links each past occurrence of a schedule to the transaction that paid it (same payee in the
// schedule's account within 4 days, the template amount preferred); one with no such
// transaction is marked skipped. So the fixture's bills read as paid through `upTo`.
void linkHistory(Ledger& l, Id sid, Date upTo) {
    auto s = getSchedule(l, sid);
    if (!s) return;
    std::vector<Id> used;
    for (auto& o : occurrencesBetween(s->rec, s->rec.start, upTo)) {
        auto st = l.db().prepare(
            "SELECT t.id, t.date, SUM(sp.amount) FROM transactions t JOIN payees p ON p.id=t.payee_id JOIN splits sp ON sp.txn_id=t.id "
            "WHERE p.name=? COLLATE NOCASE AND sp.account_id=? AND t.date BETWEEN ? AND ? GROUP BY t.id ORDER BY t.date");
        st.bind(1, s->payee).bind(2, s->accountId).bind(3, o.date.addDays(-4).ymd).bind(4, o.date.addDays(4).ymd);
        Id best = kNoId;
        int bestScore = 1 << 30;
        while (st.step()) {
            Id id = st.i64(0);
            if (std::find(used.begin(), used.end(), id) != used.end()) continue;
            int score = std::abs(Date(st.i32(1)).toDays() - o.date.toDays()) + (Money(st.i64(2)) == s->amount() ? 0 : 10);
            if (score < bestScore) { bestScore = score; best = id; }
        }
        if (best != kNoId) {
            used.push_back(best);
            linkOccurrence(l, sid, o.nominal, best);
        } else {
            skipOccurrence(l, sid, o.nominal, upTo);
        }
    }
}

// Bills, income and transfers as schedules, their history linked to the existing transactions
// (nothing is entered, so no transaction or balance changes). As of 09/30/2026: Amazon Prime and
// the dental cleaning are overdue, rent is due tomorrow (reminded 3 days ahead), the paycheck was
// paid today, the gym is paused, the rest are upcoming.
// Receipts, bills and statements from data/receipts attached to the transactions they belong to
// (same payee, date and amount), plus a web link and a link to a file that has since moved. Only
// attachment rows are added: no transaction, split or balance changes. Files that are missing
// (an older data folder) are skipped.
void addAttachments(Ledger& l, const std::string& dataDir) {
    namespace fs = std::filesystem;
    auto txnOf = [&](const char* account, const char* payee, int ymd, int64_t cents) -> Id {
        auto* a = l.findAccount(account);
        if (!a) return kNoId;
        auto st = l.db().prepare(
            "SELECT t.id FROM transactions t JOIN payees p ON p.id=t.payee_id JOIN splits s ON s.txn_id=t.id "
            "WHERE p.name=? AND t.date=? AND s.account_id=? GROUP BY t.id HAVING SUM(s.amount)=?");
        st.bind(1, std::string(payee)).bind(2, ymd).bind(3, a->id).bind(4, cents);
        return st.step() ? st.i64(0) : kNoId;
    };
    struct F {
        const char* account;
        const char* payee;
        int ymd;
        int64_t cents;
        const char* file;
        AttachKind kind;
    };
    const F files[] = {
        {"Assets:Checking", "Walgreens", 20260908, -3045, "walgreens_receipt.png", AttachKind::Receipt},
        {"Assets:Checking", "Walgreens", 20260908, -3045, "walgreens_rx_summary.pdf", AttachKind::Tax},
        {"Assets:Checking", "Pacific Power & Light", 20260906, -13340, "pacific_power_bill.pdf", AttachKind::Statement},
        {"Assets:Checking", "Maple Court Apartments", 20260901, -215000, "rent_check_1049.png", AttachKind::Other},
        {"Assets:Checking", "Powell's Books", 20260918, -2832, "powells_receipt.png", AttachKind::Receipt},
        {"Assets:Checking", "Verizon Wireless", 20260921, -8917, "verizon_bill_sep.pdf", AttachKind::Statement},
        {"Liabilities:Credit Card", "Home Depot", 20260715, -11837, "home_depot_receipt.png", AttachKind::Receipt},
        {"Liabilities:Credit Card", "Alaska Airlines", 20260708, -61240, "alaska_itinerary.pdf", AttachKind::Invoice},
    };
    DbTxn tx(l.db());
    for (auto& f : files) {
        Id t = txnOf(f.account, f.payee, f.ymd, f.cents);
        auto bytes = readFileBytes((fs::path(dataDir) / "receipts" / f.file).string());
        if (t == kNoId || !bytes) continue;
        auto r = newEmbedded(t, f.file, std::move(*bytes), Date(f.ymd), f.kind);
        writeAttachment(l, r);
    }
    if (Id t = txnOf("Assets:Checking", "Comcast Xfinity", 20260912, -7999)) {
        auto r = newLink(t, "https://www.xfinity.com/billing/statements/2026-09", Date(20260912), AttachKind::Statement);
        r.a.name = "Xfinity statement, September";
        writeAttachment(l, r);
    }
    if (Id t = txnOf("Assets:Checking", "Geico", 20260903, -14250)) {
        // linked from a scans folder that was later reorganized: shows as a broken link
        auto r = newLink(t, "C:\\Users\\Public\\Documents\\Scans 2026\\geico_auto_policy_2026.pdf", Date(20260903), AttachKind::Statement);
        r.a.size = 184320;
        writeAttachment(l, r);
    }
    tx.commit();
}

void addSchedules(Ledger& l) {
    auto id = [&](const char* path) {
        auto* a = l.findAccount(path);
        return a ? a->id : kNoId;
    };
    const Id chk = id("Assets:Checking"), sav = id("Assets:Savings"), card = id("Liabilities:Credit Card");
    if (!chk || !sav || !card) return;
    const Date cutoff(20260930);
    auto add = [&](const char* name, const char* payee, Id acct, const char* counter, int64_t cents, Freq f, int startYmd,
                   ScheduleMode mode, bool estimated = false, bool history = true) {
        Schedule s;
        s.name = name;
        s.payee = payee;
        Id c = id(counter);
        if (!c) return kNoId;
        setSimpleTemplate(s, acct, c, Money(cents));
        s.rec = recurrenceFrom(f, Date(startYmd));
        s.mode = mode;
        s.remindDays = mode == ScheduleMode::Auto ? 0 : 3;
        s.estimated = estimated;
        Id sid = insertSchedule(l, s);
        if (history) linkHistory(l, sid, cutoff);
        return sid;
    };
    using M = ScheduleMode;
    add("Rent", "Maple Court Apartments", chk, "Expenses:Housing:Rent", -215000, Freq::Monthly, 20260101, M::Remind);
    {
        // the paycheck: gross pay with its withholding, from the latest payslip
        auto st = l.db().prepare(
            "SELECT t.id FROM transactions t JOIN payees p ON p.id=t.payee_id WHERE p.name='Northwind Analytics' AND t.date=20260930");
        if (st.step()) {
            auto t = l.transaction(st.i64(0));
            Schedule s;
            s.name = "Paycheck";
            s.payee = "Northwind Analytics";
            s.memo = "Payroll";
            s.accountId = chk;
            for (auto& sp : t->splits) s.splits.push_back({sp.accountId, sp.amount, sp.memo});
            s.rec = recurrenceFrom(Freq::SemiMonthly, Date(20260115));
            s.rec.day1 = 15;
            s.rec.day2 = kLastDay;
            s.rec.adjust = WeekendAdjust::Before;
            s.mode = M::Auto;
            s.remindDays = 0;
            linkHistory(l, insertSchedule(l, s), cutoff);
        }
    }
    add("Electric", "Pacific Power & Light", chk, "Expenses:Utilities:Electric", -13000, Freq::Monthly, 20260106, M::Remind, true);
    add("Natural gas", "Cascade Natural Gas", chk, "Expenses:Utilities:Gas", -4500, Freq::Monthly, 20260109, M::Remind, true);
    add("Internet", "Comcast Xfinity", chk, "Expenses:Utilities:Internet", -7999, Freq::Monthly, 20260112, M::Auto);
    add("Phone", "Verizon Wireless", chk, "Expenses:Utilities:Phone", -8917, Freq::Monthly, 20260121, M::Remind);
    if (Id w = add("Water", "City Water Utility", chk, "Expenses:Utilities:Water", -7400, Freq::Monthly, 20260218, M::Remind, true, false)) {
        auto s = *getSchedule(l, w);
        s.rec.interval = 2;
        updateSchedule(l, s);
        linkHistory(l, w, cutoff);
    }
    add("Car insurance", "Geico", chk, "Expenses:Auto:Insurance", -14250, Freq::Monthly, 20260103, M::Auto);
    if (Id t = add("Savings transfer", "Transfer to Savings", chk, "Assets:Savings", -150000, Freq::Monthly, 20260116, M::Auto, false, false)) {
        auto s = *getSchedule(l, t);
        s.memo = "Monthly auto-save";
        s.rec.adjust = WeekendAdjust::Before;
        updateSchedule(l, s);
        linkHistory(l, t, cutoff);
    }
    add("Visa card payment", "Visa Card Payment", chk, "Liabilities:Credit Card", -196108, Freq::Monthly, 20260125, M::Remind, true);
    add("Netflix", "Netflix", card, "Expenses:Subscriptions:Streaming", -1549, Freq::Monthly, 20260104, M::Auto);
    add("Spotify", "Spotify", card, "Expenses:Subscriptions:Streaming", -1199, Freq::Monthly, 20260107, M::Auto);
    add("New York Times", "New York Times", card, "Expenses:Subscriptions:News", -1700, Freq::Monthly, 20260114, M::Auto);
    add("Adobe Creative Cloud", "Adobe Creative Cloud", card, "Expenses:Subscriptions:Software", -2299, Freq::Monthly, 20260122, M::Auto);
    add("Amazon Prime", "Amazon", card, "Expenses:Shopping:Online", -13900, Freq::Yearly, 20260927, M::Remind, false, false);
    if (Id d = add("Dental cleaning", "Bright Smile Dental", chk, "Expenses:Health:Medical", -12000, Freq::Monthly, 20260929, M::Remind, true, false)) {
        auto s = *getSchedule(l, d);
        s.rec.interval = 6;
        updateSchedule(l, s);
    }
    if (Id g = add("Climbing gym", "Rose City Climbing Gym", chk, "Expenses:Health:Gym", -6900, Freq::Monthly, 20260105, M::Auto))
        setSchedulePaused(l, g, true);
    // the fixture's registers stay as they were: scheduled rows are switched off in this book
    l.setMeta("register_show_scheduled", "0");
}
}  // namespace

int importBudgetCsv(Ledger& ledger, const std::string& path, int year, std::vector<std::string>* notes) {
    if (year < 1900 || year > 2200) throw std::invalid_argument("A budget year is between 1900 and 2200.");
    // a file from outside: the same limits as every import (ImportLimits.h)
    const std::string text = readImportFile(path);
    int cells = 0;
    size_t lineNo = 0, rows = 0;
    std::set<size_t> cats;  // hashes of the category names: never the names themselves
    ImportSkips skips;
    DbTxn tx(ledger.db());
    for (size_t i = 0; i < text.size();) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        checkImportLine(e - i, ++lineNo);
        std::string line = text.substr(i, e - i);
        i = e + 1;
        if (lineNo == 1) continue;  // header
        auto cols = splitCsv(line);
        checkImportCount(cols.size(), kMaxImportColumns, "columns in one row");
        if (cols.size() < 13 || cols[0].empty()) continue;
        checkImportRecordCount(++rows);
        if (std::count(cols[0].begin(), cols[0].end(), ':') + 1 > static_cast<long long>(kMaxImportDepth)) {
            skips.add("the category has more than " + std::to_string(kMaxImportDepth) + " levels");
            continue;
        }
        cats.insert(std::hash<std::string>{}(cols[0]));
        checkImportCount(cats.size(), kMaxImportAccounts, "categories");
        Id cat = ledger.ensureAccount(cols[0], AccountType::Expense);
        for (int m = 1; m <= 12; ++m) {
            auto v = importAmount(cols[static_cast<size_t>(m)]);
            if (v.status == ImportValue::Missing) continue;
            if (!v.ok()) {
                skips.amount(v.status);
                continue;
            }
            ledger.setBudgetAssigned(cat, year * 100 + m, v.value);
            ++cells;
        }
    }
    tx.commit();
    if (notes) *notes = skips.notes("budget amount");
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
    {
        // the book's one budget, named for its year (as a migrated book's budget is)
        auto b = getBudget(l, l.activeBudget());
        b->name = "2026 Budget";
        b->startMonth = 202601;
        b->months = 12;
        updateBudgetInfo(l, *b);
    }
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
    addSchedules(l);
    addAttachments(l, dataDir);
    if (auto* card = l.findAccount("Liabilities:Credit Card")) {
        // the card's details (no transaction or balance changes): number shown as ••3391, 24.99%, 8,000.00
        Account a = *card;
        a.number = "4000123456783391";
        a.aprMilli = 24990;
        a.creditLimit = Money(800000);
        l.updateAccount(a);
    }
    l.setMeta("fixture", "sample.qif+budget_2026.csv");
    l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    return info;
}

}  // namespace tf
