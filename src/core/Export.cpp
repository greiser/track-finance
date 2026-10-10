#include "Export.h"

#include "SafeWrite.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>
#include <unordered_map>

#ifdef _WIN32
#include <cwchar>
#endif

namespace tf {

namespace {

std::string pct(double v, int decimals = 1) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f%%", decimals, v);
    std::string s = buf;
    if (s == "-0.0%") s = "0.0%";
    return s;
}
std::string pctRaw(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    return s;
}

DocCell moneyCell(Money m, bool signedPlus = false) {
    DocCell c;
    c.text = m.format();
    if (signedPlus && m.cents > 0) c.text = "+" + c.text;
    c.raw = m.toPlain();
    return c;
}
DocCell textCell(std::string s) {
    DocCell c;
    c.text = std::move(s);
    return c;
}
DocCell dateCell(Date d) {
    DocCell c;
    if (d.valid()) {
        c.text = d.us();
        c.raw = d.iso();
    }
    return c;
}

// "Food:Groceries" for categories, "Transfer: Savings" for accounts, the full path for equity.
std::string categoryLabel(const Ledger& l, Id id) {
    auto* a = l.account(id);
    if (!a) return {};
    if (a->type == AccountType::Asset || a->type == AccountType::Liability) return "Transfer: " + a->name;
    if (a->type == AccountType::Equity) return a->fullName;
    auto p = a->fullName.find(':');
    return p == std::string::npos ? a->fullName : a->fullName.substr(p + 1);
}

const char* stateMark(ClearState s) {
    switch (s) {
        case ClearState::Reconciled: return "R";
        case ClearState::Cleared: return "c";
        default: return "";
    }
}
const char* stateName(ClearState s) {
    switch (s) {
        case ClearState::Reconciled: return "Reconciled";
        case ClearState::Cleared: return "Cleared";
        default: return "Uncleared";
    }
}

const char* kindName(AccountKind k) {
    switch (k) {
        case AccountKind::Bank: return "Bank";
        case AccountKind::Cash: return "Cash";
        case AccountKind::CreditCard: return "Credit card";
        case AccountKind::Investment: return "Investment";
        case AccountKind::Loan: return "Loan";
        case AccountKind::Security: return "Holding";
        default: return "";
    }
}

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    size_t p = 0;
    while ((p = s.find(from, p)) != std::string::npos) {
        s.replace(p, from.size(), to);
        p += to.size();
    }
    return s;
}

std::string htmlEsc(const std::string& s) {
    std::string o;
    for (char ch : s) {
        switch (ch) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default: o += ch;
        }
    }
    return o;
}

}  // namespace

int TableDoc::rowCount(DocRowKind k) const {
    int n = 0;
    for (auto& r : rows)
        if (r.kind == k) ++n;
    return n;
}

std::string bookDisplayName(const Ledger& l) {
    std::string named = l.meta("display_name");
    if (!named.empty()) return named;
    std::string p = l.path();
    if (p.empty() || p == ":memory:") return "Book";
    auto slash = p.find_last_of("\\/");
    if (slash != std::string::npos) p = p.substr(slash + 1);
    auto dot = p.find_last_of('.');
    if (dot != std::string::npos && dot > 0) p = p.substr(0, dot);
    return p;
}

