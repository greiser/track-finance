#include "Schedule.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace tf {

namespace {

constexpr int kMaxSteps = 200000;  // generation guard (a daily rule runs 547 years before it trips)

int clampDay(int y, int m, int d) {
    int n = Date::daysInMonth(y, m);
    if (d >= kLastDay || d > n) return n;
    return std::max(1, d);
}
Date dayIn(int y, int m, int d) { return Date::fromYMD(y, m, clampDay(y, m, d)); }

// nth 1..4, or 5 = last
Date nthWeekday(int y, int m, int nth, int wd) {
    if (nth >= 5) {
        Date last = Date::fromYMD(y, m, Date::daysInMonth(y, m));
        return last.addDays(-((last.weekday() - wd + 7) % 7));
    }
    Date first = Date::fromYMD(y, m, 1);
    return first.addDays((wd - first.weekday() + 7) % 7 + 7 * (std::max(1, nth) - 1));
}

void monthAdd(int& y, int& m, int n) {
    int t = y * 12 + (m - 1) + n;
    y = t / 12;
    m = t % 12 + 1;
}

const char* kWeekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
const char* kNth[] = {"", "first", "second", "third", "fourth", "last"};

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

void bindExec(Ledger& l, const char* sql, int64_t a, int64_t b = INT64_MIN) {
    auto st = l.db().prepare(sql);
    st.bind(1, a);
    if (b != INT64_MIN) st.bind(2, b);
    st.run();
}

}  // namespace

// ---------------------------------------------------------------- recurrence

Recurrence recurrenceFrom(Freq f, Date start) {
    Recurrence r;
    r.freq = f;
    r.start = start;
    int d = start.valid() ? start.day() : 1;
    r.day1 = d >= 31 ? kLastDay : d;
    if (f == Freq::SemiMonthly) {
        if (d <= 15) {
            r.day1 = d;
            r.day2 = d == 1 ? 15 : (d + 15 >= 28 ? kLastDay : d + 15);
        } else {
            r.day1 = d - 15;
            r.day2 = d >= 28 ? kLastDay : d;
        }
    }
    r.weekday = start.valid() ? start.weekday() : 1;
    r.nth = std::min(5, (d - 1) / 7 + 1);
    r.month = start.valid() ? start.month() : 1;
    return r;
}

bool isBankHoliday(Date d) {
    if (!d.valid()) return false;
    int y = d.year(), m = d.month(), day = d.day(), wd = d.weekday();
    auto fixed = [&](int fm, int fd) {
        if (m != fm) return false;
        if (day == fd) return true;
        return day == fd + 1 && wd == 1;  // a Sunday holiday is observed on Monday
    };
    if (fixed(1, 1) || fixed(6, 19) || fixed(7, 4) || fixed(11, 11) || fixed(12, 25)) return true;
    auto is = [&](int hm, int nth, int hwd) { return m == hm && d == nthWeekday(y, hm, nth, hwd); };
    return is(1, 3, 1)       // Martin Luther King Jr. Day
           || is(2, 3, 1)    // Presidents Day
           || is(5, 5, 1)    // Memorial Day
           || is(9, 1, 1)    // Labor Day
           || is(10, 2, 1)   // Columbus Day
           || is(11, 4, 4);  // Thanksgiving
}

bool isBusinessDay(Date d) {
    int wd = d.weekday();
    return wd != 0 && wd != 6 && !isBankHoliday(d);
}

Date adjustDate(Date d, WeekendAdjust a) {
    if (a == WeekendAdjust::None || !d.valid()) return d;
    int step = a == WeekendAdjust::Before ? -1 : 1;
    for (int i = 0; i < 10 && !isBusinessDay(d); ++i) d = d.addDays(step);
    return d;
}

void forEachOccurrence(const Recurrence& r, const std::function<bool(const Occurrence&)>& fn, Date limit) {
    if (!r.start.valid()) return;
    int index = 0;
    // false: stop generating
    auto emit = [&](Date nominal) -> bool {
        if (nominal < r.start) return true;
        if (r.endMode == EndMode::OnDate && r.endDate.valid() && nominal > r.endDate) return false;
        if (r.endMode == EndMode::AfterCount && index >= r.endCount) return false;
        if (nominal > limit) return false;
        Occurrence o{index++, nominal, adjustDate(nominal, r.adjust)};
        return fn(o);
    };
    const int iv = std::max(1, r.interval);
    switch (r.freq) {
        case Freq::Once:
            emit(r.start);
            return;
        case Freq::Daily:
            for (int k = 0; k < kMaxSteps; ++k)
                if (!emit(r.start.addDays(k * iv))) return;
            return;
        case Freq::Weekly: {
            Date first = r.start.addDays((r.weekday - r.start.weekday() + 7) % 7);
            for (int k = 0; k < kMaxSteps; ++k)
                if (!emit(first.addDays(7 * iv * k))) return;
            return;
        }
        case Freq::Monthly:
        case Freq::SemiMonthly:
        case Freq::MonthlyNth: {
            int y = r.start.year(), m = r.start.month();
            for (int k = 0; k < kMaxSteps && y <= 9999; ++k) {
                if (r.freq == Freq::Monthly) {
                    if (!emit(dayIn(y, m, r.day1))) return;
                } else if (r.freq == Freq::MonthlyNth) {
                    if (!emit(nthWeekday(y, m, r.nth, r.weekday))) return;
                } else {
                    Date a = dayIn(y, m, r.day1), b = dayIn(y, m, r.day2);
                    if (b < a) std::swap(a, b);
                    if (!emit(a)) return;
                    if (b != a && !emit(b)) return;
                }
                monthAdd(y, m, iv);
            }
            return;
        }
        case Freq::Yearly: {
            int mo = std::clamp(r.month, 1, 12);
            for (int y = r.start.year(), k = 0; k < kMaxSteps && y <= 9999; ++k, y += iv)
                if (!emit(dayIn(y, mo, r.day1))) return;
            return;
        }
    }
}

