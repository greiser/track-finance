#include <catch2/catch_test_macros.hpp>

#include <filesystem>

#include "AccountOps.h"
#include "CategoryOps.h"
#include "Commands.h"
#include "Fixture.h"
#include "Schedule.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

std::vector<int> dates(const std::vector<Occurrence>& v) {
    std::vector<int> out;
    for (auto& o : v) out.push_back(o.date.ymd);
    return out;
}

Recurrence monthly(int startYmd, int day) {
    Recurrence r = recurrenceFrom(Freq::Monthly, Date(startYmd));
    r.day1 = day;
    return r;
}

Money sumAll(const Ledger& l) {
    auto st = l.db().prepare("SELECT COALESCE(SUM(amount),0) FROM splits");
    st.step();
    return Money(st.i64(0));
}

// Every transaction's splits add up to zero.
bool allBalanced(const Ledger& l) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM (SELECT txn_id, SUM(amount) s FROM splits GROUP BY txn_id HAVING s <> 0)");
    st.step();
    return st.i32(0) == 0;
}

std::unique_ptr<Ledger> fixture() {
    auto p = std::filesystem::temp_directory_path() / "tf_sched_fixture.tfdb";
    std::error_code ec;
    for (auto ext : {"", "-wal", "-shm"}) std::filesystem::remove(p.string() + ext, ec);
    buildFixture(p.string(), kData);
    auto l = std::make_unique<Ledger>(":memory:");
    Db src(p.string());
    l->db().restoreFrom(src);
    l->upgradeAndReload();
    return l;
}

}  // namespace

// ---------------------------------------------------------------- recurrence

TEST_CASE("Monthly on the 31st clamps to each month's last day") {
    auto v = firstOccurrences(monthly(20260131, 31), 5);
    CHECK(dates(v) == std::vector<int>{20260131, 20260228, 20260331, 20260430, 20260531});
    // the last day, in a leap year
    auto w = firstOccurrences(monthly(20280131, kLastDay), 3);
    CHECK(dates(w) == std::vector<int>{20280131, 20280229, 20280331});
    CHECK(describeRule(monthly(20280131, kLastDay)) == "Monthly on the last day");
}

TEST_CASE("Monthly starts at the first matching day on or after the start") {
    auto v = firstOccurrences(monthly(20260915, 1), 3);
    CHECK(dates(v) == std::vector<int>{20261001, 20261101, 20261201});
    Recurrence q = monthly(20260115, 15);
    q.interval = 3;
    CHECK(dates(firstOccurrences(q, 4)) == std::vector<int>{20260115, 20260415, 20260715, 20261015});
    CHECK(describeRule(q) == "Every 3 months on the 15th");
}

TEST_CASE("Yearly on February 29 falls on the 28th in common years") {
    Recurrence r = recurrenceFrom(Freq::Yearly, Date(20240229));
    CHECK(r.month == 2);
    CHECK(r.day1 == 29);
    CHECK(dates(firstOccurrences(r, 5)) == std::vector<int>{20240229, 20250228, 20260228, 20270228, 20280229});
    CHECK(describeRule(r) == "Yearly on February 29");
}

TEST_CASE("Semi-monthly on the 15th and last day") {
    Recurrence r = recurrenceFrom(Freq::SemiMonthly, Date(20260915));
    CHECK(r.day1 == 15);
    CHECK(r.day2 == kLastDay);
    CHECK(dates(firstOccurrences(r, 12)) == std::vector<int>{20260915, 20260930, 20261015, 20261031, 20261115, 20261130,
                                                             20261215, 20261231, 20270115, 20270131, 20270215, 20270228});
    CHECK(describeRule(r) == "Twice a month on the 15th and last day");
    // 1st and 15th, from a start mid-month: the 1st is skipped that month
    Recurrence a = recurrenceFrom(Freq::SemiMonthly, Date(20260901));
    a.start = Date(20260910);
    CHECK(dates(firstOccurrences(a, 3)) == std::vector<int>{20260915, 20261001, 20261015});
    // 30th and last day collapse to one date in February
    Recurrence b = recurrenceFrom(Freq::SemiMonthly, Date(20270201));
    b.day1 = 14;
    b.day2 = 30;
    CHECK(dates(firstOccurrences(b, 4)) == std::vector<int>{20270214, 20270228, 20270314, 20270330});
}

