#include "Ledger.h"

#include "BookSchema.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <set>

namespace tf {

namespace {
constexpr int kSchemaVersion = 1;

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int typeOrder(AccountType t) {
    switch (t) {
        case AccountType::Asset: return 0;
        case AccountType::Liability: return 1;
        case AccountType::Income: return 2;
        case AccountType::Expense: return 3;
        case AccountType::Equity: return 4;
    }
    return 5;
}

std::vector<std::string> splitPath(const std::string& full) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : full) {
        if (c == ':') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    parts.push_back(cur);
    return parts;
}
}  // namespace

const char* accountTypeName(AccountType t) {
    switch (t) {
        case AccountType::Asset: return "Asset";
        case AccountType::Liability: return "Liability";
        case AccountType::Income: return "Income";
        case AccountType::Expense: return "Expense";
        case AccountType::Equity: return "Equity";
    }
    return "?";
}

std::optional<AccountType> accountTypeFromName(const std::string& s) {
    auto l = lower(s);
    if (l == "asset" || l == "assets") return AccountType::Asset;
    if (l == "liability" || l == "liabilities") return AccountType::Liability;
    if (l == "income") return AccountType::Income;
    if (l == "expense" || l == "expenses") return AccountType::Expense;
    if (l == "equity") return AccountType::Equity;
    return std::nullopt;
}

const char* Ledger::rootName(AccountType t) {
    switch (t) {
        case AccountType::Asset: return "Assets";
        case AccountType::Liability: return "Liabilities";
        case AccountType::Income: return "Income";
        case AccountType::Expense: return "Expenses";
        case AccountType::Equity: return "Equity";
    }
    return "?";
}

Ledger::Ledger(const std::string& path) : path_(path), db_(path) {
    checkBookSchema(db_);  // before the first read or write: an edited book is refused (BookSchema.h)
    checkBookValues(db_);  // and one holding values the app's arithmetic cannot take
    dropBookStatistics(db_);
    db_.exec("PRAGMA journal_mode=WAL");
    db_.exec("PRAGMA synchronous=NORMAL");
    createSchema();
    // contents no attachment uses any more (removed, or their transaction deleted, last session)
    db_.exec("DELETE FROM attachment_blobs WHERE id NOT IN (SELECT blob_id FROM attachments)");
    loadAccounts();
}

Ledger::~Ledger() = default;

