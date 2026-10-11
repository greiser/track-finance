#include "OfxImport.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <unordered_map>

#include "AccountOps.h"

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

Date ofxDate(const std::string& v) {
    if (v.size() < 8) return Date();
    int ymd = 0;
    for (int i = 0; i < 8; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(v[i]))) return Date();
        ymd = ymd * 10 + (v[i] - '0');
    }
    // a real date only: month 0 or 13, day 99 or year 0000 would reach every month table
    return Date(ymd).plausible() ? Date(ymd) : Date();
}

// One pass into a new string (replacing in place shifted the rest of the value for every entity:
// quadratic on a long value full of them).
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

const std::set<std::string>& noiseWords() {
    static const std::set<std::string> w = {"DEBIT", "CREDIT", "POS", "ACH", "PPD", "WEB", "PMT", "PMTS", "PAYMENT", "PAYMENTS",
                                            "AUTOPAY", "ONLINE", "CARD", "CHECK", "PURCHASE", "WITHDRAWAL", "DEPOSIT", "TRANSFER",
                                            "THE", "AND", "INC", "LLC", "CO", "COM", "WWW", "ATM", "TO", "FROM", "SAV", "CHK", "NE",
                                            "NW", "SE", "SW", "ST", "AVE", "BLVD", "XFER", "RECURRING", "DES", "ID", "INDN", "CO ID"};
    return w;
}

std::vector<std::string> tokens(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    auto push = [&] {
        if (cur.size() >= 3 && !noiseWords().count(cur)) out.push_back(cur);
        cur.clear();
    };
    for (char c : s) {
        if (std::isalpha(static_cast<unsigned char>(c))) cur += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        else push();
    }
    push();
    return out;
}

// token a ~ b when equal or one is a prefix of the other with >=4 chars shared (FEE~FEES, NATURAL~NAT handled loosely)
bool tokenLike(const std::string& a, const std::string& b) {
    if (a == b) return true;
    size_t n = std::min(a.size(), b.size());
    if (n < 3) return false;
    return a.compare(0, n, b, 0, n) == 0;
}

int tokenScore(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    int score = 0;
    for (auto& x : a)
        for (auto& y : b)
            if (tokenLike(x, y)) { ++score; break; }
    return score;
}

}  // namespace

std::vector<std::string> payeeTokens(const std::string& s) { return tokens(s); }
int payeeSimilarity(const std::vector<std::string>& a, const std::vector<std::string>& b) { return tokenScore(a, b); }

PayeeSuggester::PayeeSuggester(const Ledger& ledger) : ledger_(ledger) {
    for (auto& p : ledger.payees()) hist_.push_back({p, tokens(p)});
}

PayeeSuggester::Suggestion PayeeSuggester::suggest(const std::string& name, const std::string& memo, Id accountId,
                                                   bool allowNameMatch) const {
    Suggestion out;
    auto toks = tokens(name + " " + memo);
    int bestP = 0;
    const Hist* bp = nullptr;
    for (auto& h : hist_) {
        int s = tokenScore(toks, h.toks);
        // single-word payees ("Geico") match on one token; longer names need two
        int need = std::min<int>(2, static_cast<int>(h.toks.size()));
        if (s >= std::max(1, need) && s > bestP) { bestP = s; bp = &h; }
    }
    if (bp) {
        out.payee = bp->name;
        out.knownPayee = true;
        if (auto c = ledger_.lastCounterAccountForPayee(bp->name, accountId)) {
            out.counterAccountId = *c;
            out.fromHistory = true;
        }
    } else {
        out.payee = cleanBankPayee(name);
    }
    if (out.counterAccountId == kNoId && allowNameMatch) {
        // category name token match ("ATM FEE REBATE" -> Expenses:Bank Fees)
        int bestC = 0;
        for (auto& a : ledger_.accounts()) {
            if ((a.type != AccountType::Expense && a.type != AccountType::Income) || a.placeholder) continue;
            int s = tokenScore(toks, tokens(a.name));
            if (s > bestC) { bestC = s; out.counterAccountId = a.id; }
        }
    }
    return out;
}

