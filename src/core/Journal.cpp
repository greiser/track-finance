#include "Journal.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace tf {

namespace {
std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
}  // namespace

Journal generalJournal(const Ledger& l, const JournalSpec& spec) {
    Journal j;
    std::set<Id> wanted;
    for (Id a : spec.accounts)
        for (Id d : l.descendants(a, true)) wanted.insert(d);
    std::string needle = lower(spec.text);
    while (!needle.empty() && std::isspace(static_cast<unsigned char>(needle.back()))) needle.pop_back();
    while (!needle.empty() && std::isspace(static_cast<unsigned char>(needle.front()))) needle.erase(needle.begin());
    for (auto& t : l.transactions(spec.from, spec.to)) {
        bool touches = wanted.empty();
        for (auto& s : t.splits)
            if (wanted.count(s.accountId)) touches = true;
        if (!touches) continue;
        JournalEntry e;
        e.txnId = t.id;
        e.date = t.date;
        e.num = t.num;
        e.description = t.payee.empty() ? t.memo : t.payee;
        e.memo = t.memo;
        std::vector<JournalLine> dr, cr;
        for (auto& s : t.splits) {
            JournalLine ln;
            ln.splitId = s.id;
            ln.accountId = s.accountId;
            auto* a = l.account(s.accountId);
            ln.account = a ? a->fullName : std::string("?");
            ln.memo = s.memo;
            ln.state = s.state;
            ln.filtered = wanted.count(s.accountId) > 0;
            if (s.amount.cents >= 0) {
                ln.debit = s.amount;
                dr.push_back(ln);
            } else {
                ln.credit = -s.amount;
                cr.push_back(ln);
            }
        }
        e.lines = dr;
        e.lines.insert(e.lines.end(), cr.begin(), cr.end());
        if (!needle.empty()) {
            std::string hay = lower(t.payee + " " + t.memo + " " + t.num);
            for (auto& ln : e.lines) hay += " " + lower(ln.memo + " " + ln.account);
            if (hay.find(needle) == std::string::npos) continue;
        }
        for (auto& ln : e.lines) {
            e.total += ln.debit;
            j.debits += ln.debit;
            j.credits += ln.credit;
            ++j.lines;
        }
        j.entries.push_back(std::move(e));
    }
    return j;
}

std::vector<Split> cleanSplits(const std::vector<Split>& splits) {
    std::vector<Split> out;
    for (auto& s : splits)
        if (s.accountId != kNoId || !s.amount.isZero()) out.push_back(s);
    if (out.size() > 2)
        out.erase(std::remove_if(out.begin(), out.end(), [](const Split& s) { return s.amount.isZero() && s.quantity == 0; }), out.end());
    return out;
}

SplitCheck checkSplits(const Ledger& l, const std::vector<Split>& splits) {
    SplitCheck c;
    int idx = -1;
    for (auto& s : splits) {
        ++idx;
        if (s.accountId == kNoId && s.amount.isZero()) continue;
        ++c.lines;
        if (s.amount.cents > 0) c.debits += s.amount;
        else c.credits -= s.amount;
        if (c.error.empty()) {
            auto* a = l.account(s.accountId);
            if (s.accountId == kNoId) {
                c.error = "Line " + std::to_string(idx + 1) + " has an amount but no account. Choose one, or clear the amount.";
                c.errorLine = idx;
            } else if (!a) {
                c.error = "Line " + std::to_string(idx + 1) + "'s account no longer exists.";
                c.errorLine = idx;
            } else if (a->kind == AccountKind::Security && s.quantity == 0) {
                c.error = "Line " + std::to_string(idx + 1) + " is a holding (" + a->name +
                          "): shares move only through investment actions (Buy, Sell...) in its investment account.";
                c.errorLine = idx;
            }
        }
    }
    c.imbalance = c.debits - c.credits;
    if (c.error.empty() && c.lines < 2) c.error = "A transaction needs at least two lines: where the money comes from and where it goes.";
    if (c.error.empty() && !c.balanced())
        c.error = "Debits " + c.debits.format() + " and credits " + c.credits.format() + " differ by " + c.imbalance.abs().format() +
                  ". Change an amount, or balance it to an account.";
    return c;
}

void balanceSplits(std::vector<Split>& splits, Id accountId, const std::string& memo) {
    Money sum;
    for (auto& s : splits) sum += s.amount;
    if (sum.isZero()) return;
    for (auto it = splits.rbegin(); it != splits.rend(); ++it)
        if (it->accountId == accountId) {
            it->amount -= sum;
            return;
        }
    // reuse a trailing empty line
    for (auto it = splits.rbegin(); it != splits.rend(); ++it)
        if (it->accountId == kNoId && it->amount.isZero()) {
            it->accountId = accountId;
            it->amount = -sum;
            if (it->memo.empty()) it->memo = memo;
            return;
        }
    Split s;
    s.accountId = accountId;
    s.amount = -sum;
    s.memo = memo;
    splits.push_back(s);
}

bool isInvestmentTransaction(const Ledger& l, Id txnId) {
    auto st = l.db().prepare("SELECT 1 FROM inv_txn WHERE txn_id=?");
    st.bind(1, txnId);
    return st.step();
}

}  // namespace tf
