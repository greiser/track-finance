#include "CsvImport.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "ImportLimits.h"

namespace tf::csv {

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a])) ++a;
    while (b > a && isSpace(s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

std::string lowerAscii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upperAscii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// Next code point of UTF-8 text (an invalid byte comes back as itself).
uint32_t nextCp(std::string_view s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n <= 0 || i + n >= s.size()) {
        ++i;
        return c;
    }
    uint32_t cp = c & (0x3F >> n);
    for (int k = 1; k <= n; ++k) {
        unsigned char d = static_cast<unsigned char>(s[i + k]);
        if ((d & 0xC0) != 0x80) {
            ++i;
            return c;
        }
        cp = (cp << 6) | (d & 0x3F);
    }
    i += n + 1;
    return cp;
}

// Lower-case ASCII with accents folded ("Debit" with an e acute -> "debit", "Empfaenger" with an a umlaut -> "empfanger").
std::string fold(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = nextCp(s, i);
        if (cp < 0x80) {
            out += static_cast<char>(std::tolower(static_cast<int>(cp)));
            continue;
        }
        static const char* lat = "aaaaaaaceeeeiiiidnooooo/ouuuuyps";  // U+00E0..U+00FF
        if (cp == 0xDF) out += "ss";
        else if (cp == 0xE6 || cp == 0xC6) out += "ae";
        else if (cp == 0x153 || cp == 0x152) out += "oe";
        else if (cp >= 0xC0 && cp <= 0xDE) out += lat[cp - 0xC0];
        else if (cp >= 0xE0 && cp <= 0xFF) out += lat[cp - 0xE0];
        else if (cp == 0xA0 || cp == 0x202F) out += ' ';
    }
    return out;
}

// Header text reduced to words: "Check or Slip #" -> "check or slip #", "Trans. Date" -> "trans date".
std::string normHeader(std::string_view s) {
    std::string f = fold(s), out;
    bool space = false;
    for (char c : f) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '#' || c == '/') {
            if (space && !out.empty()) out += ' ';
            out += c;
            space = false;
        } else {
            space = true;
        }
    }
    return out;
}

std::string collapseSpaces(std::string_view s) {
    std::string out;
    bool sp = false;
    for (char c : s) {
        if (isSpace(c)) { sp = true; continue; }
        if (sp && !out.empty()) out += ' ';
        out += c;
        sp = false;
    }
    return out;
}

uint64_t fnv1a(std::string_view s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

bool isBlank(std::string_view s) {
    for (char c : s)
        if (!isSpace(c)) return false;
    return true;
}

}  // namespace

// ---------------------------------------------------------------- text

const char* encodingLabel(Encoding e) {
    switch (e) {
        case Encoding::Utf8: return "UTF-8";
        case Encoding::Utf8Bom: return "UTF-8 (BOM)";
        case Encoding::Utf16LE: return "UTF-16 LE";
        case Encoding::Utf16BE: return "UTF-16 BE";
        case Encoding::Windows1252: return "Windows-1252";
    }
    return "?";
}

static bool validUtf8(std::string_view b) {
    size_t i = 0;
    while (i < b.size()) {
        unsigned char c = static_cast<unsigned char>(b[i]);
        int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 && c <= 0xF4 ? 3 : -1;
        if (n < 0 || (n == 1 && c < 0xC2)) return false;
        if (i + n >= b.size() && n > 0) return false;
        for (int k = 1; k <= n; ++k)
            if ((static_cast<unsigned char>(b[i + k]) & 0xC0) != 0x80) return false;
        // overlong (E0 80..9F, F0 80..8F), surrogates (ED A0..BF), past U+10FFFF (F4 90..)
        const unsigned char c1 = n > 0 ? static_cast<unsigned char>(b[i + 1]) : 0;
        if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 >= 0xA0) || (c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 >= 0x90)) return false;
        i += n + 1;
    }
    return true;
}

std::string cleanText(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size() || !validUtf8(s.substr(i, n))) {
            appendUtf8(out, 0xFFFD);
            ++i;
            continue;
        }
        uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        const bool control = (cp < 0x20 && cp != '\t' && cp != '\r' && cp != '\n') || (cp >= 0x7F && cp <= 0x9F);
        const bool invisible = cp == 0x061C || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
                               (cp >= 0x2060 && cp <= 0x2064) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF;
        if (cp == 0x2028 || cp == 0x2029) out += ' ';
        else if (!control && !invisible) out.append(s, i, n);
        i += n;
    }
    return out;
}

std::string ofxText(std::string_view raw) {
    // the header (OFX 1: "CHARSET:1252"; OFX 2: the XML declaration's encoding)
    std::string head(raw.substr(0, std::min<size_t>(raw.size(), 1024)));
    for (auto& ch : head) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    const size_t cs = head.find("CHARSET:");
    const bool header1252 = (cs != std::string::npos && head.compare(cs + 8, 4, "1252") == 0) ||
                            (cs != std::string::npos && head.compare(cs + 8, 8, "ISO-8859") == 0) ||
                            head.find("ENCODING=\"WINDOWS-1252\"") != std::string::npos ||
                            head.find("ENCODING=\"ISO-8859") != std::string::npos;
    Encoding e = detectEncoding(raw);
    if (header1252 && (e == Encoding::Utf8)) e = Encoding::Windows1252;
    return cleanText(decode(raw, e));
}

Encoding detectEncoding(std::string_view b) {
    if (b.size() >= 3 && static_cast<unsigned char>(b[0]) == 0xEF && static_cast<unsigned char>(b[1]) == 0xBB &&
        static_cast<unsigned char>(b[2]) == 0xBF)
        return Encoding::Utf8Bom;
    if (b.size() >= 2 && static_cast<unsigned char>(b[0]) == 0xFF && static_cast<unsigned char>(b[1]) == 0xFE) return Encoding::Utf16LE;
    if (b.size() >= 2 && static_cast<unsigned char>(b[0]) == 0xFE && static_cast<unsigned char>(b[1]) == 0xFF) return Encoding::Utf16BE;
    return validUtf8(b) ? Encoding::Utf8 : Encoding::Windows1252;
}

std::string decode(std::string_view b, Encoding e) {
    std::string out;
    switch (e) {
        case Encoding::Utf8:
            if (b.size() >= 3 && static_cast<unsigned char>(b[0]) == 0xEF && static_cast<unsigned char>(b[1]) == 0xBB &&
                static_cast<unsigned char>(b[2]) == 0xBF)
                b.remove_prefix(3);
            return std::string(b);
        case Encoding::Utf8Bom:
            if (b.size() >= 3 && static_cast<unsigned char>(b[0]) == 0xEF) b.remove_prefix(3);
            return std::string(b);
        case Encoding::Utf16LE:
        case Encoding::Utf16BE: {
            bool le = e == Encoding::Utf16LE;
            size_t i = 0;
            if (b.size() >= 2) {
                unsigned char x = static_cast<unsigned char>(b[0]), y = static_cast<unsigned char>(b[1]);
                if ((x == 0xFF && y == 0xFE) || (x == 0xFE && y == 0xFF)) i = 2;
            }
            auto unit = [&](size_t k) -> uint32_t {
                unsigned char x = static_cast<unsigned char>(b[k]), y = static_cast<unsigned char>(b[k + 1]);
                return le ? (x | (y << 8)) : ((x << 8) | y);
            };
            for (; i + 1 < b.size(); i += 2) {
                uint32_t u = unit(i);
                if (u >= 0xD800 && u <= 0xDBFF && i + 3 < b.size()) {
                    uint32_t v = unit(i + 2);
                    if (v >= 0xDC00 && v <= 0xDFFF) {
                        appendUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00));
                        i += 2;
                        continue;
                    }
                }
                appendUtf8(out, u >= 0xD800 && u <= 0xDFFF ? 0xFFFDu : u);
            }
            return out;
        }
        case Encoding::Windows1252: {
            static const uint16_t hi[32] = {0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                             0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                             0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
            for (unsigned char c : b) {
                if (c < 0x80) out += static_cast<char>(c);
                else if (c < 0xA0) appendUtf8(out, hi[c - 0x80]);
                else appendUtf8(out, c);
            }
            return out;
        }
    }
    return std::string(b);
}

std::vector<Record> parseRecords(std::string_view text, char delim, char quote) {
    std::vector<Record> out;
    Record cur;
    std::string field;
    bool inQuotes = false, quoted = false, afterQuote = false;
    int line = 1, start = 1;
    size_t recordAt = 0;  // where the current record starts: a record (with its quoted line breaks) is one line's worth at most
    // a file from outside: columns, record length and records are bounded (ImportLimits.h), checked
    // before anything grows past them
    auto endField = [&] {
        checkImportCount(cur.fields.size() + 1, kMaxImportColumns, "columns in one row");
        cur.fields.push_back(quoted ? field : trim(field));
        field.clear();
        quoted = afterQuote = false;
    };
    auto endRecord = [&] {
        endField();
        bool blank = true;
        for (auto& f : cur.fields)
            if (!isBlank(f)) blank = false;
        if (!blank) {
            checkImportRecordCount(out.size() + 1);
            cur.line = start;
            out.push_back(std::move(cur));
        }
        cur = Record();
    };
    const size_t n = text.size();
    for (size_t i = 0; i < n; ++i) {
        char c = text[i];
        if (i - recordAt > kMaxImportLineBytes) checkImportLine(i - recordAt, static_cast<size_t>(start));
        if (inQuotes) {
            if (c == quote) {
                if (i + 1 < n && text[i + 1] == quote) {
                    field += quote;
                    ++i;
                } else {
                    inQuotes = false;
                    afterQuote = true;
                }
            } else if (c == '\r' || c == '\n') {
                if (c == '\r' && i + 1 < n && text[i + 1] == '\n') ++i;
                ++line;
                field += '\n';
            } else {
                field += c;
            }
            continue;
        }
        if (c == delim) {
            endField();
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < n && text[i + 1] == '\n') ++i;
            endRecord();
            ++line;
            start = line;
            recordAt = i + 1;
        } else if (c == quote && !quoted && isBlank(field)) {
            inQuotes = true;
            quoted = true;
            field.clear();
        } else if (afterQuote) {
            if (!isSpace(c)) field += c;  // stray text after a closing quote: keep it
        } else {
            field += c;
        }
    }
    if (!field.empty() || !cur.fields.empty() || quoted) endRecord();
    return out;
}

namespace {
int trimmedCount(const Record& r) {
    int n = static_cast<int>(r.fields.size());
    while (n > 0 && isBlank(r.fields[n - 1])) --n;
    return n;
}
}  // namespace

char detectDelimiter(std::string_view text) {
    std::string_view head = text.substr(0, std::min<size_t>(text.size(), 64 * 1024));
    char best = ',';
    double bestScore = -1;
    for (char d : {',', ';', '\t', '|'}) {
        auto recs = parseRecords(head, d, '"');
        if (recs.size() > 60) recs.resize(60);
        std::map<int, int> freq;
        for (auto& r : recs) ++freq[static_cast<int>(r.fields.size())];
        int mode = 0, modeN = 0;
        for (auto& [k, v] : freq)
            if (k >= 2 && (v > modeN || (v == modeN && k > mode))) { mode = k; modeN = v; }
        if (mode < 2) continue;
        // rows with the table's width (a header without the trailing comma counts too)
        int consistent = 0;
        for (auto& r : recs) {
            int k = static_cast<int>(r.fields.size());
            if (k >= std::max(2, mode - 1) && k <= mode + 1) ++consistent;
        }
        double score = consistent * (1.0 + 0.25 * std::min(mode, 12));
        if (score > bestScore) { bestScore = score; best = d; }
    }
    return best;
}

char detectQuote(std::string_view text, char delim) {
    int dq = 0, sq = 0;
    bool atStart = true;
    size_t n = std::min<size_t>(text.size(), 64 * 1024);
    for (size_t i = 0; i < n; ++i) {
        char c = text[i];
        if (atStart && c == '"') ++dq;
        if (atStart && c == '\'') ++sq;
        atStart = c == delim || c == '\n' || c == '\r' || (atStart && c == ' ');
    }
    return sq > dq * 2 && sq >= 4 ? '\'' : '"';
}

// ---------------------------------------------------------------- dates

const char* dateOrderLabel(DateOrder o) {
    switch (o) {
        case DateOrder::MDY: return "Month Day Year";
        case DateOrder::DMY: return "Day Month Year";
        case DateOrder::YMD: return "Year Month Day";
    }
    return "?";
}

