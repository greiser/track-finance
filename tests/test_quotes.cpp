// Online price quotes: provider response parsing (real saved responses in tests/data/quotes),
// symbol mapping, fallback between providers, offline / rate-limited / unknown-symbol handling,
// back-fill merging and de-duplication, manual prices kept, undo, migration of older books.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "AccountOps.h"
#include "Commands.h"
#include "Db.h"
#include "Fixture.h"
#include "ImportLimits.h"
#include "Invest.h"
#include "Json.h"
#include "Quotes.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;
static const std::string kQuotes = std::string(TF_TEST_DATA_DIR) + "/quotes/";

namespace {

std::string sample(const std::string& name) {
    std::ifstream f(kQuotes + name, std::ios::binary);
    REQUIRE(f.good());
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int64_t px(const char* s) { return *parsePrice(s); }

void noDuplicateDates(const std::vector<QuoteBar>& h) {
    for (size_t i = 1; i < h.size(); ++i) CHECK(h[i - 1].date < h[i].date);
}

// Serves the saved responses by URL, counting requests; `offline` fails every request to connect.
struct FakeWeb {
    int calls = 0;
    bool offline = false;
    bool yahooLimited = false;
    std::map<std::string, std::string> yahoo;   // symbol -> sample file
    std::map<std::string, std::string> nasdaqInfo, nasdaqHist;
    HttpGet get() {
        return [this](const std::string& url) {
            ++calls;
            HttpResult r;
            if (offline) {
                r.net = HttpResult::Net::CannotConnect;
                r.netMessage = "connection refused";
                return r;
            }
            auto symAfter = [&](const std::string& marker) {
                size_t b = url.find(marker) + marker.size();
                size_t e = url.find_first_of("/?", b);
                return url.substr(b, e - b);
            };
            if (url.find("/v8/finance/chart/") != std::string::npos) {
                if (yahooLimited) {
                    r.status = 429;
                    r.body = "Too Many Requests\r\n";
                    return r;
                }
                auto it = yahoo.find(symAfter("/v8/finance/chart/"));
                if (it == yahoo.end()) {
                    r.status = 404;
                    r.body = sample("yahoo_unknown.json");
                } else {
                    r.status = 200;
                    r.body = sample(it->second);
                }
                return r;
            }
            if (url.find("/api/quote/") != std::string::npos) {
                std::string sym = symAfter("/api/quote/");
                bool hist = url.find("/historical") != std::string::npos;
                auto& m = hist ? nasdaqHist : nasdaqInfo;
                std::string key = sym + "|" + url.substr(url.find("assetclass=") + 11, url.find('&', url.find("assetclass=")) - url.find("assetclass=") - 11);
                auto it = m.find(key);
                r.status = 200;
                r.body = it == m.end() ? sample("nasdaq_unknown_info.json") : sample(it->second);
                return r;
            }
            r.status = 404;
            return r;
        };
    }
};

QuoteJob job(const std::string& sym, SecurityType t = SecurityType::Stock, Date since = Date(20260901)) {
    QuoteJob j;
    j.securityId = 1;
    j.ticker = sym;
    j.symbol = sym;
    j.type = t;
    j.order = {QuoteSource::Yahoo, QuoteSource::Nasdaq};
    j.since = since;
    j.today = Date(20261009);
    return j;
}

Id brokerage(Ledger& l) {
    NewAccountSpec s;
    s.name = "Brokerage";
    s.type = AccountType::Asset;
    s.kind = AccountKind::Investment;
    s.onBudget = false;
    s.openingBalance = Money(1000000);
    s.openingDate = Date(20250101);
    return createAccount(l, s);
}

int priceRows(Ledger& l, Id sec) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM prices WHERE security_id=?");
    st.bind(1, sec);
    st.step();
    return st.i32(0);
}
int distinctPriceDates(Ledger& l, Id sec) {
    auto st = l.db().prepare("SELECT COUNT(DISTINCT date) FROM prices WHERE security_id=?");
    st.bind(1, sec);
    st.step();
    return st.i32(0);
}

}  // namespace

