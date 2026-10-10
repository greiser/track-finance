#include "QifExport.h"
#include "QifImport.h"

#include <map>
#include <set>
#include <unordered_map>

namespace tf {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Path below the root: "Assets:Brokerage:VTI" -> "Brokerage:VTI".
std::string relPath(const Account& a) {
    auto p = a.fullName.find(':');
    return p == std::string::npos ? a.fullName : a.fullName.substr(p + 1);
}

const char* qifType(const Account& a) {
    if (a.type == AccountType::Liability) return a.kind == AccountKind::CreditCard ? "CCard" : "Oth L";
    switch (a.kind) {
        case AccountKind::Bank: return "Bank";
        case AccountKind::Cash: return "Cash";
        default: return "Oth A";
    }
}

// Every value written: no character any QIF reader could take for a line or record break or a
// terminator (qifValue, the rule the importer reads by; QifImport.h). Every value follows its
// field letter, so a line can never start with '^' or '!' from a value either.
std::string oneLine(const std::string& s) { return qifValue(s); }

// A category or account name inside an L / S field, where QIF gives '/' (class), '[' and ']'
// (transfer) a meaning: "Food/Dining" would come back as Food, a category named "[Savings]" as a
// transfer to the Savings account. They are written as look-alikes that carry no meaning.
std::string qifName(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '/') o += "\xE2\x88\x95";  // DIVISION SLASH
        else if (c == '[') o += '(';
        else if (c == ']') o += ')';
        else if (c == '|') o += "\xC2\xA6";  // BROKEN BAR (some readers split on '|')
        else o += c;
    }
    return oneLine(o);
}

std::string qifDate(Date d) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d/%02d/%04d", d.month(), d.day(), d.year());
    return buf;
}

const char* clearMark(ClearState s) {
    switch (s) {
        case ClearState::Reconciled: return "X";
        case ClearState::Cleared: return "*";
        default: return "";
    }
}

bool isRegister(const Account* a) { return a && a->parentId != kNoId && (a->type == AccountType::Asset || a->type == AccountType::Liability); }

}  // namespace