std::string cleanBankPayee(const std::string& raw) {
    std::string s = trim(raw);
    // strip leading noise prefixes
    for (const char* p : {"DEBIT ", "POS ", "ACH ", "CHECKCARD ", "PURCHASE "}) {
        if (upper(s).rfind(p, 0) == 0) s = s.substr(std::strlen(p));
    }
    // cut at '#' or long digit runs / phone numbers
    std::string out;
    std::istringstream in(s);
    std::string w;
    while (in >> w) {
        bool digits = std::any_of(w.begin(), w.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
        if (w[0] == '#' || digits) break;
        auto uw = upper(w);
        if (uw == "PPD" || uw == "ACH" || uw == "AUTOPAY" || uw == "WEB" || uw == "PMT" || uw == "PAYMENTS") break;
        out += (out.empty() ? "" : " ");
        // Title case, but keep common banking acronyms upper case ("ATM Fee Rebate", not "Atm Fee Rebate")
        static const char* kAcronyms[] = {"ATM", "POS", "IRS", "USA", "LLC", "ATT", "CVS", "UPS", "DMV", "HOA"};
        bool acronym = false;
        for (auto* a : kAcronyms)
            if (uw == a) acronym = true;
        std::string t = acronym ? uw : lower(w);
        if (!acronym) t[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
        out += t;
    }
    return out.empty() ? trim(raw) : out;
}

std::vector<OfxStatement> parseOfxText(const std::string& text) {
    std::vector<OfxStatement> out;
    size_t pos = text.find("<OFX>");
    if (pos == std::string::npos) pos = text.find("<ofx>");
    if (pos == std::string::npos) throw std::runtime_error("not an OFX file (no <OFX> element)");
    OfxStatement* st = nullptr;
    OfxTxn* tx = nullptr;
    std::vector<std::string> path;
    OfxTxn curTxn;
    bool inTxn = false;
    while (pos < text.size()) {
        size_t lt = text.find('<', pos);
        if (lt == std::string::npos) break;
        size_t gt = text.find('>', lt);
        if (gt == std::string::npos) break;
        std::string tag = upper(trim(text.substr(lt + 1, gt - lt - 1)));
        pos = gt + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (tag[0] == '/') {
            std::string name = tag.substr(1);
            if (name == "STMTTRN" && inTxn && st) {
                // a transaction without a real date is not one the book can hold
                if (curTxn.posted.valid() || curTxn.user.valid()) st->txns.push_back(curTxn);
                inTxn = false;
            }
            // pop up to and including name
            auto it = std::find(path.rbegin(), path.rend(), name);
            if (it != path.rend()) path.erase(std::next(it).base(), path.end());
            continue;
        }
        size_t next = text.find('<', pos);
        std::string value = trim(text.substr(pos, (next == std::string::npos ? text.size() : next) - pos));
        if (value.empty()) {
            // aggregate open (OFX nests a few levels; a file nesting deeper is not tracked further,
            // so finding a close tag never scans an unbounded path)
            if (path.size() < 64) path.push_back(tag);
            if (tag == "STMTRS" || tag == "CCSTMTRS") {
                out.emplace_back();
                st = &out.back();
                st->creditCard = (tag == "CCSTMTRS");
            } else if (tag == "STMTTRN") {
                curTxn = OfxTxn();
                inTxn = true;
            }
            continue;
        }
        // leaf element; skip optional XML close tag
        value = decodeEntities(value);
        pos = next == std::string::npos ? text.size() : next;
        std::string close = "</" + tag + ">";
        if (text.compare(pos, close.size(), close) == 0 || upper(text.substr(pos, close.size())) == close) pos += close.size();
        if (!st) continue;
        std::string parent = path.empty() ? "" : path.back();
        if (inTxn) {
            if (tag == "TRNTYPE") curTxn.type = value;
            else if (tag == "DTPOSTED") curTxn.posted = ofxDate(value);
            else if (tag == "DTUSER") curTxn.user = ofxDate(value);
            else if (tag == "TRNAMT") curTxn.amount = Money::parse(value).value_or(Money());
            else if (tag == "FITID") curTxn.fitid = value;
            else if (tag == "CHECKNUM") curTxn.checkNum = value;
            else if (tag == "NAME") curTxn.name = value;
            else if (tag == "PAYEE" && curTxn.name.empty()) curTxn.name = value;
            else if (tag == "MEMO") curTxn.memo = value;
        } else if (parent == "BANKACCTFROM" || parent == "CCACCTFROM") {
            if (tag == "BANKID") st->bankId = value;
            else if (tag == "ACCTID") st->acctId = value;
            else if (tag == "ACCTTYPE") st->acctType = value;
        } else if (parent == "LEDGERBAL") {
            if (tag == "BALAMT") st->ledgerBalance = Money::parse(value);
            else if (tag == "DTASOF") st->ledgerBalanceDate = ofxDate(value);
        } else if (parent == "BANKTRANLIST") {
            if (tag == "DTSTART") st->start = ofxDate(value);
            else if (tag == "DTEND") st->end = ofxDate(value);
        } else if (tag == "CURDEF") {
            st->currency = value;
        }
    }
    (void)tx;
    if (out.empty()) throw std::runtime_error("OFX file contains no bank or credit card statement");
    for (auto& s : out)
        if (s.creditCard && s.acctType.empty()) s.acctType = "CREDITCARD";
    return out;
}

OfxStatementTotals statementTotals(const OfxStatement& st) {
    OfxStatementTotals t;
    for (auto& x : st.txns) (x.amount.cents > 0 ? t.deposits : t.withdrawals) += x.amount;
    if (st.ledgerBalance) {
        t.closing = *st.ledgerBalance;
        t.opening = *st.ledgerBalance - t.net();
    }
    return t;
}

std::vector<OfxStatement> parseOfxFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    return parseOfxText(ss.str());
}

std::optional<Id> findAccountForStatement(const Ledger& ledger, const OfxStatement& st) {
    if (st.acctId.empty()) return std::nullopt;
    for (auto& a : ledger.accounts())
        if (a.ofxAcctId == st.acctId) return a.id;
    // the account number typed in the account's details: in full, or its last four
    {
        std::optional<Id> found;
        int hits = 0;
        for (auto& a : ledger.accounts())
            if (!a.hidden && a.kind != AccountKind::Security && accountNumberMatches(a.number, st.acctId)) {
                // an exact number beats a last-four match
                if (normalizeAccountNumber(a.number) == normalizeAccountNumber(st.acctId)) return a.id;
                found = a.id;
                ++hits;
            }
        if (hits == 1) return found;
    }
    // last-4 match against account description ("...4417"), a common convention
    if (st.acctId.size() >= 4) {
        auto last4 = st.acctId.substr(st.acctId.size() - 4);
        std::optional<Id> found;
        int hits = 0;
        for (auto& a : ledger.accounts())
            if ((a.type == AccountType::Asset || a.type == AccountType::Liability) && a.description.find(last4) != std::string::npos) {
                found = a.id;
                ++hits;
            }
        if (hits == 1) return found;
    }
    return std::nullopt;
}

OfxPlan planOfxImport(const Ledger& ledger, Id accountId, const OfxStatement& st, const OfxImportOptions& opt) {
    OfxPlan plan;
    plan.accountId = accountId;
    plan.stmt = st;
    auto& db = const_cast<Ledger&>(ledger).db();

    struct Cand {
        Id splitId, txnId;
        Money amount;
        Date date;
        std::string num;
        bool used = false;
    };
    std::vector<Cand> cands;
    Date lo = Date(99991231), hi = Date(0);
    for (auto& t : st.txns) {
        for (Date d : {t.posted, t.user})
            if (d.valid()) { lo = std::min(lo, d); hi = std::max(hi, d); }
    }
    if (hi.valid()) {
        auto q = db.prepare(
            "SELECT s.id,s.txn_id,s.amount,t.date,t.num FROM splits s JOIN transactions t ON t.id=s.txn_id "
            "WHERE s.account_id=? AND s.fitid='' AND s.state<>'y' AND t.date BETWEEN ? AND ? ORDER BY t.date,t.id");
        // Reconciled splits were already confirmed by an earlier statement, so a new bank item
        // can never be the same money movement.
        q.bindAll(accountId, lo.addDays(-opt.matchWindowDays).ymd, hi.addDays(opt.matchWindowDays).ymd);
        while (q.step()) cands.push_back({q.i64(0), q.i64(1), Money(q.i64(2)), Date(q.i32(3)), q.str(4)});
    }

    // payee/category history for New items
    PayeeSuggester suggester(ledger);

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
        // match
        int best = -1, bestScore = 1 << 30;
        for (size_t i = 0; i < cands.size(); ++i) {
            auto& c = cands[i];
            if (c.used || c.amount != t.amount) continue;
            int dist = 1 << 20;
            for (Date d : {t.posted, t.user})
                if (d.valid()) dist = std::min(dist, std::abs(d.toDays() - c.date.toDays()));
            if (dist > opt.matchWindowDays) continue;
            bool bothNums = !t.checkNum.empty() && !c.num.empty();
            if (bothNums && t.checkNum != c.num) continue;
            int score = (bothNums ? 0 : 100) + dist;
            if (score < bestScore) { bestScore = score; best = static_cast<int>(i); }
        }
        if (best >= 0) {
            cands[best].used = true;
            it.action = OfxAction::Match;
            it.matchedSplitId = cands[best].splitId;
            it.matchedTxnId = cands[best].txnId;
            plan.items.push_back(it);
            continue;
        }
        // new: propose payee + category
        it.action = OfxAction::New;
        auto sug = suggester.suggest(t.name, t.memo, accountId);
        it.payee = sug.payee;
        it.counterAccountId = sug.counterAccountId;
        // a name match never files money going out as income ("INTEREST CHARGE" is not Income:Interest)
        if (!sug.fromHistory && t.amount.isNegative())
            if (auto* ca = ledger.account(it.counterAccountId); ca && ca->type == AccountType::Income) it.counterAccountId = kNoId;
        plan.items.push_back(it);
    }
    matchTransfers(ledger, plan, opt);
    return plan;
}