TEST_CASE("JSON reader: values, escapes, numbers kept as text, errors") {
    auto d = json::parse(R"({"a":[1,2.5,-3e2,null,true],"s":"x\"yé😀","o":{"k":"336.64"}})");
    REQUIRE(d.ok);
    CHECK(d.root["a"].size() == 5);
    CHECK(*d.root["a"][1].number() == 2.5);
    CHECK(*d.root["a"][2].number() == -300.0);
    CHECK(d.root["a"][3].isNull());
    CHECK(d.root["a"][4].boolean());
    CHECK(d.root["s"].str() == "x\"y\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(*d.root["o"]["k"].number() == 336.64);
    CHECK(d.root["missing"]["deeper"][3].isNull());
    CHECK(d.root["a"][1].numberText() == "2.5");
    CHECK_FALSE(json::parse("{\"a\":").ok);
    CHECK_FALSE(json::parse("Too Many Requests").ok);
    CHECK_FALSE(json::parse("{} x").ok);
    CHECK(json::parse("  [] ").ok);
}

TEST_CASE("Yahoo chart responses: latest quote, daily history, exchange time") {
    auto q = parseYahooChart(200, sample("yahoo_aapl_1y.json"));
    REQUIRE(q.ok());
    CHECK(q.symbol == "AAPL");
    CHECK(q.currency == "USD");
    CHECK(q.name == "Apple Inc.");
    CHECK(q.price == px("336.64"));        // meta.regularMarketPrice
    CHECK(q.date == Date(20261009));       // regularMarketTime 1791576000 = 4:00 PM EDT
    CHECK(q.timeLabel == "4:00 PM EDT");
    CHECK(q.closed);
    CHECK(q.history.size() > 240);         // a year of trading days
    CHECK(q.history.size() < 260);
    noDuplicateDates(q.history);
    CHECK(q.history.back().date == q.date);
    CHECK(q.history.back().price == q.price);
    CHECK(q.history.front().date >= Date(20251009));
    for (auto& b : q.history) {
        CHECK(b.price > 0);
        CHECK(b.date.weekday() != 0);
        CHECK(b.date.weekday() != 6);
    }
    // float32 closes are rounded to 1/10000: 380.6000061035156 -> 380.60
    auto v = parseYahooChart(200, sample("yahoo_vti_5d.json"));
    REQUIRE(v.ok());
    CHECK(v.price == px("381.94"));
    REQUIRE(v.history.size() == 5);
    CHECK(v.history[0].date == Date(20261005));
    CHECK(v.history[0].price == px("380.60"));
    CHECK(v.history[3].price == px("379.56"));  // 10/08 close
    CHECK(v.history[4].price == px("381.94"));  // today's bar has a null close: the quote fills it

    auto vod = parseYahooChart(200, sample("yahoo_vodl_5d.json"));
    REQUIRE(vod.ok());
    CHECK(vod.currency == "GBp");
    CHECK(vod.date == Date(20261009));
    CHECK(vod.timeLabel.find("BST") != std::string::npos);
    auto ry = parseYahooChart(200, sample("yahoo_ryto_5d.json"));
    REQUIRE(ry.ok());
    CHECK(ry.currency == "CAD");
    auto fund = parseYahooChart(200, sample("yahoo_vfiax_5d.json"));
    REQUIRE(fund.ok());
    CHECK(fund.price == px("721.04"));
    CHECK(fund.date == Date(20261009));
}

TEST_CASE("Yahoo errors: unknown symbol, rate limited, garbage") {
    auto u = parseYahooChart(404, sample("yahoo_unknown.json"));
    CHECK(u.error == QuoteError::UnknownSymbol);
    CHECK(u.message.find("No data found") != std::string::npos);
    auto rl = parseYahooChart(429, "Too Many Requests\r\n");
    CHECK(rl.error == QuoteError::RateLimited);
    auto g = parseYahooChart(200, "<html>oops</html>");
    CHECK(g.error == QuoteError::BadResponse);
    auto empty = parseYahooChart(200, R"({"chart":{"result":[{"meta":{"symbol":"X"},"timestamp":[],"indicators":{"quote":[{}]}}],"error":null}})");
    CHECK(empty.error == QuoteError::UnknownSymbol);
}