TEST_CASE("Weekend and holiday adjustment") {
    CHECK(adjustDate(Date(20260815), WeekendAdjust::Before) == Date(20260814));  // Saturday
    CHECK(adjustDate(Date(20260815), WeekendAdjust::After) == Date(20260817));
    CHECK(adjustDate(Date(20260815), WeekendAdjust::None) == Date(20260815));
    CHECK(isBankHoliday(Date(20260907)));   // Labor Day
    CHECK(isBankHoliday(Date(20261126)));   // Thanksgiving
    CHECK(isBankHoliday(Date(20261225)));   // Christmas (Friday)
    CHECK(isBankHoliday(Date(20270705)));   // July 4 2027 is a Sunday: observed Monday
    CHECK_FALSE(isBankHoliday(Date(20260703)));  // July 4 2026 is a Saturday: not moved to Friday
    CHECK(adjustDate(Date(20261225), WeekendAdjust::After) == Date(20261228));
    CHECK(adjustDate(Date(20260907), WeekendAdjust::Before) == Date(20260904));
    // the fixture paycheck: 15th and last, moved to the Friday before a weekend
    Recurrence r = recurrenceFrom(Freq::SemiMonthly, Date(20260115));
    r.adjust = WeekendAdjust::Before;
    auto v = occurrencesBetween(r, Date(20260101), Date(20260630));
    CHECK(dates(v) == std::vector<int>{20260115, 20260130, 20260213, 20260227, 20260313, 20260331, 20260415, 20260430,
                                       20260515, 20260529, 20260615, 20260630});
    CHECK(v[1].nominal == Date(20260131));  // occurrences keep their nominal date
}

TEST_CASE("Nth weekday of the month") {
    Recurrence r = recurrenceFrom(Freq::MonthlyNth, Date(20261001));
    r.nth = 2;
    r.weekday = 2;  // Tuesday
    CHECK(dates(firstOccurrences(r, 3)) == std::vector<int>{20261013, 20261110, 20261208});
    CHECK(describeRule(r) == "Monthly on the second Tuesday");
    r.nth = 5;
    r.weekday = 5;  // last Friday
    CHECK(dates(firstOccurrences(r, 3)) == std::vector<int>{20261030, 20261127, 20261225});
    r.adjust = WeekendAdjust::Before;  // Christmas: the business day before
    CHECK(firstOccurrences(r, 3)[2].date == Date(20261224));
    CHECK(recurrenceFrom(Freq::MonthlyNth, Date(20260929)).nth == 5);  // 29th = last week
}

TEST_CASE("Weekly, every N weeks, daily and once") {
    Recurrence w = recurrenceFrom(Freq::Weekly, Date(20260930));
    w.weekday = 5;
    w.interval = 2;
    CHECK(dates(firstOccurrences(w, 3)) == std::vector<int>{20261002, 20261016, 20261030});
    CHECK(describeRule(w) == "Every 2 weeks on Friday");
    Recurrence d = recurrenceFrom(Freq::Daily, Date(20261230));
    d.interval = 3;
    CHECK(dates(firstOccurrences(d, 3)) == std::vector<int>{20261230, 20270102, 20270105});
    Recurrence o = recurrenceFrom(Freq::Once, Date(20261005));
    CHECK(dates(firstOccurrences(o, 5)) == std::vector<int>{20261005});
    CHECK(occurrenceCount(o) == 1);
}

