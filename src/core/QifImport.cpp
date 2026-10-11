#include "QifImport.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>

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
    std::optional<Money> amount;
};

struct QifRecord {
    std::map<char, std::string> f;  // last value per field code (non-split fields)
    std::vector<QifSplit> splits;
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

namespace {

class Importer {
public:
    Importer(Ledger& l, const QifImportOptions& o) : L(l), opt(o) {}

    QifImportResult run(const std::string& text) {
        DbTxn tx(L.db());
        QifRecord rec;
        bool inRecord = false;
        for (std::string line : qifLines(text)) {
            line = trim(line);
            if (line.empty()) continue;
            if (line[0] == '!') {
                if (inRecord) flush(rec);
                rec = QifRecord();
                inRecord = false;
                header(line);
                continue;
            }
            if (line[0] == '^') {
                flush(rec);
                rec = QifRecord();
                inRecord = false;
                continue;
            }
            inRecord = true;
            char code = line[0];
            std::string val = line.substr(1);
            if (code == 'S') {
                rec.splits.push_back(QifSplit{val, "", std::nullopt});
            } else if (code == 'E' && !rec.splits.empty()) {
                rec.splits.back().memo = val;
            } else if (code == '$' && !rec.splits.empty()) {
                rec.splits.back().amount = Money::parse(val);
            } else {
                rec.f[code] = val;
            }
        }
        if (inRecord) flush(rec);
        tx.commit();
        L.touch();
        return res;
    }

private:
    enum class Mode { None, AccountList, Account, Category, Txn, Skip };

    void header(const std::string& line) {
        auto l = lower(line);
        if (l.rfind("!option:autoswitch", 0) == 0) { autoSwitch = true; mode = Mode::AccountList; return; }
        if (l.rfind("!clear:autoswitch", 0) == 0) { autoSwitch = false; mode = Mode::None; return; }
        if (l.rfind("!account", 0) == 0) { mode = autoSwitch ? Mode::AccountList : Mode::Account; return; }
        if (l.rfind("!type:cat", 0) == 0) { mode = Mode::Category; return; }
        if (l.rfind("!type:", 0) == 0) {
            std::string t = line.substr(6);
            auto lt = lower(t);
            if (lt == "bank" || lt == "cash" || lt == "ccard" || lt == "oth a" || lt == "oth l") {
                mode = Mode::Txn;
                curType = t;
                if (current == kNoId) current = accountFor(opt.defaultAccountName, t);
            } else {
                mode = Mode::Skip;
                res.warnings.push_back("skipped unsupported section " + line);
            }
            return;
        }
        mode = Mode::Skip;
    }

    Id accountFor(const std::string& name, const std::string& qifType) {
        auto key = lower(name);
        if (auto it = qifAccounts.find(key); it != qifAccounts.end()) return it->second;
        auto info = qifAccountType(qifType);
        std::string full = std::string(Ledger::rootName(info.type)) + ":" + name;
        bool existed = L.findAccount(full) != nullptr;
        Id id = L.ensureAccount(full, info.type, info.kind);
        if (!existed) ++res.accountsCreated;
        qifAccounts[key] = id;
        return id;
    }

