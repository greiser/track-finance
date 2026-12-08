#include <catch2/catch_test_macros.hpp>

#include "Date.h"
#include "Money.h"

using namespace tf;

TEST_CASE("Money parse and format") {
    CHECK(Money::parse("1234.56")->cents == 123456);
    CHECK(Money::parse("-1,234.5")->cents == -123450);
    CHECK(Money::parse("$12")->cents == 1200);
    CHECK(Money::parse("(12.00)")->cents == -1200);
    CHECK(Money::parse(" +3.00 ")->cents == 300);
    CHECK(Money::parse("0.005")->cents == 1);
    CHECK_FALSE(Money::parse("abc").has_value());
    CHECK_FALSE(Money::parse("").has_value());
    CHECK(Money(123456789).format() == "1,234,567.89");
    CHECK(Money(-5).format(true) == "-$0.05");
    CHECK(Money(-123456).toPlain() == "-1234.56");
    CHECK((Money(100) + Money(-250)).cents == -150);
}

TEST_CASE("Split line share of the total") {
    CHECK(formatShare(Money(6000), Money(10000)) == "60%");
    CHECK(formatShare(Money(3333), Money(10000)) == "33.3%");
    CHECK(formatShare(Money(1), Money(3)) == "33.3%");
    CHECK(formatShare(Money(-6000), Money(-10000)) == "60%");   // both on the credit side
    CHECK(formatShare(Money(-1000), Money(10000)) == "-10%");   // a refund line in a payment
    CHECK(formatShare(Money(1), Money(10000000)) == "<0.1%");
    CHECK(formatShare(Money(0), Money(10000)) == "0%");
    CHECK(formatShare(Money(10000), Money(10000)) == "100%");
    CHECK(formatShare(Money(500), Money(0)).empty());
}

TEST_CASE("Date parse and arithmetic") {
    CHECK(Date::parse("01/31/2026")->ymd == 20260131);
    CHECK(Date::parse("2026-02-28")->ymd == 20260228);
    CHECK(Date::parse("1/5'26")->ymd == 20260105);
    CHECK(Date::parse("20260930")->ymd == 20260930);
    CHECK_FALSE(Date::parse("02/30/2026").has_value());
    CHECK(Date(20260131).addMonths(1).ymd == 20260228);
    CHECK(Date(20261231).addDays(1).ymd == 20270101);
    CHECK(Date(20260301).addDays(-1).ymd == 20260228);
    CHECK(Date::fromDays(Date(20260704).toDays()).ymd == 20260704);
    CHECK(monthKeyAdd(202612, 1) == 202701);
    CHECK(monthKeyAdd(202601, -1) == 202512);
    CHECK(monthKeyLabel(202609) == "Sep 2026");
}

TEST_CASE("Date weekday and month grid") {
    CHECK(Date(19700101).weekday() == 4);  // Thursday
    CHECK(Date(20260930).weekday() == 3);  // Wednesday
    CHECK(Date(20261004).weekday() == 0);  // Sunday
    CHECK(Date(19691231).weekday() == 3);  // before the epoch
    CHECK(Date(20260228).weekday() == 6);  // Saturday

    // September 2026 starts on a Tuesday: the grid opens on Sunday Aug 30
    auto g = Date::monthGrid(2026, 9);
    CHECK(g.front().ymd == 20260830);
    CHECK(g[2].ymd == 20260901);
    CHECK(g[31].ymd == 20260930);
    CHECK(g.back().ymd == 20261010);
    for (size_t i = 0; i < g.size(); ++i) CHECK(g[i].weekday() == static_cast<int>(i % 7));

    // a month starting on Sunday starts the grid on its 1st; year boundaries roll over
    CHECK(Date::monthGrid(2026, 2).front().ymd == 20260201);
    CHECK(Date::monthGrid(2027, 1).front().ymd == 20261227);
    CHECK(Date::monthGrid(2026, 12).back().ymd == 20270109);
    // leap February
    auto feb = Date::monthGrid(2028, 2);
    CHECK(feb[2].ymd == 20280201);
    CHECK(feb[30].ymd == 20280229);
    CHECK(feb[31].ymd == 20280301);
}