TEST_CASE("End conditions: a count or a last date") {
    Recurrence r = monthly(20260820, 20);
    r.endMode = EndMode::AfterCount;
    r.endCount = 3;
    CHECK(dates(firstOccurrences(r, 10)) == std::vector<int>{20260820, 20260920, 20261020});
    CHECK(occurrenceCount(r) == 3);
    CHECK(describeRuleFull(r) == "Monthly on the 20th, 3 times");
    Recurrence e = monthly(20260115, 15);
    e.endMode = EndMode::OnDate;
    e.endDate = Date(20260415);
    CHECK(occurrenceCount(e) == 4);
    e.endDate = Date(20260414);
    CHECK(occurrenceCount(e) == 3);
    CHECK(occurrenceCount(monthly(20260115, 15)) == -1);
    e.endDate = Date(20250101);
    CHECK_FALSE(validateRule(e).empty());
}

// ---------------------------------------------------------------- loans

TEST_CASE("Amortization: 20,000.00 at 6% for 60 months") {
    CHECK(loanPayment(Money(2000000), 60000, 60) == Money(38666));
    LoanTerms t;
    t.principal = Money(2000000);
    t.aprE4 = 60000;
    t.months = 60;
    auto rows = amortize(t);
    REQUIRE(rows.size() == 60);
    CHECK(rows[0].payment == Money(38666));
    CHECK(rows[0].interest == Money(10000));
    CHECK(rows[0].principal == Money(28666));
    CHECK(rows[0].balance == Money(1971334));
    CHECK(rows[1].interest == Money(9857));
    CHECK(rows[1].principal == Money(28809));
    Money principal, interest;
    for (auto& r : rows) {
        principal += r.principal;
        interest += r.interest;
        CHECK(r.payment == r.principal + r.interest);
    }
    CHECK(principal == Money(2000000));     // paid off exactly
    CHECK(rows.back().balance.isZero());
    for (size_t i = 0; i + 1 < rows.size(); ++i) CHECK(rows[i].payment == Money(38666));
    // the final payment takes up the rounding
    CHECK(rows.back().payment == rows.back().principal + rows.back().interest);
    CHECK(rows.back().payment.cents >= 38600);
    CHECK(rows.back().payment.cents <= 38700);
    CHECK(interest == Money(38666 * 59) + rows.back().payment - Money(2000000));
}

TEST_CASE("Amortization: payment given, zero rate, interest rounding") {
    CHECK(loanInterest(Money(1971334), 60000) == Money(9857));  // 98.5667 rounds up
    CHECK(loanInterest(Money(100), 60000) == Money(1));         // 0.5 cent rounds half up
    CHECK(loanInterest(Money(99), 60000) == Money(0));
    LoanTerms t;
    t.principal = Money(2000000);
    t.aprE4 = 60000;
    t.payment = Money(50000);
    int n = loanMonthsForPayment(t.principal, t.aprE4, t.payment);
    CHECK(n == 45);
    auto rows = amortize(t);
    CHECK(static_cast<int>(rows.size()) == n);
    CHECK(rows.back().balance.isZero());
    CHECK(rows.back().payment <= Money(50000));
    CHECK(loanMonthsForPayment(t.principal, t.aprE4, Money(10000)) == 0);  // never pays the interest
    LoanTerms z;
    z.principal = Money(120000);
    z.months = 12;
    auto zr = amortize(z);
    REQUIRE(zr.size() == 12);
    CHECK(zr[0].payment == Money(10000));
    CHECK(zr[0].interest.isZero());
    CHECK(parseRate("6") == 60000);
    CHECK(parseRate("5.875%") == 58750);
    CHECK(parseRate(" 6.5 % ") == 65000);
    CHECK_FALSE(parseRate("abc").has_value());
    CHECK_FALSE(parseRate("101").has_value());
    CHECK(formatRate(60000) == "6%");
    CHECK(formatRate(58750) == "5.875%");
}

// ---------------------------------------------------------------- the tester's scenario

