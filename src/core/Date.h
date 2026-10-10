// Calendar date stored as yyyymmdd integer (sortable, human-readable in SQLite).
#pragma once
#include <array>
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
    // The local calendar date now (not UTC: at 9 PM in New York it is still today, not tomorrow).
    static Date today();
    // The local calendar date of a unix time (seconds since the epoch, as std::time returns).
    static Date localDateOf(long long unixSeconds);

    constexpr int year() const { return ymd / 10000; }
    constexpr int month() const { return (ymd / 100) % 100; }
    constexpr int day() const { return ymd % 100; }
    constexpr bool valid() const { return ymd != 0; }
    // A real calendar date in 1900..2200 (dates from files and books are checked with this).
    bool plausible() const { return year() >= 1900 && year() <= 2200 && month() >= 1 && month() <= 12 && day() >= 1 && day() <= daysInMonth(year(), month()); }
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
    int weekday() const;  // 0 = Sunday ... 6 = Saturday
    // The 6 x 7 days a Sunday-first month calendar shows for (y, m): from the Sunday on or before
    // the 1st, so the month's days are framed by the end of the previous and start of the next.
    static std::array<Date, 42> monthGrid(int y, int m);

    std::string iso() const;          // 2026-01-31
    std::string us() const;           // 01/31/2026
    // Accepts ISO "2026-01-31", "20260131", US "1/31/2026", "01/31/26", Quicken "1/31'26", "1/31' 6".
    static std::optional<Date> parse(std::string_view s);

    constexpr auto operator<=>(const Date&) const = default;
};

// Quicken-style shortcut keys typed in a date box: '+' or '=' next day, '-' or '_' previous day,
// 't' or 'T' today. `text` is the box's text and `partialSelection` says only part of it is
// selected (the key then replaces that part, as typing). Returns the new date, or nullopt when the
// key should be typed as a character: +/- only act on a box that already holds a complete date, so
// '-' typed as a separator ("9-30-2026", "2026-09-30") still types, as does anything over a partial
// selection.
std::optional<Date> dateShortcut(std::string_view text, bool partialSelection, char32_t key, Date today);

// Month key helpers (yyyymm)
inline int monthKeyAdd(int key, int n) {
    int y = key / 100, m = key % 100 - 1 + n;
    y += m >= 0 ? m / 12 : -((11 - m) / 12);
    m = ((m % 12) + 12) % 12;
    return y * 100 + m + 1;
}
std::string monthKeyLabel(int key, bool longForm = false);  // "Sep 2026" / "September 2026"

}  // namespace tf
