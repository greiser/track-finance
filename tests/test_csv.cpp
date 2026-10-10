#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "AccountOps.h"
#include "Commands.h"
#include "CsvImport.h"
#include "Fixture.h"

using namespace tf;
using namespace tf::csv;

static const std::string kData = TF_DATA_DIR;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string tempBook(const std::string& name) {
    auto p = std::filesystem::temp_directory_path() / ("tf_csv_" + name + ".tfdb");
    std::error_code ec;
    for (auto ext : {"", "-wal", "-shm"}) std::filesystem::remove(p.string() + ext, ec);
    return p.string();
}

std::unique_ptr<Ledger> fixture() {
    auto path = tempBook("fixture");
    buildFixture(path, kData);
    auto l = std::make_unique<Ledger>(":memory:");
    Db src(path);
    l->db().restoreFrom(src);
    l->upgradeAndReload();
    return l;
}

// cp1252 bytes for a UTF-8 literal written with \x escapes
// Windows-1252 bytes from ASCII with markers: '~' = e acute, '^' = a umlaut.
std::string cp1252(const std::string& ascii) {
    std::string out;
    for (char c : ascii) out += c == '~' ? static_cast<char>(0xE9) : c == '^' ? static_cast<char>(0xE4) : c;
    return out;
}

int count(const OfxPlan& p, OfxAction a) { return p.count(a); }

// The tester's file A: Chase credit-card style, debits negative, one quoted description with a comma.
const char* kFileA =
    "Transaction Date,Post Date,Description,Category,Type,Amount,Memo\r\n"
    "09/28/2026,09/29/2026,STARBUCKS STORE 1234,Food & Drink,Sale,-5.75,\r\n"
    "09/27/2026,09/28/2026,\"AMAZON.COM*2K4, SEATTLE WA\",Shopping,Sale,-42.18,order 113-55\r\n"
    "09/25/2026,09/26/2026,PAYROLL ACME CORP,,Payment,2450.00,Direct deposit\r\n"
    "09/24/2026,09/25/2026,SHELL OIL 5521,Gas,Sale,-41.18,\r\n"
    "09/22/2026,09/23/2026,NETFLIX.COM,Entertainment,Sale,-15.49,\r\n"
    "09/20/2026,09/21/2026,KROGER #1234,Groceries,Sale,-86.42,\r\n"
    "09/18/2026,09/19/2026,CITY WATER UTIL,Bills & Utilities,Sale,-58.20,\r\n"
    "09/15/2026,09/16/2026,TARGET T-0412,Shopping,Sale,-73.05,\r\n"
    "09/14/2026,09/15/2026,VENMO CASHOUT,,Payment,200.00,Refund from friend\r\n"
    "09/12/2026,09/13/2026,KROGER #1234,Groceries,Sale,-64.10,\r\n"
    "09/10/2026,09/11/2026,CHIPOTLE 0921,Food & Drink,Sale,-12.85,\r\n"
    "09/08/2026,09/09/2026,COMCAST,Bills & Utilities,Sale,-79.99,\r\n"
    "09/05/2026,09/06/2026,TRADER JOE S #552,Groceries,Sale,-52.40,\r\n"
    "09/03/2026,09/04/2026,SHELL OIL 5521,Gas,Sale,-38.66,\r\n"
    "09/01/2026,09/02/2026,RENT MAPLE COURT,,Sale,-1650.00,September\r\n";

}  // namespace

// ---------------------------------------------------------------- parser

TEST_CASE("CSV records: quotes, doubled quotes, embedded newlines, CRLF, blank lines") {
    auto r = parseRecords("a,\"b, c\",\"say \"\"hi\"\"\"\r\n\r\n1,\"two\r\nlines\",3\n  x , y ,\"\"\n", ',');
    REQUIRE(r.size() == 3);
    CHECK(r[0].fields == std::vector<std::string>{"a", "b, c", "say \"hi\""});
    CHECK(r[0].line == 1);
    CHECK(r[1].fields == std::vector<std::string>{"1", "two\nlines", "3"});
    CHECK(r[1].line == 3);
    CHECK(r[2].fields == std::vector<std::string>{"x", "y", ""});
    CHECK(r[2].line == 5);
    // no trailing newline, trailing empty field
    auto t = parseRecords("p;q;", ';');
    REQUIRE(t.size() == 1);
    CHECK(t[0].fields.size() == 3);
}

