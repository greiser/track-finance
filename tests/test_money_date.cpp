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