namespace {
struct Book {
    Ledger l{":memory:"};
    Id chk = kNoId, loan = kNoId, rentCat = kNoId, salary = kNoId, subs = kNoId, interest = kNoId;
    Id rent = kNoId, pay = kNoId, netflix = kNoId, car = kNoId;
    Book() {
        NewAccountSpec c;
        c.name = "Checking";
        c.openingBalance = Money(500000);
        c.openingDate = Date(20260901);
        chk = createAccount(l, c);
        NewAccountSpec ln;
        ln.name = "Car Loan";
        ln.type = AccountType::Liability;
        ln.kind = AccountKind::Loan;
        loan = createAccount(l, ln);
        rentCat = ensureCategoryPath(l, AccountType::Expense, "Rent");
        salary = ensureCategoryPath(l, AccountType::Income, "Salary");
        subs = ensureCategoryPath(l, AccountType::Expense, "Subscriptions");
        interest = ensureCategoryPath(l, AccountType::Expense, "Loan Interest");

        Schedule r;
        r.name = r.payee = "Rent";
        setSimpleTemplate(r, chk, rentCat, Money(-150000));
        r.rec = recurrenceFrom(Freq::Monthly, Date(20260901));
        r.mode = ScheduleMode::Auto;
        r.remindDays = 0;
        rent = insertSchedule(l, r);

        Schedule p;
        p.name = p.payee = "Paycheck";
        setSimpleTemplate(p, chk, salary, Money(200000));
        p.rec = recurrenceFrom(Freq::SemiMonthly, Date(20260915));
        pay = insertSchedule(l, p);

        Schedule n;
        n.name = n.payee = "Netflix";
        setSimpleTemplate(n, chk, subs, Money(-1549));
        n.rec = recurrenceFrom(Freq::Monthly, Date(20260820));
        n.rec.endMode = EndMode::AfterCount;
        n.rec.endCount = 3;
        netflix = insertSchedule(l, n);

        LoanSpec ls;
        ls.name = "Car loan";
        ls.fromAccount = chk;
        ls.firstPayment = Date(20261005);
        ls.terms.principal = Money(2000000);
        ls.terms.aprE4 = 60000;
        ls.terms.months = 60;
        ls.terms.liabilityId = loan;
        ls.terms.interestId = interest;
        car = insertSchedule(l, makeLoanSchedule(l, ls));
    }
};
}  // namespace

TEST_CASE("Tester scenario: due list on 10/09/2026, entering, skipping, editing the amount") {
    Book b;
    auto& l = b.l;
    const Date today(20261009);
    auto car = *getSchedule(l, b.car);
    CHECK(car.amount() == Money(-38666));
    CHECK(car.rec.endCount == 60);
    CHECK(describeRule(car.rec) == "Monthly on the 5th");

    // auto-entry on open: rent 09/01 and 10/01
    CHECK(runAutoEntries(l, today) == 2);
    CHECK(runAutoEntries(l, today) == 0);  // idempotent
    auto due = dueEntries(l, today);
    std::vector<std::pair<std::string, int>> got;
    for (auto& e : due) got.push_back({e.name + (e.entered ? " (entered)" : ""), e.date.ymd});
    CHECK(got == std::vector<std::pair<std::string, int>>{{"Netflix", 20260820}, {"Paycheck", 20260915}, {"Netflix", 20260920},
                                                           {"Paycheck", 20260930}, {"Car loan", 20261005},
                                                           {"Rent (entered)", 20260901}, {"Rent (entered)", 20261001}});
    CHECK(dueCount(l, today) == 5);
    markAutoEntriesSeen(l);
    CHECK(dueEntries(l, today).size() == 5);

    // enter the paychecks (one at 2,050.00), skip one Netflix, enter the other and the loan
    enterOccurrence(l, b.pay, Date(20260915), Date(20260915), Money(205000), false, today);
    enterOccurrence(l, b.pay, Date(20260930), Date(20260930), std::nullopt, false, today);
    skipOccurrence(l, b.netflix, Date(20260820), today);
    enterOccurrence(l, b.netflix, Date(20260920), Date(20260920), std::nullopt, false, today);
    Id loanTxn = enterOccurrence(l, b.car, Date(20261005), Date(20261005), std::nullopt, false, today);
    CHECK(dueCount(l, today) == 0);

    auto t = *l.transaction(loanTxn);
    CHECK(t.amountFor(b.chk) == Money(-38666));
    CHECK(t.amountFor(b.loan) == Money(28666));
    CHECK(t.amountFor(b.interest) == Money(10000));
    // the second payment's split
    auto next = nextPending(l, *getSchedule(l, b.car));
    REQUIRE(next);
    CHECK(next->date == Date(20261105));
    auto t2 = buildOccurrenceTxn(l, *getSchedule(l, b.car), next->occ, next->date);
    CHECK(t2.amountFor(b.interest) == Money(9857));
    CHECK(t2.amountFor(b.loan) == Money(28809));

    // 5,000.00 - 2 x 1,500.00 + 2,050.00 + 2,000.00 - 15.49 - 386.66
    CHECK(l.balance(b.chk) == Money(564785));
    CHECK(sumAll(l).isZero());
    CHECK(allBalanced(l));
    // every entered occurrence is linked to its transaction
    int linked = 0;
    for (Id sid : {b.rent, b.pay, b.netflix, b.car})
        for (auto& [ymd, r] : occRecords(l, sid))
            if (r.state == OccState::Entered) {
                CHECK(l.transaction(r.txnId).has_value());
                ++linked;
            }
    CHECK(linked == 6);
    // Netflix had 3 occurrences: one skipped, one entered, 10/20 still to come; then it ends
    auto ninfo = scheduleInfo(l, *getSchedule(l, b.netflix), today);
    REQUIRE(ninfo.next);
    CHECK(ninfo.next->date == Date(20261020));
    CHECK(ninfo.status == SchedStatus::Upcoming);
    skipOccurrence(l, b.netflix, Date(20261020), today);
    CHECK(scheduleInfo(l, *getSchedule(l, b.netflix), today).status == SchedStatus::Ended);
}