TEST_CASE("Nasdaq responses: regular close after hours, ETF and fund classes, history") {
    auto a = parseNasdaqInfo(200, sample("nasdaq_aapl_info.json"));
    REQUIRE(a.ok());
    CHECK(a.price == px("336.64"));  // "Closed at Oct 9, 2026 4:00 PM ET", not the 336.02 after-hours trade
    CHECK(a.date == Date(20261009));
    CHECK(a.timeLabel == "4:00 PM ET");
    CHECK(a.closed);
    auto v = parseNasdaqInfo(200, sample("nasdaq_vti_info.json"));
    REQUIRE(v.ok());
    CHECK(v.price == px("381.895"));
    auto f = parseNasdaqInfo(200, sample("nasdaq_vfiax_info.json"));
    REQUIRE(f.ok());
    CHECK(f.date == Date(20261009));
    CHECK(f.currency == "USD");
    CHECK(parseNasdaqInfo(200, sample("nasdaq_vti_as_stock.json")).error == QuoteError::UnknownSymbol);
    CHECK(parseNasdaqInfo(200, sample("nasdaq_unknown_info.json")).error == QuoteError::UnknownSymbol);

    auto h = parseNasdaqHistory(200, sample("nasdaq_aapl_hist.json"));
    REQUIRE(h.ok());
    CHECK(h.history.size() == 27);
    noDuplicateDates(h.history);
    CHECK(h.history.back().date == Date(20261008));
    CHECK(h.history.back().price == px("340.42"));
    auto fh = parseNasdaqHistory(200, sample("nasdaq_vfiax_hist.json"));
    REQUIRE(fh.ok());
    CHECK(fh.history.back().date == Date(20261009));
    CHECK(fh.history.back().price == px("721.04"));
    CHECK(parseNasdaqHistory(200, sample("nasdaq_unknown_hist.json")).error == QuoteError::UnknownSymbol);
}

TEST_CASE("Transport failures are classified with clear messages") {
    HttpResult r;
    r.net = HttpResult::Net::CannotConnect;
    r.netMessage = "connection refused";
    auto n = classifyHttp(QuoteSource::Yahoo, r, "AAPL");
    REQUIRE(n);
    CHECK(n->error == QuoteError::Network);
    CHECK(n->message.find("Couldn't connect to Yahoo Finance") != std::string::npos);
    r.net = HttpResult::Net::Timeout;
    CHECK(classifyHttp(QuoteSource::Nasdaq, r, "AAPL")->error == QuoteError::Timeout);
    r = HttpResult();
    r.status = 429;
    r.retryAfter = "30";
    auto rl = classifyHttp(QuoteSource::Yahoo, r, "AAPL");
    CHECK(rl->error == QuoteError::RateLimited);
    CHECK(rl->message.find("30 seconds") != std::string::npos);
    r.status = 503;
    CHECK(classifyHttp(QuoteSource::Yahoo, r, "AAPL")->error == QuoteError::Server);
    r.status = 200;
    CHECK_FALSE(classifyHttp(QuoteSource::Yahoo, r, "AAPL"));
    r.status = 404;
    CHECK_FALSE(classifyHttp(QuoteSource::Yahoo, r, "AAPL"));  // the body says why
}

TEST_CASE("Symbol mapping per provider") {
    Security s;
    s.symbol = "aapl";
    QuoteSettings q;
    CHECK(effectiveQuoteSymbol(s, q) == "AAPL");
    q.symbol = " aapl.us ";
    CHECK(effectiveQuoteSymbol(s, q) == "AAPL");  // Stooq style
    q.symbol = "vod.l";
    CHECK(effectiveQuoteSymbol(s, q) == "VOD.L");

    CHECK(*providerSymbol(QuoteSource::Yahoo, "BRK.B") == "BRK-B");
    CHECK(*providerSymbol(QuoteSource::Yahoo, "BRK/B") == "BRK-B");
    CHECK(*providerSymbol(QuoteSource::Nasdaq, "BRK-B") == "BRK.B");
    CHECK(*providerSymbol(QuoteSource::Nasdaq, "BRK.B") == "BRK.B");
    CHECK(*providerSymbol(QuoteSource::Yahoo, "VOD.L") == "VOD.L");
    CHECK(*providerSymbol(QuoteSource::Yahoo, "RY.TO") == "RY.TO");
    CHECK(*providerSymbol(QuoteSource::Yahoo, "SAP.DE") == "SAP.DE");
    CHECK_FALSE(providerSymbol(QuoteSource::Nasdaq, "VOD.L"));
    CHECK_FALSE(providerSymbol(QuoteSource::Nasdaq, "RY.TO"));
    CHECK_FALSE(providerSymbol(QuoteSource::Nasdaq, "^GSPC"));
    CHECK(*providerSymbol(QuoteSource::Yahoo, "^GSPC") == "^GSPC");
    CHECK(*providerSymbol(QuoteSource::Nasdaq, "VFIAX") == "VFIAX");
    CHECK(hasExchangeSuffix("VOD.L"));
    CHECK_FALSE(hasExchangeSuffix("BRK.B"));
    CHECK(nasdaqAssetClasses(SecurityType::MutualFund).front() == "mutualfunds");
    CHECK(nasdaqAssetClasses(SecurityType::ETF).front() == "etf");
    CHECK(urlEncode("^GSPC") == "%5EGSPC");
}

