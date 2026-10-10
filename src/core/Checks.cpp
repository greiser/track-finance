#include "Checks.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <stdexcept>

#include "Pdf.h"

namespace tf {

namespace {

const char* kOnes[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve", "thirteen",
                       "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
const char* kTens[] = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};

std::string below1000(int n) {
    std::string s;
    if (n < 0 || n >= 1000) return s;  // never index outside the tables
    if (n >= 100) {
        s = std::string(kOnes[n / 100]) + " hundred";
        n %= 100;
        if (n) s += " ";
    }
    if (n >= 20) {
        s += kTens[n / 10];
        if (n % 10) s += std::string("-") + kOnes[n % 10];
    } else if (n > 0) {
        s += kOnes[n];
    }
    return s;
}

std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string categoryLabel(const Ledger& l, Id id) {
    auto* a = l.account(id);
    if (!a) return {};
    if (a->type == AccountType::Asset || a->type == AccountType::Liability) return "Transfer: " + a->name;
    if (a->type == AccountType::Equity) return a->fullName;
    auto p = a->fullName.find(':');
    return p == std::string::npos ? a->fullName : a->fullName.substr(p + 1);
}

void ensurePayeeTable(const Ledger& l) {
    l.db().exec("CREATE TABLE IF NOT EXISTS payee_info(name TEXT PRIMARY KEY COLLATE NOCASE, address TEXT NOT NULL DEFAULT '')");
}

constexpr double kIn = 72.0;

// Field positions on a check (inches from the check's top-left corner, text baselines).
struct Field {
    double x, y;
};
constexpr Field kDate{6.45, 0.98}, kPayee{1.05, 1.42}, kFigures{6.95, 1.42}, kWords{0.38, 1.86}, kAddress{1.05, 2.18}, kMemo{0.72, 2.92},
    kNumber{7.55, 0.52};
constexpr double kWordsEnd = 6.95;  // asterisks fill the words line up to here

std::vector<std::string> addressLines(const CheckItem& it) {
    std::vector<std::string> out;
    out.push_back(it.payee);
    std::string cur;
    for (char ch : it.address) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (!trimmed(cur).empty()) out.push_back(trimmed(cur));
            cur.clear();
        } else {
            cur += ch;
        }
    }
    if (!trimmed(cur).empty()) out.push_back(trimmed(cur));
    return out;
}

