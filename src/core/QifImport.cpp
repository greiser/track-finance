#include "QifImport.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace tf {

namespace {

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

struct QifSplit {
    std::string category;
    std::string memo;
    std::string amount;  // the $ line as written (read through importAmount)
};

struct QifRecord {
    std::map<char, std::string> f;  // last value per field code (non-split fields)
    std::vector<QifSplit> splits;   // at most kMaxImportSplits
    bool tooManySplits = false;     // more split lines than that: the record is skipped
    bool has(char c) const { return f.count(c) != 0; }
    std::string get(char c) const {
        auto it = f.find(c);
        return it == f.end() ? std::string() : it->second;
    }
};

ClearState clearFrom(const std::string& c) {
    if (c.empty()) return ClearState::Uncleared;
    char ch = c[0];
    if (ch == 'X' || ch == 'x' || ch == 'R' || ch == 'r') return ClearState::Reconciled;
    if (ch == '*' || ch == 'c' || ch == 'C') return ClearState::Cleared;
    return ClearState::Uncleared;
}

struct AcctTypeInfo {
    AccountType type;
    AccountKind kind;
};

AcctTypeInfo qifAccountType(const std::string& t) {
    auto l = lower(t);
    if (l == "ccard" || l == "credit card") return {AccountType::Liability, AccountKind::CreditCard};
    if (l == "oth l" || l == "liability") return {AccountType::Liability, AccountKind::Loan};
    if (l == "cash") return {AccountType::Asset, AccountKind::Cash};
    if (l == "oth a" || l == "asset") return {AccountType::Asset, AccountKind::Generic};
    if (l == "invst" || l == "port" || l == "401(k)/403(b)") return {AccountType::Asset, AccountKind::Investment};
    return {AccountType::Asset, AccountKind::Bank};
}

struct PendingTransfer {
    Id txnId;
    Id otherSplitId;  // split in the "to" account awaiting its mirror record
};

}  // namespace

namespace {
// Windows-1252 for the bytes 0x80-0x9F (0: undefined there); 0xA0-0xFF are Latin-1.
const char32_t kCp1252[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
                              0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};

// Length of the well-formed UTF-8 sequence at i (0: not well-formed), its code point in cp.
size_t utf8At(const std::string& s, size_t i, char32_t& cp) {
    auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned char c = b(i);
    if (c < 0x80) {
        cp = c;
        return 1;
    }
    size_t n;
    unsigned char lo = 0x80, hi = 0xBF;
    if (c >= 0xC2 && c <= 0xDF) n = 2, cp = c & 0x1F;
    else if (c >= 0xE0 && c <= 0xEF) n = 3, cp = c & 0x0F, lo = c == 0xE0 ? 0xA0 : 0x80, hi = c == 0xED ? 0x9F : 0xBF;
    else if (c >= 0xF0 && c <= 0xF4) n = 4, cp = c & 0x07, lo = c == 0xF0 ? 0x90 : 0x80, hi = c == 0xF4 ? 0x8F : 0xBF;
    else return 0;
    if (i + n > s.size()) return 0;
    for (size_t k = 1; k < n; ++k) {
        unsigned char x = b(i + k);
        if (x < (k == 1 ? lo : 0x80) || x > (k == 1 ? hi : 0xBF)) return 0;
        cp = (cp << 6) | (x & 0x3F);
    }
    return n;
}

void putUtf8(std::string& o, char32_t cp) {
    if (cp < 0x80) o += static_cast<char>(cp);
    else if (cp < 0x800) o += static_cast<char>(0xC0 | (cp >> 6)), o += static_cast<char>(0x80 | (cp & 0x3F));
    else if (cp < 0x10000)
        o += static_cast<char>(0xE0 | (cp >> 12)), o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)), o += static_cast<char>(0x80 | (cp & 0x3F));
    else
        o += static_cast<char>(0xF0 | (cp >> 18)), o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)), o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)),
            o += static_cast<char>(0x80 | (cp & 0x3F));
}

// A character no QIF value may hold (see QifImport.h).
bool qifBreaking(char32_t cp) { return (cp < 0x20 && cp != '\t') || (cp >= 0x7F && cp <= 0x9F) || cp == 0x2028 || cp == 0x2029; }
}  // namespace