namespace {
int monthFromWord(const std::string& w) {  // folded, lower-case
    static const std::pair<const char*, int> names[] = {
        {"janv", 1}, {"jan", 1}, {"ene", 1}, {"gen", 1}, {"feb", 2}, {"fev", 2}, {"mar", 3}, {"mrt", 3}, {"mae", 3},
        {"apr", 4},  {"avr", 4}, {"abr", 4}, {"may", 5}, {"mai", 5}, {"mei", 5}, {"mag", 5}, {"juin", 6}, {"jun", 6},
        {"giu", 6},  {"juil", 7}, {"jul", 7}, {"lug", 7}, {"aug", 8}, {"aou", 8}, {"ago", 8}, {"sep", 9}, {"set", 9},
        {"oct", 10}, {"okt", 10}, {"ott", 10}, {"nov", 11}, {"dec", 12}, {"dez", 12}, {"dic", 12}};
    if (w.size() < 3) return 0;
    for (auto& [n, m] : names) {
        size_t k = std::strlen(n);
        if (w.size() >= k && w.compare(0, k, n) == 0) {
            // "juin" vs "juil", "mar"(ch) vs "mardi": accept the full word only when it is a month
            if (k == 3 && w.size() > 3) {
                static const char* full[] = {"january", "january", "february", "february", "march", "march", "april", "april",
                                             "august", "august", "september", "september", "october", "october", "november",
                                             "november", "december", "december", "june", "july", "januar", "februar", "marz",
                                             "maerz", "juni", "juli", "oktober", "dezember", "sept", "enero", "febrero",
                                             "marzo", "abril", "mayo", "junio", "julio", "agosto", "septiembre", "octubre",
                                             "noviembre", "diciembre", "gennaio", "febbraio", "aprile", "maggio", "giugno",
                                             "luglio", "settembre", "ottobre", "dicembre", "maart", "mei", "augustus",
                                             "mars", "avril", "fevrier", "aout", "novembre", "decembre", "janvier", "juillet",
                                             "septembre", "octobre"};
                bool ok = false;
                for (auto* f : full)
                    if (w == f) ok = true;
                if (!ok && w.back() == '.') ok = true;
                if (!ok) continue;
            }
            return m;
        }
    }
    return 0;
}
bool isWeekday(const std::string& w) {
    static const char* d[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun", "monday", "tuesday", "wednesday", "thursday",
                              "friday", "saturday", "sunday", "mo", "di", "mi", "do", "fr", "sa", "so"};
    for (auto* x : d)
        if (w == x) return true;
    return false;
}

struct DateTokens {
    std::vector<std::string> nums;
    int month = 0;          // from a month name
    int wordPos = -1;       // index among all date tokens where the month name was
    std::vector<char> seps; // separators between tokens
    bool ok = false;
};

DateTokens tokenizeDate(std::string_view in) {
    DateTokens t;
    std::string s = trim(in);
    if (s.empty() || s.size() > 40) return t;
    // drop a time of day: "... 13:45[:00] [AM]" or ISO "...T13:45"
    if (size_t colon = s.find(':'); colon != std::string::npos) {
        size_t cut = std::string::npos;
        for (size_t k = colon; k-- > 0;) {
            if (s[k] == ' ' || s[k] == 'T') { cut = k; break; }
        }
        if (cut == std::string::npos || cut == 0) return t;
        s = trim(s.substr(0, cut));
    }
    std::string f = fold(s);
    int tokens = 0;
    char pendingSep = 0;
    for (size_t i = 0; i < f.size();) {
        char c = f[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t j = i;
            while (j < f.size() && std::isdigit(static_cast<unsigned char>(f[j]))) ++j;
            if (tokens > 0) t.seps.push_back(pendingSep);
            t.nums.push_back(f.substr(i, j - i));
            ++tokens;
            pendingSep = 0;
            i = j;
            // ordinal suffix ("5th")
            if (i + 1 < f.size() + 1) {
                std::string suf = f.substr(i, 2);
                if (suf == "st" || suf == "nd" || suf == "rd" || suf == "th") i += 2;
            }
        } else if (std::isalpha(static_cast<unsigned char>(c))) {
            size_t j = i;
            while (j < f.size() && std::isalpha(static_cast<unsigned char>(f[j]))) ++j;
            std::string w = f.substr(i, j - i);
            if (j < f.size() && f[j] == '.') { w += '.'; }
            std::string bare = w.back() == '.' ? w.substr(0, w.size() - 1) : w;
            int m = monthFromWord(w);
            if (!m) m = monthFromWord(bare);
            if (m && !t.month) {
                if (tokens > 0) t.seps.push_back(pendingSep);
                t.month = m;
                t.wordPos = tokens++;
                pendingSep = 0;
            } else if (tokens == 0 && isWeekday(bare)) {
                // leading weekday: ignore
            } else if (bare == "am" || bare == "pm") {
                // stray meridiem
            } else {
                return t;
            }
            i = j;
        } else if (c == '/' || c == '-' || c == '.' || c == ' ' || c == ',' || c == '\'') {
            if (c != ' ' || !pendingSep) pendingSep = (c == ' ' && pendingSep) ? pendingSep : c;
            ++i;
        } else {
            return t;
        }
    }
    t.ok = true;
    return t;
}

int yearOf(const std::string& tok) {
    if (tok.size() == 4) {
        int y = std::stoi(tok);
        return (y >= 1900 && y <= 2199) ? y : 0;
    }
    if (tok.size() == 2) {
        int y = std::stoi(tok);
        return y < 70 ? 2000 + y : 1900 + y;
    }
    return 0;
}

std::optional<Date> makeDate(int y, int m, int d) {
    if (y <= 0 || m < 1 || m > 12 || d < 1 || d > Date::daysInMonth(y, m)) return std::nullopt;
    return Date::fromYMD(y, m, d);
}
int small(const std::string& tok) { return tok.size() >= 1 && tok.size() <= 2 ? std::stoi(tok) : -1; }
}  // namespace

std::optional<Date> parseDate(std::string_view s, DateOrder o) {
    DateTokens t = tokenizeDate(s);
    if (!t.ok) return std::nullopt;
    if (t.month) {
        if (t.nums.size() != 2) return std::nullopt;
        const auto &a = t.nums[0], &b = t.nums[1];
        if (a.size() == 4) return makeDate(yearOf(a), t.month, small(b));          // 2026 Jan 05
        if (b.size() == 4) return makeDate(yearOf(b), t.month, small(a));          // 05-Jan-2026, Jan 5, 2026
        if (o == DateOrder::YMD) return makeDate(yearOf(a), t.month, small(b));     // 26-Jan-05
        return makeDate(yearOf(b), t.month, small(a));                              // 05-Jan-26
    }
    if (t.nums.size() == 1) {
        const auto& x = t.nums[0];
        if (x.size() == 8) {
            int a = std::stoi(x.substr(0, 4)), b = std::stoi(x.substr(4, 2)), c = std::stoi(x.substr(6, 2));
            if (o == DateOrder::YMD || (a >= 1900 && a <= 2199)) return makeDate(a, b, c);
            int p = std::stoi(x.substr(0, 2)), q = std::stoi(x.substr(2, 2)), y = std::stoi(x.substr(4, 4));
            return o == DateOrder::DMY ? makeDate(y, q, p) : makeDate(y, p, q);
        }
        if (x.size() == 6) {
            int p = std::stoi(x.substr(0, 2)), q = std::stoi(x.substr(2, 2)), r = std::stoi(x.substr(4, 2));
            int yy = [](int v) { return v < 70 ? 2000 + v : 1900 + v; }(o == DateOrder::YMD ? p : r);
            if (o == DateOrder::YMD) return makeDate(yy, q, r);
            if (o == DateOrder::DMY) return makeDate(yy, q, p);
            return makeDate(yy, p, q);
        }
        return std::nullopt;
    }
    if (t.nums.size() != 3) return std::nullopt;
    const auto &a = t.nums[0], &b = t.nums[1], &c = t.nums[2];
    if (a.size() == 4) return makeDate(yearOf(a), small(b), small(c));  // ISO, whatever the order says
    if (a.size() > 2 || b.size() > 2) return std::nullopt;
    switch (o) {
        case DateOrder::MDY: return makeDate(yearOf(c), small(a), small(b));
        case DateOrder::DMY: return makeDate(yearOf(c), small(b), small(a));
        case DateOrder::YMD: return makeDate(yearOf(a), small(b), small(c));
    }
    return std::nullopt;
}

std::string datePattern(const std::vector<std::string>& samples, DateOrder o) {
    // widths seen across samples: 2 when any value is zero padded
    bool dayPad = false, monPad = false, yy = false, any = false;
    DateTokens first;
    for (auto& s : samples) {
        if (isBlank(s)) continue;
        if (!parseDate(s, o)) continue;
        DateTokens t = tokenizeDate(s);
        if (!any) first = t;
        any = true;
        if (t.month) continue;
        if (t.nums.size() != 3) continue;
        int di = 1, mi = 0, yi = 2;
        if (t.nums[0].size() == 4 || o == DateOrder::YMD) { yi = 0; mi = 1; di = 2; }
        else if (o == DateOrder::DMY) { di = 0; mi = 1; }
        if (t.nums[di].size() == 2) dayPad = true;
        if (t.nums[mi].size() == 2) monPad = true;
        if (t.nums[yi].size() == 2) yy = true;
    }
    if (!any) return "";
    std::string D = dayPad ? "DD" : "D", M = monPad ? "MM" : "M", Y = yy ? "YY" : "YYYY";
    auto sep = [&](size_t i) -> std::string {
        if (i >= first.seps.size() || !first.seps[i]) return "";
        char c = first.seps[i];
        if (c == ',') return ", ";
        return std::string(1, c);
    };
    if (first.month) {
        bool y4 = false;
        for (auto& n : first.nums) y4 = y4 || n.size() == 4;
        std::vector<std::string> parts;
        int ni = 0;
        for (int k = 0; k < 3 && ni <= static_cast<int>(first.nums.size()); ++k) {
            if (k == first.wordPos) { parts.push_back("Mon"); continue; }
            if (ni >= static_cast<int>(first.nums.size())) break;
            const auto& n = first.nums[ni];
            if (n.size() == 4) parts.push_back("YYYY");
            else if (!y4 && ni == (o == DateOrder::YMD ? 0 : 1)) parts.push_back("YY");
            else parts.push_back(n.size() == 2 ? "DD" : "D");
            ++ni;
        }
        while (parts.size() < 3) parts.push_back("");
        return parts[0] + sep(0) + parts[1] + sep(1) + parts[2];
    }
    if (first.nums.size() == 1) return first.nums[0].size() == 8 ? (o == DateOrder::DMY ? "DDMMYYYY" : o == DateOrder::MDY && first.nums[0].substr(0, 2) != "20" ? "MMDDYYYY" : "YYYYMMDD") : "YYMMDD";
    std::string p0, p1, p2;
    if (first.nums[0].size() == 4 || o == DateOrder::YMD) { p0 = Y; p1 = M; p2 = D; }
    else if (o == DateOrder::DMY) { p0 = D; p1 = M; p2 = Y; }
    else { p0 = M; p1 = D; p2 = Y; }
    return p0 + sep(0) + p1 + sep(1) + p2;
}

DateGuess detectDateOrder(const std::vector<std::string>& values) {
    DateGuess g;
    std::vector<std::string> vals;
    for (auto& v : values)
        if (!isBlank(v)) vals.push_back(v);
    g.total = static_cast<int>(vals.size());
    const DateOrder orders[3] = {DateOrder::MDY, DateOrder::DMY, DateOrder::YMD};
    int parsed[3] = {0, 0, 0};
    std::vector<std::optional<Date>> res[3];
    for (int k = 0; k < 3; ++k) {
        for (auto& v : vals) {
            auto d = parseDate(v, orders[k]);
            res[k].push_back(d);
            parsed[k] += d.has_value();
        }
    }
    int best = std::max({parsed[0], parsed[1], parsed[2]});
    std::vector<int> full;
    for (int k = 0; k < 3; ++k)
        if (parsed[k] == best) full.push_back(k);
    g.parsed = best;
    if (full.size() == 1) {
        g.order = orders[full[0]];
        return g;
    }
    // several orders read every value: do they disagree on any date?
    auto same = [&](int a, int b) {
        for (size_t i = 0; i < vals.size(); ++i)
            if (res[a][i] != res[b][i]) return false;
        return true;
    };
    std::vector<int> distinct;
    for (int k : full) {
        bool dup = false;
        for (int d : distinct)
            if (same(k, d)) dup = true;
        if (!dup) distinct.push_back(k);
    }
    // prefer by separator habit: dots are European (DMY); slashes and dashes default to US (MDY)
    bool dots = false;
    for (auto& v : vals)
        if (v.find('.') != std::string::npos) dots = true;
    auto pref = [&](int k) {
        if (orders[k] == DateOrder::YMD) return 0;
        if (dots) return orders[k] == DateOrder::DMY ? 2 : 1;
        return orders[k] == DateOrder::MDY ? 2 : 1;
    };
    // bank files are sorted by date: the reading that keeps them in order wins
    auto sortedness = [&](int k) {
        int up = 0, down = 0;
        for (size_t i = 1; i < vals.size(); ++i) {
            if (!res[k][i] || !res[k][i - 1]) continue;
            if (*res[k][i] > *res[k][i - 1]) ++up;
            else if (*res[k][i] < *res[k][i - 1]) ++down;
        }
        return -std::min(up, down);  // fewer reversals is better
    };
    int pick = full[0];
    for (int k : full) {
        auto key = [&](int x) { return std::make_pair(sortedness(x), pref(x)); };
        if (key(k) > key(pick)) pick = k;
    }
    g.order = orders[pick];
    g.ambiguous = distinct.size() > 1;
    return g;
}

// ---------------------------------------------------------------- amounts

const char* numberStyleLabel(NumberStyle s) { return s == NumberStyle::DotDecimal ? "1,234.56" : "1.234,56"; }