std::vector<Occurrence> occurrencesBetween(const Recurrence& r, Date from, Date to) {
    std::vector<Occurrence> out;
    forEachOccurrence(r, [&](const Occurrence& o) {
        if (o.date > to && o.nominal > to) return false;
        if (o.date >= from && o.date <= to) out.push_back(o);
        return true;
    });
    return out;
}

std::vector<Occurrence> firstOccurrences(const Recurrence& r, int n) {
    std::vector<Occurrence> out;
    if (n <= 0) return out;
    forEachOccurrence(r, [&](const Occurrence& o) {
        out.push_back(o);
        return static_cast<int>(out.size()) < n;
    });
    return out;
}

std::optional<Occurrence> occurrenceByNominal(const Recurrence& r, Date nominal) {
    std::optional<Occurrence> found;
    forEachOccurrence(r, [&](const Occurrence& o) {
        if (o.nominal == nominal) found = o;
        return o.nominal < nominal;
    });
    return found;
}

std::optional<Occurrence> occurrenceForTxnDate(const Recurrence& r, Date txnDate) {
    std::optional<Occurrence> found;
    if (!txnDate.valid()) return found;
    const Date stop = txnDate.addDays(7);  // a weekend / holiday adjustment moves a date a few days at most
    forEachOccurrence(r, [&](const Occurrence& o) {
        if (o.nominal == txnDate || o.date == txnDate) {
            found = o;
            return false;
        }
        return o.nominal <= stop;
    });
    return found;
}

bool dueOpensByItself(Date lastShown, Date today, bool anythingDue, bool userBusy) {
    return anythingDue && !userBusy && !(lastShown.valid() && lastShown == today);
}

int occurrenceCount(const Recurrence& r) {
    if (r.freq == Freq::Once) return r.start.valid() ? 1 : 0;
    if (r.endMode == EndMode::Never) return -1;
    int n = 0;
    forEachOccurrence(r, [&](const Occurrence&) { ++n; return true; });
    return n;
}

std::string dayOrdinal(int day) {
    if (day >= kLastDay) return "last day";
    const char* suf = "th";
    if (day % 100 < 11 || day % 100 > 13) {
        if (day % 10 == 1) suf = "st";
        else if (day % 10 == 2) suf = "nd";
        else if (day % 10 == 3) suf = "rd";
    }
    return std::to_string(day) + suf;
}

std::string describeRule(const Recurrence& r) {
    const int iv = std::max(1, r.interval);
    auto every = [&](const char* one, const char* many) {
        return iv == 1 ? std::string(one) : "Every " + std::to_string(iv) + " " + many;
    };
    switch (r.freq) {
        case Freq::Once: return "Once on " + r.start.us();
        case Freq::Daily: return iv == 1 ? std::string("Every day") : "Every " + std::to_string(iv) + " days";
        case Freq::Weekly: return every("Weekly", "weeks") + " on " + kWeekdays[std::clamp(r.weekday, 0, 6)];
        case Freq::SemiMonthly: {
            int a = r.day1, b = r.day2;
            if (b < a) std::swap(a, b);
            std::string days = "the " + dayOrdinal(a) + " and " + dayOrdinal(b);
            return (iv == 1 ? std::string("Twice a month on ") : "Twice every " + std::to_string(iv) + " months on ") + days;
        }
        case Freq::Monthly: return every("Monthly", "months") + " on the " + dayOrdinal(r.day1);
        case Freq::MonthlyNth:
            return every("Monthly", "months") + " on the " + kNth[std::clamp(r.nth, 1, 5)] + " " + kWeekdays[std::clamp(r.weekday, 0, 6)];
        case Freq::Yearly: {
            std::string mo = kMonths[std::clamp(r.month, 1, 12) - 1];
            std::string on = r.day1 >= kLastDay ? "the last day of " + mo : mo + " " + std::to_string(r.day1);
            return every("Yearly", "years") + " on " + on;
        }
    }
    return "";
}

std::string describeRuleFull(const Recurrence& r) {
    std::string s = describeRule(r);
    if (r.freq != Freq::Once) {
        if (r.endMode == EndMode::AfterCount) s += ", " + std::to_string(r.endCount) + (r.endCount == 1 ? " time" : " times");
        else if (r.endMode == EndMode::OnDate && r.endDate.valid()) s += ", until " + r.endDate.us();
    }
    if (r.adjust == WeekendAdjust::Before) s += "; weekends and holidays move to the business day before";
    else if (r.adjust == WeekendAdjust::After) s += "; weekends and holidays move to the next business day";
    return s;
}

std::string freqShort(const Recurrence& r) {
    const int iv = std::max(1, r.interval);
    switch (r.freq) {
        case Freq::Once: return "Once";
        case Freq::Daily: return iv == 1 ? "Daily" : "Every " + std::to_string(iv) + " days";
        case Freq::Weekly: return iv == 1 ? "Weekly" : "Every " + std::to_string(iv) + " weeks";
        case Freq::SemiMonthly: return iv == 1 ? "Twice a month" : "Twice every " + std::to_string(iv) + " months";
        case Freq::Monthly:
        case Freq::MonthlyNth: return iv == 1 ? "Monthly" : "Every " + std::to_string(iv) + " months";
        case Freq::Yearly: return iv == 1 ? "Yearly" : "Every " + std::to_string(iv) + " years";
    }
    return "";
}