void Ledger::createSchema() {
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS accounts(
  id INTEGER PRIMARY KEY,
  parent_id INTEGER REFERENCES accounts(id),
  name TEXT NOT NULL,
  type INTEGER NOT NULL,
  kind INTEGER NOT NULL DEFAULT 0,
  description TEXT NOT NULL DEFAULT '',
  ofx_acct_id TEXT NOT NULL DEFAULT '',
  placeholder INTEGER NOT NULL DEFAULT 0,
  hidden INTEGER NOT NULL DEFAULT 0,
  on_budget INTEGER NOT NULL DEFAULT 1,
  sort_order INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE);
CREATE TABLE IF NOT EXISTS transactions(
  id INTEGER PRIMARY KEY,
  date INTEGER NOT NULL,
  num TEXT NOT NULL DEFAULT '',
  payee_id INTEGER REFERENCES payees(id),
  memo TEXT NOT NULL DEFAULT '');
CREATE INDEX IF NOT EXISTS tx_date ON transactions(date);
CREATE TABLE IF NOT EXISTS splits(
  id INTEGER PRIMARY KEY,
  txn_id INTEGER NOT NULL REFERENCES transactions(id) ON DELETE CASCADE,
  account_id INTEGER NOT NULL REFERENCES accounts(id),
  amount INTEGER NOT NULL,
  memo TEXT NOT NULL DEFAULT '',
  state TEXT NOT NULL DEFAULT 'n',
  reconcile_date INTEGER NOT NULL DEFAULT 0,
  fitid TEXT NOT NULL DEFAULT '',
  position INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS sp_acct ON splits(account_id);
CREATE INDEX IF NOT EXISTS sp_txn ON splits(txn_id);
CREATE INDEX IF NOT EXISTS sp_fitid ON splits(account_id, fitid) WHERE fitid <> '';
CREATE TABLE IF NOT EXISTS payee_info(name TEXT PRIMARY KEY COLLATE NOCASE, address TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS budgets(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL UNIQUE COLLATE NOCASE,
  start_month INTEGER NOT NULL,
  months INTEGER NOT NULL DEFAULT 12,
  notes TEXT NOT NULL DEFAULT '',
  created INTEGER NOT NULL DEFAULT 0,
  sort_order INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS budget(
  budget_id INTEGER NOT NULL,
  account_id INTEGER NOT NULL REFERENCES accounts(id),
  month INTEGER NOT NULL,
  assigned INTEGER NOT NULL,
  PRIMARY KEY(budget_id, account_id, month));
CREATE TABLE IF NOT EXISTS budget_category(
  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),
  carry_negative INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS category_meta(
  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),
  tax_related INTEGER NOT NULL DEFAULT 0,
  tax_line TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS reconciliations(
  id INTEGER PRIMARY KEY,
  account_id INTEGER NOT NULL REFERENCES accounts(id),
  statement_date INTEGER NOT NULL,
  statement_balance INTEGER NOT NULL,
  finished_at TEXT NOT NULL);
)SQL");
    {
        // books made before tax lines existed: add the column
        bool hasTaxLine = false;
        auto cols = db_.prepare("PRAGMA table_info(category_meta)");
        while (cols.step())
            if (cols.str(1) == "tax_line") hasTaxLine = true;
        if (!hasTaxLine) db_.exec("ALTER TABLE category_meta ADD COLUMN tax_line TEXT NOT NULL DEFAULT ''");
    }
    {
        // Investments. Books made before holdings existed gain these columns and tables when
        // opened: every old split gets quantity 0 and every old account security 0, which is
        // exactly what they were.
        auto hasCol = [&](const char* table, const char* col) {
            auto cols = db_.prepare(std::string("PRAGMA table_info(") + table + ")");
            while (cols.step())
                if (cols.str(1) == col) return true;
            return false;
        };
        if (!hasCol("splits", "quantity")) db_.exec("ALTER TABLE splits ADD COLUMN quantity INTEGER NOT NULL DEFAULT 0");
        if (!hasCol("accounts", "security_id")) db_.exec("ALTER TABLE accounts ADD COLUMN security_id INTEGER NOT NULL DEFAULT 0");
        db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS securities(
  id INTEGER PRIMARY KEY,
  symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,
  name TEXT NOT NULL DEFAULT '',
  type INTEGER NOT NULL DEFAULT 0,
  notes TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS prices(
  security_id INTEGER NOT NULL REFERENCES securities(id),
  date INTEGER NOT NULL,
  price INTEGER NOT NULL,
  PRIMARY KEY(security_id, date));
CREATE TABLE IF NOT EXISTS inv_txn(
  txn_id INTEGER PRIMARY KEY REFERENCES transactions(id),
  account_id INTEGER NOT NULL,
  action INTEGER NOT NULL,
  security_id INTEGER NOT NULL DEFAULT 0,
  qty INTEGER NOT NULL DEFAULT 0,
  price INTEGER NOT NULL DEFAULT 0,
  commission INTEGER NOT NULL DEFAULT 0,
  amount INTEGER NOT NULL DEFAULT 0,
  other_account_id INTEGER NOT NULL DEFAULT 0,
  split_num INTEGER NOT NULL DEFAULT 0,
  split_den INTEGER NOT NULL DEFAULT 0,
  lot_txn_id INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS inv_acct ON inv_txn(account_id);
)SQL");
        // Lot choice of a sale (Invest.h): the method used when no lot is picked (0 = first in,
        // first out, which is what every older sale used) and the shares picked lot by lot. Older
        // books gain both columns with those defaults, so no basis or gain changes.
        if (!hasCol("inv_txn", "lot_method") || !hasCol("inv_txn", "lot_picks")) {
            DbTxn tx(db_);
            if (!hasCol("inv_txn", "lot_method")) db_.exec("ALTER TABLE inv_txn ADD COLUMN lot_method INTEGER NOT NULL DEFAULT 0");
            if (!hasCol("inv_txn", "lot_picks")) db_.exec("ALTER TABLE inv_txn ADD COLUMN lot_picks TEXT NOT NULL DEFAULT ''");
            tx.commit();
        }
        // Online price quotes (Quotes.h). Books made before them gain, in one transaction, the
        // per-security quote settings (on for stocks, ETFs and funds; off for bonds and "other",
        // which have no public quote), the source of each price ('' = typed by hand, so every
        // existing price stays manual) and the last result of each security. No price, holding
        // or balance changes.
        if (!hasCol("securities", "quote_on") || !hasCol("securities", "quote_symbol") || !hasCol("securities", "quote_source") ||
            !hasCol("prices", "source") || !hasCol("prices", "fetched")) {
            DbTxn tx(db_);
            if (!hasCol("securities", "quote_on")) {
                db_.exec("ALTER TABLE securities ADD COLUMN quote_on INTEGER NOT NULL DEFAULT 1");
                db_.exec("UPDATE securities SET quote_on=0 WHERE type IN (3,4)");
            }
            if (!hasCol("securities", "quote_symbol")) db_.exec("ALTER TABLE securities ADD COLUMN quote_symbol TEXT NOT NULL DEFAULT ''");
            if (!hasCol("securities", "quote_source")) db_.exec("ALTER TABLE securities ADD COLUMN quote_source TEXT NOT NULL DEFAULT ''");
            if (!hasCol("prices", "source")) db_.exec("ALTER TABLE prices ADD COLUMN source TEXT NOT NULL DEFAULT ''");
            if (!hasCol("prices", "fetched")) db_.exec("ALTER TABLE prices ADD COLUMN fetched INTEGER NOT NULL DEFAULT 0");
            tx.commit();
        }
        db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS quote_status(
  security_id INTEGER PRIMARY KEY,
  ok INTEGER NOT NULL DEFAULT 0,
  error INTEGER NOT NULL DEFAULT 0,
  message TEXT NOT NULL DEFAULT '',
  source TEXT NOT NULL DEFAULT '',
  date INTEGER NOT NULL DEFAULT 0,
  price INTEGER NOT NULL DEFAULT 0,
  prev_close INTEGER NOT NULL DEFAULT 0,
  time_label TEXT NOT NULL DEFAULT '',
  fetched INTEGER NOT NULL DEFAULT 0,
  added INTEGER NOT NULL DEFAULT 0);
)SQL");
    }
    // Saved searches (Find across all accounts). Older books gain the table when opened; the
    // criteria are stored as text (see Find.h), so new kinds of criteria need no migration.
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS saved_searches(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL UNIQUE COLLATE NOCASE,
  spec TEXT NOT NULL,
  sort_order INTEGER NOT NULL DEFAULT 0);
)SQL");
    // Saved reports (Reports.h). Older books gain the table when opened; the options are stored
    // as text, so new report options need no migration and nothing else in the book changes.
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS saved_reports(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL UNIQUE COLLATE NOCASE,
  kind TEXT NOT NULL,
  spec TEXT NOT NULL,
  sort_order INTEGER NOT NULL DEFAULT 0,
  created INTEGER NOT NULL DEFAULT 0);
)SQL");
    // CSV import profiles (CsvImport.h): one per bank file format, found again by the file's
    // header signature. Older books gain the table when opened; the mapping is stored as text, so
    // new mapping options need no migration.
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS csv_profiles(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  signature TEXT NOT NULL UNIQUE,
  mapping TEXT NOT NULL,
  account_id INTEGER NOT NULL DEFAULT 0,
  last_used INTEGER NOT NULL DEFAULT 0,
  use_count INTEGER NOT NULL DEFAULT 0);
)SQL");
    // Scheduled & recurring transactions (Schedule.h). Older books gain the tables when opened;
    // nothing else changes, so the migration cannot touch existing transactions or balances.
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS schedules(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  payee TEXT NOT NULL DEFAULT '',
  memo TEXT NOT NULL DEFAULT '',
  account_id INTEGER NOT NULL,
  estimated INTEGER NOT NULL DEFAULT 0,
  freq INTEGER NOT NULL DEFAULT 4,
  interval_n INTEGER NOT NULL DEFAULT 1,
  day1 INTEGER NOT NULL DEFAULT 1,
  day2 INTEGER NOT NULL DEFAULT 32,
  weekday INTEGER NOT NULL DEFAULT 0,
  nth INTEGER NOT NULL DEFAULT 1,
  month INTEGER NOT NULL DEFAULT 1,
  start_date INTEGER NOT NULL,
  end_mode INTEGER NOT NULL DEFAULT 0,
  end_date INTEGER NOT NULL DEFAULT 0,
  end_count INTEGER NOT NULL DEFAULT 0,
  adjust INTEGER NOT NULL DEFAULT 0,
  mode INTEGER NOT NULL DEFAULT 0,
  remind_days INTEGER NOT NULL DEFAULT 3,
  paused INTEGER NOT NULL DEFAULT 0,
  loan_principal INTEGER NOT NULL DEFAULT 0,
  loan_apr INTEGER NOT NULL DEFAULT 0,
  loan_months INTEGER NOT NULL DEFAULT 0,
  loan_payment INTEGER NOT NULL DEFAULT 0,
  loan_liability INTEGER NOT NULL DEFAULT 0,
  loan_interest INTEGER NOT NULL DEFAULT 0,
  loan_escrow INTEGER NOT NULL DEFAULT 0,
  loan_escrow_acct INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS schedule_splits(
  schedule_id INTEGER NOT NULL,
  position INTEGER NOT NULL,
  account_id INTEGER NOT NULL,
  amount INTEGER NOT NULL,
  memo TEXT NOT NULL DEFAULT '',
  PRIMARY KEY(schedule_id, position));
CREATE TABLE IF NOT EXISTS schedule_occ(
  schedule_id INTEGER NOT NULL,
  nominal INTEGER NOT NULL,
  state INTEGER NOT NULL,
  txn_id INTEGER NOT NULL DEFAULT 0,
  new_date INTEGER NOT NULL DEFAULT 0,
  auto INTEGER NOT NULL DEFAULT 0,
  seen INTEGER NOT NULL DEFAULT 1,
  handled_on INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY(schedule_id, nominal));
CREATE INDEX IF NOT EXISTS sx_occ_txn ON schedule_occ(txn_id) WHERE txn_id <> 0;
)SQL");
    // Receipts & document attachments (Attachments.h). Older books gain the tables when opened;
    // nothing else in the book changes, so the migration cannot touch transactions or balances.
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS attachment_blobs(
  id INTEGER PRIMARY KEY,
  sha256 TEXT NOT NULL UNIQUE,
  size INTEGER NOT NULL,
  mime TEXT NOT NULL DEFAULT '',
  data BLOB NOT NULL);
