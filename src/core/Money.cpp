#include "Money.h"

#include <cctype>
#include <cmath>

namespace tf {

std::optional<Money> Money::parse(std::string_view s) {
    // trim
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    bool neg = false;
    if (s.front() == '(' && s.back() == ')') {
        neg = true;
        s = s.substr(1, s.size() - 2);
    }
    if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
        neg = neg != (s.front() == '-');
        s.remove_prefix(1);
    }
    if (!s.empty() && s.front() == '$') {
        s.remove_prefix(1);
        if (!s.empty() && s.front() == '-') {  // "$-5.00" (but "--5" is not a number)
            neg = !neg;
            s.remove_prefix(1);
        }
    }
    int64_t whole = 0;
    int64_t frac = 0;
    int fracDigits = 0;
    bool seenDot = false, anyDigit = false;
    int roundDigit = -1;
    for (char c : s) {
        if (c == ',' && !seenDot) continue;
        if (c == '.' && !seenDot) { seenDot = true; continue; }
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        anyDigit = true;
        int d = c - '0';
        if (!seenDot) {
            whole = whole * 10 + d;
            if (whole > kMaxCents / 100) return std::nullopt;
        } else if (fracDigits < 2) {
            frac = frac * 10 + d;
            ++fracDigits;
        } else if (roundDigit < 0) {
            roundDigit = d;
        }
    }
    if (!anyDigit) return std::nullopt;
    while (fracDigits < 2) { frac *= 10; ++fracDigits; }
    int64_t c = whole * 100 + frac;
    if (roundDigit >= 5) ++c;
    if (c > kMaxCents) return std::nullopt;
    return Money(neg ? -c : c);
}

std::string Money::toPlain() const {
    // the magnitude as unsigned: -INT64_MIN does not exist (a crafted book can hold it)
    uint64_t a = cents < 0 ? 0ULL - static_cast<uint64_t>(cents) : static_cast<uint64_t>(cents);
    std::string out = std::to_string(a / 100);
    uint64_t f = a % 100;
    out += '.';
    out += static_cast<char>('0' + f / 10);
    out += static_cast<char>('0' + f % 10);
    return cents < 0 ? "-" + out : out;
}

std::string Money::format(bool withSymbol) const {
    uint64_t a = cents < 0 ? 0ULL - static_cast<uint64_t>(cents) : static_cast<uint64_t>(cents);
    std::string whole = std::to_string(a / 100);
    std::string grouped;
    int n = static_cast<int>(whole.size());
    for (int i = 0; i < n; ++i) {
        grouped += whole[i];
        int rem = n - i - 1;
        if (rem > 0 && rem % 3 == 0) grouped += ',';
    }
    uint64_t f = a % 100;
    grouped += '.';
    grouped += static_cast<char>('0' + f / 10);
    grouped += static_cast<char>('0' + f % 10);
    std::string out;
    if (cents < 0) out += '-';
    if (withSymbol) out += '$';
    out += grouped;
    return out;
}

std::string formatShare(Money part, Money whole) {
    if (whole.isZero()) return {};
    double tenths = std::round(static_cast<double>(part.cents) / static_cast<double>(whole.cents) * 1000.0);
    if (tenths == 0 && !part.isZero()) return part.isNegative() != whole.isNegative() ? "-<0.1%" : "<0.1%";
    long long t = static_cast<long long>(tenths);
    std::string out = t < 0 ? "-" : "";
    long long a = t < 0 ? -t : t;
    out += std::to_string(a / 10);
    if (a % 10) out += "." + std::to_string(a % 10);
    return out + "%";
}

}  // namespace tf