std::string validateRule(const Recurrence& r) {
    if (!r.start.valid()) return "Enter the first date.";
    if (r.interval < 1 || r.interval > 999) return "\"Every\" must be between 1 and 999.";
    auto okDay = [](int d) { return (d >= 1 && d <= 31) || d == kLastDay; };
    if ((r.freq == Freq::Monthly || r.freq == Freq::SemiMonthly || r.freq == Freq::Yearly) && !okDay(r.day1)) return "Choose a day of the month.";
    if (r.freq == Freq::SemiMonthly && !okDay(r.day2)) return "Choose the second day of the month.";
    if (r.freq == Freq::SemiMonthly && clampDay(2001, 1, r.day1) == clampDay(2001, 1, r.day2)) return "Choose two different days of the month.";
    if (r.freq != Freq::Once) {
        if (r.endMode == EndMode::AfterCount && r.endCount < 1) return "Enter how many times it happens (1 or more).";
        if (r.endMode == EndMode::OnDate && (!r.endDate.valid() || r.endDate < r.start)) return "The end date must be on or after the first date.";
    }
    return {};
}

// ---------------------------------------------------------------- loans

Money loanInterest(Money balance, int64_t aprE4) {
    if (balance.cents <= 0 || aprE4 <= 0) return Money();
    const int64_t den = 12LL * 100 * 10000;  // monthly, percent, 1/10000
    // balance (< 1e11 cents) * aprE4 (<= 1e6) stays well inside int64
    return Money((balance.cents * aprE4 + den / 2) / den);
}

Money loanPayment(Money principal, int64_t aprE4, int months) {
    if (months <= 0 || principal.cents <= 0) return Money();
    if (aprE4 <= 0) return Money((principal.cents + months - 1) / months);
    long double r = static_cast<long double>(aprE4) / 1e6L / 12.0L;
    long double pay = static_cast<long double>(principal.cents) * r / (1.0L - std::pow(1.0L + r, -static_cast<long double>(months)));
    return Money(static_cast<int64_t>(std::llround(static_cast<double>(pay))));
}

int loanMonthsForPayment(Money principal, int64_t aprE4, Money payment) {
    Money bal = principal;
    int n = 0;
    while (bal.cents > 0 && n < 1200) {
        Money i = loanInterest(bal, aprE4);
        if (payment <= i) return 0;
        bal -= payment - i;
        ++n;
    }
    return bal.cents > 0 ? 0 : n;
}

std::vector<AmortRow> amortize(const LoanTerms& t, const Recurrence* rec) {
    std::vector<AmortRow> rows;
    if (!t.active()) return rows;
    Money pay = t.payment.cents > 0 ? t.payment : loanPayment(t.principal, t.aprE4, t.months);
    int n = t.payment.cents > 0 && t.months <= 0 ? loanMonthsForPayment(t.principal, t.aprE4, pay) : t.months;
    if (pay.cents <= 0 || n <= 0) return rows;
    Money bal = t.principal;
    for (int k = 1; k <= n && bal.cents > 0; ++k) {
        AmortRow r;
        r.n = k;
        r.interest = loanInterest(bal, t.aprE4);
        r.principal = pay - r.interest;
        if (k == n || r.principal >= bal) r.principal = bal;  // final payment pays off exactly what is left
        if (r.principal.cents < 0) r.principal = Money();
        r.payment = r.principal + r.interest;
        r.escrow = t.escrow;
        bal -= r.principal;
        r.balance = bal;
        rows.push_back(r);
    }
    if (rec) {
        auto occ = firstOccurrences(*rec, static_cast<int>(rows.size()));
        for (size_t i = 0; i < rows.size() && i < occ.size(); ++i) rows[i].date = occ[i].date;
    }
    return rows;
}

std::optional<int64_t> parseRate(const std::string& in) {
    std::string s;
    for (char c : in)
        if (c != ' ' && c != '%') s += c;
    if (s.empty()) return std::nullopt;
    int64_t whole = 0, frac = 0;
    int fracDigits = 0;
    bool dot = false, any = false;
    for (char c : s) {
        if (c == '.') {
            if (dot) return std::nullopt;
            dot = true;
        } else if (c >= '0' && c <= '9') {
            any = true;
            if (!dot) {
                whole = whole * 10 + (c - '0');
                if (whole > 100) return std::nullopt;
            } else if (fracDigits < 4) {
                frac = frac * 10 + (c - '0');
                ++fracDigits;
            }
        } else {
            return std::nullopt;
        }
    }
    if (!any) return std::nullopt;
    while (fracDigits < 4) { frac *= 10; ++fracDigits; }
    int64_t v = whole * 10000 + frac;
    if (v > 1000000) return std::nullopt;
    return v;
}

std::string formatRate(int64_t aprE4) {
    std::string s = std::to_string(aprE4 / 10000);
    int64_t f = aprE4 % 10000;
    if (f) {
        std::string fs = std::to_string(f + 10000).substr(1);
        while (!fs.empty() && fs.back() == '0') fs.pop_back();
        s += "." + fs;
    }
    return s + "%";
}

// ---------------------------------------------------------------- schedules

Money Schedule::amount() const {
    Money m;
    for (auto& sp : splits)
        if (sp.accountId == accountId) m += sp.amount;
    return m;
}

