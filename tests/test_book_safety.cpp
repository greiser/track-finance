// A book file is untrusted (books are shared, and attached to bug reports): what its schema can
// make the app do when it is opened and written to.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "BookSchema.h"
#include "Db.h"
#include "Budgets.h"
#include "Fixture.h"
#include "Ledger.h"

using namespace tf;

namespace {
std::string freshBook(const std::string& name) {
    auto p = (std::filesystem::temp_directory_path() / ("tf_safety_" + name + ".tfdb")).string();
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(p + suffix, ec);
    }
    return p;
}
// Edits the file as someone else would: plain SQLite, none of the app's protections.
void craft(const std::string& path, const char* sql) {
    sqlite3* db = nullptr;
    REQUIRE(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
    char* err = nullptr;
    int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    INFO((err ? err : ""));
    sqlite3_free(err);
    sqlite3_close(db);
    REQUIRE(rc == SQLITE_OK);
}
// A virtual table as a book written by another SQLite build would hold one (this build has no
// virtual-table modules to create one with): its row written straight into sqlite_schema.
std::string virtualTableSql() {
    return "PRAGMA writable_schema=ON;"
           "INSERT INTO sqlite_schema(type,name,tbl_name,rootpage,sql) VALUES('table','vt','vt',0,'CREATE VIRTUAL TABLE vt USING fts5(x)');"
           "PRAGMA writable_schema=OFF;";
}
int count(Db& db, const std::string& sql) {
    auto st = db.prepare(sql);
    return st.step() ? st.i32(0) : -1;
}
}  // namespace

// Each crafted change on its own, applied to a normal book: the book is refused before the app
// reads or writes anything, and the file is left exactly as it was.
TEST_CASE("Crafted book: objects the app did not create are refused") {
    struct Case {
        const char* what;
        const char* sql;
    };
    const Case cases[] = {
        {"trigger", "CREATE TRIGGER t_meta AFTER INSERT ON meta BEGIN DELETE FROM accounts; END;"},
        {"view", "CREATE VIEW v_all AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT x FROM c;"},
        {"cascading foreign key",
         "DROP TABLE budget_category; CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id) "
         "ON DELETE CASCADE, carry_negative INTEGER NOT NULL DEFAULT 0);"},
        {"set-null foreign key on update",
         "DROP TABLE budget_category; CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id) "
         "ON UPDATE SET NULL, carry_negative INTEGER NOT NULL DEFAULT 0);"},
        {"index expression under the app's index name", "DROP INDEX tx_date; CREATE INDEX tx_date ON transactions(abs(date));"},
        {"unknown index", "CREATE INDEX evil ON transactions(abs(date)) WHERE date > 0;"},
        {"CHECK constraint",
         "DROP TABLE budget_category; CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id), "
         "carry_negative INTEGER NOT NULL DEFAULT 0 CHECK(carry_negative < 2));"},
        {"default expression",
         "DROP TABLE budget_category; CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id), "
         "carry_negative INTEGER NOT NULL DEFAULT (random()));"},
        {"generated column",
         "DROP TABLE budget_category; CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id), "
         "carry_negative INTEGER NOT NULL DEFAULT 0, g INTEGER AS (account_id * 2));"},
        {"extra column", "ALTER TABLE meta ADD COLUMN extra TEXT;"},
        {"ON CONFLICT REPLACE on a UNIQUE constraint",
         "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE ON CONFLICT REPLACE COLLATE NOCASE);"},
        {"ON CONFLICT IGNORE on NOT NULL",
         "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL ON CONFLICT IGNORE UNIQUE COLLATE NOCASE);"},
        {"PRIMARY KEY conflict clause",
         "DROP TABLE meta; CREATE TABLE meta(key TEXT PRIMARY KEY ON CONFLICT REPLACE, value TEXT NOT NULL);"},
        {"AUTOINCREMENT added", "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL UNIQUE COLLATE NOCASE);"},
        {"type affinity changed", "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY, name BLOB NOT NULL UNIQUE COLLATE NOCASE);"},
        {"collation changed", "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE RTRIM);"},
        {"a comment inside the app's definition",
         "DROP TABLE payees; CREATE TABLE payees(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE /* CHECK */);"},
        {"the app's table name, quoted", "DROP TABLE payees; CREATE TABLE \"payees\"(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE);"},
        {"partial index", "DROP INDEX sp_acct; CREATE INDEX sp_acct ON splits(account_id) WHERE amount > 0;"},
        {"WITHOUT ROWID", "DROP TABLE meta; CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;"},
        {"virtual table", nullptr},  // made with a module this SQLite has (below)
        {"unknown table", "CREATE TABLE pwned(n INTEGER);"},
    };
    for (auto& c : cases) {
        INFO(c.what);
        auto path = freshBook("crafted");
        { Ledger l(path); }
        craft(path, c.sql ? c.sql : virtualTableSql().c_str());
        auto size = std::filesystem::file_size(path);
        CHECK_THROWS_AS(Ledger(path), UntrustedBookError);
        {
            Db raw(path);
            CHECK_FALSE(bookSchemaProblem(raw).empty());
        }
        CHECK(std::filesystem::file_size(path) == size);
    }
}

