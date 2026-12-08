#include "InvImport.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "CsvImport.h"
#include "QifImport.h"

namespace tf {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool iequals(const std::string& a, const std::string& b) { return a.size() == b.size() && lower(a) == lower(b); }

[[noreturn]] void fail(const std::string& why) { throw std::invalid_argument(why); }

Date ofxDate(const std::string& v) {
    if (v.size() < 8) return Date();
    int ymd = 0;
    for (int i = 0; i < 8; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(v[i]))) return Date();
        ymd = ymd * 10 + (v[i] - '0');
    }
    return Date(ymd).plausible() ? Date(ymd) : Date();
}

std::string decodeEntities(const std::string& s) {
    static const std::pair<const char*, char> ents[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        bool hit = false;
        if (s[i] == '&')
            for (auto& [e, r] : ents)
                if (s.compare(i, std::strlen(e), e) == 0) {
                    out += r;
                    i += std::strlen(e);
                    hit = true;
                    break;
                }
        if (!hit) out += s[i++];
    }
    return out;
}

// 64-bit FNV-1a, for the synthetic FITIDs of QIF items (stable across runs and builds).
uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string hex16(uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

void reduce(int64_t& num, int64_t& den) {
    if (num <= 0 || den <= 0) return;
    int64_t g = std::gcd(num, den);
    if (g > 1) { num /= g; den /= g; }
}

// A symbol as people type it: 1-6 letters/digits/./-, no lower case, at least one letter.
bool tickerLooking(const std::string& s) {
    if (s.empty() || s.size() > 6) return false;
    bool letter = false;
    for (char c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isupper(u)) letter = true;
        else if (!(std::isdigit(u) || c == '.' || c == '-')) return false;
    }
    return letter;
}

// ---------------------------------------------------------------- OFX element tree

struct XNode {
    std::string tag, text;
    int parent = -1;
    std::vector<int> kids;
};

// Tags read as values. In SGML a value tag with an empty value has no close tag, so it must not be
// taken for an aggregate that swallows its siblings.
const std::unordered_set<std::string>& leafTags() {
    static const std::unordered_set<std::string> s = {
        "FITID", "SRVRTID", "DTTRADE", "DTSETTLE", "DTPOSTED", "DTUSER", "DTAVAIL", "MEMO", "NAME", "TICKER", "SECNAME",
        "UNIQUEID", "UNIQUEIDTYPE", "UNITS", "UNITPRICE", "COMMISSION", "FEES", "TAXES", "LOAD", "TOTAL", "TRNAMT",
        "TRNTYPE", "CHECKNUM", "REFNUM", "SIC", "INCOMETYPE", "SUBACCTSEC", "SUBACCTFUND", "SUBACCTFROM", "SUBACCTTO",
        "TFERACTION", "POSTYPE", "AVGCOSTBASIS", "OLDUNITS", "NEWUNITS", "NUMERATOR", "DENOMINATOR", "BROKERID",
        "ACCTID", "CURDEF", "DTASOF", "DTSTART", "DTEND", "AVAILCASH", "MARGINBALANCE", "SHORTBALANCE", "BUYINGPOWER",
        "BUYTYPE", "SELLTYPE", "SELLREASON", "RELFITID", "FIID", "RATING", "MKTVAL", "DTPRICEASOF", "CODE", "SEVERITY",
        "MESSAGE", "DTSERVER", "LANGUAGE", "ORG", "FID", "TRNUID", "CURRATE", "CURSYM", "TAXEXEMPT", "ACCRDINT", "GAIN",
        "MARKUP", "MARKDOWN", "WITHHOLDING", "STATEWITHHOLDING", "PENALTY", "FRACCASH", "INV401KSOURCE", "OPTACTION",
        "SHPERCTRCT", "LOANID", "DTPURCHASE", "DTMAT", "PARVALUE", "DEBTTYPE", "DEBTCLASS", "COUPONRT", "MFTYPE",
        "STOCKTYPE", "YIELD", "ASSETCLASS", "FIASSETCLASS", "OPTTYPE", "STRIKEPRICE", "DTEXPIRE", "TYPEDESC",
        "BANKID", "ACCTTYPE", "BALAMT", "DESC", "BALTYPE", "VALUE", "HELDINACCT", "UNIQUEIDTYPE"};
    return s;
}

class XTree {
public:
    explicit XTree(const std::string& text) {
        checkImportElements(text);  // every element costs a node: counted before any is built
        nodes_.push_back(XNode{});  // root
        std::vector<int> stack{0};
        size_t pos = 0;
        while (pos < text.size()) {
            size_t lt = text.find('<', pos);
            if (lt == std::string::npos) break;
            size_t gt = text.find('>', lt);
            if (gt == std::string::npos) break;
            checkImportLine(gt - lt, 0);  // a tag, and below a value, are bounded like a line
            std::string tag = upper(trim(text.substr(lt + 1, gt - lt - 1)));
            pos = gt + 1;
            if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
            if (tag[0] == '/') {
                std::string name = trim(tag.substr(1));
                for (size_t i = stack.size(); i-- > 1;)
                    if (nodes_[stack[i]].tag == name) {
                        stack.resize(i);
                        break;
                    }
                continue;
            }
            bool selfClosed = tag.back() == '/';
            if (selfClosed) tag.pop_back();
            if (auto sp = tag.find_first_of(" \t\r\n"); sp != std::string::npos) tag = tag.substr(0, sp);  // attributes
            if (tag.empty()) continue;
            size_t next = text.find('<', pos);
            checkImportLine((next == std::string::npos ? text.size() : next) - pos, 0);
            std::string value = trim(text.substr(pos, (next == std::string::npos ? text.size() : next) - pos));
            XNode n;
            n.tag = tag;
            n.parent = stack.back();
            int id = static_cast<int>(nodes_.size());
            if (value.empty() && !selfClosed && !leafTags().count(tag)) {
                // aggregate (nesting deeper than 64 levels is flattened, never tracked further)
                nodes_.push_back(std::move(n));
                nodes_[nodes_[id].parent].kids.push_back(id);
                if (stack.size() < 64) stack.push_back(id);
                continue;
            }
            n.text = decodeEntities(value);
            nodes_.push_back(std::move(n));
            nodes_[nodes_[id].parent].kids.push_back(id);
            pos = next == std::string::npos ? text.size() : next;
            std::string close = "</" + tag + ">";
            if (pos < text.size() && upper(text.substr(pos, close.size())) == close) pos += close.size();
        }
    }
    const XNode& node(int i) const { return nodes_[static_cast<size_t>(i)]; }
    size_t size() const { return nodes_.size(); }
    int child(int i, const char* tag) const {
        if (i < 0) return -1;
        for (int k : node(i).kids)
            if (node(k).tag == tag) return k;
        return -1;
    }
    // First descendant with this tag (depth first, iterative).
    int find(int i, const char* tag) const {
        if (i < 0) return -1;
        std::vector<int> st(node(i).kids.rbegin(), node(i).kids.rend());
        while (!st.empty()) {
            int k = st.back();
            st.pop_back();
            if (node(k).tag == tag) return k;
            auto& kids = node(k).kids;
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) st.push_back(*it);
        }
        return -1;
    }
    std::string text(int i, const char* tag) const {
        int k = find(i, tag);
        return k < 0 ? std::string() : node(k).text;
    }
    std::vector<int> all(const char* tag) const {
        std::vector<int> out;
        for (size_t i = 0; i < nodes_.size(); ++i)
            if (nodes_[i].tag == tag) out.push_back(static_cast<int>(i));
        return out;
    }

private:
    std::vector<XNode> nodes_;
};

const char* kTooLarge = "The statement's numbers for this item are too large to be real.";
const char* kUnreadable = "The statement's numbers for this item can't be read.";

// An item's amount, shares or price, through the import bounds (ImportLimits.h): nullopt when the
// file gives none; a value that can't be read ("1E5") or is beyond any real statement is nullopt
// too, and says so in *problem (the item then can't be imported as is, never as 0.00).
template <class V>
std::optional<decltype(V::value)> bounded(const V& v, std::string* problem) {
    if (v.ok()) return v.value;
    if (problem && problem->empty()) {
        if (v.status == ImportValue::Unreadable) *problem = kUnreadable;
        else if (v.status == ImportValue::TooLarge) *problem = kTooLarge;
    }
    return std::nullopt;
}
std::optional<Money> money(const std::string& v, std::string* problem = nullptr) { return bounded(importAmount(v), problem); }
std::optional<int64_t> fixed4(const std::string& v, std::string* problem = nullptr) { return bounded(importQty(v), problem); }
std::optional<int64_t> price4(const std::string& v, std::string* problem = nullptr) { return bounded(importPrice(v), problem); }

