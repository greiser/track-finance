#include "Quotes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <stdexcept>

#include "Db.h"
#include "ImportLimits.h"
#include "Json.h"

namespace tf {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}
std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::vector<std::string> splitOn(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

// "$1,234.56" / "336.02" / "N/A" -> fixed point; nullopt when not a number
std::optional<int64_t> moneyText(const std::string& raw) {
    std::string s;
    for (char c : raw)
        if (c != '$' && c != ',' && c != ' ') s += c;
    if (s.empty()) return std::nullopt;
    char* e = nullptr;
    double d = std::strtod(s.c_str(), &e);
    if (e == s.c_str() || *e != '\0' || !std::isfinite(d)) return std::nullopt;
    return priceFromDouble(d);
}

const char* const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};

// "Oct 9, 2026 4:00 PM ET", "Closed at Oct 9, 2026 4:00 PM ET", "Oct 9, 2026": date and the time part.
std::optional<Date> nasdaqTimestamp(const std::string& s, std::string* timeLabel) {
    std::string l = lower(s);
    for (int m = 0; m < 12; ++m) {
        size_t p = l.find(kMonths[m]);
        while (p != std::string::npos) {
            size_t q = p + 3;
            while (q < l.size() && std::isalpha(static_cast<unsigned char>(l[q]))) ++q;  // "october"
            while (q < l.size() && l[q] == ' ') ++q;
            int day = 0, year = 0;
            size_t r = q;
            while (r < l.size() && std::isdigit(static_cast<unsigned char>(l[r]))) day = day * 10 + (l[r++] - '0');
            if (r > q && r < l.size() && l[r] == ',') {
                ++r;
                while (r < l.size() && l[r] == ' ') ++r;
                size_t y0 = r;
                while (r < l.size() && std::isdigit(static_cast<unsigned char>(l[r]))) year = year * 10 + (l[r++] - '0');
                if (r - y0 == 4 && day >= 1 && day <= 31) {
                    if (timeLabel) *timeLabel = trim(s.substr(r));
                    if (day > Date::daysInMonth(year, m + 1)) return std::nullopt;
                    return Date::fromYMD(year, m + 1, day);
                }
            }
            p = l.find(kMonths[m], p + 1);
        }
    }
    return std::nullopt;
}

// "4:00 PM EDT" from seconds since midnight (exchange local) and the zone abbreviation
std::string clockLabel(int64_t localSecs, const std::string& zone) {
    int64_t sod = ((localSecs % 86400) + 86400) % 86400;
    int h = static_cast<int>(sod / 3600), m = static_cast<int>((sod / 60) % 60);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m, h < 12 ? "AM" : "PM");
    std::string out = buf;
    if (!zone.empty()) out += " " + zone;
    return out;
}

ProviderQuote failed(QuoteSource p, QuoteError e, std::string msg) {
    ProviderQuote q;
    q.source = p;
    q.error = e;
    q.message = std::move(msg);
    return q;
}

std::string hostOf(const std::string& url) {
    size_t s = url.find("://");
    size_t b = s == std::string::npos ? 0 : s + 3;
    size_t e = url.find('/', b);
    return url.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

std::string isoDash(Date d) { return d.iso(); }

}  // namespace

// ---------------------------------------------------------------- providers

const char* quoteSourceKey(QuoteSource s) {
    switch (s) {
        case QuoteSource::Yahoo: return "yahoo";
        case QuoteSource::Nasdaq: return "nasdaq";
        default: return "";
    }
}

const char* quoteSourceName(QuoteSource s) {
    switch (s) {
        case QuoteSource::Yahoo: return "Yahoo Finance";
        case QuoteSource::Nasdaq: return "Nasdaq";
        default: return "Automatic";
    }
}

std::optional<QuoteSource> quoteSourceFromKey(const std::string& key) {
    std::string k = lower(trim(key));
    if (k.empty() || k == "auto") return QuoteSource::Auto;
    if (k == "yahoo") return QuoteSource::Yahoo;
    if (k == "nasdaq") return QuoteSource::Nasdaq;
    return std::nullopt;
}

std::string priceSourceName(const std::string& key) {
    if (key.empty()) return "Manual";
    if (auto s = quoteSourceFromKey(key); s && *s != QuoteSource::Auto) return quoteSourceName(*s);
    return key;
}

const char* quoteErrorTitle(QuoteError e) {
    switch (e) {
        case QuoteError::None: return "Updated";
        case QuoteError::UnknownSymbol: return "Unknown symbol";
        case QuoteError::Network: return "Network unavailable";
        case QuoteError::Timeout: return "Timed out";
        case QuoteError::RateLimited: return "Rate limited";
        case QuoteError::Server: return "Provider error";
        case QuoteError::BadResponse: return "Unreadable answer";
        case QuoteError::NotSupported: return "Not available";
        case QuoteError::Cancelled: return "Stopped";
    }
    return "";
}

