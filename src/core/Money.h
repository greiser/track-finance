// Integer-cents money type. All amounts in ledger_core are Money; never use double for money.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace tf {

struct Money {
    int64_t cents = 0;

    // The largest amount (either sign) one entry may hold: 900 trillion. parse() refuses more, and a
    // book holding more, or amounts whose sizes add up to more than half the int64 range, is not
    // opened (checkBookValues): sums of a book's amounts cannot overflow.
    static constexpr int64_t kMaxCents = 90'000'000'000'000'000LL;

    constexpr Money() = default;
    constexpr explicit Money(int64_t c) : cents(c) {}
    static constexpr Money fromCents(int64_t c) { return Money(c); }
    static constexpr Money zero() { return Money(0); }

    // Parses "1234.5", "-1,234.56", "$12", "(12.00)" (parentheses = negative), " +3.00 ".
    // Returns nullopt on garbage, and beyond +-kMaxCents. Rounds half away from zero past 2 decimals.
    static std::optional<Money> parse(std::string_view s);

    constexpr bool isZero() const { return cents == 0; }
    constexpr bool isNegative() const { return cents < 0; }
    // INT64_MIN has no positive: saturates to INT64_MAX instead of overflowing (a crafted book can hold it)
    constexpr Money abs() const { return Money(cents >= 0 ? cents : cents == INT64_MIN ? INT64_MAX : -cents); }

    constexpr Money operator-() const { return Money(-cents); }
    constexpr Money operator+(Money o) const { return Money(cents + o.cents); }
    constexpr Money operator-(Money o) const { return Money(cents - o.cents); }
    constexpr Money& operator+=(Money o) { cents += o.cents; return *this; }
    constexpr Money& operator-=(Money o) { cents -= o.cents; return *this; }
    constexpr auto operator<=>(const Money&) const = default;

    double toDouble() const { return static_cast<double>(cents) / 100.0; }  // charts only

    // "1234.56" / "-1234.56": machine format (no separators), round-trips through parse().
    std::string toPlain() const;
    // "1,234.56" / "-1,234.56" with thousands separators; withSymbol -> "$1,234.56" / "-$1,234.56".
    std::string format(bool withSymbol = false) const;
};

// `part` as a share of `whole`, for split lines: "60%", "33.3%" (tenths only when not whole),
// "<0.1%" for a sliver, negative for a line against the others ("-10%"). Empty when whole is zero.
std::string formatShare(Money part, Money whole);

}  // namespace tf