const char* skippedWhat(const std::string& tag) {
    if (tag == "CLOSUREOPT") return "option exercise";
    if (tag == "BUYOPT") return "option purchase";
    if (tag == "SELLOPT") return "option sale";
    if (tag == "JRNLFUND") return "cash journal entry";
    if (tag == "JRNLSEC") return "security journal entry";
    if (tag == "RETOFCAP") return "return of capital";
    return "transaction";
}

// "The statement's cash figure wins" for a buy or sell: the commission becomes whatever makes
// shares x price + commission (buy) or shares x price - commission (sell) equal the total.
void totalWins(InvStmtItem& it, std::optional<Money> total) {
    Money gross = valueOf(it.qty, it.price);
    bool buy = it.action == InvAction::Buy;
    if (!total) {
        it.total = buy ? -(gross + it.commission) : gross - it.commission;
        return;
    }
    Money t = total->abs();
    it.total = buy ? -t : t;
    Money expect = buy ? gross + it.commission : gross - it.commission;
    if (t == expect) return;
    Money c = buy ? t - gross : gross - t;
    if (c.isNegative()) it.problem = "The statement's total doesn't agree with shares x price.";
    else it.commission = c;
}

SecurityType ofxSecType(const std::string& aggregate) {
    if (aggregate == "MFINFO") return SecurityType::MutualFund;
    if (aggregate == "DEBTINFO") return SecurityType::Bond;
    if (aggregate == "OPTINFO" || aggregate == "OTHERINFO") return SecurityType::Other;
    return SecurityType::Stock;
}

// The SECID of an investment transaction or security: (unique id, its type).
std::pair<std::string, std::string> secIdOf(const XTree& x, int node) {
    int sid = x.find(node, "SECID");
    if (sid < 0) return {};
    std::string type = upper(trim(x.text(sid, "UNIQUEIDTYPE")));
    return {trim(x.text(sid, "UNIQUEID")), type.empty() ? "CUSIP" : type};
}

int64_t absQ(std::optional<int64_t> v) { return v ? (*v < 0 ? -*v : *v) : 0; }

// The largest numbers one statement item may carry (a file can say anything): a billion shares, ten
// million a share, and kMaxImportCents of money. Beyond them the item is a problem for the review,
// never arithmetic that overflows.
bool hugeMoney(Money m) { return !importableCents(m); }
bool sizesOk(const InvStmtItem& it) {
    return it.qty >= 0 && it.qty <= kMaxImportQty && it.price >= 0 && it.price <= kMaxImportPrice && !hugeMoney(it.commission) &&
           !hugeMoney(it.amount) && !hugeMoney(it.total) && it.splitNum <= kMaxImportQty && it.splitDen <= kMaxImportQty;
}
const char* kNegativeBuy = "The statement shows a purchase of a negative number of shares.";
const char* kNegativePrice = "The statement shows a negative price per share.";

}  // namespace

void settleInvTrade(InvStmtItem& it, std::optional<Money> total) { totalWins(it, total); }

// ---------------------------------------------------------------- statement

std::string invSecurityKey(const InvSecurityInfo& s) {
    if (!s.uniqueId.empty()) return s.uniqueId;
    if (!s.name.empty()) return s.name;
    return s.ticker;
}

const InvSecurityInfo* InvStatement::security(const std::string& key) const {
    for (auto& s : securities)
        if (invSecurityKey(s) == key) return &s;
    return nullptr;
}

int InvPlan::count(InvImportAction a) const {
    int n = 0;
    for (auto& i : items) n += (i.action == a);
    return n;
}

// ---------------------------------------------------------------- OFX

OfxKinds ofxKinds(const std::string& text) {
    OfxKinds k;
    std::string u = upper(text);
    k.investment = u.find("<INVSTMTRS>") != std::string::npos;
    k.creditCard = u.find("<CCSTMTRS>") != std::string::npos;
    k.bank = u.find("<STMTRS>") != std::string::npos;
    return k;
}