namespace {
// Removes currency marks and normalizes minus signs; returns the bare text and the sign.
bool stripAmount(std::string_view in, std::string& body, bool& neg) {
    std::string s;
    for (size_t i = 0; i < in.size();) {
        size_t at = i;
        uint32_t cp = nextCp(in, i);
        if (cp == 0x2212 || cp == 0x2013) s += '-';
        else if (cp == 0xA0 || cp == 0x202F || cp == 0x2009) s += ' ';
        else if (cp == 0x20AC || cp == 0xA3 || cp == 0xA5 || cp == 0x24) s += ' ';  // euro, pound, yen, dollar
        else if (cp < 0x80) s += static_cast<char>(cp);
        else { (void)at; return false; }
    }
    s = trim(s);
    neg = false;
    std::string u = upperAscii(s);
    // CR / DR suffix (or prefix)
    auto stripWord = [&](const char* w, bool isNeg) {
        size_t k = std::strlen(w);
        if (u.size() > k && u.compare(u.size() - k, k, w) == 0) {
            s = trim(s.substr(0, s.size() - k));
            u = upperAscii(s);
            if (isNeg) neg = !neg;
            return true;
        }
        return false;
    };
    if (!stripWord("CR", false)) stripWord("DR", true);
    // currency codes
    for (const char* code : {"USD", "EUR", "GBP", "CAD", "AUD", "CHF", "NZD", "SEK", "NOK", "DKK", "JPY"}) {
        if (u.size() > 3 && u.compare(0, 3, code) == 0) { s = trim(s.substr(3)); u = upperAscii(s); }
        if (u.size() > 3 && u.compare(u.size() - 3, 3, code) == 0) { s = trim(s.substr(0, s.size() - 3)); u = upperAscii(s); }
    }
    for (int round = 0; round < 3; ++round) {
        s = trim(s);
        if (s.size() >= 2 && s.front() == '(' && s.back() == ')') { neg = !neg; s = s.substr(1, s.size() - 2); continue; }
        if (!s.empty() && (s.front() == '-' || s.front() == '+')) { if (s.front() == '-') neg = !neg; s = s.substr(1); continue; }
        if (!s.empty() && (s.back() == '-' || s.back() == '+')) { if (s.back() == '-') neg = !neg; s.pop_back(); continue; }
    }
    body = trim(s);
    return !body.empty();
}

// A number in the file's style as plain digits with a '.' decimal point ("1.234,5678" ->
// "1234.5678"), and its sign; nullopt when it is not a number in that style.
std::optional<std::pair<std::string, bool>> plainNumber(std::string_view in, NumberStyle style) {
    std::string body;
    bool neg = false;
    if (!stripAmount(in, body, neg)) return std::nullopt;
    const char dec = style == NumberStyle::DotDecimal ? '.' : ',';
    const char grp = style == NumberStyle::DotDecimal ? ',' : '.';
    std::string digits;
    bool seenDec = false, anyDigit = false;
    int sinceGroup = -1;  // digits since the last group separator (-1: none yet)
    for (size_t i = 0; i < body.size(); ++i) {
        char c = body[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            digits += c;
            anyDigit = true;
            if (sinceGroup >= 0) ++sinceGroup;
        } else if (c == dec) {
            if (seenDec) return std::nullopt;
            if (sinceGroup >= 0 && sinceGroup != 3) return std::nullopt;
            seenDec = true;
            sinceGroup = -1;
            digits += '.';
        } else if (c == grp || c == '\'' || c == ' ') {
            if (seenDec || !anyDigit) return std::nullopt;
            if (sinceGroup >= 0 && sinceGroup != 3) return std::nullopt;
            sinceGroup = 0;
        } else {
            return std::nullopt;
        }
    }
    if (!anyDigit || (sinceGroup >= 0 && sinceGroup != 3)) return std::nullopt;
    return std::make_pair(digits, neg);
}

// A share quantity or a price in the file's style, through the import bounds (signed).
ImportFixed fixedIn(std::string_view in, NumberStyle style, bool price) {
    auto n = plainNumber(in, style);
    if (!n) return {ImportValue::Unreadable, 0};
    std::string t = (n->second ? "-" : "") + n->first;
    return price ? importPrice(t) : importQty(t);
}
}  // namespace

std::optional<Money> parseAmount(std::string_view in, NumberStyle style) {
    auto n = plainNumber(in, style);
    if (!n) return std::nullopt;
    auto m = Money::parse(n->first);
    if (!m) return std::nullopt;
    return n->second ? -*m : *m;
}

NumberStyle detectNumberStyle(const std::vector<std::string>& values) {
    int dot = 0, comma = 0;
    for (auto& v : values) {
        std::string body;
        bool neg;
        if (!stripAmount(v, body, neg)) continue;
        size_t ld = body.rfind('.'), lc = body.rfind(',');
        if (ld != std::string::npos && lc != std::string::npos) {
            (ld > lc ? dot : comma) += 3;
            continue;
        }
        size_t at = ld != std::string::npos ? ld : lc;
        if (at == std::string::npos) continue;
        size_t after = body.size() - at - 1;
        bool isDot = at == ld;
        if (after == 1 || after == 2) (isDot ? dot : comma) += 2;
        else if (after == 3) (isDot ? comma : dot) += 0;  // "1,234" or "1.234": thousands, says little
    }
    return comma > dot ? NumberStyle::CommaDecimal : NumberStyle::DotDecimal;
}

int creditDebitSign(std::string_view s) {
    std::string f = normHeader(s);
    static const char* plus[] = {"cr", "c", "credit", "h", "haben", "gutschrift", "deposit", "in", "credito", "bij", "af/bij bij"};
    static const char* minus[] = {"dr", "d", "debit", "debet", "s", "soll", "lastschrift", "withdrawal", "out", "debito", "af"};
    for (auto* p : plus)
        if (f == p) return 1;
    for (auto* m : minus)
        if (f == m) return -1;
    return 0;
}

// ---------------------------------------------------------------- roles

const char* roleLabel(Role r) {
    switch (r) {
        case Role::Ignore: return "Ignore";
        case Role::Date: return "Date";
        case Role::Payee: return "Payee / description";
        case Role::Amount: return "Amount (signed)";
        case Role::Debit: return "Debit (money out)";
        case Role::Credit: return "Credit (money in)";
        case Role::Memo: return "Memo";
        case Role::Category: return "Category";
        case Role::CheckNum: return "Check number";
        case Role::Balance: return "Balance (check only)";
        case Role::DrCr: return "CR / DR indicator";
        case Role::Action: return "Action (buy, sell, dividend, ...)";
        case Role::Symbol: return "Symbol (ticker)";
        case Role::Security: return "Security name";
        case Role::Quantity: return "Quantity (shares)";
        case Role::Price: return "Price per share";
        case Role::Commission: return "Commission";
        case Role::Fees: return "Fees";
    }
    return "?";
}
const char* roleShort(Role r) {
    switch (r) {
        case Role::Ignore: return "Ignore";
        case Role::Date: return "Date";
        case Role::Payee: return "Payee";
        case Role::Amount: return "Amount";
        case Role::Debit: return "Debit";
        case Role::Credit: return "Credit";
        case Role::Memo: return "Memo";
        case Role::Category: return "Category";
        case Role::CheckNum: return "Check #";
        case Role::Balance: return "Balance";
        case Role::DrCr: return "CR/DR";
        case Role::Action: return "Action";
        case Role::Symbol: return "Symbol";
        case Role::Security: return "Security";
        case Role::Quantity: return "Shares";
        case Role::Price: return "Price";
        case Role::Commission: return "Commission";
        case Role::Fees: return "Fees";
    }
    return "?";
}

const std::vector<Role>& rolesFor(bool investment) {
    static const std::vector<Role> bank = {Role::Ignore, Role::Date,   Role::Payee,    Role::Amount,  Role::Debit, Role::Credit,
                                           Role::Memo,   Role::Category, Role::CheckNum, Role::Balance, Role::DrCr};
    static const std::vector<Role> broker = {Role::Ignore, Role::Date,  Role::Action,     Role::Symbol, Role::Security, Role::Quantity,
                                             Role::Price,  Role::Commission, Role::Fees, Role::Amount, Role::Memo};
    return investment ? broker : bank;
}

namespace {
const char* roleKey(Role r) {
    switch (r) {
        case Role::Ignore: return "ignore";
        case Role::Date: return "date";
        case Role::Payee: return "payee";
        case Role::Amount: return "amount";
        case Role::Debit: return "debit";
        case Role::Credit: return "credit";
        case Role::Memo: return "memo";
        case Role::Category: return "category";
        case Role::CheckNum: return "num";
        case Role::Balance: return "balance";
        case Role::DrCr: return "crdr";
        case Role::Action: return "action";
        case Role::Symbol: return "symbol";
        case Role::Security: return "security";
        case Role::Quantity: return "qty";
        case Role::Price: return "price";
        case Role::Commission: return "comm";
        case Role::Fees: return "fees";
    }
    return "ignore";
}
Role roleFromKey(const std::string& k) {
    for (int i = 0; i < kRoleCount; ++i)
        if (k == roleKey(static_cast<Role>(i))) return static_cast<Role>(i);
    return Role::Ignore;
}
const char* encKey(Encoding e) {
    switch (e) {
        case Encoding::Utf8: return "utf8";
        case Encoding::Utf8Bom: return "utf8bom";
        case Encoding::Utf16LE: return "utf16le";
        case Encoding::Utf16BE: return "utf16be";
        case Encoding::Windows1252: return "cp1252";
    }
    return "utf8";
}
}  // namespace

std::string Mapping::serialize() const {
    std::ostringstream o;
    o << "v=1;enc=" << encKey(encoding) << ";delim=" << static_cast<int>(static_cast<unsigned char>(delimiter))
      << ";quote=" << static_cast<int>(static_cast<unsigned char>(quote)) << ";skip=" << skipLeading << ";tail=" << skipTrailing
      << ";header=" << (header ? 1 : 0) << ";date="
      << (dateOrder == DateOrder::MDY ? "mdy" : dateOrder == DateOrder::DMY ? "dmy" : "ymd")
      << ";num=" << (numbers == NumberStyle::DotDecimal ? "dot" : "comma") << ";flip=" << (flipSign ? 1 : 0);
    if (investment) o << ";inv=1";
    o << ";roles=";
    for (size_t i = 0; i < roles.size(); ++i) o << (i ? "," : "") << roleKey(roles[i]);
    return o.str();
}

std::optional<Mapping> Mapping::deserialize(const std::string& s) {
    Mapping m;
    std::istringstream in(s);
    std::string kv;
    bool any = false;
    try {
        while (std::getline(in, kv, ';')) {
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
            any = true;
            if (k == "enc") {
                for (Encoding e : {Encoding::Utf8, Encoding::Utf8Bom, Encoding::Utf16LE, Encoding::Utf16BE, Encoding::Windows1252})
                    if (v == encKey(e)) m.encoding = e;
            } else if (k == "delim") m.delimiter = static_cast<char>(std::stoi(v));
            else if (k == "quote") m.quote = static_cast<char>(std::stoi(v));
            else if (k == "skip") m.skipLeading = std::max(0, std::stoi(v));
            else if (k == "tail") m.skipTrailing = std::max(0, std::stoi(v));
            else if (k == "header") m.header = v == "1";
            else if (k == "date") m.dateOrder = v == "dmy" ? DateOrder::DMY : v == "ymd" ? DateOrder::YMD : DateOrder::MDY;
            else if (k == "num") m.numbers = v == "comma" ? NumberStyle::CommaDecimal : NumberStyle::DotDecimal;
            else if (k == "flip") m.flipSign = v == "1";
            else if (k == "inv") m.investment = v == "1";
            else if (k == "roles") {
                std::istringstream r(v);
                std::string x;
                while (std::getline(r, x, ',')) m.roles.push_back(roleFromKey(x));
            }
        }
    } catch (...) {
        return std::nullopt;
    }
    if (!any) return std::nullopt;
    return m;
}

std::string missingRoles(const Mapping& m) {
    auto has = [&](Role r) { return std::find(m.roles.begin(), m.roles.end(), r) != m.roles.end(); };
    if (m.investment) {
        bool date = has(Role::Date), what = has(Role::Action) || has(Role::Amount);
        if (!date && !what) return "Choose the Date column and the Action column.";
        if (!date) return "Choose the Date column.";
        if (!what) return "Choose the Action column (or an Amount column to bring in the cash only).";
        return "";
    }
    bool date = has(Role::Date), amount = has(Role::Amount) || has(Role::Debit) || has(Role::Credit);
    if (!date && !amount) return "Choose the Date column and the Amount column (or Debit and Credit).";
    if (!date) return "Choose the Date column.";
    if (!amount) return "Choose the Amount column (or Debit and Credit).";
    return "";
}

bool tradesMapped(const Mapping& m) {
    return m.investment && std::find(m.roles.begin(), m.roles.end(), Role::Action) != m.roles.end();
}

// ---------------------------------------------------------------- brokerage actions

static const char* const kUnknownAction = "Not an action this import knows";