// ---------------------------------------------------------------- settings

QuoteSettings quoteSettings(const Ledger& l, Id id) {
    QuoteSettings q;
    auto st = l.db().prepare("SELECT quote_on,quote_symbol,quote_source FROM securities WHERE id=?");
    st.bind(1, id);
    if (st.step()) {
        q.enabled = st.i64(0) != 0;
        q.symbol = st.str(1);
        q.source = quoteSourceFromKey(st.str(2)).value_or(QuoteSource::Auto);
    }
    return q;
}

void setQuoteSettings(Ledger& l, Id id, const QuoteSettings& q) {
    if (!security(l, id)) throw std::invalid_argument("That security no longer exists.");
    std::string sym = upper(trim(q.symbol));
    for (char c : sym)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '^' || c == '=' || c == '/' || c == '_'))
            throw std::invalid_argument("A quote symbol can hold letters, digits and . - ^ = / only (e.g. VOD.L, RY.TO, BRK-B).");
    if (sym.size() > 24) throw std::invalid_argument("That quote symbol is too long.");
    auto st = l.db().prepare("UPDATE securities SET quote_on=?,quote_symbol=?,quote_source=? WHERE id=?");
    st.bindAll(q.enabled ? 1 : 0, sym, std::string(quoteSourceKey(q.source)), id);
    st.run();
    l.touch();
}

QuotePrefs quotePrefs(const Ledger& l) {
    QuotePrefs p;
    std::string order = l.meta("quotes_order");
    if (!order.empty()) {
        std::vector<QuoteSource> o;
        for (auto& k : splitOn(order, ','))
            if (auto s = quoteSourceFromKey(k); s && *s != QuoteSource::Auto && std::find(o.begin(), o.end(), *s) == o.end()) o.push_back(*s);
        for (auto s : {QuoteSource::Yahoo, QuoteSource::Nasdaq})
            if (std::find(o.begin(), o.end(), s) == o.end()) o.push_back(s);
        p.order = o;
    }
    p.autoOnOpen = l.meta("quotes_auto_open") == "1";
    p.backfill = l.meta("quotes_backfill", "1") != "0";
    return p;
}

void setQuotePrefs(Ledger& l, const QuotePrefs& p) {
    std::string order;
    for (auto s : p.order) {
        if (s == QuoteSource::Auto) continue;
        if (!order.empty()) order += ",";
        order += quoteSourceKey(s);
    }
    l.setMeta("quotes_order", order);
    l.setMeta("quotes_auto_open", p.autoOnOpen ? "1" : "0");
    l.setMeta("quotes_backfill", p.backfill ? "1" : "0");
    l.touch();
}

// ---------------------------------------------------------------- symbols

bool hasExchangeSuffix(const std::string& symbol) {
    static const std::set<std::string> suffixes = {
        "L",  "IL", "TO", "V",  "CN", "NE", "AX", "NZ", "DE", "F",  "BE", "DU", "HM", "HA", "MU", "SG", "PA", "AS", "BR", "LS",
        "MC", "MI", "SW", "VI", "ST", "OL", "CO", "HE", "IC", "IR", "PR", "WA", "BD", "AT", "IS", "HK", "SS", "SZ", "T",  "KS",
        "KQ", "TW", "TWO", "SI", "KL", "BK", "JK", "NS", "BO", "SA", "MX", "BA", "SN", "TA", "JO", "CA", "SR", "QA", "SAU", "XC"};
    size_t dot = symbol.rfind('.');
    if (dot == std::string::npos || dot == 0) return false;
    return suffixes.count(upper(symbol.substr(dot + 1))) != 0;
}

std::string effectiveQuoteSymbol(const Security& s, const QuoteSettings& q) {
    std::string sym = upper(trim(q.symbol.empty() ? s.symbol : q.symbol));
    if (sym.size() > 3 && sym.substr(sym.size() - 3) == ".US") sym = sym.substr(0, sym.size() - 3);  // Stooq style
    return sym;
}