QifExportResult exportQif(const Ledger& l) {
    QifExportResult res;
    std::string& out = res.text;
    // register accounts in book order
    std::vector<const Account*> regs;
    std::unordered_map<Id, int> regOrder;
    for (auto& a : l.accounts())
        if (isRegister(&a)) {
            regOrder[a.id] = static_cast<int>(regs.size());
            regs.push_back(&a);
            if (a.kind == AccountKind::Security) ++res.holdings;
        }
    // category names: relative path, unless it collides between income and expense or starts
    // with a word the importer reads as a root ("Income:...")
    std::map<std::string, int> relCount;
    for (auto& a : l.accounts())
        if (a.parentId != kNoId && (a.type == AccountType::Income || a.type == AccountType::Expense)) ++relCount[lower(relPath(a))];
    auto catLabel = [&](const Account& a) -> std::string {
        std::string rel = relPath(a);
        std::string first = rel.substr(0, rel.find(':'));
        if (relCount[lower(rel)] > 1 || accountTypeFromName(first)) return qifName(a.fullName);
        return qifName(rel);
    };

    // account list
    out += "!Option:AutoSwitch\n!Account\n";
    for (auto* a : regs) {
        out += "N" + qifName(relPath(*a)) + "\nT" + qifType(*a) + "\n";
        if (!a->description.empty()) out += "D" + oneLine(a->description) + "\n";
        out += "^\n";
        ++res.accounts;
    }
    out += "!Clear:AutoSwitch\n";
    // categories
    out += "!Type:Cat\n";
    for (auto& a : l.accounts()) {
        if (a.parentId == kNoId || (a.type != AccountType::Income && a.type != AccountType::Expense)) continue;
        std::string lbl = catLabel(a);
        if (lbl == qifName(a.fullName)) continue;  // written by full path; the importer files it by its root
        out += "N" + oneLine(lbl) + "\n";
        if (!a.description.empty()) out += "D" + oneLine(a.description) + "\n";
        out += a.type == AccountType::Income ? "I\n" : "E\n";
        out += "^\n";
        ++res.categories;
    }

    // every transaction once; which register writes it in full
    auto txns = l.transactions();
    std::unordered_map<Id, std::vector<size_t>> byAccount;  // register -> txn indices (date order)
    std::vector<Id> primary(txns.size(), kNoId);
    for (size_t i = 0; i < txns.size(); ++i) {
        auto& t = txns[i];
        int best = -1;
        std::set<Id> touched;
        for (auto& s : t.splits) {
            auto* a = l.account(s.accountId);
            if (!isRegister(a)) continue;
            touched.insert(a->id);
            int o = regOrder[a->id];
            if (best < 0 || o < best) best = o;
        }
        if (best < 0) {
            ++res.skipped;
            continue;
        }
        primary[i] = regs[static_cast<size_t>(best)]->id;
        for (Id a : touched) byAccount[a].push_back(i);
    }

    auto label = [&](const Account* reg, const Split& s, size_t splitsInTxn) -> std::string {
        auto* a = l.account(s.accountId);
        if (!a) return {};
        if (isRegister(a)) return "[" + qifName(relPath(*a)) + "]";
        if (a->type == AccountType::Equity) {
            if (lower(a->fullName) == "equity:opening balances" && splitsInTxn >= 2) return "[" + qifName(relPath(*reg)) + "]";
            return qifName(a->fullName);
        }
        return catLabel(*a);
    };

    for (auto* reg : regs) {
        out += "!Account\nN" + qifName(relPath(*reg)) + "\nT" + qifType(*reg) + "\n^\n";
        out += std::string("!Type:") + qifType(*reg) + "\n";
        auto it = byAccount.find(reg->id);
        if (it == byAccount.end()) continue;
        for (size_t i : it->second) {
            auto& t = txns[i];
            Money mine;
            int mineCount = 0;
            ClearState st = ClearState::Uncleared;
            std::string mineMemo;
            for (auto& s : t.splits)
                if (s.accountId == reg->id) {
                    if (mineCount == 0) {
                        st = s.state;
                        mineMemo = s.memo;
                    }
                    mine += s.amount;
                    ++mineCount;
                }
            bool full = primary[i] == reg->id;
            if (!full && mineCount != 1) continue;  // the importer could not pair this mirror; the full record has it
            out += "D" + qifDate(t.date) + "\n";
            out += "T" + mine.toPlain() + "\n";
            if (*clearMark(st)) out += std::string("C") + clearMark(st) + "\n";
            if (!t.num.empty()) out += "N" + oneLine(t.num) + "\n";
            if (!t.payee.empty()) out += "P" + oneLine(t.payee) + "\n";
            std::string memo = t.memo.empty() ? mineMemo : t.memo;
            if (!memo.empty()) out += "M" + oneLine(memo) + "\n";
            if (full) {
                std::vector<const Split*> others;
                for (auto& s : t.splits)
                    if (s.accountId != reg->id) others.push_back(&s);
                if (others.size() == 1 && others[0]->memo.empty()) {
                    out += "L" + oneLine(label(reg, *others[0], t.splits.size())) + "\n";
                } else {
                    for (auto* s : others) {
                        out += "S" + oneLine(label(reg, *s, t.splits.size())) + "\n";
                        if (!s->memo.empty()) out += "E" + oneLine(s->memo) + "\n";
                        out += "$" + (-s->amount).toPlain() + "\n";
                    }
                }
                ++res.transactions;
            } else {
                auto* p = l.account(primary[i]);
                out += "L[" + qifName(p ? relPath(*p) : std::string()) + "]\n";
                ++res.mirrors;
            }
            out += "^\n";
        }
    }
    // Defense in depth: the whole output once more through the importer's own rule. Every line
    // ends at LF and holds nothing qifValue would change, so this is a no-op unless a field above
    // was missed.
    std::string checked;
    checked.reserve(out.size());
    for (auto& line : qifLines(out)) checked += line + "\n";
    out = std::move(checked);
    return res;
}

}  // namespace tf