std::string qifValue(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        char32_t cp = 0;
        size_t n = utf8At(s, i, cp);
        const bool wellFormed = n != 0;
        if (!wellFormed) {  // not UTF-8: a Windows-1252 byte (0x80 and up)
            unsigned char c = static_cast<unsigned char>(s[i]);
            cp = c < 0xA0 ? kCp1252[c - 0x80] : c;
            if (cp == 0) cp = 0xFFFD;
            n = 1;
        }
        if (qifBreaking(cp)) {
            o += ' ';
            if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++n;  // CR LF: one space
        } else if (wellFormed) {
            o.append(s, i, n);
        } else {
            putUtf8(o, cp);
        }
        i += n;
    }
    return o;
}

std::vector<std::string> qifLines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    auto end = [&] {
        out.push_back(qifValue(cur));
        cur.clear();
    };
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '\n') end();
        else if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            end();
        } else cur += c;
    }
    if (!cur.empty()) end();
    return out;
}

void qifEachLine(const std::string& text, const std::function<void(std::string& line, size_t lineNo)>& fn) {
    size_t i = 0, no = 0;
    const size_t n = text.size();
    std::string line;
    while (i < n) {
        size_t e = text.find_first_of("\r\n", i);
        if (e == std::string::npos) e = n;
        ++no;
        checkImportLine(e - i, no);  // before anything is copied
        line = qifValue(text.substr(i, e - i));
        fn(line, no);
        if (e < n && text[e] == '\r' && e + 1 < n && text[e + 1] == '\n') ++e;
        i = e + 1;
    }
}