CREATE TABLE IF NOT EXISTS attachments(
  id INTEGER PRIMARY KEY,
  txn_id INTEGER NOT NULL,
  blob_id INTEGER NOT NULL DEFAULT 0,
  name TEXT NOT NULL,
  orig_name TEXT NOT NULL DEFAULT '',
  kind INTEGER NOT NULL DEFAULT 0,
  link TEXT NOT NULL DEFAULT '',
  mime TEXT NOT NULL DEFAULT '',
  size INTEGER NOT NULL DEFAULT 0,
  sha256 TEXT NOT NULL DEFAULT '',
  added INTEGER NOT NULL DEFAULT 0,
  position INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS att_txn ON attachments(txn_id);
)SQL");
    // Account number, APR and credit limit (Types.h). A table of its own rather than new columns
    // of `accounts`: older books gain it empty when opened, so no account, transaction or balance
    // changes, and `accounts` keeps the one definition every book already has. NULL apr /
    // credit_limit mean "not set" (0% and a 0.00 limit are real values).
    db_.exec(R"SQL(
CREATE TABLE IF NOT EXISTS account_info(
  account_id INTEGER PRIMARY KEY,
  number TEXT NOT NULL DEFAULT '',
  apr INTEGER,
  apr_date INTEGER NOT NULL DEFAULT 0,
  credit_limit INTEGER);
)SQL");
    migrateBudgets();
    if (meta("schema_version").empty()) {
        DbTxn tx(db_);
        setMeta("schema_version", std::to_string(kSchemaVersion));
        auto ins = db_.prepare("INSERT INTO accounts(parent_id,name,type,placeholder) VALUES(NULL,?,?,1)");
        for (auto t : {AccountType::Asset, AccountType::Liability, AccountType::Income, AccountType::Expense, AccountType::Equity}) {
            ins.bindAll(std::string(rootName(t)), static_cast<int>(t));
            ins.run();
        }
        tx.commit();
    }
}

// Multiple named budgets. A book made before them has one unnamed budget: `budget` keyed by
// (account_id, month). It becomes budget 1 ("<year> Budget", the year of its earliest amount),
// every row copied unchanged, and it is the active and default budget. All in one transaction, so
// a failure leaves the book exactly as it was. A brand-new book gets an empty "<this year> Budget".
void Ledger::migrateBudgets() {
    bool hasBudgetId = false;
    {
        auto cols = db_.prepare("PRAGMA table_info(budget)");
        while (cols.step())
            if (cols.str(1) == "budget_id") hasBudgetId = true;
    }
    int nBudgets = 0;
    {
        auto st = db_.prepare("SELECT COUNT(*) FROM budgets");
        if (st.step()) nBudgets = st.i32(0);
    }
    if (hasBudgetId && nBudgets > 0) {
        loadActiveBudget();
        return;
    }
    DbTxn tx(db_);
    int firstMonth = 0;
    {
        auto st = db_.prepare("SELECT COALESCE(MIN(month),0) FROM budget");
        if (st.step()) firstMonth = st.i32(0);
    }
    int year = firstMonth > 0 ? firstMonth / 100 : Date::today().year();
    if (nBudgets == 0) {
        auto ins = db_.prepare("INSERT INTO budgets(id,name,start_month,months,notes,created,sort_order) VALUES(1,?,?,12,'',?,1)");
        ins.bindAll(std::to_string(year) + " Budget", year * 100 + 1, Date::today().ymd);
        ins.run();
    }
    if (!hasBudgetId) {
        Id first = 1;
        {
            auto st = db_.prepare("SELECT id FROM budgets ORDER BY sort_order, id LIMIT 1");
            if (st.step()) first = st.i64(0);
        }
        db_.exec(R"SQL(
CREATE TABLE budget_v2(
  budget_id INTEGER NOT NULL,
  account_id INTEGER NOT NULL REFERENCES accounts(id),
  month INTEGER NOT NULL,
  assigned INTEGER NOT NULL,
  PRIMARY KEY(budget_id, account_id, month));
)SQL");
        auto cp = db_.prepare("INSERT INTO budget_v2(budget_id,account_id,month,assigned) SELECT ?,account_id,month,assigned FROM budget");
        cp.bind(1, first);
        cp.run();
        db_.exec("DROP TABLE budget");
        db_.exec("ALTER TABLE budget_v2 RENAME TO budget");
    }
    tx.commit();
    loadActiveBudget();
}