void drawStock(Canvas& c, double top, const CheckDraw& how, const std::string& number, bool paperOutline) {
    const Rgb paper{0xEE, 0xF5, 0xF1}, rule{0x9C, 0xB3, 0xA8}, label{0x5F, 0x77, 0x6C};
    double x0 = 0.25 * kIn, w = 8.0 * kIn, h = kCheckH - 0.25 * kIn;
    if (!paperOutline) {
        c.fillRect(x0, top + 0.12 * kIn, w, h, paper);
        // fine security pattern
        for (double yy = top + 0.2 * kIn; yy < top + h; yy += 6) c.line(x0 + 2, yy, x0 + w - 2, yy, 0.2, Rgb{0xE2, 0xED, 0xE7});
    }
    c.strokeRect(x0, top + 0.12 * kIn, w, h, 0.8, rule);
    c.text(x0 + 0.15 * kIn, top + 0.42 * kIn, how.bookName.empty() ? std::string("Track Finance") : how.bookName, Face::Bold, 8.5, label);
    if (!how.accountName.empty()) c.text(x0 + 0.15 * kIn, top + 0.58 * kIn, how.accountName, Face::Regular, 7.5, label);
    if (!number.empty()) c.textRight(8.05 * kIn, top + kNumber.y * kIn, number, Face::Bold, 10, label);
    c.text(5.95 * kIn, top + kDate.y * kIn, "DATE", Face::Bold, 6.5, label);
    c.line(6.35 * kIn, top + (kDate.y + 0.06) * kIn, 7.6 * kIn, top + (kDate.y + 0.06) * kIn, 0.6, rule);
    c.text(0.38 * kIn, top + 1.3 * kIn, "PAY TO THE", Face::Bold, 6.5, label);
    c.text(0.38 * kIn, top + 1.42 * kIn, "ORDER OF", Face::Bold, 6.5, label);
    c.line(1.0 * kIn, top + (kPayee.y + 0.06) * kIn, 6.6 * kIn, top + (kPayee.y + 0.06) * kIn, 0.6, rule);
    c.text(6.72 * kIn, top + kFigures.y * kIn, "$", Face::Bold, 10, label);
    c.strokeRect(6.85 * kIn, top + 1.22 * kIn, 1.25 * kIn, 0.28 * kIn, 0.6, rule);
    c.line(0.38 * kIn, top + (kWords.y + 0.06) * kIn, 7.2 * kIn, top + (kWords.y + 0.06) * kIn, 0.6, rule);
    c.text(7.32 * kIn, top + kWords.y * kIn, "DOLLARS", Face::Bold, 6.5, label);
    c.text(0.38 * kIn, top + kMemo.y * kIn, "MEMO", Face::Bold, 6.5, label);
    c.line(0.72 * kIn, top + (kMemo.y + 0.06) * kIn, 4.3 * kIn, top + (kMemo.y + 0.06) * kIn, 0.6, rule);
    c.line(5.0 * kIn, top + (kMemo.y + 0.06) * kIn, 8.0 * kIn, top + (kMemo.y + 0.06) * kIn, 0.6, rule);
    c.text(6.95 * kIn, top + (kMemo.y + 0.18) * kIn, "AUTHORIZED SIGNATURE", Face::Regular, 5.5, label);
}

void drawCheckFields(Canvas& c, double top, const CheckItem& it) {
    const Rgb ink{0x10, 0x14, 0x1C};
    c.text(kDate.x * kIn, top + kDate.y * kIn, it.date.us(), Face::Regular, 10.5, ink);
    c.text(kPayee.x * kIn, top + kPayee.y * kIn, fitText("**" + it.payee + "**", Face::Regular, 10.5, 5.5 * kIn), Face::Regular, 10.5, ink);
    c.textRight(8.0 * kIn, top + kFigures.y * kIn, checkFigures(it.amount), Face::Bold, 10.5, ink);
    std::string words = amountInWords(it.amount);
    double avail = (kWordsEnd - kWords.x) * kIn;
    std::string w = fitText(words, Face::Regular, 10, avail);
    double used = textWidth(w, Face::Regular, 10);
    double star = textWidth("*", Face::Regular, 10);
    int stars = star > 0 ? static_cast<int>((avail - used - 4) / star) : 0;
    if (stars > 0) w += " " + std::string(static_cast<size_t>(stars), '*');
    c.text(kWords.x * kIn, top + kWords.y * kIn, w, Face::Regular, 10, ink);
    auto lines = addressLines(it);
    for (size_t i = 0; i < lines.size() && i < 5; ++i)
        c.text(kAddress.x * kIn, top + (kAddress.y + 0.15 * static_cast<double>(i)) * kIn, fitText(lines[i], Face::Regular, 9.5, 3.4 * kIn), Face::Regular, 9.5, ink);
    if (!it.memo.empty()) c.text(kMemo.x * kIn, top + kMemo.y * kIn, fitText(it.memo, Face::Regular, 9.5, 3.5 * kIn), Face::Regular, 9.5, ink);
}

