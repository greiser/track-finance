#include "ImportLimits.h"

#include <cctype>
#include <fstream>
#include <stdexcept>

#include "Invest.h"

namespace tf {

static_assert(kMaxImportQty == 1'000'000'000LL * kQtyScale && kMaxImportPrice == 10'000'000LL * kPriceScale,
              "import bounds are in Invest.h's fixed-point scales");

namespace {

std::string withCommas(size_t n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
    return s;
}

// A number this app can't hold but that is plainly a number ("99999999999999999999"): too large,
// not unreadable. Signs, currency, grouping and one decimal point are allowed; an exponent is not.
bool plainDigits(std::string_view s) {
    bool digit = false, dot = false;
    for (char c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isdigit(u)) digit = true;
        else if (c == '.') {
            if (dot) return false;
            dot = true;
        } else if (!(c == ',' || c == '$' || c == '-' || c == '+' || c == '(' || c == ')' || std::isspace(u))) {
            return false;
        }
    }
    return digit;
}

bool blank(std::string_view s) {
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) return false;
    return true;
}

ImportFixed fixed(std::string_view text, int64_t max) {
    ImportFixed r;
    if (blank(text)) return r;
    auto v = parseQty(std::string(text));  // shares and prices share one reader
    if (!v) {
        r.status = plainDigits(text) ? ImportValue::TooLarge : ImportValue::Unreadable;
        return r;
    }
    if (*v > max || *v < -max) {
        r.status = ImportValue::TooLarge;
        return r;
    }
    r.status = ImportValue::Ok;
    r.value = *v;
    return r;
}

}  // namespace

std::string readImportFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("Cannot open the file.");
    auto size = static_cast<std::streamoff>(f.tellg());
    if (size < 0) throw std::runtime_error("Cannot read the file.");
    if (static_cast<uint64_t>(size) > kMaxImportBytes)
        throw std::runtime_error("This file is " + std::to_string(static_cast<uint64_t>(size) >> 20) +
                                 " MB. Bank, card and brokerage files are far smaller; files over " +
                                 std::to_string(kMaxImportBytes >> 20) + " MB are not imported.");
    std::string bytes(static_cast<size_t>(size), '\0');
    f.seekg(0);
    if (size > 0 && !f.read(bytes.data(), size)) throw std::runtime_error("Cannot read the file.");
    return bytes;
}

void checkImportItemCount(size_t n) {
    if (n > kMaxImportItems)
        throw std::runtime_error("This file holds more than " + withCommas(kMaxImportItems) +
                                 " transactions, more than any statement or export. It is not imported.");
}

void checkImportRecordCount(size_t n) {
    if (n > kMaxImportRecords)
        throw std::runtime_error("This file holds more than " + withCommas(kMaxImportRecords) +
                                 " records, more than any statement or export. It is not imported.");
}

void checkImportLine(size_t bytes, size_t lineNo) {
    if (bytes <= kMaxImportLineBytes) return;
    throw std::runtime_error((lineNo ? "Line " + withCommas(lineNo) + " of this file" : std::string("A value in this file")) +
                             " is longer than " + std::to_string(kMaxImportLineBytes >> 10) +
                             " KB, longer than anything a statement or export holds. The file is not imported.");
}

void checkImportElements(std::string_view text) {
    size_t n = 0;
    for (char c : text) n += c == '<';
    checkImportCount(n, kMaxImportElements, "elements");
}

void checkImportCount(size_t n, size_t max, const char* what) {
    if (n > max)
        throw std::runtime_error("This file names more than " + withCommas(max) + " " + what +
                                 ", more than any statement or export. It is not imported.");
}

bool importableCents(Money m) { return m.cents >= -kMaxImportCents && m.cents <= kMaxImportCents; }

ImportAmount importAmount(std::string_view text, const std::optional<Money>& parsed) {
    ImportAmount r;
    if (blank(text)) return r;
    if (!parsed) {
        r.status = plainDigits(text) ? ImportValue::TooLarge : ImportValue::Unreadable;
        return r;
    }
    if (!importableCents(*parsed)) {
        r.status = ImportValue::TooLarge;
        return r;
    }
    r.status = ImportValue::Ok;
    r.value = *parsed;
    return r;
}

ImportAmount importAmount(std::string_view text) { return importAmount(text, blank(text) ? std::nullopt : Money::parse(text)); }

ImportFixed importQty(std::string_view text) { return fixed(text, kMaxImportQty); }
ImportFixed importPrice(std::string_view text) { return fixed(text, kMaxImportPrice); }

void ImportSkips::add(const std::string& reason, size_t n) {
    if (n == 0) return;
    for (auto& [r, c] : counts_)
        if (r == reason) {
            c += n;
            return;
        }
    counts_.emplace_back(reason, n);
}

void ImportSkips::amount(ImportValue v) {
    if (v == ImportValue::TooLarge) add("the amount is too large");
    else if (v == ImportValue::Unreadable) add("the amount can't be read");
    else if (v == ImportValue::Missing) add("it has no amount");
}

size_t ImportSkips::total() const {
    size_t n = 0;
    for (auto& [r, c] : counts_) n += c;
    return n;
}

std::vector<std::string> ImportSkips::notes(const char* noun) const {
    std::vector<std::string> out;
    for (auto& [r, c] : counts_)
        out.push_back("Skipped " + withCommas(c) + " " + noun + (c == 1 ? "" : "s") + ": " + r + ".");
    return out;
}

}  // namespace tf