void Ledger::loadActiveBudget() {
    auto exists = [&](Id id) {
        if (id <= 0) return false;
        auto st = db_.prepare("SELECT 1 FROM budgets WHERE id=?");
        st.bind(1, id);
        return st.step();
    };
    Id first = kNoId;
    {
        auto st = db_.prepare("SELECT id FROM budgets ORDER BY sort_order, id LIMIT 1");
        if (st.step()) first = st.i64(0);
    }
    Id def = std::atoll(meta("default_budget").c_str());
    if (!exists(def)) {
        def = first;
        if (def != kNoId) setMeta("default_budget", std::to_string(def));
    }
    Id act = std::atoll(meta("active_budget").c_str());
    if (!exists(act)) {
        act = def;
        if (act != kNoId) setMeta("active_budget", std::to_string(act));
    }
    activeBudget_ = act;
}

void Ledger::setActiveBudget(Id id) {
    if (id == activeBudget_) return;
    activeBudget_ = id;
    setMeta("active_budget", std::to_string(id));
    ++revision_;
}

void Ledger::upgradeAndReload() {
    checkBookSchema(db_);  // the restored book is untrusted too
    checkBookValues(db_);
    dropBookStatistics(db_);
    createSchema();
    reload();
}

void Ledger::reload() {
    payeeCache_.clear();
    loadActiveBudget();
    loadAccounts();
    ++revision_;
}

void Ledger::loadAccounts() {
    accounts_.clear();
    accountIndex_.clear();
    auto st = db_.prepare(
        "SELECT id,parent_id,name,type,kind,description,ofx_acct_id,placeholder,hidden,on_budget,sort_order,security_id FROM accounts");
    std::unordered_map<Id, Account> byId;
    while (st.step()) {
        Account a;
        a.id = st.i64(0);
        a.parentId = st.isNull(1) ? kNoId : st.i64(1);
        a.name = st.str(2);
        a.type = static_cast<AccountType>(st.i32(3));
        a.kind = static_cast<AccountKind>(st.i32(4));
        a.description = st.str(5);
        a.ofxAcctId = st.str(6);
        a.placeholder = st.i32(7) != 0;
        a.hidden = st.i32(8) != 0;
        a.onBudget = st.i32(9) != 0;
        a.sortOrder = st.i32(10);
        a.securityId = st.i64(11);
        byId[a.id] = a;
    }
    {
        auto info = db_.prepare("SELECT account_id,number,apr,apr_date,credit_limit FROM account_info");
        while (info.step()) {
            auto it = byId.find(info.i64(0));
            if (it == byId.end()) continue;
            Account& a = it->second;
            // values from the file: kept only when they are ones the app could have written
            std::string num = info.str(1);
            bool plain = num.size() <= 64;
            for (char c : num) plain = plain && std::isalnum(static_cast<unsigned char>(c)) && static_cast<unsigned char>(c) < 0x80;
            if (plain) a.number = num;
            if (!info.isNull(2) && info.i64(2) >= 0 && info.i64(2) <= 100000) a.aprMilli = static_cast<int>(info.i64(2));
            if (Date d(info.i32(3)); d.plausible()) a.aprDate = d;
            if (!info.isNull(4) && info.i64(4) >= 0 && info.i64(4) <= kMaxCreditLimitCents) a.creditLimit = Money(info.i64(4));
        }
    }
    // The parent links come from the file: a missing parent, a cycle (A -> B -> A, or an account
    // its own parent) or an absurdly deep chain would recurse or loop forever below and in every
    // walk up the tree (rollUp, Find). Such a link is cut here (in memory: the account shows as a
    // top-level one), so every parent chain is finite and ends at a root.
    constexpr size_t kMaxDepth = 256;
    for (auto& [id, a] : byId) {
        std::vector<Id> path{id};
        Id cur = id;
        while (true) {
            Id p = byId.find(cur)->second.parentId;
            if (p == kNoId) break;
            auto it = byId.find(p);
            bool loop = std::find(path.begin(), path.end(), p) != path.end();
            if (it == byId.end() || loop || path.size() >= kMaxDepth) {
                byId.find(cur)->second.parentId = kNoId;
                break;
            }
            path.push_back(p);
            cur = p;
        }
    }
    // full names, roots first (iteratively: chains are finite now)
    for (auto& [id, a] : byId) {
        if (!a.fullName.empty()) continue;
        std::vector<Account*> chain;
        for (Account* x = &a; x && x->fullName.empty();) {
            chain.push_back(x);
            x = x->parentId == kNoId ? nullptr : &byId.find(x->parentId)->second;
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            Account* x = *it;
            x->fullName = x->parentId == kNoId ? x->name : byId.find(x->parentId)->second.fullName + ":" + x->name;
        }
    }
    for (auto& [id, a] : byId) accounts_.push_back(a);
    // Sort key: root type order, then path segments (':' sorts before any char).
    std::sort(accounts_.begin(), accounts_.end(), [](const Account& x, const Account& y) {
        int tx = typeOrder(x.type), ty = typeOrder(y.type);
        auto rootX = x.fullName.substr(0, x.fullName.find(':'));
        auto rootY = y.fullName.substr(0, y.fullName.find(':'));
        if (rootX != rootY) {
            if (tx != ty) return tx < ty;
            return rootX < rootY;
        }
        std::string a = x.fullName, b = y.fullName;
        std::replace(a.begin(), a.end(), ':', '\x01');
        std::replace(b.begin(), b.end(), ':', '\x01');
        // NOTE: sort_order is stored but not yet applied (needs a per-level key to stay a strict weak order).
        return lower(a) < lower(b);
    });
    for (size_t i = 0; i < accounts_.size(); ++i) accountIndex_[accounts_[i].id] = i;
}

const Account* Ledger::account(Id id) const {
    auto it = accountIndex_.find(id);
    return it == accountIndex_.end() ? nullptr : &accounts_[it->second];
}

const Account* Ledger::findAccount(const std::string& fullName) const {
    auto l = lower(fullName);
    for (auto& a : accounts_)
        if (lower(a.fullName) == l) return &a;
    return nullptr;
}

std::vector<const Account*> Ledger::children(Id parent) const {
    std::vector<const Account*> out;
    for (auto& a : accounts_)
        if (a.parentId == parent) out.push_back(&a);
    return out;
}

