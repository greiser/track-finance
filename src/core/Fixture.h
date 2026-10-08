// Budget CSV import and the standard test/screenshot fixture.
#pragma once
#include <string>

#include "Ledger.h"

namespace tf {

// CSV: "category,Jan,...,Dec" header, rows of full expense account names and 12 amounts.
// Missing categories are created as Expense accounts. Returns number of cells written.
int importBudgetCsv(Ledger& ledger, const std::string& path, int year);

struct FixtureInfo {
    int transactions = 0;
    int budgetCells = 0;
};

// Builds the reference fixture: dataDir/sample.qif + dataDir/budget_2026.csv into a fresh
// file at dbPath (deleted first if present).
FixtureInfo buildFixture(const std::string& dbPath, const std::string& dataDir);

}  // namespace tf