TEST_CASE("Fetching: first provider answers; fallback on unknown symbol and rate limits; offline fails fast") {
    FakeWeb web;
    web.yahoo["AAPL"] = "yahoo_aapl_1y.json";
    web.nasdaqInfo["VTI|etf"] = "nasdaq_vti_info.json";
    web.nasdaqHist["VTI|etf"] = "nasdaq_vti_hist.json";
    web.nasdaqInfo["AAPL|stocks"] = "nasdaq_aapl_info.json";
    web.nasdaqHist["AAPL|stocks"] = "nasdaq_aapl_hist.json";
    QuoteEndpoints ep;

    auto a = fetchQuote(job("AAPL"), web.get(), ep);
    REQUIRE(a.ok());
    CHECK(a.source == QuoteSource::Yahoo);
    CHECK(a.price == px("336.64"));
    CHECK(a.prevClose > 0);
    CHECK(web.calls == 1);  // one request gives quote and history

    // Yahoo doesn't know VTI here: Nasdaq answers (ETF class first), with its history
    web.calls = 0;
    auto v = fetchQuote(job("VTI", SecurityType::ETF, Date(20260925)), web.get(), ep);
    REQUIRE(v.ok());
    CHECK(v.source == QuoteSource::Nasdaq);
    CHECK(v.price == px("381.895"));
    CHECK(v.date == Date(20261009));
    CHECK(v.prevClose == px("379.56"));
    CHECK(v.history.size() == 11);  // 10 closes 09/25..10/08 + today's quote
    noDuplicateDates(v.history);
    CHECK(web.calls == 3);  // Yahoo, Nasdaq info, Nasdaq history
    CHECK_FALSE(v.notes.empty());

    // unknown everywhere
    auto z = fetchQuote(job("ZZZZQQ"), web.get(), ep);
    CHECK(z.error == QuoteError::UnknownSymbol);
    CHECK(z.message.find("No quote for ZZZZQQ at Yahoo Finance or Nasdaq") != std::string::npos);

    // a non-US listing never goes to Nasdaq
    web.calls = 0;
    auto vod = fetchQuote(job("VOD.L"), web.get(), ep);
    CHECK(vod.error == QuoteError::UnknownSymbol);
    CHECK(web.calls == 1);

    // Yahoo rate limited: Nasdaq answers, and Yahoo is skipped for the rest of the run
    web.yahooLimited = true;
    ProviderHealth health;
    auto rl = fetchQuote(job("AAPL"), web.get(), ep, &health);
    REQUIRE(rl.ok());
    CHECK(rl.source == QuoteSource::Nasdaq);
    CHECK(rl.price == px("336.64"));
    CHECK(health.down[static_cast<int>(QuoteSource::Yahoo)]);
    web.calls = 0;
    auto rl2 = fetchQuote(job("VTI", SecurityType::ETF), web.get(), ep, &health);
    CHECK(rl2.ok());
    CHECK(web.calls == 2);  // straight to Nasdaq
    web.yahooLimited = false;

    // offline: a clear network error, and later securities don't wait on dead providers
    web.offline = true;
    ProviderHealth h2;
    web.calls = 0;
    auto off = fetchQuote(job("AAPL"), web.get(), ep, &h2);
    CHECK(off.error == QuoteError::Network);
    CHECK(off.message.find("Couldn't connect to Yahoo Finance or Nasdaq") != std::string::npos);
    CHECK(off.message.find("nothing was changed") != std::string::npos);
    CHECK(web.calls == 2);
    auto off2 = fetchQuote(job("VTI"), web.get(), ep, &h2);
    CHECK(off2.error == QuoteError::Network);
    CHECK(web.calls == 2);  // no new requests

    // cancel
    std::atomic<bool> stop{true};
    web.offline = false;
    auto c = fetchQuote(job("AAPL"), web.get(), ep, nullptr, &stop);
    CHECK(c.error == QuoteError::Cancelled);
}