std::vector<Id> Ledger::descendants(Id id, bool includeSelf) const {
    std::vector<Id> out;
    if (includeSelf) out.push_back(id);
    std::vector<Id> stack{id};
    while (!stack.empty()) {
        Id cur = stack.back();
        stack.pop_back();
        for (auto& a : accounts_)
            if (a.parentId == cur) {
                out.push_back(a.id);
                stack.push_back(a.id);
            }
    }
    return out;
}

Id Ledger::addAccount(const Account& a) {
    auto st = db_.prepare(
        "INSERT INTO accounts(parent_id,name,type,kind,description,ofx_acct_id,placeholder,hidden,on_budget,sort_order,security_id) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?)");
    if (a.parentId == kNoId) st.bindNull(1); else st.bind(1, a.parentId);
    st.bind(2, a.name).bind(3, static_cast<int>(a.type)).bind(4, static_cast<int>(a.kind)).bind(5, a.description)
        .bind(6, a.ofxAcctId).bind(7, a.placeholder ? 1 : 0).bind(8, a.hidden ? 1 : 0).bind(9, a.onBudget ? 1 : 0)
        .bind(10, a.sortOrder).bind(11, a.securityId);
    st.run();
    Id id = db_.lastInsertId();
    writeAccountInfo(id, a);
    loadAccounts();
    ++revision_;
    return id;
}

void Ledger::updateAccount(const Account& a) {
    auto st = db_.prepare(
        "UPDATE accounts SET parent_id=?,name=?,type=?,kind=?,description=?,ofx_acct_id=?,placeholder=?,hidden=?,on_budget=?,sort_order=?,"
        "security_id=? WHERE id=?");
    if (a.parentId == kNoId) st.bindNull(1); else st.bind(1, a.parentId);
    st.bind(2, a.name).bind(3, static_cast<int>(a.type)).bind(4, static_cast<int>(a.kind)).bind(5, a.description)
        .bind(6, a.ofxAcctId).bind(7, a.placeholder ? 1 : 0).bind(8, a.hidden ? 1 : 0).bind(9, a.onBudget ? 1 : 0)
        .bind(10, a.sortOrder).bind(11, a.securityId).bind(12, a.id);
    st.run();
    writeAccountInfo(a.id, a);
    loadAccounts();
    ++revision_;
}

void Ledger::writeAccountInfo(Id id, const Account& a) {
    bool any = !a.number.empty() || a.aprMilli || a.aprDate.valid() || a.creditLimit;
    if (!any) {
        auto del = db_.prepare("DELETE FROM account_info WHERE account_id=?");
        del.bind(1, id);
        del.run();
        return;
    }
    auto up = db_.prepare("INSERT OR REPLACE INTO account_info(account_id,number,apr,apr_date,credit_limit) VALUES(?,?,?,?,?)");
    up.bind(1, id).bind(2, a.number);
    if (a.aprMilli) up.bind(3, static_cast<int64_t>(*a.aprMilli)); else up.bindNull(3);
    up.bind(4, a.aprDate.valid() ? a.aprDate.ymd : 0);
    if (a.creditLimit) up.bind(5, a.creditLimit->cents); else up.bindNull(5);
    up.run();
}

Id Ledger::ensureAccount(const std::string& fullName, AccountType type, AccountKind kind) {
    if (auto a = findAccount(fullName)) return a->id;
    auto parts = splitPath(fullName);
    Id parent = kNoId;
    std::string path;
    for (size_t i = 0; i < parts.size(); ++i) {
        path = path.empty() ? parts[i] : path + ":" + parts[i];
        if (auto a = findAccount(path)) {
            parent = a->id;
            continue;
        }
        Account a;
        a.parentId = parent;
        a.name = parts[i];
        a.type = type;
        a.kind = (i + 1 == parts.size()) ? kind : AccountKind::Generic;
        parent = addAccount(a);
    }
    return parent;
}

std::vector<const Account*> Ledger::budgetCategories(bool includeHidden) const {
    std::vector<const Account*> out;
    for (auto& a : accounts_) {
        if (a.type != AccountType::Expense || a.placeholder || (a.hidden && !includeHidden)) continue;
        bool hasChild = false;
        for (auto& b : accounts_)
            if (b.parentId == a.id) { hasChild = true; break; }
        if (!hasChild) out.push_back(&a);
    }
    return out;
}

// ---------------------------------------------------------------- transactions

Id Ledger::payeeId(const std::string& name) {
    if (name.empty()) return 0;
    auto key = lower(name);
    if (auto it = payeeCache_.find(key); it != payeeCache_.end()) return it->second;
    auto sel = db_.prepare("SELECT id FROM payees WHERE name=?");
    sel.bind(1, name);
    Id id;
    if (sel.step()) {
        id = sel.i64(0);
    } else {
        auto ins = db_.prepare("INSERT INTO payees(name) VALUES(?)");
        ins.bind(1, name);
        ins.run();
        id = db_.lastInsertId();
    }
    payeeCache_[key] = id;
    return id;
}

void Ledger::insertSplits(const Transaction& t) {
    auto st = db_.prepare(
        "INSERT INTO splits(id,txn_id,account_id,amount,memo,state,reconcile_date,fitid,position,quantity) VALUES(?,?,?,?,?,?,?,?,?,?)");
    int pos = 0;
    for (auto& s : t.splits) {
        if (!account(s.accountId)) throw DbError("split references unknown account " + std::to_string(s.accountId));
        if (s.id) st.bind(1, s.id); else st.bindNull(1);
        st.bind(2, t.id).bind(3, s.accountId).bind(4, s.amount.cents).bind(5, s.memo)
            .bind(6, std::string(1, static_cast<char>(s.state))).bind(7, s.reconcileDate.ymd).bind(8, s.fitid).bind(9, pos++)
            .bind(10, s.quantity);
        st.run();
    }
}

Id Ledger::addTransaction(Transaction& t) {
    if (!t.imbalance().isZero()) throw DbError("transaction does not balance by " + t.imbalance().toPlain());
    if (t.splits.empty()) throw DbError("transaction has no splits");
    DbTxn tx(db_);
    auto st = db_.prepare("INSERT INTO transactions(id,date,num,payee_id,memo) VALUES(?,?,?,?,?)");
    if (t.id) st.bind(1, t.id); else st.bindNull(1);
    st.bind(2, t.date.ymd).bind(3, t.num);
    Id pid = payeeId(t.payee);
    if (pid) st.bind(4, pid); else st.bindNull(4);
    st.bind(5, t.memo);
    st.run();
    t.id = db_.lastInsertId();
    insertSplits(t);
    // fill split ids (in position order)
    auto ids = db_.prepare("SELECT id FROM splits WHERE txn_id=? ORDER BY position");
    ids.bind(1, t.id);
    for (auto& s : t.splits) {
        if (!ids.step()) break;
        s.id = ids.i64(0);
        s.txnId = t.id;
    }
    tx.commit();
    ++revision_;
    return t.id;
}

