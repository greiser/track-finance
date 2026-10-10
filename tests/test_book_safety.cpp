// A book file is untrusted (books are shared, and attached to bug reports): what its schema can
// make the app do when it is opened and written to.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "Db.h"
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
int count(Db& db, const std::string& sql) {
    auto st = db.prepare(sql);
    return st.step() ? st.i32(0) : -1;
}
}  // namespace

TEST_CASE("Crafted book: triggers planted in the file never run") {
    auto path = freshBook("trigger");
    { Ledger l(path); }  // a normal book
    // someone edits the file: every write the app makes is meant to fire a trigger
    craft(path,
          "CREATE TABLE pwned(n INTEGER);"
          "CREATE TRIGGER t_meta AFTER INSERT ON meta BEGIN INSERT INTO pwned VALUES(1); END;"
          "CREATE TRIGGER t_meta_u AFTER UPDATE ON meta BEGIN INSERT INTO pwned VALUES(2); END;"
          "CREATE TRIGGER t_txn AFTER INSERT ON transactions BEGIN DELETE FROM accounts; END;");
    {
        Ledger l(path);  // opening writes (schema, budgets, meta)
        l.setMeta("probe", "1");
        l.setMeta("probe", "2");
        Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
        Id cat = l.ensureAccount("Expenses:Food", AccountType::Expense);
        Transaction t;
        t.date = Date(20260105);
        t.payee = "Grocer";
        t.splits = {{0, 0, chk, Money(-500)}, {0, 0, cat, Money(500)}};
        Id id = l.addTransaction(t);
        CHECK(count(l.db(), "SELECT COUNT(*) FROM pwned") == 0);
        CHECK(l.account(chk) != nullptr);
        // the app's own foreign-key cascade still works with triggers off
        l.deleteTransaction(id);
        CHECK(count(l.db(), "SELECT COUNT(*) FROM splits WHERE txn_id=" + std::to_string(id)) == 0);
    }
}

TEST_CASE("Crafted book: views, extensions and schema writes are refused") {
    auto path = freshBook("view");
    { Ledger l(path); }
    craft(path, "CREATE VIEW v_all AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT x FROM c");
    Ledger l(path);
    // a view in the file does not resolve: a query naming it fails instead of running it
    CHECK_THROWS_AS(l.db().prepare("SELECT x FROM v_all LIMIT 1"), DbError);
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
}