std::optional<std::string> providerSymbol(QuoteSource p, const std::string& symbolIn) {
    std::string sym = upper(trim(symbolIn));
    if (sym.empty()) return std::nullopt;
    // class shares: "BRK.B", "BRK-B", "BRK/B" (a one- or two-letter class after the separator)
    auto classSplit = [&](std::string& base, std::string& cls) {
        size_t k = sym.find_last_of(".-/");
        if (k == std::string::npos || k == 0 || k + 1 >= sym.size() || sym.size() - k - 1 > 2) return false;
        if (sym[k] == '.' && hasExchangeSuffix(sym)) return false;
        for (size_t i = k + 1; i < sym.size(); ++i)
            if (!std::isalpha(static_cast<unsigned char>(sym[i]))) return false;
        base = sym.substr(0, k);
        cls = sym.substr(k + 1);
        return true;
    };
    std::string base, cls;
    if (p == QuoteSource::Yahoo) {
        if (classSplit(base, cls)) return base + "-" + cls;
        return sym;
    }
    if (p == QuoteSource::Nasdaq) {
        if (sym[0] == '^' || sym.find('=') != std::string::npos) return std::nullopt;  // indices, currencies
        if (hasExchangeSuffix(sym)) return std::nullopt;                               // not a US listing
        if (classSplit(base, cls)) return base + "." + cls;
        return sym;
    }
    return std::nullopt;
}

std::vector<std::string> nasdaqAssetClasses(SecurityType t) {
    switch (t) {
        case SecurityType::ETF: return {"etf", "stocks", "mutualfunds"};
        case SecurityType::MutualFund: return {"mutualfunds", "etf", "stocks"};
        default: return {"stocks", "etf", "mutualfunds"};
    }
}

QuoteEndpoints QuoteEndpoints::fromEnvironment() {
    QuoteEndpoints e;
    auto env = [](const char* n) {
        const char* v = std::getenv(n);
        std::string s = v ? trim(v) : std::string();
        while (!s.empty() && s.back() == '/') s.pop_back();
        return s;
    };
    if (auto b = env("TF_QUOTES_BASEURL"); !b.empty()) {
        e.yahoo = e.nasdaq = b;
        e.overridden = true;
    }
    if (auto y = env("TF_QUOTES_YAHOO_URL"); !y.empty()) { e.yahoo = y; e.overridden = true; }
    if (auto n = env("TF_QUOTES_NASDAQ_URL"); !n.empty()) { e.nasdaq = n; e.overridden = true; }
    return e;
}

// ---------------------------------------------------------------- helpers

// 0 (no price) for anything but a positive price within the import ceiling: a provider's (or a
// man in the middle's) 1e12 would be stored and overflow every valuation after it.
int64_t priceFromDouble(double d) {
    if (!std::isfinite(d) || d <= 0 || d > static_cast<double>(kMaxImportPrice) / static_cast<double>(kPriceScale)) return 0;
    return static_cast<int64_t>(std::llround(d * static_cast<double>(kPriceScale)));
}

int64_t unixDays(Date d) { return d.toDays(); }