void Ledger::updateTransaction(const Transaction& t) {
    if (!t.imbalance().isZero()) throw DbError("transaction does not balance");
    DbTxn tx(db_);
    auto st = db_.prepare("UPDATE transactions SET date=?,num=?,payee_id=?,memo=? WHERE id=?");
    st.bind(1, t.date.ymd).bind(2, t.num);
    Id pid = payeeId(t.payee);
    if (pid) st.bind(3, pid); else st.bindNull(3);
    st.bind(4, t.memo).bind(5, t.id);
    st.run();
    auto del = db_.prepare("DELETE FROM splits WHERE txn_id=?");
    del.bind(1, t.id);
    del.run();
    insertSplits(t);
    tx.commit();
    ++revision_;
}

void Ledger::deleteTransaction(Id id) {
    DbTxn tx(db_);
    auto a = db_.prepare("DELETE FROM splits WHERE txn_id=?");
    a.bind(1, id);
    a.run();
    auto c = db_.prepare("DELETE FROM inv_txn WHERE txn_id=?");  // its investment action, if any
    c.bind(1, id);
    c.run();
    // its attachments (the contents stay until the book is next opened, so undo can restore them;
    // makeDeleteTransaction puts the rows back)
    auto d = db_.prepare("DELETE FROM attachments WHERE txn_id=?");
    d.bind(1, id);
    d.run();
    auto b = db_.prepare("DELETE FROM transactions WHERE id=?");
    b.bind(1, id);
    b.run();
    tx.commit();
    ++revision_;
}

std::optional<Transaction> Ledger::transaction(Id id) const {
    auto st = db_.prepare(
        "SELECT t.id,t.date,t.num,COALESCE(p.name,''),t.memo FROM transactions t LEFT JOIN payees p ON p.id=t.payee_id WHERE t.id=?");
    st.bind(1, id);
    if (!st.step()) return std::nullopt;
    Transaction t;
    t.id = st.i64(0);
    t.date = Date(st.i32(1));
    t.num = st.str(2);
    t.payee = st.str(3);
    t.memo = st.str(4);
    auto ss = db_.prepare(
        "SELECT id,account_id,amount,memo,state,reconcile_date,fitid,quantity FROM splits WHERE txn_id=? ORDER BY position,id");
    ss.bind(1, id);
    while (ss.step()) {
        Split s;
        s.id = ss.i64(0);
        s.txnId = t.id;
        s.accountId = ss.i64(1);
        s.amount = Money(ss.i64(2));
        s.memo = ss.str(3);
        auto stt = ss.str(4);
        s.state = static_cast<ClearState>(stt.empty() ? 'n' : stt[0]);
        s.reconcileDate = Date(ss.i32(5));
        s.fitid = ss.str(6);
        s.quantity = ss.i64(7);
        t.splits.push_back(std::move(s));
    }
    return t;
}

std::vector<Transaction> Ledger::transactions(Date from, Date to) const {
    std::vector<Transaction> out;
    std::unordered_map<Id, size_t> idx;
    auto st = db_.prepare(
        "SELECT t.id,t.date,t.num,COALESCE(p.name,''),t.memo FROM transactions t LEFT JOIN payees p ON p.id=t.payee_id "
        "WHERE t.date BETWEEN ? AND ? ORDER BY t.date,t.id");
    st.bindAll(from.ymd, to.ymd);
    while (st.step()) {
        Transaction t;
        t.id = st.i64(0);
        t.date = Date(st.i32(1));
        t.num = st.str(2);
        t.payee = st.str(3);
        t.memo = st.str(4);
        idx[t.id] = out.size();
        out.push_back(std::move(t));
    }
    auto ss = db_.prepare(
        "SELECT s.id,s.txn_id,s.account_id,s.amount,s.memo,s.state,s.reconcile_date,s.fitid,s.quantity FROM splits s "
        "JOIN transactions t ON t.id=s.txn_id WHERE t.date BETWEEN ? AND ? ORDER BY s.txn_id,s.position,s.id");
    ss.bindAll(from.ymd, to.ymd);
    while (ss.step()) {
        Split s;
        s.id = ss.i64(0);
        s.txnId = ss.i64(1);
        s.accountId = ss.i64(2);
        s.amount = Money(ss.i64(3));
        s.memo = ss.str(4);
        auto stt = ss.str(5);
        s.state = static_cast<ClearState>(stt.empty() ? 'n' : stt[0]);
        s.reconcileDate = Date(ss.i32(6));
        s.fitid = ss.str(7);
        s.quantity = ss.i64(8);
        out[idx[s.txnId]].splits.push_back(std::move(s));
    }
    return out;
}

int Ledger::transactionCount() const {
    auto st = db_.prepare("SELECT COUNT(*) FROM transactions");
    st.step();
    return st.i32(0);
}

int Ledger::splitCount(Id accountId) const {
    auto st = db_.prepare("SELECT COUNT(*) FROM splits WHERE account_id=?");
    st.bind(1, accountId);
    st.step();
    return st.i32(0);
}

void Ledger::setSplitState(Id splitId, ClearState s, Date reconcileDate) {
    auto st = db_.prepare("UPDATE splits SET state=?, reconcile_date=? WHERE id=?");
    st.bind(1, std::string(1, static_cast<char>(s))).bind(2, reconcileDate.ymd).bind(3, splitId);
    st.run();
    ++revision_;
}

void Ledger::setSplitFitid(Id splitId, const std::string& fitid) {
    auto st = db_.prepare("UPDATE splits SET fitid=? WHERE id=?");
    st.bindAll(fitid, splitId);
    st.run();
    ++revision_;
}

std::optional<Id> Ledger::findSplitByFitid(Id accountId, const std::string& fitid) const {
    auto st = db_.prepare("SELECT id FROM splits WHERE account_id=? AND fitid=? LIMIT 1");
    st.bindAll(accountId, fitid);
    if (st.step()) return st.i64(0);
    return std::nullopt;
}

// ---------------------------------------------------------------- register / balances

