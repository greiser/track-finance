#include "Date.h"

#include <cctype>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <vector>

namespace tf {

namespace {
// Howard Hinnant's civil date algorithms.
int daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int>(doe) - 719468;
}
void civilFromDays(int z, int& y, int& m, int& d) {
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int yy = static_cast<int>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    y = yy + (m <= 2);
}
}  // namespace

Date Date::today() { return localDateOf(static_cast<long long>(std::time(nullptr))); }

Date Date::localDateOf(long long unixSeconds) {
    // the local calendar date (not UTC: at 9 PM in New York it is still today, not tomorrow)
    std::time_t t = static_cast<std::time_t>(unixSeconds);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    return fromYMD(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
}

int Date::toDays() const { return daysFromCivil(year(), static_cast<unsigned>(month()), static_cast<unsigned>(day())); }

Date Date::fromDays(int days) {
    int y, m, d;
    civilFromDays(days, y, m, d);
    return fromYMD(y, m, d);
}

int Date::daysInMonth(int y, int m) {
    static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    if (m < 1 || m > 12) return 31;  // not a real month (e.g. a damaged date): never index outside dim
    return dim[m - 1];
}

Date Date::addMonths(int n) const {
    int key = monthKeyAdd(monthKey(), n);
    int y = key / 100, m = key % 100;
    int d = day();
    int dim = daysInMonth(y, m);
    return fromYMD(y, m, d > dim ? dim : d);
}

int Date::weekday() const {
    int d = toDays() % 7;  // 1970-01-01 was a Thursday
    return (d + 4 + 7) % 7;
}

std::array<Date, 42> Date::monthGrid(int y, int m) {
    Date first = fromYMD(y, m, 1);
    int start = first.toDays() - first.weekday();
    std::array<Date, 42> g;
    for (int i = 0; i < 42; ++i) g[static_cast<size_t>(i)] = fromDays(start + i);
    return g;
}

std::optional<Date> dateShortcut(std::string_view text, bool partialSelection, char32_t key, Date today) {
    if (key == U't' || key == U'T') return today;
    bool plus = key == U'+' || key == U'=', minus = key == U'-' || key == U'_';
    if (!plus && !minus) return std::nullopt;
    if (partialSelection) return std::nullopt;
    auto d = Date::parse(text);
    if (!d) return std::nullopt;
    return d->addDays(plus ? 1 : -1);
}

Date Date::lastOfMonth() const { return fromYMD(year(), month(), daysInMonth(year(), month())); }

std::string Date::iso() const {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", year(), month(), day());
    return buf;
}

std::string Date::us() const {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d/%02d/%04d", month(), day(), year());
    return buf;
}

std::optional<Date> Date::parse(std::string_view s) {
    std::vector<int> nums;
    std::vector<int> widths;
    bool apostrophe = false;  // Quicken's 2000s: 1/5'26
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            int v = 0, w = 0;
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
                if (w < 9) v = v * 10 + (s[i] - '0');  // a longer run is no date part (and never overflows)
                ++w;
                ++i;
            }
            if (w > 8) return std::nullopt;
            if (nums.size() == 3) return std::nullopt;  // more numbers than a date has (a file can say anything)
            nums.push_back(v);
            widths.push_back(w);
        } else {
            if (c == '\'') apostrophe = true;
            ++i;
        }
    }
    int y = 0, m = 0, d = 0;
    if (nums.size() == 1 && widths[0] == 8) {
        y = nums[0] / 10000; m = nums[0] / 100 % 100; d = nums[0] % 100;
    } else if (nums.size() == 3) {
        if (widths[0] == 4) {  // ISO
            y = nums[0]; m = nums[1]; d = nums[2];
        } else {  // US m/d/y
            m = nums[0]; d = nums[1]; y = nums[2];
            if (widths[2] <= 2) {
                // Quicken: '  => 2000s; plain 2-digit: pivot at 70
                if (apostrophe) y += 2000;
                else y += (y < 70 ? 2000 : 1900);
            }
        }
    } else {
        return std::nullopt;
    }
    if (m < 1 || m > 12 || d < 1 || y < 1900 || y > 2200 || d > daysInMonth(y, m)) return std::nullopt;
    return fromYMD(y, m, d);
}

std::string monthKeyLabel(int key, bool longForm) {
    static const char* shortN[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char* longN[] = {"January", "February", "March", "April", "May", "June",
                                  "July", "August", "September", "October", "November", "December"};
    int m = key % 100;
    if (m < 1 || m > 12) return "?";
    return std::string(longForm ? longN[m - 1] : shortN[m - 1]) + " " + std::to_string(key / 100);
}

}  // namespace tf