TEST_CASE("CSV encodings: BOM, UTF-16, Windows-1252") {
    std::string bom = "\xEF\xBB\xBF" "Date,Amount\n";
    CHECK(detectEncoding(bom) == Encoding::Utf8Bom);
    CHECK(decode(bom, Encoding::Utf8Bom) == "Date,Amount\n");
    CHECK(detectEncoding("caf\xC3\xA9") == Encoding::Utf8);
    std::string w = "caf\xE9 \x80" "5";
    CHECK(detectEncoding(w) == Encoding::Windows1252);
    CHECK(decode(w, Encoding::Windows1252) == "caf\xC3\xA9 \xE2\x82\xAC" "5");
    std::string u16 = std::string("\xFF\xFE", 2) + std::string("A\0\xE9\0", 4);
    CHECK(detectEncoding(u16) == Encoding::Utf16LE);
    CHECK(decode(u16, Encoding::Utf16LE) == "A\xC3\xA9");
}

TEST_CASE("CSV delimiter and quote detection") {
    CHECK(detectDelimiter("a,b,c\n1,2,3\n4,5,6\n") == ',');
    CHECK(detectDelimiter("Datum;Betrag;Text\n01.09.2026;1.234,56;Miete, Sept\n02.09.2026;-5,00;Kaffee\n") == ';');
    CHECK(detectDelimiter("a\tb\tc\n1\t2,5\t3\n4\t5\t6\n") == '\t');
    CHECK(detectDelimiter("a|b|c\n1|2|3\n") == '|');
    CHECK(detectQuote("'a','b'\n'1','2'\n'3','4'\n", ',') == '\'');
    CHECK(detectQuote("\"a\",\"b\"\n1,2\n", ',') == '"');
}

TEST_CASE("CSV dates: orders, separators, 2-digit years, month names, times") {
    CHECK(parseDate("09/05/2026", DateOrder::MDY) == Date(20260905));
    CHECK(parseDate("09/05/2026", DateOrder::DMY) == Date(20260509));
    CHECK(parseDate("9/5/26", DateOrder::MDY) == Date(20260905));
    CHECK(parseDate("05.09.2026", DateOrder::DMY) == Date(20260905));
    CHECK(parseDate("05-09-2026", DateOrder::DMY) == Date(20260905));
    CHECK(parseDate("2026-09-05", DateOrder::YMD) == Date(20260905));
    CHECK(parseDate("2026-09-05", DateOrder::MDY) == Date(20260905));  // a 4-digit first field is a year
    CHECK(parseDate("2026/9/5", DateOrder::YMD) == Date(20260905));
    CHECK(parseDate("20260905", DateOrder::YMD) == Date(20260905));
    CHECK(parseDate("05-Sep-2026", DateOrder::DMY) == Date(20260905));
    CHECK(parseDate("05-Sep-26", DateOrder::MDY) == Date(20260905));
    CHECK(parseDate("Sep 5, 2026", DateOrder::MDY) == Date(20260905));
    CHECK(parseDate("September 5 2026", DateOrder::DMY) == Date(20260905));
    CHECK(parseDate("5 Okt 2026", DateOrder::DMY) == Date(20261005));
    CHECK(parseDate("2026-09-05T13:45:00Z", DateOrder::YMD) == Date(20260905));
    CHECK(parseDate("9/5/2026 12:00:00 AM", DateOrder::MDY) == Date(20260905));
    CHECK(parseDate("Sat, 5 Sep 2026", DateOrder::DMY) == Date(20260905));
    CHECK_FALSE(parseDate("31/02/2026", DateOrder::DMY));
    CHECK_FALSE(parseDate("13/05/2026", DateOrder::MDY));
    CHECK_FALSE(parseDate("Total", DateOrder::MDY));
    CHECK_FALSE(parseDate("01.09.2026 - 30.09.2026", DateOrder::DMY));
    CHECK_FALSE(parseDate("1.234,56", DateOrder::DMY));
    CHECK_FALSE(parseDate("12.50", DateOrder::MDY));

    CHECK(datePattern({"09/05/2026", "09/15/2026"}, DateOrder::MDY) == "MM/DD/YYYY");
    CHECK(datePattern({"5.9.2026"}, DateOrder::DMY) == "D.M.YYYY");
    CHECK(datePattern({"2026-09-05"}, DateOrder::YMD) == "YYYY-MM-DD");
    CHECK(datePattern({"05-Sep-2026"}, DateOrder::DMY) == "DD-Mon-YYYY");
    CHECK(datePattern({"9/5/26"}, DateOrder::MDY) == "M/D/YY");
}