TEST_CASE("Base URL override from the environment") {
    _putenv_s("TF_QUOTES_BASEURL", "http://127.0.0.1:9/");
    auto e = QuoteEndpoints::fromEnvironment();
    CHECK(e.overridden);
    CHECK(e.yahoo == "http://127.0.0.1:9");
    CHECK(e.nasdaq == "http://127.0.0.1:9");
    _putenv_s("TF_QUOTES_BASEURL", "");
    auto d = QuoteEndpoints::fromEnvironment();
    CHECK_FALSE(d.overridden);
    CHECK(d.yahoo == "https://query1.finance.yahoo.com");
}

TEST_CASE("Applying quotes: back-fill since the last price, manual prices kept, no duplicates, undoable") {
    Ledger l(":memory:");
    CommandStack cmds(l);
    Id acct = brokerage(l);
    Security s;
    s.symbol = "AAPL";
    Id aapl = createSecurity(l, s);
    InvTxn b;
    b.accountId = acct;
    b.action = InvAction::Buy;
    b.securityId = aapl;
    b.qty = 10 * kQtyScale;
    b.price = px("250.00");
    b.date = Date(20250601);
    recordInvTxn(l, b);
    setPrice(l, aapl, Date(20260915), px("300.00"));  // typed by hand, inside the history range

    // jobs: no stored price after 09/15 -> back-fill from 09/16
    auto jobs = quoteJobs(l, Date(20261009));
    REQUIRE(jobs.size() == 1);
    CHECK(jobs[0].since == Date(20260916));
    CHECK(jobs[0].symbol == "AAPL");
    CHECK(jobs[0].order.size() == 2);

    FakeWeb web;
    web.yahoo["AAPL"] = "yahoo_aapl_1y.json";
    auto r = fetchQuote(jobs[0], web.get(), QuoteEndpoints());
    REQUIRE(r.ok());
    Money before = valuedBalances(l)[*findHoldingAccount(l, acct, aapl)];
    std::vector<QuoteOutcome> outs;
    cmds.run(makeSnapshot("Update Prices Online", [&](Ledger& L) { outs = applyQuotes(L, {r}, 1791590000); }));
    REQUIRE(outs.size() == 1);
    CHECK(outs[0].ok());
    CHECK(outs[0].prevPrice == px("300.00"));
    CHECK(outs[0].prevSource.empty());  // manual
    // trading days 09/16 .. 10/09 = 18
    CHECK(outs[0].added == 18);
    CHECK(outs[0].keptManual == 0);
    CHECK(priceRows(l, aapl) == 19);
    CHECK(distinctPriceDates(l, aapl) == 19);
    auto lp = latestPrice(l, aapl);
    REQUIRE(lp);
    CHECK(lp->price == px("336.64"));
    CHECK(lp->date == Date(20261009));
    CHECK(lp->source == "yahoo");
    CHECK(lp->online());
    // the manual price is still manual
    for (auto& p : priceHistory(l, aapl))
        if (p.date == Date(20260915)) {
            CHECK(p.typed());
            CHECK(p.price == px("300.00"));
        }
    Money after = valuedBalances(l)[*findHoldingAccount(l, acct, aapl)];
    CHECK(after == valueOf(10 * kQtyScale, px("336.64")));
    CHECK(after != before);
    CHECK(lastQuoteUpdate(l) == 1791590000);
    auto st = quoteStatus(l, aapl);
    REQUIRE(st);
    CHECK(st->ok);
    CHECK(st->source == "yahoo");
    CHECK(st->added == 18);

    // applying the same answer again adds nothing
    std::vector<QuoteOutcome> again;
    cmds.run(makeSnapshot("Update Prices Online", [&](Ledger& L) { again = applyQuotes(L, {r}, 1791590100); }));
    CHECK(again[0].added == 0);
    CHECK(again[0].updated == 0);
    CHECK(priceRows(l, aapl) == 19);

    // a full-year back-fill keeps the manual price and de-duplicates
    auto full = r;
    full.job.since = Date(20251009);
    std::vector<QuoteOutcome> fill;
    cmds.run(makeSnapshot("Fill Price History", [&](Ledger& L) { fill = applyQuotes(L, {full}, 1791590200); }));
    CHECK(fill[0].keptManual == 1);
    CHECK(priceRows(l, aapl) == distinctPriceDates(l, aapl));
    CHECK(priceRows(l, aapl) == static_cast<int>(r.history.size()));  // one row per trading day (09/15 manual among them)

    // a corrected online price replaces the online row of that day, never the manual one
    auto fix = r;
    fix.price = px("337.00");
    fix.history.back().price = px("337.00");
    std::vector<QuoteOutcome> fixed;
    cmds.run(makeSnapshot("Update Prices Online", [&](Ledger& L) { fixed = applyQuotes(L, {fix}, 1791590300); }));
    CHECK(fixed[0].updated == 1);
    CHECK(latestPrice(l, aapl)->price == px("337.00"));

    // typing a price over an online one makes it manual
    setPrice(l, aapl, Date(20261009), px("338.00"));
    CHECK(latestPrice(l, aapl)->typed());

    // undo back to before the first update: only the manual price remains
    cmds.undo();  // (setPrice above was direct; these undo the snapshots)
    cmds.undo();
    cmds.undo();
    cmds.undo();
    CHECK(priceRows(l, aapl) == 1);
    CHECK(lastQuoteUpdate(l) == 0);
}