std::vector<InvStatement> parseOfxInvestments(const std::string& raw) {
    const std::string text = csv::ofxText(raw);  // its character set honoured, controls removed
    XTree x(text);
    auto stmts = x.all("INVSTMTRS");
    checkImportCount(stmts.size(), kMaxImportStatements, "statements");
    if (stmts.empty()) {
        auto k = ofxKinds(text);
        if (k.bank || k.creditCard)
            throw std::runtime_error("This OFX file holds a bank or credit card statement, not an investment statement.");
        throw std::runtime_error("This file holds no investment statement.");
    }

    // the security list is shared by every statement of the file
    std::vector<InvSecurityInfo> secList;
    std::unordered_set<std::string> secKeys;
    for (int si : x.all("SECINFO")) {
        InvSecurityInfo s;
        auto [uid, type] = secIdOf(x, si);
        s.uniqueId = uid;
        s.uniqueIdType = uid.empty() ? std::string() : type;
        s.ticker = upper(trim(x.text(si, "TICKER")));
        s.name = trim(x.text(si, "SECNAME"));
        int parent = x.node(si).parent;
        s.type = ofxSecType(parent >= 0 ? x.node(parent).tag : "");
        if (auto p = price4(x.text(si, "UNITPRICE")); p && *p > 0) s.price = *p;
        if (invSecurityKey(s).empty()) continue;
        if (!secKeys.insert(invSecurityKey(s)).second) continue;  // listed twice
        checkImportCount(secKeys.size(), kMaxImportSecurities, "securities");
        secList.push_back(std::move(s));
    }

    std::vector<InvStatement> out;
    for (int sn : stmts) {
        InvStatement st;
        st.currency = trim(x.text(sn, "CURDEF"));
        st.asOf = ofxDate(x.text(sn, "DTASOF"));
        int from = x.child(sn, "INVACCTFROM");
        st.brokerId = trim(x.text(from, "BROKERID"));
        st.acctId = trim(x.text(from, "ACCTID"));
        if (int bal = x.child(sn, "INVBAL"); bal >= 0) st.availCash = money(x.text(bal, "AVAILCASH"));
        st.securities = secList;
        std::unordered_set<std::string> stKeys = secKeys;
        std::map<std::string, std::pair<int, Date>> skipped;  // tag -> count, first date
        std::vector<std::string> skippedOrder;
        int list = x.child(sn, "INVTRANLIST");
        if (list >= 0) {
            if (int d = x.child(list, "DTSTART"); d >= 0) st.start = ofxDate(x.node(d).text);
            if (int d = x.child(list, "DTEND"); d >= 0) st.end = ofxDate(x.node(d).text);
            for (int k : x.node(list).kids) {
                const std::string tag = x.node(k).tag;
                if (tag == "DTSTART" || tag == "DTEND") continue;
                InvStmtItem it;
                it.rawType = tag;
                int tran = x.find(k, "INVTRAN");
                it.fitid = normalizeFitid(trim(x.text(tran, "FITID")));
                it.memo = x.text(tran, "MEMO");
                it.date = ofxDate(x.text(tran, "DTTRADE"));
                if (!it.date.valid()) it.date = ofxDate(x.text(tran, "DTSETTLE"));
                auto [key, keyType] = secIdOf(x, k);
                std::string numProblem;  // a number that can't be read or is too large: wins over the rest
                auto units = fixed4(x.text(k, "UNITS"), &numProblem);
                auto price = price4(x.text(k, "UNITPRICE"), &numProblem);
                auto total = money(x.text(k, "TOTAL"), &numProblem);
                Money fees;  // at most four bounded amounts: no overflow
                for (const char* f : {"COMMISSION", "FEES", "TAXES", "LOAD"})
                    if (auto m = money(x.text(k, f), &numProblem)) fees += m->abs();
                bool known = true, usesSec = false;
                bool buy = tag == "BUYSTOCK" || tag == "BUYMF" || tag == "BUYOTHER" || tag == "BUYDEBT";
                bool sell = tag == "SELLSTOCK" || tag == "SELLMF" || tag == "SELLOTHER" || tag == "SELLDEBT";
                try {
                if (buy || sell) {
                    it.action = buy ? InvAction::Buy : InvAction::Sell;
                    usesSec = true;
                    it.qty = absQ(units);
                    it.price = absQ(price);
                    it.commission = fees;
                    if (buy && units && *units < 0) it.problem = kNegativeBuy;
                    else if (price && *price < 0) it.problem = kNegativePrice;
                    else if (total && hugeMoney(*total)) it.problem = kTooLarge;
                    if (!sizesOk(it)) {
                        it.problem = kTooLarge;
                    } else {
                        std::string first = it.problem;
                        totalWins(it, total);
                        if (!first.empty()) it.problem = first;
                    }
                } else if (tag == "INCOME") {
                    std::string kind = upper(trim(x.text(k, "INCOMETYPE")));
                    it.incomeKind = kind.empty() ? "DIV" : kind;
                    Money t = total.value_or(Money());
                    it.total = t;
                    it.amount = t.abs();
                    if (t.isNegative()) it.problem = "The statement shows negative income (a reversal); enter it by hand.";
                    if (it.incomeKind == "INTEREST") {
                        it.action = InvAction::Interest;
                    } else {
                        it.action = InvAction::Dividend;
                        usesSec = true;
                    }
                } else if (tag == "REINVEST") {
                    std::string kind = upper(trim(x.text(k, "INCOMETYPE")));
                    it.incomeKind = kind.empty() ? "DIV" : kind;
                    it.action = InvAction::Reinvest;
                    usesSec = true;
                    it.amount = total.value_or(Money()).abs();
                    it.qty = absQ(units);
                    it.price = absQ(price);
                    it.commission = fees;
                } else if (tag == "INVBANKTRAN") {
                    int stt = x.find(k, "STMTTRN");
                    std::string type = upper(trim(x.text(stt, "TRNTYPE")));
                    it.rawType = "INVBANKTRAN " + type;
                    it.fitid = normalizeFitid(trim(x.text(stt, "FITID")));
                    it.date = ofxDate(x.text(stt, "DTPOSTED"));
                    if (!it.date.valid()) it.date = ofxDate(x.text(stt, "DTUSER"));
                    it.name = x.text(stt, "NAME");
                    it.memo = x.text(stt, "MEMO");
                    Money amt = money(x.text(stt, "TRNAMT"), &numProblem).value_or(Money());
                    it.total = amt;
                    it.amount = amt.abs();
                    bool namedFee = upper(it.name + " " + it.memo).find("FEE") != std::string::npos;
                    if ((type == "INT" || type == "DIV") && amt.cents > 0) {
                        it.action = InvAction::Interest;  // cash income without a security
                        it.incomeKind = type == "DIV" ? "DIV" : "INTEREST";
                    } else if (amt.isNegative() && (type == "FEE" || type == "SRVCHG" || namedFee)) {
                        it.action = InvAction::Fee;
                    } else {
                        it.action = amt.isNegative() ? InvAction::TransferOut : InvAction::TransferIn;
                    }
                } else if (tag == "INVEXPENSE" || tag == "MARGININTEREST") {
                    it.action = InvAction::Fee;
                    it.amount = total.value_or(Money()).abs();
                    it.total = -it.amount;
                } else if (tag == "TRANSFER") {
                    std::string dir = upper(trim(x.text(k, "TFERACTION")));
                    bool goesOut = dir == "OUT" || (dir.empty() && units && *units < 0);
                    it.action = goesOut ? InvAction::RemoveShares : InvAction::AddShares;
                    usesSec = true;
                    it.qty = absQ(units);
                    auto avg = price4(x.text(k, "AVGCOSTBASIS"), &numProblem);
                    int64_t per = avg && *avg > 0 ? *avg : absQ(price);
                    it.price = per;
                    if (per > 0) it.amount = valueOf(it.qty, per);
                } else if (tag == "SPLIT") {
                    it.action = InvAction::Split;
                    usesSec = true;
                    auto num = fixed4(x.text(k, "NUMERATOR"), &numProblem);
                    auto den = fixed4(x.text(k, "DENOMINATOR"), &numProblem);
                    if (num && den && *num > 0 && *den > 0) {
                        it.splitNum = *num;
                        it.splitDen = *den;
                    } else {
                        auto o = fixed4(x.text(k, "OLDUNITS"), &numProblem);
                        auto n = fixed4(x.text(k, "NEWUNITS"), &numProblem);
                        if (o && n && *o > 0 && *n > 0) {
                            it.splitNum = *n;
                            it.splitDen = *o;
                        }
                    }
                    reduce(it.splitNum, it.splitDen);
                } else {
                    known = false;
                }
                } catch (const std::overflow_error&) {
                    it.problem = kTooLarge;  // shares x price beyond any amount
                }
                if (!numProblem.empty()) it.problem = numProblem;
                if (known && it.problem.empty() && !sizesOk(it)) it.problem = kTooLarge;
                if (!known) {
                    auto& s = skipped[tag];
                    if (s.first++ == 0) {
                        s.second = it.date;
                        skippedOrder.push_back(tag);
                    }
                    continue;
                }
                if (!it.date.valid()) {
                    st.notes.push_back("Skipped 1 " + it.rawType + (it.fitid.empty() ? "" : " (" + it.fitid + ")") + ": it has no date.");
                    continue;
                }
                if (usesSec) {
                    it.secKey = key;
                    // an item naming a security the SECLIST does not describe: known by its id only
                    // (never matched to a book security by a guess; the review asks for a symbol)
                    if (!key.empty() && stKeys.insert(key).second) {
                        checkImportCount(stKeys.size(), kMaxImportSecurities, "securities");
                        InvSecurityInfo s;
                        s.uniqueId = key;
                        s.uniqueIdType = keyType;
                        st.securities.push_back(s);
                    }
                }
                checkImportItemCount(st.items.size() + 1);
                st.items.push_back(std::move(it));
            }
        }
        for (auto& tag : skippedOrder) {
            auto& s = skipped[tag];
            std::string what = skippedWhat(tag);
            if (s.first > 1) what += "s";
            st.notes.push_back("Skipped " + std::to_string(s.first) + " " + what + " (" + tag + ")" +
                               (s.second.valid() ? " on " + s.second.us() : "") + ": not supported");
        }
        out.push_back(std::move(st));
    }
    return out;
}

// ---------------------------------------------------------------- QIF

namespace {

std::string qifSection(const std::string& header) {
    std::string h = lower(trim(header));
    if (h.rfind("!type:", 0) == 0) {
        std::string compact;
        for (char c : h.substr(6))
            if (c != ' ' && c != '\t') compact += c;
        return compact;
    }
    if (h.rfind("!account", 0) == 0) return "account";
    return "";  // !Option / !Clear: no change
}

SecurityType qifSecType(const std::string& t) {
    std::string s = lower(trim(t));
    if (s == "etf" || s.find("exchange traded") != std::string::npos) return SecurityType::ETF;
    if (s.find("mutual") != std::string::npos || s == "fund") return SecurityType::MutualFund;
    if (s.find("bond") != std::string::npos || s == "cd") return SecurityType::Bond;
    if (s.empty() || s == "stock") return SecurityType::Stock;
    return SecurityType::Other;
}

struct QifRec {
    std::map<char, std::string> f;
    std::string get(char c) const {
        auto it = f.find(c);
        return it == f.end() ? std::string() : it->second;
    }
    bool has(char c) const {
        auto it = f.find(c);
        return it != f.end() && !trim(it->second).empty();
    }
};

std::string qifAccountName(const std::string& l) {
    std::string s = trim(l);
    if (!s.empty() && s[0] == '[') {
        size_t e = s.find(']');
        s = s.substr(1, e == std::string::npos ? std::string::npos : e - 1);
    } else {
        if (auto slash = s.find('/'); slash != std::string::npos) s = s.substr(0, slash);
        if (auto bar = s.find('|'); bar != std::string::npos) s = s.substr(0, bar);
    }
    return trim(s);
}

}  // namespace