TEST_CASE("CSV date order detection and ambiguity") {
    auto us = detectDateOrder({"09/01/2026", "09/15/2026", "09/30/2026"});
    CHECK(us.order == DateOrder::MDY);
    CHECK_FALSE(us.ambiguous);
    auto eu = detectDateOrder({"01.09.2026", "15.09.2026", "30.09.2026"});
    CHECK(eu.order == DateOrder::DMY);
    CHECK_FALSE(eu.ambiguous);
    auto iso = detectDateOrder({"2026-09-01", "2026-09-15"});
    CHECK_FALSE(iso.ambiguous);
    // every day <= 12: ambiguous; slashes default to US, the sorted reading wins
    auto amb = detectDateOrder({"01/02/2026", "01/03/2026", "01/04/2026"});
    CHECK(amb.ambiguous);
    CHECK(amb.order == DateOrder::MDY);
    auto ambSorted = detectDateOrder({"10/02/2026", "11/02/2026", "01/03/2026"});  // only in date order as DMY
    CHECK(ambSorted.ambiguous);
    CHECK(ambSorted.order == DateOrder::DMY);
    auto dots = detectDateOrder({"01.02.2026", "01.03.2026"});
    CHECK(dots.order == DateOrder::DMY);
}

TEST_CASE("CSV amounts: number styles and negative styles") {
    auto D = NumberStyle::DotDecimal, C = NumberStyle::CommaDecimal;
    CHECK(parseAmount("1,234.56", D) == Money(123456));
    CHECK(parseAmount("-12.34", D) == Money(-1234));
    CHECK(parseAmount("(12.34)", D) == Money(-1234));
    CHECK(parseAmount("12.34-", D) == Money(-1234));
    CHECK(parseAmount("12.34 DR", D) == Money(-1234));
    CHECK(parseAmount("12.34CR", D) == Money(1234));
    CHECK(parseAmount("$1,234.56", D) == Money(123456));
    CHECK(parseAmount("-$5.00", D) == Money(-500));
    CHECK(parseAmount("USD 7", D) == Money(700));
    CHECK(parseAmount("\xE2\x88\x92" "3.10", D) == Money(-310));  // Unicode minus
    CHECK(parseAmount("1.234,56", C) == Money(123456));
    CHECK(parseAmount("-1.234,56", C) == Money(-123456));
    CHECK(parseAmount("45,9", C) == Money(4590));
    CHECK(parseAmount("1 234,56 \xE2\x82\xAC", C) == Money(123456));
    CHECK(parseAmount("1'234.50", D) == Money(123450));
    CHECK_FALSE(parseAmount("1.234,56", D));  // wrong style is an error, not 1.23
    CHECK_FALSE(parseAmount("12,50", D));
    CHECK_FALSE(parseAmount("abc", D));
    CHECK_FALSE(parseAmount("", D));
    CHECK(detectNumberStyle({"1.234,56", "-45,90", "2.500,00"}) == C);
    CHECK(detectNumberStyle({"1,234.56", "-45.90"}) == D);
    CHECK(creditDebitSign("CR") == 1);
    CHECK(creditDebitSign("dr") == -1);
    CHECK(creditDebitSign("Debit") == -1);
    CHECK(creditDebitSign("Sale") == 0);
}

// ---------------------------------------------------------------- detection

TEST_CASE("CSV detection: Chase checking sample (balance column, newest first, trailing commas)") {
    std::string bytes = readFile(kData + "/chase_checking_sep.csv");
    auto det = detect(bytes);
    CHECK(det.formatName == "Chase checking");
    CHECK(det.confident);
    auto& m = det.mapping;
    CHECK(m.delimiter == ',');
    CHECK(m.header);
    CHECK(m.skipLeading == 0);
    CHECK(m.dateOrder == DateOrder::MDY);
    CHECK_FALSE(m.flipSign);
    REQUIRE(m.roles.size() == 7);
    CHECK(m.roles[0] == Role::Ignore);    // Details: DEBIT/CREDIT on signed amounts
    CHECK(m.roles[1] == Role::Date);
    CHECK(m.roles[2] == Role::Payee);
    CHECK(m.roles[3] == Role::Amount);
    CHECK(m.roles[4] == Role::Ignore);    // Type
    CHECK(m.roles[5] == Role::Balance);
    CHECK(m.roles[6] == Role::CheckNum);
    auto p = parse(bytes, m);
    CHECK(p.okRows == 21);
    CHECK(p.errorRows == 0);
    CHECK(p.newestFirst);
    CHECK(p.balanceChecked == 20);
    CHECK(p.balanceMismatches == 0);
    REQUIRE(p.closingBalance);
    CHECK(*p.closingBalance == Money(1475335));
    CHECK(p.closingDate == Date(20260930));
    CHECK(p.first == Date(20260825));
    CHECK(p.last == Date(20260930));
    // the quoted description with a comma, the check number
    bool sawComma = false, sawCheck = false;
    for (auto& r : p.rows) {
        if (r.payee == "NEW SEASONS MARKET #12, PORTLAND OR") { sawComma = true; CHECK(r.amount == Money(-6418)); }
        if (r.num == "1049") { sawCheck = true; CHECK(r.amount == Money(-215000)); }
    }
    CHECK(sawComma);
    CHECK(sawCheck);
}