ActionClass classifyAction(std::string_view text, int qtySign, int amountSign) {
    // the text as words: " you bought apple inc aapl cash "
    std::string w = " ";
    for (char c : fold(text)) {
        if (std::isalnum(static_cast<unsigned char>(c))) w += c;
        else if (w.back() != ' ') w += ' ';
    }
    if (w.back() != ' ') w += ' ';
    ActionClass out;
    if (w == " ") {
        out.reason = "No action";
        return out;
    }
    enum K { Reinv, Buy, Sell, Div, CapLong, CapShort, Int, Fee, Transfer, In, Out, Sweep, Split };
    struct Word {
        const char* phrase;
        K kind;
    };
    static const Word words[] = {
        {"reinvestment", Reinv}, {"reinvest", Reinv}, {"reinvested", Reinv}, {"reinv", Reinv},
        {"you bought", Buy}, {"bought", Buy}, {"buy", Buy}, {"purchase", Buy}, {"purchased", Buy},
        {"you sold", Sell}, {"sold", Sell}, {"sell", Sell}, {"sale", Sell}, {"redemption", Sell},
        {"dividend", Div}, {"dividends", Div}, {"div", Div},
        {"capital gain", CapLong}, {"capital gains", CapLong}, {"cap gain", CapLong}, {"capital gain lt", CapLong},
        {"cap gain lt", CapLong}, {"long term cap gain", CapLong}, {"lt cap gain", CapLong}, {"long term capital gain", CapLong},
        {"capital gain st", CapShort}, {"cap gain st", CapShort}, {"short term cap gain", CapShort}, {"st cap gain", CapShort},
        {"short term capital gain", CapShort},
        {"interest", Int}, {"int", Int},
        {"fee", Fee}, {"fees", Fee}, {"commission", Fee}, {"service charge", Fee}, {"margin interest", Fee}, {"foreign tax", Fee},
        {"tax withheld", Fee}, {"withholding", Fee}, {"nra tax", Fee},
        {"transfer", Transfer}, {"transferred", Transfer}, {"journal", Transfer}, {"journaled", Transfer}, {"jrnl", Transfer},
        {"wire", Transfer}, {"moneylink", Transfer}, {"electronic funds", Transfer}, {"eft", Transfer}, {"ach", Transfer},
        {"funds received", Transfer}, {"deposit", Transfer}, {"contribution", Transfer}, {"withdrawal", Transfer},
        {"disbursement", Transfer},
        {"qty added", In}, {"quantity added", In}, {"shares in", In}, {"shares added", In}, {"security received", In},
        {"qty removed", Out}, {"quantity removed", Out}, {"shares out", Out}, {"shares removed", Out}, {"security delivered", Out},
        {"sweep", Sweep}, {"split", Split}, {"reverse split", Split},
    };
    // the earliest action word wins; at the same place the longer phrase
    const Word* best = nullptr;
    size_t bestAt = std::string::npos, bestLen = 0;
    for (auto& wd : words) {
        std::string needle = std::string(" ") + wd.phrase + " ";
        size_t at = w.find(needle);
        if (at == std::string::npos) continue;
        size_t len = needle.size();
        if (at < bestAt || (at == bestAt && len > bestLen)) {
            best = &wd;
            bestAt = at;
            bestLen = len;
        }
    }
    if (!best) {
        out.reason = kUnknownAction;
        return out;
    }
    switch (best->kind) {
        case Reinv:
            // the share purchase has shares; "Reinvest Dividend" without any is the dividend paid out to be reinvested
            if (qtySign != 0) {
                out.action = InvAction::Reinvest;
                out.incomeKind = "DIV";
            } else if (amountSign >= 0) {
                out.action = InvAction::Dividend;
                out.incomeKind = "DIV";
            } else {
                out.reason = "A reinvestment with no shares";
            }
            break;
        case Buy: out.action = InvAction::Buy; break;
        case Sell: out.action = InvAction::Sell; break;
        case Div:
        case CapLong:
        case CapShort:
            if (amountSign < 0) {
                out.reason = "A negative dividend (a correction): enter it by hand";
                break;
            }
            out.action = InvAction::Dividend;
            out.incomeKind = best->kind == Div ? "DIV" : best->kind == CapLong ? "CGLONG" : "CGSHORT";
            break;
        case Int:
            // interest charged is a fee
            if (amountSign < 0) {
                out.action = InvAction::Fee;
            } else {
                out.action = InvAction::Interest;
                out.incomeKind = "INTEREST";
            }
            break;
        case Fee:
            if (amountSign > 0) out.reason = "A fee paid back to you (a refund): enter it by hand";
            else out.action = InvAction::Fee;
            break;
        case Transfer:
            if (qtySign != 0) out.action = qtySign > 0 ? InvAction::AddShares : InvAction::RemoveShares;
            else if (amountSign != 0) out.action = amountSign > 0 ? InvAction::TransferIn : InvAction::TransferOut;
            else out.reason = "A transfer with no amount and no shares";
            break;
        case In: out.action = InvAction::AddShares; break;
        case Out: out.action = InvAction::RemoveShares; break;
        case Sweep: out.reason = "A sweep to or from the settlement fund: the cash is already in the account"; break;
        case Split: out.reason = "A stock split: enter it on the holding (Split shares)"; break;
    }
    return out;
}

// ---------------------------------------------------------------- detection helpers