TEST_CASE("Status: overdue, due (remind window), paid, upcoming, scheduled, paused") {
    Book b;
    auto& l = b.l;
    const Date today(20261009);
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), today).status == SchedStatus::Overdue);
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), today).pendingDue == 2);
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), Date(20260913)).status == SchedStatus::Due);  // 2 days ahead
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), Date(20260911)).status == SchedStatus::Upcoming);  // 4 days ahead
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), Date(20260801)).status == SchedStatus::Scheduled);  // more than 30 days
    enterOccurrence(l, b.pay, Date(20260915), Date(20260915));
    enterOccurrence(l, b.pay, Date(20260930), Date(20260930));
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), Date(20261002)).status == SchedStatus::Paid);
    CHECK(scheduleInfo(l, *getSchedule(l, b.pay), today).status == SchedStatus::Upcoming);
    auto info = scheduleInfo(l, *getSchedule(l, b.car), Date(20260901));
    CHECK(info.status == SchedStatus::Scheduled);
    CHECK(info.daysUntil == 34);
    setSchedulePaused(l, b.car, true);
    CHECK(scheduleInfo(l, *getSchedule(l, b.car), today).status == SchedStatus::Paused);
    // paused schedules leave the due list: 2 Netflix and the 2 rents auto-entry has not run for yet
    CHECK(dueCount(l, today) == 4);
}

