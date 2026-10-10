// Online price quotes: providers, symbol mapping, response parsing, back-fill merging.
//
// Providers (free, no API key, no account; checked October 2026):
//   * Yahoo Finance chart API  https://query1.finance.yahoo.com/v8/finance/chart/<SYM>?period1=..&period2=..&interval=1d
//     One request gives the latest quote (meta.regularMarketPrice at meta.regularMarketTime) and
//     daily closes for the range. Covers US stocks, ETFs, mutual funds and foreign listings with
//     exchange suffixes (VOD.L, RY.TO, SAP.DE). US class shares use a dash (BRK-B).
//   * Nasdaq quote API  https://api.nasdaq.com/api/quote/<SYM>/info?assetclass=stocks|etf|mutualfunds
//     and .../historical?assetclass=..&fromdate=YYYY-MM-DD&todate=YYYY-MM-DD&limit=9999
//     US listings only (class shares with a dot: BRK.B); the asset class must match (tried in turn).
//   Stooq's CSV endpoints (stooq.com/q/l/?s=aapl.us&f=sd2t2ohlcv&h&e=csv, /q/d/l/) were the
//   classic free source but now answer 404 or a JavaScript proof-of-work page, so they are not
//   used. Saved real responses of both providers are in tests/data/quotes.
//
// Nothing here touches the network: fetchQuote() is given an HttpGet function (WinHTTP in the
// app, canned responses in tests). Results are merged into the book by applyQuotes() in one
// transaction: online prices carry their source; a price typed by hand on the same date is never
// overwritten; history rows are de-duplicated by (security, date).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Invest.h"