TEST_CASE("CSV detection: European file with junk preamble, debit/credit columns, Windows-1252") {
    std::string text =
        "Kontoauszug Girokonto DE12 5001 0517 0648 4898 97\r\n"
        "Zeitraum: 01.09.2026 - 30.09.2026\r\n"
        "Datum;Empf^nger;Verwendungszweck;Soll;Haben;Saldo\r\n"
        "01.09.2026;Hausverwaltung M~ller;Miete September;1.234,56;;765,44\r\n"
        "03.09.2026;Caf~ de Flore;Kartenzahlung;12,40;;753,04\r\n"
        "15.09.2026;ACME GmbH;Gehalt;;2.500,00;3.253,04\r\n"
        "28.09.2026;\"Stadtwerke; Strom\";Abschlag;85,00;;3.168,04\r\n"
        "Kontostand am 30.09.2026;;;;;3.168,04\r\n";
    std::string bytes = cp1252(text);
    auto det = detect(bytes);
    auto& m = det.mapping;
    CHECK(m.encoding == Encoding::Windows1252);
    CHECK(m.delimiter == ';');
    CHECK(m.skipLeading == 2);
    CHECK(m.skipTrailing == 1);
    CHECK(m.header);
    CHECK(m.dateOrder == DateOrder::DMY);
    CHECK(m.numbers == NumberStyle::CommaDecimal);
    REQUIRE(m.roles.size() == 6);
    CHECK(m.roles[0] == Role::Date);
    CHECK(m.roles[1] == Role::Payee);
    CHECK(m.roles[2] == Role::Memo);
    CHECK(m.roles[3] == Role::Debit);
    CHECK(m.roles[4] == Role::Credit);
    CHECK(m.roles[5] == Role::Balance);
    CHECK(det.confident);
    auto p = parse(bytes, m);
    REQUIRE(p.okRows == 4);
    CHECK(p.rows[0].date == Date(20260901));
    CHECK(p.rows[0].amount == Money(-123456));
    CHECK(p.rows[1].payee == "Caf\xC3\xA9 de Flore");
    CHECK(p.rows[1].amount == Money(-1240));
    CHECK(p.rows[2].amount == Money(250000));
    CHECK(p.rows[3].payee == "Stadtwerke; Strom");
    CHECK(tidyPayee("KROGER #1234") == "Kroger");
    CHECK(tidyPayee("Transfer from  Checking") == "Transfer from Checking");
    CHECK(p.balanceMismatches == 0);
    CHECK(p.headers[1] == "Empf\xC3\xA4nger");
    CHECK(p.skippedLeading.size() == 2);
    CHECK(p.skippedTrailing.size() == 1);
}

TEST_CASE("CSV detection: no header, CR/DR column, sign flip from the balance column") {
    // headerless: date, description, unsigned amount, CR/DR
    auto det = detect("09/01/2026,PAYROLL,2450.00,CR\n09/02/2026,KROGER,86.42,DR\n09/03/2026,SHELL,41.18,DR\n");
    CHECK_FALSE(det.mapping.header);
    CHECK_FALSE(det.confident);
    REQUIRE(det.mapping.roles.size() == 4);
    CHECK(det.mapping.roles[0] == Role::Date);
    CHECK(det.mapping.roles[1] == Role::Payee);
    CHECK(det.mapping.roles[2] == Role::Amount);
    CHECK(det.mapping.roles[3] == Role::DrCr);
    auto p = parse("09/01/2026,PAYROLL,2450.00,CR\n09/02/2026,KROGER,86.42,DR\n", det.mapping);
    CHECK(p.rows[0].amount == Money(245000));
    CHECK(p.rows[1].amount == Money(-8642));

    // a card export with charges positive: the running balance shows they must be flipped
    auto card = detect(
        "Date,Description,Amount,Balance\n"
        "09/01/2026,Opening,0.00,1000.00\n"
        "09/02/2026,KROGER,86.42,913.58\n"
        "09/03/2026,REFUND,-10.00,923.58\n");
    CHECK(card.flipFromBalance);
    CHECK(card.mapping.flipSign);
    auto q = parse("Date,Description,Amount,Balance\n09/01/2026,Opening,0.00,1000.00\n09/02/2026,KROGER,86.42,913.58\n", card.mapping);
    CHECK(q.rows[1].amount == Money(-8642));
    CHECK(q.balanceMismatches == 0);
}