bool qifIsInvestment(const std::string& text) {
    bool inv = false, other = false;
    qifEachLine(text, [&](std::string& line, size_t) {
        if (line.empty() || line[0] != '!') return;
        std::string sec = qifSection(line);
        if (sec == "invst") inv = true;
        else if (sec == "bank" || sec == "cash" || sec == "ccard" || sec == "otha" || sec == "othl" || sec == "oth") other = true;
    });
    return inv && !other;
}

InvStatement parseQifInvestments(const std::string& text) {
    InvStatement st;
    std::string section;
    QifRec cur;
    std::vector<QifRec> accounts, secs, txns;
    bool any = false;
    size_t records = 0;
    auto flush = [&] {
        if (any) {
            checkImportRecordCount(++records);
            if (section == "account") accounts.push_back(cur);
            else if (section == "security") secs.push_back(cur);
            else if (section == "invst") txns.push_back(cur);
        }
        cur = QifRec();
        any = false;
    };
    qifEachLine(text, [&](std::string& line, size_t) {
        if (trim(line).empty()) return;
        if (line[0] == '!') {
            flush();
            if (std::string s = qifSection(line); !s.empty()) section = s;
            return;
        }
        if (line[0] == '^') {
            flush();
            return;
        }
        char code = static_cast<char>(std::toupper(static_cast<unsigned char>(line[0])));
        std::string value = trim(line.substr(1));
        // split lines (S/E/$) repeat in a record: keep the first of each
        if (cur.f.count(code) && (code == '$' || code == 'L' || code == 'M' || code == 'P')) return;
        cur.f[code] = value;
        any = true;
    });
    flush();
    for (auto& a : accounts)
        if (st.acctId.empty() && iequals(trim(a.get('T')), "Invst")) st.acctId = trim(a.get('N'));
    if (st.acctId.empty() && !accounts.empty()) st.acctId = trim(accounts.front().get('N'));

    // the securities by key, name and ticker (lower case): each item finds its own in constant time
    std::unordered_set<std::string> keys;
    std::unordered_map<std::string, std::string> byName, byTicker;
    auto add = [&](const InvSecurityInfo& s) {
        if (!keys.insert(invSecurityKey(s)).second) return;
        checkImportCount(keys.size(), kMaxImportSecurities, "securities");
        st.securities.push_back(s);
        byName.emplace(lower(s.name), invSecurityKey(s));
        if (!s.ticker.empty()) byTicker.emplace(lower(s.ticker), invSecurityKey(s));
    };
    for (auto& r : secs) {
        InvSecurityInfo s;
        s.name = trim(r.get('N'));
        s.ticker = upper(trim(r.get('S')));
        s.type = qifSecType(r.get('T'));
        if (invSecurityKey(s).empty()) continue;
        add(s);
    }
    auto resolve = [&](const std::string& y) -> std::string {
        std::string v = trim(y);
        if (v.empty()) return {};
        if (auto it = byName.find(lower(v)); it != byName.end()) return it->second;
        if (auto it = byTicker.find(lower(v)); it != byTicker.end()) return it->second;
        InvSecurityInfo s;
        s.name = v;
        add(s);
        return invSecurityKey(s);
    };

    static const std::set<std::string> xVariants = {"buyx", "sellx", "divx", "intincx", "cglongx", "cgshortx", "cgmidx",
                                                    "miscincx", "miscexpx", "margintx"};
    int group = 0;
    std::map<std::string, int> seen;
    std::map<std::string, std::pair<int, Date>> skipped;
    std::vector<std::string> skippedOrder;
    for (auto& r : txns) {
        std::string raw = trim(r.get('N'));
        std::string act = lower(raw);
        std::string d = r.get('D');
        std::string dd;
        for (char c : d)
            if (c != ' ') dd += c;
        auto date = Date::parse(dd);
        std::string numProblem;  // a number that can't be read or is too large: wins over the rest
        auto amtT = money(r.has('T') ? r.get('T') : r.get('U'), &numProblem);
        auto amtX = money(r.get('$'), &numProblem);
        auto q = fixed4(r.get('Q'), &numProblem);
        auto p = price4(r.get('I'), &numProblem);
        auto o = money(r.get('O'), &numProblem);

        InvStmtItem base;
        base.date = date.value_or(Date());
        base.rawType = raw;
        base.name = r.get('P');
        base.memo = r.get('M');
        std::string lAcct = qifAccountName(r.get('L'));
        bool lIsAccount = trim(r.get('L')).rfind('[', 0) == 0;
        std::string y = r.get('Y');

        bool isX = xVariants.count(act) > 0;
        std::string b = isX ? act.substr(0, act.size() - 1) : act;

        InvStmtItem it = base;
        Money tAbs = amtT.value_or(Money()).abs();
        auto income = [&](InvAction a, const char* kind, bool sec) {
            it.action = a;
            it.incomeKind = kind;
            it.amount = tAbs;
            it.total = tAbs;
            if (sec) it.secKey = resolve(y);
        };
        bool ok = true;
        try {
        if (b == "buy" || b == "sell") {
            it.action = b == "buy" ? InvAction::Buy : InvAction::Sell;
            it.secKey = resolve(y);
            it.qty = absQ(q);
            it.price = absQ(p);
            it.commission = o.value_or(Money()).abs();
            if (b == "buy" && q && *q < 0) it.problem = kNegativeBuy;
            else if (p && *p < 0) it.problem = kNegativePrice;
            if (!sizesOk(it) || (amtT && hugeMoney(*amtT))) {
                it.problem = kTooLarge;
            } else if (amtT) {
                Money net = it.action == InvAction::Buy ? tAbs - it.commission : tAbs + it.commission;
                if (it.price == 0 && it.qty > 0 && net.cents > 0) it.price = priceOf(net, it.qty);
                if (it.qty == 0 && it.price > 0 && net.cents > 0) it.qty = mulDivRound(net.cents, kQtyScale * kPriceScale / 100, it.price);
            }
            if (it.problem != kTooLarge) {
                std::string first = it.problem;
                totalWins(it, amtT ? std::optional<Money>(tAbs) : std::nullopt);
                if (!first.empty()) it.problem = first;
            }
        } else if (b == "div") {
            income(InvAction::Dividend, "DIV", true);
        } else if (b == "intinc") {
            income(InvAction::Interest, "INTEREST", false);
        } else if (b == "cglong" || b == "cgmid") {
            income(InvAction::Dividend, "CGLONG", true);
        } else if (b == "cgshort") {
            income(InvAction::Dividend, "CGSHORT", true);
        } else if (b == "miscinc") {
            income(InvAction::Interest, "MISC", false);
        } else if (b == "miscexp" || b == "margint") {
            it.action = InvAction::Fee;
            it.amount = tAbs;
            it.total = -tAbs;
        } else if (act == "reinvdiv" || act == "reinvint" || act == "reinvlg" || act == "reinvsh" || act == "reinvmd") {
            it.action = InvAction::Reinvest;
            it.incomeKind = act == "reinvdiv" ? "DIV" : act == "reinvint" ? "INTEREST" : act == "reinvsh" ? "CGSHORT" : "CGLONG";
            it.secKey = resolve(y);
            it.amount = tAbs;
            it.qty = absQ(q);
            it.price = absQ(p);
            it.commission = o.value_or(Money()).abs();
        } else if (act == "shrsin" || act == "shrsout") {
            it.action = act == "shrsin" ? InvAction::AddShares : InvAction::RemoveShares;
            it.secKey = resolve(y);
            it.qty = absQ(q);
            it.price = absQ(p);
            if (amtT) it.amount = tAbs;
            else if (it.price > 0) it.amount = valueOf(it.qty, it.price);
        } else if (act == "stksplit") {
            it.action = InvAction::Split;
            it.secKey = resolve(y);
            if (q && *q > 0) {
                it.splitNum = *q;
                it.splitDen = 10 * kQtyScale;
                reduce(it.splitNum, it.splitDen);
            }
        } else if (act == "xin" || act == "contribx" || act == "xout" || act == "withdrwx") {
            it.action = (act == "xin" || act == "contribx") ? InvAction::TransferIn : InvAction::TransferOut;
            Money a = (amtX ? *amtX : amtT.value_or(Money())).abs();
            it.amount = a;
            it.total = it.action == InvAction::TransferIn ? a : -a;
            it.transferAccount = lAcct;
        } else if (act == "cash") {
            Money t = amtT ? *amtT : amtX.value_or(Money());
            it.amount = t.abs();
            it.total = t;
            if (lIsAccount && !lAcct.empty()) {
                it.action = t.isNegative() ? InvAction::TransferOut : InvAction::TransferIn;
                it.transferAccount = lAcct;
            } else if (t.isNegative()) {
                it.action = InvAction::Fee;
            } else {
                it.action = InvAction::Interest;
                it.incomeKind = "MISC";
            }
        } else {
            ok = false;
        }
        } catch (const std::overflow_error&) {
            it.problem = kTooLarge;  // shares x price beyond any amount
        }
        if (!numProblem.empty()) it.problem = numProblem;
        if (ok && it.problem.empty() && (!sizesOk(it) || (amtX && hugeMoney(*amtX)) || (amtT && hugeMoney(*amtT)))) it.problem = kTooLarge;
        if (!ok) {
            std::string key = raw.empty() ? "(no action)" : raw;
            auto& s = skipped[key];
            if (s.first++ == 0) {
                s.second = base.date;
                skippedOrder.push_back(key);
            }
            continue;
        }
        if (!date) {
            st.notes.push_back("Skipped 1 " + raw + " record: its date \"" + d + "\" can't be read.");
            continue;
        }
        std::vector<InvStmtItem> made;
        if (isX) {
            ++group;
            InvStmtItem tr = base;
            Money a = (amtX ? *amtX : amtT.value_or(Money())).abs();
            if (a.isZero()) a = it.total.abs();
            tr.amount = a;
            tr.transferAccount = lAcct;
            tr.group = it.group = group;
            bool moneyIn = b == "buy" || b == "miscexp" || b == "margint";
            tr.action = moneyIn ? InvAction::TransferIn : InvAction::TransferOut;
            tr.total = moneyIn ? a : -a;
            if (moneyIn) made = {tr, it};
            else made = {it, tr};
        } else {
            made = {it};
        }
        for (auto& m : made) {
            if (!numProblem.empty()) m.problem = numProblem;  // the transfer half of an X variant too
            if (m.problem.empty() && !sizesOk(m)) m.problem = kTooLarge;
            Money amt = (m.action == InvAction::Buy || m.action == InvAction::Sell) ? m.total : m.amount;
            std::string k = std::to_string(m.date.ymd) + "|" + std::to_string(static_cast<int>(m.action)) + "|" + m.rawType + "|" +
                            m.secKey + "|" + std::to_string(m.qty) + "|" + std::to_string(amt.cents);
            int n = seen[k]++;
            m.fitid = "qif:" + hex16(fnv1a(k + "|" + std::to_string(n)));
            if (!st.start.valid() || m.date < st.start) st.start = m.date;
            if (!st.end.valid() || m.date > st.end) st.end = m.date;
            checkImportItemCount(st.items.size() + 1);
            st.items.push_back(std::move(m));
        }
    }
    for (auto& key : skippedOrder) {
        auto& s = skipped[key];
        st.notes.push_back("Skipped " + std::to_string(s.first) + " \"" + key + "\" record" + (s.first > 1 ? "s" : "") +
                           (s.second.valid() ? " (first on " + s.second.us() + ")" : "") + ": that action is not supported");
    }
    st.asOf = st.end;
    return st;
}

