// Command-line handling. Headless modes (--fixture, --bench-import) run without creating any
// window; GUI modes (normal, --shot) go through wxWidgets.
//
//   track-finance.exe [--db <file>]
//   track-finance.exe --db <file> --shot <view> --out <png> [--size 1440x900] [--state <name>]
//   track-finance.exe --fixture <db> [--data-dir <dir>]
//   track-finance.exe --bench-import <qif> --db <new.db>
//   track-finance.exe --update-prices --db <file>   (online quotes, headless; see QuoteDialogs.h)
// Shot views: accounts, register, register_entry, budget, reports_spending, reports_income,
//             reports_networth, import, reconcile
#pragma once
#include <string>
#include <vector>

struct CliOptions {
    std::string db;
    std::string shotView;
    std::string out;
    int width = 1440, height = 900;
    std::string state;
    std::string fixture;
    std::string benchQif;
    std::string dataDir;
    bool updatePrices = false;
    bool help = false;
};

// Returns false and fills err on bad usage.
bool parseCli(const std::vector<std::string>& args, CliOptions& o, std::string& err);
// Runs --fixture / --bench-import. Returns exit code, or -1 if the GUI should start.
int runHeadless(const CliOptions& o);
// Locates the repo's data/ folder: --data-dir, env TF_DATA_DIR, else walking up from the exe.
std::string findDataDir(const std::string& override_);
// Makes printf/std::cout reach the parent console for this GUI-subsystem exe.
void attachParentConsole();
std::string usageText();