Id Schedule::counterId() const {
    Id other = kNoId;
    int n = 0;
    for (auto& sp : splits)
        if (sp.accountId != accountId) {
            other = sp.accountId;
            ++n;
        }
    return n == 1 ? other : kNoId;
}

bool Schedule::isTransfer(const Ledger& l) const {
    auto* a = l.account(counterId());
    return a && (a->type == AccountType::Asset || a->type == AccountType::Liability);
}

void setSimpleTemplate(Schedule& s, Id account, Id counter, Money amount, const std::string& memo) {
    s.accountId = account;
    s.splits.clear();
    s.splits.push_back({account, amount, ""});
    s.splits.push_back({counter, -amount, memo});
}

namespace {
Schedule readRow(Stmt& st) {
    Schedule s;
    s.id = st.i64(0);
    s.name = st.str(1);
    s.payee = st.str(2);
    s.memo = st.str(3);
    s.accountId = st.i64(4);
    s.estimated = st.i32(5) != 0;
    auto& r = s.rec;
    r.freq = static_cast<Freq>(st.i32(6));
    r.interval = st.i32(7);
    r.day1 = st.i32(8);
    r.day2 = st.i32(9);
    r.weekday = st.i32(10);
    r.nth = st.i32(11);
    r.month = st.i32(12);
    r.start = Date(st.i32(13));
    r.endMode = static_cast<EndMode>(st.i32(14));
    r.endDate = Date(st.i32(15));
    r.endCount = st.i32(16);
    r.adjust = static_cast<WeekendAdjust>(st.i32(17));
    s.mode = static_cast<ScheduleMode>(st.i32(18));
    s.remindDays = st.i32(19);
    s.paused = st.i32(20) != 0;
    s.loan.principal = Money(st.i64(21));
    s.loan.aprE4 = st.i64(22);
    s.loan.months = st.i32(23);
    s.loan.payment = Money(st.i64(24));
    s.loan.liabilityId = st.i64(25);
    s.loan.interestId = st.i64(26);
    s.loan.escrow = Money(st.i64(27));
    s.loan.escrowId = st.i64(28);
    return s;
}
constexpr const char* kCols =
    "id,name,payee,memo,account_id,estimated,freq,interval_n,day1,day2,weekday,nth,month,start_date,end_mode,end_date,end_count,"
    "adjust,mode,remind_days,paused,loan_principal,loan_apr,loan_months,loan_payment,loan_liability,loan_interest,loan_escrow,"
    "loan_escrow_acct";

void loadSplits(const Ledger& l, std::vector<Schedule>& v) {
    std::map<Id, size_t> idx;
    for (size_t i = 0; i < v.size(); ++i) idx[v[i].id] = i;
    auto st = l.db().prepare("SELECT schedule_id,account_id,amount,memo FROM schedule_splits ORDER BY schedule_id,position");
    while (st.step()) {
        auto it = idx.find(st.i64(0));
        if (it == idx.end()) continue;
        v[it->second].splits.push_back({st.i64(1), Money(st.i64(2)), st.str(3)});
    }
}

void bindSchedule(Stmt& st, const Schedule& s) {
    auto& r = s.rec;
    st.bind(1, s.name).bind(2, s.payee).bind(3, s.memo).bind(4, s.accountId).bind(5, s.estimated ? 1 : 0)
        .bind(6, static_cast<int>(r.freq)).bind(7, r.interval).bind(8, r.day1).bind(9, r.day2).bind(10, r.weekday).bind(11, r.nth)
        .bind(12, r.month).bind(13, r.start.ymd).bind(14, static_cast<int>(r.endMode)).bind(15, r.endDate.ymd).bind(16, r.endCount)
        .bind(17, static_cast<int>(r.adjust)).bind(18, static_cast<int>(s.mode)).bind(19, s.remindDays).bind(20, s.paused ? 1 : 0)
        .bind(21, s.loan.principal.cents).bind(22, s.loan.aprE4).bind(23, s.loan.months).bind(24, s.loan.payment.cents)
        .bind(25, s.loan.liabilityId).bind(26, s.loan.interestId).bind(27, s.loan.escrow.cents).bind(28, s.loan.escrowId);
}

void writeSplits(Ledger& l, const Schedule& s) {
    bindExec(l, "DELETE FROM schedule_splits WHERE schedule_id=?", s.id);
    auto ins = l.db().prepare("INSERT INTO schedule_splits(schedule_id,position,account_id,amount,memo) VALUES(?,?,?,?,?)");
    int pos = 0;
    for (auto& sp : s.splits) {
        ins.bind(1, s.id).bind(2, pos++).bind(3, sp.accountId).bind(4, sp.amount.cents).bind(5, sp.memo);
        ins.run();
    }
}

void upsertOcc(Ledger& l, Id sid, Date nominal, OccState st, Id txn, Date newDate, bool autoEntered, bool seen, Date today) {
    auto q = l.db().prepare(
        "INSERT INTO schedule_occ(schedule_id,nominal,state,txn_id,new_date,auto,seen,handled_on) VALUES(?,?,?,?,?,?,?,?) "
        "ON CONFLICT(schedule_id,nominal) DO UPDATE SET state=excluded.state,txn_id=excluded.txn_id,new_date=excluded.new_date,"
        "auto=excluded.auto,seen=excluded.seen,handled_on=excluded.handled_on");
    q.bind(1, sid).bind(2, nominal.ymd).bind(3, static_cast<int>(st)).bind(4, txn).bind(5, newDate.ymd).bind(6, autoEntered ? 1 : 0)
        .bind(7, seen ? 1 : 0).bind(8, today.ymd);
    q.run();
}

Date txnDate(const Ledger& l, Id txn) {
    auto st = l.db().prepare("SELECT date FROM transactions WHERE id=?");
    st.bind(1, txn);
    return st.step() ? Date(st.i32(0)) : Date();
}
}  // namespace