// ---------------------------------------------------------------- plan

namespace {

std::string accountKindPhrase(const Account& a) {
    if (a.type == AccountType::Income || a.type == AccountType::Expense) return "a category";
    switch (a.kind) {
        case AccountKind::Bank: return "a bank account";
        case AccountKind::Cash: return "a cash account";
        case AccountKind::CreditCard: return "a credit card account";
        case AccountKind::Loan: return "a loan account";
        default: break;
    }
    switch (a.type) {
        case AccountType::Liability: return "a liability account";
        case AccountType::Equity: return "an equity account";
        default: return "an asset account";
    }
}

std::set<Id> subtreeOf(const Ledger& l, Id inv) {
    auto d = l.descendants(inv);
    return {d.begin(), d.end()};
}

std::string idList(const std::set<Id>& ids) {
    std::string s;
    for (Id id : ids) s += (s.empty() ? "" : ",") + std::to_string(id);
    return s.empty() ? "0" : s;
}

bool transferTarget(const std::set<Id>& mine, const Account& a) {
    return !mine.count(a.id) && (a.type == AccountType::Asset || a.type == AccountType::Liability) && !isSecurityAccount(a) &&
           !a.placeholder;
}

Id proposeTransferAccount(const Ledger& l, const std::set<Id>& mine, const InvStmtItem& it) {
    if (!it.transferAccount.empty()) {
        // the account the file names, if it is open (a closed one is never proposed: the user picks)
        for (auto& a : l.accounts())
            if (transferTarget(mine, a) && !a.hidden && iequals(a.fullName, it.transferAccount)) return a.id;
        for (auto& a : l.accounts())
            if (transferTarget(mine, a) && !a.hidden && iequals(a.name, it.transferAccount)) return a.id;
        return kNoId;
    }
    std::string text = upper(it.name + " " + it.memo);
    Id best = kNoId;
    size_t bestLen = 0;
    for (auto& a : l.accounts()) {
        if (!transferTarget(mine, a) || a.hidden) continue;
        for (const std::string* s : {&a.name, &a.description}) {
            std::string u = upper(trim(*s));
            if (u.size() >= 3 && u.size() > bestLen && text.find(u) != std::string::npos) {
                best = a.id;
                bestLen = u.size();
            }
        }
    }
    if (best != kNoId) return best;
    for (auto& a : l.accounts())
        if (transferTarget(mine, a) && !a.hidden && a.kind == AccountKind::Bank) return a.id;
    return kNoId;
}

std::string uidMetaKey(const InvSecurityInfo& s) {
    return "sec_uid:" + (s.uniqueIdType.empty() ? std::string("CUSIP") : upper(s.uniqueIdType)) + ":" + s.uniqueId;
}

void matchSecurity(const Ledger& l, const std::vector<Security>& existing, InvPlanSecurity& ps) {
    const auto& in = ps.info;
    ps.conflict.clear();
    ps.candidates.clear();
    auto hit = [&](const Security& s, const std::string& by) {
        ps.securityId = s.id;
        ps.matchedBy = by;
        ps.symbol = s.symbol;
        ps.name = s.name;
        ps.type = s.type;
    };
    const std::string idType = in.uniqueIdType.empty() ? std::string("CUSIP") : upper(in.uniqueIdType);
    std::optional<Security> byTicker, byUid;
    if (!in.ticker.empty()) byTicker = findSecurity(l, in.ticker);
    if (!in.uniqueId.empty()) {
        std::string v = l.meta(uidMetaKey(in));
        if (!v.empty()) byUid = security(l, std::strtoll(v.c_str(), nullptr, 10));
    }
    if (byUid && !in.ticker.empty() && !iequals(trim(in.ticker), trim(byUid->symbol))) {
        // The remembered id names one security and the file's ticker says another (or one the book
        // doesn't have): the remembered id never wins on its own. The review shows it, the user picks.
        ps.securityId = kNoId;
        ps.matchedBy.clear();
        ps.candidates = {byUid->id};
        if (byTicker && byTicker->id != byUid->id) {
            ps.candidates.push_back(byTicker->id);
            ps.conflict = idType + " " + in.uniqueId + " is " + byUid->symbol + " in your book, but the file calls it " + in.ticker +
                          ", which is another security (" + byTicker->name + ")";
        } else {
            ps.conflict = idType + " " + in.uniqueId + " is remembered for " + byUid->symbol + " in your book, but the file calls it " +
                          in.ticker;
        }
        ps.symbol = in.ticker;
        ps.name = in.name;
        ps.type = in.type;
        return;
    }
    if (byUid) return hit(*byUid, idType);
    if (byTicker) return hit(*byTicker, "ticker");
    // a QIF security known only by what the Y line says: "VTI"
    bool qifTicker = in.uniqueId.empty() && in.ticker.empty() && tickerLooking(in.name);
    if (qifTicker)
        if (auto s = findSecurity(l, in.name)) return hit(*s, "ticker");
    // A name identifies a security only when the file gives no ticker and no id (a QIF), and only
    // when exactly one security has it.
    if (in.ticker.empty() && in.uniqueId.empty() && !in.name.empty()) {
        std::vector<const Security*> same;
        for (auto& s : existing)
            if (iequals(trim(s.name), trim(in.name))) same.push_back(&s);
        if (same.size() == 1) return hit(*same.front(), "name");
        if (same.size() > 1) {
            ps.securityId = kNoId;
            ps.matchedBy.clear();
            for (auto* s : same) ps.candidates.push_back(s->id);
            ps.conflict = std::to_string(same.size()) + " securities in your book are named " + trim(in.name);
            ps.symbol.clear();
            ps.name = in.name;
            ps.type = in.type;
            return;
        }
    }
    // new
    ps.securityId = kNoId;
    ps.matchedBy.clear();
    std::string sym = in.ticker;
    if (sym.empty() && qifTicker) sym = upper(in.name);
    if (sym.empty() && tickerLooking(ps.key) && lookupTicker(ps.key)) sym = ps.key;
    ps.symbol = sym;
    auto known = sym.empty() ? std::nullopt : lookupTicker(sym);
    ps.type = known ? known->type : in.type;
    if (!in.name.empty() && !(qifTicker && known)) ps.name = in.name;
    else if (known) ps.name = known->name;
    else ps.name = in.name.empty() ? sym : in.name;
}

Id rememberedFor(const Ledger& l, const InvSecurityInfo& info) {
    if (info.uniqueId.empty()) return kNoId;
    std::string v = l.meta(uidMetaKey(info));
    if (v.empty()) return kNoId;
    auto s = security(l, std::strtoll(v.c_str(), nullptr, 10));
    return s ? s->id : kNoId;
}

// See InvUidMemory: a file's id is remembered on its own only for a security this import creates,
// or one whose symbol is the file's ticker, and never in place of what the book remembers.
void updateUidMemory(const Ledger& l, InvPlanSecurity& ps) {
    ps.uidRememberedFor = rememberedFor(l, ps.info);
    if (ps.info.uniqueId.empty() || (ps.securityId == kNoId && !ps.candidates.empty())) {
        ps.uidMemory = InvUidMemory::None;
        return;
    }
    if (ps.securityId != kNoId && ps.uidRememberedFor == ps.securityId) {
        ps.uidMemory = InvUidMemory::Known;
        return;
    }
    if (ps.uidRememberedFor == kNoId) {
        if (ps.securityId == kNoId) {  // created by this import
            ps.uidMemory = InvUidMemory::Auto;
            return;
        }
        auto s = security(l, ps.securityId);
        if (s && !trim(ps.info.ticker).empty() && iequals(trim(ps.info.ticker), trim(s->symbol))) {
            ps.uidMemory = InvUidMemory::Auto;
            return;
        }
    }
    ps.uidMemory = InvUidMemory::Ask;
}

std::string symbolOfPlan(const Ledger& l, const InvPlan& plan, int idx) {
    if (idx < 0 || idx >= static_cast<int>(plan.securities.size())) return {};
    auto& ps = plan.securities[static_cast<size_t>(idx)];
    if (ps.securityId != kNoId)
        if (auto s = security(l, ps.securityId)) return s->symbol;
    if (!trim(ps.symbol).empty()) return upper(trim(ps.symbol));
    return ps.name.empty() ? ps.key : ps.name;
}

bool isTransfer(InvAction a) { return a == InvAction::TransferIn || a == InvAction::TransferOut; }

// On one day: money and shares coming in before what goes out (as Invest.h replays).
int dayRank(InvAction a) {
    switch (a) {
        case InvAction::TransferIn: return 0;
        case InvAction::Buy: case InvAction::Reinvest: case InvAction::AddShares:
        case InvAction::Dividend: case InvAction::Interest: return 1;
        case InvAction::Split: return 2;
        case InvAction::Sell: case InvAction::RemoveShares: return 3;
        default: return 4;
    }
}

}  // namespace

