// Budget CSV import and the standard test/screenshot fixture.
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

// CSV: "category,Jan,...,Dec" header, rows of full expense account names and 12 amounts.
// Missing categories are created as Expense accounts. Returns number of cells written. A file from
// outside: read through the import limits (ImportLimits.h; refusals throw std::runtime_error); an
// amount that can't be read or is too large, or a category deeper than kMaxImportDepth levels, is
// skipped and said in *notes ("Skipped 1 budget amount: the amount is too large.").
int importBudgetCsv(Ledger& ledger, const std::string& path, int year, std::vector<std::string>* notes = nullptr);

struct FixtureInfo {
    int transactions = 0;
    int budgetCells = 0;
};

// Builds the reference fixture: dataDir/sample.qif + dataDir/budget_2026.csv into a fresh
// file at dbPath (deleted first if present).
FixtureInfo buildFixture(const std::string& dbPath, const std::string& dataDir);

}  // namespace tf