namespace {

struct HeaderRule {
    Role role;
    int priority;                      // among columns guessing the same role, higher wins
    std::vector<const char*> exact;    // normalized header equals
    std::vector<const char*> contains; // normalized header contains
};

const std::vector<HeaderRule>& headerRules() {
    static const std::vector<HeaderRule> r = {
        {Role::Date, 10, {"date", "transaction date", "trans date", "txn date", "run date", "trade date", "activity date", "process date", "datum", "buchungstag", "buchungsdatum", "fecha", "data", "date operation", "booking date", "transactiedatum", "date de l operation", "fecha operacion", "data operazione"}, {}},
        {Role::Date, 5, {"posting date", "post date", "posted date", "value date", "valuta", "valutadatum", "wertstellung", "date de valeur", "fecha valor", "settlement date", "effective date"}, {"date", "datum", "fecha"}},
        {Role::Balance, 9, {"balance", "running balance", "running bal", "saldo", "kontostand", "solde", "available balance", "ledger balance", "balance after"}, {"balance", "saldo", "kontostand"}},
        {Role::Debit, 9, {"debit", "debits", "debit amount", "withdrawal", "withdrawals", "withdrawal amount", "money out", "paid out", "outflow", "out", "soll", "belastung", "ausgang", "ausgaben", "debet", "uscite", "addebiti", "cargo", "cargos", "charge", "charges", "afschrijving", "amount debit", "debit usd"}, {"withdraw", "debit"}},
        {Role::Credit, 9, {"credit", "credits", "credit amount", "deposit", "deposits", "deposit amount", "money in", "paid in", "inflow", "in", "haben", "gutschrift", "eingang", "einnahmen", "credito", "entrate", "accrediti", "abono", "abonos", "bijschrijving", "amount credit", "credit usd", "receipts"}, {"deposit"}},
        {Role::DrCr, 8, {"cr/dr", "dr/cr", "debit/credit", "credit/debit", "d/c", "c/d", "s/h", "soll/haben", "af/bij", "dc", "crdr", "drcr", "credit debit indicator"}, {}},
        {Role::Amount, 8, {"amount", "amt", "betrag", "umsatz", "montant", "importe", "importo", "bedrag", "value", "transaction amount", "amount usd", "amount eur", "betrag eur", "sum", "total"}, {"amount", "betrag", "montant", "importe", "importo", "bedrag"}},
        {Role::CheckNum, 7, {"check number", "check", "check #", "check no", "check num", "checknum", "cheque", "cheque number", "cheque no", "num", "number", "no", "check or slip #", "chk", "chk #", "scheck"}, {"check", "cheque"}},
        {Role::Category, 7, {"category", "kategorie", "categorie", "categoria", "categoria", "rubrik", "master category"}, {"category", "kategorie"}},
        {Role::Payee, 6, {"payee", "description", "name", "merchant", "merchant name", "payee name", "transaction description", "details", "narrative", "beschreibung", "empfanger", "empfaenger", "zahlungsempfanger", "auftraggeber", "auftraggeber/empfanger", "begunstigter", "beguenstigter/zahlungspflichtiger", "begunstigter/zahlungspflichtiger", "libelle", "libelle operation", "beneficiaire", "concepto", "descripcion", "beneficiario", "descrizione", "naam", "naam / omschrijving", "omschrijving", "tegenpartij", "counterparty", "beneficiary", "description 1", "original description", "transaction"}, {"payee", "descri", "merchant", "empf", "beguenst", "begunst", "libell"}},
        {Role::Memo, 5, {"memo", "notes", "note", "reference", "ref", "verwendungszweck", "purpose", "remarks", "comment", "comments", "additional info", "description 2", "extended description", "mededelingen", "referenz", "causale", "remittance information"}, {"memo", "note", "verwendungszweck"}},
    };
    return r;
}

// Best role for a header name, with its priority (0 = no idea).
std::pair<Role, int> roleForHeader(const std::string& h) {
    std::string n = normHeader(h);
    if (n.empty()) return {Role::Ignore, 0};
    Role best = Role::Ignore;
    int bestP = 0;
    for (auto& rule : headerRules()) {
        for (auto* e : rule.exact)
            if (n == e && rule.priority * 10 > bestP) { best = rule.role; bestP = rule.priority * 10; }
    }
    if (bestP) return {best, bestP};
    for (auto& rule : headerRules()) {
        for (auto* c : rule.contains)
            if (n.find(c) != std::string::npos && rule.priority > bestP) { best = rule.role; bestP = rule.priority; }
    }
    return {best, bestP};
}

// Brokerage exports: Fidelity "Run Date, Action, Symbol, Description, Type, Quantity, Price ($),
// Commission ($), Fees ($), Accrued Interest ($), Amount ($), Settlement Date", Schwab "Date, Action,
// Symbol, Description, Quantity, Price, Fees & Comm, Amount", Vanguard "Trade Date, Settlement Date,
// Transaction Type, Transaction Description, Investment Name, Symbol, Shares, Share Price, Principal
// Amount, Commission Fees, Net Amount, ...", E*TRADE "TransactionDate, TransactionType, SecurityType,
// Symbol, Quantity, Amount, Price, Commission, Description". Low priorities lose to a better column
// for the same role (Fidelity's "Type" is Cash / Margin, its "Action" says what happened).
const std::vector<HeaderRule>& brokerageRules() {
    static const std::vector<HeaderRule> r = {
        {Role::Date, 10, {"date", "run date", "trade date", "transaction date", "transactiondate", "activity date", "trans date", "process date"}, {"trade date"}},
        {Role::Date, 3, {"settlement date", "settle date", "settlementdate", "posted date", "post date"}, {"date"}},
        {Role::Action, 10, {"action", "transaction type", "transactiontype", "activity type", "activity", "trans type", "transaction action"}, {"action"}},
        {Role::Action, 4, {"type", "transaction", "transaction description"}, {}},
        {Role::Symbol, 9, {"symbol", "ticker", "symbol/cusip", "security symbol", "sym", "ticker symbol"}, {"symbol", "ticker"}},
        {Role::Security, 8, {"description", "security description", "security name", "investment name", "security", "name", "fund name", "investment", "fund"}, {"security name", "investment name"}},
        {Role::Quantity, 9, {"quantity", "shares", "qty", "units", "share quantity", "number of shares", "no of shares", "shares/units"}, {"quantity"}},
        {Role::Price, 9, {"price", "share price", "price per share", "unit price", "nav", "execution price"}, {"price"}},
        {Role::Commission, 8, {"commission", "commissions", "commission fees", "fees comm", "fees and commissions", "commissions and fees", "comm", "commission/fees"}, {"commission"}},
        {Role::Fees, 7, {"fees", "fee", "other fees", "regulatory fees", "sec fee", "fees/charges"}, {"fee"}},
        {Role::Amount, 10, {"amount", "net amount", "total amount", "net", "total", "amount usd", "net cash", "cash amount"}, {"net amount"}},
        {Role::Amount, 2, {"principal amount", "principal", "gross amount", "value"}, {"amount"}},
        {Role::Memo, 4, {"memo", "notes", "note", "comment", "comments"}, {}},
    };
    return r;
}

std::pair<Role, int> roleForBrokerageHeader(const std::string& h) {
    std::string n = normHeader(h);
    if (n.empty()) return {Role::Ignore, 0};
    Role best = Role::Ignore;
    int bestP = 0;
    for (auto& rule : brokerageRules())
        for (auto* e : rule.exact)
            if (n == e && rule.priority * 10 > bestP) { best = rule.role; bestP = rule.priority * 10; }
    if (bestP) return {best, bestP};
    for (auto& rule : brokerageRules())
        for (auto* c : rule.contains)
            if (n.find(c) != std::string::npos && rule.priority > bestP) { best = rule.role; bestP = rule.priority; }
    return {best, bestP};
}

// The broker a brokerage header comes from, by the column names only it uses ("" when none).
std::string brokerOf(const std::vector<std::string>& norm) {
    auto has = [&](const char* h) { return std::find(norm.begin(), norm.end(), h) != norm.end(); };
    if (has("run date") && has("action")) return "Fidelity";
    if (has("fees comm") && has("action")) return "Schwab";
    if (has("transaction type") && has("investment name")) return "Vanguard";
    if (has("transactiondate") && has("transactiontype")) return "E*TRADE";
    return "";
}

// Values of a column that read as an action: imported or not (a split, a sweep), either way round
// (a fee or a transfer out is negative).
int knownActions(const std::vector<std::string>& values) {
    int n = 0;
    for (auto& v : values) {
        if (isBlank(v)) continue;
        ActionClass k = classifyAction(v, 1, 1);
        if (k.action || k.reason != kUnknownAction || classifyAction(v, 0, -1).action) ++n;
    }
    return n;
}

bool anyDate(const std::string& v) {
    return parseDate(v, DateOrder::MDY) || parseDate(v, DateOrder::DMY) || parseDate(v, DateOrder::YMD);
}
bool anyAmount(const std::string& v) {
    return parseAmount(v, NumberStyle::DotDecimal) || parseAmount(v, NumberStyle::CommaDecimal);
}
bool numericLike(const std::string& v) {  // an amount that is not a date
    return anyAmount(v) && !anyDate(v);
}

bool isDataRow(const Record& r) {
    bool date = false;
    int dateCol = -1;
    for (int i = 0; i < static_cast<int>(r.fields.size()); ++i)
        if (anyDate(r.fields[i])) { date = true; dateCol = i; break; }
    if (!date) return false;
    for (int i = 0; i < static_cast<int>(r.fields.size()); ++i)
        if (i != dateCol && numericLike(r.fields[i])) return true;
    return false;
}

// Shaped like a date even if it is not a valid one ("31/02/2026"): a table row with a bad date.
bool dateish(const Record& r) {
    for (auto& f : r.fields) {
        if (anyDate(f)) return true;
        DateTokens t = tokenizeDate(f);
        if (!t.ok) continue;
        if (t.month && t.nums.size() == 2) return true;
        if (t.nums.size() != 3) continue;
        int years = 0, smalls = 0;
        for (auto& n : t.nums) {
            if (n.size() == 4) ++years;
            else if (n.size() <= 2) ++smalls;
        }
        if (years <= 1 && years + smalls == 3) return true;
    }
    return false;
}

bool headerLike(const Record& r) {
    int text = 0, filled = 0;
    for (auto& f : r.fields) {
        if (isBlank(f)) continue;
        ++filled;
        if (anyDate(f) || anyAmount(f)) return false;
        bool alpha = false;
        for (char c : f)
            if (std::isalpha(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80) alpha = true;
        text += alpha;
    }
    return filled >= 2 && text * 2 >= filled;
}

struct KnownFormat {
    const char* name;
    std::vector<const char*> headers;  // normalized
};
const std::vector<KnownFormat>& knownFormats() {
    static const std::vector<KnownFormat> k = {
        {"Chase checking", {"details", "posting date", "description", "amount", "type", "balance", "check or slip #"}},
        {"Chase credit card", {"transaction date", "post date", "description", "category", "type", "amount", "memo"}},
        {"Bank of America checking", {"date", "description", "amount", "running bal"}},
        {"Bank of America credit card", {"posted date", "reference number", "payee", "address", "amount"}},
        {"Capital One", {"transaction date", "posted date", "card no", "description", "category", "debit", "credit"}},
        {"American Express", {"date", "description", "amount"}},
        {"American Express", {"date", "description", "card member", "account #", "amount"}},
        {"Citi", {"status", "date", "description", "debit", "credit"}},
        {"Discover", {"trans date", "post date", "description", "amount", "category"}},
        {"Wells Fargo", {}},
        {"Ally Bank", {"date", "time", "amount", "type", "description"}},
        {"Apple Card", {"transaction date", "clearing date", "description", "merchant", "category", "type", "amount usd", "purchased by"}},
        {"Sparkasse", {"auftragskonto", "buchungstag", "valutadatum", "buchungstext", "verwendungszweck", "beguenstigter/zahlungspflichtiger", "kontonummer", "blz", "betrag", "waehrung", "info"}},
    };
    return k;
}

int columnsOf(const std::vector<Record>& table) {
    int n = 0;
    for (auto& r : table) n = std::max(n, trimmedCount(r));
    return n;
}

}  // namespace

std::string suggestProfileName(const std::string& formatName, const std::string& fileStem, const Account* target) {
    if (formatName.empty()) return fileStem;
    if (!target) return formatName;
    auto endsWith = [&](const char* suf) {
        size_t n = std::strlen(suf);
        return formatName.size() > n && formatName.compare(formatName.size() - n, n, suf) == 0;
    };
    bool fmtCard = endsWith(" credit card"), fmtBank = endsWith(" checking");
    if (!fmtCard && !fmtBank) return formatName;  // "Capital One", "Citi": no account kind in the name
    bool card = target->kind == AccountKind::CreditCard || target->type == AccountType::Liability;
    if (card == fmtCard) return formatName;
    std::string bank = formatName.substr(0, formatName.size() - (fmtCard ? 12 : 9));
    return bank + " " + target->name;
}

std::string signatureOf(const std::vector<Record>& table, bool header, char delimiter) {
    if (table.empty()) return "";
    std::string d = delimiter == '\t' ? "tab" : std::string(1, delimiter);
    if (header) {
        const auto& h = table[0];
        int n = trimmedCount(h);
        std::string s = "h" + d + ":";
        for (int i = 0; i < n; ++i) s += (i ? "|" : "") + normHeader(h.fields[i]);
        return s;
    }
    int cols = columnsOf(table);
    std::string s = "n" + d + ":" + std::to_string(cols) + ":";
    for (int c = 0; c < cols; ++c) {
        int dates = 0, nums = 0, texts = 0;
        for (size_t r = 0; r < table.size() && r < 40; ++r) {
            const std::string v = c < static_cast<int>(table[r].fields.size()) ? table[r].fields[c] : "";
            if (isBlank(v)) continue;
            if (anyDate(v)) ++dates;
            else if (anyAmount(v)) ++nums;
            else ++texts;
        }
        s += dates >= nums && dates >= texts && dates ? 'D' : nums >= texts && nums ? 'N' : texts ? 'T' : 'E';
    }
    return s;
}

Detection detect(std::string_view bytes, const TextOverrides& fixed) {
    Detection det;
    Mapping& m = det.mapping;
    m.encoding = fixed.encoding ? *fixed.encoding : detectEncoding(bytes);
    const std::string text = decode(bytes, m.encoding);
    m.delimiter = fixed.delimiter ? *fixed.delimiter : detectDelimiter(text);
    m.quote = detectQuote(text, m.delimiter);
    auto recs = parseRecords(text, m.delimiter, m.quote);
    if (recs.empty()) {
        det.notes.push_back("The file is empty.");
        return det;
    }

    // ---- junk before the table, the header row, junk after it
    int start = -1;
    m.header = false;
    for (int i = 0; i < static_cast<int>(recs.size()) && i < 40; ++i) {
        if (isDataRow(recs[i])) { start = i; break; }
        if (headerLike(recs[i]) && i + 1 < static_cast<int>(recs.size()) && isDataRow(recs[i + 1]) &&
            trimmedCount(recs[i]) >= 2 && trimmedCount(recs[i]) + 1 >= trimmedCount(recs[i + 1])) {
            start = i;
            m.header = true;
            break;
        }
    }
    if (start < 0) {
        start = 0;
        m.header = headerLike(recs[0]);
        det.notes.push_back("No row with both a date and an amount was found.");
    }
    m.skipLeading = start;
    int end = static_cast<int>(recs.size());
    // trailing junk ("Total", "End of statement"): rows with nothing date-like in them. A table row whose
    // date is merely invalid stays, so it is reported as an error rather than dropped silently.
    while (end > start + (m.header ? 1 : 0) + 1 && !isDataRow(recs[end - 1]) && !dateish(recs[end - 1])) --end;
    m.skipTrailing = static_cast<int>(recs.size()) - end;
    std::vector<Record> table(recs.begin() + start, recs.begin() + end);
    const int firstData = m.header ? 1 : 0;
    int cols = columnsOf(table);
    m.roles.assign(cols, Role::Ignore);
    det.headers.clear();
    for (int c = 0; c < cols; ++c) {
        std::string h = m.header && c < static_cast<int>(table[0].fields.size()) ? collapseSpaces(table[0].fields[c]) : "";
        det.headers.push_back(h.empty() ? "Column " + std::to_string(c + 1) : h);
    }
    if (m.header) {
        std::vector<std::string> norm;
        for (int c = 0; c < trimmedCount(table[0]); ++c) norm.push_back(normHeader(table[0].fields[c]));
        for (auto& k : knownFormats()) {
            if (k.headers.size() != norm.size()) continue;
            bool eq = true;
            for (size_t i = 0; i < norm.size(); ++i)
                if (norm[i] != k.headers[i]) eq = false;
            if (eq) { det.formatName = k.name; break; }
        }
        // a brokerage activity export: an action column, and a symbol or a quantity column
        bool action = false, sec = false;
        for (int c = 0; c < trimmedCount(table[0]); ++c) {
            auto [role, p] = roleForBrokerageHeader(table[0].fields[c]);
            action |= role == Role::Action && p >= 100;
            sec |= role == Role::Symbol || role == Role::Quantity;
        }
        det.brokerage = action && sec;
        if (det.brokerage && det.formatName.empty()) det.formatName = brokerOf(norm);
    }
    m.investment = fixed.investment ? *fixed.investment : det.brokerage;
    // a brokerage reading of a file is remembered apart from a bank reading of it
    det.signature = (m.investment ? "inv:" : "") + signatureOf(table, m.header, m.delimiter);

    // ---- column statistics
    struct Stat {
        int filled = 0, dates = 0, amounts = 0, crdr = 0, negatives = 0;
        double avgLen = 0;
        std::vector<std::string> values;
    };
    std::vector<Stat> st(cols);
    for (size_t r = firstData; r < table.size(); ++r) {
        for (int c = 0; c < cols; ++c) {
            const std::string v = c < static_cast<int>(table[r].fields.size()) ? table[r].fields[c] : "";
            st[c].values.push_back(v);
            if (isBlank(v)) continue;
            ++st[c].filled;
            st[c].avgLen += static_cast<double>(v.size());
            if (anyDate(v)) ++st[c].dates;
            else if (anyAmount(v)) {
                ++st[c].amounts;
                std::string body;
                bool neg = false;
                if (stripAmount(v, body, neg) && neg) ++st[c].negatives;
            }
            if (creditDebitSign(v) != 0) ++st[c].crdr;
        }
    }
    for (auto& s : st)
        if (s.filled) s.avgLen /= s.filled;
    auto mostly = [](int n, int of) { return of > 0 && n * 10 >= of * 8; };
    auto half = [](int n, int of) { return of > 0 && n * 2 >= of; };

    bool byHeaderDate = false, byHeaderAmount = false;
    auto has = [&](Role r) { return std::find(m.roles.begin(), m.roles.end(), r) != m.roles.end(); };
    if (m.investment) {
        // ---- brokerage roles: from header names, then from the content
        if (m.header) {
            std::vector<int> prio(cols, 0);
            for (int c = 0; c < cols; ++c) {
                auto [role, pr] = roleForBrokerageHeader(c < static_cast<int>(table[0].fields.size()) ? table[0].fields[c] : "");
                m.roles[c] = role;
                prio[c] = pr;
            }
            for (int c = 0; c < cols; ++c) {
                Role r = m.roles[c];
                if (r == Role::Date && !half(st[c].dates, st[c].filled)) m.roles[c] = Role::Ignore;
                bool number = r == Role::Amount || r == Role::Quantity || r == Role::Price || r == Role::Commission || r == Role::Fees;
                if (number && st[c].filled && !half(st[c].amounts, st[c].filled)) m.roles[c] = Role::Ignore;
                // a weak name ("Type") is the action only in a brokerage file, and only when it says what
                // happened in words this import knows (a bank's "Type" of DEBIT_CARD / CHECK_PAID does not)
                if (r == Role::Action && prio[c] < 100 && (!det.brokerage || !half(knownActions(st[c].values), st[c].filled)))
                    m.roles[c] = Role::Ignore;
            }
            for (Role r : rolesFor(true)) {
                if (r == Role::Ignore) continue;
                int keep = -1;
                for (int c = 0; c < cols; ++c)
                    if (m.roles[c] == r && (keep < 0 || prio[c] > prio[keep])) keep = c;
                for (int c = 0; c < cols; ++c)
                    if (m.roles[c] == r && c != keep) m.roles[c] = Role::Ignore;
            }
            byHeaderDate = has(Role::Date);
            byHeaderAmount = has(Role::Action);
        }
        if (!has(Role::Date))
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Ignore && mostly(st[c].dates, st[c].filled)) { m.roles[c] = Role::Date; break; }
        if (!has(Role::Action) && (det.brokerage || !m.header)) {
            // the text column whose values read as actions
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Ignore && st[c].filled && half(knownActions(st[c].values), st[c].filled)) {
                    m.roles[c] = Role::Action;
                    break;
                }
        }
        if (!has(Role::Amount)) {
            // the amount is the last number column
            for (int c = cols - 1; c >= 0; --c)
                if (m.roles[c] == Role::Ignore && st[c].filled && mostly(st[c].amounts, st[c].filled)) { m.roles[c] = Role::Amount; break; }
        }
    } else {
        // ---- roles from header names
        if (m.header) {
            std::vector<int> prio(cols, 0);
            for (int c = 0; c < cols; ++c) {
                auto [role, p] = roleForHeader(c < static_cast<int>(table[0].fields.size()) ? table[0].fields[c] : "");
                m.roles[c] = role;
                prio[c] = p;
            }
            // content vetoes: a "Date" column without dates, an "Amount" without numbers, "Details" = DEBIT/CREDIT
            for (int c = 0; c < cols; ++c) {
                Role r = m.roles[c];
                // (a named column keeps its role with a few bad cells: they show up as errors to fix)
                if (r == Role::Date && !half(st[c].dates, st[c].filled)) m.roles[c] = Role::Ignore;
                if ((r == Role::Amount || r == Role::Debit || r == Role::Credit || r == Role::Balance) && st[c].filled &&
                    !half(st[c].amounts, st[c].filled))
                    m.roles[c] = mostly(st[c].crdr, st[c].filled) ? Role::DrCr : Role::Ignore;
                if ((r == Role::Payee || r == Role::Memo || r == Role::Ignore) && mostly(st[c].crdr, st[c].filled)) m.roles[c] = Role::DrCr;
            }
            // one column per role (Payee: a second one becomes the memo when there is none)
            for (Role r : {Role::Date, Role::Amount, Role::Debit, Role::Credit, Role::Balance, Role::Category, Role::CheckNum, Role::DrCr,
                           Role::Payee, Role::Memo}) {
                int keep = -1;
                for (int c = 0; c < cols; ++c)
                    if (m.roles[c] == r && (keep < 0 || prio[c] > prio[keep])) keep = c;
                for (int c = 0; c < cols; ++c) {
                    if (m.roles[c] != r || c == keep) continue;
                    bool hasMemo = std::find(m.roles.begin(), m.roles.end(), Role::Memo) != m.roles.end();
                    m.roles[c] = (r == Role::Payee && !hasMemo) ? Role::Memo : Role::Ignore;
                }
            }
            byHeaderDate = std::find(m.roles.begin(), m.roles.end(), Role::Date) != m.roles.end();
            for (Role r : {Role::Amount, Role::Debit, Role::Credit})
                if (std::find(m.roles.begin(), m.roles.end(), r) != m.roles.end()) byHeaderAmount = true;
        }
        // ---- roles from content where the header said nothing
        if (!has(Role::Date)) {
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Ignore && mostly(st[c].dates, st[c].filled)) { m.roles[c] = Role::Date; break; }
        }
        if (!has(Role::Amount) && !has(Role::Debit) && !has(Role::Credit)) {
            std::vector<int> nums;
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Ignore && st[c].filled && mostly(st[c].amounts, st[c].filled)) nums.push_back(c);
            // two number columns that are never both filled: money out, money in
            bool split = false;
            if (nums.size() >= 2) {
                int a = nums[0], b = nums[1];
                bool exclusive = true;
                int both = 0, any = 0;
                for (size_t r = 0; r < st[a].values.size(); ++r) {
                    bool fa = !isBlank(st[a].values[r]), fb = !isBlank(st[b].values[r]);
                    both += fa && fb;
                    any += fa || fb;
                }
                exclusive = both == 0 && any > 0 && st[a].filled < any && st[b].filled < any;
                if (exclusive) {
                    m.roles[a] = Role::Debit;
                    m.roles[b] = Role::Credit;
                    split = true;
                }
            }
            if (!split && !nums.empty()) {
                int pick = nums[0];
                for (int c : nums)
                    if (st[c].negatives > 0) { pick = c; break; }
                m.roles[pick] = Role::Amount;
                // a later number column is probably the running balance
                for (int c : nums)
                    if (c > pick && !has(Role::Balance)) { m.roles[c] = Role::Balance; break; }
            }
        }
        if (!has(Role::Payee)) {
            int pick = -1;
            for (int c = 0; c < cols; ++c) {
                if ((m.roles[c] != Role::Ignore && m.roles[c] != Role::Memo) || !st[c].filled) continue;
                if (mostly(st[c].dates + st[c].amounts, st[c].filled) || mostly(st[c].crdr, st[c].filled)) continue;
                if (pick < 0 || st[c].avgLen > st[pick].avgLen) pick = c;
            }
            if (pick >= 0) m.roles[pick] = Role::Payee;
        }
        if (!has(Role::DrCr))
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Ignore && st[c].filled && mostly(st[c].crdr, st[c].filled)) { m.roles[c] = Role::DrCr; break; }
        // a CR/DR column matters only when the amounts carry no sign
        if (has(Role::DrCr)) {
            int amt = -1;
            for (int c = 0; c < cols; ++c)
                if (m.roles[c] == Role::Amount) amt = c;
            if (amt < 0 || st[amt].negatives > 0)
                for (auto& r : m.roles)
                    if (r == Role::DrCr) r = Role::Ignore;
        }
    }

    // ---- date order and number style
    for (int c = 0; c < cols; ++c) {
        if (m.roles[c] != Role::Date) continue;
        DateGuess g = detectDateOrder(st[c].values);
        m.dateOrder = g.order;
        det.dateAmbiguous = g.ambiguous;
        if (g.ambiguous) det.notes.push_back("Every day is 12 or less, so the dates could be read either way; check the date format.");
    }
    {
        std::vector<std::string> nums;
        for (int c = 0; c < cols; ++c)
            if (m.roles[c] == Role::Amount || m.roles[c] == Role::Debit || m.roles[c] == Role::Credit || m.roles[c] == Role::Balance ||
                m.roles[c] == Role::Price || m.roles[c] == Role::Commission || m.roles[c] == Role::Fees)
                nums.insert(nums.end(), st[c].values.begin(), st[c].values.end());
        m.numbers = detectNumberStyle(nums);
    }

    // ---- the balance column decides the sign when it disagrees
    Parsed p = parse(bytes, m);
    if (p.hasBalance && p.balanceChecked > 0 && p.balanceMismatches > 0) {
        Mapping f = m;
        f.flipSign = !f.flipSign;
        Parsed q = parse(bytes, f);
        if (q.balanceMismatches < p.balanceMismatches) {
            m = f;
            p = std::move(q);
            det.flipFromBalance = true;
        }
    }

    std::string missing = missingRoles(m);
    if (!missing.empty()) det.notes.push_back(missing);
    if (!m.header) det.notes.push_back("The file has no header row, so the columns were guessed from their contents.");
    else if (!byHeaderDate || !byHeaderAmount) det.notes.push_back("Some columns were guessed from their contents.");
    if (p.errorRows) det.notes.push_back(std::to_string(p.errorRows) + (p.errorRows == 1 ? " row does" : " rows do") + " not read cleanly.");
    if (p.balanceMismatches) det.notes.push_back("The balance column disagrees with the amounts on " + std::to_string(p.balanceMismatches) + " rows.");
    det.confident = m.header && byHeaderDate && byHeaderAmount && has(m.investment ? Role::Action : Role::Payee) && missing.empty() && !det.dateAmbiguous &&
                    p.errorRows == 0 && p.okRows > 0 && p.balanceMismatches == 0;
    return det;
}