TEST_CASE("A price typed for the quote's own date is kept, and the outcome reports the kept price") {
    Ledger l(":memory:");
    Id acct = brokerage(l);
    Security s;
    s.symbol = "AAPL";
    Id aapl = createSecurity(l, s);
    InvTxn b;
    b.accountId = acct;
    b.action = InvAction::Buy;
    b.securityId = aapl;
    b.qty = 10 * kQtyScale;
    b.price = px("250.00");
    b.date = Date(20250601);
    recordInvTxn(l, b);
    setPrice(l, aapl, Date(20260915), px("300.00"));
    auto jobs = quoteJobs(l, Date(20261009));
    REQUIRE(jobs.size() == 1);
    FakeWeb web;
    web.yahoo["AAPL"] = "yahoo_aapl_1y.json";
    auto r = fetchQuote(jobs[0], web.get(), QuoteEndpoints());
    REQUIRE(r.ok());

    // first run: a real update; the book's price is the online one
    auto first = applyQuotes(l, {r}, 1791590000);
    REQUIRE(first.size() == 1);
    CHECK(first[0].changed());
    CHECK_FALSE(first[0].latestKept);
    CHECK(first[0].bookPrice == px("336.64"));
    CHECK(first[0].bookDate == Date(20261009));
    CHECK(first[0].bookSource == "yahoo");

    // the same answer again: answered, nothing changed
    auto again = applyQuotes(l, {r}, 1791590100);
    CHECK(again[0].ok());
    CHECK_FALSE(again[0].changed());
    CHECK(again[0].bookPrice == px("336.64"));

    // a price typed for 10/09, then the update again: the typed price stays and is what the outcome reports
    setPrice(l, aapl, Date(20261009), px("330.00"));
    auto kept = applyQuotes(l, {r}, 1791590200);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0].ok());
    CHECK(kept[0].latestKept);
    CHECK(kept[0].keptManual >= 1);
    CHECK(kept[0].price == px("336.64"));      // what the provider said
    CHECK(kept[0].prevPrice == px("330.00"));  // the book before
    CHECK(kept[0].bookPrice == px("330.00"));  // the book after: unchanged
    CHECK(kept[0].bookSource.empty());
    CHECK_FALSE(kept[0].changed());
    CHECK(valueOf(10 * kQtyScale, kept[0].bookPrice) - valueOf(10 * kQtyScale, kept[0].prevPrice) == Money());
    auto lp = latestPrice(l, aapl);
    REQUIRE(lp);
    CHECK(lp->typed());
    CHECK(lp->price == px("330.00"));
    CHECK(valuedBalances(l)[*findHoldingAccount(l, acct, aapl)] == valueOf(10 * kQtyScale, px("330.00")));
}