namespace tf {

// ---- providers ----
enum class QuoteSource : int { Auto = 0, Yahoo = 1, Nasdaq = 2 };
const char* quoteSourceKey(QuoteSource s);   // "", "yahoo", "nasdaq" (stored in prices.source)
const char* quoteSourceName(QuoteSource s);  // "Automatic", "Yahoo Finance", "Nasdaq"
std::optional<QuoteSource> quoteSourceFromKey(const std::string& key);
// Display name of a stored prices.source value: "" -> "Manual", "yahoo" -> "Yahoo Finance".
std::string priceSourceName(const std::string& sourceKey);

// ---- settings ----
struct QuoteSettings {
    bool enabled = true;       // included in "Update prices online"
    std::string symbol;        // quote symbol when it differs from the ticker ("" = the ticker)
    QuoteSource source = QuoteSource::Auto;  // Auto = the book's provider order
};
QuoteSettings quoteSettings(const Ledger& l, Id securityId);
void setQuoteSettings(Ledger& l, Id securityId, const QuoteSettings& s);

struct QuotePrefs {
    std::vector<QuoteSource> order{QuoteSource::Yahoo, QuoteSource::Nasdaq};  // fallback order
    bool autoOnOpen = false;   // update when the book is opened
    bool backfill = true;      // add daily history since the last stored price
    int backfillDays = 366;    // at most this far back
};
QuotePrefs quotePrefs(const Ledger& l);
void setQuotePrefs(Ledger& l, const QuotePrefs& p);

// ---- symbols ----
// The symbol a security is quoted under: its quote symbol, else its ticker; trimmed, upper case,
// a Stooq-style ".US" suffix dropped.
std::string effectiveQuoteSymbol(const Security& s, const QuoteSettings& q);
// The symbol to send to provider p, or nullopt when p cannot quote it (Nasdaq: a non-US
// exchange suffix). Yahoo: "BRK.B" / "BRK/B" -> "BRK-B", exchange suffixes kept ("VOD.L").
// Nasdaq: "BRK-B" / "BRK/B" -> "BRK.B".
std::optional<std::string> providerSymbol(QuoteSource p, const std::string& symbol);
// True for a known exchange suffix (".L", ".TO", ".DE", ...).
bool hasExchangeSuffix(const std::string& symbol);
// Nasdaq asset classes to try for a security type, most likely first.
std::vector<std::string> nasdaqAssetClasses(SecurityType t);

// ---- HTTP ----
struct HttpResult {
    enum class Net { Ok, CannotConnect, Timeout, Cancelled, Failed };
    Net net = Net::Ok;
    int status = 0;            // HTTP status when net == Ok
    std::string body;
    std::string netMessage;    // OS error text when net != Ok
    std::string retryAfter;    // Retry-After header (rate limiting)
};
using HttpGet = std::function<HttpResult(const std::string& url)>;

struct QuoteEndpoints {
    std::string yahoo = "https://query1.finance.yahoo.com";
    std::string nasdaq = "https://api.nasdaq.com";
    // TF_QUOTES_BASEURL overrides both base URLs (e.g. http://127.0.0.1:9 to test offline, or a
    // local mock server that serves /v8/finance/chart/<SYM> and /api/quote/<SYM>/...);
    // TF_QUOTES_YAHOO_URL / TF_QUOTES_NASDAQ_URL override one.
    static QuoteEndpoints fromEnvironment();
    bool overridden = false;
};

// ---- results ----
enum class QuoteError { None, UnknownSymbol, Network, Timeout, RateLimited, Server, BadResponse, NotSupported, Cancelled };
const char* quoteErrorTitle(QuoteError e);  // "Unknown symbol", "Network unavailable", ...

struct QuoteBar {
    Date date;
    int64_t price = 0;  // close, 1/10000
};

// One provider's answer for one symbol.
struct ProviderQuote {
    QuoteSource source = QuoteSource::Yahoo;
    QuoteError error = QuoteError::None;
    std::string message;       // plain language, for errors
    std::string symbol;        // as the provider names it
    std::string name, currency, exchange;
    Date date;                 // trading date of the latest quote (exchange time)
    int64_t price = 0;         // latest quote, 1/10000
    std::string timeLabel;     // "4:00 PM EDT" (exchange time), may be empty
    bool closed = true;        // market closed: the price is that day's close
    std::vector<QuoteBar> history;  // daily closes, oldest first (may include the latest date)
    bool ok() const { return error == QuoteError::None; }
};

// Parsers for the providers' real responses (status = HTTP status).
ProviderQuote parseYahooChart(int status, const std::string& body);
ProviderQuote parseNasdaqInfo(int status, const std::string& body);
// Rows of /historical (newest first in the response; returned oldest first). Errors as above.
ProviderQuote parseNasdaqHistory(int status, const std::string& body);
// Classifies a transport-level failure or a non-200 status into an error with a clear message.
// nullopt when the response is a 200 the parser should read.
std::optional<ProviderQuote> classifyHttp(QuoteSource p, const HttpResult& r, const std::string& symbol);

// What to fetch for one security.
struct QuoteJob {
    Id securityId = kNoId;
    std::string ticker;        // the book's symbol (for messages)
    std::string symbol;        // the effective quote symbol
    SecurityType type = SecurityType::Stock;
    std::vector<QuoteSource> order;  // providers to try, in order
    Date since;                // first date of history wanted (invalid: latest only)
    Date today;
};
// Jobs for every security with online quotes enabled (or just `only` when given), with the
// back-fill start after each one's last stored price (manual or online), at most backfillDays.
std::vector<QuoteJob> quoteJobs(const Ledger& l, Date today, Id only = kNoId);

// A provider that failed at the transport level (cannot connect, timed out, rate limited) is
// skipped for the rest of a run, so an offline machine fails fast instead of waiting on every
// security.
struct ProviderHealth {
    bool down[3] = {false, false, false};
    QuoteError why[3] = {QuoteError::None, QuoteError::None, QuoteError::None};
    std::string message[3];
};

struct QuoteResult {
    QuoteJob job;
    QuoteError error = QuoteError::None;
    std::string message;        // why it failed (every provider tried, in plain language)
    QuoteSource source = QuoteSource::Auto;  // the provider that answered
    std::string name, currency;
    Date date;
    int64_t price = 0;
    int64_t prevClose = 0;      // the provider's close on the trading day before `date` (0: unknown)
    std::string timeLabel;
    bool closed = true;
    std::vector<QuoteBar> history;  // oldest first, de-duplicated by date, latest included
    std::vector<std::string> notes;  // e.g. "Yahoo Finance: unknown symbol; used Nasdaq"
    bool ok() const { return error == QuoteError::None; }
};

// Fetches one security: tries each provider in job.order until one answers. Never throws.
QuoteResult fetchQuote(const QuoteJob& job, const HttpGet& get, const QuoteEndpoints& ep, ProviderHealth* health = nullptr,
                       const std::atomic<bool>* cancel = nullptr);

// What applying one result did to the book.
struct QuoteOutcome {
    Id securityId = kNoId;
    std::string symbol, name;
    QuoteError error = QuoteError::None;
    std::string message;
    QuoteSource source = QuoteSource::Auto;
    Date date;
    int64_t price = 0;
    int64_t prevClose = 0;      // provider's previous close (day change base)
    int64_t prevPrice = 0;      // the book's latest price before the update (0: none)
    Date prevDate;
    std::string prevSource;     // "" manual, "yahoo", ..., "trade"
    std::string timeLabel;
    int added = 0;              // new price rows (history back-fill + latest)
    int updated = 0;            // online rows corrected
    int keptManual = 0;         // dates where a price typed by hand was kept
    bool latestKept = false;    // the quote's own date already had a price typed by hand: it stays
    // The price the book values the security at after the update (latestPrice: typed, online or
    // a trade, whichever is newest); the holding's value change is bookPrice against prevPrice.
    int64_t bookPrice = 0;
    Date bookDate;
    std::string bookSource;     // "" typed by hand, "yahoo", ..., "trade"
    bool ok() const { return error == QuoteError::None; }
    // The book's price for the security changed (a new or corrected online price is now in use).
    bool changed() const { return ok() && (bookPrice != prevPrice || bookDate != prevDate || bookSource != prevSource); }
};

// Merges fetched results into the book in one transaction (call through makeSnapshot for undo):
// history rows on or after each job's `since` plus the latest quote; manual prices win; online
// rows of the same date are corrected. Every result (ok or not) is recorded in quote_status and
// the update time in meta quotes_last_update. fetchedAt = unix seconds.
// Results that only say a provider could not be reached (offline, timed out, rate limited) or
// that the run was stopped write nothing at all; quoteResultsChangeBook() tells in advance.
std::vector<QuoteOutcome> applyQuotes(Ledger& l, const std::vector<QuoteResult>& results, int64_t fetchedAt);
bool quoteResultsChangeBook(const std::vector<QuoteResult>& results);

// The last update of each security (as recorded by applyQuotes), for the settings screen and the
// holdings stamp.
struct QuoteStatus {
    Id securityId = kNoId;
    bool ok = false;
    QuoteError error = QuoteError::None;
    std::string message;
    std::string source;          // provider key
    Date date;
    int64_t price = 0, prevClose = 0;
    std::string timeLabel;
    int64_t fetchedAt = 0;
    int added = 0;
};
std::optional<QuoteStatus> quoteStatus(const Ledger& l, Id securityId);
int64_t lastQuoteUpdate(const Ledger& l);  // unix seconds, 0 = never

// ---- small helpers ----
int64_t priceFromDouble(double d);           // round to 1/10000
int64_t unixDays(Date d);                    // days since 1970-01-01
Date dateFromUnix(int64_t secs);             // UTC date of a unix time
std::string urlEncode(const std::string& s);

}  // namespace tf