TEST_CASE("CSV parse: per-cell errors, ambiguous dates, missing roles") {
    std::string f = "Date,Payee,Amount\n09/01/2026,A,-1.00\n31/09/2026,B,-2.00\n09/03/2026,C,abc\n09/04/2026,D,\n";
    auto det = detect(f);
    CHECK_FALSE(det.confident);
    auto p = parse(f, det.mapping);
    CHECK(p.okRows == 1);
    CHECK(p.errorRows == 3);
    CHECK(p.rows[1].cellError(0));
    CHECK(p.rows[2].cellError(2));
    CHECK(p.rows[3].errors.front().message == "No amount");
    Mapping none = det.mapping;
    none.roles.assign(3, Role::Ignore);
    CHECK(missingRoles(none) == "Choose the Date column and the Amount column (or Debit and Credit).");
    auto amb = detect("Date,Payee,Amount\n01/02/2026,A,-1.00\n01/03/2026,B,-2.00\n");
    CHECK(amb.dateAmbiguous);
    CHECK_FALSE(amb.confident);
}

TEST_CASE("CSV mapping round-trips through text") {
    Mapping m;
    m.encoding = Encoding::Windows1252;
    m.delimiter = ';';
    m.skipLeading = 2;
    m.skipTrailing = 1;
    m.dateOrder = DateOrder::DMY;
    m.numbers = NumberStyle::CommaDecimal;
    m.flipSign = true;
    m.roles = {Role::Date, Role::Payee, Role::Memo, Role::Debit, Role::Credit, Role::Balance, Role::Ignore, Role::CheckNum,
               Role::Category, Role::DrCr, Role::Amount};
    auto back = Mapping::deserialize(m.serialize());
    REQUIRE(back);
    CHECK(*back == m);
    CHECK_FALSE(Mapping::deserialize(""));
}

// ---------------------------------------------------------------- the tester's scenario