std::vector<RegisterRow> Ledger::registerRows(Id accountId) const {
    std::vector<RegisterRow> rows;
    std::unordered_map<Id, size_t> byTxn;
    auto st = db_.prepare(
        "SELECT t.id,t.date,t.num,COALESCE(p.name,''),t.memo,s.id,s.amount,s.state,s.memo,s.fitid "
        "FROM splits s JOIN transactions t ON t.id=s.txn_id LEFT JOIN payees p ON p.id=t.payee_id "
        "WHERE s.account_id=? ORDER BY t.date,t.id,s.position");
    st.bind(1, accountId);
    while (st.step()) {
        Id tid = st.i64(0);
        if (auto it = byTxn.find(tid); it != byTxn.end()) {
            rows[it->second].amount += Money(st.i64(6));
            continue;
        }
        RegisterRow r;
        r.txnId = tid;
        r.date = Date(st.i32(1));
        r.num = st.str(2);
        r.payee = st.str(3);
        r.memo = st.str(4);
        r.splitId = st.i64(5);
        r.amount = Money(st.i64(6));
        auto s = st.str(7);
        r.state = static_cast<ClearState>(s.empty() ? 'n' : s[0]);
        if (r.memo.empty()) r.memo = st.str(8);
        r.hasFitid = !st.str(9).empty();
        byTxn[tid] = rows.size();
        rows.push_back(std::move(r));
    }
    auto others = db_.prepare(
        "SELECT o.txn_id,o.account_id FROM splits o WHERE o.txn_id IN (SELECT txn_id FROM splits WHERE account_id=?1) "
        "AND o.account_id<>?1 ORDER BY o.txn_id,o.position");
    others.bind(1, accountId);
    std::unordered_map<Id, std::vector<Id>> counter;
    std::unordered_map<Id, int> totalSplits;
    while (others.step()) counter[others.i64(0)].push_back(others.i64(1));
    auto cnt = db_.prepare(
        "SELECT txn_id,COUNT(*) FROM splits WHERE txn_id IN (SELECT txn_id FROM splits WHERE account_id=?) GROUP BY txn_id");
    cnt.bind(1, accountId);
    while (cnt.step()) totalSplits[cnt.i64(0)] = cnt.i32(1);
    Money bal;
    for (auto& r : rows) {
        bal += r.amount;
        r.balance = bal;
        r.splitCount = totalSplits[r.txnId];
        auto& c = counter[r.txnId];
        std::set<Id> uniq(c.begin(), c.end());
        if (uniq.size() == 1) {
            r.counterId = *uniq.begin();
            if (auto a = account(r.counterId)) r.counterName = a->fullName;
        } else if (uniq.empty()) {
            r.counterName = "";
        } else {
            r.counterName = "-- Split Transaction --";
        }
    }
    return rows;
}

Money Ledger::balance(Id accountId, std::optional<Date> asOf, bool includeChildren) const {
    std::vector<Id> ids = includeChildren ? descendants(accountId) : std::vector<Id>{accountId};
    std::string in;
    for (auto id : ids) in += (in.empty() ? "" : ",") + std::to_string(id);
    std::string sql = "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id IN (" + in + ")";
    if (asOf) sql += " AND t.date <= " + std::to_string(asOf->ymd);
    auto st = db_.prepare(sql);
    st.step();
    return Money(st.i64(0));
}

Money Ledger::reconciledBalance(Id accountId, bool includeCleared) const {
    auto st = db_.prepare(includeCleared
                              ? "SELECT COALESCE(SUM(amount),0) FROM splits WHERE account_id=? AND state IN ('y','c')"
                              : "SELECT COALESCE(SUM(amount),0) FROM splits WHERE account_id=? AND state='y'");
    st.bind(1, accountId);
    st.step();
    return Money(st.i64(0));
}

std::unordered_map<Id, Money> Ledger::allBalances(std::optional<Date> asOf) const {
    std::unordered_map<Id, Money> out;
    auto st = db_.prepare(
        "SELECT s.account_id,SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE t.date<=? GROUP BY s.account_id");
    st.bind(1, asOf ? asOf->ymd : 99991231);
    while (st.step()) out[st.i64(0)] = Money(st.i64(1));
    return out;
}

std::unordered_map<Id, Money> Ledger::rollUp(const std::unordered_map<Id, Money>& own) const {
    std::unordered_map<Id, Money> out;
    for (auto& [id, m] : own) {
        Id cur = id;
        while (cur != kNoId) {
            out[cur] += m;
            auto a = account(cur);
            cur = a ? a->parentId : kNoId;
        }
    }
    return out;
}