namespace {

enum class Mode { None, AccountList, Account, Category, Txn, Skip };

bool registerType(const std::string& lowerType) {
    return lowerType == "bank" || lowerType == "cash" || lowerType == "ccard" || lowerType == "oth a" || lowerType == "oth l";
}

// The section a header line starts. autoSwitch: inside !Option:AutoSwitch an !Account starts the
// account list. txnType: the register type of a transaction section ("Bank", ...).
Mode headerMode(const std::string& line, bool& autoSwitch, std::string& txnType) {
    auto l = lower(line);
    if (l.rfind("!option:autoswitch", 0) == 0) { autoSwitch = true; return Mode::AccountList; }
    if (l.rfind("!clear:autoswitch", 0) == 0) { autoSwitch = false; return Mode::None; }
    if (l.rfind("!account", 0) == 0) return autoSwitch ? Mode::AccountList : Mode::Account;
    if (l.rfind("!type:cat", 0) == 0) return Mode::Category;
    if (l.rfind("!type:", 0) == 0) {
        if (!registerType(lower(line.substr(6)))) return Mode::Skip;
        txnType = line.substr(6);
        return Mode::Txn;
    }
    return Mode::Skip;
}

// Streams a QIF's records: onHeader(line) for each "!" line, onRecord(record) for each record (at
// "^", at the next header, at the end). Refuses (std::runtime_error) a line longer than
// kMaxImportLineBytes and more than kMaxImportRecords records; split lines past kMaxImportSplits are
// not kept (the record says so: tooManySplits).
template <class OnHeader, class OnRecord>
void readQifRecords(const std::string& text, OnHeader onHeader, OnRecord onRecord) {
    QifRecord rec;
    bool inRecord = false;
    size_t records = 0;
    auto flush = [&] {
        if (inRecord && (!rec.f.empty() || !rec.splits.empty() || rec.tooManySplits)) {
            checkImportRecordCount(++records);
            onRecord(rec);
        }
        rec = QifRecord();
        inRecord = false;
    };
    qifEachLine(text, [&](std::string& raw, size_t) {
        std::string line = trim(raw);
        if (line.empty()) return;
        if (line[0] == '!') {
            flush();
            onHeader(line);
            return;
        }
        if (line[0] == '^') {
            flush();
            return;
        }
        inRecord = true;
        char code = line[0];
        std::string val = line.substr(1);
        if (code == 'S') {
            if (rec.splits.size() >= kMaxImportSplits) rec.tooManySplits = true;
            else rec.splits.push_back(QifSplit{val, "", ""});
        } else if (code == 'E') {
            if (!rec.splits.empty() && !rec.tooManySplits) rec.splits.back().memo = val;
        } else if (code == '$') {
            if (!rec.splits.empty() && !rec.tooManySplits) rec.splits.back().amount = val;
        } else {
            rec.f[code] = val;
        }
    });
    flush();
}

size_t nameDepth(const std::string& s) { return 1 + static_cast<size_t>(std::count(s.begin(), s.end(), ':')); }

// "Food:Groceries/Class" -> "Food:Groceries"; "[Checking]/Class" -> "[Checking]"
std::string withoutClass(const std::string& s) {
    std::string t = trim(s);
    if (auto slash = t.find('/'); slash != std::string::npos && (t.empty() || t.front() != '[' || t.find(']') < slash))
        t = trim(t.substr(0, slash));
    return t;
}

std::string bareName(const std::string& s) {  // a category, or the account of "[Account]"
    std::string t = withoutClass(s);
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') t = trim(t.substr(1, t.size() - 2));
    return t;
}

// Why a transaction record is skipped ("" when it can be imported); else its date and its amount on
// the account (T, else U, else the splits' sum). Every number goes through the import bounds: a value
// that can't be read ("1E5") or is too large is never taken as 0.00.
std::string txnProblem(const QifRecord& r, Date& date, Money& total) {
    if (r.tooManySplits) return "it has more than " + std::to_string(kMaxImportSplits) + " splits";
    auto d = Date::parse(r.get('D'));
    if (!d) return "the date can't be read";
    date = *d;
    ImportAmount t = importAmount(r.has('T') ? r.get('T') : r.has('U') ? r.get('U') : std::string());
    if (t.status == ImportValue::Unreadable) return "the amount can't be read";
    if (t.status == ImportValue::TooLarge) return "the amount is too large";
    Money sum;  // at most kMaxImportSplits x kMaxImportCents: far inside Money's range
    for (auto& sp : r.splits) {
        ImportAmount a = importAmount(sp.amount);
        if (a.status == ImportValue::Unreadable) return "a split's amount can't be read";
        if (a.status == ImportValue::TooLarge) return "a split's amount is too large";
        if (a.ok()) sum += a.value;
    }
    if (!importableCents(sum)) return "the amount is too large";
    total = t.ok() ? t.value : sum;
    auto tooDeep = [](const std::string& s) { return nameDepth(bareName(s)) > kMaxImportDepth; };
    bool deep = tooDeep(r.get('L'));
    for (auto& sp : r.splits) deep = deep || tooDeep(sp.category);
    if (deep) return "a category or account name has more than " + std::to_string(kMaxImportDepth) + " levels";
    return {};
}

// What one pass over a whole-book QIF learns without a book (scanQifBook), and the refusals both
// passes share.
class Scanner {
public:
    QifBookScan run(const std::string& text) {
        readQifRecords(
            text, [&](const std::string& line) { mode = headerMode(line, autoSwitch, txnType); },
            [&](const QifRecord& r) { record(r); });
        out.notes = skips.notes();
        return out;
    }

private:
    void name(const std::string& n) {
        std::string k = lower(trim(n));
        if (k.empty()) return;
        names.insert(std::hash<std::string>{}(k));
        checkImportCount(names.size(), kMaxImportAccounts, "accounts and categories");
    }
    void record(const QifRecord& r) {
        ++out.records;
        switch (mode) {
            case Mode::AccountList:
            case Mode::Account:
                name(r.get('N'));
                accountBad = nameDepth(trim(r.get('N'))) > kMaxImportDepth;
                break;
            case Mode::Category:
                name(r.get('N'));
                break;
            case Mode::Txn: {
                checkImportItemCount(++out.transactions);
                if (accountBad) {
                    skips.add("its account's name has more than " + std::to_string(kMaxImportDepth) + " levels");
                    break;
                }
                Date d;
                Money t;
                if (auto why = txnProblem(r, d, t); !why.empty()) {
                    skips.add(why);
                    break;
                }
                name(bareName(r.get('L')));
                for (auto& sp : r.splits) name(bareName(sp.category));
                break;
            }
            default:
                break;
        }
    }
    QifBookScan out;
    ImportSkips skips;
    Mode mode = Mode::None;
    bool autoSwitch = false, accountBad = false;
    std::string txnType;
    std::unordered_set<size_t> names;
};

class Importer {
public:
    Importer(Ledger& l, const QifImportOptions& o) : L(l), opt(o) {}

