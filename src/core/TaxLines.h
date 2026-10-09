// US federal tax line items a category can be mapped to (Quicken's "Tax line item" list):
// the form, the line on it, a short title and a plain-language description of what belongs
// there. A category maps to at most one line; tax summaries total every mapped category by line,
// in form order, so the result can be copied straight onto the return.
//
// Codes are stable identifiers stored in the book ("SchA:1", "W2:2", ...). Never renumber one;
// add new lines with new codes.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace tf {

enum class TaxSide { Income, Expense };

struct TaxLine {
    std::string_view code;       // "SchC:8"
    std::string_view form;       // "Schedule C"
    std::string_view formShort;  // "Sch C"
    std::string_view line;       // "8"  (a W-2 box is "Box 2")
    std::string_view title;      // "Advertising"
    std::string_view help;       // what belongs on the line
    TaxSide side;
};

// Every line, in form order (W-2, 1040, Schedule 1, A, B, C, D, E, others).
const std::vector<TaxLine>& taxLines();
// Lines that fit a category of the given side (income lines for income categories, ...).
std::vector<const TaxLine*> taxLinesFor(TaxSide side);
// nullptr when the code is empty or unknown.
const TaxLine* findTaxLine(std::string_view code);
// Position in taxLines() (sort key), or a large number for an unknown code.
int taxLineOrder(std::string_view code);
// "Schedule C, line 8: Advertising" / "W-2, Box 2: Federal income tax withheld"
std::string taxLineLabel(const TaxLine& t);
// "Sch C 8 · Advertising" (UTF-8), for narrow columns.
std::string taxLineShort(const TaxLine& t);

}  // namespace tf
