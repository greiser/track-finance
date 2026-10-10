// Check printing: the queue of checks to print (transactions whose number is "Print"), amounts in
// words, check numbering (one undoable command), payee addresses, saved printer alignment, and
// the page layouts (standard: three checks to a Letter page; voucher: one check and two stubs
// listing the splits) drawn onto a Canvas, so the preview, the printer and PDF are the same.
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Commands.h"
#include "Ledger.h"
#include "PrintLayout.h"

namespace tf {

// "One thousand two hundred thirty-four and 56/100". Negative amounts use the absolute value.
std::string amountInWords(Money m);
// "**1,234.56"
std::string checkFigures(Money m);

// The largest check the app prints: $1,000,000,000.00. A larger amount is a typo or a crafted
// book; it is refused before anything is printed (the dialog's Validate, and checksPdf).
constexpr int64_t kMaxCheckCents = 100000000000LL;
// Why a check cannot be printed for this amount ("" when it can): zero, negative or over the maximum.
std::string checkAmountProblem(Money amount);

// A number that marks a transaction to be printed ("Print", any case, surrounding spaces ignored).
bool isToPrint(const std::string& num);
constexpr const char* kToPrint = "Print";

struct CheckLine {
    std::string category;  // "Utilities:Water", "Transfer: Savings"
    std::string memo;
    Money amount;          // positive = paid out to it
};

struct CheckItem {
    Id txnId = kNoId;
    Id accountId = kNoId;
    Date date;
    std::string payee, memo, address;
    Money amount;                 // positive, the amount of the check
    std::vector<CheckLine> lines; // what it pays for (voucher stubs)
};

// Payments marked to print in `account`, oldest first. Deposits marked "Print" are left out.
std::vector<CheckItem> checksToPrint(const Ledger& l, Id account);
// Accounts that have checks to print, with the count.
std::vector<std::pair<Id, int>> accountsWithChecksToPrint(const Ledger& l);
// One more than the highest numeric check number used in the account (1001 when none).
int nextCheckNumber(const Ledger& l, Id account);

// Payee mailing address (table payee_info; created with the book, or when an older book opens).
std::string payeeAddress(const Ledger& l, const std::string& payee);
void setPayeeAddress(Ledger& l, const std::string& payee, const std::string& address);

enum class CheckStyle : int { Standard = 0, Voucher = 1 };
const char* checkStyleLabel(CheckStyle s);  // "Standard (3 per page)"

struct CheckSettings {
    CheckStyle style = CheckStyle::Standard;
    int firstPageChecks = 3;   // standard style: checks left on the first sheet (1..3)
    double offsetX = 0;        // inches, + moves the print right
    double offsetY = 0;        // inches, + moves the print down
    bool outline = false;      // also print the check outline (plain paper)
};
// Saved in the book's meta (check_style, check_first_page, check_offset_x / _y in 1/1000 in, check_outline).
CheckSettings loadCheckSettings(const Ledger& l);
void saveCheckSettings(Ledger& l, const CheckSettings& s);

constexpr double kCheckPageW = 612, kCheckPageH = 792;  // US Letter, points
constexpr double kCheckH = 252;                          // 3.5 in

// Which checks go on which page: indices into the item list.
std::vector<std::vector<int>> checkPages(int count, const CheckSettings& s);
// Slot (0..2, from the top) of the k-th check on page `page` (standard style; the remaining checks
// of a partly used first sheet are at the top of the sheet as it is fed).
int checkSlot(int page, int k, const CheckSettings& s);

struct CheckDraw {
    bool stock = false;       // draw a check-stock background (preview only)
    std::string accountName;  // shown on the outline / stock
    std::string bookName;
};
// One page of checks. `numbers`: the check number printed on each item ("" for none).
void drawCheckPage(Canvas& c, const std::vector<const CheckItem*>& items, const std::vector<std::string>& numbers, int page,
                   const CheckSettings& s, const CheckDraw& how);
// The alignment test page: a sample check with every field boxed and a 1/4-inch ruler.
void drawAlignmentPage(Canvas& c, const CheckSettings& s, const CheckDraw& how);
// Whole print run as a PDF.
std::string checksPdf(const std::vector<CheckItem>& items, int firstNumber, const CheckSettings& s, const CheckDraw& how);
std::string alignmentPdf(const CheckSettings& s, const CheckDraw& how);

// Gives the checks their numbers (one undoable step: undo puts "Print" back).
std::unique_ptr<Command> makeNumberChecks(std::vector<std::pair<Id, std::string>> numbers);

}  // namespace tf