std::string safeFileStem(std::string s) {
    s = replaceAll(s, "\xE2\x80\x93", "-");  // en dash
    s = replaceAll(s, "\xE2\x80\x94", "-");
    std::string o;
    for (char ch : s) {
        if (ch == '\\' || ch == '/' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            if (ch == '/' || ch == ':') o += '-';
            continue;
        }
        if (static_cast<unsigned char>(ch) < 32) continue;
        o += ch;
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    size_t i = 0;
    while (i < o.size() && o[i] == ' ') ++i;
    o = o.substr(i);
    std::string collapsed;
    for (char ch : o)
        if (!(ch == ' ' && !collapsed.empty() && collapsed.back() == ' ')) collapsed += ch;
    // a book named "CON" or "COM1" must not name the export after a device
    std::string stem = collapsed.substr(0, collapsed.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (auto& ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    static const char* kDevices[] = {"con", "prn", "aux", "nul", "conin$", "conout$", "clock$"};
    bool device = false;
    for (auto* d : kDevices) device = device || stem == d;
    if (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && std::isdigit(static_cast<unsigned char>(stem[3]))) device = true;
    // Windows also reserves COM / LPT followed by a superscript 1, 2 or 3
    if (stem.size() == 5 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) &&
        (stem.substr(3) == "\xC2\xB9" || stem.substr(3) == "\xC2\xB2" || stem.substr(3) == "\xC2\xB3"))
        device = true;
    if (device) collapsed = "_" + collapsed;
    return collapsed.empty() ? "export" : collapsed;
}

// ---------------------------------------------------------------- builders

TableDoc docFromReport(const Ledger& l, const ReportTable& t) {
    TableDoc d;
    d.book = bookDisplayName(l);
    d.title = t.title;
    d.period = t.period;
    d.subtitle = t.subtitle;
    if (t.detailRows > 0) d.subtitle += (d.subtitle.empty() ? "" : "  \xC2\xB7  ") + std::to_string(t.detailRows) + " transactions";
    d.fileStem = safeFileStem(t.title + " " + t.period);
    for (auto& c : t.columns) {
        DocColumn dc;
        dc.title = c.title;
        dc.band = c.band;
        dc.numeric = c.kind == CellKind::Money || c.kind == CellKind::Percent || c.kind == CellKind::Shares || c.kind == CellKind::Price;
        dc.align = dc.numeric ? DocAlign::Right : DocAlign::Left;
        dc.minChars = c.minChars;
        dc.wide = c.wide;
        d.columns.push_back(dc);
    }
    d.landscapeHint = d.columns.size() > 7;
    for (auto& r : t.rows) {
        DocRow dr;
        dr.depth = r.depth;
        switch (r.kind) {
            case RowKind::Section: dr.kind = DocRowKind::Section; break;
            case RowKind::Group: dr.kind = DocRowKind::Group; break;
            case RowKind::Detail: dr.kind = DocRowKind::Detail; break;
            case RowKind::Split: dr.kind = DocRowKind::Split; d.hasSplitRows = true; break;
            case RowKind::Subtotal: dr.kind = DocRowKind::Subtotal; break;
            case RowKind::Total: dr.kind = DocRowKind::Total; break;
            case RowKind::Check: dr.kind = DocRowKind::Check; break;
            case RowKind::Note: dr.kind = DocRowKind::Note; break;
        }
        for (size_t ci = 0; ci < r.cells.size(); ++ci) {
            auto& c = r.cells[ci];
            const std::string colTitle = ci < t.columns.size() ? t.columns[ci].title : std::string();
            DocCell out;
            switch (c.kind) {
                case CellKind::Empty: break;
                case CellKind::Text: out = textCell(c.text); break;
                case CellKind::Money: out = moneyCell(c.money, colTitle == "Change"); break;
                case CellKind::Percent:
                    if (c.na) {
                        out.text = c.text.empty() ? "-" : c.text;
                        out.raw = c.text.empty() ? "" : c.text;
                    } else {
                        out.text = pct(c.pct);
                        if (colTitle == "% change" && c.pct > 0) out.text = "+" + out.text;
                        out.raw = pctRaw(c.pct);
                    }
                    break;
                case CellKind::Shares:
                    out.text = formatQty(c.qty);
                    out.raw = formatQty(c.qty, false);
                    break;
                case CellKind::Price:
                    out.text = formatPrice(c.qty);
                    out.raw = formatPrice(c.qty, false);
                    break;
                case CellKind::Date: out = dateCell(c.date); break;
            }
            out.tone = c.good ? 1 : c.bad ? -1 : 0;
            dr.cells.push_back(std::move(out));
        }
        dr.cells.resize(d.columns.size());
        d.rows.push_back(std::move(dr));
    }
    for (auto& k : t.kpis) {
        DocKpi dk;
        dk.label = k.label;
        dk.value = (k.value.cents < 0 ? "-$" : "$") + k.value.abs().format();
        dk.sub = k.sub;
        dk.tone = k.tone;
        d.kpis.push_back(dk);
    }
    d.notes = t.notes;
    return d;
}

TableDoc docFromRegister(const Ledger& l, Id account) {
    TableDoc d;
    d.book = bookDisplayName(l);
    auto* a = l.account(account);
    std::string name = a ? a->name : "Account";
    d.title = name + " register";
    auto rows = l.registerRows(account);
    if (!rows.empty()) d.period = rows.front().date.us() + " \xE2\x80\x93 " + rows.back().date.us();
    d.fileStem = safeFileStem(name + " register");
    bool card = a && a->type == AccountType::Liability;
    d.columns = {
        {"Date", "", DocAlign::Left, false, 10},
        {"Num", "", DocAlign::Left, false, 5},
        {"Payee", "", DocAlign::Left, false, 18, true},
        {"Category", "", DocAlign::Left, false, 18, true},
        {"Memo", "", DocAlign::Left, false, 14, true},
        {"Status", "", DocAlign::Center, false, 2},
        {card ? "Charge" : "Payment", "", DocAlign::Right, true, 10},
        {card ? "Payment" : "Deposit", "", DocAlign::Right, true, 10},
        {"Amount", "", DocAlign::Right, true, 10, false, true},
        {"Balance", "", DocAlign::Right, true, 11},
    };
    Money in, out;
    for (auto& r : rows) {
        DocRow dr;
        dr.kind = DocRowKind::Detail;
        dr.cells.resize(d.columns.size());
        dr.cells[0] = dateCell(r.date);
        dr.cells[1] = textCell(r.num);
        dr.cells[2] = textCell(r.payee);
        dr.cells[3] = textCell(r.splitCount > 2 || r.counterId == kNoId ? "Split (" + std::to_string(r.splitCount - 1) + " lines)"
                                                                       : categoryLabel(l, r.counterId));
        dr.cells[4] = textCell(r.memo);
        dr.cells[5] = textCell(stateMark(r.state));
        dr.cells[5].raw = stateName(r.state);
        if (r.amount.cents < 0) {
            dr.cells[6] = moneyCell(-r.amount);
            out += -r.amount;
        } else if (r.amount.cents > 0) {
            dr.cells[7] = moneyCell(r.amount);
            in += r.amount;
        }
        dr.cells[8] = moneyCell(r.amount);
        dr.cells[9] = moneyCell(r.balance);
        d.rows.push_back(std::move(dr));
        if (r.splitCount > 2 || (r.counterId == kNoId && r.splitCount > 1)) {
            if (auto t = l.transaction(r.txnId)) {
                for (auto& s : t->splits) {
                    if (s.accountId == account) continue;
                    DocRow sr;
                    sr.kind = DocRowKind::Split;
                    sr.depth = 1;
                    sr.cells.resize(d.columns.size());
                    sr.cells[3] = textCell(categoryLabel(l, s.accountId));
                    sr.cells[4] = textCell(s.memo);
                    // the line's effect seen from this account: an expense line is money out
                    Money eff = -s.amount;
                    if (eff.cents < 0) sr.cells[6] = moneyCell(-eff);
                    else if (eff.cents > 0) sr.cells[7] = moneyCell(eff);
                    sr.cells[8] = moneyCell(eff);
                    d.rows.push_back(std::move(sr));
                    d.hasSplitRows = true;
                }
            }
        }
    }
    DocRow tot;
    tot.kind = DocRowKind::Total;
    tot.cells.resize(d.columns.size());
    tot.cells[2] = textCell("Total (" + std::to_string(rows.size()) + " transactions)");
    tot.cells[6] = moneyCell(out);
    tot.cells[7] = moneyCell(in);
    tot.cells[8] = moneyCell(in - out);
    tot.cells[9] = moneyCell(rows.empty() ? Money() : rows.back().balance);
    d.rows.push_back(std::move(tot));
    d.subtitle = std::to_string(rows.size()) + " transactions  \xC2\xB7  balance " + (rows.empty() ? Money() : rows.back().balance).format(true);
    d.landscapeHint = true;
    return d;
}

TableDoc docFromFind(const Ledger& l, const FindResult& r, const std::string& what) {
    TableDoc d;
    d.book = bookDisplayName(l);
    d.title = "Find results";
    d.period = what;
    d.subtitle = std::to_string(r.hits.size()) + (r.hits.size() == 1 ? " result" : " results");
    d.fileStem = safeFileStem("Find results" + (what.empty() ? std::string() : " " + what));
    d.columns = {
        {"Date", "", DocAlign::Left, false, 10},
        {"Account", "", DocAlign::Left, false, 12},
        {"Num", "", DocAlign::Left, false, 5},
        {"Payee", "", DocAlign::Left, false, 18, true},
        {"Category", "", DocAlign::Left, false, 16, true},
        {"Memo", "", DocAlign::Left, false, 14, true},
        {"Status", "", DocAlign::Center, false, 2},
        {"Amount", "", DocAlign::Right, true, 11},
    };
    for (auto& h : r.hits) {
        DocRow dr;
        dr.cells.resize(d.columns.size());
        dr.cells[0] = dateCell(h.date);
        auto* a = l.account(h.accountId);
        dr.cells[1] = textCell(a ? a->name : std::string());
        dr.cells[2] = textCell(h.num);
        dr.cells[3] = textCell(h.payee);
        dr.cells[4] = textCell(h.categoryId != kNoId ? categoryLabel(l, h.categoryId)
                                                     : (h.categoryCount > 1 ? "Split (" + std::to_string(h.categoryCount) + " categories)" : ""));
        dr.cells[5] = textCell(h.memo);
        dr.cells[6] = textCell(stateMark(h.state));
        dr.cells[6].raw = stateName(h.state);
        dr.cells[7] = moneyCell(h.amount);
        d.rows.push_back(std::move(dr));
    }
    auto totalRow = [&](const std::string& label, Money m) {
        DocRow t;
        t.kind = DocRowKind::Total;
        t.cells.resize(d.columns.size());
        t.cells[3] = textCell(label);
        t.cells[7] = moneyCell(m);
        d.rows.push_back(std::move(t));
    };
    totalRow("Money in", r.in);
    totalRow("Money out", -r.out);
    totalRow("Net", r.net);
    d.kpis = {{"Results", std::to_string(r.hits.size()), "", 0},
              {"Money in", "$" + r.in.format(), "", 1},
              {"Money out", "$" + r.out.format(), "", 0},
              {"Net", (r.net.cents < 0 ? "-$" : "$") + r.net.abs().format(), "", r.net.cents < 0 ? -1 : 1}};
    d.landscapeHint = true;
    return d;
}

TableDoc docFromPortfolio(const Ledger& l, const Portfolio& p, Date asOf) {
    TableDoc d;
    d.book = bookDisplayName(l);
    auto* a = l.account(p.accountId);
    std::string name = a ? a->name : "Investments";
    d.title = name + " holdings";
    d.period = asOf.valid() ? "As of " + asOf.us() : "";
    d.fileStem = safeFileStem(name + " holdings");
    d.columns = {
        {"Symbol", "", DocAlign::Left, false, 6},
        {"Name", "", DocAlign::Left, false, 20, true},
        {"Shares", "", DocAlign::Right, true, 10},
        {"Price", "", DocAlign::Right, true, 9},
        {"Price date", "", DocAlign::Left, false, 10},
        {"Market value", "", DocAlign::Right, true, 12},
        {"Cost basis", "", DocAlign::Right, true, 12},
        {"Gain", "", DocAlign::Right, true, 11},
        {"Gain %", "", DocAlign::Right, true, 7},
    };
    for (auto& h : p.holdings) {
        DocRow r;
        r.cells.resize(d.columns.size());
        r.cells[0] = textCell(h.security.symbol);
        r.cells[1] = textCell(h.security.name);
        r.cells[2] = {formatQty(h.qty), formatQty(h.qty, false), 0};
        r.cells[3] = {formatPrice(h.price), formatPrice(h.price, false), 0};
        r.cells[4] = dateCell(h.priceDate);
        r.cells[5] = moneyCell(h.value);
        r.cells[6] = moneyCell(h.cost);
        r.cells[7] = moneyCell(h.gain, true);
        r.cells[7].tone = h.gain.cents > 0 ? 1 : h.gain.cents < 0 ? -1 : 0;
        if (h.cost.cents != 0) {
            double g = 100.0 * static_cast<double>(h.gain.cents) / static_cast<double>(h.cost.cents);
            r.cells[8] = {pct(g), pctRaw(g), r.cells[7].tone};
        }
        d.rows.push_back(std::move(r));
    }
    DocRow cash;
    cash.cells.resize(d.columns.size());
    cash.cells[0] = textCell("Cash");
    cash.cells[1] = textCell("Cash balance");
    cash.cells[5] = moneyCell(p.cash);
    cash.cells[6] = moneyCell(p.cash);
    d.rows.push_back(std::move(cash));
    DocRow tot;
    tot.kind = DocRowKind::Total;
    tot.cells.resize(d.columns.size());
    tot.cells[1] = textCell("Total");
    tot.cells[5] = moneyCell(p.total);
    tot.cells[6] = moneyCell(p.cost + p.cash);
    tot.cells[7] = moneyCell(p.gain, true);
    tot.cells[7].tone = p.gain.cents > 0 ? 1 : p.gain.cents < 0 ? -1 : 0;
    d.rows.push_back(std::move(tot));
    d.kpis = {{"Total value", "$" + p.total.format(), "", 0},
              {"Holdings", "$" + p.value.format(), std::to_string(p.holdings.size()) + " positions", 0},
              {"Cash", "$" + p.cash.format(), "", 0},
              {"Unrealized gain", (p.gain.cents < 0 ? "-$" : "+$") + p.gain.abs().format(), "", p.gain.cents < 0 ? -1 : 1}};
    d.subtitle = std::to_string(p.holdings.size()) + " holdings";
    return d;
}

TableDoc docFromBudget(const Ledger& l, const BudgetMonth& m, const std::string& budgetName) {
    TableDoc d;
    d.book = bookDisplayName(l);
    d.title = budgetName.empty() ? "Budget" : budgetName;
    d.period = monthKeyLabel(m.monthKey, true);
    d.fileStem = safeFileStem(d.title + " " + d.period);
    d.columns = {
        {"Category", "", DocAlign::Left, false, 22, true},
        {"Budgeted", "", DocAlign::Right, true, 11},
        {"Spent", "", DocAlign::Right, true, 11},
        {"Available", "", DocAlign::Right, true, 11},
    };
    for (auto& g : m.groups) {
        DocRow gr;
        gr.kind = DocRowKind::Group;
        gr.cells.resize(4);
        gr.cells[0] = textCell(g.name);
        gr.cells[1] = moneyCell(g.assigned);
        gr.cells[2] = moneyCell(-g.activity);
        gr.cells[3] = moneyCell(g.available);
        gr.cells[3].tone = g.available.cents < 0 ? -1 : 0;
        d.rows.push_back(std::move(gr));
        for (auto& ln : g.lines) {
            DocRow r;
            r.depth = 1;
            r.cells.resize(4);
            auto* a = l.account(ln.categoryId);
            r.cells[0] = textCell(a ? a->name : std::string());
            r.cells[1] = moneyCell(ln.assigned);
            r.cells[2] = moneyCell(-ln.activity);
            r.cells[3] = moneyCell(ln.available);
            r.cells[3].tone = ln.available.cents < 0 ? -1 : ln.available.cents > 0 ? 1 : 0;
            d.rows.push_back(std::move(r));
        }
    }
    DocRow tot;
    tot.kind = DocRowKind::Total;
    tot.cells.resize(4);
    tot.cells[0] = textCell("Total");
    tot.cells[1] = moneyCell(m.assigned);
    tot.cells[2] = moneyCell(-m.activity);
    tot.cells[3] = moneyCell(m.available);
    d.rows.push_back(std::move(tot));
    d.kpis = {{"To budget", (m.toBudget.cents < 0 ? "-$" : "$") + m.toBudget.abs().format(), "", m.toBudget.cents < 0 ? -1 : 0},
              {"Budgeted", "$" + m.assigned.format(), "", 0},
              {"Spent", "$" + (-m.activity).format(), "", 0},
              {"Available", "$" + m.available.format(), "", 0}};
    return d;
}

TableDoc docAccountList(const Ledger& l, Date asOf) {
    TableDoc d;
    d.book = bookDisplayName(l);
    d.title = "Account list";
    d.period = asOf.valid() ? "Balances as of " + asOf.us() : "";
    d.fileStem = "Account list";
    d.columns = {
        {"Account", "", DocAlign::Left, false, 28, true},
        {"Type", "", DocAlign::Left, false, 9},
        {"Kind", "", DocAlign::Left, false, 10},
        {"Description", "", DocAlign::Left, false, 16, true},
        {"Balance", "", DocAlign::Right, true, 12},
        {"Closed", "", DocAlign::Left, false, 5},
    };
    auto own = l.allBalances(asOf.valid() ? std::optional<Date>(asOf) : std::nullopt);
    auto rolled = l.rollUp(own);
    for (auto& a : l.accounts()) {
        if (a.parentId == kNoId) continue;
        DocRow r;
        int depth = 0;
        for (char ch : a.fullName)
            if (ch == ':') ++depth;
        r.depth = depth - 1;
        r.kind = l.children(a.id).empty() ? DocRowKind::Detail : DocRowKind::Group;
        r.cells.resize(d.columns.size());
        r.cells[0] = textCell(a.fullName);
        r.cells[1] = textCell(accountTypeName(a.type));
        r.cells[2] = textCell(kindName(a.kind));
        r.cells[3] = textCell(a.description);
        auto it = rolled.find(a.id);
        r.cells[4] = moneyCell(displayBalance(a.type, it == rolled.end() ? Money() : it->second));
        r.cells[5] = textCell(a.hidden ? "Yes" : "");
        d.rows.push_back(std::move(r));
    }
    return d;
}

// ---------------------------------------------------------------- CSV / HTML

std::string csvField(std::string_view s, char delimiter) {
    bool quote = false;
    for (char ch : s)
        if (ch == delimiter || ch == '"' || ch == '\n' || ch == '\r') { quote = true; break; }
    if (!s.empty() && (s.front() == ' ' || s.back() == ' ' || s.front() == '\t' || s.back() == '\t')) quote = true;
    if (!quote) return std::string(s);
    std::string o = "\"";
    for (char ch : s) {
        if (ch == '"') o += "\"\"";
        else o += ch;
    }
    o += '"';
    return o;
}

std::string csvSafeText(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;  // spreadsheets that trim spaces see what follows
    if (i < s.size() && (s[i] == '=' || s[i] == '+' || s[i] == '-' || s[i] == '@' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        return "'" + s;
    return s;
}

std::string toCsv(const TableDoc& d, const CsvOptions& o) {
    std::string out;
    if (o.bom) out += "\xEF\xBB\xBF";
    std::vector<size_t> cols;
    for (size_t i = 0; i < d.columns.size(); ++i)
        if (!d.columns[i].printOnly) cols.push_back(i);
    auto line = [&](const std::vector<std::string>& f) {
        for (size_t i = 0; i < f.size(); ++i) {
            if (i) out += o.delimiter;
            out += csvField(f[i], o.delimiter);
        }
        out += "\r\n";
    };
    if (o.header) {
        std::vector<std::string> h;
        for (size_t i : cols) {
            auto& c = d.columns[i];
            std::string t = c.band.empty() ? c.title : c.band + " " + c.title;
            h.push_back(o.neutralizeFormulas ? csvSafeText(t) : t);
        }
        line(h);
    }
    for (auto& r : d.rows) {
        if (r.kind == DocRowKind::Split && !o.splitRows) continue;
        if (r.kind == DocRowKind::Note) continue;
        std::vector<std::string> f;
        bool first = true;
        for (size_t i : cols) {
            const DocCell* c = i < r.cells.size() ? &r.cells[i] : nullptr;
            std::string v;
            if (c) v = o.rawNumbers && !c->raw.empty() ? c->raw : c->text;
            // text columns hold book text (payee, memo, category, names); numeric columns hold numbers
            if (o.neutralizeFormulas && !d.columns[i].numeric && !(c && !c->raw.empty())) v = csvSafeText(v);
            if (first && !d.columns[i].numeric && o.indent && !o.rawNumbers && r.depth > 0 && !v.empty()) v = std::string(static_cast<size_t>(r.depth) * 2, ' ') + v;
            if (o.rawNumbers && c && c->raw.empty() && d.columns[i].numeric) {
                // raw numbers: no thousands separators even where no raw value was set
                v = replaceAll(v, ",", "");
            }
            first = false;
            f.push_back(std::move(v));
        }
        line(f);
    }
    return out;
}

std::string toHtml(const TableDoc& d) {
    std::string h;
    h += "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">\n<title>" + htmlEsc(d.title) + "</title>\n";
    h += R"CSS(<style>
body{font-family:"Segoe UI",Arial,Helvetica,sans-serif;color:#1C222E;background:#F4F5F8;margin:0;padding:32px}
.card{background:#fff;border:1px solid #E4E7EC;border-radius:10px;max-width:1100px;margin:0 auto;padding:28px 32px}
.book{color:#5B4BDB;font-weight:600;font-size:12px;letter-spacing:.06em;text-transform:uppercase}
h1{font-size:24px;font-weight:600;margin:4px 0 2px}
.sub{color:#667080;font-size:13px;margin-bottom:18px}
.kpis{display:flex;gap:28px;margin:6px 0 20px;flex-wrap:wrap}
.kpi .l{color:#667080;font-size:12px}.kpi .v{font-size:20px;font-weight:600;font-variant-numeric:tabular-nums}
.good{color:#137A3E}.bad{color:#C82A2A}
table{border-collapse:collapse;width:100%;font-size:13px}
th{color:#667080;font-weight:600;text-align:left;border-bottom:1px solid #CFD4DC;padding:6px 10px;white-space:nowrap}
th.band{border-bottom:none;text-align:center;color:#1C222E}
td{padding:5px 10px;border-bottom:1px solid #F1F2F5;white-space:nowrap}
td.n,th.n{text-align:right;font-variant-numeric:tabular-nums}
tr.section td{color:#5B4BDB;font-weight:600;font-size:12px;letter-spacing:.05em;text-transform:uppercase;padding-top:16px;border-bottom:none}
tr.group td{font-weight:600}
tr.split td{color:#667080;font-size:12px}
tr.subtotal td{font-weight:600;border-top:1px solid #E4E7EC}
tr.total td{font-weight:700;border-top:2px solid #1C222E;background:#F8F9FB}
tr.check td,tr.note td{color:#667080;font-style:italic}
.notes{color:#667080;font-size:12px;margin-top:14px}
.foot{color:#9AA3B2;font-size:11px;margin-top:20px}
</style></head><body><div class="card">
)CSS";
    h += "<div class=\"book\">" + htmlEsc(d.book) + "</div>\n<h1>" + htmlEsc(d.title) + "</h1>\n<div class=\"sub\">" + htmlEsc(d.period);
    if (!d.subtitle.empty()) h += " &middot; " + htmlEsc(d.subtitle);
    h += "</div>\n";
    if (!d.kpis.empty()) {
        h += "<div class=\"kpis\">";
        for (auto& k : d.kpis)
            h += "<div class=\"kpi\"><div class=\"l\">" + htmlEsc(k.label) + "</div><div class=\"v" + std::string(k.tone > 0 ? " good" : k.tone < 0 ? " bad" : "") + "\">" +
                 htmlEsc(k.value) + "</div></div>";
        h += "</div>\n";
    }
    h += "<table>\n<thead>";
    bool bands = false;
    for (auto& c : d.columns)
        if (!c.band.empty() && !c.csvOnly) bands = true;
    if (bands) {
        h += "<tr>";
        for (size_t i = 0; i < d.columns.size();) {
            if (d.columns[i].csvOnly) { ++i; continue; }
            size_t j = i + 1;
            while (j < d.columns.size() && d.columns[j].band == d.columns[i].band && !d.columns[j].csvOnly) ++j;
            h += "<th class=\"band\" colspan=\"" + std::to_string(j - i) + "\">" + htmlEsc(d.columns[i].band) + "</th>";
            i = j;
        }
        h += "</tr>";
    }
    h += "<tr>";
    for (auto& c : d.columns)
        if (!c.csvOnly) h += std::string("<th") + (c.numeric ? " class=\"n\"" : "") + ">" + htmlEsc(c.title) + "</th>";
    h += "</tr></thead>\n<tbody>\n";
    for (auto& r : d.rows) {
        const char* cls = "";
        switch (r.kind) {
            case DocRowKind::Section: cls = "section"; break;
            case DocRowKind::Group: cls = "group"; break;
            case DocRowKind::Split: cls = "split"; break;
            case DocRowKind::Subtotal: cls = "subtotal"; break;
            case DocRowKind::Total: cls = "total"; break;
            case DocRowKind::Check: cls = "check"; break;
            case DocRowKind::Note: cls = "note"; break;
            default: break;
        }
        h += std::string("<tr") + (*cls ? std::string(" class=\"") + cls + "\"" : std::string()) + ">";
        bool first = true;
        for (size_t i = 0; i < d.columns.size(); ++i) {
            if (d.columns[i].csvOnly) continue;
            const DocCell* c = i < r.cells.size() ? &r.cells[i] : nullptr;
            std::string cl = d.columns[i].numeric ? "n" : "";
            if (c && c->tone > 0) cl += cl.empty() ? "good" : " good";
            if (c && c->tone < 0) cl += cl.empty() ? "bad" : " bad";
            std::string style;
            if (first && r.depth > 0) style = " style=\"padding-left:" + std::to_string(10 + 18 * r.depth) + "px\"";
            first = false;
            h += "<td" + (cl.empty() ? std::string() : " class=\"" + cl + "\"") + style + ">" + (c ? htmlEsc(c->text) : std::string()) + "</td>";
        }
        h += "</tr>\n";
    }
    h += "</tbody></table>\n";
    if (!d.notes.empty()) {
        h += "<div class=\"notes\">";
        for (auto& n : d.notes) h += "<p>" + htmlEsc(n) + "</p>";
        h += "</div>\n";
    }
    h += "<div class=\"foot\">Track Finance &middot; " + htmlEsc(d.book) + "</div>\n</div></body></html>\n";
    return h;
}

// ---------------------------------------------------------------- whole book

std::string bookSplitsCsv(const Ledger& l, const CsvOptions& o) {
    std::string out;
    if (o.bom) out += "\xEF\xBB\xBF";
    auto line = [&](const std::vector<std::string>& f) {
        for (size_t i = 0; i < f.size(); ++i) {
            if (i) out += o.delimiter;
            out += csvField(f[i], o.delimiter);
        }
        out += "\r\n";
    };
    line({"Date", "Transaction ID", "Num", "Payee", "Notes", "Account", "Account type", "Amount", "Memo", "Status", "Reconciled on", "Shares"});
    for (auto& t : l.transactions()) {
        for (auto& s : t.splits) {
            auto* a = l.account(s.accountId);
            std::string shares;
            if (s.quantity != 0) shares = o.rawNumbers ? formatQty(s.quantity, false) : formatQty(s.quantity);
            auto txt = [&](const std::string& v) { return o.neutralizeFormulas ? csvSafeText(v) : v; };
            line({o.rawNumbers ? t.date.iso() : t.date.us(), std::to_string(t.id), txt(t.num), txt(t.payee), txt(t.memo), txt(a ? a->fullName : std::string()),
                  a ? accountTypeName(a->type) : "", o.rawNumbers ? s.amount.toPlain() : s.amount.format(), txt(s.memo), stateName(s.state),
                  s.state == ClearState::Reconciled && s.reconcileDate.valid() ? (o.rawNumbers ? s.reconcileDate.iso() : s.reconcileDate.us()) : std::string(),
                  shares});
        }
    }
    return out;
}

int bookSplitRowCount(const Ledger& l) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM splits");
    return st.step() ? st.i32(0) : 0;
}

std::string accountListCsv(const Ledger& l, const CsvOptions& o) {
    std::string out;
    if (o.bom) out += "\xEF\xBB\xBF";
    auto line = [&](const std::vector<std::string>& f) {
        for (size_t i = 0; i < f.size(); ++i) {
            if (i) out += o.delimiter;
            out += csvField(f[i], o.delimiter);
        }
        out += "\r\n";
    };
    line({"Account", "Name", "Type", "Kind", "Description", "Balance", "Closed", "Placeholder"});
    auto rolled = l.rollUp(l.allBalances());
    for (auto& a : l.accounts()) {
        auto it = rolled.find(a.id);
        Money bal = displayBalance(a.type, it == rolled.end() ? Money() : it->second);
        auto txt = [&](const std::string& v) { return o.neutralizeFormulas ? csvSafeText(v) : v; };
        line({txt(a.fullName), txt(a.name), accountTypeName(a.type), kindName(a.kind), txt(a.description), o.rawNumbers ? bal.toPlain() : bal.format(),
              a.hidden ? "Yes" : "No", a.placeholder ? "Yes" : "No"});
    }
    return out;
}

std::string writeFile(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect) {
    // a temporary file next to it, then replaced in one step; never over the open book (SafeWrite.h)
    return writeFileSafely(utf8Path, bytes, protect);
}

}  // namespace tf