std::string describeInvItem(const InvStmtItem& it, const std::string& symbol) {
    std::string s = it.date.valid() ? it.date.us() : std::string("(no date)");
    s += " ";
    auto sym = [&] { return symbol.empty() ? std::string() : " " + symbol; };
    switch (it.action) {
        case InvAction::Buy: s += "Buy " + formatQty(it.qty) + sym(); break;
        case InvAction::Sell: s += "Sell " + formatQty(it.qty) + sym(); break;
        case InvAction::Dividend: s += "Dividend" + sym() + " " + it.amount.format(); break;
        case InvAction::Reinvest: s += "Reinvest " + it.amount.format() + sym(); break;
        case InvAction::Interest: s += "Interest " + it.amount.format(); break;
        case InvAction::Fee: s += "Fee " + it.amount.format(); break;
        case InvAction::TransferIn: s += "Transfer in " + it.amount.format(); break;
        case InvAction::TransferOut: s += "Transfer out " + it.amount.format(); break;
        case InvAction::AddShares: s += "Add " + formatQty(it.qty) + sym(); break;
        case InvAction::RemoveShares: s += "Remove " + formatQty(it.qty) + sym(); break;
        case InvAction::Split:
            s += "Stock split " + std::to_string(it.splitNum) + "-for-" + std::to_string(it.splitDen) + sym();
            break;
    }
    return s;
}

std::string invImportRefusal(const Ledger& l, Id accountId) {
    auto* a = l.account(accountId);
    if (!a) return "Choose the investment account to import into.";
    if (isInvestmentAccount(*a)) return {};
    if (isSecurityAccount(*a) && investmentAccountOf(l, accountId) != kNoId) return {};
    return a->name + " is " + accountKindPhrase(*a) +
           ". An investment statement holds trades and share balances, which only an investment account can track. "
           "Choose an investment account, or create one (New account > Investment).";
}