TEST_CASE("Crafted book: the refusal says what was found") {
    auto path = freshBook("message");
    { Ledger l(path); }
    craft(path, "CREATE TRIGGER t_meta AFTER INSERT ON meta BEGIN DELETE FROM accounts; END;");
    try {
        Ledger l(path);
        FAIL("opened");
    } catch (const UntrustedBookError& e) {
        std::string m = e.what();
        CHECK(m.find("did not create") != std::string::npos);
        CHECK(m.find("trigger \"t_meta\"") != std::string::npos);
    }
}

TEST_CASE("Crafted book: a refused book never loads into memory either (screenshots)") {
    auto path = freshBook("restore");
    { Ledger l(path); }
    craft(path, "CREATE VIEW v AS SELECT 1;");
    Ledger mem(":memory:");
    Db src(path);
    mem.db().restoreFrom(src);
    CHECK_THROWS_AS(mem.upgradeAndReload(), UntrustedBookError);
}

TEST_CASE("Books: connections run with untrusted-schema protections") {
    auto path = freshBook("config");
    Ledger l(path);
    // no extension can be loaded from SQL
    CHECK_THROWS(l.db().exec("SELECT load_extension('evil.dll')"));
    // the schema cannot be rewritten through writable_schema (defensive mode)
    l.db().exec("PRAGMA writable_schema=ON");
    CHECK_THROWS(l.db().exec("UPDATE sqlite_schema SET sql='x' WHERE name='meta'"));
    int on = -1;
    sqlite3_db_config(l.db().handle(), SQLITE_DBCONFIG_TRUSTED_SCHEMA, -1, &on);
    CHECK(on == 0);
    sqlite3_db_config(l.db().handle(), SQLITE_DBCONFIG_DEFENSIVE, -1, &on);
    CHECK(on == 1);
    sqlite3_db_config(l.db().handle(), SQLITE_DBCONFIG_ENABLE_TRIGGER, -1, &on);
    CHECK(on == 0);
    // the app's own foreign-key cascade works with triggers off
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
    Id cat = l.ensureAccount("Expenses:Food", AccountType::Expense);
    Transaction t;
    t.date = Date(20260105);
    t.payee = "Grocer";
    t.splits = {{0, 0, chk, Money(-500)}, {0, 0, cat, Money(500)}};
    Id id = l.addTransaction(t);
    l.deleteTransaction(id);
    CHECK(count(l.db(), "SELECT COUNT(*) FROM splits WHERE txn_id=" + std::to_string(id)) == 0);
}

namespace {
// What a book holds, read with plain SQL (no app code): it must not change by being opened.
struct Digest {
    int64_t txns = 0, splits = 0, splitSum = 0, splitAbs = 0, accounts = 0, budgetCells = 0, budgetSum = 0;
    bool operator==(const Digest&) const = default;
};
Digest digest(Db& db) {
    Digest d;
    auto one = [&](const char* sql) {
        auto st = db.prepare(sql);
        return st.step() ? st.i64(0) : -1;
    };
    d.txns = one("SELECT COUNT(*) FROM transactions");
    d.splits = one("SELECT COUNT(*) FROM splits");
    d.splitSum = one("SELECT COALESCE(SUM(amount * (account_id % 97)),0) FROM splits");
    d.splitAbs = one("SELECT COALESCE(SUM(abs(amount)),0) FROM splits");
    d.accounts = one("SELECT COUNT(*) FROM accounts");
    d.budgetCells = one("SELECT COUNT(*) FROM budget");
    d.budgetSum = one("SELECT COALESCE(SUM(assigned * (month % 13)),0) FROM budget");
    return d;
}
}  // namespace

