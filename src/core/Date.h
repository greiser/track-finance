// Calendar date stored as yyyymmdd integer (sortable, human-readable in SQLite).
#pragma once
#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace tf {

struct Date {
    int ymd = 0;  // e.g. 20260131; 0 = invalid/unset

    constexpr Date() = default;
    constexpr explicit Date(int yyyymmdd) : ymd(yyyymmdd) {}
    static Date fromYMD(int y, int m, int d) { return Date(y * 10000 + m * 100 + d); }
    static Date today();

    constexpr int year() const { return ymd / 10000; }
    constexpr int month() const { return (ymd / 100) % 100; }
    constexpr int day() const { return ymd % 100; }
    constexpr bool valid() const { return ymd != 0; }
    // yyyymm month key used by budgets
    constexpr int monthKey() const { return ymd / 100; }

    // Days since 1970-01-01 (proleptic Gregorian) and back.
    int toDays() const;
    static Date fromDays(int days);
    Date addDays(int n) const { return fromDays(toDays() + n); }
    Date addMonths(int n) const;  // clamps the day to month length
    Date firstOfMonth() const { return fromYMD(year(), month(), 1); }
    Date lastOfMonth() const;
    static int daysInMonth(int y, int m);

    std::string iso() const;          // 2026-01-31
    std::string us() const;           // 01/31/2026
    // Accepts ISO "2026-01-31", "20260131", US "1/31/2026", "01/31/26", Quicken "1/31'26", "1/31' 6".
    static std::optional<Date> parse(std::string_view s);

    constexpr auto operator<=>(const Date&) const = default;
};

// Month key helpers (yyyymm)
inline int monthKeyAdd(int key, int n) {
    int y = key / 100, m = key % 100 - 1 + n;
    y += m >= 0 ? m / 12 : -((11 - m) / 12);
    m = ((m % 12) + 12) % 12;
    return y * 100 + m + 1;
}
std::string monthKeyLabel(int key, bool longForm = false);  // "Sep 2026" / "September 2026"

}  // namespace tf