TEST_CASE("CSV import end to end: new book, file A and B, re-import, same format again, undo") {
    Ledger l(":memory:");
    CommandStack cmds(l);
    NewAccountSpec chkS;
    chkS.name = "Checking";
    chkS.openingBalance = Money(100000);
    chkS.openingDate = Date(20260801);
    Id chk = createAccount(l, chkS);
    NewAccountSpec savS;
    savS.name = "Savings";
    Id sav = createAccount(l, savS);

    // ---- A into Checking
    auto detA = detect(kFileA);
    CHECK(detA.formatName == "Chase credit card");
    CHECK(detA.confident);
    CHECK(detA.mapping.roles[0] == Role::Date);
    CHECK(detA.mapping.roles[1] == Role::Ignore);  // Post Date
    CHECK(detA.mapping.roles[3] == Role::Category);
    CHECK(detA.mapping.roles[4] == Role::Ignore);  // Type: Sale / Payment
    CHECK(detA.mapping.roles[6] == Role::Memo);
    auto pA = parse(kFileA, detA.mapping);
    REQUIRE(pA.okRows == 15);
    Money netA = pA.deposits + pA.withdrawals;
    CHECK(netA == Money(245000 + 20000 - 575 - 4218 - 4118 - 1549 - 8642 - 5820 - 7305 - 6410 - 1285 - 7999 - 5240 - 3866 - 165000));
    auto stA = toStatement(pA);
    auto planA = planCsvImport(l, chk, stA);
    CHECK(count(planA, OfxAction::New) == 15);
    // the bank's categories become categories; deposits without one stay uncategorized
    for (auto& it : planA.items)
        if (it.src.name == "KROGER #1234") CHECK(it.newCategoryPath == "Expenses:Groceries");
    Profile prof;
    prof.name = detA.formatName;
    prof.signature = detA.signature;
    prof.mapping = detA.mapping;
    prof.accountId = chk;
    saveProfile(l, prof);
    cmds.run(makeSnapshot("Import a.csv", [&](Ledger& x) { applyOfxImport(x, planA); }));
    CHECK(l.balance(chk) == Money(100000) + netA);
    {
        // every row's date and amount, straight from SQL
        auto q = l.db().prepare("SELECT t.date,s.amount FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=? AND s.fitid<>'' ORDER BY t.date,s.amount");
        q.bind(1, chk);
        std::vector<std::pair<int, int64_t>> got;
        while (q.step()) got.push_back({q.i32(0), q.i64(1)});
        REQUIRE(got.size() == 15);
        CHECK(got.front() == std::make_pair(20260901, int64_t(-165000)));
        CHECK(got.back() == std::make_pair(20260928, int64_t(-575)));
    }
    CHECK(l.findAccount("Expenses:Groceries"));
    CHECK(l.findAccount("Expenses:Food & Drink"));

    // ---- B into Savings
    std::string fileB = cp1252(
        "Ums~tze Sparkonto\r\nExport vom 01.10.2026\r\n"
        "Date;Payee;Memo;Debit;Credit\r\n"
        "02.09.2026;Caf~ Central;Coffee;4,50;\r\n"
        "15.09.2026;Transfer from Checking;;;1.234,56\r\n"
        "20.09.2026;\"Bank fee; monthly\";;2,00;\r\n");
    auto detB = detect(fileB);
    CHECK(detB.confident);
    auto pB = parse(fileB, detB.mapping);
    REQUIRE(pB.okRows == 3);
    auto planB = planCsvImport(l, sav, toStatement(pB));
    CHECK(count(planB, OfxAction::New) == 3);
    cmds.run(makeSnapshot("Import b.csv", [&](Ledger& x) { applyOfxImport(x, planB); }));
    CHECK(l.balance(sav) == Money(123456 - 450 - 200));
    {
        auto q = l.db().prepare("SELECT p.name FROM transactions t JOIN payees p ON p.id=t.payee_id WHERE p.name LIKE 'Caf%'");
        REQUIRE(q.step());
        CHECK(q.str(0) == "Caf\xC3\xA9 Central");
    }

    // ---- A again: everything is a duplicate, nothing added
    auto planA2 = planCsvImport(l, chk, toStatement(parse(kFileA, detA.mapping)));
    CHECK(count(planA2, OfxAction::Duplicate) == 15);
    int before = l.transactionCount();
    auto res = applyOfxImport(l, planA2);
    CHECK(res.added == 0);
    CHECK(l.transactionCount() == before);

    // ---- same header, new rows: the profile is found by signature and maps it unchanged
    std::string fileC =
        "Transaction Date,Post Date,Description,Category,Type,Amount,Memo\r\n"
        "10/03/2026,10/04/2026,KROGER #1234,Groceries,Sale,-77.31,\r\n"
        "10/01/2026,10/02/2026,STARBUCKS STORE 1234,Food & Drink,Sale,-5.75,\r\n";
    auto detC = detect(fileC);
    CHECK(detC.signature == detA.signature);
    auto found = profileBySignature(l, detC.signature);
    REQUIRE(found);
    CHECK(found->accountId == chk);
    CHECK(found->name == "Chase credit card");
    auto mC = overlayProfile(detC.mapping, found->mapping);
    auto planC = planCsvImport(l, chk, toStatement(parse(fileC, mC)));
    CHECK(count(planC, OfxAction::New) == 2);
    // learned from history: Kroger -> Groceries (no new category), payee as imported before
    for (auto& it : planC.items) {
        CHECK(it.newCategoryPath.empty());
        REQUIRE(it.counterAccountId != kNoId);
        if (it.src.amount == Money(-7731)) CHECK(l.account(it.counterAccountId)->name == "Groceries");
    }

    // ---- undo B: Savings back to zero and its rows gone; undo A: Checking back to the opening balance
    cmds.undo();
    CHECK(l.balance(sav) == Money(0));
    cmds.undo();
    CHECK(l.balance(chk) == Money(100000));
    CHECK(l.transactionCount() == 1);
    CHECK_FALSE(l.findAccount("Expenses:Groceries"));
    // the profile was saved before the import, so undoing the import keeps it
    CHECK(profileBySignature(l, detA.signature));
}

// ---------------------------------------------------------------- duplicates against a real register