TEST_CASE("Books made by every earlier version still open, their data unchanged") {
    const char* versions[] = {"28525e3", "d9d7ae1", "beaff0c", "f55ed6d_1", "2dbeff0_1", "49e2d0f"};
    for (auto v : versions) {
        INFO(v);
        auto path = freshBook(std::string("old_") + v);
        std::filesystem::copy_file(std::string(TF_TEST_DATA_DIR) + "/old_books/book_" + v + ".tfdb", path);
        Digest before;
        {
            Db raw(path);
            CHECK(bookSchemaProblem(raw).empty());
            before = digest(raw);
        }
        CHECK(before.txns > 400);
        {
            Ledger l(path);  // migrates
            CHECK(l.transactionCount() == before.txns);
        }
        {
            Ledger l(path);  // and opens again once migrated
            CHECK(digest(l.db()) == before);
            CHECK(bookSchemaProblem(l.db()).empty());
        }
    }
}

TEST_CASE("Books: the current fixture passes; SQLite statistics are allowed and dropped on open") {
    auto path = freshBook("fixture");
    buildFixture(path, TF_DATA_DIR);
    {
        Db raw(path);
        CHECK(bookSchemaProblem(raw) == "");
        raw.exec("ANALYZE");  // planner statistics: data, never code
        CHECK(bookSchemaProblem(raw) == "");
        CHECK(count(raw, "SELECT COUNT(*) FROM sqlite_schema WHERE name='sqlite_stat1'") == 1);
    }
    {
        Ledger l(path);
        CHECK(count(l.db(), "SELECT COUNT(*) FROM sqlite_schema WHERE name LIKE 'sqlite_stat%'") == 0);
    }
}

TEST_CASE("Books: a brand-new book holds only known rows (BookSchemaKnown.inc is current)") {
    Ledger l(":memory:");
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
    (void)chk;
    CHECK(bookSchemaProblem(l.db()) == "");
}

TEST_CASE("Crafted book: a cleaned copy keeps the plain data and nothing else") {
    auto path = freshBook("clean_src");
    buildFixture(path, TF_DATA_DIR);
    Digest before;
    {
        Db raw(path);
        before = digest(raw);
    }
    craft(path,
          "CREATE TRIGGER t_meta AFTER INSERT ON meta BEGIN DELETE FROM accounts; END;"
          "CREATE VIEW v AS SELECT 1;"
          "CREATE TABLE pwned(n INTEGER);"
          "DROP TABLE budget_category;"
          "CREATE TABLE budget_category(account_id INTEGER PRIMARY KEY REFERENCES accounts(id) ON DELETE CASCADE, "
          "carry_negative INTEGER NOT NULL DEFAULT (random()), g INTEGER AS (abs(account_id)));"
          "INSERT INTO budget_category(account_id, carry_negative) VALUES(7, 1);");
    craft(path, virtualTableSql().c_str());
    CHECK_THROWS_AS(Ledger(path), UntrustedBookError);
    auto dst = freshBook("clean_dst");
    auto r = writeCleanCopy(path, dst);
    CHECK(r.tables > 10);
    CHECK(r.skipped.find("trigger \"t_meta\"") != std::string::npos);
    CHECK(r.skipped.find("view \"v\"") != std::string::npos);
    CHECK(r.skipped.find("table \"pwned\"") != std::string::npos);
    CHECK(r.skipped.find("computed columns of \"budget_category\"") != std::string::npos);
    {
        Db raw(dst);
        CHECK(bookSchemaProblem(raw) == "");
        CHECK(digest(raw) == before);
        CHECK(count(raw, "SELECT COUNT(*) FROM budget_category WHERE account_id=7 AND carry_negative=1") == 1);
        CHECK(count(raw, "SELECT COUNT(*) FROM sqlite_schema WHERE name IN ('pwned','v','t_meta','vt')") == 0);
    }
    Ledger l(dst);
    CHECK(l.transactionCount() == before.txns);
    // the source was only read
    CHECK_THROWS_AS(Ledger(path), UntrustedBookError);
    // never over an existing file
    CHECK_THROWS(writeCleanCopy(path, dst));
}

TEST_CASE("Crafted book: an old-version book is cleaned too") {
    auto path = freshBook("clean_old");
    std::filesystem::copy_file(std::string(TF_TEST_DATA_DIR) + "/old_books/book_28525e3.tfdb", path);
    Digest before;
    {
        Db raw(path);
        before = digest(raw);
    }
    craft(path, "CREATE VIEW v AS SELECT 1;");
    auto dst = freshBook("clean_old_dst");
    writeCleanCopy(path, dst);
    Ledger l(dst);
    CHECK(l.transactionCount() == before.txns);
    CHECK(digest(l.db()).budgetSum == before.budgetSum);
    CHECK(digest(l.db()).splitSum == before.splitSum);
}

