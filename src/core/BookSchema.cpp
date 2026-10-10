#include "BookSchema.h"

#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

#include "Ledger.h"

namespace tf {

namespace {

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Whitespace collapsed, upper case outside quotes: two spellings of the same statement compare equal.
std::string normalizeSql(const std::string& s) {
    std::string o;
    char q = 0;
    for (char c : s) {
        if (q) {
            o += c;
            if (c == q) q = 0;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`' || c == '[') {
            q = c == '[' ? ']' : c;
            o += c;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!o.empty() && o.back() != ' ') o += ' ';
            continue;
        }
        o += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

// Keywords outside quotes and identifiers in brackets: the words a table's SQL is made of.
std::set<std::string> sqlWords(const std::string& s) {
    std::set<std::string> out;
    std::string w;
    char q = 0;
    for (char c : s) {
        if (q) {
            if (c == q) q = 0;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`' || c == '[') {
            if (!w.empty()) out.insert(upper(w));
            w.clear();
            q = c == '[' ? ']' : c;
            continue;
        }
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            w += c;
        } else {
            if (!w.empty()) out.insert(upper(w));
            w.clear();
        }
    }
    if (!w.empty()) out.insert(upper(w));
    return out;
}

struct Column {
    std::optional<std::string> dflt;
    bool operator==(const Column&) const = default;
};
using Fk = std::tuple<std::string, std::string, std::string, std::string, std::string>;  // from, table, to, on_update, on_delete

struct Schema {
    std::map<std::string, std::map<std::string, Column>> tables;  // lower-case names
    std::map<std::string, std::string> indexSql;                  // name -> normalized SQL
    std::set<std::pair<std::string, Fk>> fks;                     // (table, fk)
};

std::string lowerName(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::map<std::string, Column> columnsOf(Db& db, const std::string& table, std::string* problem) {
    std::map<std::string, Column> out;
    auto st = db.prepare("SELECT name, dflt_value, hidden FROM pragma_table_xinfo(?)");
    st.bind(1, table);
    while (st.step()) {
        if (problem && st.i64(2) != 0) *problem = "generated or hidden column \"" + st.str(0) + "\" in table \"" + table + "\"";
        Column c;
        if (!st.isNull(1)) c.dflt = st.str(1);
        out[lowerName(st.str(0))] = c;
    }
    return out;
}

std::vector<Fk> fksOf(Db& db, const std::string& table) {
    std::vector<Fk> out;
    auto st = db.prepare("SELECT \"from\", \"table\", COALESCE(\"to\",''), on_update, on_delete FROM pragma_foreign_key_list(?)");
    st.bind(1, table);
    while (st.step()) out.emplace_back(lowerName(st.str(0)), lowerName(st.str(1)), lowerName(st.str(2)), upper(st.str(3)), upper(st.str(4)));
    return out;
}

// What the app creates: a brand-new book, read back once.
const Schema& reference() {
    static const Schema ref = [] {
        Schema s;
        Ledger l(":memory:");
        Db& db = l.db();
        auto st = db.prepare("SELECT type, name, sql FROM sqlite_schema");
        while (st.step()) {
            std::string type = st.str(0), name = st.str(1);
            if (type == "table") {
                s.tables[lowerName(name)] = columnsOf(db, name, nullptr);
                for (auto& fk : fksOf(db, name)) s.fks.insert({lowerName(name), fk});
            } else if (type == "index" && !st.isNull(2)) {
                s.indexSql[lowerName(name)] = normalizeSql(st.str(2));
            }
        }
        return s;
    }();
    return ref;
}

}  // namespace

std::string bookSchemaProblem(Db& db) {
    struct Obj {
        std::string type, name, table, sql;
        bool hasSql;
    };
    std::vector<Obj> objs;
    {
        auto st = db.prepare("SELECT type, name, tbl_name, sql FROM sqlite_schema");
        while (st.step()) objs.push_back({st.str(0), st.str(1), st.str(2), st.str(3), !st.isNull(3)});
    }
    if (objs.empty()) return {};  // a new book
    const Schema& ref = reference();
    for (auto& o : objs) {
        std::string lname = lowerName(o.name);
        if (o.type == "trigger") return "trigger \"" + o.name + "\"";
        if (o.type == "view") return "view \"" + o.name + "\"";
        if (o.type == "index") {
            if (!o.hasSql && lname.rfind("sqlite_autoindex_", 0) == 0) continue;  // a UNIQUE / PRIMARY KEY index
            auto it = ref.indexSql.find(lname);
            if (it == ref.indexSql.end() || it->second != normalizeSql(o.sql)) return "index \"" + o.name + "\"";
            continue;
        }
        if (o.type != "table") return o.type + " \"" + o.name + "\"";
        if (lname.rfind("sqlite_", 0) == 0) {
            if (lname == "sqlite_sequence" || lname == "sqlite_stat1" || lname == "sqlite_stat4") continue;
            return "table \"" + o.name + "\"";
        }
        auto t = ref.tables.find(lname);
        if (t == ref.tables.end()) return "table \"" + o.name + "\"";
        auto words = sqlWords(o.sql);
        for (const char* bad : {"VIRTUAL", "CHECK", "GENERATED", "AS"})
            if (words.count(bad)) return "table \"" + o.name + "\" (" + std::string(bad) + ")";
        std::string problem;
        auto cols = columnsOf(db, o.name, &problem);
        if (!problem.empty()) return problem;
        for (auto& [cname, c] : cols) {
            auto rc = t->second.find(cname);
            if (rc == t->second.end()) return "column \"" + cname + "\" in table \"" + o.name + "\"";
            if (!(rc->second == c)) return "default of column \"" + cname + "\" in table \"" + o.name + "\"";
        }
        for (auto& fk : fksOf(db, o.name)) {
            const auto& [from, table, to, onUpdate, onDelete] = fk;
            bool inert = (onUpdate == "NO ACTION" || onUpdate == "RESTRICT") && (onDelete == "NO ACTION" || onDelete == "RESTRICT");
            if (inert && ref.tables.count(table)) continue;
            if (!ref.fks.count({lname, fk})) return "foreign key " + o.name + "." + from + " (ON UPDATE " + onUpdate + ", ON DELETE " + onDelete + ")";
        }
    }
    return {};
}

void checkBookSchema(Db& db) {
    std::string p = bookSchemaProblem(db);
    if (!p.empty())
        throw UntrustedBookError("This book contains database objects Track Finance did not create (" + p +
                                 "), so it was not opened. Someone may have edited the file to make the app run something; ask "
                                 "whoever sent it for a copy saved by Track Finance.");
}

}  // namespace tf
