#include "Find.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace tf {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// Words and "quoted phrases", lower-cased.
std::vector<std::string> tokens(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    auto flush = [&] {
        auto t = trim(cur);
        if (!t.empty()) out.push_back(lower(t));
        cur.clear();
    };
    for (char ch : text) {
        if (ch == '"') {
            flush();
            quoted = !quoted;
        } else if (!quoted && std::isspace(static_cast<unsigned char>(ch))) {
            flush();
        } else {
            cur += ch;
        }
    }
    flush();
    return out;
}

bool isRegisterType(AccountType t) { return t == AccountType::Asset || t == AccountType::Liability; }

std::string escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '%') o += "%25";
        else if (c == '\n') o += "%0A";
        else if (c == '\r') o += "%0D";
        else o += c;
    }
    return o;
}

std::string unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            std::string hex = s.substr(i + 1, 2);
            if (hex.size() == 2 && std::isxdigit(static_cast<unsigned char>(hex[0])) && std::isxdigit(static_cast<unsigned char>(hex[1]))) {
                o += static_cast<char>(std::stoi(hex, nullptr, 16));
                i += 2;
                continue;
            }
        }
        o += s[i];
    }
    return o;
}

std::string joinIds(const std::vector<Id>& ids) {
    std::string s;
    for (auto id : ids) s += (s.empty() ? "" : ",") + std::to_string(id);
    return s;
}

std::vector<Id> splitIds(const std::string& s) {
    std::vector<Id> out;
    std::stringstream ss(s);
    std::string part;
    while (std::getline(ss, part, ','))
        if (!trim(part).empty()) out.push_back(std::stoll(trim(part)));
    return out;
}

}  // namespace

const char* datePresetLabel(DatePreset p) {
    switch (p) {
        case DatePreset::Any: return "Any date";
        case DatePreset::ThisMonth: return "This month";
        case DatePreset::LastMonth: return "Last month";
        case DatePreset::YearToDate: return "Year to date";
        case DatePreset::ThisYear: return "This year";
        case DatePreset::LastYear: return "Last year";
        case DatePreset::Last12Months: return "Last 12 months";
        case DatePreset::Custom: return "Custom range";
    }
    return "?";
}

const char* amountOpLabel(AmountOp op) {
    switch (op) {
        case AmountOp::Any: return "Any amount";
        case AmountOp::Equal: return "Equals";
        case AmountOp::Between: return "Between";
        case AmountOp::Greater: return "More than";
        case AmountOp::Less: return "Less than";
    }
    return "?";
}

bool FindCriteria::textActive() const {
    return !tokens(text).empty() && (inPayee || inMemo || inCategory || inNum);
}

int FindCriteria::activeCount() const {
    return (textActive() ? 1 : 0) + (amountActive() ? 1 : 0) + (dateActive() ? 1 : 0) + (accounts.empty() ? 0 : 1) +
           (categories.empty() ? 0 : 1) + (statusActive() ? 1 : 0) + (kindActive() ? 1 : 0) +
           (attachActive() ? 1 : 0);
}

std::pair<Date, Date> resolveDates(const FindCriteria& c, Date today) {
    const Date lo(0), hi(99991231);
    int y = today.year();
    switch (c.datePreset) {
        case DatePreset::Any: return {lo, hi};
        case DatePreset::ThisMonth: return {today.firstOfMonth(), today.lastOfMonth()};
        case DatePreset::LastMonth: {
            Date m = today.firstOfMonth().addMonths(-1);
            return {m, m.lastOfMonth()};
        }
        case DatePreset::YearToDate: return {Date::fromYMD(y, 1, 1), today};
        case DatePreset::ThisYear: return {Date::fromYMD(y, 1, 1), Date::fromYMD(y, 12, 31)};
        case DatePreset::LastYear: return {Date::fromYMD(y - 1, 1, 1), Date::fromYMD(y - 1, 12, 31)};
        case DatePreset::Last12Months: return {today.addMonths(-12).addDays(1), today};
        case DatePreset::Custom: return {c.from.valid() ? c.from : lo, c.to.valid() ? c.to : hi};
    }
    return {lo, hi};
}

// ---------------------------------------------------------------- serialization