    QifImportResult run(const std::string& text) {
        // refusals first, before anything is written: lines, records, transactions, splits, names
        Scanner().run(text);
        DbTxn tx(L.db());
        readQifRecords(
            text, [&](const std::string& line) { header(line); }, [&](const QifRecord& r) { flush(r); });
        auto notes = skips.notes();
        res.warnings.insert(res.warnings.begin(), notes.begin(), notes.end());
        tx.commit();
        L.touch();
        return res;
    }

private:
    void header(const std::string& line) {
        std::string type;
        mode = headerMode(line, autoSwitch, type);
        if (mode == Mode::Txn) {
            curType = type;
            if (current == kNoId && !currentBad) current = accountFor(opt.defaultAccountName, type);
        } else if (mode == Mode::Skip && lower(line).rfind("!type:", 0) == 0) {
            if (skippedSections.insert(lower(line)).second) res.warnings.push_back("skipped unsupported section " + line);
        }
    }

    Id accountFor(const std::string& name, const std::string& qifType) {
        auto key = lower(name);
        if (auto it = qifAccounts.find(key); it != qifAccounts.end()) return it->second;
        auto info = qifAccountType(qifType);
        std::string full = std::string(Ledger::rootName(info.type)) + ":" + name;
        bool existed = L.findAccount(full) != nullptr;
        Id id = L.ensureAccount(full, info.type, info.kind);
        if (!existed) created();
        if (!existed) ++res.accountsCreated;
        qifAccounts[key] = id;
        return id;
    }

    // every account or category the file creates is an account in the book
    void created() { checkImportCount(++createdCount, kMaxImportAccounts, "accounts and categories"); }

    void flush(const QifRecord& r) {
        switch (mode) {
            case Mode::AccountList:
            case Mode::Account: {
                auto name = r.get('N');
                if (name.empty()) return;
                if (nameDepth(trim(name)) > kMaxImportDepth) {
                    // its records are skipped (Scanner says so), never filed into the account before
                    current = kNoId;
                    currentBad = true;
                    return;
                }
                currentBad = false;
                Id id = accountFor(name, r.has('T') ? r.get('T') : opt.defaultAccountType);
                if (r.has('D')) {
                    if (auto a = L.account(id); a && a->description.empty()) {
                        Account copy = *a;
                        copy.description = r.get('D');
                        L.updateAccount(copy);
                    }
                }
                current = id;
                break;
            }
            case Mode::Category: {
                auto name = r.get('N');
                if (name.empty()) return;
                catIsIncome[lower(name)] = r.has('I');
                break;
            }
            case Mode::Txn:
                txn(r);
                break;
            default:
                break;
        }
    }

    // Resolve a category string ("Food:Groceries", "Food:Groceries/Class") to an account.
    Id category(std::string cat, Money amountOnAccount) {
        if (auto slash = cat.find('/'); slash != std::string::npos) cat = cat.substr(0, slash);
        cat = trim(cat);
        if (cat.empty()) return uncategorized(amountOnAccount);
        auto key = lower(cat);
        if (auto it = catCache.find(key); it != catCache.end()) return it->second;
        // Already a full path?
        auto root = cat.substr(0, cat.find(':'));
        if (auto t = accountTypeFromName(root); t && cat.find(':') != std::string::npos) {
            bool existed = L.findAccount(cat) != nullptr;
            Id id = L.ensureAccount(cat, *t);
            if (!existed) created();
            catCache[key] = id;
            return id;
        }
        bool income;
        if (auto it = catIsIncome.find(key); it != catIsIncome.end()) income = it->second;
        else income = amountOnAccount.cents > 0;
        std::string full = std::string(income ? "Income:" : "Expenses:") + cat;
        bool existed = L.findAccount(full) != nullptr;
        Id id = L.ensureAccount(full, income ? AccountType::Income : AccountType::Expense);
        if (!existed) {
            created();
            ++res.categoriesCreated;
        }
        catCache[key] = id;
        return id;
    }

    Id uncategorized(Money amountOnAccount) {
        (void)amountOnAccount;
        return L.ensureAccount("Expenses:Uncategorized", AccountType::Expense);
    }

    Id openingBalances() { return L.ensureAccount("Equity:Opening Balances", AccountType::Equity); }

    static bool isTransfer(const std::string& s, std::string& name) {
        auto t = trim(s);
        if (auto slash = t.find('/'); slash != std::string::npos && t.find(']') < slash) t = t.substr(0, slash);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            name = t.substr(1, t.size() - 2);
            return true;
        }
        return false;
    }

    std::string pendKey(Id from, Id to, Date d, Money amountOnFrom) {
        return std::to_string(from) + "|" + std::to_string(to) + "|" + std::to_string(d.ymd) + "|" + std::to_string(amountOnFrom.cents);
    }