std::vector<Schedule> listSchedules(const Ledger& l) {
    std::vector<Schedule> v;
    auto st = l.db().prepare(std::string("SELECT ") + kCols + " FROM schedules ORDER BY id");
    while (st.step()) v.push_back(readRow(st));
    loadSplits(l, v);
    return v;
}

std::optional<Schedule> getSchedule(const Ledger& l, Id id) {
    std::vector<Schedule> v;
    auto st = l.db().prepare(std::string("SELECT ") + kCols + " FROM schedules WHERE id=?");
    st.bind(1, id);
    if (!st.step()) return std::nullopt;
    v.push_back(readRow(st));
    loadSplits(l, v);
    return v.front();
}

std::string validateSchedule(const Ledger& l, const Schedule& s) {
    std::string name = s.name.empty() ? s.payee : s.name;
    if (name.empty()) return "Enter a payee or a name for the schedule.";
    auto* acct = l.account(s.accountId);
    if (!acct || acct->parentId == kNoId) return "Choose the account it is paid from or into.";
    if (s.splits.size() < 2) return "Choose a category or an account to transfer to.";
    Money sum;
    bool hasAcct = false;
    for (auto& sp : s.splits) {
        auto* a = l.account(sp.accountId);
        if (!a || a->parentId == kNoId) return "Choose a category for every line.";
        if (sp.accountId == s.accountId) hasAcct = true;
        sum += sp.amount;
    }
    if (!hasAcct) return "The template must post to the schedule's account.";
    if (!sum.isZero()) return "The split lines must add up to the amount (off by " + sum.abs().format() + ").";
    if (s.amount().isZero() && !s.loan.active()) return "Enter an amount.";
    if (auto r = validateRule(s.rec); !r.empty()) return r;
    if (s.remindDays < 0 || s.remindDays > 90) return "Days ahead must be between 0 and 90.";
    if (s.loan.active()) {
        auto* liab = l.account(s.loan.liabilityId);
        if (!liab || liab->type != AccountType::Liability) return "Choose the loan's liability account.";
        auto* inte = l.account(s.loan.interestId);
        if (!inte || inte->type != AccountType::Expense) return "Choose an expense category for the interest.";
        if (amortize(s.loan).empty()) return "The payment does not cover the interest; the loan would never be paid off.";
    }
    return {};
}

