// Every import path reads a file from outside through one set of limits (ImportLimits.h): crafted
// files with huge amounts, exponent notation, hundreds of thousands of records, megabyte lines or
// tens of thousands of splits are refused with a plain sentence (nothing written) or the item is
// skipped and said, never imported as 0.00, never an overflow, never an unbounded allocation.
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>

#include "CsvImport.h"
#include "Fixture.h"
#include "ImportLimits.h"
#include "InvImport.h"
#include "OfxImport.h"
#include "QifImport.h"

using namespace tf;

namespace {

// A crafted file on disk, removed when the test ends.
struct TempFile {
    std::string path;
    explicit TempFile(const std::string& name, const std::string& bytes)
        : path((std::filesystem::temp_directory_path() / ("tf_limits_" + name)).string()) {
        std::ofstream f(path, std::ios::binary);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

const std::string kHead = "!Account\nNChecking\nTBank\n^\n!Type:Bank\n";

std::string what(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return {};
}

size_t accountCount(const Ledger& l) { return l.accounts().size(); }

double secondsOf(const std::function<void()>& f) {
    auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

// ---------------------------------------------------------------- the shared helpers

TEST_CASE("Import limits: amounts, shares and prices are read once, with the same bounds everywhere") {
    CHECK(importAmount("-1,234.56").ok());
    CHECK(importAmount("-1,234.56").value == Money(-123456));
    CHECK(importAmount("").status == ImportValue::Missing);
    CHECK(importAmount("  ").status == ImportValue::Missing);
    CHECK(importAmount("1E5").status == ImportValue::Unreadable);
    CHECK(importAmount("1e-2").status == ImportValue::Unreadable);
    CHECK(importAmount("12.3.4").status == ImportValue::Unreadable);
    CHECK(importAmount("100000000000.00").ok());  // 100 billion: the largest
    CHECK(importAmount("100000000000.01").status == ImportValue::TooLarge);
    CHECK(importAmount("-99999999999999").status == ImportValue::TooLarge);
    CHECK(importAmount("99999999999999999999999999").status == ImportValue::TooLarge);  // beyond int64: too large, not 0
    CHECK(importQty("1000000000").ok());
    CHECK(importQty("1000000001").status == ImportValue::TooLarge);
    CHECK(importQty("2.5E3").status == ImportValue::Unreadable);
    CHECK(importPrice("10000000").ok());
    CHECK(importPrice("10000000.0001").status == ImportValue::TooLarge);

    ImportSkips s;
    s.amount(ImportValue::Unreadable);
    s.amount(ImportValue::TooLarge);
    s.amount(ImportValue::Unreadable);
    CHECK(s.total() == 3);
    CHECK(s.notes() == std::vector<std::string>{"Skipped 2 transactions: the amount can't be read.",
                                                "Skipped 1 transaction: the amount is too large."});

    CHECK_NOTHROW(checkImportLine(kMaxImportLineBytes, 1));
    CHECK(what([] { checkImportLine(kMaxImportLineBytes + 1, 7); }).rfind("Line 7 of this file is longer than 64 KB", 0) == 0);
    CHECK_THROWS_AS(checkImportRecordCount(kMaxImportRecords + 1), std::runtime_error);
}

TEST_CASE("Import limits: a date with endless digits or numbers is no date, never an overflow") {
    CHECK_FALSE(Date::parse("99999999999999999999/1/2026"));
    CHECK_FALSE(Date::parse("1/1/2026/1/1/1/1"));
    CHECK_FALSE(Date::parse(std::string(100000, '1')));
    CHECK(Date::parse("1/5'26") == Date(20260105));
    CHECK(Date::parse("2026-01-05") == Date(20260105));
    CHECK(Date::parse("20260105") == Date(20260105));
}

// ---------------------------------------------------------------- the whole-book QIF

TEST_CASE("Whole-book QIF: a huge amount or a split's is skipped with a note, the rest imported") {
    TempFile f("huge.qif", kHead +
                               "D01/02/2026\nT-99999999999999\nPHuge\n^\n"
                               "D01/03/2026\nT-5.00\nPCoffee\nLDining\n^\n"
                               "D01/04/2026\nT-10.00\nPSplit\nSDining\n$-5.00\nSGroceries\n$-90000000000000\n^\n"
                               "D01/05/2026\nT99999999999999999999999\nPBeyond int64\n^\n");
    Ledger l(":memory:");
    auto scan = scanQifBook(readImportFile(f.path));
    CHECK(scan.transactions == 4);
    REQUIRE(scan.notes.size() == 2);
    CHECK(scan.notes[0] == "Skipped 2 transactions: the amount is too large.");
    CHECK(scan.notes[1] == "Skipped 1 transaction: a split's amount is too large.");
    QifImportResult r;
    REQUIRE_NOTHROW(r = importQifFile(l, f.path));
    CHECK(r.recordsRead == 4);
    CHECK(r.transactionsCreated == 1);
    REQUIRE(r.warnings.size() >= 2);
    CHECK(r.warnings[0] == scan.notes[0]);
    CHECK(r.warnings[1] == scan.notes[1]);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(-500));
}

TEST_CASE("Whole-book QIF: exponent notation is unreadable: skipped with a note, never 0.00 or a split sum") {
    TempFile f("expo.qif", kHead +
                               "D01/02/2026\nT1E5\nPExponent\nSDining\n$-3.00\n^\n"
                               "D01/03/2026\nU-2.5e2\nPExponent U\n^\n"
                               "D01/04/2026\nT-10.00\nPSplit\nSDining\n$-1e1\n^\n"
                               "D01/05/2026\nT-7.00\nPFine\nLDining\n^\n");
    Ledger l(":memory:");
    QifImportResult r;
    REQUIRE_NOTHROW(r = importQifFile(l, f.path));
    CHECK(r.transactionsCreated == 1);
    REQUIRE(r.warnings.size() >= 2);
    CHECK(r.warnings[0] == "Skipped 2 transactions: the amount can't be read.");
    CHECK(r.warnings[1] == "Skipped 1 transaction: a split's amount can't be read.");
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(-700));
}

TEST_CASE("Whole-book QIF: 300,000 records are refused before anything is written") {
    std::string text = kHead;
    const std::string one = "D01/02/2026\nT-1.00\nPX\n^\n";
    text.reserve(kHead.size() + one.size() * 300000);
    for (int i = 0; i < 300000; ++i) text += one;
    TempFile f("many.qif", text);
    Ledger l(":memory:");
    size_t before = accountCount(l);
    std::string msg;
    double secs = secondsOf([&] { msg = what([&] { importQifFile(l, f.path); }); });
    CHECK(msg == "This file holds more than 200,000 transactions, more than any statement or export. It is not imported.");
    CHECK(secs < 10.0);
    CHECK(accountCount(l) == before);  // refused before the first write
    CHECK(l.transactionCount() == 0);
    CHECK(what([&] { scanQifBook(text); }) == msg);
    // records of other kinds count too: 300,000 categories
    std::string cats = "!Type:Cat\n";
    for (int i = 0; i < 300000; ++i) cats += "NC\nE\n^\n";
    CHECK(what([&] { importQifText(l, cats); }).find("more than 250,000 records") != std::string::npos);
    CHECK(accountCount(l) == before);
}

TEST_CASE("Whole-book QIF: a 10 MB line is refused before it is copied") {
    std::string text = kHead + "D01/02/2026\nT-1.00\nP" + std::string(10u << 20, 'x') + "\n^\n";
    TempFile f("longline.qif", text);
    Ledger l(":memory:");
    size_t before = accountCount(l);
    std::string msg = what([&] { importQifFile(l, f.path); });
    CHECK(msg == "Line 8 of this file is longer than 64 KB, longer than anything a statement or export holds. The file is not imported.");
    CHECK(accountCount(l) == before);
    CHECK(what([&] { scanQifBook(text); }) == msg);
    // the other readers of a QIF refuse it the same way
    CHECK(what([&] { qifIsInvestment(text); }) == msg);
    CHECK(what([&] { qifAsStatement(text); }) == msg);
    CHECK(what([&] { parseQifInvestments("!Type:Invst\nD10/01/2026\nNBuy\nY" + std::string(10u << 20, 'A') + "\n^\n"); })
              .rfind("Line 4 of this file is longer", 0) == 0);
    // a file of empty lines, the most lines 64 MB can hold, is read line by line (never held as strings)
    std::string blank(8u << 20, '\n');
    QifImportResult r;
    double secs = secondsOf([&] { r = importQifText(l, blank); });
    CHECK(r.recordsRead == 0);
    CHECK(secs < 20.0);
}

TEST_CASE("Whole-book QIF: 100,000 splits on one transaction: skipped with a note, the splits never all kept") {
    std::string text = kHead + "D01/02/2026\nT-100000.00\nPSplits\n";
    for (int i = 0; i < 100000; ++i) text += "SDining\nEsplit\n$-1.00\n";
    text += "^\nD01/03/2026\nT-2.00\nPFine\nSDining\n$-1.00\nSGroceries\n$-1.00\n^\n";
    TempFile f("splits.qif", text);
    Ledger l(":memory:");
    QifImportResult r;
    REQUIRE_NOTHROW(r = importQifFile(l, f.path));
    CHECK(r.transactionsCreated == 1);
    REQUIRE_FALSE(r.warnings.empty());
    CHECK(r.warnings[0] == "Skipped 1 transaction: it has more than 1000 splits.");
    CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(-200));
    // exactly the limit is fine
    std::string ok = kHead + "D01/02/2026\nT-1000.00\nPMany\n";
    for (size_t i = 0; i < kMaxImportSplits; ++i) ok += "SDining\n$-1.00\n";
    ok += "^\n";
    Ledger m(":memory:");
    CHECK(importQifText(m, ok).transactionsCreated == 1);
}

TEST_CASE("Whole-book QIF: unreadable dates, deep names and too many accounts") {
    Ledger l(":memory:");
    std::string deep = "A";
    for (int i = 0; i < 40; ++i) deep += ":A";
    auto r = importQifText(l, kHead + "D99999999999/1/2026\nT-1.00\n^\nD01/02/2026\nT-1.00\nL" + deep + "\n^\nD01/03/2026\nT-1.00\nLDining\n^\n");
    CHECK(r.transactionsCreated == 1);
    REQUIRE(r.warnings.size() >= 2);
    CHECK(r.warnings[0] == "Skipped 1 transaction: the date can't be read.");
    CHECK(r.warnings[1] == "Skipped 1 transaction: a category or account name has more than 10 levels.");
    // an !Account whose name is too deep: its records are skipped, never filed into another account
    auto r2 = importQifText(l, "!Account\nN" + deep + "\nTBank\n^\n!Type:Bank\nD01/02/2026\nT-1.00\n^\n");
    CHECK(r2.transactionsCreated == 0);
    REQUIRE_FALSE(r2.warnings.empty());
    CHECK(r2.warnings[0] == "Skipped 1 transaction: its account's name has more than 10 levels.");
    // 6,000 different categories: refused (each would be an account in the book)
    std::string many = kHead;
    for (int i = 0; i < 6000; ++i) many += "D01/02/2026\nT-1.00\nLCat" + std::to_string(i) + "\n^\n";
    size_t before = accountCount(l);
    CHECK(what([&] { importQifText(l, many); }).find("more than 5,000 accounts and categories") != std::string::npos);
    CHECK(accountCount(l) == before);
}

// ---------------------------------------------------------------- the sibling paths

TEST_CASE("QIF statement and investment QIF: the same limits") {
    // a statement-like QIF with 300,000 records
    std::string text = "!Type:Bank\n";
    for (int i = 0; i < 300000; ++i) text += "D01/02/2026\nT-1.00\nPX" + std::to_string(i) + "\n^\n";
    CHECK(what([&] { qifAsStatement(text); }).find("more than 200,000 transactions") != std::string::npos);
    // unreadable amounts and dates are said
    auto st = qifAsStatement("!Type:Bank\nD01/02/2026\nT1E5\n^\nD99/99/2026\nT-1.00\n^\nD01/03/2026\nT-1.00\n^\n");
    REQUIRE(st);
    CHECK(st->txns.size() == 1);
    CHECK(st->notes == std::vector<std::string>{"Skipped 1 transaction: the amount can't be read.", "Skipped 1 transaction: the date can't be read."});
    // a statement-like file with 100,000 split lines is a book (no split kept per line)
    std::string sp = "!Type:Bank\nD01/02/2026\nT-1.00\n";
    for (int i = 0; i < 100000; ++i) sp += "SA\n$-0.00\n";
    CHECK_FALSE(qifAsStatement(sp + "^\n"));

    // investments: an unreadable total is a problem, not a buy at shares x price
    auto inv = parseQifInvestments("!Type:Invst\nD10/01/2026\nNBuy\nYAAPL\nI100\nQ10\nT1E3\n^\n");
    REQUIRE(inv.items.size() == 1);
    CHECK(inv.items[0].problem == "The statement's numbers for this item can't be read.");
    // 300,000 investment records
    std::string many = "!Type:Invst\n";
    for (int i = 0; i < 300000; ++i) many += "D10/01/2026\nNDiv\nYAAPL\nT1.00\n^\n";
    CHECK_THROWS_AS(parseQifInvestments(many), std::runtime_error);
    // 20,000 different securities named by items: refused, and found in constant time until then
    std::string secs = "!Type:Invst\n";
    for (int i = 0; i < 20000; ++i) secs += "D10/01/2026\nNDiv\nYS" + std::to_string(i) + "\nT1.00\n^\n";
    std::string msg;
    double t = secondsOf([&] { msg = what([&] { parseQifInvestments(secs); }); });
    CHECK(msg.find("more than 10,000 securities") != std::string::npos);
    CHECK(t < 10.0);
}

TEST_CASE("OFX bank, card and investment files: the same limits") {
    // more statements than any file holds
    std::string ofx = "<OFX>";
    for (int i = 0; i < 101; ++i) ofx += "<BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1>";
    ofx += "</OFX>";
    CHECK(what([&] { parseOfxText(ofx); }).find("more than 100 statements") != std::string::npos);
    // a 10 MB value
    std::string longName = "<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST><STMTTRN><TRNAMT>-1.00<DTPOSTED>20260105<FITID>a<NAME>" +
                           std::string(10u << 20, 'x') + "</STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>";
    CHECK(what([&] { parseOfxText(longName); }).rfind("A value in this file is longer than 64 KB", 0) == 0);
    // a transaction without a date is said, not dropped silently
    auto st = parseOfxText("<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><BANKTRANLIST><STMTTRN><TRNAMT>-1.00<FITID>a</STMTTRN>"
                           "<STMTTRN><TRNAMT>-2.00<DTPOSTED>20260105<FITID>b</STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>")[0];
    CHECK(st.txns.size() == 1);
    CHECK(st.notes == std::vector<std::string>{"Skipped 1 transaction: it has no date."});

    // investment: millions of elements, a 10 MB value, an exponent in a total
    std::string tags = "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS>";
    tags.reserve(tags.size() + 3 * (kMaxImportElements + 10));
    for (size_t i = 0; i <= kMaxImportElements; ++i) tags += "<A>";
    CHECK(what([&] { parseOfxInvestments(tags); }).find("more than 3,000,000 elements") != std::string::npos);
    CHECK(what([&] { parseOfxText("<OFX>" + tags); }).find("more than 3,000,000 elements") != std::string::npos);
    std::string invLong = "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><INVTRANLIST><INCOME><INVTRAN><FITID>1<MEMO>" +
                          std::string(10u << 20, 'm') + "</INVTRAN></INCOME></INVTRANLIST></INVSTMTRS></INVSTMTTRNRS></INVSTMTMSGSRSV1></OFX>";
    CHECK(what([&] { parseOfxInvestments(invLong); }).rfind("A value in this file is longer than 64 KB", 0) == 0);
    auto expo = parseOfxInvestments(
        "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><INVTRANLIST><INCOME><INVTRAN><FITID>1<DTTRADE>20261001</INVTRAN>"
        "<SECID><UNIQUEID>037833100<UNIQUEIDTYPE>CUSIP</SECID><INCOMETYPE>DIV<TOTAL>1E3</INCOME></INVTRANLIST></INVSTMTRS>"
        "</INVSTMTTRNRS></INVSTMTMSGSRSV1></OFX>")[0];
    REQUIRE(expo.items.size() == 1);
    CHECK(expo.items[0].problem == "The statement's numbers for this item can't be read.");
}

TEST_CASE("CSV and budget CSV: the same limits") {
    // a 10 MB line (a quoted field cannot hide one either)
    std::string longLine = "Date,Description,Amount\n09/01/2026,\"" + std::string(10u << 20, 'x') + "\",-1.00\n";
    CHECK(what([&] { csv::parse(longLine, csv::detect("Date,Description,Amount\n09/01/2026,X,-1.00\n").mapping); })
              .rfind("Line 2 of this file is longer than 64 KB", 0) == 0);
    CHECK_THROWS_AS(csv::detect(longLine), std::runtime_error);
    // a row with 100,000 columns
    std::string wide = "Date,Description,Amount\n09/01/2026,X,-1.00" + std::string(100000, ',') + "\n";
    CHECK(what([&] { csv::detect(wide); }).find("more than 256 columns in one row") != std::string::npos);
    // 300,000 rows
    std::string rows = "Date,Description,Amount\n";
    for (int i = 0; i < 300000; ++i) rows += "09/01/2026,X,-1.00\n";
    CHECK_THROWS_AS(csv::parse(rows, csv::detect("Date,Description,Amount\n09/01/2026,X,-1.00\n").mapping), std::runtime_error);
    // exponent and huge amounts are error rows
    std::string bad = "Date,Description,Amount\n09/01/2026,X,1E5\n09/02/2026,Y,99999999999999999999999\n09/03/2026,Z,-3.00\n";
    auto p = csv::parse(bad, csv::detect("Date,Description,Amount\n09/01/2026,X,-1.00\n").mapping);
    CHECK(p.errorRows == 2);
    CHECK(p.okRows == 1);

    // the budget CSV
    std::string head = "Category,Jan,Feb,Mar,Apr,May,Jun,Jul,Aug,Sep,Oct,Nov,Dec\n";
    TempFile b("budget.csv", head + "Expenses:Food,100,1E5,99999999999999,,,,,,,,,\n");
    Ledger l(":memory:");
    std::vector<std::string> notes;
    CHECK(importBudgetCsv(l, b.path, 2026, &notes) == 1);
    CHECK(notes == std::vector<std::string>{"Skipped 1 budget amount: the amount can't be read.",
                                            "Skipped 1 budget amount: the amount is too large."});
    TempFile wideBudget("budget_long.csv", head + "Expenses:Food," + std::string(10u << 20, '1') + "\n");
    CHECK(what([&] { importBudgetCsv(l, wideBudget.path, 2026); }).rfind("Line 2 of this file is longer than 64 KB", 0) == 0);
}