TEST_CASE("A failed update changes no price and records the error") {
    Ledger l(":memory:");
    brokerage(l);
    Security s;
    s.symbol = "ZZZZQQ";
    Id z = createSecurity(l, s);
    setPrice(l, z, Date(20260901), px("10.00"));
    FakeWeb web;
    auto jobs = quoteJobs(l, Date(20261009));
    REQUIRE(jobs.size() == 1);
    auto r = fetchQuote(jobs[0], web.get(), QuoteEndpoints());
    CHECK(r.error == QuoteError::UnknownSymbol);
    auto outs = applyQuotes(l, {r}, 1791590000);
    CHECK(priceRows(l, z) == 1);
    CHECK(latestPrice(l, z)->price == px("10.00"));
    auto st = quoteStatus(l, z);
    REQUIRE(st);
    CHECK_FALSE(st->ok);
    CHECK(st->error == QuoteError::UnknownSymbol);
    CHECK(st->message.find("ZZZZQQ") != std::string::npos);
    CHECK(lastQuoteUpdate(l) == 0);  // nothing was updated

    // offline: not even the status changes, and the book's revision stays
    Security s2;
    s2.symbol = "AAPL";
    Id aapl = createSecurity(l, s2);
    web.offline = true;
    auto off = fetchQuote(quoteJobs(l, Date(20261009), aapl)[0], web.get(), QuoteEndpoints());
    CHECK(off.error == QuoteError::Network);
    CHECK_FALSE(quoteResultsChangeBook({off}));
    auto rev = l.revision();
    auto o2 = applyQuotes(l, {off}, 1791590500);
    REQUIRE(o2.size() == 1);
    CHECK(o2[0].error == QuoteError::Network);
    CHECK(l.revision() == rev);
    CHECK_FALSE(quoteStatus(l, aapl));
    CHECK(priceRows(l, aapl) == 0);
    CHECK(lastQuoteUpdate(l) == 0);
}

TEST_CASE("Quote settings and preferences") {
    Ledger l(":memory:");
    Security a;
    a.symbol = "VOD";
    a.type = SecurityType::Stock;
    Id vod = createSecurity(l, a);
    Security b;
    b.symbol = "PRIVATE";
    b.type = SecurityType::Other;
    Id priv = createSecurity(l, b);
    CHECK(quoteSettings(l, vod).enabled);
    CHECK_FALSE(quoteSettings(l, priv).enabled);  // no public quote
    QuoteSettings q;
    q.symbol = "vod.l";
    q.source = QuoteSource::Yahoo;
    setQuoteSettings(l, vod, q);
    auto got = quoteSettings(l, vod);
    CHECK(got.symbol == "VOD.L");
    CHECK(got.source == QuoteSource::Yahoo);
    q.symbol = "bad symbol!";
    CHECK_THROWS_AS(setQuoteSettings(l, vod, q), std::invalid_argument);

    auto jobs = quoteJobs(l, Date(20261009));
    REQUIRE(jobs.size() == 1);  // PRIVATE is off
    CHECK(jobs[0].symbol == "VOD.L");
    CHECK(jobs[0].order == std::vector<QuoteSource>{QuoteSource::Yahoo});  // pinned provider only
    CHECK(jobs[0].since == Date(20261009).addDays(-366));  // no stored price: up to a year
    CHECK(quoteJobs(l, Date(20261009), priv).size() == 1);  // asked for explicitly

    auto p = quotePrefs(l);
    CHECK(p.order == std::vector<QuoteSource>{QuoteSource::Yahoo, QuoteSource::Nasdaq});
    CHECK_FALSE(p.autoOnOpen);
    CHECK(p.backfill);
    p.order = {QuoteSource::Nasdaq, QuoteSource::Yahoo};
    p.autoOnOpen = true;
    p.backfill = false;
    setQuotePrefs(l, p);
    auto p2 = quotePrefs(l);
    CHECK(p2.order.front() == QuoteSource::Nasdaq);
    CHECK(p2.autoOnOpen);
    CHECK_FALSE(p2.backfill);
    CHECK_FALSE(quoteJobs(l, Date(20261009))[0].since.valid());  // latest only
}