    void flush(const QifRecord& r) {
        if (r.f.empty() && r.splits.empty()) return;
        switch (mode) {
            case Mode::AccountList:
            case Mode::Account: {
                auto name = r.get('N');
                if (name.empty()) return;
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
            Id id = L.ensureAccount(cat, *t);
            catCache[key] = id;
            return id;
        }
        bool income;
        if (auto it = catIsIncome.find(key); it != catIsIncome.end()) income = it->second;
        else income = amountOnAccount.cents > 0;
        std::string full = std::string(income ? "Income:" : "Expenses:") + cat;
        bool existed = L.findAccount(full) != nullptr;
        Id id = L.ensureAccount(full, income ? AccountType::Income : AccountType::Expense);
        if (!existed) ++res.categoriesCreated;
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
        auto date = Date::parse(r.get('D'));
        if (!date) {
            res.warnings.push_back("bad date '" + r.get('D') + "' skipped");
            return;
        }
        std::optional<Money> total = r.has('T') ? Money::parse(r.get('T')) : (r.has('U') ? Money::parse(r.get('U')) : std::nullopt);
        if (!total) {
            Money s;
            for (auto& sp : r.splits) s += sp.amount.value_or(Money());
            total = s;
        }
        // Liability/asset registers both use "amount on this account" sign in QIF:
        // positive = money into the account (deposit / card payment), which is a debit for both.
        Money amt = *total;
        ClearState cs = clearFrom(r.get('C'));
        Id acct = current;
        std::string lcat = r.get('L');

        // Mirror of a transfer already recorded from the other side?
        std::string xname;
        if (r.splits.empty() && isTransfer(lcat, xname)) {
            Id other = (isSelf(xname, acct)) ? kNoId : accountFor(xname, "Bank");
            if (other != kNoId) {
                auto key = pendKey(other, acct, *date, -amt);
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
        t.date = *date;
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
                Money a = qs.amount.value_or(Money());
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
                res.warnings.push_back("split total mismatch on " + date->iso() + " " + t.payee);
            }
        }
        L.addTransaction(t);
        ++res.transactionsCreated;
        for (auto& [idx, other] : transferSplits) {
            // The mirror record (in `other`) will carry amount = -(split amount on acct side)...
            // i.e. amountOnFrom == amount flowing on acct for that leg == -t.splits[idx].amount.
            pending[pendKey(acct, other, *date, -t.splits[idx].amount)].push_back({t.id, t.splits[idx].id});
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
    Mode mode = Mode::None;
    bool autoSwitch = false;
    Id current = kNoId;
    std::string curType;
    std::unordered_map<std::string, Id> qifAccounts;
    std::unordered_map<std::string, bool> catIsIncome;
    std::unordered_map<std::string, Id> catCache;
    std::unordered_map<std::string, std::vector<PendingTransfer>> pending;
};

}  // namespace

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
    bool inTxn = false, any = false;
    int huge = 0;
    QifRecord rec;
    std::map<std::string, int> seen;
    auto flush = [&]() -> bool {
        if (!inTxn || (rec.f.empty() && rec.splits.empty())) return true;
        if (!rec.splits.empty()) return false;  // split records keep their lines in a whole-book import
        auto date = Date::parse(rec.get('D'));
        auto amt = Money::parse(rec.has('T') ? rec.get('T') : rec.get('U'));
        if (!date || !date->plausible() || !amt) return true;
        if (amt->cents > kMaxImportCents || amt->cents < -kMaxImportCents) {  // beyond any real statement
            ++huge;
            return true;
        }
        checkImportItemCount(st.txns.size() + 1);
        OfxTxn t;
        t.posted = *date;
        t.amount = *amt;
        t.checkNum = rec.get('N');
        t.name = rec.get('P');
        t.memo = rec.get('M');
        std::string l = trim(rec.get('L'));
        if (!l.empty() && l.front() != '[') t.category = l.substr(0, l.find('/'));
        // a stable id from what the record says (the 2nd identical record of a day is another item)
        std::string key = date->iso() + "|" + std::to_string(amt->cents) + "|" + t.name + "|" + t.checkNum;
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
    for (std::string line : qifLines(text)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line[0] == '!') {
            if (!flush()) return std::nullopt;
            rec = QifRecord();
            auto l = lower(line);
            if (l.rfind("!type:", 0) != 0 || l.rfind("!type:cat", 0) == 0) return std::nullopt;  // accounts, lists: a book
            std::string t = l.substr(6);
            if (t != "bank" && t != "cash" && t != "ccard" && t != "oth a" && t != "oth l") return std::nullopt;
            if (!type.empty() && type != t) return std::nullopt;  // two registers: a book
            type = t;
            inTxn = true;
            continue;
        }
        if (line[0] == '^') {
            if (!flush()) return std::nullopt;
            rec = QifRecord();
            continue;
        }
        if (!inTxn) return std::nullopt;
        if (line[0] == 'S' || line[0] == 'E' || line[0] == '$') rec.splits.push_back({});
        else rec.f[line[0]] = line.substr(1);
    }
    if (!flush() || !any) return std::nullopt;
    if (huge) st.notes.push_back("Skipped " + std::to_string(huge) + " transaction" + (huge == 1 ? "" : "s") + ": the amount is too large.");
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