TEST_CASE("Crafted book: account parent cycles and damaged budget months open safely") {
    auto path = freshBook("cycle");
    {
        Ledger l(path);
        Id a = l.ensureAccount("Expenses:Food:Groceries", AccountType::Expense);
        Id b = l.findAccount("Expenses:Food")->id;
        Id c = l.ensureAccount("Expenses:Loop", AccountType::Expense);
        l.db().exec("PRAGMA foreign_keys=OFF");
        // Food -> Groceries -> Food, Loop its own parent, and a parent that does not exist
        l.db().exec("UPDATE accounts SET parent_id=" + std::to_string(a) + " WHERE id=" + std::to_string(b));
        l.db().exec("UPDATE accounts SET parent_id=id WHERE id=" + std::to_string(c));
        l.db().exec("INSERT INTO accounts(parent_id,name,type,placeholder) VALUES(99999,'Orphan',3,0)");
        l.db().exec("UPDATE budgets SET start_month=202650, months=100000");
    }
    Ledger l(path);  // used to recurse until the stack overflowed
    CHECK(l.accounts().size() >= 8);
    for (auto& acc : l.accounts()) {
        CHECK(acc.fullName.size() < 200);
        int steps = 0;
        for (Id cur = acc.id; cur != kNoId && steps < 1000; ++steps) cur = l.account(cur)->parentId;
        CHECK(steps < 1000);
    }
    auto bs = listBudgets(l);
    REQUIRE_FALSE(bs.empty());
    CHECK(bs[0].startMonth == 202601);
    CHECK(bs[0].months == 12);
    CHECK(periodLabel(202650, 1) == "? 2026");
}

TEST_CASE("Crafted book: values the app's arithmetic cannot take are refused on open") {
    struct Case {
        const char* name;
        const char* sql;
        const char* says;
    };
    // an account numbered 0 was its own child: every walk of the tree grew without end
    const Case cases[] = {
        {"id0", "PRAGMA foreign_keys=OFF; UPDATE accounts SET id=0 WHERE id=(SELECT MAX(id) FROM accounts);", "an account numbered 0"},
        {"idneg", "INSERT INTO accounts(id,parent_id,name,type) VALUES(-5,NULL,'Neg',3);", "an account numbered -5"},
        {"huge", "INSERT INTO transactions(id,date) VALUES(1,20260101);"
                 "INSERT INTO splits(txn_id,account_id,amount) VALUES(1,(SELECT MAX(id) FROM accounts),9000000000000000000);",
         "a transaction amount"},
        {"real", "INSERT INTO transactions(id,date) VALUES(1,20260101);"
                 "INSERT INTO splits(txn_id,account_id,amount) VALUES(1,(SELECT MAX(id) FROM accounts),1e30);",
         "a transaction amount"},
        // each within the ceiling, but SUM() of them overflows (it used to fail while drawing)
        {"total", "INSERT INTO transactions(id,date) VALUES(1,20260101);"
                  "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<5000) "
                  "INSERT INTO splits(txn_id,account_id,amount) SELECT 1,(SELECT MAX(id) FROM accounts),1000000000000000 FROM n;",
         "adding up to more"},
        {"budget", "INSERT INTO budget(budget_id,account_id,month,assigned) VALUES(1,(SELECT MAX(id) FROM accounts),202601,-9000000000000000000);",
         "a budget amount"},
    };
    for (const auto& c : cases) {
        INFO(c.name);
        auto path = freshBook(std::string("values_") + c.name);
        { Ledger l(path); }
        craft(path, c.sql);
        try {
            Ledger l(path);
            FAIL("opened");
        } catch (const DamagedBookError& e) {
            CHECK(std::string(e.what()).find(c.says) != std::string::npos);
        }
    }
    // an untouched book still opens, and a book at the ceilings opens
    auto path = freshBook("values_ok");
    { Ledger l(path); }
    craft(path, "INSERT INTO transactions(id,date) VALUES(1,20260101);"
                "INSERT INTO splits(txn_id,account_id,amount) VALUES(1,(SELECT MAX(id) FROM accounts),1000000000000000);"
                "INSERT INTO splits(txn_id,account_id,amount) VALUES(1,(SELECT MIN(id) FROM accounts),-1000000000000000);");
    Ledger l(path);
    CHECK(bookValuesProblem(l.db()).empty());
}