InvPlan planInvImport(const Ledger& l, Id accountId, const InvStatement& st) {
    if (auto why = invImportRefusal(l, accountId); !why.empty()) fail(why);
    Id inv = investmentAccountOf(l, accountId);
    InvPlan plan;
    plan.accountId = inv;
    plan.stmt = st;
    auto mine = subtreeOf(l, inv);

    // securities the items use
    std::map<std::string, int> secIndex;
    auto existing = securities(l);
    for (auto& it : st.items) {
        if (it.secKey.empty() || !actionUsesSecurity(it.action) || secIndex.count(it.secKey)) continue;
        InvPlanSecurity ps;
        ps.key = it.secKey;
        if (auto* info = st.security(it.secKey)) ps.info = *info;
        else ps.info.name = it.secKey;
        matchSecurity(l, existing, ps);
        secIndex[it.secKey] = static_cast<int>(plan.securities.size());
        plan.securities.push_back(std::move(ps));
    }

    // what is already in the account
    auto rows = investmentRegister(l, inv);
    std::vector<bool> rowUsed(rows.size(), false);
    std::unordered_map<Id, size_t> rowOfTxn;
    for (size_t i = 0; i < rows.size(); ++i) rowOfTxn[rows[i].txnId] = i;
    std::set<Id> claimed;
    auto claim = [&](Id txnId) {
        claimed.insert(txnId);
        if (auto r = rowOfTxn.find(txnId); r != rowOfTxn.end()) rowUsed[r->second] = true;
    };
    struct Cand {
        Id splitId, txnId;
        Money amount;
        Date date;
    };
    std::vector<Cand> cands;
    {
        auto q = l.db().prepare(
            "SELECT s.id,s.txn_id,s.amount,t.date FROM splits s JOIN transactions t ON t.id=s.txn_id "
            "WHERE s.account_id=? AND s.fitid='' AND s.state<>'y' ORDER BY t.date,t.id");
        q.bind(1, inv);
        while (q.step()) {
            Id txn = q.i64(1);
            auto r = rowOfTxn.find(txn);
            if (r == rowOfTxn.end() || !isTransfer(rows[r->second].action)) continue;  // only transfers wait for a FITID
            cands.push_back({q.i64(0), txn, Money(q.i64(2)), Date(q.i32(3))});
        }
    }
    auto fitidQ = l.db().prepare("SELECT id,txn_id FROM splits WHERE fitid=? AND account_id IN (" + idList(mine) + ") LIMIT 1");

    auto sameRow = [&](const InvStmtItem& it, int secIdx) -> int {
        Id secId = secIdx >= 0 ? plan.securities[static_cast<size_t>(secIdx)].securityId : kNoId;
        bool usesSec = actionUsesSecurity(it.action);
        if (usesSec && secId == kNoId) return -1;  // a new security has no history
        for (size_t i = 0; i < rows.size(); ++i) {
            auto& r = rows[i];
            if (rowUsed[i] || claimed.count(r.txnId) || r.date != it.date || r.action != it.action) continue;
            if (usesSec) {
                bool inferredDividend = it.action == InvAction::Dividend && !r.stored && r.securityId == kNoId;
                if (r.securityId != secId && !inferredDividend) continue;
            } else if (r.securityId != kNoId) {
                continue;
            }
            if (actionUsesShares(it.action) && (r.qty < 0 ? -r.qty : r.qty) != it.qty) continue;
            switch (it.action) {
                case InvAction::Buy:
                case InvAction::Sell:
                    if (r.cashEffect.abs() != it.total.abs()) continue;
                    break;
                case InvAction::Dividend: case InvAction::Interest: case InvAction::Fee: case InvAction::Reinvest:
                case InvAction::TransferIn: case InvAction::TransferOut:
                    if (r.amount.abs() != it.amount) continue;
                    break;
                default: break;
            }
            return static_cast<int>(i);
        }
        return -1;
    };

    for (auto& it : st.items) {
        InvPlanItem pi;
        pi.src = it;
        if (!it.secKey.empty() && actionUsesSecurity(it.action)) pi.security = secIndex[it.secKey];
        if (isTransfer(it.action)) pi.otherAccountId = proposeTransferAccount(l, mine, it);
        // 1. FITID
        if (!it.fitid.empty()) {
            fitidQ.bind(1, it.fitid);
            if (fitidQ.step()) {
                pi.action = InvImportAction::Duplicate;
                pi.include = false;
                pi.matchedTxnId = fitidQ.i64(1);
                pi.matchedBy = "FITID";
                claim(pi.matchedTxnId);
            }
            fitidQ.reset();
            if (pi.action == InvImportAction::Duplicate) {
                plan.items.push_back(std::move(pi));
                continue;
            }
        }
        // 2. a transfer entered elsewhere, waiting for its FITID
        if (isTransfer(it.action)) {
            int best = -1, bestDist = 1 << 30;
            for (size_t i = 0; i < cands.size(); ++i) {
                auto& c = cands[i];
                if (claimed.count(c.txnId) || c.amount != it.total) continue;
                int dist = std::abs(c.date.toDays() - it.date.toDays());
                if (dist > 5 || dist >= bestDist) continue;
                best = static_cast<int>(i);
                bestDist = dist;
            }
            if (best >= 0) {
                auto& c = cands[static_cast<size_t>(best)];
                pi.action = InvImportAction::Match;
                pi.matchedTxnId = c.txnId;
                pi.matchedSplitId = c.splitId;
                pi.matchedBy = bestDist == 0 ? "same date and amount, no FITID yet" : "same amount within 5 days, no FITID yet";
                claim(c.txnId);
                plan.items.push_back(std::move(pi));
                continue;
            }
        }
        // 3. the same transaction entered by hand
        if (int r = sameRow(it, pi.security); r >= 0) {
            pi.action = InvImportAction::Duplicate;
            pi.include = false;
            pi.matchedTxnId = rows[static_cast<size_t>(r)].txnId;
            pi.matchedBy = "same date, action, security, shares and amount";
            claim(pi.matchedTxnId);
            plan.items.push_back(std::move(pi));
            continue;
        }
        plan.items.push_back(std::move(pi));
    }
    revalidateInvPlan(l, plan);
    return plan;
}

bool invSecurityInUse(const InvPlan& plan, int sec) {
    for (auto& it : plan.items)
        if (it.action == InvImportAction::New && it.include && it.security == sec) return true;
    return false;
}

void revalidateInvPlan(const Ledger& l, InvPlan& plan) {
    auto mine = subtreeOf(l, plan.accountId);
    for (auto& ps : plan.securities) updateUidMemory(l, ps);
    // new securities in use, and symbols two of them would share
    std::vector<bool> used(plan.securities.size(), false);
    for (auto& it : plan.items)
        if (it.action == InvImportAction::New && it.include && it.security >= 0 && it.security < static_cast<int>(used.size()))
            used[static_cast<size_t>(it.security)] = true;
    std::map<std::string, int> symbols;
    for (size_t i = 0; i < plan.securities.size(); ++i)
        if (used[i] && plan.securities[i].securityId == kNoId && plan.securities[i].candidates.empty())
            ++symbols[upper(trim(plan.securities[i].symbol))];

    for (auto& pi : plan.items) {
        pi.error.clear();
        if (pi.action != InvImportAction::New || !pi.include) continue;
        const auto& it = pi.src;
        if (!it.problem.empty()) {
            pi.error = it.problem;
            continue;
        }
        if (!it.date.valid()) {
            pi.error = "The statement gives no date for this item.";
            continue;
        }
        if (actionUsesSecurity(it.action)) {
            if (pi.security < 0 || pi.security >= static_cast<int>(plan.securities.size())) {
                pi.error = "The statement names no security for this item.";
                continue;
            }
            auto& ps = plan.securities[static_cast<size_t>(pi.security)];
            if (ps.securityId == kNoId && !ps.candidates.empty()) {
                pi.error = "Security conflict: " + ps.conflict + ". Choose which security it is (Security conflicts, below).";
                continue;
            }
            if (ps.securityId == kNoId) {
                std::string label = ps.name.empty() ? ps.key : ps.name;
                Security s;
                s.symbol = ps.symbol;
                s.name = ps.name;
                if (auto why = validateSecurity(l, s); !why.empty()) {
                    pi.error = "New security " + label + ": " + why;
                    continue;
                }
                if (symbols[upper(trim(ps.symbol))] > 1) {
                    pi.error = "Two new securities would both be " + upper(trim(ps.symbol)) + ". Give each its own symbol.";
                    continue;
                }
            } else if (!security(l, ps.securityId)) {
                pi.error = "That security no longer exists.";
                continue;
            }
        }
        switch (it.action) {
            case InvAction::Buy:
            case InvAction::Sell:
                if (it.qty <= 0) pi.error = "The statement gives no number of shares.";
                else if (it.price <= 0) pi.error = "The statement gives no price per share.";
                else if (it.action == InvAction::Sell && it.commission > valueOf(it.qty, it.price))
                    pi.error = "The commission is larger than the proceeds.";
                break;
            case InvAction::Reinvest:
                if (it.amount.cents <= 0) pi.error = "The statement gives no amount.";
                else if (it.qty <= 0 && it.price <= 0) pi.error = "The statement gives neither the shares nor the price.";
                break;
            case InvAction::Dividend: case InvAction::Interest: case InvAction::Fee:
            case InvAction::TransferIn: case InvAction::TransferOut:
                if (it.amount.cents <= 0) pi.error = "The statement gives no amount.";
                break;
            case InvAction::AddShares:
            case InvAction::RemoveShares:
                if (it.qty <= 0) pi.error = "The statement gives no number of shares.";
                break;
            case InvAction::Split:
                if (it.splitNum <= 0 || it.splitDen <= 0) pi.error = "The statement gives no split ratio.";
                else if (it.splitNum == it.splitDen) pi.error = "The split ratio leaves the shares unchanged.";
                break;
        }
        if (!pi.error.empty()) continue;
        if (isTransfer(it.action)) {
            auto* o = l.account(pi.otherAccountId);
            if (!o) pi.error = it.action == InvAction::TransferIn ? "Choose where the money comes from." : "Choose where the money goes.";
            else if (mine.count(o->id)) pi.error = "Choose an account other than this investment account.";
            else if (o->hidden) pi.error = o->name + " is closed. Choose an open account.";
            else if (o->placeholder) pi.error = o->name + " only groups other accounts. Choose one of them.";
            else if (isSecurityAccount(*o)) pi.error = "Transfer cash to or from a cash account, not a holding.";
            else if (o->type == AccountType::Income || o->type == AccountType::Expense)
                pi.error = "Choose an account, not a category, for the transfer.";
        }
    }
}