std::string statementRefusal(const Ledger& ledger, Id accountId, const OfxStatement& st) {
    const Account* a = ledger.account(accountId);
    if (!a) return "Choose the account this statement goes into.";
    if (a->type != AccountType::Asset && a->type != AccountType::Liability)
        return a->name + " is a category, not an account. Choose the bank, card, loan or investment account the statement is for.";
    if (a->kind == AccountKind::Security)
        return a->name + " is a holding inside an investment account. Choose the investment account itself; its cash takes the statement.";
    if (st.creditCard && a->type == AccountType::Asset)
        return "This is a credit card statement: its charges are money you owe. " + a->name +
               " is an asset account, so every charge would show as money taken out of it. Choose a credit card account.";
    return {};
}

void matchTransfers(const Ledger& ledger, OfxPlan& plan, const OfxImportOptions& opt) {
    const Account* target = ledger.account(plan.accountId);
    if (!target) return;
    auto& db = ledger.db();
    auto cashLike = [](const Account* a) {
        return a && (a->type == AccountType::Asset || a->type == AccountType::Liability) && a->kind != AccountKind::Security &&
               a->kind != AccountKind::Investment;
    };
    auto words = [](const std::string& s) {
        std::string u = upper(s);
        for (const char* w : {"PAYMENT", "PMT", "TRANSFER", "XFER", "AUTOPAY", "THANK YOU", "AUTO PAY", "EPAY", "BILL PAY"})
            if (u.find(w) != std::string::npos) return true;
        return false;
    };
    auto targetToks = tokens(target->name + " " + target->description);
    std::set<Id> used;
    for (auto& it : plan.items) {
        if (it.action != OfxAction::New) continue;
        Date d = it.src.user.valid() ? it.src.user : it.src.posted;
        if (!d.valid()) continue;
        // the other side of a two-split transaction in another bank / card / loan account, for the
        // opposite amount, whose second split is still a category (not yet a transfer)
        auto q = db.prepare(
            "SELECT s.account_id, s2.id, s2.account_id, s2.fitid, t.date, t.payee_id FROM splits s "
            "JOIN transactions t ON t.id=s.txn_id JOIN splits s2 ON s2.txn_id=s.txn_id AND s2.id<>s.id "
            "WHERE s.account_id<>? AND s.amount=? AND t.date BETWEEN ? AND ? "
            "AND (SELECT COUNT(*) FROM splits x WHERE x.txn_id=s.txn_id)=2 ORDER BY t.date, t.id");
        q.bindAll(plan.accountId, -it.src.amount.cents, d.addDays(-opt.matchWindowDays).ymd, d.addDays(opt.matchWindowDays).ymd);
        int best = -1;
        Id bestSplit = kNoId, bestFrom = kNoId;
        while (q.step()) {
            Id from = q.i64(0), catSplit = q.i64(1), catAcct = q.i64(2);
            if (used.count(catSplit) || !q.str(3).empty()) continue;
            const Account* fa = ledger.account(from);
            const Account* ca = ledger.account(catAcct);
            if (!cashLike(fa) || !ca || (ca->type != AccountType::Expense && ca->type != AccountType::Income)) continue;
            std::string payee;
            if (!q.isNull(5)) {
                auto p = db.prepare("SELECT name FROM payees WHERE id=?");
                p.bind(1, q.i64(5));
                if (p.step()) payee = p.str(0);
            }
            bool uncategorized = lower(ca->name) == "uncategorized";
            bool looksLikeTransfer = words(it.src.name + " " + it.src.memo) || words(payee) || words(ca->name) ||
                                     payeeSimilarity(tokens(payee), targetToks) > 0;
            if (!uncategorized && !looksLikeTransfer) continue;
            int dist = std::abs(Date(q.i32(4)).toDays() - d.toDays());
            if (best < 0 || dist < best) {
                best = dist;
                bestSplit = catSplit;
                bestFrom = from;
            }
        }
        if (bestSplit == kNoId) continue;
        used.insert(bestSplit);
        it.action = OfxAction::Match;
        it.transfer = true;
        it.transferFrom = bestFrom;
        it.matchedSplitId = bestSplit;
        auto tq = db.prepare("SELECT txn_id FROM splits WHERE id=?");
        tq.bind(1, bestSplit);
        if (tq.step()) it.matchedTxnId = tq.i64(0);
    }
}