Date dateFromUnix(int64_t secs) {
    // 1900..2200 only (invalid otherwise): no overflow below, and no date a market could have
    constexpr int64_t kLo = -2208988800LL, kHi = 7258118400LL;
    if (secs < kLo || secs > kHi) return Date{};
    int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
    return Date::fromDays(static_cast<int>(days));
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// ---------------------------------------------------------------- parsing

std::optional<ProviderQuote> classifyHttp(QuoteSource p, const HttpResult& r, const std::string& symbol) {
    const std::string who = quoteSourceName(p);
    switch (r.net) {
        case HttpResult::Net::Ok: break;
        case HttpResult::Net::CannotConnect:
            return failed(p, QuoteError::Network,
                          "Couldn't connect to " + who + (r.netMessage.empty() ? std::string() : " (" + r.netMessage + ")") +
                              ". Check the internet connection.");
        case HttpResult::Net::Timeout: return failed(p, QuoteError::Timeout, who + " didn't answer in time.");
        case HttpResult::Net::Cancelled: return failed(p, QuoteError::Cancelled, "Stopped before " + who + " answered.");
        case HttpResult::Net::Failed:
            return failed(p, QuoteError::Network,
                          "The request to " + who + " failed" + (r.netMessage.empty() ? std::string() : " (" + r.netMessage + ")") + ".");
    }
    if (r.status == 429)
        return failed(p, QuoteError::RateLimited,
                      who + " is limiting requests right now (HTTP 429)" +
                          (r.retryAfter.empty() ? std::string(". Try again in a few minutes.") : ". Try again in " + r.retryAfter + " seconds."));
    if (r.status == 401 || r.status == 403)
        return failed(p, QuoteError::RateLimited, who + " refused the request (HTTP " + std::to_string(r.status) + "). Try again later.");
    if (r.status >= 500)
        return failed(p, QuoteError::Server, who + " had a server problem (HTTP " + std::to_string(r.status) + ") answering for " + symbol + ".");
    if (r.status != 200 && r.status != 404 && r.status != 400)
        return failed(p, QuoteError::Server, who + " answered HTTP " + std::to_string(r.status) + " for " + symbol + ".");
    return std::nullopt;
}

ProviderQuote parseYahooChart(int status, const std::string& body) {
    const auto P = QuoteSource::Yahoo;
    auto doc = json::parse(body);
    if (!doc.ok) {
        if (status == 404) return failed(P, QuoteError::UnknownSymbol, "Yahoo Finance has no such symbol.");
        if (status == 429 || body.find("Too Many Requests") != std::string::npos)
            return failed(P, QuoteError::RateLimited, "Yahoo Finance is limiting requests right now (HTTP 429). Try again in a few minutes.");
        return failed(P, QuoteError::BadResponse, "Yahoo Finance sent an answer that isn't a price (" + doc.error + ").");
    }
    const auto& chart = doc.root["chart"];
    const auto& err = chart["error"];
    if (!err.isNull() || status == 404) {
        std::string code = err["code"].str(), desc = err["description"].str();
        if (status == 404 || code == "Not Found" || desc.find("No data found") != std::string::npos || desc.find("delisted") != std::string::npos)
            return failed(P, QuoteError::UnknownSymbol, "Yahoo Finance has no such symbol" + (desc.empty() ? std::string(".") : " (\"" + desc + "\")."));
        return failed(P, QuoteError::Server, "Yahoo Finance: " + (desc.empty() ? code : desc));
    }
    const auto& res = chart["result"][0];
    const auto& meta = res["meta"];
    if (!meta.isObject()) return failed(P, QuoteError::BadResponse, "Yahoo Finance sent no quote.");
    ProviderQuote q;
    q.source = P;
    q.symbol = meta["symbol"].str();
    q.currency = meta["currency"].str();
    q.name = !meta["longName"].str().empty() ? meta["longName"].str() : meta["shortName"].str();
    q.exchange = meta["fullExchangeName"].str().empty() ? meta["exchangeName"].str() : meta["fullExchangeName"].str();
    int64_t off = static_cast<int64_t>(meta["gmtoffset"].number().value_or(0));
    // daily closes
    const auto& ts = res["timestamp"];
    const auto& closes = res["indicators"]["quote"][0]["close"];
    std::map<int, int64_t> byDate;
    for (size_t i = 0; i < ts.size(); ++i) {
        auto t = ts[i].number();
        auto c = closes[i].number();
        if (!t || !c || *c <= 0) continue;
        byDate[dateFromUnix(static_cast<int64_t>(*t) + off).ymd] = priceFromDouble(*c);
    }
    auto price = meta["regularMarketPrice"].number();
    auto when = meta["regularMarketTime"].number();
    if (price && *price > 0 && when) {
        q.price = priceFromDouble(*price);
        int64_t t = static_cast<int64_t>(*when);
        q.date = dateFromUnix(t + off);
        q.timeLabel = clockLabel(t + off, meta["timezone"].str());
        auto end = meta["currentTradingPeriod"]["regular"]["end"].number();
        auto start = meta["currentTradingPeriod"]["regular"]["start"].number();
        q.closed = !(end && start && t >= static_cast<int64_t>(*start) && t < static_cast<int64_t>(*end));
        byDate[q.date.ymd] = q.price;  // the latest quote wins over the day's bar
    } else if (!byDate.empty()) {
        q.date = Date(byDate.rbegin()->first);
        q.price = byDate.rbegin()->second;
    } else {
        return failed(P, QuoteError::UnknownSymbol, "Yahoo Finance has no price for this symbol.");
    }
    for (auto& [d, p] : byDate)
        if (d <= q.date.ymd) q.history.push_back({Date(d), p});
    return q;
}

namespace {
// Nasdaq wraps every answer in {"data":..., "status":{"rCode":200|400,"bCodeMessage":[...]}}.
std::optional<ProviderQuote> nasdaqStatus(const json::Document& doc, int status) {
    const auto P = QuoteSource::Nasdaq;
    if (!doc.ok) {
        if (status == 404) return failed(P, QuoteError::UnknownSymbol, "Nasdaq has no such symbol.");
        return failed(P, QuoteError::BadResponse, "Nasdaq sent an answer that isn't a price (" + doc.error + ").");
    }
    const auto& st = doc.root["status"];
    auto rc = st["rCode"].number();
    if ((rc && *rc != 200) || doc.root["data"].isNull()) {
        std::string msg = st["bCodeMessage"][0]["errorMessage"].str();
        std::string lm = lower(msg);
        if (lm.find("not exist") != std::string::npos || lm.find("invalid") != std::string::npos || doc.root["data"].isNull())
            return failed(P, QuoteError::UnknownSymbol, "Nasdaq has no such symbol" + (msg.empty() ? std::string(".") : " (\"" + msg + "\")."));
        return failed(P, QuoteError::Server, "Nasdaq: " + msg);
    }
    return std::nullopt;
}
}  // namespace

ProviderQuote parseNasdaqInfo(int status, const std::string& body) {
    const auto P = QuoteSource::Nasdaq;
    auto doc = json::parse(body);
    if (auto e = nasdaqStatus(doc, status)) return *e;
    const auto& d = doc.root["data"];
    ProviderQuote q;
    q.source = P;
    q.symbol = d["symbol"].str();
    q.name = d["companyName"].str();
    q.exchange = d["exchange"].str();
    q.currency = d["primaryData"]["currency"].str().empty() ? "USD" : d["primaryData"]["currency"].str();
    std::string market = lower(d["marketStatus"].str());
    const auto& prim = d["primaryData"];
    const auto& sec = d["secondaryData"];
    // After hours / pre-market the primary price is an extended-hours trade and the secondary one
    // is the regular session's close ("Closed at Oct 9, 2026 4:00 PM ET"): the close is the quote.
    const json::Value* use = &prim;
    bool open = market == "open" || market == "market open";
    if (!open && sec.isObject() && moneyText(sec["lastSalePrice"].str())) use = &sec;
    auto price = moneyText((*use)["lastSalePrice"].str());
    if (!price || *price <= 0) return failed(P, QuoteError::UnknownSymbol, "Nasdaq has no price for this symbol.");
    std::string tl;
    auto date = nasdaqTimestamp((*use)["lastTradeTimestamp"].str(), &tl);
    if (!date) return failed(P, QuoteError::BadResponse, "Nasdaq sent a price without a readable date.");
    q.price = *price;
    q.date = *date;
    q.timeLabel = tl;
    q.closed = !open;
    q.history.push_back({q.date, q.price});
    return q;
}

ProviderQuote parseNasdaqHistory(int status, const std::string& body) {
    const auto P = QuoteSource::Nasdaq;
    auto doc = json::parse(body);
    if (auto e = nasdaqStatus(doc, status)) return *e;
    ProviderQuote q;
    q.source = P;
    q.symbol = doc.root["data"]["symbol"].str();
    const auto& rows = doc.root["data"]["tradesTable"]["rows"];
    std::map<int, int64_t> byDate;
    for (size_t i = 0; i < rows.size(); ++i) {
        auto d = Date::parse(rows[i]["date"].str());
        auto p = moneyText(rows[i]["close"].str());
        if (d && d->valid() && p && *p > 0) byDate[d->ymd] = *p;
    }
    for (auto& [d, p] : byDate) q.history.push_back({Date(d), p});
    if (!q.history.empty()) {
        q.date = q.history.back().date;
        q.price = q.history.back().price;
    }
    return q;
}

// ---------------------------------------------------------------- jobs and fetching

std::vector<QuoteJob> quoteJobs(const Ledger& l, Date today, Id only) {
    std::vector<QuoteJob> out;
    QuotePrefs prefs = quotePrefs(l);
    for (auto& s : securities(l)) {
        if (only != kNoId && s.id != only) continue;
        QuoteSettings q = quoteSettings(l, s.id);
        if (!q.enabled && only == kNoId) continue;
        QuoteJob j;
        j.securityId = s.id;
        j.ticker = s.symbol;
        j.symbol = effectiveQuoteSymbol(s, q);
        j.type = s.type;
        j.today = today;
        if (q.source == QuoteSource::Auto) j.order = prefs.order;
        else j.order = {q.source};
        if (prefs.backfill) {
            Date floor = today.addDays(-std::max(1, prefs.backfillDays));
            auto st = l.db().prepare("SELECT MAX(date) FROM prices WHERE security_id=?");
            st.bind(1, s.id);
            Date last;
            if (st.step() && !st.isNull(0)) last = Date(st.i32(0));
            j.since = last.valid() ? std::max(last.addDays(1), floor) : floor;
            if (j.since > today) j.since = today;
        }
        out.push_back(std::move(j));
    }
    return out;
}

namespace {

ProviderQuote fetchYahoo(const QuoteJob& job, const std::string& sym, const HttpGet& get, const QuoteEndpoints& ep) {
    Date from = (job.since.valid() ? std::min(job.since, job.today) : job.today).addDays(-10);
    int64_t p1 = unixDays(from) * 86400, p2 = unixDays(job.today.addDays(2)) * 86400;
    std::string url = ep.yahoo + "/v8/finance/chart/" + urlEncode(sym) + "?period1=" + std::to_string(p1) + "&period2=" + std::to_string(p2) +
                      "&interval=1d&includePrePost=false";
    HttpResult r = get(url);
    if (auto e = classifyHttp(QuoteSource::Yahoo, r, sym)) return *e;
    return parseYahooChart(r.status, r.body);
}

ProviderQuote fetchNasdaq(const QuoteJob& job, const std::string& sym, const HttpGet& get, const QuoteEndpoints& ep,
                          const std::atomic<bool>* cancel) {
    ProviderQuote info;
    std::string cls;
    for (auto& c : nasdaqAssetClasses(job.type)) {
        if (cancel && cancel->load()) return failed(QuoteSource::Nasdaq, QuoteError::Cancelled, "Stopped.");
        HttpResult r = get(ep.nasdaq + "/api/quote/" + urlEncode(sym) + "/info?assetclass=" + c);
        if (auto e = classifyHttp(QuoteSource::Nasdaq, r, sym)) return *e;
        info = parseNasdaqInfo(r.status, r.body);
        if (info.error != QuoteError::UnknownSymbol) {
            cls = c;
            break;
        }
    }
    if (!info.ok()) return info;
    // daily closes since the back-fill start (and the days before the quote, for the day change)
    Date from = std::min(job.since.valid() ? job.since : info.date, info.date.addDays(-10));
    HttpResult r = get(ep.nasdaq + "/api/quote/" + urlEncode(sym) + "/historical?assetclass=" + cls + "&fromdate=" + isoDash(from) +
                       "&todate=" + isoDash(std::max(info.date, job.today)) + "&limit=9999");
    if (auto e = classifyHttp(QuoteSource::Nasdaq, r, sym)) {
        // the quote itself is good; history is a bonus unless the network is gone
        if (e->error == QuoteError::Cancelled) return *e;
        return info;
    }
    ProviderQuote h = parseNasdaqHistory(r.status, r.body);
    if (h.ok()) {
        std::map<int, int64_t> byDate;
        for (auto& b : h.history) byDate[b.date.ymd] = b.price;
        // the official close of the quote's day beats the quote page once the market has closed
        // (Nasdaq's fund pages can show the previous NAV under today's date)
        auto same = byDate.find(info.date.ymd);
        if (same != byDate.end() && info.closed) info.price = same->second;
        else byDate[info.date.ymd] = info.price;
        info.history.clear();
        for (auto& [d, p] : byDate)
            if (d <= info.date.ymd) info.history.push_back({Date(d), p});
    }
    return info;
}

bool transportError(QuoteError e) { return e == QuoteError::Network || e == QuoteError::Timeout || e == QuoteError::RateLimited; }

std::string shortWhy(const ProviderQuote& q) {
    switch (q.error) {
        case QuoteError::UnknownSymbol: return "unknown symbol";
        case QuoteError::Network: return "can't connect";
        case QuoteError::Timeout: return "timed out";
        case QuoteError::RateLimited: return "rate limited";
        case QuoteError::NotSupported: return "US listings only";
        case QuoteError::Server: return "server error";
        case QuoteError::BadResponse: return "unreadable answer";
        case QuoteError::Cancelled: return "stopped";
        default: return "ok";
    }
}

}  // namespace

QuoteResult fetchQuote(const QuoteJob& job, const HttpGet& get, const QuoteEndpoints& ep, ProviderHealth* health,
                       const std::atomic<bool>* cancel) {
    QuoteResult res;
    res.job = job;
    std::vector<ProviderQuote> fails;
    for (auto p : job.order) {
        if (p == QuoteSource::Auto) continue;
        if (cancel && cancel->load()) {
            res.error = QuoteError::Cancelled;
            res.message = "Stopped before " + job.ticker + " was checked.";
            return res;
        }
        int pi = static_cast<int>(p);
        if (health && health->down[pi]) {
            ProviderQuote q = failed(p, health->why[pi], health->message[pi]);
            fails.push_back(q);
            res.notes.push_back(std::string(quoteSourceName(p)) + ": skipped (" + shortWhy(q) + " earlier in this update)");
            continue;
        }
        auto sym = providerSymbol(p, job.symbol);
        if (!sym) {
            ProviderQuote q = failed(p, QuoteError::NotSupported, std::string(quoteSourceName(p)) + " quotes US listings only.");
            fails.push_back(q);
            res.notes.push_back(std::string(quoteSourceName(p)) + ": " + shortWhy(q));
            continue;
        }
        ProviderQuote q = p == QuoteSource::Yahoo ? fetchYahoo(job, *sym, get, ep) : fetchNasdaq(job, *sym, get, ep, cancel);
        if (q.error == QuoteError::Cancelled || (cancel && cancel->load() && !q.ok())) {
            res.error = QuoteError::Cancelled;
            res.message = "Stopped before " + job.ticker + " was checked.";
            return res;
        }
        // an answer is used only when its price and date could be real: positive, within the import
        // ceiling, dated 1900..2200 and no later than tomorrow (a far-future date would pin the price)
        auto realBar = [&](Date d, int64_t price) {
            return d.plausible() && (!job.today.valid() || d <= job.today.addDays(1)) && price > 0 && price <= kMaxImportPrice;
        };
        auto clip = [](std::string& s) {
            if (s.size() > 200) s.resize(200);
        };
        clip(q.message);
        clip(q.name);
        clip(q.currency);
        clip(q.timeLabel);
        if (q.ok() && !realBar(q.date, q.price)) {
            q.error = QuoteError::BadResponse;
            q.message = std::string(quoteSourceName(p)) + " answered with a price or date no market has; it was not used.";
        }
        if (q.ok()) {
            q.history.erase(std::remove_if(q.history.begin(), q.history.end(), [&](const QuoteBar& b) { return !realBar(b.date, b.price); }),
                            q.history.end());
            res.error = QuoteError::None;
            res.source = p;
            res.name = q.name;
            res.currency = q.currency;
            res.date = q.date;
            res.price = q.price;
            res.timeLabel = q.timeLabel;
            res.closed = q.closed;
            res.history = q.history;
            for (auto it = res.history.rbegin(); it != res.history.rend(); ++it)
                if (it->date < res.date) { res.prevClose = it->price; break; }
            if (!fails.empty()) res.notes.push_back("used " + std::string(quoteSourceName(p)));
            return res;
        }
        if (health && transportError(q.error)) {
            health->down[pi] = true;
            health->why[pi] = q.error;
            health->message[pi] = q.message;
        }
        fails.push_back(q);
        res.notes.push_back(std::string(quoteSourceName(p)) + ": " + shortWhy(q));
    }
    // every provider failed: the clearest reason wins
    if (fails.empty()) {
        res.error = QuoteError::NotSupported;
        res.message = "No quote provider is set for " + job.ticker + ".";
        return res;
    }
    bool anyUnknown = false, allTransport = true;
    for (auto& f : fails) {
        if (f.error == QuoteError::UnknownSymbol) anyUnknown = true;
        if (!transportError(f.error)) allTransport = false;
    }
    std::string names;
    for (size_t i = 0; i < fails.size(); ++i)
        names += (i == 0 ? "" : i + 1 == fails.size() ? " or " : ", ") + std::string(quoteSourceName(fails[i].source));
    std::string sym = job.symbol + (job.symbol != upper(job.ticker) ? " (quote symbol for " + job.ticker + ")" : "");
    if (anyUnknown) {
        res.error = QuoteError::UnknownSymbol;
        bool others = false;
        for (auto& f : fails)
            if (f.error != QuoteError::UnknownSymbol && f.error != QuoteError::NotSupported) others = true;
        res.message = "No quote for " + sym + (others ? "" : " at " + names) +
                      ". Fix its quote symbol (e.g. VOD.L, RY.TO, BRK-B) or turn online quotes off for it.";
        if (others) {
            std::string why;
            for (auto& f : fails) why += (why.empty() ? "" : "; ") + std::string(quoteSourceName(f.source)) + ": " + shortWhy(f);
            res.message += " (" + why + ")";
        }
    } else if (allTransport) {
        res.error = fails.front().error;
        if (res.error == QuoteError::RateLimited) res.message = fails.front().message;
        else if (res.error == QuoteError::Timeout) res.message = names + " didn't answer in time. Nothing was changed; try again.";
        else {
            std::string detail;
            for (auto& f : fails) {
                size_t b = f.message.find('('), e = f.message.find(')');
                if (b != std::string::npos && e != std::string::npos && e > b) { detail = f.message.substr(b + 1, e - b - 1); break; }
            }
            res.message = "Couldn't connect to " + names + (detail.empty() ? "" : " (" + detail + ")") +
                          ". Check the internet connection; nothing was changed.";
        }
    } else {
        res.error = fails.front().error;
        res.message = fails.front().message;
        for (size_t i = 1; i < fails.size(); ++i) res.message += " " + fails[i].message;
    }
    return res;
}

// ---------------------------------------------------------------- applying

bool quoteResultsChangeBook(const std::vector<QuoteResult>& results) {
    for (auto& r : results)
        if (r.ok() || !(transportError(r.error) || r.error == QuoteError::Cancelled)) return true;
    return false;
}

std::vector<QuoteOutcome> applyQuotes(Ledger& l, const std::vector<QuoteResult>& results, int64_t fetchedAt) {
    std::vector<QuoteOutcome> out;
    // a run that reached no provider says nothing about any security: the book stays untouched
    const bool writes = quoteResultsChangeBook(results);
    bool anyOk = false;
    DbTxn tx(l.db());
    auto find = l.db().prepare("SELECT price,source FROM prices WHERE security_id=? AND date=?");
    auto ins = l.db().prepare("INSERT INTO prices(security_id,date,price,source,fetched) VALUES(?,?,?,?,?)");
    auto upd = l.db().prepare("UPDATE prices SET price=?,source=?,fetched=? WHERE security_id=? AND date=?");
    auto stat = l.db().prepare(
        "INSERT INTO quote_status(security_id,ok,error,message,source,date,price,prev_close,time_label,fetched,added) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(security_id) DO UPDATE SET ok=excluded.ok,error=excluded.error,"
        "message=excluded.message,source=excluded.source,date=excluded.date,price=excluded.price,prev_close=excluded.prev_close,"
        "time_label=excluded.time_label,fetched=excluded.fetched,added=excluded.added");
    for (auto& r : results) {
        auto sec = security(l, r.job.securityId);
        if (!sec) continue;  // deleted (or undone) while the update ran
        QuoteOutcome o;
        o.securityId = sec->id;
        o.symbol = sec->symbol;
        o.name = sec->name;
        o.error = r.error;
        o.message = r.message;
        o.source = r.source;
        o.date = r.date;
        o.price = r.price;
        o.prevClose = r.prevClose;
        o.timeLabel = r.timeLabel;
        if (auto lp = latestPrice(l, sec->id)) {
            o.prevPrice = lp->price;
            o.prevDate = lp->date;
            o.prevSource = lp->manual ? lp->source : "trade";
        }
        if (r.ok() && r.price > 0 && r.date.valid()) {
            anyOk = true;
            const std::string src = quoteSourceKey(r.source);
            for (auto& b : r.history) {
                if (b.date > r.date || b.price <= 0) continue;
                bool wanted = b.date == r.date || (r.job.since.valid() && b.date >= r.job.since);
                if (!wanted) continue;
                find.bindAll(sec->id, b.date.ymd);
                if (find.step()) {
                    int64_t have = find.i64(0);
                    std::string hs = find.str(1);
                    find.reset();
                    if (hs.empty()) {  // typed by hand: it stays
                        ++o.keptManual;
                        if (b.date == r.date) o.latestKept = true;
                        continue;
                    }
                    if (have != b.price || hs != src) {
                        upd.bindAll(b.price, src, fetchedAt, sec->id, b.date.ymd);
                        upd.run();
                        ++o.updated;
                    }
                } else {
                    find.reset();
                    ins.bindAll(sec->id, b.date.ymd, b.price, src, fetchedAt);
                    ins.run();
                    ++o.added;
                }
            }
        }
        if (auto lp = latestPrice(l, sec->id)) {
            o.bookPrice = lp->price;
            o.bookDate = lp->date;
            o.bookSource = lp->manual ? lp->source : "trade";
        }
        if (writes && !transportError(o.error) && o.error != QuoteError::Cancelled) {
            stat.bindAll(sec->id, o.ok() ? 1 : 0, static_cast<int>(o.error), o.message, std::string(quoteSourceKey(o.source)), o.date.ymd,
                         o.price, o.prevClose, o.timeLabel, fetchedAt, o.added);
            stat.run();
        }
        out.push_back(std::move(o));
    }
    if (anyOk) l.setMeta("quotes_last_update", std::to_string(fetchedAt));
    tx.commit();
    if (writes) l.touch();
    return out;
}

std::optional<QuoteStatus> quoteStatus(const Ledger& l, Id id) {
    auto st = l.db().prepare(
        "SELECT ok,error,message,source,date,price,prev_close,time_label,fetched,added FROM quote_status WHERE security_id=?");
    st.bind(1, id);
    if (!st.step()) return std::nullopt;
    QuoteStatus s;
    s.securityId = id;
    s.ok = st.i64(0) != 0;
    s.error = static_cast<QuoteError>(st.i32(1));
    s.message = st.str(2);
    s.source = st.str(3);
    s.date = Date(st.i32(4));
    s.price = st.i64(5);
    s.prevClose = st.i64(6);
    s.timeLabel = st.str(7);
    s.fetchedAt = st.i64(8);
    s.added = st.i32(9);
    return s;
}

int64_t lastQuoteUpdate(const Ledger& l) {
    std::string v = l.meta("quotes_last_update");
    return v.empty() ? 0 : std::strtoll(v.c_str(), nullptr, 10);
}

}  // namespace tf
