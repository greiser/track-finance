#include "Db.h"

#include <sqlite3.h>

namespace tf {

namespace {
[[noreturn]] void fail(sqlite3* db, const std::string& what) {
    throw DbError(what + ": " + (db ? sqlite3_errmsg(db) : "no db"));
}
}  // namespace

namespace {
// A book is untrusted (books are shared): its schema may carry triggers, views, CHECK or index
// expressions written by someone else. Before any statement runs: no trigger or view of a book
// ever runs or resolves (the app defines none, and BookSchema.h refuses books that hold any),
// schema expressions may only call harmless functions, no extension can be loaded, shadow
// tables and the schema itself cannot be written directly, a damaged b-tree page is detected.
sqlite3* openHardened(const std::string& path, int flags) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, flags, nullptr) != SQLITE_OK) {
        std::string msg = db ? sqlite3_errmsg(db) : "open failed";
        sqlite3_close(db);
        throw DbError("open " + path + ": " + msg);
    }
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, nullptr);
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_VIEW, 0, nullptr);
    sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr);
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, nullptr);
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
    return db;
}
}  // namespace

Db::Db(const std::string& path) {
    db_ = openHardened(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI);
    exec("PRAGMA cell_size_check=ON");
    exec("PRAGMA foreign_keys=ON");
}

Db::Db(const std::string& path, Mode) {
    db_ = openHardened(path, SQLITE_OPEN_READONLY);
    exec("PRAGMA cell_size_check=ON");
    exec("PRAGMA query_only=ON");
}

Db::~Db() {
    if (db_) sqlite3_close_v2(db_);
}

void Db::exec(std::string_view sql) {
    char* err = nullptr;
    std::string s(sql);
    if (sqlite3_exec(db_, s.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "?";
        sqlite3_free(err);
        throw DbError("exec failed: " + msg + " in: " + s.substr(0, 200));
    }
}

Stmt Db::prepare(std::string_view sql) { return Stmt(db_, sql); }
int64_t Db::lastInsertId() const { return sqlite3_last_insert_rowid(db_); }
int Db::changes() const { return sqlite3_changes(db_); }

void Db::restoreFrom(Db& from) {
    sqlite3_backup* b = sqlite3_backup_init(db_, "main", from.db_, "main");
    if (!b) fail(db_, "backup init");
    sqlite3_backup_step(b, -1);
    if (sqlite3_backup_finish(b) != SQLITE_OK) fail(db_, "backup");
}

void Db::saveTo(const std::string& path) {
    Db out(path);
    out.restoreFrom(*this);
}

Stmt::Stmt(sqlite3* db, std::string_view sql) : db_(db) {
    if (sqlite3_prepare_v2(db, sql.data(), static_cast<int>(sql.size()), &st_, nullptr) != SQLITE_OK)
        fail(db, "prepare '" + std::string(sql.substr(0, 120)) + "'");
}

Stmt::~Stmt() {
    if (st_) sqlite3_finalize(st_);
}

Stmt& Stmt::bind(int idx, int64_t v) {
    if (sqlite3_bind_int64(st_, idx, v) != SQLITE_OK) fail(db_, "bind");
    return *this;
}
Stmt& Stmt::bind(int idx, const std::string& v) {
    if (sqlite3_bind_text(st_, idx, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK) fail(db_, "bind");
    return *this;
}
Stmt& Stmt::bindBlob(int idx, const std::string& v) {
    if (sqlite3_bind_blob64(st_, idx, v.data(), static_cast<sqlite3_uint64>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK) fail(db_, "bind");
    return *this;
}
Stmt& Stmt::bindNull(int idx) {
    sqlite3_bind_null(st_, idx);
    return *this;
}

bool Stmt::step() {
    int rc = sqlite3_step(st_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(db_, "step");
}

void Stmt::reset() {
    sqlite3_reset(st_);
    sqlite3_clear_bindings(st_);
}

int64_t Stmt::i64(int col) const { return sqlite3_column_int64(st_, col); }
double Stmt::dbl(int col) const { return sqlite3_column_double(st_, col); }
std::string Stmt::str(int col) const {
    auto p = reinterpret_cast<const char*>(sqlite3_column_text(st_, col));
    return p ? std::string(p, static_cast<size_t>(sqlite3_column_bytes(st_, col))) : std::string();
}
std::string Stmt::blob(int col) const {
    auto p = static_cast<const char*>(sqlite3_column_blob(st_, col));
    int n = sqlite3_column_bytes(st_, col);
    return p && n > 0 ? std::string(p, static_cast<size_t>(n)) : std::string();
}
bool Stmt::isNull(int col) const { return sqlite3_column_type(st_, col) == SQLITE_NULL; }

DbTxn::DbTxn(Db& db) : db_(db) {
    nested_ = sqlite3_get_autocommit(db.handle()) == 0;
    if (!nested_) db_.exec("BEGIN");
}
DbTxn::~DbTxn() {
    if (!done_ && !nested_) {
        try { db_.exec("ROLLBACK"); } catch (...) {}
    }
}
void DbTxn::commit() {
    if (!done_ && !nested_) db_.exec("COMMIT");
    done_ = true;
}

}  // namespace tf
