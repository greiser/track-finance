#include "BookSchema.h"

#include <sqlite3.h>

#include <filesystem>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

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