TEST_CASE("Older books gain the quote columns; every existing price stays manual") {
    namespace fs = std::filesystem;
    auto path = (fs::temp_directory_path() / "tf_quotes_migrate.tfdb").string();
    for (auto sfx : {"", "-wal", "-shm"}) fs::remove(path + sfx);
    auto info = buildFixture(path, kData);
    CHECK(info.transactions == 491);
    Money netBefore;
    size_t txnsBefore = 0;
    {
        Ledger l(path);
        txnsBefore = l.transactionCount();
        auto vb = valuedBalances(l);
        for (auto& [id, m] : vb) {
            auto* a = l.account(id);
            if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) netBefore += m;
        }
        // make it look like a book from before online quotes
        l.db().exec("DROP TABLE quote_status");
        l.db().exec("ALTER TABLE prices DROP COLUMN source");
        l.db().exec("ALTER TABLE prices DROP COLUMN fetched");
        l.db().exec("ALTER TABLE securities DROP COLUMN quote_on");
        l.db().exec("ALTER TABLE securities DROP COLUMN quote_symbol");
        l.db().exec("ALTER TABLE securities DROP COLUMN quote_source");
        l.db().exec("UPDATE securities SET type=3 WHERE symbol='BND'");  // pretend one is a bond
        l.db().exec("PRAGMA wal_checkpoint(TRUNCATE)");
    }
    Ledger l(path);
    CHECK(l.transactionCount() == txnsBefore);
    Money netAfter;
    for (auto& [id, m] : valuedBalances(l)) {
        auto* a = l.account(id);
        if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) netAfter += m;
    }
    CHECK(netAfter == netBefore);
    auto vti = findSecurity(l, "VTI");
    REQUIRE(vti);
    CHECK(quoteSettings(l, vti->id).enabled);
    CHECK_FALSE(quoteSettings(l, findSecurity(l, "BND")->id).enabled);
    for (auto& p : priceHistory(l, vti->id))
        if (p.manual) CHECK(p.typed());
    CHECK(lastQuoteUpdate(l) == 0);
    CHECK_FALSE(quoteStatus(l, vti->id));
    // the fixture's jobs start the day after its last price (09/29)
    auto jobs = quoteJobs(l, Date(20261009));
    CHECK(jobs.size() == 4);  // VTI, MSFT, VXUS, NVDA (BND now a bond: off)
    for (auto& j : jobs) CHECK(j.since == Date(20260930));
}

TEST_CASE("Quotes: a price or date no market has is never used") {
    // prices: positive, within the import ceiling (10 million a share)
    CHECK(priceFromDouble(336.64) == px("336.64"));
    CHECK(priceFromDouble(10'000'000.0) == kMaxImportPrice);
    CHECK(priceFromDouble(10'000'000.01) == 0);
    CHECK(priceFromDouble(1e12) == 0);
    CHECK(priceFromDouble(-5.0) == 0);
    CHECK(priceFromDouble(1e300) == 0);
    // dates: 1900..2200 only, no overflow on absurd times
    CHECK(dateFromUnix(1760000000).plausible());
    CHECK_FALSE(dateFromUnix(INT64_MAX).valid());
    CHECK_FALSE(dateFromUnix(INT64_MIN).valid());
    CHECK_FALSE(dateFromUnix(253402300800LL).valid());  // year 10000
    // a provider answering with a date after tomorrow is a bad response, not a price
    QuoteEndpoints ep;
    auto farFuture = job("AAPL");
    farFuture.today = Date(19991231);  // the sample's dates (2026) are then far in the future
    FakeWeb web;
    web.yahoo["AAPL"] = "yahoo_aapl_1y.json";
    auto r = fetchQuote(farFuture, web.get(), ep);
    CHECK_FALSE(r.ok());
    CHECK(r.price == 0);
}