TEST_CASE("Postpone moves an occurrence; entering early; amounts stay balanced") {
    Book b;
    auto& l = b.l;
    const Date today(20261009);
    postponeOccurrence(l, b.car, Date(20261005), Date(20261014));
    auto due = dueEntries(l, today);
    for (auto& e : due) CHECK(e.scheduleId != b.car);  // 10/14 is past the 3-day window from 10/09
    due = dueEntries(l, Date(20261011));
    bool found = false;
    for (auto& e : due)
        if (e.scheduleId == b.car) {
            found = true;
            CHECK(e.date == Date(20261014));
            CHECK(e.occ.nominal == Date(20261005));
        }
    CHECK(found);
    // enter the paycheck due 10/15 early, dated today
    auto s = *getSchedule(l, b.pay);
    auto o = occurrenceByNominal(s.rec, Date(20261015));
    REQUIRE(o);
    Id id = enterOccurrence(l, b.pay, o->nominal, today);
    CHECK(l.transaction(id)->date == today);
    // a split template's amount change lands on its largest line
    Schedule sp;
    sp.name = "Split";
    sp.accountId = b.chk;
    sp.splits = {{b.chk, Money(-10000), ""}, {b.rentCat, Money(7000), "a"}, {b.subs, Money(3000), "b"}};
    sp.rec = recurrenceFrom(Freq::Monthly, Date(20261001));
    Id sid = insertSchedule(l, sp);
    auto tx = buildOccurrenceTxn(l, *getSchedule(l, sid), firstOccurrences(sp.rec, 1)[0], Date(20261001), Money(-12500));
    CHECK(tx.imbalance().isZero());
    CHECK(tx.amountFor(b.rentCat) == Money(9500));
    CHECK(tx.amountFor(b.subs) == Money(3000));
    // loan: a bigger payment is extra principal
    auto lt = buildOccurrenceTxn(l, *getSchedule(l, b.car), firstOccurrences(getSchedule(l, b.car)->rec, 1)[0], Date(20261005),
                                 Money(-50000));
    CHECK(lt.imbalance().isZero());
    CHECK(lt.amountFor(b.loan) == Money(28666 + 11334));
    CHECK(lt.amountFor(b.interest) == Money(10000));
}

TEST_CASE("Validation, make recurring, delete with undo") {
    Book b;
    auto& l = b.l;
    Schedule bad;
    bad.payee = "X";
    bad.accountId = b.chk;
    bad.rec = recurrenceFrom(Freq::Monthly, Date(20261001));
    CHECK_FALSE(validateSchedule(l, bad).empty());  // no category
    setSimpleTemplate(bad, b.chk, b.subs, Money());
    CHECK(validateSchedule(l, bad) == "Enter an amount.");
    bad.splits[1].amount = Money(5);
    CHECK_FALSE(validateSchedule(l, bad).empty());  // does not balance
    CHECK_THROWS(insertSchedule(l, bad));

    // make recurring from a register transaction: monthly on its day, linked as the first occurrence
    Transaction t;
    t.date = Date(20260912);
    t.payee = "Comcast";
    t.splits = {{kNoId, kNoId, b.chk, Money(-7999)}, {kNoId, kNoId, b.subs, Money(7999)}};
    Id tid = l.addTransaction(t);
    Schedule s = scheduleFromTransaction(l, *l.transaction(tid), b.chk);
    CHECK(s.amount() == Money(-7999));
    CHECK(s.counterId() == b.subs);
    CHECK(describeRule(s.rec) == "Monthly on the 12th");
    Id sid = insertSchedule(l, s);
    linkOccurrence(l, sid, Date(20260912), tid);
    auto next = nextPending(l, *getSchedule(l, sid));
    REQUIRE(next);
    CHECK(next->date == Date(20261012));

    // delete + undo through the command stack
    CommandStack cmds(l);
    size_t before = listSchedules(l).size();
    cmds.run(makeSnapshot("Delete schedule", [sid](Ledger& x) { deleteSchedule(x, sid); }));
    CHECK(listSchedules(l).size() == before - 1);
    CHECK(l.transaction(tid).has_value());  // its transactions stay
    cmds.undo();
    CHECK(listSchedules(l).size() == before);
    CHECK(occRecords(l, sid).size() == 1);
    cmds.redo();
    CHECK_FALSE(getSchedule(l, sid).has_value());

    // an account used by a schedule cannot be deleted; a category moves with a merge
    CHECK_FALSE(deleteBlocker(l, b.loan).empty());
    Id other = ensureCategoryPath(l, AccountType::Expense, "Streaming");
    mergeCategory(l, b.subs, other);
    CHECK(getSchedule(l, b.netflix)->counterId() == other);
}