Id insertSchedule(Ledger& l, Schedule s) {
    if (s.name.empty()) s.name = s.payee;
    if (auto why = validateSchedule(l, s); !why.empty()) fail(why);
    DbTxn tx(l.db());
    auto st = l.db().prepare(
        "INSERT INTO schedules(name,payee,memo,account_id,estimated,freq,interval_n,day1,day2,weekday,nth,month,start_date,end_mode,"
        "end_date,end_count,adjust,mode,remind_days,paused,loan_principal,loan_apr,loan_months,loan_payment,loan_liability,"
        "loan_interest,loan_escrow,loan_escrow_acct) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    bindSchedule(st, s);
    st.run();
    s.id = l.db().lastInsertId();
    writeSplits(l, s);
    tx.commit();
    l.touch();
    return s.id;
}

void updateSchedule(Ledger& l, const Schedule& in) {
    Schedule s = in;
    if (s.name.empty()) s.name = s.payee;
    if (auto why = validateSchedule(l, s); !why.empty()) fail(why);
    DbTxn tx(l.db());
    auto st = l.db().prepare(
        "UPDATE schedules SET name=?,payee=?,memo=?,account_id=?,estimated=?,freq=?,interval_n=?,day1=?,day2=?,weekday=?,nth=?,"
        "month=?,start_date=?,end_mode=?,end_date=?,end_count=?,adjust=?,mode=?,remind_days=?,paused=?,loan_principal=?,loan_apr=?,"
        "loan_months=?,loan_payment=?,loan_liability=?,loan_interest=?,loan_escrow=?,loan_escrow_acct=? WHERE id=?");
    bindSchedule(st, s);
    st.bind(29, s.id);
    st.run();
    writeSplits(l, s);
    tx.commit();
    l.touch();
}

void deleteSchedule(Ledger& l, Id id) {
    DbTxn tx(l.db());
    bindExec(l, "DELETE FROM schedule_splits WHERE schedule_id=?", id);
    bindExec(l, "DELETE FROM schedule_occ WHERE schedule_id=?", id);
    bindExec(l, "DELETE FROM schedules WHERE id=?", id);
    tx.commit();
    l.touch();
}

void setSchedulePaused(Ledger& l, Id id, bool paused) {
    bindExec(l, "UPDATE schedules SET paused=? WHERE id=?", paused ? 1 : 0, id);
    l.touch();
}

OccRecords occRecords(const Ledger& l, Id scheduleId) {
    OccRecords out;
    auto st = l.db().prepare("SELECT nominal,state,txn_id,new_date,auto,seen,handled_on FROM schedule_occ WHERE schedule_id=?");
    st.bind(1, scheduleId);
    while (st.step()) {
        OccRecord r;
        r.nominal = Date(st.i32(0));
        r.state = static_cast<OccState>(st.i32(1));
        r.txnId = st.i64(2);
        r.newDate = Date(st.i32(3));
        r.autoEntered = st.i32(4) != 0;
        r.seen = st.i32(5) != 0;
        r.handledOn = Date(st.i32(6));
        out[r.nominal.ymd] = r;
    }
    return out;
}

int schedulesUsingAccount(const Ledger& l, Id accountId) {
    auto st = l.db().prepare(
        "SELECT COUNT(*) FROM schedules WHERE account_id=?1 OR loan_liability=?1 OR loan_interest=?1 OR loan_escrow_acct=?1 "
        "OR id IN (SELECT schedule_id FROM schedule_splits WHERE account_id=?1)");
    st.bind(1, accountId);
    return st.step() ? st.i32(0) : 0;
}

Money occurrenceAmount(const Ledger& l, const Schedule& s, const Occurrence& o) {
    (void)l;
    if (s.loan.active()) {
        auto rows = amortize(s.loan);
        if (rows.empty()) return Money();
        auto& r = rows[std::min<size_t>(static_cast<size_t>(std::max(0, o.index)), rows.size() - 1)];
        return -(r.payment + r.escrow);
    }
    return s.amount();
}

Transaction buildOccurrenceTxn(const Ledger& l, const Schedule& s, const Occurrence& o, Date date, std::optional<Money> amount) {
    (void)l;
    Transaction t;
    t.date = date;
    t.payee = s.payee;
    t.memo = s.memo;
    if (s.loan.active()) {
        auto rows = amortize(s.loan);
        if (rows.empty()) fail("The loan has no payments left.");
        size_t i = std::min<size_t>(static_cast<size_t>(std::max(0, o.index)), rows.size() - 1);
        auto& r = rows[i];
        Split pay;
        pay.accountId = s.accountId;
        pay.amount = -(r.payment + r.escrow);
        t.splits.push_back(pay);
        Split pr;
        pr.accountId = s.loan.liabilityId;
        pr.amount = r.principal;
        pr.memo = "Principal";
        t.splits.push_back(pr);
        if (!r.interest.isZero()) {
            Split in;
            in.accountId = s.loan.interestId;
            in.amount = r.interest;
            in.memo = "Interest";
            t.splits.push_back(in);
        }
        if (!r.escrow.isZero() && s.loan.escrowId != kNoId) {
            Split es;
            es.accountId = s.loan.escrowId;
            es.amount = r.escrow;
            es.memo = "Escrow";
            t.splits.push_back(es);
        }
        if (t.memo.empty()) t.memo = "Payment " + std::to_string(r.n) + " of " + std::to_string(rows.size());
    } else {
        for (auto& sp : s.splits) {
            Split x;
            x.accountId = sp.accountId;
            x.amount = sp.amount;
            x.memo = sp.memo;
            t.splits.push_back(x);
        }
    }
    if (amount) {
        Money cur = t.amountFor(s.accountId);
        Money delta = *amount - cur;
        if (!delta.isZero()) {
            int primary = -1, counter = -1;
            for (int i = 0; i < static_cast<int>(t.splits.size()); ++i) {
                if (t.splits[i].accountId == s.accountId) {
                    if (primary < 0) primary = i;
                    continue;
                }
                if (s.loan.active()) {
                    if (t.splits[i].accountId == s.loan.liabilityId && counter < 0) counter = i;
                } else if (counter < 0 || t.splits[i].amount.abs() > t.splits[counter].amount.abs()) {
                    counter = i;
                }
            }
            if (primary < 0 || counter < 0) fail("This schedule's amount cannot be changed.");
            t.splits[primary].amount += delta;
            t.splits[counter].amount -= delta;
        }
    }
    return t;
}

std::vector<PendingOcc> pendingOccurrences(const Ledger& l, const Schedule& s, Date upTo, const OccRecords* recs) {
    OccRecords own;
    if (!recs) {
        own = occRecords(l, s.id);
        recs = &own;
    }
    std::vector<PendingOcc> out;
    forEachOccurrence(s.rec, [&](const Occurrence& o) {
        if (o.date > upTo && o.nominal > upTo) return false;
        auto it = recs->find(o.nominal.ymd);
        if (it != recs->end()) return true;  // entered, skipped, or postponed (below)
        if (o.date <= upTo) out.push_back({s.id, o, o.date, occurrenceAmount(l, s, o), false});
        return true;
    });
    for (auto& [ymd, r] : *recs) {
        if (r.state != OccState::Postponed || r.newDate > upTo) continue;
        if (auto o = occurrenceByNominal(s.rec, r.nominal)) out.push_back({s.id, *o, r.newDate, occurrenceAmount(l, s, *o), true});
    }
    std::stable_sort(out.begin(), out.end(), [](const PendingOcc& a, const PendingOcc& b) {
        return a.date != b.date ? a.date < b.date : a.occ.index < b.occ.index;
    });
    return out;
}

std::optional<PendingOcc> nextPending(const Ledger& l, const Schedule& s, const OccRecords* recs) {
    OccRecords own;
    if (!recs) {
        own = occRecords(l, s.id);
        recs = &own;
    }
    std::optional<PendingOcc> found;
    forEachOccurrence(s.rec, [&](const Occurrence& o) {
        auto it = recs->find(o.nominal.ymd);
        if (it == recs->end()) {
            found = PendingOcc{s.id, o, o.date, occurrenceAmount(l, s, o), false};
            return false;
        }
        if (it->second.state == OccState::Postponed) {
            found = PendingOcc{s.id, o, it->second.newDate, occurrenceAmount(l, s, o), true};
            return false;
        }
        return true;
    });
    return found;
}

const char* statusName(SchedStatus s) {
    switch (s) {
        case SchedStatus::Overdue: return "Overdue";
        case SchedStatus::Due: return "Due";
        case SchedStatus::Paid: return "Paid";
        case SchedStatus::Upcoming: return "Upcoming";
        case SchedStatus::Scheduled: return "Scheduled";
        case SchedStatus::Ended: return "Ended";
        case SchedStatus::Paused: return "Paused";
    }
    return "";
}

ScheduleInfo scheduleInfo(const Ledger& l, const Schedule& s, Date today, const OccRecords* recs) {
    OccRecords own;
    if (!recs) {
        own = occRecords(l, s.id);
        recs = &own;
    }
    ScheduleInfo info;
    info.next = nextPending(l, s, recs);
    for (auto& [ymd, r] : *recs)
        if (r.state == OccState::Entered) {
            Date d = r.txnId ? txnDate(l, r.txnId) : Date();
            if (!d.valid()) d = adjustDate(r.nominal, s.rec.adjust);
            if (d > info.lastEntered) info.lastEntered = d;
        }
    Date window = today.addDays(std::max(0, s.remindDays));
    for (auto& p : pendingOccurrences(l, s, window, recs)) {
        ++info.pendingDue;
        info.dueAmount += p.amount;
    }
    if (info.next) info.daysUntil = info.next->date.toDays() - today.toDays();
    if (s.paused) info.status = SchedStatus::Paused;
    else if (!info.next) info.status = SchedStatus::Ended;
    else if (info.next->date < today) info.status = SchedStatus::Overdue;
    else if (info.next->date <= window) info.status = SchedStatus::Due;
    else if (info.lastEntered.valid() && info.lastEntered >= today.addDays(-6)) info.status = SchedStatus::Paid;
    else if (info.next->date <= today.addDays(30)) info.status = SchedStatus::Upcoming;
    else info.status = SchedStatus::Scheduled;
    return info;
}

Id enterOccurrence(Ledger& l, Id scheduleId, Date nominal, Date date, std::optional<Money> amount, bool autoEntered, Date today) {
    auto s = getSchedule(l, scheduleId);
    if (!s) fail("That schedule no longer exists.");
    auto o = occurrenceByNominal(s->rec, nominal);
    if (!o) fail("That date is not part of the schedule.");
    if (!date.valid()) fail("Enter a date.");
    Transaction t = buildOccurrenceTxn(l, *s, *o, date, amount);
    DbTxn tx(l.db());
    Id id = l.addTransaction(t);
    upsertOcc(l, scheduleId, nominal, OccState::Entered, id, Date(), autoEntered, !autoEntered, today.valid() ? today : Date::today());
    tx.commit();
    l.touch();
    return id;
}

void skipOccurrence(Ledger& l, Id scheduleId, Date nominal, Date today) {
    upsertOcc(l, scheduleId, nominal, OccState::Skipped, kNoId, Date(), false, true, today.valid() ? today : Date::today());
    l.touch();
}

void postponeOccurrence(Ledger& l, Id scheduleId, Date nominal, Date newDate) {
    if (!newDate.valid()) fail("Enter the new date.");
    upsertOcc(l, scheduleId, nominal, OccState::Postponed, kNoId, newDate, false, true, Date());
    l.touch();
}

void linkOccurrence(Ledger& l, Id scheduleId, Date nominal, Id txnId) {
    upsertOcc(l, scheduleId, nominal, OccState::Entered, txnId, Date(), false, true, Date());
    l.touch();
}

int runAutoEntries(Ledger& l, Date today) {
    int n = 0;
    DbTxn tx(l.db());
    for (auto& s : listSchedules(l)) {
        if (s.paused || s.mode != ScheduleMode::Auto) continue;
        for (auto& p : pendingOccurrences(l, s, today.addDays(std::max(0, s.remindDays)))) {
            enterOccurrence(l, s.id, p.occ.nominal, p.date, std::nullopt, true, today);
            ++n;
        }
    }
    tx.commit();
    return n;
}

void markAutoEntriesSeen(Ledger& l) {
    l.db().exec("UPDATE schedule_occ SET seen=1 WHERE seen=0");
    l.touch();
}

std::vector<DueEntry> dueEntries(const Ledger& l, Date today) {
    std::vector<DueEntry> out;
    for (auto& s : listSchedules(l)) {
        auto recs = occRecords(l, s.id);
        std::string name = s.name.empty() ? s.payee : s.name;
        if (!s.paused) {
            for (auto& p : pendingOccurrences(l, s, today.addDays(std::max(0, s.remindDays)), &recs)) {
                DueEntry e;
                e.scheduleId = s.id;
                e.name = name;
                e.occ = p.occ;
                e.date = p.date;
                e.amount = p.amount;
                e.estimated = s.estimated;
                e.daysLate = today.toDays() - p.date.toDays();
                out.push_back(e);
            }
        }
        for (auto& [ymd, r] : recs) {
            if (r.state != OccState::Entered || !r.autoEntered || r.seen) continue;
            auto t = l.transaction(r.txnId);
            if (!t) continue;
            DueEntry e;
            e.scheduleId = s.id;
            e.name = name;
            if (auto o = occurrenceByNominal(s.rec, r.nominal)) e.occ = *o;
            e.date = t->date;
            e.amount = t->amountFor(s.accountId);
            e.estimated = s.estimated;
            e.entered = true;
            e.txnId = r.txnId;
            e.daysLate = today.toDays() - t->date.toDays();
            out.push_back(e);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const DueEntry& a, const DueEntry& b) {
        if (a.entered != b.entered) return !a.entered;
        if (a.date != b.date) return a.date < b.date;
        return a.name < b.name;
    });
    return out;
}

int dueCount(const Ledger& l, Date today) {
    int n = 0;
    for (auto& e : dueEntries(l, today))
        if (!e.entered) ++n;
    return n;
}

std::vector<ForecastItem> forecast(const Ledger& l, Date today, Date to) {
    std::vector<ForecastItem> out;
    for (auto& s : listSchedules(l)) {
        if (s.paused) continue;
        for (auto& p : pendingOccurrences(l, s, to)) {
            ForecastItem f;
            f.scheduleId = s.id;
            f.occ = p.occ;
            f.date = p.date;
            f.amount = p.amount;
            f.overdue = p.date < today;
            try {
                Transaction t = buildOccurrenceTxn(l, s, p.occ, p.date);
                for (auto& sp : t.splits) {
                    auto* a = l.account(sp.accountId);
                    if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) f.effects[sp.accountId] += sp.amount;
                }
            } catch (const std::exception&) {
                continue;
            }
            out.push_back(f);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const ForecastItem& a, const ForecastItem& b) { return a.date < b.date; });
    return out;
}

