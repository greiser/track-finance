#include "Cli.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>

#include "Fixture.h"
#include "Http.h"
#include "QifImport.h"
#include "Quotes.h"

namespace fs = std::filesystem;

std::string usageText() {
    return "Usage:\n"
           "  track-finance.exe [--db <file>]\n"
           "  track-finance.exe --db <file> --shot <view> --out <png> [--size WxH] [--state <name>]\n"
           "      views: accounts register register_entry budget reports_spending reports_income\n"
           "             reports_networth import reconcile\n"
           "  track-finance.exe --fixture <db> [--data-dir <dir>]\n"
           "  track-finance.exe --bench-import <qif> --db <new.db>\n"
           "  track-finance.exe --update-prices --db <file>      (prices online, no window; TF_QUOTES_BASEURL overrides the providers)\n";
}

bool parseCli(const std::vector<std::string>& args, CliOptions& o, std::string& err) {
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next = [&](std::string& dst) {
            if (i + 1 >= args.size()) {
                err = a + " needs a value";
                return false;
            }
            dst = args[++i];
            return true;
        };
        if (a == "--db") { if (!next(o.db)) return false; }
        else if (a == "--shot") { if (!next(o.shotView)) return false; }
        else if (a == "--out") { if (!next(o.out)) return false; }
        else if (a == "--state") { if (!next(o.state)) return false; }
        else if (a == "--fixture") { if (!next(o.fixture)) return false; }
        else if (a == "--bench-import") { if (!next(o.benchQif)) return false; }
        else if (a == "--data-dir") { if (!next(o.dataDir)) return false; }
        else if (a == "--update-prices") { o.updatePrices = true; }
        else if (a == "--size") {
            std::string s;
            if (!next(s)) return false;
            if (std::sscanf(s.c_str(), "%dx%d", &o.width, &o.height) != 2 || o.width < 200 || o.height < 200) {
                err = "bad --size " + s;
                return false;
            }
        } else if (a == "--help" || a == "-h" || a == "/?") {
            o.help = true;
        } else if (i == 1 && a.size() > 0 && a[0] != '-') {
            o.db = a;  // double-clicked file
        } else {
            err = "unknown argument " + a;
            return false;
        }
    }
    if (!o.shotView.empty() && (o.out.empty() || o.db.empty())) {
        err = "--shot needs --db and --out";
        return false;
    }
    if (o.updatePrices && o.db.empty()) {
        err = "--update-prices needs --db";
        return false;
    }
    if (!o.benchQif.empty() && o.db.empty()) {
        err = "--bench-import needs --db";
        return false;
    }
    return true;
}

std::string findDataDir(const std::string& override_) {
    if (!override_.empty()) return override_;
    if (const char* env = std::getenv("TF_DATA_DIR"); env && *env) return env;
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    fs::path p = fs::path(buf).parent_path();
    for (int i = 0; i < 5 && !p.empty(); ++i) {
        if (fs::exists(p / "data" / "sample.qif")) return (p / "data").string();
        if (p == p.parent_path()) break;
        p = p.parent_path();
    }
    return {};
}

void attachParentConsole() {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) return;  // redirected to a pipe/file already
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
        std::ios::sync_with_stdio(true);
    }
}

int runHeadless(const CliOptions& o) {
    if (!o.fixture.empty()) {
        std::string data = findDataDir(o.dataDir);
        if (data.empty()) {
            std::fprintf(stderr, "cannot find data dir (use --data-dir)\n");
            return 2;
        }
        try {
            auto info = tf::buildFixture(o.fixture, data);
            std::printf("fixture=%s transactions=%d budget_cells=%d\n", o.fixture.c_str(), info.transactions, info.budgetCells);
            std::fflush(stdout);
            return 0;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "fixture failed: %s\n", e.what());
            return 1;
        }
    }
    if (!o.benchQif.empty()) {
        try {
            for (auto suffix : {"", "-wal", "-shm"}) {
                std::error_code ec;
                fs::remove(o.db + suffix, ec);
            }
            auto t0 = std::chrono::steady_clock::now();
            tf::Ledger l(o.db);
            auto r = tf::importQifFile(l, o.benchQif);
            l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("import_seconds=%.4f records=%d transactions=%d transfers_paired=%d accounts=%d categories=%d\n", secs,
                        r.recordsRead, r.transactionsCreated, r.transfersPaired, r.accountsCreated, r.categoriesCreated);
            std::fflush(stdout);
            return 0;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "bench failed: %s\n", e.what());
            return 1;
        }
    }
    if (o.updatePrices) {
        // The same update as Investments > Update Prices Online, without a window: one line per
        // security, then the book is saved (one transaction). Exit 0 when anything was updated
        // (or there was nothing to do), 1 when every security failed.
        try {
            tf::Ledger l(o.db);
            auto jobs = tf::quoteJobs(l, tf::Date::today());
            auto ep = tf::QuoteEndpoints::fromEnvironment();
            HttpClient http;
            tf::ProviderHealth health;
            std::vector<tf::QuoteResult> results;
            for (auto& j : jobs) results.push_back(tf::fetchQuote(j, [&](const std::string& u) { return http.Get(u); }, ep, &health));
            auto outs = tf::applyQuotes(l, results, static_cast<int64_t>(std::time(nullptr)));
            l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
            int ok = 0;
            for (auto& r : outs) {
                if (r.ok()) {
                    ++ok;
                    std::printf("%-8s ok     %s on %s %s from %s (previous close %s); %d added, %d corrected, %d manual kept\n", r.symbol.c_str(),
                                tf::formatPrice(r.price, false).c_str(), r.date.iso().c_str(), r.timeLabel.c_str(), tf::quoteSourceName(r.source),
                                r.prevClose ? tf::formatPrice(r.prevClose, false).c_str() : "-", r.added, r.updated, r.keptManual);
                } else {
                    std::printf("%-8s error  %s: %s\n", r.symbol.c_str(), tf::quoteErrorTitle(r.error), r.message.c_str());
                }
            }
            std::printf("updated=%d of %d\n", ok, static_cast<int>(outs.size()));
            std::fflush(stdout);
            return ok || outs.empty() ? 0 : 1;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "update failed: %s\n", e.what());
            return 1;
        }
    }
    return -1;
}