std::unordered_map<Id, Money> Ledger::activity(Date from, Date to) const {
    std::unordered_map<Id, Money> out;
    auto st = db_.prepare(
        "SELECT s.account_id,SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "WHERE t.date BETWEEN ? AND ? GROUP BY s.account_id");
    st.bindAll(from.ymd, to.ymd);
    while (st.step()) out[st.i64(0)] = Money(st.i64(1));
    return out;
}

std::vector<MonthTotals> Ledger::incomeExpenseByMonth(int fromKey, int toKey) const {
    std::map<int, MonthTotals> m;
    for (int k = fromKey; k <= toKey; k = monthKeyAdd(k, 1)) m[k].monthKey = k;
    auto st = db_.prepare(
        "SELECT t.date/100 AS mk, a.type, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "JOIN accounts a ON a.id=s.account_id WHERE a.type IN (2,3) AND t.date/100 BETWEEN ? AND ? GROUP BY mk, a.type");
    st.bindAll(fromKey, toKey);
    while (st.step()) {
        auto& row = m[st.i32(0)];
        row.monthKey = st.i32(0);
        Money v(st.i64(2));
        if (static_cast<AccountType>(st.i32(1)) == AccountType::Income) row.income += -v;
        else row.expense += v;
    }
    std::vector<MonthTotals> out;
    for (auto& [k, v] : m) out.push_back(v);
    return out;
}

std::unordered_map<Id, Money> Ledger::balancesBroughtForward(Date start) const {
    auto out = allBalances(start.addDays(-1));
    auto st = db_.prepare(
        "SELECT s.account_id,SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id "
        "WHERE t.date=? AND EXISTS(SELECT 1 FROM splits e JOIN accounts ea ON ea.id=e.account_id "
        "WHERE e.txn_id=t.id AND ea.type=4) GROUP BY s.account_id");
    st.bind(1, start.ymd);
    while (st.step()) out[st.i64(0)] += Money(st.i64(1));
    return out;
}

std::vector<std::pair<int, Money>> Ledger::netWorthByMonth(int fromKey, int toKey) const {
    // balance before fromKey, then accumulate month deltas.
    Date start = Date(fromKey * 100 + 1);
    auto st0 = db_.prepare(
        "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
        "WHERE a.type IN (0,1) AND t.date < ?");
    st0.bind(1, start.ymd);
    st0.step();
    Money running(st0.i64(0));
    std::map<int, Money> delta;
    auto st = db_.prepare(
        "SELECT t.date/100 AS mk, SUM(s.amount) FROM splits s JOIN transactions t ON t.id=s.txn_id JOIN accounts a ON a.id=s.account_id "
        "WHERE a.type IN (0,1) AND t.date/100 BETWEEN ? AND ? GROUP BY mk");
    st.bindAll(fromKey, toKey);
    while (st.step()) delta[st.i32(0)] = Money(st.i64(1));
    std::vector<std::pair<int, Money>> out;
    for (int k = fromKey; k <= toKey; k = monthKeyAdd(k, 1)) {
        running += delta[k];
        out.emplace_back(k, running);  // assets (+) plus liabilities (raw negative) = net worth
    }
    return out;
}

Date Ledger::firstTransactionDate() const {
    auto st = db_.prepare("SELECT COALESCE(MIN(date),0) FROM transactions");
    st.step();
    return Date(st.i32(0));
}

Date Ledger::lastTransactionDate() const {
    auto st = db_.prepare("SELECT COALESCE(MAX(date),0) FROM transactions");
    st.step();
    return Date(st.i32(0));
}

// ---------------------------------------------------------------- payees

std::vector<std::string> Ledger::payees() const {
    std::vector<std::string> out;
    auto st = db_.prepare("SELECT name FROM payees ORDER BY name COLLATE NOCASE");
    while (st.step()) out.push_back(st.str(0));
    return out;
}

std::optional<Id> Ledger::lastCounterAccountForPayee(const std::string& payee, Id fromAccount) const {
    auto st = db_.prepare(
        "SELECT o.account_id FROM transactions t JOIN payees p ON p.id=t.payee_id "
        "JOIN splits o ON o.txn_id=t.id JOIN accounts a ON a.id=o.account_id "
        "WHERE p.name=? COLLATE NOCASE AND o.account_id<>? "
        "ORDER BY (a.type IN (2,3)) DESC, t.date DESC, t.id DESC, o.position LIMIT 1");
    st.bindAll(payee, fromAccount);
    if (st.step()) return st.i64(0);
    return std::nullopt;
}

// ---------------------------------------------------------------- budget storage

Money Ledger::budgetAssigned(Id categoryId, int monthKey) const { return budgetAssignedIn(activeBudget_, categoryId, monthKey); }

Money Ledger::budgetAssignedIn(Id budgetId, Id categoryId, int monthKey) const {
    auto st = db_.prepare("SELECT assigned FROM budget WHERE budget_id=? AND account_id=? AND month=?");
    st.bindAll(budgetId, categoryId, monthKey);
    return st.step() ? Money(st.i64(0)) : Money();
}

void Ledger::setBudgetAssigned(Id categoryId, int monthKey, Money amount) { setBudgetAssignedIn(activeBudget_, categoryId, monthKey, amount); }

void Ledger::setBudgetAssignedIn(Id budgetId, Id categoryId, int monthKey, Money amount) {
    if (amount.isZero()) {
        auto st = db_.prepare("DELETE FROM budget WHERE budget_id=? AND account_id=? AND month=?");
        st.bindAll(budgetId, categoryId, monthKey);
        st.run();
    } else {
        auto st = db_.prepare("INSERT INTO budget(budget_id,account_id,month,assigned) VALUES(?,?,?,?) "
                              "ON CONFLICT(budget_id,account_id,month) DO UPDATE SET assigned=excluded.assigned");
        st.bindAll(budgetId, categoryId, monthKey, amount.cents);
        st.run();
    }
    ++revision_;
}

std::map<std::pair<Id, int>, Money> Ledger::allBudgetAssignments() const { return allBudgetAssignments(activeBudget_); }

std::map<std::pair<Id, int>, Money> Ledger::allBudgetAssignments(Id budgetId) const {
    std::map<std::pair<Id, int>, Money> out;
    auto st = db_.prepare("SELECT account_id,month,assigned FROM budget WHERE budget_id=?");
    st.bind(1, budgetId);
    while (st.step()) out[{st.i64(0), st.i32(1)}] = Money(st.i64(2));
    return out;
}

bool Ledger::carryNegative(Id categoryId) const {
    auto st = db_.prepare("SELECT carry_negative FROM budget_category WHERE account_id=?");
    st.bind(1, categoryId);
    return st.step() && st.i32(0) != 0;
}

void Ledger::setCarryNegative(Id categoryId, bool on) {
    auto st = db_.prepare("INSERT INTO budget_category(account_id,carry_negative) VALUES(?,?) "
                          "ON CONFLICT(account_id) DO UPDATE SET carry_negative=excluded.carry_negative");
    st.bindAll(categoryId, on ? 1 : 0);
    st.run();
    ++revision_;
}

// ---------------------------------------------------------------- reconcile history

void Ledger::recordReconciliation(Id accountId, Date statementDate, Money statementBalance) {
    std::time_t now = std::time(nullptr);
    char buf[32];
    std::tm tmv{};
    gmtime_s(&tmv, &now);
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tmv);
    auto st = db_.prepare("INSERT INTO reconciliations(account_id,statement_date,statement_balance,finished_at) VALUES(?,?,?,?)");
    st.bindAll(accountId, statementDate.ymd, statementBalance.cents, std::string(buf));
    st.run();
    ++revision_;
}

std::optional<std::pair<Date, Money>> Ledger::lastReconciliation(Id accountId) const {
    auto st = db_.prepare(
        "SELECT statement_date,statement_balance FROM reconciliations WHERE account_id=? ORDER BY statement_date DESC, id DESC LIMIT 1");
    st.bind(1, accountId);
    if (st.step()) return std::make_pair(Date(st.i32(0)), Money(st.i64(1)));
    return std::nullopt;
}

// ---------------------------------------------------------------- meta

std::string Ledger::meta(const std::string& key, const std::string& def) const {
    auto st = db_.prepare("SELECT value FROM meta WHERE key=?");
    st.bind(1, key);
    return st.step() ? st.str(0) : def;
}

void Ledger::setMeta(const std::string& key, const std::string& value) {
    auto st = db_.prepare("INSERT INTO meta(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    st.bindAll(key, value);
    st.run();
}

}  // namespace tf