    void txn(const QifRecord& r) {
        ++res.recordsRead;
        if (current == kNoId) {
            skips.add("its account's name has more than " + std::to_string(kMaxImportDepth) + " levels");
            return;
        }
        Date date;
        Money amt;  // amount on this account
        if (auto why = txnProblem(r, date, amt); !why.empty()) {
            skips.add(why);
            return;
        }
        // Liability/asset registers both use "amount on this account" sign in QIF:
        // positive = money into the account (deposit / card payment), which is a debit for both.
        ClearState cs = clearFrom(r.get('C'));
        Id acct = current;
        std::string lcat = r.get('L');

        // Mirror of a transfer already recorded from the other side?
        std::string xname;
        if (r.splits.empty() && isTransfer(lcat, xname)) {
            Id other = (isSelf(xname, acct)) ? kNoId : accountFor(xname, "Bank");
            if (other != kNoId) {
                auto key = pendKey(other, acct, date, -amt);
                auto it = pending.find(key);
                if (it != pending.end() && !it->second.empty()) {
                    PendingTransfer p = it->second.back();
                    it->second.pop_back();
                    if (cs != ClearState::Uncleared) L.setSplitState(p.otherSplitId, cs);
                    ++res.transfersPaired;
                    return;
                }
            }
        }

        Transaction t;
        t.date = date;
        t.num = r.get('N');
        t.payee = r.get('P');
        t.memo = r.get('M');
        Split mine;
        mine.accountId = acct;
        mine.amount = amt;
        mine.state = cs;
        t.splits.push_back(mine);
        std::vector<std::pair<size_t, Id>> transferSplits;  // (split index, other account)
        if (r.splits.empty()) {
            Split s;
            s.amount = -amt;
            if (isTransfer(lcat, xname)) {
                if (isSelf(xname, acct)) {
                    s.accountId = openingBalances();
                } else {
                    s.accountId = accountFor(xname, "Bank");
                    transferSplits.emplace_back(1, s.accountId);
                }
            } else {
                s.accountId = category(lcat, amt);
            }
            t.splits.push_back(s);
        } else {
            Money sum;
            for (auto& qs : r.splits) {
                Split s;
                ImportAmount ia = importAmount(qs.amount);  // checked by txnProblem: Ok or Missing
                Money a = ia.ok() ? ia.value : Money();
                sum += a;
                s.amount = -a;
                s.memo = qs.memo;
                if (isTransfer(qs.category, xname)) {
                    if (isSelf(xname, acct)) {
                        s.accountId = openingBalances();
                    } else {
                        s.accountId = accountFor(xname, "Bank");
                        transferSplits.emplace_back(t.splits.size(), s.accountId);
                    }
                } else {
                    s.accountId = category(qs.category, a);
                }
                t.splits.push_back(s);
            }
            if (sum != amt) {
                Split s;
                s.amount = sum - amt;
                s.accountId = L.ensureAccount("Expenses:Imbalance", AccountType::Expense);
                s.memo = "QIF split total mismatch";
                t.splits.push_back(s);
                res.warnings.push_back("split total mismatch on " + date.iso() + " " + t.payee);
            }
        }
        L.addTransaction(t);
        ++res.transactionsCreated;
        for (auto& [idx, other] : transferSplits) {
            // The mirror record (in `other`) will carry amount = -(split amount on acct side)...
            // i.e. amountOnFrom == amount flowing on acct for that leg == -t.splits[idx].amount.
            pending[pendKey(acct, other, date, -t.splits[idx].amount)].push_back({t.id, t.splits[idx].id});
        }
    }

    // "[Checking]" in Checking's own register (an opening balance). Nested accounts are named by
    // their path below the root ("[Bank:Checking]").
    bool isSelf(const std::string& xname, Id acct) {
        if (lower(xname) == lower(nameOf(acct))) return true;
        auto it = qifAccounts.find(lower(xname));
        return it != qifAccounts.end() && it->second == acct;
    }

    std::string nameOf(Id acct) {
        auto a = L.account(acct);
        return a ? a->name : std::string();
    }