std::string serializeSpec(const FindSpec& s) {
    std::string o = "v=1\n";
    bool first = true;
    for (auto& c : s.stages) {
        if (!first) o += "--\n";
        first = false;
        if (!c.text.empty()) o += "text=" + escape(c.text) + "\n";
        std::string in;
        if (c.inPayee) in += 'p';
        if (c.inMemo) in += 'm';
        if (c.inCategory) in += 'c';
        if (c.inNum) in += 'n';
        o += "in=" + in + "\n";
        if (c.amountActive()) {
            o += "amt_op=" + std::to_string(static_cast<int>(c.amountOp)) + "\n";
            o += "amt_a=" + std::to_string(c.amountA.cents) + "\n";
            o += "amt_b=" + std::to_string(c.amountB.cents) + "\n";
        }
        if (c.amountSigned) o += "amt_signed=1\n";
        if (c.dateActive()) o += "date=" + std::to_string(static_cast<int>(c.datePreset)) + "\n";
        if (c.from.valid()) o += "from=" + std::to_string(c.from.ymd) + "\n";
        if (c.to.valid()) o += "to=" + std::to_string(c.to.ymd) + "\n";
        if (!c.accounts.empty()) o += "accounts=" + joinIds(c.accounts) + "\n";
        if (!c.categories.empty()) o += "cats=" + joinIds(c.categories) + "\n";
        if (!c.includeSubcategories) o += "sub=0\n";
        std::string st;
        if (c.uncleared) st += 'u';
        if (c.cleared) st += 'c';
        if (c.reconciled) st += 'r';
        if (!st.empty()) o += "status=" + st + "\n";
        std::string kd;
        if (c.kindTransfer) kd += 't';
        if (c.kindSplit) kd += 's';
        if (c.kindInvestment) kd += 'i';
        if (!kd.empty()) o += "kind=" + kd + "\n";
        if (c.attachActive()) o += "attach=" + std::to_string(c.attachments) + "\n";
        if (c.matchAny) o += "any=1\n";
    }
    return o;
}

namespace {
constexpr size_t kMaxStages = 32;
// A real calendar date ("20260931" or garbage is no date), as in report specs.
Date specDate(const std::string& v) {
    auto d = Date::parse(trim(v));
    return d && d->year() >= 1900 && d->year() <= 2200 ? *d : Date();
}
}  // namespace