void drawStub(Canvas& c, double top, const CheckItem& it, const std::string& number, const CheckDraw& how, bool preview) {
    const Rgb ink{0x10, 0x14, 0x1C}, muted{0x66, 0x70, 0x80}, rule{0xCF, 0xD4, 0xDC};
    double x0 = 0.5 * kIn, x1 = 8.0 * kIn;
    if (preview) c.line(0.25 * kIn, top, 8.25 * kIn, top, 0.5, Rgb{0xB8, 0xC0, 0xCC});
    double y = top + 0.45 * kIn;
    c.text(x0, y, (number.empty() ? std::string("Check") : "Check " + number) + "  \xC2\xB7  " + it.date.us(), Face::Bold, 10, ink);
    c.textRight(x1, y, "$" + it.amount.format(), Face::Bold, 10, ink);
    y += 16;
    c.text(x0, y, "Pay to: " + it.payee, Face::Regular, 9.5, ink);
    if (!how.accountName.empty()) c.textRight(x1, y, "From " + how.accountName, Face::Regular, 8.5, muted);
    y += 14;
    if (!it.memo.empty()) {
        c.text(x0, y, "Memo: " + fitText(it.memo, Face::Regular, 9, 6.5 * kIn), Face::Regular, 9, muted);
        y += 14;
    }
    y += 8;
    c.text(x0, y, "CATEGORY", Face::Bold, 7, muted);
    c.text(x0 + 3.2 * kIn, y, "MEMO", Face::Bold, 7, muted);
    c.textRight(x1, y, "AMOUNT", Face::Bold, 7, muted);
    c.line(x0, y + 4, x1, y + 4, 0.6, rule);
    y += 16;
    int shown = 0;
    for (auto& ln : it.lines) {
        if (shown == 10) {
            c.text(x0, y, "+ " + std::to_string(it.lines.size() - 10) + " more lines", Face::Oblique, 8.5, muted);
            break;
        }
        c.text(x0, y, fitText(ln.category, Face::Regular, 9, 3.1 * kIn), Face::Regular, 9, ink);
        c.text(x0 + 3.2 * kIn, y, fitText(ln.memo, Face::Regular, 9, 2.6 * kIn), Face::Regular, 9, muted);
        c.textRight(x1, y, ln.amount.format(), Face::Regular, 9, ink);
        y += 13;
        ++shown;
    }
    c.line(x0 + 4.0 * kIn, y - 6, x1, y - 6, 0.6, rule);
    c.textRight(x1, y + 6, "Total  " + it.amount.format(), Face::Bold, 9, ink);
}

}  // namespace

std::string amountInWords(Money m) {
    // unsigned magnitude (INT64_MIN has no positive), and every scale up to the largest int64
    uint64_t c = m.cents < 0 ? 0ULL - static_cast<uint64_t>(m.cents) : static_cast<uint64_t>(m.cents);
    uint64_t dollars = c / 100;
    int cents = static_cast<int>(c % 100);
    std::string w;
    if (dollars == 0) {
        w = "zero";
    } else {
        static const std::pair<uint64_t, const char*> scales[] = {{1000000000000000ULL, "quadrillion"}, {1000000000000ULL, "trillion"},
                                                                  {1000000000ULL, "billion"}, {1000000ULL, "million"}, {1000ULL, "thousand"}};
        uint64_t rest = dollars;
        for (auto& [v, name] : scales) {
            if (rest >= v) {
                if (!w.empty()) w += " ";
                w += below1000(static_cast<int>(rest / v)) + " " + name;
                rest %= v;
            }
        }
        if (rest > 0) {
            if (!w.empty()) w += " ";
            w += below1000(static_cast<int>(rest));
        }
    }
    w[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d/100", cents);
    return w + " and " + buf;
}

std::string checkFigures(Money m) { return "**" + m.abs().format(); }

std::string checkAmountProblem(Money amount) {
    if (amount.cents <= 0) return "A check must be for more than $0.00.";
    if (amount.cents > kMaxCheckCents) return "A check can be for $" + Money(kMaxCheckCents).format() + " at most.";
    return {};
}

bool isToPrint(const std::string& num) {
    std::string t = trimmed(num);
    if (t.size() != 5) return false;
    for (size_t i = 0; i < 5; ++i)
        if (std::tolower(static_cast<unsigned char>(t[i])) != "print"[i]) return false;
    return true;
}

std::vector<CheckItem> checksToPrint(const Ledger& l, Id account) {
    std::vector<CheckItem> out;
    for (auto& r : l.registerRows(account)) {
        if (!isToPrint(r.num) || r.amount.cents >= 0) continue;
        auto t = l.transaction(r.txnId);
        if (!t) continue;
        CheckItem it;
        it.txnId = r.txnId;
        it.accountId = account;
        it.date = r.date;
        it.payee = t->payee;
        it.memo = t->memo;
        if (it.memo.empty())
            for (auto& s : t->splits)
                if (s.accountId == account && !s.memo.empty()) { it.memo = s.memo; break; }
        it.amount = -r.amount;
        for (auto& s : t->splits) {
            if (s.accountId == account) continue;
            it.lines.push_back(CheckLine{categoryLabel(l, s.accountId), s.memo, s.amount});
        }
        it.address = payeeAddress(l, it.payee);
        out.push_back(std::move(it));
    }
    return out;
}

std::vector<std::pair<Id, int>> accountsWithChecksToPrint(const Ledger& l) {
    std::vector<std::pair<Id, int>> out;
    auto st = l.db().prepare(
        "SELECT s.account_id, COUNT(DISTINCT t.id) FROM transactions t JOIN splits s ON s.txn_id=t.id "
        "WHERE lower(trim(t.num))='print' AND s.amount<0 GROUP BY s.account_id");
    while (st.step()) {
        auto* a = l.account(st.i64(0));
        if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) out.emplace_back(a->id, st.i32(1));
    }
    return out;
}