std::string chooseInvSecurity(const Ledger& l, InvPlan& plan, int sec, Id securityId) {
    if (sec < 0 || sec >= static_cast<int>(plan.securities.size())) return "That security is not in this file.";
    auto& ps = plan.securities[static_cast<size_t>(sec)];
    if (securityId == kNoId) {
        // a conflict the user says is a new security: created with the file's ticker and name
        if (ps.candidates.empty() && !ps.chosenNew) return "Choose one of the securities the file's identifiers name.";
        ps.securityId = kNoId;
        ps.matchedBy.clear();
        ps.symbol = upper(trim(ps.info.ticker));
        ps.name = !trim(ps.info.name).empty() ? trim(ps.info.name) : ps.symbol;
        ps.type = ps.info.type;
        ps.conflict.clear();
        ps.candidates.clear();
        ps.chosenNew = true;
        revalidateInvPlan(l, plan);
        return {};
    }
    auto s = security(l, securityId);
    if (!s) return "That security no longer exists.";
    if (!ps.candidates.empty() && std::find(ps.candidates.begin(), ps.candidates.end(), securityId) == ps.candidates.end())
        return "Choose one of the securities the file's identifiers name.";
    ps.securityId = s->id;
    ps.matchedBy = "your choice";
    ps.symbol = s->symbol;
    ps.name = s->name;
    ps.type = s->type;
    ps.conflict.clear();
    ps.candidates.clear();
    ps.chosenNew = false;
    revalidateInvPlan(l, plan);
    return {};
}

// ---------------------------------------------------------------- remembered ids

std::vector<RememberedSecurityId> rememberedSecurityIds(const Ledger& l, Id securityId) {
    std::vector<RememberedSecurityId> out;
    auto q = l.db().prepare("SELECT key,value FROM meta WHERE key LIKE 'sec_uid:%' ORDER BY key");
    while (q.step()) {
        if (std::strtoll(q.str(1).c_str(), nullptr, 10) != securityId) continue;
        std::string rest = q.str(0).substr(8);  // "<type>:<id>"
        auto colon = rest.find(':');
        if (colon == std::string::npos) continue;
        out.push_back({rest.substr(0, colon), rest.substr(colon + 1)});
    }
    return out;
}

void forgetSecurityId(Ledger& l, Id securityId, const RememberedSecurityId& id) {
    std::string key = "sec_uid:" + id.type + ":" + id.id;
    if (std::strtoll(l.meta(key).c_str(), nullptr, 10) != securityId) return;
    auto q = l.db().prepare("DELETE FROM meta WHERE key=?");
    q.bind(1, key);
    q.run();
    l.touch();
}

// ---------------------------------------------------------------- apply

InvApplyResult applyInvImport(Ledger& l, const InvPlan& planIn) {
    if (auto why = invImportRefusal(l, planIn.accountId); !why.empty()) fail(why);
    InvPlan plan = planIn;
    plan.accountId = investmentAccountOf(l, planIn.accountId);
    const Id inv = plan.accountId;
    revalidateInvPlan(l, plan);

    // every new security in use must be creatable before anything is written
    std::vector<bool> used(plan.securities.size(), false);
    for (auto& it : plan.items)
        if (it.action == InvImportAction::New && it.include && it.security >= 0 && it.security < static_cast<int>(used.size()))
            used[static_cast<size_t>(it.security)] = true;
    for (size_t i = 0; i < plan.securities.size(); ++i) {
        auto& ps = plan.securities[i];
        if (!used[i] || ps.securityId != kNoId) continue;
        if (!ps.candidates.empty()) fail("Security conflict: " + ps.conflict + ". Choose which security it is first.");
        Security s;
        s.symbol = ps.symbol;
        s.name = ps.name;
        if (auto why = validateSecurity(l, s); !why.empty())
            fail("The new security " + (ps.name.empty() ? ps.key : ps.name) + " can't be created: " + why);
    }
    for (auto& it : plan.items)
        if (it.action == InvImportAction::New && it.include && !it.error.empty())
            fail(describeInvItem(it.src, symbolOfPlan(l, plan, it.security)) + ": " + it.error);

    InvApplyResult r;
    try {
        DbTxn tx(l.db());
        for (size_t i = 0; i < plan.securities.size(); ++i) {
            auto& ps = plan.securities[i];
            if (used[i] && ps.securityId == kNoId) {
                Security s;
                s.symbol = ps.symbol;
                s.name = ps.name;
                s.type = ps.type;
                ps.securityId = createSecurity(l, s);
                ++r.securitiesCreated;
            }
            // The file's CUSIP is remembered for the security its rows went to only as the plan says
            // (InvUidMemory): on its own for a security this import created or whose symbol is the
            // file's ticker, never in place of another; otherwise only when the user ticked it.
            const bool remember = ps.uidMemory == InvUidMemory::Auto ? ps.uidRememberedFor == kNoId
                                                                      : ps.uidMemory == InvUidMemory::Ask && ps.rememberUid;
            if (used[i] && ps.securityId != kNoId && !ps.info.uniqueId.empty() && remember)
                l.setMeta(uidMetaKey(ps.info), std::to_string(ps.securityId));
        }

        std::vector<size_t> order;
        for (size_t i = 0; i < plan.items.size(); ++i)
            if (plan.items[i].action == InvImportAction::New && plan.items[i].include) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            auto& x = plan.items[a].src;
            auto& y = plan.items[b].src;
            if (x.date != y.date) return x.date < y.date;
            return dayRank(x.action) < dayRank(y.action);
        });

        auto stateQ = l.db().prepare("UPDATE splits SET state='c' WHERE id=? AND state='n'");
        auto stamp = [&](Id splitId, const std::string& fitid) {
            if (!fitid.empty()) l.setSplitFitid(splitId, fitid);
            stateQ.bind(1, splitId);
            stateQ.run();
        };

        for (size_t idx : order) {
            auto& pi = plan.items[idx];
            auto& it = pi.src;
            std::string label = describeInvItem(it, symbolOfPlan(l, plan, pi.security));
            InvTxn t;
            t.accountId = inv;
            t.action = it.action;
            t.date = it.date;
            if (actionUsesSecurity(it.action)) t.securityId = plan.securities[static_cast<size_t>(pi.security)].securityId;
            t.qty = it.qty;
            t.price = it.price;
            t.commission = it.commission;
            t.amount = it.amount;
            t.splitNum = it.splitNum;
            t.splitDen = it.splitDen;
            t.memo = !it.memo.empty() ? it.memo : it.name;
            if (isTransfer(it.action)) t.otherAccountId = pi.otherAccountId;
            bool capGains = it.incomeKind == "CGLONG" || it.incomeKind == "CGSHORT";
            if ((it.action == InvAction::Dividend || it.action == InvAction::Reinvest) && capGains) t.otherAccountId = capitalGainsAccount(l);
            if (it.action == InvAction::Reinvest && it.incomeKind == "INTEREST") t.otherAccountId = interestAccount(l);
            if (it.action == InvAction::Interest && it.incomeKind == "DIV") t.otherAccountId = dividendsAccount(l);
            if (it.action == InvAction::AddShares && t.amount.isZero() && t.price > 0) t.amount = valueOf(t.qty, t.price);
            Id txnId = kNoId;
            try {
                txnId = recordInvTxn(l, t, /*allowWarning*/ true);
            } catch (const std::exception& e) {
                fail(label + ": " + e.what());
            }
            auto txn = l.transaction(txnId);
            if (!txn) fail(label + ": the transaction was not recorded.");
            Id split = kNoId;
            for (auto& s : txn->splits)
                if (s.accountId == inv) { split = s.id; break; }
            auto mine = subtreeOf(l, inv);
            if (split == kNoId)
                for (auto& s : txn->splits)
                    if (mine.count(s.accountId)) { split = s.id; break; }
            if (split != kNoId) stamp(split, it.fitid);
            ++r.added;
        }
        for (auto& pi : plan.items) {
            if (pi.action == InvImportAction::Duplicate) ++r.duplicates;
            else if (pi.action == InvImportAction::Match && pi.include && pi.matchedSplitId != kNoId) {
                stamp(pi.matchedSplitId, pi.src.fitid);
                ++r.matched;
            }
        }
        tx.commit();
    } catch (const std::invalid_argument&) {
        l.reload();
        throw;
    } catch (const std::exception& e) {
        l.reload();
        throw std::invalid_argument(e.what());
    }
    l.touch();
    return r;
}

}  // namespace tf