Schedule scheduleFromTransaction(const Ledger& l, const Transaction& t, Id accountId) {
    Schedule s;
    s.name = t.payee.empty() ? std::string("Recurring transaction") : t.payee;
    s.payee = t.payee;
    s.memo = t.memo;
    s.accountId = accountId;
    for (auto& sp : t.splits) s.splits.push_back({sp.accountId, sp.amount, sp.memo});
    s.rec = recurrenceFrom(Freq::Monthly, t.date);
    // Guess the rhythm from this payee's history in the account.
    std::vector<std::pair<Date, Money>> hist;
    if (!t.payee.empty()) {
        auto st = l.db().prepare(
            "SELECT t.date, SUM(s.amount) FROM transactions t JOIN payees p ON p.id=t.payee_id JOIN splits s ON s.txn_id=t.id "
            "WHERE p.name=? COLLATE NOCASE AND s.account_id=? AND t.date<=? GROUP BY t.id ORDER BY t.date");
        st.bind(1, t.payee).bind(2, accountId).bind(3, t.date.ymd);
        while (st.step()) hist.push_back({Date(st.i32(0)), Money(st.i64(1))});
    }
    if (hist.size() >= 3) {
        std::vector<int> gaps;
        for (size_t i = hist.size() > 7 ? hist.size() - 7 : 1; i < hist.size(); ++i)
            gaps.push_back(hist[i].first.toDays() - hist[i - 1].first.toDays());
        std::sort(gaps.begin(), gaps.end());
        int g = gaps[gaps.size() / 2];
        bool lateDays = false, midDays = false;
        for (auto& [d, m] : hist) {
            if (d.day() >= 27) lateDays = true;
            if (d.day() >= 12 && d.day() <= 16) midDays = true;
        }
        if (g >= 5 && g <= 9) s.rec = recurrenceFrom(Freq::Weekly, t.date);
        else if (g >= 10 && g <= 17 && lateDays && midDays) {
            s.rec = recurrenceFrom(Freq::SemiMonthly, t.date);
            s.rec.day1 = 15;
            s.rec.day2 = kLastDay;
            s.rec.adjust = WeekendAdjust::Before;
        } else if (g >= 12 && g <= 16) {
            s.rec = recurrenceFrom(Freq::Weekly, t.date);
            s.rec.interval = 2;
        } else if (g >= 80 && g <= 100) {
            s.rec.interval = 3;
        } else if (g >= 170 && g <= 200) {
            s.rec.interval = 6;
        } else if (g >= 330 && g <= 400) {
            s.rec = recurrenceFrom(Freq::Yearly, t.date);
        }
        // amounts that move around are an estimate
        Money lo = hist.back().second, hi = lo;
        for (size_t i = hist.size() > 4 ? hist.size() - 4 : 0; i < hist.size(); ++i) {
            lo = std::min(lo, hist[i].second);
            hi = std::max(hi, hist[i].second);
        }
        s.estimated = (hi - lo).cents * 50 > lo.abs().cents;  // more than 2% apart
    }
    return s;
}