    Ledger& L;
    QifImportOptions opt;
    QifImportResult res;
    ImportSkips skips;
    Mode mode = Mode::None;
    bool autoSwitch = false;
    Id current = kNoId;
    bool currentBad = false;  // the current !Account's name can't be used: its records are skipped
    size_t createdCount = 0;
    std::string curType;
    std::set<std::string> skippedSections;
    std::unordered_map<std::string, Id> qifAccounts;
    std::unordered_map<std::string, bool> catIsIncome;
    std::unordered_map<std::string, Id> catCache;
    std::unordered_map<std::string, std::vector<PendingTransfer>> pending;
};

}  // namespace

QifBookScan scanQifBook(const std::string& text) { return Scanner().run(text); }

QifImportResult importQifText(Ledger& ledger, const std::string& text, const QifImportOptions& opt) {
    Importer imp(ledger, opt);
    return imp.run(text);
}

QifImportResult importQifFile(Ledger& ledger, const std::string& path, const QifImportOptions& opt) {
    return importQifText(ledger, readImportFile(path), opt);
}

}  // namespace tf

namespace tf {

std::optional<OfxStatement> qifAsStatement(const std::string& text) {
    OfxStatement st;
    std::string type;
    bool inTxn = false, any = false, book = false;
    ImportSkips skips;
    QifRecord rec;
    bool hasSplits = false;  // split lines: a whole book's record (never kept: no allocation per line)
    size_t records = 0;
    std::map<std::string, int> seen;
    auto flush = [&]() -> bool {
        if (!inTxn || (rec.f.empty() && !hasSplits)) return true;
        if (hasSplits) return false;  // split records keep their lines in a whole-book import
        checkImportRecordCount(++records);
        auto date = Date::parse(rec.get('D'));
        ImportAmount amt = importAmount(rec.has('T') ? rec.get('T') : rec.get('U'));
        if (!date || !date->plausible()) {
            skips.add("the date can't be read");
            return true;
        }
        if (!amt.ok()) {
            if (amt.status == ImportValue::Missing) skips.add("it has no amount");
            else skips.amount(amt.status);
            return true;
        }
        checkImportItemCount(st.txns.size() + 1);
        OfxTxn t;
        t.posted = *date;
        t.amount = amt.value;
        t.checkNum = rec.get('N');
        t.name = rec.get('P');
        t.memo = rec.get('M');
        std::string l = trim(rec.get('L'));
        if (!l.empty() && l.front() != '[') t.category = l.substr(0, l.find('/'));
        // a stable id from what the record says (the 2nd identical record of a day is another item)
        std::string key = date->iso() + "|" + std::to_string(amt.value.cents) + "|" + t.name + "|" + t.checkNum;
        int n = ++seen[key];
        uint64_t h = 1469598103934665603ULL;
        for (char c : key + "|" + std::to_string(n)) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
        char buf[24];
        std::snprintf(buf, sizeof buf, "qif:%016llx", static_cast<unsigned long long>(h));
        t.fitid = buf;
        st.txns.push_back(t);
        any = true;
        return true;
    };
    qifEachLine(text, [&](std::string& raw, size_t) {
        if (book) return;
        std::string line = trim(raw);
        if (line.empty()) return;
        if (line[0] == '!') {
            if (!flush()) { book = true; return; }
            rec = QifRecord();
            hasSplits = false;
            auto l = lower(line);
            if (l.rfind("!type:", 0) != 0 || l.rfind("!type:cat", 0) == 0) { book = true; return; }  // accounts, lists: a book
            std::string t = l.substr(6);
            if (!registerType(t)) { book = true; return; }
            if (!type.empty() && type != t) { book = true; return; }  // two registers: a book
            type = t;
            inTxn = true;
            return;
        }
        if (line[0] == '^') {
            if (!flush()) { book = true; return; }
            rec = QifRecord();
            hasSplits = false;
            return;
        }
        if (!inTxn) { book = true; return; }
        if (line[0] == 'S' || line[0] == 'E' || line[0] == '$') hasSplits = true;
        else rec.f[line[0]] = line.substr(1);
    });
    if (book || !flush() || !any) return std::nullopt;
    st.notes = skips.notes();
    st.creditCard = type == "ccard";
    st.acctType = st.creditCard ? "CREDITCARD" : type == "oth l" ? "CREDITLINE" : "CHECKING";
    st.start = st.end = st.txns.front().posted;
    for (auto& t : st.txns) {
        st.start = std::min(st.start, t.posted);
        st.end = std::max(st.end, t.posted);
    }
    return st;
}

}  // namespace tf