Mapping overlayProfile(const Mapping& detected, const Mapping& profile) {
    Mapping m = detected;
    m.roles = profile.roles;
    m.roles.resize(std::max(detected.roles.size(), profile.roles.size()), Role::Ignore);
    m.dateOrder = profile.dateOrder;
    m.numbers = profile.numbers;
    m.flipSign = profile.flipSign;
    m.header = profile.header;
    m.investment = profile.investment;
    return m;
}

// ---------------------------------------------------------------- parse

namespace {

int signOf(int64_t v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }

// One row of a brokerage mapping (the date is read): the cash only without an Action column, else
// the action, the security, shares, price, commission and fees, checked for what the action needs.
// row.amount is the row's effect on the account's cash, row.value its size.
template <class Get, class AmountErr>
void readBrokerageRow(Row& row, const Get& get, const AmountErr& amountErr, int cAmt, int cAct, int cSym, int cSec, int cQty,
                      int cPrice, int cComm, int cFees, int cMemo, const Mapping& m) {
    if (cAmt >= 0)
        if (std::string v = get(cAmt); !v.empty()) {
            ImportAmount a = importAmount(v, parseAmount(v, m.numbers));
            if (a.ok()) {
                row.amount = m.flipSign ? -a.value : a.value;
                row.hasAmount = true;
            } else if (a.status == ImportValue::TooLarge) {
                row.errors.push_back({cAmt, "Amount too large"});
            } else {
                row.errors.push_back({cAmt, amountErr(v)});
            }
        }
    row.symbol = upperAscii(collapseSpaces(get(cSym)));
    row.security = collapseSpaces(get(cSec));
    row.memo = collapseSpaces(get(cMemo));
    row.action = collapseSpaces(get(cAct));
    row.payee = !row.security.empty() ? row.security : !row.symbol.empty() ? row.symbol : !row.action.empty() ? row.action : row.memo;
    row.value = row.amount.abs();
    if (cAct < 0) {
        // no Action column: the amount goes to the cash, as a bank row would
        if (cAmt < 0) row.errors.push_back({-1, "No amount column chosen"});
        else if (!row.hasAmount && !row.cellError(cAmt)) row.errors.push_back({cAmt, "No amount"});
        return;
    }
    int64_t q = 0, pr = 0;
    auto fixedCell = [&](int c, bool price, int64_t& out) {
        if (c < 0) return;
        std::string v = get(c);
        if (v.empty()) return;
        ImportFixed f = fixedIn(v, m.numbers, price);
        if (f.ok()) out = f.value;
        else row.errors.push_back({c, f.status == ImportValue::TooLarge ? "Too large" : "Not a number"});
    };
    fixedCell(cQty, false, q);
    fixedCell(cPrice, true, pr);
    if (pr < 0) row.errors.push_back({cPrice, "A negative price"});
    for (int c : {cComm, cFees}) {
        if (c < 0) continue;
        std::string v = get(c);
        if (v.empty()) continue;
        auto a = parseAmount(v, m.numbers);
        if (!a) row.errors.push_back({c, amountErr(v)});
        else if (!importableCents(*a)) row.errors.push_back({c, "Amount too large"});
        else row.commission += a->abs();
    }
    row.qty = q < 0 ? -q : q;
    row.price = pr < 0 ? 0 : pr;
    if (row.action.empty()) {
        row.errors.push_back({cAct, "No action"});
        return;
    }
    ActionClass k = classifyAction(row.action, signOf(q), row.hasAmount ? signOf(row.amount.cents) : 0);
    if (!k.action) {
        row.errors.push_back({cAct, k.reason});
        return;
    }
    if (!row.errors.empty()) return;
    const InvAction a = *k.action;
    row.inv = a;
    row.incomeKind = k.incomeKind;
    const int qCol = cQty >= 0 ? cQty : cAct, aCol = cAmt >= 0 ? cAmt : cAct;
    if (actionUsesSecurity(a) && row.symbol.empty() && row.security.empty())
        row.errors.push_back({cSym >= 0 ? cSym : cSec >= 0 ? cSec : cAct, "No symbol or security name"});
    try {
        switch (a) {
            case InvAction::Buy:
            case InvAction::Sell:
            case InvAction::Reinvest:
                if (row.qty == 0) {
                    row.errors.push_back({qCol, "No quantity"});
                } else if (!row.hasAmount && row.price == 0) {
                    row.errors.push_back({cPrice >= 0 ? cPrice : aCol, "No price and no amount"});
                } else if (!row.hasAmount) {
                    // shares x price, with the commission paid on top of a buy and out of a sale
                    Money gross = valueOf(row.qty, row.price);
                    row.value = a == InvAction::Sell ? gross - row.commission : gross + row.commission;
                    if (a == InvAction::Reinvest) row.value = gross;
                }
                if (a == InvAction::Sell && row.value.isNegative()) row.errors.push_back({aCol, "The fees are larger than the sale"});
                row.amount = a == InvAction::Sell ? row.value : -row.value;  // a reinvestment: see pairReinvestments
                break;
            case InvAction::Dividend:
            case InvAction::Interest:
            case InvAction::TransferIn:
                if (row.value.isZero()) row.errors.push_back({aCol, "No amount"});
                row.amount = row.value;
                break;
            case InvAction::Fee:
            case InvAction::TransferOut:
                if (row.value.isZero()) row.errors.push_back({aCol, "No amount"});
                row.amount = -row.value;
                break;
            case InvAction::AddShares:
            case InvAction::RemoveShares:
                // shares only: the amount, if any, is their cost (else shares x price)
                if (row.qty == 0) row.errors.push_back({qCol, "No quantity"});
                if (!row.hasAmount && row.price > 0) row.value = valueOf(row.qty, row.price);
                row.amount = Money();
                break;
            case InvAction::Split: break;
        }
    } catch (const std::overflow_error&) {
        row.errors.push_back({aCol, "Amount too large"});
    }
    if (!importableCents(row.value)) row.errors.push_back({aCol, "Amount too large"});
    if (!row.errors.empty()) row.inv.reset();
}

// Brokers list a reinvestment as two rows: the dividend paid (cash in) and the shares bought with
// it (cash out), same day, same security, same amount. The pair is one reinvestment. A reinvestment
// with no such dividend row took cash out of the account: it is recorded as the buy it was.
void pairReinvestments(std::vector<Row>& rows) {
    // the dividend rows by what pairs them (day, amount, security by ticker, else by name ignoring case), in
    // file order: each reinvestment takes the first one not yet taken. Linear, where comparing every
    // row with every other took minutes on a crafted file of 200,000 rows.
    auto secKey = [](const Row& x) { return x.symbol.empty() ? "n:" + lowerAscii(x.security) : "s:" + x.symbol; };
    using Key = std::tuple<int, int64_t, std::string>;
    std::map<Key, std::pair<std::vector<size_t>, size_t>> dividends;  // rows, next not taken
    for (size_t j = 0; j < rows.size(); ++j)
        if (rows[j].ok() && rows[j].inv == InvAction::Dividend && rows[j].pairedWith < 0)
            dividends[Key{rows[j].date.ymd, rows[j].value.cents, secKey(rows[j])}].first.push_back(j);
    for (size_t i = 0; i < rows.size(); ++i) {
        Row& r = rows[i];
        if (!r.ok() || r.inv != InvAction::Reinvest) continue;
        if (auto it = dividends.find(Key{r.date.ymd, r.value.cents, secKey(r)}); it != dividends.end()) {
            auto& [list, next] = it->second;
            while (next < list.size() && rows[list[next]].pairedWith >= 0) ++next;
            if (next < list.size()) {
                const size_t j = list[next++];
                Row& d = rows[j];
                r.pairedWith = static_cast<int>(j);
                d.pairedWith = static_cast<int>(i);
                r.incomeKind = d.incomeKind;
                r.note = "reinvests the dividend on line " + std::to_string(d.line);
                d.note = "reinvested on line " + std::to_string(r.line);
            }
        }
        if (r.pairedWith >= 0) continue;
        if (r.hasAmount && !r.amount.isZero()) {
            r.inv = InvAction::Buy;
            r.note = "no dividend row for this reinvestment: recorded as a buy";
        } else {
            r.amount = Money();  // income and shares in one step: the cash is untouched
            r.note = "income reinvested in one step";
        }
    }
}

}  // namespace