Schedule makeLoanSchedule(const Ledger& l, const LoanSpec& spec) {
    (void)l;
    Schedule s;
    s.name = spec.name.empty() ? std::string("Loan payment") : spec.name;
    s.payee = spec.payee.empty() ? s.name : spec.payee;
    s.accountId = spec.fromAccount;
    s.loan = spec.terms;
    if (s.loan.payment.isZero()) s.loan.payment = loanPayment(s.loan.principal, s.loan.aprE4, s.loan.months);
    if (s.loan.months <= 0) s.loan.months = loanMonthsForPayment(s.loan.principal, s.loan.aprE4, s.loan.payment);
    s.rec = recurrenceFrom(Freq::Monthly, spec.firstPayment);
    auto rows = amortize(s.loan);
    s.rec.endMode = EndMode::AfterCount;
    s.rec.endCount = static_cast<int>(rows.size());
    s.mode = spec.mode;
    s.remindDays = spec.remindDays;
    if (!rows.empty()) {
        auto& r = rows.front();
        s.splits.push_back({s.accountId, -(r.payment + r.escrow), ""});
        s.splits.push_back({s.loan.liabilityId, r.principal, "Principal"});
        s.splits.push_back({s.loan.interestId, r.interest, "Interest"});
        if (!r.escrow.isZero() && s.loan.escrowId != kNoId) s.splits.push_back({s.loan.escrowId, r.escrow, "Escrow"});
    }
    return s;
}

}  // namespace tf
