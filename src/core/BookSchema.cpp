#include "BookSchema.h"

#include <sqlite3.h>

#include <filesystem>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

#include "ImportLimits.h"
#include "Ledger.h"

namespace tf {

namespace {

struct KnownRow {
    const char* type;
    const char* name;
    const char* table;
    const char* sql;  // nullptr: SQLite's automatic index (sql is NULL)
};
const KnownRow kKnown[] = {
#include "BookSchemaKnown.inc"
};

// SQLite's own statistics tables, exactly as ANALYZE creates them.
const KnownRow kStatistics[] = {
    {"table", "sqlite_stat1", "sqlite_stat1", "CREATE TABLE sqlite_stat1(tbl,idx,stat)"},
    {"table", "sqlite_stat4", "sqlite_stat4", "CREATE TABLE sqlite_stat4(tbl,idx,neq,nlt,ndlt,sample)"},
};

using Row = std::tuple<std::string, std::string, std::string, std::optional<std::string>>;

Row rowOf(const KnownRow& k) {
    return {k.type, k.name, k.table, k.sql ? std::optional<std::string>(k.sql) : std::nullopt};
}

const std::set<Row>& known() {
    static const std::set<Row> s = [] {
        std::set<Row> out;
        for (auto& k : kKnown) out.insert(rowOf(k));
        for (auto& k : kStatistics) out.insert(rowOf(k));
        return out;
    }();
    return s;
}

std::string quoteId(const std::string& s) {
    std::string o = "\"";
    for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
    return o + "\"";
}

}  // namespace

std::string bookSchemaProblem(Db& db) {
    // Only sqlite_schema is read: no statement here touches a table of the book. (Reading it
    // makes SQLite parse the stored definitions; parsing runs nothing.)
    auto st = db.prepare("SELECT type, name, tbl_name, sql FROM sqlite_schema");
    const auto& ok = known();
    while (st.step()) {
        Row r{st.str(0), st.str(1), st.str(2), st.isNull(3) ? std::nullopt : std::optional<std::string>(st.str(3))};
        if (!ok.count(r)) return std::get<0>(r) + " \"" + std::get<1>(r) + "\"";
    }
    return {};
}

void checkBookSchema(Db& db) {
    std::string p = bookSchemaProblem(db);
    if (!p.empty())
        throw UntrustedBookError("This book contains database objects Track Finance did not create (" + p +
                                 "), so it was not opened. Someone may have edited the file to make the app run something.");
}

namespace {
bool hasColumn(Db& db, const char* table, const char* col) {
    auto st = db.prepare("SELECT 1 FROM pragma_table_info(?) WHERE name=?");
    st.bind(1, table);
    st.bind(2, col);
    return st.step();
}
}  // namespace

std::string bookValuesProblem(Db& db) {
    if (hasColumn(db, "accounts", "id")) {
        auto st = db.prepare("SELECT id FROM accounts WHERE id<=0 LIMIT 1");
        if (st.step()) return "an account numbered " + std::to_string(st.i64(0));
    }
    // Every column summed or multiplied in 64-bit arithmetic. Each value must be an integer within
    // its ceiling; for the columns that are summed, so must be the total of their sizes, so no sum
    // of any of them can overflow (amounts: under half the int64 range; quantities: under the
    // ceiling that keeps a holding's value, at the largest price, within range).
    struct Col {
        const char* table;
        const char* col;
        int64_t max;
        bool canBeNegative;
        double maxTotal;  // 0: not summed
        const char* what;
    };
    constexpr double kAmounts = 4e18;
    constexpr double kQty = static_cast<double>(kMaxImportQty);
    static const Col cols[] = {
        {"splits", "amount", Money::kMaxCents, true, kAmounts, "a transaction amount"},
        {"splits", "quantity", kMaxImportQty, true, kQty, "a share quantity"},
        {"inv_txn", "amount", Money::kMaxCents, true, kAmounts, "an investment amount"},
        {"inv_txn", "commission", Money::kMaxCents, true, kAmounts, "a commission"},
        {"inv_txn", "qty", kMaxImportQty, true, kQty, "a share quantity"},
        {"inv_txn", "price", kMaxImportPrice, false, 0, "a price"},
        {"prices", "price", kMaxImportPrice, false, 0, "a price"},
        {"quote_status", "price", kMaxImportPrice, false, 0, "a price"},
        {"budget", "assigned", Money::kMaxCents, true, kAmounts, "a budget amount"},
        {"reconciliations", "statement_balance", Money::kMaxCents, true, 0, "a statement balance"},
        {"schedule_splits", "amount", Money::kMaxCents, true, kAmounts, "a scheduled amount"},
        {"schedules", "estimated", Money::kMaxCents, true, 0, "a scheduled amount"},
        {"schedules", "loan_principal", Money::kMaxCents, true, 0, "a loan amount"},
        {"schedules", "loan_payment", Money::kMaxCents, true, 0, "a loan payment"},
        {"schedules", "loan_escrow", Money::kMaxCents, true, 0, "a loan escrow amount"},
        {"account_info", "credit_limit", Money::kMaxCents, true, 0, "a credit limit"},
    };
    for (const auto& c : cols) {
        if (!hasColumn(db, c.table, c.col)) continue;
        const std::string col = quoteId(c.col), table = quoteId(c.table);
        const std::string lo = std::to_string(c.canBeNegative ? -c.max : 0), hi = std::to_string(c.max);
        auto st = db.prepare("SELECT 1 FROM " + table + " WHERE " + col + " IS NOT NULL AND (typeof(" + col + ")<>'integer' OR " + col +
                             "<" + lo + " OR " + col + ">" + hi + ") LIMIT 1");
        if (st.step()) return std::string(c.what) + " beyond any real one (" + c.table + "." + c.col + ")";
        if (c.maxTotal > 0) {
            // total() adds in floating point: it cannot overflow, unlike SUM()
            auto t = db.prepare("SELECT total(abs(" + col + ")) FROM " + table);
            if (t.step() && t.dbl(0) > c.maxTotal) return std::string("amounts adding up to more than any real book (") + c.table + "." + c.col + ")";
        }
    }
    return {};
}

void checkBookValues(Db& db) {
    std::string p = bookValuesProblem(db);
    if (!p.empty())
        throw DamagedBookError("This book holds " + p +
                               ", which no book made by Track Finance can hold, so it was not opened. The file may be damaged, or "
                               "edited outside the app.");
}

void dropBookStatistics(Db& db) {
    std::vector<std::string> present;
    {
        auto st = db.prepare("SELECT name FROM sqlite_schema WHERE type='table' AND name IN ('sqlite_stat1','sqlite_stat4')");
        while (st.step()) present.push_back(st.str(0));
    }
    for (auto& n : present) db.exec("DROP TABLE " + n);
}

CleanCopyResult writeCleanCopy(const std::string& srcPath, const std::string& dstPath) {
    CleanCopyResult res;
    {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::u8path(dstPath), ec)) throw DbError("The cleaned copy's file already exists: " + dstPath);
    }
    // The untrusted file: read-only, query_only, triggers / views off, untrusted schema, defensive.
    Db src(srcPath, Db::ReadOnly);
    {
        // what is not copied, for the message (names only; nothing of it is read)
        auto st = src.prepare("SELECT type, name FROM sqlite_schema");
        std::set<std::string> appTables;
        for (auto& k : kKnown)
            if (std::string(k.type) == "table") appTables.insert(k.name);
        while (st.step()) {
            std::string type = st.str(0), name = st.str(1);
            bool kept = type == "index" || (type == "table" && appTables.count(name));
            if (!kept && name.rfind("sqlite_", 0) != 0) res.skipped += (res.skipped.empty() ? "" : ", ") + type + " \"" + name + "\"";
        }
    }
    // A brand-new book made by the app: its schema is the app's own.
    {
        Ledger fresh(dstPath);
    }
    Db dst(dstPath);
    std::vector<std::string> tables;
    {
        auto st = dst.prepare("SELECT name FROM sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY name");
        while (st.step()) tables.push_back(st.str(0));
    }
    dst.exec("PRAGMA foreign_keys=OFF");
    DbTxn tx(dst);
    for (auto& t : tables) {
        dst.exec("DELETE FROM " + quoteId(t));  // the new book's own starting rows (root accounts, a budget)
        // only a plain table of that name in the source; a view, virtual or shadow table is not read
        std::string kind;
        {
            auto k = src.prepare("SELECT type FROM pragma_table_list WHERE schema='main' AND name=?");
            k.bind(1, t);
            if (k.step()) kind = k.str(0);
        }
        if (kind != "table") continue;
        // the source's stored columns (no generated or hidden ones: reading those evaluates them)
        std::set<std::string> srcCols;
        {
            auto c = src.prepare("SELECT name FROM pragma_table_xinfo(?) WHERE hidden=0");
            c.bind(1, t);
            while (c.step()) srcCols.insert(c.str(0));
            auto g = src.prepare("SELECT COUNT(*) FROM pragma_table_xinfo(?) WHERE hidden<>0");
            g.bind(1, t);
            if (g.step() && g.i64(0) > 0) res.skipped += std::string(res.skipped.empty() ? "" : ", ") + "computed columns of \"" + t + "\"";
        }
        std::vector<std::string> cols;
        std::string selectList;
        bool budgetFromOld = false;
        {
            auto c = dst.prepare("SELECT name FROM pragma_table_info(?)");
            c.bind(1, t);
            while (c.step()) {
                std::string col = c.str(0);
                if (srcCols.count(col)) {
                    cols.push_back(col);
                    selectList += (selectList.empty() ? "" : ",") + quoteId(col);
                } else if (t == "budget" && col == "budget_id") {
                    budgetFromOld = true;  // a book from before named budgets: its one budget (1)
                }
            }
        }
        if (cols.empty()) continue;
        if (budgetFromOld) {
            cols.push_back("budget_id");
            selectList += ",1";
        }
        std::string insert = "INSERT OR IGNORE INTO " + quoteId(t) + "(";
        std::string marks;
        for (size_t i = 0; i < cols.size(); ++i) {
            insert += (i ? "," : "") + quoteId(cols[i]);
            marks += i ? ",?" : "?";
        }
        insert += ") VALUES(" + marks + ")";
        sqlite3_stmt* r = nullptr;
        // raw values, bound as they are (integers, text, blobs, nulls): nothing is evaluated
        sqlite3_prepare_v2(src.handle(), ("SELECT " + selectList + " FROM main." + quoteId(t)).c_str(), -1, &r, nullptr);
        sqlite3_stmt* w = nullptr;
        sqlite3_prepare_v2(dst.handle(), insert.c_str(), -1, &w, nullptr);
        if (!r || !w) {
            sqlite3_finalize(r);
            sqlite3_finalize(w);
            throw DbError("Could not copy table " + t);
        }
        int rc;
        while ((rc = sqlite3_step(r)) == SQLITE_ROW) {
            for (int i = 0; i < static_cast<int>(cols.size()); ++i) sqlite3_bind_value(w, i + 1, sqlite3_column_value(r, i));
            int wrc = sqlite3_step(w);
            sqlite3_reset(w);
            sqlite3_clear_bindings(w);
            if (wrc != SQLITE_DONE) {
                std::string m = sqlite3_errmsg(dst.handle());
                sqlite3_finalize(r);
                sqlite3_finalize(w);
                throw DbError("Could not copy a row of " + t + ": " + m);
            }
            ++res.rows;
        }
        std::string err = rc == SQLITE_DONE ? std::string() : sqlite3_errmsg(src.handle());
        sqlite3_finalize(r);
        sqlite3_finalize(w);
        if (!err.empty()) throw DbError("Could not read table " + t + ": " + err);
        ++res.tables;
    }
    tx.commit();
    dst.exec("PRAGMA foreign_keys=ON");
    dst.exec("PRAGMA wal_checkpoint(TRUNCATE)");
    return res;
}

}  // namespace tf