Parsed parse(std::string_view bytes, const Mapping& m) {
    Parsed p;
    p.mapping = m;
    const std::string text = cleanText(decode(bytes, m.encoding));
    auto recs = parseRecords(text, m.delimiter, m.quote);
    const int n = static_cast<int>(recs.size());
    int lead = std::clamp(m.skipLeading, 0, n);
    int tail = std::clamp(m.skipTrailing, 0, n - lead);
    p.skippedLeading.assign(recs.begin(), recs.begin() + lead);
    p.skippedTrailing.assign(recs.end() - tail, recs.end());
    std::vector<Record> table(recs.begin() + lead, recs.end() - tail);
    checkImportItemCount(table.size() > 0 ? table.size() - 1 : 0);
    std::vector<std::string> hdr;
    if (m.header && !table.empty()) {
        hdr = table.front().fields;
        p.headerLine = table.front().line;
        table.erase(table.begin());
    }
    int cols = std::max(static_cast<int>(m.roles.size()), columnsOf(table));
    {
        int hn = static_cast<int>(hdr.size());
        while (hn > 0 && isBlank(hdr[hn - 1])) --hn;
        cols = std::max(cols, hn);
    }
    p.columns = cols;
    for (int c = 0; c < cols; ++c) {
        std::string h = c < static_cast<int>(hdr.size()) ? collapseSpaces(hdr[c]) : "";
        p.headers.push_back(h.empty() ? "Column " + std::to_string(c + 1) : h);
    }
    auto col = [&](Role r) {
        for (int c = 0; c < static_cast<int>(m.roles.size()); ++c)
            if (m.roles[c] == r) return c;
        return -1;
    };
    const int cDate = col(Role::Date), cPayee = col(Role::Payee), cAmt = col(Role::Amount), cDeb = col(Role::Debit),
              cCred = col(Role::Credit), cMemo = col(Role::Memo), cCat = col(Role::Category), cNum = col(Role::CheckNum),
              cBal = col(Role::Balance), cDrCr = col(Role::DrCr);
    const int cAct = m.investment ? col(Role::Action) : -1, cSym = col(Role::Symbol), cSec = col(Role::Security),
              cQty = col(Role::Quantity), cPrice = col(Role::Price), cComm = col(Role::Commission), cFees = col(Role::Fees);
    p.hasBalance = cBal >= 0 && !m.investment;
    p.missing = missingRoles(m);
    const char* orderName = dateOrderLabel(m.dateOrder);

    for (auto& rec : table) {
        Row row;
        row.line = rec.line;
        row.raw = rec.fields;
        row.raw.resize(std::max<size_t>(row.raw.size(), static_cast<size_t>(cols)));
        auto get = [&](int c) -> std::string { return c >= 0 && c < static_cast<int>(row.raw.size()) ? trim(row.raw[c]) : std::string(); };
        // date
        if (cDate < 0) {
            row.errors.push_back({-1, "No date column chosen"});
        } else {
            std::string v = get(cDate);
            // a brokerage's "09/22/2026 as of 09/19/2026": the date the row was booked
            if (m.investment)
                if (size_t k = lowerAscii(v).find(" as of "); k != std::string::npos) v = trim(v.substr(0, k));
            if (v.empty()) row.errors.push_back({cDate, "No date"});
            else if (auto d = parseDate(v, m.dateOrder)) row.date = *d;
            else row.errors.push_back({cDate, std::string("Not a date in ") + orderName + " order"});
        }
        // amount
        auto amountErr = [&](const std::string& v) {
            if (anyAmount(v) && !parseAmount(v, m.numbers))
                return std::string("Not a ") + numberStyleLabel(m.numbers) + " style number";
            return std::string("Not a number");
        };
        if (m.investment) {
            readBrokerageRow(row, get, amountErr, cAmt, cAct, cSym, cSec, cQty, cPrice, cComm, cFees, cMemo, m);
            p.rows.push_back(std::move(row));
            continue;
        }
        if (cAmt >= 0) {
            std::string v = get(cAmt);
            if (v.empty()) row.errors.push_back({cAmt, "No amount"});
            else if (auto a = parseAmount(v, m.numbers)) {
                row.amount = *a;
                if (cDrCr >= 0) {
                    int sgn = creditDebitSign(get(cDrCr));
                    if (sgn != 0) row.amount = Money(sgn * a->abs().cents);
                }
            } else row.errors.push_back({cAmt, amountErr(v)});
        } else if (cDeb >= 0 || cCred >= 0) {
            std::string dv = get(cDeb), cv = get(cCred);
            Money sum;
            bool any = false, bad = false;
            if (!dv.empty()) {
                if (auto a = parseAmount(dv, m.numbers)) { sum -= a->abs(); any = true; }
                else { row.errors.push_back({cDeb, amountErr(dv)}); bad = true; }
            }
            if (!cv.empty()) {
                if (auto a = parseAmount(cv, m.numbers)) { sum += a->abs(); any = true; }
                else { row.errors.push_back({cCred, amountErr(cv)}); bad = true; }
            }
            if (!any && !bad) row.errors.push_back({cDeb >= 0 ? cDeb : cCred, "No amount in Debit or Credit"});
            row.amount = sum;
        } else {
            row.errors.push_back({-1, "No amount column chosen"});
        }
        if (m.flipSign) row.amount = -row.amount;
        if (!importableCents(row.amount)) {
            row.errors.push_back({cAmt >= 0 ? cAmt : cDeb >= 0 ? cDeb : cCred, "Amount too large"});
            row.amount = Money();
        }
        row.payee = collapseSpaces(get(cPayee));
        row.memo = collapseSpaces(get(cMemo));
        row.category = collapseSpaces(get(cCat));
        row.num = get(cNum);
        if (!row.num.empty() && row.num[0] == '#') row.num = trim(row.num.substr(1));
        if (row.num == "0") row.num.clear();
        if (row.payee.empty() && !row.memo.empty()) row.payee = row.memo;
        if (cBal >= 0)
            if (std::string v = get(cBal); !v.empty()) {
                row.balance = parseAmount(v, m.numbers);
                if (row.balance && !importableCents(*row.balance)) row.balance.reset();
            }
        p.rows.push_back(std::move(row));
    }
    if (cAct >= 0) pairReinvestments(p.rows);
    // order of the file and totals
    Date firstD, lastD;
    for (auto& r : p.rows) {
        if (!r.ok()) { ++p.errorRows; continue; }
        ++p.okRows;
        if (r.inv) {
            if (*r.inv == InvAction::Buy || *r.inv == InvAction::Reinvest) ++p.buys;
            if (*r.inv == InvAction::Sell) ++p.sells;
            if (*r.inv == InvAction::Dividend || *r.inv == InvAction::Interest) p.income += r.value;
            if (*r.inv == InvAction::Reinvest && r.pairedWith < 0) p.income += r.value;  // reinvested in one step
        }
        if (!firstD.valid()) firstD = r.date;
        lastD = r.date;
        (r.amount.cents > 0 ? p.deposits : p.withdrawals) += r.amount;
        if (!p.first.valid() || r.date < p.first) p.first = r.date;
        if (!p.last.valid() || r.date > p.last) p.last = r.date;
    }
    p.newestFirst = firstD.valid() && lastD.valid() && firstD > lastD;
    // running balance: each row's balance = the previous (older) row's balance + its amount
    if (p.hasBalance) {
        std::vector<Row*> seq;
        for (auto& r : p.rows)
            if (r.ok()) seq.push_back(&r);
        if (p.newestFirst) std::reverse(seq.begin(), seq.end());
        Row* prev = nullptr;
        for (Row* r : seq) {
            if (prev && prev->balance && r->balance) {
                r->balanceChecked = true;
                r->balanceOk = *prev->balance + r->amount == *r->balance;
                ++p.balanceChecked;
                p.balanceMismatches += !r->balanceOk;
            }
            if (r->balance) {
                prev = r;
                p.closingBalance = r->balance;
                p.closingDate = r->date;
            }
        }
    }
    return p;
}

OfxStatement toStatement(const Parsed& p) {
    OfxStatement st;
    std::map<std::string, int> seen;
    for (auto& r : p.rows) {
        if (!r.ok()) continue;
        OfxTxn t;
        t.type = r.amount.cents < 0 ? "DEBIT" : "CREDIT";
        t.posted = r.date;
        t.amount = r.amount;
        t.checkNum = r.num;
        t.name = r.payee;
        t.memo = r.memo;
        t.category = r.category;
        std::string key = std::to_string(r.date.ymd) + "|" + std::to_string(r.amount.cents) + "|" + upperAscii(collapseSpaces(r.payee)) +
                          "|" + upperAscii(collapseSpaces(r.memo)) + "|" + r.num;
        int occ = seen[key]++;
        char buf[32];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(fnv1a(key + "#" + std::to_string(occ))));
        t.fitid = std::string("csv:") + buf;
        st.txns.push_back(std::move(t));
    }
    st.start = p.first;
    st.end = p.last;
    if (p.hasBalance && p.balanceMismatches == 0 && p.closingBalance) {
        st.ledgerBalance = p.closingBalance;
        st.ledgerBalanceDate = p.closingDate;
    }
    return st;
}