TEST_CASE("Forecast and projected balances") {
    Book b;
    auto& l = b.l;
    const Date today(20261009);
    runAutoEntries(l, today);
    auto f = forecast(l, today, today.addDays(30));
    Money chk;
    int overdue = 0;
    for (auto& i : f) {
        chk += i.effects[b.chk];
        if (i.overdue) ++overdue;
    }
    // overdue: paycheck x2, Netflix x2, loan; ahead: paycheck 10/15, 10/31, Netflix 10/20, rent 11/01, loan 11/05
    CHECK(overdue == 5);
    CHECK(f.size() == 10);
    CHECK(chk == Money(200000 * 4 - 1549 * 3 - 38666 * 2 - 150000));
}

TEST_CASE("Older books gain the schedule tables; the fixture's schedules change nothing") {
    {
        Ledger l(":memory:");
        l.db().exec("DROP TABLE schedules; DROP TABLE schedule_splits; DROP TABLE schedule_occ;");
        l.upgradeAndReload();
        CHECK(listSchedules(l).empty());
    }
    auto l = fixture();
    auto& L = *l;
    auto all = listSchedules(L);
    CHECK(all.size() == 17);
    CHECK(L.transactionCount() == 503);
    CHECK(L.balance(L.findAccount("Assets:Checking")->id) == Money(1467128));
    CHECK(L.balance(L.findAccount("Assets:Savings")->id) == Money(2665027));
    CHECK(L.balance(L.findAccount("Liabilities:Credit Card")->id) == Money(-107916));
    const Date today(20260930);
    std::map<std::string, SchedStatus> st;
    for (auto& s : all) st[s.name] = scheduleInfo(L, s, today).status;
    CHECK(st["Amazon Prime"] == SchedStatus::Overdue);
    CHECK(st["Dental cleaning"] == SchedStatus::Overdue);
    CHECK(st["Rent"] == SchedStatus::Due);
    CHECK(st["Paycheck"] == SchedStatus::Paid);
    CHECK(st["Climbing gym"] == SchedStatus::Paused);
    CHECK(st["Electric"] == SchedStatus::Upcoming);
    CHECK(dueCount(L, today) == 3);
    // history is linked, not entered: every past paycheck points at the real transaction
    for (auto& s : all)
        if (s.name == "Paycheck") {
            int entered = 0;
            for (auto& [ymd, r] : occRecords(L, s.id))
                if (r.state == OccState::Entered) ++entered;
            CHECK(entered == 18);
        }
    CHECK(L.meta("register_show_scheduled") == "0");
}

TEST_CASE("Make recurring: the source transaction stands for the occurrence on its date") {
    // a gym payment on Thu 10/08/2026, made monthly on the 8th starting that day
    Recurrence r = monthly(20261008, 8);
    auto o = occurrenceForTxnDate(r, Date(20261008));
    REQUIRE(o.has_value());
    CHECK(o->nominal.ymd == 20261008);
    CHECK(o->index == 0);
    // a start date moved back a month: the transaction is the second occurrence, not the first
    r = monthly(20260908, 8);
    o = occurrenceForTxnDate(r, Date(20261008));
    REQUIRE(o.has_value());
    CHECK(o->index == 1);
    // a rule with no date on the transaction's day: nothing is linked
    CHECK_FALSE(occurrenceForTxnDate(monthly(20261008, 9), Date(20261008)).has_value());
    CHECK_FALSE(occurrenceForTxnDate(r, Date()).has_value());
    // the adjusted date counts too: the 10th (a Saturday) moved to Fri 10/09
    Recurrence w = monthly(20261010, 10);
    w.adjust = WeekendAdjust::Before;
    o = occurrenceForTxnDate(w, Date(20261009));
    REQUIRE(o.has_value());
    CHECK(o->nominal.ymd == 20261010);
}

TEST_CASE("The due panel opens by itself at most once a day, and not while the user is busy") {
    const Date today(20261009);
    CHECK(dueOpensByItself(Date(), today, true, false));                // never shown
    CHECK(dueOpensByItself(Date(20261008), today, true, false));        // shown yesterday
    CHECK_FALSE(dueOpensByItself(Date(20261009), today, true, false));  // already today
    CHECK_FALSE(dueOpensByItself(Date(), today, false, false));         // nothing due
    CHECK_FALSE(dueOpensByItself(Date(), today, true, true));           // user typing / app in background
}
