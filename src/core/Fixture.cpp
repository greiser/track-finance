#include "Fixture.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "CategoryOps.h"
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
    l.setMeta("fixture", "sample.qif+budget_2026.csv");
    l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    return info;
}

}  // namespace tf