InvStatement toInvStatement(const Parsed& p) {
    InvStatement st;
    // the securities: one per symbol (its first name in the file), else per name
    std::map<std::string, std::string> bySymbol, byName;  // upper symbol / lower name -> key
    std::set<std::string> keys;
    auto securityOf = [&](const Row& r) -> std::string {
        if (!r.symbol.empty())
            if (auto f = bySymbol.find(r.symbol); f != bySymbol.end()) return f->second;
        if (r.symbol.empty())
            if (auto f = byName.find(lowerAscii(r.security)); f != byName.end()) return f->second;
        InvSecurityInfo s;
        s.ticker = r.symbol;
        s.name = r.security;
        // the key is the name: another symbol's name in the same file keeps them apart
        if (!s.name.empty() && keys.count(invSecurityKey(s))) s.name += " (" + s.ticker + ")";
        std::string key = invSecurityKey(s);
        keys.insert(key);
        checkImportCount(keys.size(), kMaxImportSecurities, "securities");
        st.securities.push_back(s);
        if (!r.symbol.empty()) bySymbol[r.symbol] = key;
        else byName[lowerAscii(r.security)] = key;
        return key;
    };
    std::map<std::string, int> seen;
    int left = 0;
    const int kNoteRows = 20;
    for (auto& r : p.rows) {
        if (!r.ok() || !r.inv) {
            if (r.ok()) continue;  // (a mapping without an Action column: not a statement)
            if (++left > kNoteRows) continue;
            const CellError& e = r.errors.front();
            std::string why = e.message;
            if (!why.empty()) why[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(why[0])));
            st.notes.push_back("Left out line " + std::to_string(r.line) + (r.action.empty() ? std::string() : " (\"" + r.action + "\")") +
                               ": " + why + ".");
            continue;
        }
        if (*r.inv == InvAction::Dividend && r.pairedWith >= 0) continue;  // part of its reinvestment
        InvStmtItem it;
        it.date = r.date;
        it.action = *r.inv;
        if (actionUsesSecurity(it.action)) it.secKey = securityOf(r);
        it.qty = r.qty;
        it.price = r.price;
        it.commission = r.commission;
        it.incomeKind = r.incomeKind;
        it.name = r.action;
        it.memo = r.memo;
        it.rawType = r.action;
        try {
            switch (it.action) {
                case InvAction::Buy:
                case InvAction::Sell: {
                    if (it.price == 0) {
                        Money net = it.action == InvAction::Buy ? r.value - it.commission : r.value + it.commission;
                        if (net.cents > 0) it.price = priceOf(net, it.qty);
                    }
                    settleInvTrade(it, r.value);
                    break;
                }
                case InvAction::Reinvest:
                    it.amount = r.value;
                    if (it.price == 0 && it.qty > 0) it.price = priceOf(r.value, it.qty);
                    break;
                case InvAction::Dividend:
                case InvAction::Interest:
                case InvAction::TransferIn:
                    it.amount = r.value;
                    it.total = r.value;
                    break;
                case InvAction::Fee:
                case InvAction::TransferOut:
                    it.amount = r.value;
                    it.total = -r.value;
                    break;
                case InvAction::AddShares:
                case InvAction::RemoveShares: it.amount = r.value; break;
                case InvAction::Split: break;
            }
        } catch (const std::overflow_error&) {
            it.problem = "The file's numbers for this row are too large to be real.";
        }
        // the same row twice (two buys of 10 at the same price on a day) are two items
        std::string k = std::to_string(it.date.ymd) + "|" + std::to_string(static_cast<int>(it.action)) + "|" + it.secKey + "|" +
                        std::to_string(it.qty) + "|" + std::to_string(r.value.cents);
        int n = seen[k]++;
        char buf[32];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(fnv1a(k + "|" + std::to_string(n))));
        it.fitid = std::string("csv:") + buf;
        if (!st.start.valid() || it.date < st.start) st.start = it.date;
        if (!st.end.valid() || it.date > st.end) st.end = it.date;
        checkImportItemCount(st.items.size() + 1);
        st.items.push_back(std::move(it));
    }
    if (left > kNoteRows) st.notes.push_back("Left out " + std::to_string(left - kNoteRows) + " more rows (see the column mapping).");
    // the statement goes oldest first, as it happened (many brokers list the newest first)
    if (p.newestFirst) std::reverse(st.items.begin(), st.items.end());
    std::stable_sort(st.items.begin(), st.items.end(), [](const InvStmtItem& a, const InvStmtItem& b) { return a.date < b.date; });
    st.asOf = st.end;
    return st;
}

// ---------------------------------------------------------------- planning

std::string tidyPayee(const std::string& raw) {
    std::string s = collapseSpaces(raw);
    bool lower = false;
    for (char c : s)
        if (c >= 'a' && c <= 'z') lower = true;
    // ALL CAPS bank text is cleaned and title-cased; anything else was written by a person
    return lower ? s : cleanBankPayee(s);
}

OfxPlan planCsvImport(const Ledger& ledger, Id accountId, const OfxStatement& st, const OfxImportOptions& opt) {
    OfxPlan plan;
    plan.accountId = accountId;
    plan.stmt = st;
    auto& db = ledger.db();
    struct Cand {
        Id splitId, txnId;
        Money amount;
        Date date;
        std::string num, payee, fitid;
        char state;
        std::vector<std::string> toks;
        bool used = false;
    };
    std::vector<Cand> cands;
    Date lo(99991231), hi(0);
    for (auto& t : st.txns)
        if (t.posted.valid()) { lo = std::min(lo, t.posted); hi = std::max(hi, t.posted); }
    if (hi.valid()) {
        // opening balances (a split against Equity) are never a bank item
        auto q = db.prepare(
            "SELECT s.id,s.txn_id,s.amount,t.date,t.num,COALESCE(p.name,''),t.memo,s.fitid,s.state FROM splits s "
            "JOIN transactions t ON t.id=s.txn_id LEFT JOIN payees p ON p.id=t.payee_id "
            "WHERE s.account_id=? AND t.date BETWEEN ? AND ? AND NOT EXISTS (SELECT 1 FROM splits e JOIN accounts a ON a.id=e.account_id "
            "WHERE e.txn_id=t.id AND a.type=4) ORDER BY t.date,t.id");
        q.bindAll(accountId, lo.addDays(-opt.matchWindowDays).ymd, hi.addDays(opt.matchWindowDays).ymd);
        while (q.step()) {
            Cand c{q.i64(0), q.i64(1), Money(q.i64(2)), Date(q.i32(3)), q.str(4), q.str(5), q.str(7), 'n', {}};
            std::string s = q.str(8);
            c.state = s.empty() ? 'n' : s[0];
            c.toks = payeeTokens(c.payee + " " + q.str(6));
            cands.push_back(std::move(c));
        }
    }
    PayeeSuggester suggester(ledger);
    // A file category with any money going out is a spending category: its money-in rows are
    // refunds into that same expense category, not a second income category of the same name.
    std::set<std::string> spendingCats;
    for (auto& t : st.txns)
        if (!t.category.empty() && t.amount.cents < 0) spendingCats.insert(fold(collapseSpaces(t.category)));
    auto isIncome = [&](const std::string& text, Money amount) {
        return amount.cents > 0 && !spendingCats.count(fold(collapseSpaces(text)));
    };
    auto findCategory = [&](const std::string& text, Money amount) -> Id {
        if (text.empty()) return kNoId;
        std::string f = fold(text);
        Id byLeaf = kNoId, byLeafOther = kNoId;
        AccountType want = isIncome(text, amount) ? AccountType::Income : AccountType::Expense;
        for (auto& a : ledger.accounts()) {
            if ((a.type != AccountType::Expense && a.type != AccountType::Income) || a.placeholder || a.parentId == kNoId) continue;
            std::string full = fold(a.fullName);
            std::string rest = full.find(':') != std::string::npos ? full.substr(full.find(':') + 1) : full;
            if (rest == f) return a.id;  // "Food:Groceries"
            if (fold(a.name) == f) {
                if (a.type == want && byLeaf == kNoId) byLeaf = a.id;
                else if (byLeafOther == kNoId) byLeafOther = a.id;
            }
        }
        return byLeaf != kNoId ? byLeaf : byLeafOther;
    };

    for (auto& t : st.txns) {
        OfxPlanItem it;
        it.src = t;
        if (!t.fitid.empty()) {
            if (auto sid = ledger.findSplitByFitid(accountId, t.fitid)) {
                it.action = OfxAction::Duplicate;
                it.matchedSplitId = *sid;
                it.include = false;
                plan.items.push_back(it);
                continue;
            }
        }
        auto toks = payeeTokens(t.name + " " + t.memo);
        int best = -1, bestScore = 1 << 30;
        for (size_t i = 0; i < cands.size(); ++i) {
            auto& c = cands[i];
            if (c.used || c.amount != t.amount) continue;
            // a row from an earlier CSV import carries its own id: a different id is a different item
            if (c.fitid.rfind("csv:", 0) == 0) continue;
            int dist = std::abs(t.posted.toDays() - c.date.toDays());
            if (dist > opt.matchWindowDays) continue;
            bool bothNums = !t.checkNum.empty() && !c.num.empty();
            if (bothNums && t.checkNum != c.num) continue;
            int sim = payeeSimilarity(toks, c.toks);
            bool numEq = bothNums && t.checkNum == c.num;
            if (!numEq && sim == 0 && dist > 2) continue;
            if (!c.fitid.empty() && !numEq && (sim == 0 || dist > 3)) continue;  // bank item from another source: be strict
            int score = (numEq ? 0 : 100) + (sim > 0 ? 0 : 50) + dist * 2 - std::min(sim, 3);
            if (score < bestScore) { bestScore = score; best = static_cast<int>(i); }
        }
        if (best >= 0) {
            auto& c = cands[best];
            c.used = true;
            it.matchedSplitId = c.splitId;
            it.matchedTxnId = c.txnId;
            if (!c.fitid.empty() || c.state == 'y') {
                it.action = OfxAction::Duplicate;
                it.include = false;
            } else {
                it.action = OfxAction::Match;
            }
            plan.items.push_back(it);
            continue;
        }
        it.action = OfxAction::New;
        auto sug = suggester.suggest(t.name, t.memo, accountId, false);
        it.payee = sug.knownPayee ? sug.payee : tidyPayee(t.name);
        it.counterAccountId = sug.counterAccountId;
        if (it.counterAccountId == kNoId) it.counterAccountId = findCategory(t.category, t.amount);
        if (it.counterAccountId == kNoId && t.category.empty()) {
            auto byName = suggester.suggest(t.name, t.memo, accountId, true);
            it.counterAccountId = byName.counterAccountId;
        }
        if (it.counterAccountId == kNoId && !t.category.empty()) {
            std::string name;
            for (char ch : collapseSpaces(t.category)) name += ch == ':' ? '-' : ch;
            it.newCategoryPath = (isIncome(t.category, t.amount) ? "Income:" : "Expenses:") + name;
        }
        // money in with nothing to go on is income until the user says otherwise
        if (it.counterAccountId == kNoId && it.newCategoryPath.empty() && t.amount.cents > 0) {
            if (auto* inc = ledger.findAccount("Income:Uncategorized")) it.counterAccountId = inc->id;
            else it.newCategoryPath = "Income:Uncategorized";
        }
        plan.items.push_back(it);
    }
    matchTransfers(ledger, plan, opt);
    return plan;
}

// ---------------------------------------------------------------- profiles

namespace {
Profile readProfile(Stmt& q) {
    Profile p;
    p.id = q.i64(0);
    p.name = q.str(1);
    p.signature = q.str(2);
    if (auto m = Mapping::deserialize(q.str(3))) p.mapping = *m;
    p.accountId = q.i64(4);
    p.lastUsed = q.i64(5);
    p.useCount = q.i32(6);
    return p;
}
const char* kProfileCols = "SELECT id,name,signature,mapping,account_id,last_used,use_count FROM csv_profiles ";
}  // namespace

std::vector<Profile> profiles(const Ledger& l) {
    std::vector<Profile> out;
    auto q = l.db().prepare(std::string(kProfileCols) + "ORDER BY last_used DESC, name COLLATE NOCASE");
    while (q.step()) out.push_back(readProfile(q));
    return out;
}

std::optional<Profile> profileBySignature(const Ledger& l, const std::string& signature) {
    auto q = l.db().prepare(std::string(kProfileCols) + "WHERE signature=?");
    q.bind(1, signature);
    if (q.step()) return readProfile(q);
    return std::nullopt;
}

std::optional<Profile> profileById(const Ledger& l, Id id) {
    auto q = l.db().prepare(std::string(kProfileCols) + "WHERE id=?");
    q.bind(1, id);
    if (q.step()) return readProfile(q);
    return std::nullopt;
}

Id saveProfile(Ledger& l, const Profile& p) {
    int64_t next = 1;
    {
        auto q = l.db().prepare("SELECT COALESCE(MAX(last_used),0)+1 FROM csv_profiles");
        if (q.step()) next = q.i64(0);
    }
    Id id = kNoId;
    if (auto old = profileBySignature(l, p.signature)) {
        auto q = l.db().prepare("UPDATE csv_profiles SET name=?,mapping=?,account_id=?,last_used=?,use_count=use_count+1 WHERE id=?");
        q.bindAll(p.name.empty() ? old->name : p.name, p.mapping.serialize(), p.accountId, next, old->id);
        q.run();
        id = old->id;
    } else {
        std::string name = p.name.empty() ? std::string("Imported format") : p.name;
        // keep names distinct: "Chase checking (2)"
        std::string base = name;
        for (int k = 2; !checkProfileName(l, name, kNoId).empty() && k < 100; ++k) name = base + " (" + std::to_string(k) + ")";
        auto q = l.db().prepare("INSERT INTO csv_profiles(name,signature,mapping,account_id,last_used,use_count) VALUES(?,?,?,?,?,1)");
        q.bindAll(name, p.signature, p.mapping.serialize(), p.accountId, next);
        q.run();
        id = l.db().lastInsertId();
    }
    l.touch();
    return id;
}

std::string checkProfileName(const Ledger& l, const std::string& name, Id self) {
    std::string t = trim(name);
    if (t.empty()) return "Type a name for the profile.";
    auto q = l.db().prepare("SELECT id FROM csv_profiles WHERE name=? COLLATE NOCASE AND id<>?");
    q.bindAll(t, self);
    if (q.step()) return "Another profile is already called \"" + t + "\".";
    return "";
}

void renameProfile(Ledger& l, Id id, const std::string& name) {
    auto q = l.db().prepare("UPDATE csv_profiles SET name=? WHERE id=?");
    q.bindAll(trim(name), id);
    q.run();
    l.touch();
}

void deleteProfile(Ledger& l, Id id) {
    auto q = l.db().prepare("DELETE FROM csv_profiles WHERE id=?");
    q.bind(1, id);
    q.run();
    l.touch();
}

}  // namespace tf::csv