TEST_CASE("CSV duplicate matching on the fixture: reconciled, uncleared and new items") {
    auto l = fixture();
    Id chk = l->findAccount("Assets:Checking")->id;
    std::string bytes = readFile(kData + "/chase_checking_sep.csv");
    auto det = detect(bytes);
    auto p = parse(bytes, det.mapping);
    auto st = toStatement(p);
    REQUIRE(st.ledgerBalance);
    CHECK(*st.ledgerBalance == Money(1475335));
    auto plan = planCsvImport(*l, chk, st);
    CHECK(count(plan, OfxAction::Duplicate) == 2);  // Aug 25 and Aug 31, reconciled
    CHECK(count(plan, OfxAction::Match) == 16);     // September, entered by hand
    CHECK(count(plan, OfxAction::New) == 3);        // groceries, coffee, ATM fee rebate
    for (auto& it : plan.items) {
        if (it.action != OfxAction::New) continue;
        REQUIRE(it.counterAccountId != kNoId);
        std::string cat = l->account(it.counterAccountId)->name;
        if (it.src.name.rfind("NEW SEASONS", 0) == 0) { CHECK(it.payee == "New Seasons Market"); CHECK(cat == "Groceries"); }
        if (it.src.name.rfind("STUMPTOWN", 0) == 0) { CHECK(it.payee == "Stumptown Coffee"); CHECK(cat == "Coffee"); }
        if (it.src.name == "ATM FEE REBATE") CHECK(cat == "Bank Fees");
    }
    // check 1049 matched by number to the 09/01 rent
    for (auto& it : plan.items)
        if (it.src.checkNum == "1049") {
            CHECK(it.action == OfxAction::Match);
            CHECK(l->transaction(it.matchedTxnId)->num == "1049");
        }
    Money reconciled = l->reconciledBalance(chk);
    auto res = applyOfxImport(*l, plan);
    CHECK(res.added == 3);
    CHECK(res.matched == 16);
    CHECK(res.duplicates == 2);
    // cleared now equals the bank's closing balance; #1051 is the only uncleared item
    CHECK(l->reconciledBalance(chk, true) == Money(1475335));
    CHECK(l->balance(chk) == Money(1475335 - 15000));
    CHECK(reconciled == Money(1429602));
    // second time: all 21 are duplicates (16 + 3 by id, 2 still by the reconciled register items)
    auto again = planCsvImport(*l, chk, st);
    CHECK(count(again, OfxAction::Duplicate) == 21);
}

TEST_CASE("CSV duplicate rules: identical rows are distinct, opening balances never match, other ids are strict") {
    Ledger l(":memory:");
    NewAccountSpec s;
    s.name = "Checking";
    s.openingBalance = Money(50000);
    s.openingDate = Date(20260901);
    Id chk = createAccount(l, s);
    // two identical coffees on one day, and a deposit equal to the opening balance on its date
    std::string f = "Date,Description,Amount\n09/01/2026,DEPOSIT,500.00\n09/02/2026,COFFEE,-4.00\n09/02/2026,COFFEE,-4.00\n";
    auto det = detect(f);
    auto st = toStatement(parse(f, det.mapping));
    REQUIRE(st.txns.size() == 3);
    CHECK(st.txns[1].fitid != st.txns[2].fitid);
    auto plan = planCsvImport(l, chk, st);
    CHECK(count(plan, OfxAction::New) == 3);
    applyOfxImport(l, plan);
    CHECK(l.balance(chk) == Money(50000 + 50000 - 800));
    // a later file with one more identical coffee the next day: new, not a duplicate of an imported one
    std::string g = "Date,Description,Amount\n09/03/2026,COFFEE,-4.00\n";
    auto plan2 = planCsvImport(l, chk, toStatement(parse(g, detect(g).mapping)));
    CHECK(count(plan2, OfxAction::New) == 1);
    // a hand-entered uncleared item is matched (and cleared), within the window, by payee
    Transaction t;
    t.date = Date(20260910);
    t.payee = "Whole Foods";
    t.splits = {Split{kNoId, kNoId, chk, Money(-2500)}, Split{kNoId, kNoId, l.ensureAccount("Expenses:Groceries", AccountType::Expense), Money(2500)}};
    l.addTransaction(t);
    std::string h = "Date,Description,Amount\n09/14/2026,WHOLEFDS WHOLE FOODS MKT 102,-25.00\n";
    auto plan3 = planCsvImport(l, chk, toStatement(parse(h, detect(h).mapping)));
    CHECK(count(plan3, OfxAction::Match) == 1);
    // same amount 4 days away with an unrelated payee: not the same item
    std::string k = "Date,Description,Amount\n09/14/2026,SHELL OIL,-25.00\n";
    auto plan4 = planCsvImport(l, chk, toStatement(parse(k, detect(k).mapping)));
    CHECK(count(plan4, OfxAction::New) == 1);
}

// ---------------------------------------------------------------- profiles