OfxApplyResult applyOfxImport(Ledger& ledger, const OfxPlan& plan) {
    OfxApplyResult r;
    DbTxn tx(ledger.db());
    for (auto& it : plan.items) {
        switch (it.action) {
            case OfxAction::Duplicate:
                ++r.duplicates;
                break;
            case OfxAction::Match: {
                if (!it.include) break;
                if (it.transfer) {
                    // a payment already in the other account: its category side moves here, so the
                    // one transaction becomes the transfer (never a second copy of the payment)
                    auto q = ledger.db().prepare("UPDATE splits SET account_id=?, fitid=?, state='c' WHERE id=?");
                    q.bindAll(plan.accountId, it.src.fitid, it.matchedSplitId);
                    q.run();
                    ++r.matched;
                    break;
                }
                ledger.setSplitFitid(it.matchedSplitId, it.src.fitid);
                auto q = ledger.db().prepare("UPDATE splits SET state='c' WHERE id=? AND state='n'");
                q.bind(1, it.matchedSplitId);
                q.run();
                ++r.matched;
                break;
            }
            case OfxAction::New: {
                if (!it.include) break;
                Transaction t;
                t.date = it.src.user.valid() ? it.src.user : it.src.posted;
                t.num = it.src.checkNum;
                t.payee = it.payee.empty() ? cleanBankPayee(it.src.name) : it.payee;
                t.memo = it.src.memo;
                Split a;
                a.accountId = plan.accountId;
                a.amount = it.src.amount;
                a.state = ClearState::Cleared;
                a.fitid = it.src.fitid;
                Split c;
                if (it.counterAccountId != kNoId) c.accountId = it.counterAccountId;
                else if (!it.newCategoryPath.empty())
                    c.accountId = ledger.ensureAccount(it.newCategoryPath, it.newCategoryPath.rfind("Income:", 0) == 0 ? AccountType::Income
                                                                                                                      : AccountType::Expense);
                else c.accountId = ledger.ensureAccount("Expenses:Uncategorized", AccountType::Expense);
                c.amount = -it.src.amount;
                t.splits = {a, c};
                ledger.addTransaction(t);
                ++r.added;
                break;
            }
        }
    }
    if (!plan.stmt.acctId.empty()) {
        if (auto a = ledger.account(plan.accountId); a && a->ofxAcctId != plan.stmt.acctId) {
            Account copy = *a;
            copy.ofxAcctId = plan.stmt.acctId;
            ledger.updateAccount(copy);
        }
    }
    if (plan.stmt.ledgerBalance) {
        // remembered for the reconcile flow ("statement ending balance" prefill)
        ledger.setMeta("ofx_last_balance:" + std::to_string(plan.accountId),
                       std::to_string(plan.stmt.ledgerBalanceDate.valid() ? plan.stmt.ledgerBalanceDate.ymd : plan.stmt.end.ymd) + " " +
                           plan.stmt.ledgerBalance->toPlain());
    }
    tx.commit();
    ledger.touch();
    return r;
}

}  // namespace tf
