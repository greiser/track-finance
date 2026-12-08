// Minimal RAII wrapper over sqlite3. Throws tf::DbError on failure.
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

namespace tf {

struct DbError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Stmt;

class Db {
public:
    Db() = default;
    explicit Db(const std::string& path);  // ":memory:" for in-memory
    enum Mode { ReadOnly };
    // Opened read-only and query_only (an untrusted file read for a cleaned copy).
    Db(const std::string& path, Mode);
    ~Db();
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    Db(Db&& o) noexcept : db_(o.db_) { o.db_ = nullptr; }

    void exec(std::string_view sql);
    Stmt prepare(std::string_view sql);
    int64_t lastInsertId() const;
    int changes() const;
    sqlite3* handle() const { return db_; }
    // Copies the whole database `from` into this one (sqlite3 backup API).
    void restoreFrom(Db& from);
    void saveTo(const std::string& path);

private:
    sqlite3* db_ = nullptr;
};

class Stmt {
public:
    Stmt(sqlite3* db, std::string_view sql);
    ~Stmt();
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    Stmt(Stmt&& o) noexcept : db_(o.db_), st_(o.st_) { o.st_ = nullptr; }

    Stmt& bind(int idx, int64_t v);
    Stmt& bind(int idx, int v) { return bind(idx, static_cast<int64_t>(v)); }
    Stmt& bind(int idx, const std::string& v);
    Stmt& bind(int idx, const char* v) { return bind(idx, std::string(v)); }
    Stmt& bindNull(int idx);
    // Binary data (attachments): bound as a BLOB, never as text.
    Stmt& bindBlob(int idx, const std::string& bytes);
    // Bind a sequence: s.bindAll(a, b, c) binds 1..n
    template <typename... T>
    Stmt& bindAll(const T&... v) {
        int i = 1;
        (bind(i++, v), ...);
        return *this;
    }

    bool step();       // true if a row is available
    void run() { step(); reset(); }
    void reset();

    int64_t i64(int col) const;
    int i32(int col) const { return static_cast<int>(i64(col)); }
    double dbl(int col) const;
    std::string str(int col) const;
    std::string blob(int col) const;  // the column's bytes, exactly (BLOB or text)
    bool isNull(int col) const;

private:
    sqlite3* db_ = nullptr;
    sqlite3_stmt* st_ = nullptr;
};

// Scoped BEGIN/COMMIT; rolls back if not committed.
class DbTxn {
public:
    explicit DbTxn(Db& db);
    ~DbTxn();
    void commit();

private:
    Db& db_;
    bool done_ = false;
    bool nested_ = false;
};

}  // namespace tf