TEST_CASE("CSV profiles: save, find by signature, rename, delete, names stay distinct") {
    Ledger l(":memory:");
    auto det = detect(kFileA);
    Profile p;
    p.name = "Chase card";
    p.signature = det.signature;
    p.mapping = det.mapping;
    Id id = saveProfile(l, p);
    auto got = profileBySignature(l, det.signature);
    REQUIRE(got);
    CHECK(got->id == id);
    CHECK(got->mapping == det.mapping);
    CHECK(got->useCount == 1);
    // saving again for the same signature updates it (name kept when not given)
    Profile again = p;
    again.name.clear();
    again.mapping.flipSign = true;
    CHECK(saveProfile(l, again) == id);
    CHECK(profileById(l, id)->name == "Chase card");
    CHECK(profileById(l, id)->mapping.flipSign);
    CHECK(profileById(l, id)->useCount == 2);
    // another format with the same suggested name gets a distinct one
    Profile other;
    other.name = "Chase card";
    other.signature = "h,:date|amount";
    Id id2 = saveProfile(l, other);
    CHECK(profileById(l, id2)->name == "Chase card (2)");
    CHECK(profiles(l).front().id == id2);  // most recently used first
    CHECK(checkProfileName(l, "chase CARD", id2) != "");
    CHECK(checkProfileName(l, "  ", id2) != "");
    CHECK(checkProfileName(l, "Chase card", id) == "");
    renameProfile(l, id2, "Amex");
    CHECK(profileById(l, id2)->name == "Amex");
    deleteProfile(l, id2);
    CHECK_FALSE(profileById(l, id2));
    CHECK(profiles(l).size() == 1);
}

TEST_CASE("CSV profiles: an older book gains the table when opened, figures unchanged") {
    auto path = tempBook("old");
    buildFixture(path, kData);
    int64_t bal = 0;
    int tx = 0;
    {
        Ledger l(path);
        l.db().exec("DROP TABLE csv_profiles");  // as a book made before CSV import existed
        bal = l.balance(l.findAccount("Assets:Checking")->id).cents;
        tx = l.transactionCount();
    }
    Ledger l(path);
    CHECK(profiles(l).empty());
    Profile p;
    p.signature = "h,:x";
    p.name = "X";
    saveProfile(l, p);
    CHECK(profiles(l).size() == 1);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id).cents == bal);
    CHECK(l.transactionCount() == tx);
}

TEST_CASE("CSV import: a refund in a spending category goes back to that expense category") {
    Ledger l(":memory:");
    NewAccountSpec chkS;
    chkS.name = "Checking";
    Id chk = createAccount(l, chkS);
    const std::string f =
        "Date,Description,Category,Amount\r\n"
        "09/03/2026,TARGET T-0412,Shopping,-73.05\r\n"
        "09/09/2026,TARGET REFUND,Shopping,35.00\r\n"
        "09/10/2026,ACME PAYROLL,Salary,2450.00\r\n";
    auto plan = planCsvImport(l, chk, toStatement(parse(f, detect(f).mapping)));
    REQUIRE(plan.items.size() == 3);
    for (auto& it : plan.items) {
        if (it.src.name == "TARGET REFUND") CHECK(it.newCategoryPath == "Expenses:Shopping");
        if (it.src.name == "TARGET T-0412") CHECK(it.newCategoryPath == "Expenses:Shopping");
        if (it.src.name == "ACME PAYROLL") CHECK(it.newCategoryPath == "Income:Salary");  // only money in: income
    }
    applyOfxImport(l, plan);
    CHECK(l.findAccount("Expenses:Shopping"));
    CHECK_FALSE(l.findAccount("Income:Shopping"));
    CHECK(l.balance(l.findAccount("Expenses:Shopping")->id) == Money(7305 - 3500));
    // an existing expense category takes a later file's refund too
    const std::string g =
        "Date,Description,Category,Amount\r\n"
        "09/20/2026,TARGET REFUND 2,Shopping,10.00\r\n"
        "09/21/2026,KROGER,Groceries,-5.00\r\n";
    auto plan2 = planCsvImport(l, chk, toStatement(parse(g, detect(g).mapping)));
    for (auto& it : plan2.items)
        if (it.src.name == "TARGET REFUND 2") CHECK(it.counterAccountId == l.findAccount("Expenses:Shopping")->id);
}

TEST_CASE("CSV profile names fit the account the rows go to") {
    Account checking;
    checking.name = "Checking";
    checking.type = AccountType::Asset;
    checking.kind = AccountKind::Bank;
    Account card;
    card.name = "Sapphire";
    card.type = AccountType::Liability;
    card.kind = AccountKind::CreditCard;
    CHECK(suggestProfileName("Chase credit card", "a", &card) == "Chase credit card");
    CHECK(suggestProfileName("Chase credit card", "a", &checking) == "Chase Checking");
    CHECK(suggestProfileName("Chase checking", "a", &card) == "Chase Sapphire");
    CHECK(suggestProfileName("Chase checking", "a", &checking) == "Chase checking");
    CHECK(suggestProfileName("Citi", "a", &checking) == "Citi");
    CHECK(suggestProfileName("", "september", &checking) == "september");
    CHECK(suggestProfileName("Chase credit card", "a", nullptr) == "Chase credit card");
}