TEST_CASE("Date box shortcut keys") {
    const Date today(20260930);
    CHECK(dateShortcut("09/30/2026", false, U'+', today)->ymd == 20261001);
    CHECK(dateShortcut("09/30/2026", false, U'=', today)->ymd == 20261001);
    CHECK(dateShortcut("01/01/2026", false, U'-', today)->ymd == 20251231);
    CHECK(dateShortcut("03/01/2028", false, U'_', today)->ymd == 20280229);
    CHECK(dateShortcut("", false, U't', today)->ymd == 20260930);
    CHECK(dateShortcut("12/2", true, U'T', today)->ymd == 20260930);
    // '-' typed as a separator stays a character while the date is incomplete
    CHECK_FALSE(dateShortcut("9", false, U'-', today).has_value());
    CHECK_FALSE(dateShortcut("9-30", false, U'-', today).has_value());
    CHECK_FALSE(dateShortcut("2026", false, U'-', today).has_value());
    CHECK_FALSE(dateShortcut("2026-09", false, U'-', today).has_value());
    // a complete ISO date steps too
    CHECK(dateShortcut("2026-09-30", false, U'-', today)->ymd == 20260929);
    // over a partial selection, typing wins
    CHECK_FALSE(dateShortcut("09/30/2026", true, U'+', today).has_value());
    // other keys type
    CHECK_FALSE(dateShortcut("09/30/2026", false, U'5', today).has_value());
    CHECK_FALSE(dateShortcut("09/30/2026", false, U'/', today).has_value());
}

#include <cstdlib>
#include <ctime>
#include <string>

namespace {
// Sets the process time zone (TZ) for the scope and restores the previous one.
struct ScopedTz {
    std::string old;
    bool had = false;
    explicit ScopedTz(const char* tz) {
        if (const char* o = std::getenv("TZ")) { old = o; had = true; }
        set(tz);
    }
    ~ScopedTz() { set(had ? old.c_str() : ""); }
    static void set(const char* tz) {
#ifdef _WIN32
        _putenv_s("TZ", tz);
        _tzset();
#else
        if (*tz) setenv("TZ", tz, 1); else unsetenv("TZ");
        tzset();
#endif
    }
};
}  // namespace

TEST_CASE("Date::today is the local calendar date, not the UTC one") {
    // 2026-10-10 01:07 UTC is 9:07 PM on 10/09 in New York: still the 9th there.
    const long long evening = 1791594420LL;  // 2026-10-10T01:07:00Z
    {
        ScopedTz tz("EST5EDT");
        CHECK(Date::localDateOf(evening).ymd == 20261009);
        CHECK(Date::localDateOf(evening + 3 * 3600).ymd == 20261010);  // 12:07 AM local: the 10th
    }
    {
        ScopedTz tz("UTC0");
        CHECK(Date::localDateOf(evening).ymd == 20261010);
    }
    {
        ScopedTz tz("JST-9");  // east of UTC: 10:07 AM on the 10th
        CHECK(Date::localDateOf(evening - 2 * 3600).ymd == 20261010);  // 23:07Z on the 9th
    }
    // today() is the local date of now (read twice in case midnight passes between the calls)
    Date a = Date::localDateOf(static_cast<long long>(std::time(nullptr)));
    Date t = Date::today();
    Date b = Date::localDateOf(static_cast<long long>(std::time(nullptr)));
    CHECK((t == a || t == b));
}

TEST_CASE("Money parse: amounts beyond 900 trillion, and a doubled minus, are not numbers") {
    CHECK(Money::parse("900,000,000,000,000.00") == Money(Money::kMaxCents));
    CHECK(Money::parse("-900,000,000,000,000.00") == Money(-Money::kMaxCents));
    CHECK_FALSE(Money::parse("900,000,000,000,000.01"));
    CHECK_FALSE(Money::parse("9999999999999999"));
    CHECK_FALSE(Money::parse("--5"));
    CHECK(Money::parse("$-5.00") == Money(-500));
    CHECK(Money::parse("-$5") == Money(-500));
}