int nextCheckNumber(const Ledger& l, Id account) {
    long long best = 0;
    for (auto& r : l.registerRows(account)) {
        std::string t = trimmed(r.num);
        if (t.empty() || t.size() > 9) continue;
        bool digits = std::all_of(t.begin(), t.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
        if (digits) best = std::max(best, std::atoll(t.c_str()));
    }
    return best > 0 ? static_cast<int>(best + 1) : 1001;
}

std::string payeeAddress(const Ledger& l, const std::string& payee) {
    if (payee.empty()) return {};
    ensurePayeeTable(l);
    auto st = l.db().prepare("SELECT address FROM payee_info WHERE name=?");
    st.bind(1, payee);
    return st.step() ? st.str(0) : std::string();
}

void setPayeeAddress(Ledger& l, const std::string& payee, const std::string& address) {
    if (payee.empty()) return;
    ensurePayeeTable(l);
    auto st = l.db().prepare("INSERT INTO payee_info(name,address) VALUES(?,?) ON CONFLICT(name) DO UPDATE SET address=excluded.address");
    st.bindAll(payee, address);
    st.run();
}

const char* checkStyleLabel(CheckStyle s) { return s == CheckStyle::Voucher ? "Voucher (1 per page with stubs)" : "Standard (3 per page)"; }

CheckSettings loadCheckSettings(const Ledger& l) {
    CheckSettings s;
    s.style = l.meta("check_style", "0") == "1" ? CheckStyle::Voucher : CheckStyle::Standard;
    s.firstPageChecks = std::clamp(std::atoi(l.meta("check_first_page", "3").c_str()), 1, 3);
    s.offsetX = std::atoi(l.meta("check_offset_x", "0").c_str()) / 1000.0;
    s.offsetY = std::atoi(l.meta("check_offset_y", "0").c_str()) / 1000.0;
    s.outline = l.meta("check_outline", "0") == "1";
    return s;
}

void saveCheckSettings(Ledger& l, const CheckSettings& s) {
    l.setMeta("check_style", s.style == CheckStyle::Voucher ? "1" : "0");
    l.setMeta("check_first_page", std::to_string(std::clamp(s.firstPageChecks, 1, 3)));
    l.setMeta("check_offset_x", std::to_string(static_cast<int>(std::lround(s.offsetX * 1000))));
    l.setMeta("check_offset_y", std::to_string(static_cast<int>(std::lround(s.offsetY * 1000))));
    l.setMeta("check_outline", s.outline ? "1" : "0");
}

std::vector<std::vector<int>> checkPages(int count, const CheckSettings& s) {
    std::vector<std::vector<int>> pages;
    int i = 0;
    while (i < count) {
        int cap = s.style == CheckStyle::Voucher ? 1 : (pages.empty() ? std::clamp(s.firstPageChecks, 1, 3) : 3);
        std::vector<int> p;
        for (int k = 0; k < cap && i < count; ++k) p.push_back(i++);
        pages.push_back(std::move(p));
    }
    return pages;
}

int checkSlot(int page, int k, const CheckSettings& s) {
    (void)page;
    return s.style == CheckStyle::Voucher ? 0 : k;
}

void drawCheckPage(Canvas& c, const std::vector<const CheckItem*>& items, const std::vector<std::string>& numbers, int page,
                   const CheckSettings& s, const CheckDraw& how) {
    TransformCanvas shifted(c, 1.0, s.offsetX * kIn, s.offsetY * kIn);
    for (size_t k = 0; k < items.size(); ++k) {
        int slot = checkSlot(page, static_cast<int>(k), s);
        double top = slot * kCheckH;
        const std::string number = k < numbers.size() ? numbers[k] : std::string();
        if (how.stock) drawStock(c, top, how, number, false);
        else if (s.outline) drawStock(shifted, top, how, number, true);
        drawCheckFields(shifted, top, *items[k]);
        if (s.style == CheckStyle::Voucher) {
            drawStub(shifted, kCheckH, *items[k], number, how, how.stock);
            drawStub(shifted, kCheckH * 2 + 0.25 * kIn, *items[k], number, how, how.stock);
        }
    }
    if (how.stock && s.style == CheckStyle::Standard) {
        // perforations between the checks of a sheet
        for (int slot = 1; slot < 3; ++slot)
            for (double x = 0.25 * kIn; x < 8.25 * kIn; x += 6) c.line(x, slot * kCheckH, x + 3, slot * kCheckH, 0.5, Rgb{0xB8, 0xC0, 0xCC});
    }
}

void drawAlignmentPage(Canvas& c, const CheckSettings& s, const CheckDraw& how) {
    const Rgb ink{0x10, 0x14, 0x1C}, muted{0x66, 0x70, 0x80}, tick{0x9A, 0xA3, 0xB2}, accent{0x5B, 0x4B, 0xDB};
    CheckItem sample;
    sample.date = Date(20261001);
    sample.payee = "Alignment Sample";
    sample.address = "1234 Any Street\nAnytown, ST 00000";
    sample.amount = Money(123456);
    sample.memo = "Memo line";
    TransformCanvas shifted(c, 1.0, s.offsetX * kIn, s.offsetY * kIn);
    int slots = s.style == CheckStyle::Voucher ? 1 : 3;
    for (int slot = 0; slot < slots; ++slot) {
        double top = slot * kCheckH;
        drawStock(shifted, top, how, "0000", true);
        drawCheckFields(shifted, top, sample);
    }
    // rulers along the top and left edges (not shifted: they show where the paper is)
    for (int i = 0; i <= 34; ++i) {
        double x = i * kIn / 4;
        double len = i % 4 == 0 ? 12 : 6;
        c.line(x, 0, x, len, 0.5, tick);
        if (i % 4 == 0 && i > 0) c.text(x + 2, 18, std::to_string(i / 4) + " in", Face::Regular, 6, muted);
    }
    for (int i = 0; i <= 44; ++i) {
        double y = i * kIn / 4;
        double len = i % 4 == 0 ? 12 : 6;
        c.line(0, y, len, y, 0.5, tick);
    }
    double y = (s.style == CheckStyle::Voucher ? 1 : 3) * kCheckH + 0.5 * kIn;
    if (y > 9.6 * kIn) y = 9.6 * kIn;
    if (s.style == CheckStyle::Voucher) {
        c.text(0.5 * kIn, y, "Check alignment test page", Face::Bold, 12, accent);
    } else {
        y = 10.25 * kIn;
        c.fillRect(0.5 * kIn, y - 0.62 * kIn, 7.5 * kIn, 0.62 * kIn, ink::white);
        c.text(0.5 * kIn, y - 0.42 * kIn, "Check alignment test page", Face::Bold, 10, accent);
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "Current offsets: %+.3f in across, %+.3f in down. Hold this page over a sheet of checks against a light.", s.offsetX, s.offsetY);
    c.text(0.5 * kIn, y - (s.style == CheckStyle::Voucher ? -16 : 0.26 * kIn), buf, Face::Regular, 8, ink);
    c.text(0.5 * kIn, y - (s.style == CheckStyle::Voucher ? -30 : 0.1 * kIn),
           "If the text sits too far right, lower Across (e.g. -0.125); too low, lower Down. Positive values move the print right / down.", Face::Regular, 8, muted);
}

std::string checksPdf(const std::vector<CheckItem>& items, int firstNumber, const CheckSettings& s, const CheckDraw& how) {
    for (auto& it : items)
        if (auto why = checkAmountProblem(it.amount); !why.empty()) throw std::invalid_argument("Check to " + it.payee + ": " + why);
    PdfDocument pdf("Checks", how.bookName);
    auto pages = checkPages(static_cast<int>(items.size()), s);
    CheckDraw paper = how;
    paper.stock = false;
    for (size_t p = 0; p < pages.size(); ++p) {
        pdf.beginPage(kCheckPageW, kCheckPageH);
        std::vector<const CheckItem*> its;
        std::vector<std::string> nums;
        for (int i : pages[p]) {
            its.push_back(&items[static_cast<size_t>(i)]);
            nums.push_back(firstNumber > 0 ? std::to_string(firstNumber + i) : std::string());
        }
        drawCheckPage(pdf, its, nums, static_cast<int>(p), s, paper);
    }
    return pdf.bytes();
}

std::string alignmentPdf(const CheckSettings& s, const CheckDraw& how) {
    PdfDocument pdf("Check alignment", how.bookName);
    pdf.beginPage(kCheckPageW, kCheckPageH);
    drawAlignmentPage(pdf, s, how);
    return pdf.bytes();
}

// ---------------------------------------------------------------- numbering (undoable)

namespace {
class NumberChecks : public Command {
public:
    explicit NumberChecks(std::vector<std::pair<Id, std::string>> n) : nums_(std::move(n)) {}
    std::string label() const override {
        if (nums_.empty()) return "Number checks";
        if (nums_.size() == 1) return "Number check " + nums_.front().second;
        return "Number checks " + nums_.front().second + "\xE2\x80\x93" + nums_.back().second;
    }
    void apply(Ledger& l) override {
        if (before_.empty())
            for (auto& [id, n] : nums_) {
                auto t = l.transaction(id);
                before_.push_back(t ? t->num : std::string(kToPrint));
            }
        set(l, false);
    }
    void revert(Ledger& l) override { set(l, true); }

private:
    void set(Ledger& l, bool back) {
        DbTxn tx(l.db());
        auto st = l.db().prepare("UPDATE transactions SET num=? WHERE id=?");
        for (size_t i = 0; i < nums_.size(); ++i) {
            st.bindAll(back ? before_[i] : nums_[i].second, nums_[i].first);
            st.run();
        }
        tx.commit();
        l.touch();
    }
    std::vector<std::pair<Id, std::string>> nums_;
    std::vector<std::string> before_;
};
}  // namespace

std::unique_ptr<Command> makeNumberChecks(std::vector<std::pair<Id, std::string>> numbers) { return std::make_unique<NumberChecks>(std::move(numbers)); }

}  // namespace tf