std::optional<FindSpec> parseSpec(const std::string& text) {
    FindSpec s;
    s.stages.clear();
    s.stages.emplace_back();
    bool sawVersion = false;
    std::stringstream ss(text);
    std::string line;
    try {
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (line == "--") {
                // a saved search comes from a book, which may be crafted: keep it to a sane size
                if (s.stages.size() >= kMaxStages) return std::nullopt;
                s.stages.emplace_back();
                continue;
            }
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            auto& c = s.stages.back();
            if (k == "v") sawVersion = true;
            else if (k == "text") c.text = unescape(v.substr(0, 1000));
            else if (k == "in") {
                c.inPayee = v.find('p') != std::string::npos;
                c.inMemo = v.find('m') != std::string::npos;
                c.inCategory = v.find('c') != std::string::npos;
                c.inNum = v.find('n') != std::string::npos;
            } else if (k == "amt_op") {
                int op = std::stoi(v);
                if (op >= 0 && op <= static_cast<int>(AmountOp::Less)) c.amountOp = static_cast<AmountOp>(op);
            } else if (k == "amt_a") c.amountA = Money(std::stoll(v));
            else if (k == "amt_b") c.amountB = Money(std::stoll(v));
            else if (k == "amt_signed") c.amountSigned = v == "1";
            else if (k == "date") {
                int p = std::stoi(v);
                if (p >= 0 && p <= static_cast<int>(DatePreset::Custom)) c.datePreset = static_cast<DatePreset>(p);
            } else if (k == "from") c.from = specDate(v);
            else if (k == "to") c.to = specDate(v);
            else if (k == "accounts") c.accounts = splitIds(v);
            else if (k == "cats") c.categories = splitIds(v);
            else if (k == "sub") c.includeSubcategories = v != "0";
            else if (k == "status") {
                c.uncleared = v.find('u') != std::string::npos;
                c.cleared = v.find('c') != std::string::npos;
                c.reconciled = v.find('r') != std::string::npos;
            } else if (k == "kind") {
                c.kindTransfer = v.find('t') != std::string::npos;
                c.kindSplit = v.find('s') != std::string::npos;
                c.kindInvestment = v.find('i') != std::string::npos;
            } else if (k == "attach") {
                int a = std::stoi(v);
                c.attachments = a == 1 || a == 2 ? a : 0;
            } else if (k == "any") c.matchAny = v == "1";
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (!sawVersion) return std::nullopt;
    return s;
}

std::optional<AmountInput> parseAmountInput(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return AmountInput{};
    auto money = [](const std::string& x) { return Money::parse(trim(x)); };
    AmountInput r;
    if (s.rfind(">=", 0) == 0 || s.rfind("<=", 0) == 0) {
        auto m = money(s.substr(2));
        if (!m) return std::nullopt;
        // "at least x" is "more than x - 0.01" in whole cents
        r.op = s[0] == '>' ? AmountOp::Greater : AmountOp::Less;
        r.a = s[0] == '>' ? *m - Money(1) : *m + Money(1);
        return r;
    }
    if (s[0] == '>' || s[0] == '<' || s[0] == '=') {
        auto m = money(s.substr(1));
        if (!m) return std::nullopt;
        r.op = s[0] == '>' ? AmountOp::Greater : s[0] == '<' ? AmountOp::Less : AmountOp::Equal;
        r.a = *m;
        return r;
    }
    auto tryRange = [&](const std::string& sep) -> bool {
        size_t from = sep == "-" ? 1 : 0;  // a leading '-' is a sign, not a range
        auto p = s.find(sep, from);
        if (p == std::string::npos) return false;
        auto a = money(s.substr(0, p)), b = money(s.substr(p + sep.size()));
        if (!a || !b) return false;
        r.op = AmountOp::Between;
        r.a = std::min(*a, *b);
        r.b = std::max(*a, *b);
        return true;
    };
    if (tryRange("..") || tryRange(" to ") || tryRange("\xE2\x80\x93") || tryRange("-")) return r;
    if (auto m = money(s)) {
        r.op = AmountOp::Equal;
        r.a = *m;
        return r;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- index

struct FindIndex::Data {
    struct TSplit {
        Id id = kNoId;
        Id account = kNoId;
        Money amount;
        ClearState state = ClearState::Uncleared;
        std::string memo;
    };
    struct TTxn {
        Id id = kNoId;
        Date date;
        std::string num, payee, memo;
        std::string numL, payeeL, memoL;  // memoL: transaction memo + every split memo
        std::vector<TSplit> splits;
        bool transfer = false, split = false, investment = false;
        int attachments = 0;
    };
    struct TRow {
        int txn = 0;
        Id account = kNoId;
        Id splitId = kNoId;
        Money amount;
        ClearState state = ClearState::Uncleared;
        std::string memo;
        std::string catL;          // full names of the other accounts
        std::vector<int> others;   // indexes into the transaction's splits
        Id cat = kNoId;
        int catCount = 0;
    };
    std::vector<TTxn> txns;
    std::vector<TRow> rows;
    std::unordered_map<Id, std::vector<Id>> children;
    std::unordered_map<Id, std::string> fullNameL;

    void expand(std::unordered_set<Id>& set, Id id) const {
        if (!set.insert(id).second) return;
        auto it = children.find(id);
        if (it != children.end())
            for (Id c : it->second) expand(set, c);
    }
};

FindIndex::FindIndex() : d_(std::make_unique<Data>()) {}
FindIndex::~FindIndex() = default;
FindIndex::FindIndex(FindIndex&&) noexcept = default;
FindIndex& FindIndex::operator=(FindIndex&&) noexcept = default;

size_t FindIndex::rowCount() const { return d_->rows.size(); }

void FindIndex::build(const Ledger& l) {
    auto d = std::make_unique<Data>();
    std::unordered_map<Id, const Account*> acct;
    for (auto& a : l.accounts()) {
        acct[a.id] = &a;
        d->fullNameL[a.id] = lower(a.fullName);
        if (a.parentId != kNoId) d->children[a.parentId].push_back(a.id);
    }
    std::unordered_map<Id, size_t> idx;
    {
        auto st = l.db().prepare(
            "SELECT t.id,t.date,t.num,COALESCE(p.name,''),t.memo FROM transactions t LEFT JOIN payees p ON p.id=t.payee_id "
            "ORDER BY t.date,t.id");
        while (st.step()) {
            Data::TTxn t;
            t.id = st.i64(0);
            t.date = Date(st.i32(1));
            t.num = st.str(2);
            t.payee = st.str(3);
            t.memo = st.str(4);
            idx[t.id] = d->txns.size();
            d->txns.push_back(std::move(t));
        }
    }
    {
        auto st = l.db().prepare("SELECT id,txn_id,account_id,amount,state,memo FROM splits ORDER BY txn_id,position,id");
        while (st.step()) {
            auto it = idx.find(st.i64(1));
            if (it == idx.end()) continue;
            Data::TSplit s;
            s.id = st.i64(0);
            s.account = st.i64(2);
            s.amount = Money(st.i64(3));
            auto stt = st.str(4);
            s.state = static_cast<ClearState>(stt.empty() ? 'n' : stt[0]);
            s.memo = st.str(5);
            d->txns[it->second].splits.push_back(std::move(s));
        }
    }
    {
        // attachments per transaction (table present in every book: created or added on open)
        auto st = l.db().prepare("SELECT txn_id,COUNT(*) FROM attachments GROUP BY txn_id");
        while (st.step()) {
            auto it = idx.find(st.i64(0));
            if (it != idx.end()) d->txns[it->second].attachments = st.i32(1);
        }
    }
    std::unordered_set<Id> invTxns;
    {
        auto st = l.db().prepare("SELECT txn_id FROM inv_txn");
        while (st.step()) invTxns.insert(st.i64(0));
    }
    for (int ti = 0; ti < static_cast<int>(d->txns.size()); ++ti) {
        auto& t = d->txns[ti];
        t.numL = lower(t.num);
        t.payeeL = lower(t.payee);
        t.memoL = lower(t.memo);
        for (auto& s : t.splits)
            if (!s.memo.empty()) t.memoL += "\n" + lower(s.memo);
        // distinct register accounts in first-seen order
        std::vector<Id> regs;
        bool inv = invTxns.count(t.id) > 0;
        for (auto& s : t.splits) {
            auto it = acct.find(s.account);
            const Account* a = it == acct.end() ? nullptr : it->second;
            if (a && (a->kind == AccountKind::Security || a->kind == AccountKind::Investment)) inv = true;
            if (a && isRegisterType(a->type) && std::find(regs.begin(), regs.end(), s.account) == regs.end()) regs.push_back(s.account);
        }
        t.investment = inv;
        t.split = t.splits.size() > 2;
        t.transfer = !inv && regs.size() >= 2;
        if (regs.empty() && !t.splits.empty()) regs.push_back(t.splits.front().account);
        for (Id ra : regs) {
            Data::TRow r;
            r.txn = ti;
            r.account = ra;
            bool first = true;
            std::vector<Id> distinct;
            for (int si = 0; si < static_cast<int>(t.splits.size()); ++si) {
                auto& s = t.splits[si];
                if (s.account == ra) {
                    r.amount += s.amount;
                    if (first) {
                        r.splitId = s.id;
                        r.state = s.state;
                        r.memo = s.memo;
                        first = false;
                    }
                } else {
                    r.others.push_back(si);
                    if (std::find(distinct.begin(), distinct.end(), s.account) == distinct.end()) {
                        distinct.push_back(s.account);
                        r.catL += (r.catL.empty() ? "" : "\n") + d->fullNameL[s.account];
                    }
                }
            }
            if (!t.memo.empty()) r.memo = t.memo;
            r.catCount = static_cast<int>(distinct.size());
            r.cat = distinct.size() == 1 ? distinct.front() : kNoId;
            d->rows.push_back(std::move(r));
        }
    }
    d_ = std::move(d);
    revision_ = l.revision();
    built_ = true;
}

namespace {

struct Stage {
    const FindCriteria* c = nullptr;
    std::vector<std::string> words;
    Date from, to;
    std::unordered_set<Id> accounts, categories;
};

bool amountMatches(const FindCriteria& c, Money amount) {
    Money x = c.amountSigned ? amount : amount.abs();
    switch (c.amountOp) {
        case AmountOp::Any: return true;
        case AmountOp::Equal: return x == (c.amountSigned ? c.amountA : c.amountA.abs());
        case AmountOp::Between: {
            Money a = c.amountSigned ? c.amountA : c.amountA.abs();
            Money b = c.amountSigned ? c.amountB : c.amountB.abs();
            if (b < a) std::swap(a, b);
            return x >= a && x <= b;
        }
        case AmountOp::Greater: return x > (c.amountSigned ? c.amountA : c.amountA.abs());
        case AmountOp::Less: return x < (c.amountSigned ? c.amountA : c.amountA.abs());
    }
    return true;
}

}  // namespace

FindResult FindIndex::run(const FindSpec& spec, Date today) const {
    FindResult out;
    const Data& d = *d_;
    std::vector<Stage> stages;
    for (auto& c : spec.stages) {
        Stage s;
        s.c = &c;
        if (c.inPayee || c.inMemo || c.inCategory || c.inNum) s.words = tokens(c.text);
        auto [f, t] = resolveDates(c, today);
        s.from = f;
        s.to = t;
        for (Id a : c.accounts) d.expand(s.accounts, a);
        for (Id a : c.categories) {
            if (c.includeSubcategories) d.expand(s.categories, a);
            else s.categories.insert(a);
        }
        stages.push_back(std::move(s));
    }
    std::vector<int> matched;
    for (auto& r : d.rows) {
        const auto& t = d.txns[r.txn];
        bool ok = true;
        bool usedPartial = false;
        Money effective = r.amount;
        std::vector<int> matchedLines;
        for (auto& s : stages) {
            const FindCriteria& c = *s.c;
            int active = 0, hits = 0;
            auto tally = [&](bool m) {
                ++active;
                if (m) ++hits;
            };
            if (!s.words.empty()) {
                bool all = true;
                for (auto& w : s.words) {
                    bool f = (c.inPayee && t.payeeL.find(w) != std::string::npos) || (c.inMemo && t.memoL.find(w) != std::string::npos) ||
                             (c.inCategory && r.catL.find(w) != std::string::npos) || (c.inNum && t.numL.find(w) != std::string::npos);
                    if (!f) { all = false; break; }
                }
                tally(all);
            }
            // categories: split level
            Money stageAmount = r.amount;
            bool stagePartial = false;
            std::vector<int> lines;
            if (!s.categories.empty()) {
                Money sum;
                for (int si : r.others)
                    if (s.categories.count(t.splits[si].account)) {
                        lines.push_back(si);
                        sum += t.splits[si].amount;
                    }
                bool m = !lines.empty();
                tally(m);
                if (m) {
                    stageAmount = -sum;  // the account's side of those lines
                    stagePartial = lines.size() < r.others.size();
                }
            }
            if (c.amountActive()) tally(amountMatches(c, stageAmount));
            if (c.dateActive()) tally(t.date >= s.from && t.date <= s.to);
            if (!s.accounts.empty()) tally(s.accounts.count(r.account) > 0);
            if (c.statusActive())
                tally((c.uncleared && r.state == ClearState::Uncleared) || (c.cleared && r.state == ClearState::Cleared) ||
                      (c.reconciled && r.state == ClearState::Reconciled));
            if (c.kindActive()) tally((c.kindTransfer && t.transfer) || (c.kindSplit && t.split) || (c.kindInvestment && t.investment));
            if (c.attachActive()) tally(c.attachments == 1 ? t.attachments > 0 : t.attachments == 0);
            bool stageOk = active == 0 || (c.matchAny ? hits > 0 : hits == active);
            if (!stageOk) { ok = false; break; }
            if (!lines.empty()) {
                effective = stageAmount;
                usedPartial = stagePartial;
                matchedLines = std::move(lines);
            }
        }
        if (!ok) continue;
        FindHit h;
        h.txnId = t.id;
        h.splitId = r.splitId;
        h.accountId = r.account;
        h.date = t.date;
        h.num = t.num;
        h.payee = t.payee;
        h.memo = r.memo;
        h.amount = effective;
        h.fullAmount = r.amount;
        h.partial = usedPartial;
        h.state = r.state;
        h.splitCount = static_cast<int>(t.splits.size());
        if (!matchedLines.empty()) {
            std::vector<Id> distinct;
            for (int si : matchedLines)
                if (std::find(distinct.begin(), distinct.end(), t.splits[si].account) == distinct.end()) distinct.push_back(t.splits[si].account);
            h.categoryCount = static_cast<int>(distinct.size());
            h.categoryId = distinct.size() == 1 ? distinct.front() : kNoId;
        } else {
            h.categoryCount = r.catCount;
            h.categoryId = r.cat;
        }
        h.transfer = t.transfer;
        h.split = t.split;
        h.investment = t.investment;
        h.attachments = t.attachments;
        if (h.amount.cents > 0) out.in += h.amount;
        else out.out += -h.amount;
        out.net += h.amount;
        out.hits.push_back(std::move(h));
    }
    std::stable_sort(out.hits.begin(), out.hits.end(), [](const FindHit& a, const FindHit& b) {
        if (a.date != b.date) return a.date > b.date;
        return a.txnId > b.txnId;
    });
    return out;
}

FindResult runFind(const Ledger& l, const FindSpec& spec, Date today) {
    FindIndex ix;
    ix.build(l);
    return ix.run(spec, today);
}

// ---------------------------------------------------------------- saved searches

std::vector<SavedSearch> savedSearches(const Ledger& l) {
    std::vector<SavedSearch> out;
    auto st = l.db().prepare("SELECT id,name,spec,sort_order FROM saved_searches ORDER BY sort_order,name COLLATE NOCASE,id");
    while (st.step()) {
        SavedSearch s;
        s.id = st.i64(0);
        s.name = st.str(1);
        if (auto p = parseSpec(st.str(2))) s.spec = *p;
        s.sortOrder = st.i32(3);
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<SavedSearch> savedSearch(const Ledger& l, Id id) {
    for (auto& s : savedSearches(l))
        if (s.id == id) return s;
    return std::nullopt;
}

std::string validateSearchName(const Ledger& l, const std::string& name, Id except) {
    auto n = trim(name);
    if (n.empty()) return "Give the search a name.";
    if (n.size() > 60) return "Use a shorter name (60 characters at most).";
    for (auto& s : savedSearches(l))
        if (s.id != except && lower(s.name) == lower(n)) return "There is already a saved search called \"" + s.name + "\".";
    return "";
}

Id insertSearch(Ledger& l, const SavedSearch& s) {
    int order = s.sortOrder;
    if (order == 0) {
        auto mx = l.db().prepare("SELECT COALESCE(MAX(sort_order),0)+1 FROM saved_searches");
        mx.step();
        order = mx.i32(0);
    }
    auto st = l.db().prepare("INSERT INTO saved_searches(id,name,spec,sort_order) VALUES(?,?,?,?)");
    if (s.id) st.bind(1, s.id); else st.bindNull(1);
    st.bind(2, trim(s.name)).bind(3, serializeSpec(s.spec)).bind(4, order);
    st.run();
    Id id = s.id ? s.id : l.db().lastInsertId();
    l.touch();
    return id;
}

void updateSearch(Ledger& l, const SavedSearch& s) {
    auto st = l.db().prepare("UPDATE saved_searches SET name=?,spec=? WHERE id=?");
    st.bind(1, trim(s.name)).bind(2, serializeSpec(s.spec)).bind(3, s.id);
    st.run();
    l.touch();
}

void removeSearch(Ledger& l, Id id) {
    auto st = l.db().prepare("DELETE FROM saved_searches WHERE id=?");
    st.bind(1, id);
    st.run();
    l.touch();
}

namespace {

class SaveSearchCmd : public Command {
public:
    SaveSearchCmd(std::string name, FindSpec spec, std::shared_ptr<Id> out) : out_(std::move(out)) {
        s_.name = std::move(name);
        s_.spec = std::move(spec);
    }
    std::string label() const override { return "Save Search \"" + s_.name + "\""; }
    void apply(Ledger& l) override {
        s_.id = insertSearch(l, s_);
        if (!s_.sortOrder)
            if (auto saved = savedSearch(l, s_.id)) s_.sortOrder = saved->sortOrder;
        if (out_) *out_ = s_.id;
    }
    void revert(Ledger& l) override { removeSearch(l, s_.id); }

private:
    SavedSearch s_;
    std::shared_ptr<Id> out_;
};

class UpdateSearchCmd : public Command {
public:
    UpdateSearchCmd(SavedSearch b, SavedSearch a) : before_(std::move(b)), after_(std::move(a)) {}
    std::string label() const override {
        return before_.name != after_.name ? "Rename Search \"" + after_.name + "\"" : "Update Search \"" + after_.name + "\"";
    }
    void apply(Ledger& l) override { updateSearch(l, after_); }
    void revert(Ledger& l) override { updateSearch(l, before_); }

private:
    SavedSearch before_, after_;
};

class DeleteSearchCmd : public Command {
public:
    explicit DeleteSearchCmd(SavedSearch s) : s_(std::move(s)) {}
    std::string label() const override { return "Delete Search \"" + s_.name + "\""; }
    void apply(Ledger& l) override { removeSearch(l, s_.id); }
    void revert(Ledger& l) override { insertSearch(l, s_); }

private:
    SavedSearch s_;
};

}  // namespace

std::unique_ptr<Command> makeSaveSearch(std::string name, FindSpec spec, std::shared_ptr<Id> createdId) {
    return std::make_unique<SaveSearchCmd>(std::move(name), std::move(spec), std::move(createdId));
}
std::unique_ptr<Command> makeUpdateSearch(SavedSearch before, SavedSearch after) {
    return std::make_unique<UpdateSearchCmd>(std::move(before), std::move(after));
}
std::unique_ptr<Command> makeDeleteSearch(SavedSearch s) { return std::make_unique<DeleteSearchCmd>(std::move(s)); }

// ---------------------------------------------------------------- bulk changes

namespace {
bool isInvestmentTxn(const Ledger& l, const Transaction& t) {
    auto st = l.db().prepare("SELECT 1 FROM inv_txn WHERE txn_id=?");
    st.bind(1, t.id);
    if (st.step()) return true;
    for (auto& s : t.splits)
        if (auto a = l.account(s.accountId); a && (a->kind == AccountKind::Security || a->kind == AccountKind::Investment)) return true;
    return false;
}
}  // namespace

BulkOutcome recategorize(Ledger& l, const std::vector<RowRef>& rows, Id category) {
    BulkOutcome o;
    if (!l.account(category)) return o;
    DbTxn tx(l.db());
    std::set<Id> done;
    for (auto& r : rows) {
        if (!done.insert(r.txnId).second) continue;
        auto t = l.transaction(r.txnId);
        if (!t) continue;
        if (t->splits.size() != 2 || isInvestmentTxn(l, *t) || category == r.accountId) {
            ++o.skipped;
            continue;
        }
        int other = t->splits[0].accountId == r.accountId ? 1 : t->splits[1].accountId == r.accountId ? 0 : -1;
        if (other < 0 || t->splits[0].accountId == t->splits[1].accountId) {
            ++o.skipped;
            continue;
        }
        if (t->splits[other].accountId == category) continue;
        t->splits[other].accountId = category;
        l.updateTransaction(*t);
        ++o.changed;
    }
    tx.commit();
    return o;
}

BulkOutcome markCleared(Ledger& l, const std::vector<RowRef>& rows, bool cleared) {
    BulkOutcome o;
    DbTxn tx(l.db());
    for (auto& r : rows) {
        auto t = l.transaction(r.txnId);
        if (!t) continue;
        bool any = false;
        for (auto& s : t->splits) {
            if (s.accountId != r.accountId || s.state == ClearState::Reconciled) continue;
            auto want = cleared ? ClearState::Cleared : ClearState::Uncleared;
            if (s.state == want) continue;
            l.setSplitState(s.id, want);
            any = true;
        }
        if (any) ++o.changed;
    }
    tx.commit();
    return o;
}

BulkOutcome deleteRows(Ledger& l, const std::vector<RowRef>& rows) {
    BulkOutcome o;
    DbTxn tx(l.db());
    std::set<Id> done;
    for (auto& r : rows) {
        if (!done.insert(r.txnId).second) continue;
        auto t = l.transaction(r.txnId);
        if (!t) continue;
        if (isInvestmentTxn(l, *t)) {
            ++o.skipped;
            continue;
        }
        l.deleteTransaction(r.txnId);
        ++o.changed;
    }
    tx.commit();
    return o;
}

}  // namespace tf
