// Brokerage activity CSVs (Fidelity, Schwab, Vanguard, E*TRADE) read with the brokerage roles and
// imported as an investment statement.
#include <catch2/catch_test_macros.hpp>

#include <chrono>

#include <sqlite3.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "AccountOps.h"
#include "CsvImport.h"
#include "ImportLimits.h"
#include "InvImport.h"
#include "Invest.h"
#include "OfxImport.h"

using namespace tf;
using namespace tf::csv;

static const std::string kData = TF_DATA_DIR;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

constexpr int64_t Q(int64_t whole) { return whole * kQtyScale; }
constexpr int64_t P(int64_t cents) { return cents * (kPriceScale / 100); }

Id newBrokerage(Ledger& l, const std::string& name = "Brokerage") {
    NewAccountSpec s;
    s.name = name;
    s.type = AccountType::Asset;
    s.kind = AccountKind::Investment;
    s.onBudget = false;
    return createAccount(l, s);
}

Id newChecking(Ledger& l) {
    NewAccountSpec s;
    s.name = "Checking";
    s.type = AccountType::Asset;
    s.kind = AccountKind::Bank;
    s.openingBalance = Money(2000000);
    s.openingDate = Date(20260801);
    return createAccount(l, s);
}

const HoldingInfo* holding(const Portfolio& p, const std::string& sym) {
    for (auto& h : p.holdings)
        if (h.security.symbol == sym) return &h;
    return nullptr;
}

Money accountBalance(Ledger& l, const std::string& name) {
    auto* a = l.findAccount(name);
    return a ? l.balance(a->id) : Money();
}

void checkBooksBalance(Ledger& l) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM (SELECT txn_id FROM splits GROUP BY txn_id HAVING SUM(amount)<>0)");
    st.step();
    CHECK(st.i64(0) == 0);
}

int64_t totalChanges(Ledger& l) { return sqlite3_total_changes(l.db().handle()); }

// The role of the column named `header` (normalized as the file wrote it).
Role roleOf(const Detection& d, const std::string& header) {
    for (size_t i = 0; i < d.headers.size(); ++i)
        if (d.headers[i] == header) return i < d.mapping.roles.size() ? d.mapping.roles[i] : Role::Ignore;
    FAIL("no column " << header);
    return Role::Ignore;
}

// The statement a brokerage CSV gives with its detected mapping.
InvStatement statementOf(const std::string& bytes) {
    auto det = detect(bytes);
    REQUIRE(det.mapping.investment);
    REQUIRE(tradesMapped(det.mapping));
    return toInvStatement(parse(bytes, det.mapping));
}

std::optional<InvAction> actionOf(const std::string& text, int qty = 0, int amount = 0) { return classifyAction(text, qty, amount).action; }

const char* kSchwab =
    "\"Date\",\"Action\",\"Symbol\",\"Description\",\"Quantity\",\"Price\",\"Fees & Comm\",\"Amount\"\r\n"
    "\"09/29/2026\",\"Qualified Dividend\",\"VTI\",\"VANGUARD TOTAL STOCK MARKET ETF\",\"\",\"\",\"\",\"$29.40\"\r\n"
    "\"09/25/2026\",\"Reinvest Shares\",\"VTI\",\"VANGUARD TOTAL STOCK MARKET ETF\",\"0.1176\",\"$255.10\",\"\",\"-$30.00\"\r\n"
    "\"09/25/2026\",\"Reinvest Dividend\",\"VTI\",\"VANGUARD TOTAL STOCK MARKET ETF\",\"\",\"\",\"\",\"$30.00\"\r\n"
    "\"09/23/2026 as of 09/22/2026\",\"Sell\",\"AAPL\",\"APPLE INC\",\"12\",\"$175.00\",\"$4.95\",\"$2,095.05\"\r\n"
    "\"09/10/2026\",\"Buy\",\"AAPL\",\"APPLE INC\",\"5\",\"$160.00\",\"$4.95\",\"-$804.95\"\r\n"
    "\"09/04/2026\",\"Buy\",\"AAPL\",\"APPLE INC\",\"10\",\"$150.00\",\"$4.95\",\"-$1,504.95\"\r\n"
    "\"09/02/2026\",\"Bank Interest\",\"\",\"SCHWAB1 INT 08/28-09/01\",\"\",\"\",\"\",\"$1.25\"\r\n"
    "\"09/01/2026\",\"MoneyLink Transfer\",\"\",\"Tfr CHECKING\",\"\",\"\",\"\",\"$10,000.00\"\r\n"
    "Transactions Total,\"\",\"\",\"\",\"\",\"\",\"\",\"$9,768.65\"\r\n";

const char* kVanguard =
    "Account Number,Investment Name,Symbol,Shares,Share Price,Total Value,\r\n"
    "12345678,VANGUARD TOTAL STOCK MARKET ETF,VTI,20.1176,256.30,5156.14,\r\n"
    "\r\n"
    "Account Number,Trade Date,Settlement Date,Transaction Type,Transaction Description,Investment Name,Symbol,Shares,Share Price,"
    "Principal Amount,Commission Fees,Net Amount,Accrued Interest,Account Type,\r\n"
    "12345678,2026-09-29,2026-09-29,Dividend,Dividend Received,VANGUARD TOTAL STOCK MARKET ETF,VTI,0.00000,1.0,29.40,0.0,29.40,0.0,CASH,\r\n"
    "12345678,2026-09-25,2026-09-25,Reinvestment,Dividend Reinvestment,VANGUARD TOTAL STOCK MARKET ETF,VTI,0.11760,255.10,-30.00,0.0,-30.00,0.0,CASH,\r\n"
    "12345678,2026-09-25,2026-09-25,Dividend,Dividend Received,VANGUARD TOTAL STOCK MARKET ETF,VTI,0.00000,1.0,30.00,0.0,30.00,0.0,CASH,\r\n"
    "12345678,2026-09-12,2026-09-12,Sweep in,Sweep Into Settlement Fund,VANGUARD FEDERAL MONEY MARKET FUND,VMFXX,5000.00000,1.0,5000.00,0.0,5000.00,0.0,CASH,\r\n"
    "12345678,2026-09-08,2026-09-08,Capital gain (LT),Long-Term Capital Gain,VANGUARD TOTAL STOCK MARKET ETF,VTI,0.00000,1.0,12.00,0.0,12.00,0.0,CASH,\r\n"
    "12345678,2026-09-03,2026-09-05,Buy,Buy,VANGUARD TOTAL STOCK MARKET ETF,VTI,20.00000,250.00,-5000.00,0.0,-5000.00,0.0,CASH,\r\n"
    "12345678,2026-09-01,2026-09-01,Funds Received,Funds Received,VANGUARD FEDERAL MONEY MARKET FUND,VMFXX,0.00000,1.0,10000.00,0.0,10000.00,0.0,CASH,\r\n";

const char* kEtrade =
    "TransactionDate,TransactionType,SecurityType,Symbol,Quantity,Amount,Price,Commission,Description\r\n"
    "09/22/26,Sold,EQ,AAPL,-12,2095.05,175.00,4.95,APPLE INC\r\n"
    "09/15/26,Dividend,EQ,AAPL,0,3.90,0,0,APPLE INC\r\n"
    "09/04/26,Bought,EQ,AAPL,10,-1504.95,150.00,4.95,APPLE INC\r\n"
    "09/02/26,Fee,,,0,-25.00,0,0,ACCOUNT FEE\r\n"
    "09/01/26,Transfer,,,0,10000.00,0,0,TRANSFER FROM CHECKING\r\n";

}  // namespace

// ---------------------------------------------------------------- detection

TEST_CASE("Brokerage CSV: header detection for Fidelity, Schwab, Vanguard and E*TRADE exports") {
    SECTION("Fidelity (data/brokerage_sep.csv): blank lines before, disclaimers after, newest first") {
        auto bytes = readFile(kData + "/brokerage_sep.csv");
        auto d = detect(bytes);
        CHECK(d.brokerage);
        CHECK(d.mapping.investment);
        CHECK(d.formatName == "Fidelity");
        CHECK(d.signature.rfind("inv:", 0) == 0);
        CHECK(roleOf(d, "Run Date") == Role::Date);
        CHECK(roleOf(d, "Action") == Role::Action);
        CHECK(roleOf(d, "Symbol") == Role::Symbol);
        CHECK(roleOf(d, "Description") == Role::Security);
        CHECK(roleOf(d, "Type") == Role::Ignore);  // Cash / Margin: "Action" says what happened
        CHECK(roleOf(d, "Quantity") == Role::Quantity);
        CHECK(roleOf(d, "Price ($)") == Role::Price);
        CHECK(roleOf(d, "Commission ($)") == Role::Commission);
        CHECK(roleOf(d, "Fees ($)") == Role::Fees);
        CHECK(roleOf(d, "Accrued Interest ($)") == Role::Ignore);
        CHECK(roleOf(d, "Amount ($)") == Role::Amount);
        CHECK(roleOf(d, "Settlement Date") == Role::Ignore);
        CHECK(d.mapping.dateOrder == DateOrder::MDY);
        CHECK(d.confident);
        auto p = parse(bytes, d.mapping);
        CHECK(p.okRows == 11);
        CHECK(p.errorRows == 0);
        CHECK(p.skippedTrailing.size() == 3);  // the disclaimer lines
        CHECK(p.newestFirst);
        CHECK(p.buys == 4);   // three buys and the reinvestment
        CHECK(p.sells == 1);
        CHECK(p.income == Money(6455));  // 29.40 + 1.25 + 30.00 + 3.90
    }
    SECTION("Schwab: quoted, $ amounts, \"as of\" dates, a totals line") {
        auto d = detect(kSchwab);
        CHECK(d.brokerage);
        CHECK(d.formatName == "Schwab");
        CHECK(roleOf(d, "Date") == Role::Date);
        CHECK(roleOf(d, "Action") == Role::Action);
        CHECK(roleOf(d, "Description") == Role::Security);
        CHECK(roleOf(d, "Quantity") == Role::Quantity);
        CHECK(roleOf(d, "Price") == Role::Price);
        CHECK(roleOf(d, "Fees & Comm") == Role::Commission);
        CHECK(roleOf(d, "Amount") == Role::Amount);
        auto p = parse(kSchwab, d.mapping);
        CHECK(p.okRows == 8);
        CHECK(p.errorRows == 0);
        CHECK(p.skippedTrailing.size() == 1);  // "Transactions Total"
        CHECK(p.rows[3].date == Date(20260923));  // "09/23/2026 as of 09/22/2026"
    }
    SECTION("Vanguard: a holdings table before the transactions, ISO dates, net amount over principal") {
        auto d = detect(kVanguard);
        CHECK(d.brokerage);
        CHECK(d.formatName == "Vanguard");
        CHECK(d.mapping.skipLeading == 2);
        CHECK(roleOf(d, "Trade Date") == Role::Date);
        CHECK(roleOf(d, "Settlement Date") == Role::Ignore);
        CHECK(roleOf(d, "Transaction Type") == Role::Action);
        CHECK(roleOf(d, "Transaction Description") == Role::Ignore);
        CHECK(roleOf(d, "Investment Name") == Role::Security);
        CHECK(roleOf(d, "Symbol") == Role::Symbol);
        CHECK(roleOf(d, "Shares") == Role::Quantity);
        CHECK(roleOf(d, "Share Price") == Role::Price);
        CHECK(roleOf(d, "Principal Amount") == Role::Ignore);
        CHECK(roleOf(d, "Commission Fees") == Role::Commission);
        CHECK(roleOf(d, "Net Amount") == Role::Amount);
        auto p = parse(kVanguard, d.mapping);
        REQUIRE(!p.rows.empty());
        CHECK(p.rows[0].date == Date(20260929));
    }
    SECTION("E*TRADE: run-together names, 2-digit years") {
        auto d = detect(kEtrade);
        CHECK(d.brokerage);
        CHECK(d.formatName == "E*TRADE");
        CHECK(roleOf(d, "TransactionDate") == Role::Date);
        CHECK(roleOf(d, "TransactionType") == Role::Action);
        CHECK(roleOf(d, "SecurityType") == Role::Ignore);
        CHECK(roleOf(d, "Quantity") == Role::Quantity);
        CHECK(roleOf(d, "Amount") == Role::Amount);
        CHECK(roleOf(d, "Price") == Role::Price);
        CHECK(roleOf(d, "Commission") == Role::Commission);
        CHECK(roleOf(d, "Description") == Role::Security);
        auto p = parse(kEtrade, d.mapping);
        CHECK(p.okRows == 5);
        CHECK(p.rows[0].date == Date(20260922));
    }
    SECTION("a bank export is not a brokerage one; read for an investment account it is the cash only") {
        auto bytes = readFile(kData + "/chase_checking_sep.csv");
        auto d = detect(bytes);
        CHECK_FALSE(d.brokerage);
        CHECK_FALSE(d.mapping.investment);
        CHECK(d.signature.rfind("inv:", 0) != 0);
        TextOverrides o;
        o.investment = true;
        auto inv = detect(bytes, o);
        CHECK(inv.mapping.investment);
        CHECK(inv.signature == "inv:" + d.signature);  // remembered apart from the bank mapping
        CHECK_FALSE(tradesMapped(inv.mapping));
        CHECK(roleOf(inv, "Posting Date") == Role::Date);
        CHECK(roleOf(inv, "Amount") == Role::Amount);
        CHECK(missingRoles(inv.mapping).empty());
        auto p = parse(bytes, inv.mapping);
        CHECK(p.errorRows == 0);
        CHECK(p.okRows > 0);
        // the cash only: the rows are bank items
        auto st = toStatement(p);
        CHECK(st.txns.size() == static_cast<size_t>(p.okRows));
        // and a brokerage file forced to the bank roles has no brokerage role
        TextOverrides b;
        b.investment = false;
        auto bank = detect(readFile(kData + "/brokerage_sep.csv"), b);
        CHECK_FALSE(bank.mapping.investment);
        for (Role r : bank.mapping.roles) CHECK(static_cast<int>(r) < static_cast<int>(Role::Action));
    }
}

TEST_CASE("Brokerage CSV: the mapping and its roles") {
    Mapping m;
    m.investment = true;
    m.roles = {Role::Date, Role::Action, Role::Symbol, Role::Security, Role::Quantity, Role::Price, Role::Commission, Role::Fees,
               Role::Amount, Role::Memo, Role::Ignore};
    auto back = Mapping::deserialize(m.serialize());
    REQUIRE(back);
    CHECK(*back == m);
    Mapping bank;
    bank.roles = {Role::Date, Role::Payee, Role::Amount};
    CHECK(bank.serialize().find("inv=") == std::string::npos);  // a bank profile reads as before
    CHECK_FALSE(Mapping::deserialize(bank.serialize())->investment);

    CHECK(missingRoles(m).empty());
    CHECK(tradesMapped(m));
    Mapping cashOnly;
    cashOnly.investment = true;
    cashOnly.roles = {Role::Date, Role::Amount};
    CHECK(missingRoles(cashOnly).empty());
    CHECK_FALSE(tradesMapped(cashOnly));
    Mapping none;
    none.investment = true;
    none.roles = {Role::Date, Role::Symbol};
    CHECK(missingRoles(none).find("Action") != std::string::npos);

    // the two role menus share only Ignore, Date, Amount and Memo
    for (Role r : rolesFor(true)) {
        bool shared = r == Role::Ignore || r == Role::Date || r == Role::Amount || r == Role::Memo;
        bool inBank = std::find(rolesFor(false).begin(), rolesFor(false).end(), r) != rolesFor(false).end();
        CHECK(shared == inBank);
    }
    CHECK(std::string(roleShort(Role::Quantity)) == "Shares");
}

// ---------------------------------------------------------------- actions

TEST_CASE("Brokerage CSV: action text classified for each broker's words") {
    using A = InvAction;
    // Fidelity
    CHECK(actionOf(" YOU BOUGHT APPLE INC (AAPL) (Cash)", 1, -1) == A::Buy);
    CHECK(actionOf("YOU SOLD APPLE INC (AAPL) (Cash)", -1, 1) == A::Sell);
    CHECK(actionOf("YOU BOUGHT FIDELITY DIVIDEND GROWTH FUND (FDGFX)", 1, -1) == A::Buy);  // the earliest word wins
    CHECK(actionOf("DIVIDEND RECEIVED VANGUARD TOTAL STK MKT ETF (VTI) (Cash)", 0, 1) == A::Dividend);
    CHECK(actionOf("REINVESTMENT VANGUARD TOTAL STK MKT ETF (VTI) (Cash)", 1, -1) == A::Reinvest);
    CHECK(actionOf("INTEREST EARNED ON CASH BALANCE (Cash)", 0, 1) == A::Interest);
    CHECK(actionOf("FOREIGN TAX PAID NESTLE SA (NSRGY)", 0, -1) == A::Fee);
    CHECK(actionOf("FEE CHARGED ADR FEE", 0, -1) == A::Fee);
    CHECK(actionOf("Electronic Funds Transfer Received (Cash)", 0, 1) == A::TransferIn);
    CHECK(actionOf("Electronic Funds Transfer Paid (Cash)", 0, -1) == A::TransferOut);
    CHECK(actionOf("TRANSFER OF ASSETS ACAT RECEIVE MICROSOFT CORP (MSFT)", 1, 0) == A::AddShares);
    CHECK(actionOf("JOURNALED SHARES MICROSOFT CORP", -1, 0) == A::RemoveShares);
    CHECK(actionOf("DIRECT DEPOSIT ACME PAYROLL", 0, 1) == A::TransferIn);
    // Schwab
    CHECK(actionOf("Buy", 1, -1) == A::Buy);
    CHECK(actionOf("Sell", 1, 1) == A::Sell);
    CHECK(actionOf("Qualified Dividend", 0, 1) == A::Dividend);
    CHECK(actionOf("Non-Qualified Div", 0, 1) == A::Dividend);
    CHECK(actionOf("Reinvest Dividend", 0, 1) == A::Dividend);  // no shares: the dividend paid out to be reinvested
    CHECK(actionOf("Reinvest Shares", 1, -1) == A::Reinvest);
    CHECK(actionOf("Pr Yr Div Reinvest", 0, 1) == A::Dividend);
    CHECK(actionOf("Bank Interest", 0, 1) == A::Interest);
    CHECK(actionOf("Margin Interest", 0, -1) == A::Fee);
    CHECK(actionOf("ADR Mgmt Fee", 0, -1) == A::Fee);
    CHECK(actionOf("MoneyLink Transfer", 0, -1) == A::TransferOut);
    CHECK(actionOf("Journal", 0, 1) == A::TransferIn);
    CHECK(actionOf("Wire Funds Received", 0, 1) == A::TransferIn);
    CHECK(actionOf("Security Transfer", 1, 0) == A::AddShares);
    CHECK(classifyAction("Long Term Cap Gain", 0, 1).incomeKind == "CGLONG");
    CHECK(classifyAction("Short Term Cap Gain", 0, 1).incomeKind == "CGSHORT");
    // Vanguard
    CHECK(actionOf("Reinvestment", 1, -1) == A::Reinvest);
    CHECK(actionOf("Funds Received", 0, 1) == A::TransferIn);
    CHECK(actionOf("Withdrawal", 0, -1) == A::TransferOut);
    CHECK(classifyAction("Capital gain (LT)", 0, 1).incomeKind == "CGLONG");
    CHECK(classifyAction("Capital gain (ST)", 0, 1).incomeKind == "CGSHORT");
    CHECK(classifyAction("Capital gain (ST)", 0, 1).action == A::Dividend);
    // E*TRADE and others
    CHECK(actionOf("Bought", 1, -1) == A::Buy);
    CHECK(actionOf("Sold", -1, 1) == A::Sell);
    CHECK(actionOf("Qty Added", 1, 0) == A::AddShares);
    CHECK(actionOf("Shares Out", 1, 0) == A::RemoveShares);
    CHECK(actionOf("Interest", 0, -1) == A::Fee);  // interest charged

    // never guessed: unknown words, and the ones this import leaves to the user, say why
    for (const char* t : {"MERGER MER PAYOUT", "Cash In Lieu", "Name Change", "Conversion (incoming)", "", "   "}) {
        auto k = classifyAction(t, 1, 1);
        CHECK_FALSE(k.action);
        CHECK_FALSE(k.reason.empty());
    }
    CHECK(classifyAction("Sweep in", 1, 1).reason.find("settlement fund") != std::string::npos);
    CHECK(classifyAction("Stock Split", 1, 0).reason.find("split") != std::string::npos);
    CHECK_FALSE(classifyAction("Transfer", 0, 0).action);         // which way?
    CHECK_FALSE(classifyAction("Cash Dividend", 0, -1).action);   // a correction
    CHECK_FALSE(classifyAction("Service Fee", 0, 1).action);      // a refund
    CHECK_FALSE(classifyAction("Reinvestment", 0, -1).action);    // no shares
}

TEST_CASE("Brokerage CSV: unknown actions are left out with the line, the text and the reason") {
    std::string csv =
        "Date,Action,Symbol,Description,Quantity,Price,Amount\n"
        "09/03/2026,Buy,VTI,VANGUARD TOTAL STOCK MARKET ETF,20,250.00,-5000.00\n"
        "09/04/2026,MERGER MER PAYOUT,XYZ,XYZ CORP,-10,,412.00\n"
        "09/05/2026,Stock Split,VTI,VANGUARD TOTAL STOCK MARKET ETF,20,,\n"
        "09/06/2026,Sweep out,VMFXX,MONEY MARKET,10,1.00,10.00\n"
        "09/07/2026,Buy,,,5,10.00,-50.00\n";
    auto d = detect(csv);
    REQUIRE(tradesMapped(d.mapping));
    CHECK_FALSE(d.confident);
    auto p = parse(csv, d.mapping);
    CHECK(p.okRows == 1);
    CHECK(p.errorRows == 4);
    REQUIRE(p.rows[1].errors.size() == 1);
    CHECK(p.rows[1].errors[0].column == 1);  // shown on the Action cell
    CHECK(p.rows[1].action == "MERGER MER PAYOUT");
    CHECK_FALSE(p.rows[1].inv);
    CHECK(p.rows[4].errors[0].message == "No symbol or security name");
    auto st = toInvStatement(p);
    CHECK(st.items.size() == 1);
    REQUIRE(st.notes.size() == 4);
    CHECK(st.notes[0] == "Left out line 3 (\"MERGER MER PAYOUT\"): not an action this import knows.");
    CHECK(st.notes[1].find("line 4 (\"Stock Split\"): a stock split") != std::string::npos);
    CHECK(st.notes[2].find("settlement fund") != std::string::npos);
    CHECK(st.notes[3] == "Left out line 6 (\"Buy\"): no symbol or security name.");
}

// ---------------------------------------------------------------- signs

TEST_CASE("Brokerage CSV: signs of amounts and quantities") {
    auto itemsOf = [](const std::string& rows) {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Commission,Amount\n" + rows;
        auto d = detect(csv);
        REQUIRE(tradesMapped(d.mapping));
        auto p = parse(csv, d.mapping);
        for (auto& r : p.rows) CHECK(r.ok());
        return toInvStatement(p).items;
    };
    SECTION("buys: the amount negative, positive or missing") {
        auto items = itemsOf(
            "09/04/2026,Buy,AAPL,10,150.00,4.95,-1504.95\n"
            "09/05/2026,Buy,AAPL,10,150.00,4.95,1504.95\n"
            "09/06/2026,Buy,AAPL,10,150.00,4.95,\n");
        REQUIRE(items.size() == 3);
        for (auto& it : items) {
            CHECK(it.action == InvAction::Buy);
            CHECK(it.qty == Q(10));
            CHECK(it.price == P(15000));
            CHECK(it.commission == Money(495));
            CHECK(it.total == Money(-150495));
            CHECK(it.problem.empty());
        }
    }
    SECTION("sales: the quantity negative or positive, the commission out of the proceeds") {
        auto items = itemsOf(
            "09/22/2026,Sell,AAPL,-12,175.00,4.95,2095.05\n"
            "09/23/2026,Sell,AAPL,12,175.00,4.95,2095.05\n"
            "09/24/2026,Sell,AAPL,-12,175.00,4.95,-2095.05\n");
        REQUIRE(items.size() == 3);
        for (auto& it : items) {
            CHECK(it.action == InvAction::Sell);
            CHECK(it.qty == Q(12));
            CHECK(it.total == Money(209505));
            CHECK(it.commission == Money(495));
        }
    }
    SECTION("the file's cash figure wins: no price, or a rounded one") {
        auto items = itemsOf(
            "09/04/2026,Buy,AAPL,10,,,-1504.95\n"
            "09/05/2026,Buy,VTI,3,33.333,,-100.00\n");
        REQUIRE(items.size() == 2);
        CHECK(items[0].price == priceOf(Money(150495), Q(10)));
        CHECK(items[0].total == Money(-150495));
        CHECK(items[1].total == Money(-10000));
        CHECK(items[1].commission == Money(10000) - valueOf(Q(3), 333330));
    }
    SECTION("income, fees and transfers take their sign from the action, transfers from the amount") {
        auto items = itemsOf(
            "09/01/2026,Transfer,,,,,10000.00\n"
            "09/02/2026,Transfer,,,,,-500.00\n"
            "09/03/2026,Dividend,VTI,,,,29.40\n"
            "09/05/2026,Fee,,,,,-25.00\n");
        REQUIRE(items.size() == 4);
        CHECK(items[0].action == InvAction::TransferIn);
        CHECK(items[0].total == Money(1000000));
        CHECK(items[1].action == InvAction::TransferOut);
        CHECK(items[1].total == Money(-50000));
        CHECK(items[1].amount == Money(50000));
        CHECK(items[2].total == Money(2940));
        // (a positive fee is a refund: left out, see the classification)
        CHECK(items[3].action == InvAction::Fee);
        CHECK(items[3].total == Money(-2500));
    }
    SECTION("flip signs turns the file's amounts round before they are read") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n09/01/2026,Transfer,,,,10000.00\n";
        auto d = detect(csv);
        d.mapping.flipSign = true;
        auto items = toInvStatement(parse(csv, d.mapping)).items;
        REQUIRE(items.size() == 1);
        CHECK(items[0].action == InvAction::TransferOut);
    }
}

TEST_CASE("Brokerage CSV: a reinvestment and its dividend row are one reinvestment") {
    SECTION("Schwab's Reinvest Dividend + Reinvest Shares") {
        auto st = statementOf(kSchwab);
        int reinvest = 0, dividends = 0;
        for (auto& it : st.items) {
            if (it.action == InvAction::Reinvest) {
                ++reinvest;
                CHECK(it.amount == Money(3000));
                CHECK(it.qty == 1176);
                CHECK(it.price == P(25510));
                CHECK(it.total.isZero());
                CHECK(it.incomeKind == "DIV");
            }
            dividends += it.action == InvAction::Dividend;
        }
        CHECK(reinvest == 1);
        CHECK(dividends == 1);  // the 09/29 one; the 09/25 one is in the reinvestment
        CHECK(st.items.size() == 7);
        CHECK(st.items.front().date == Date(20260901));  // oldest first
    }
    SECTION("Vanguard's capital gain, a sweep left out") {
        auto d = detect(kVanguard);
        auto p = parse(kVanguard, d.mapping);
        CHECK(p.errorRows == 1);  // the sweep
        auto st = toInvStatement(p);
        CHECK(st.notes.size() == 1);
        int cg = 0;
        for (auto& it : st.items) cg += it.action == InvAction::Dividend && it.incomeKind == "CGLONG";
        CHECK(cg == 1);
    }
    SECTION("a reinvestment with no dividend row took cash: it is the buy it was") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n09/25/2026,Reinvestment,VTI,0.1176,255.10,-30.00\n";
        auto d = detect(csv);
        auto p = parse(csv, d.mapping);
        REQUIRE(p.rows.size() == 1);
        CHECK(p.rows[0].inv == InvAction::Buy);
        CHECK_FALSE(p.rows[0].note.empty());
        auto st = toInvStatement(p);
        REQUIRE(st.items.size() == 1);
        CHECK(st.items[0].action == InvAction::Buy);
        CHECK(st.items[0].total == Money(-3000));
    }
    SECTION("a reinvestment with shares but no amount is income and shares in one step") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n09/25/2026,Reinvestment,VTI,0.1176,255.10,\n";
        auto st = statementOf(csv);
        REQUIRE(st.items.size() == 1);
        CHECK(st.items[0].action == InvAction::Reinvest);
        CHECK(st.items[0].amount == valueOf(1176, P(25510)));
    }
}

// ---------------------------------------------------------------- end to end

TEST_CASE("Brokerage CSV: brokerage_sep.csv gives the book the OFX statement gives") {
    Ledger l(":memory:");
    Id chk = newChecking(l);
    Id inv = newBrokerage(l);
    auto bytes = readFile(kData + "/brokerage_sep.csv");
    auto st = statementOf(bytes);
    CHECK(st.items.size() == 10);
    CHECK(st.notes.empty());
    CHECK(st.start == Date(20260901));
    CHECK(st.end == Date(20260929));
    for (auto& it : st.items) CHECK(it.fitid.rfind("csv:", 0) == 0);

    int64_t changes = totalChanges(l);
    auto plan = planInvImport(l, inv, st);
    CHECK(totalChanges(l) == changes);  // planning reads only
    CHECK(plan.count(InvImportAction::New) == 10);
    REQUIRE(plan.securities.size() == 3);
    CHECK(plan.securities[0].symbol == "VTI");
    CHECK(plan.securities[1].symbol == "AAPL");
    CHECK(plan.securities[2].symbol == "MSFT");
    for (auto& i : plan.items) CHECK(i.error.empty());
    CHECK(plan.items[0].otherAccountId == chk);

    auto res = applyInvImport(l, plan);
    CHECK(res.added == 10);
    CHECK(res.securitiesCreated == 3);
    checkBooksBalance(l);
    // the same figures as data/brokerage_sep.ofx (test_inv_import.cpp)
    auto p = portfolio(l, inv);
    CHECK(p.cash == Money(481970));
    auto* vti = holding(p, "VTI");
    auto* aapl = holding(p, "AAPL");
    auto* msft = holding(p, "MSFT");
    REQUIRE(vti);
    REQUIRE(aapl);
    REQUIRE(msft);
    CHECK(vti->qty == Q(20) + 1176);
    CHECK(vti->cost == Money(503000));
    CHECK(aapl->qty == Q(3));
    CHECK(aapl->cost == Money(48297));
    CHECK(msft->qty == Q(3));
    CHECK(msft->cost == Money(90000));
    CHECK(p.realized == Money(26812));
    CHECK(accountBalance(l, "Income:Dividends") == Money(-6330));
    CHECK(accountBalance(l, "Income:Interest") == Money(-125));
    CHECK(l.balance(chk) == Money(1000000));

    SECTION("re-importing the same file: every row is a duplicate, by its id") {
        int before = l.transactionCount();
        auto again = planInvImport(l, inv, statementOf(bytes));
        CHECK(again.count(InvImportAction::Duplicate) == 10);
        for (auto& i : again.items) {
            CHECK(i.matchedBy == "FITID");
            CHECK_FALSE(i.include);
        }
        auto r2 = applyInvImport(l, again);
        CHECK(r2.added == 0);
        CHECK(l.transactionCount() == before);
    }
    SECTION("the same rows exported again in another order keep their ids") {
        // the file oldest first: the same ids, so still duplicates
        auto d = detect(bytes);
        auto parsed = parse(bytes, d.mapping);
        std::string header = "Run Date,Action,Symbol,Description,Type,Quantity,Price ($),Commission ($),Fees ($),Accrued Interest ($),Amount ($),Settlement Date\n";
        std::string reversed = header;
        for (auto r = parsed.rows.rbegin(); r != parsed.rows.rend(); ++r) {
            std::string line;
            for (size_t i = 0; i < r->raw.size(); ++i) line += (i ? "," : "") + std::string("\"") + r->raw[i] + "\"";
            reversed += line + "\n";
        }
        auto again = planInvImport(l, inv, statementOf(reversed));
        CHECK(again.count(InvImportAction::Duplicate) == 10);
    }
    SECTION("the OFX of the same month after the CSV: entered already, so duplicates") {
        auto ofx = parseOfxInvestments(readFile(kData + "/brokerage_sep.ofx"));
        REQUIRE(ofx.size() == 1);
        auto again = planInvImport(l, inv, ofx[0]);
        // matched by date, action, security, shares and amount (the files' ids differ)
        CHECK(again.count(InvImportAction::New) == 0);
    }
}

TEST_CASE("Brokerage CSV: the cash only, for a mapping without an Action column") {
    Ledger l(":memory:");
    newChecking(l);
    Id inv = newBrokerage(l);
    std::string csv = "Date,Description,Amount\n09/01/2026,Deposit,1000.00\n09/02/2026,Fee,-10.00\n";
    TextOverrides o;
    o.investment = true;
    auto d = detect(csv, o);
    REQUIRE(d.mapping.investment);
    CHECK_FALSE(tradesMapped(d.mapping));
    auto p = parse(csv, d.mapping);
    CHECK(p.okRows == 2);
    auto plan = planCsvImport(l, inv, toStatement(p));
    CHECK(plan.count(OfxAction::New) == 2);
    applyOfxImport(l, plan);
    CHECK(l.balance(inv, std::nullopt, false) == Money(99000));
}

// ---------------------------------------------------------------- limits

TEST_CASE("Brokerage CSV: numbers beyond any statement and unreadable ones are errors, never 0") {
    std::string csv =
        "Date,Action,Symbol,Quantity,Price,Commission,Amount\n"
        "09/01/2026,Buy,AAPL,2000000000,1.00,,-1.00\n"           // more than a billion shares
        "09/02/2026,Buy,AAPL,10,20000000,,-1.00\n"              // ten million a share and more
        "09/03/2026,Buy,AAPL,10,1E5,,-1.00\n"                   // not a number this app reads
        "09/04/2026,Dividend,AAPL,,,,999999999999999\n"         // beyond kMaxImportCents
        "09/05/2026,Buy,AAPL,10,15.00,99999999999999999,\n"     // a commission beyond any
        "09/06/2026,Buy,AAPL,900000000,9000000,,\n"             // shares x price beyond any amount
        "09/07/2026,Sell,AAPL,10,1.00,50.00,\n"                 // fees larger than the sale
        "09/08/2026,Buy,AAPL,10,15.00,,-150.00\n";              // fine
    auto d = detect(csv);
    REQUIRE(tradesMapped(d.mapping));
    auto p = parse(csv, d.mapping);
    CHECK(p.okRows == 1);
    CHECK(p.errorRows == 7);
    for (size_t i = 0; i + 1 < p.rows.size(); ++i) {
        CHECK_FALSE(p.rows[i].ok());
        CHECK_FALSE(p.rows[i].inv);
    }
    CHECK(p.rows[0].errors[0].message == "Too large");
    CHECK(p.rows[1].errors[0].message == "Too large");
    CHECK(p.rows[2].errors[0].message == "Not a number");
    CHECK(p.rows[3].errors[0].message == "Amount too large");
    auto st = toInvStatement(p);
    REQUIRE(st.items.size() == 1);
    CHECK(st.items[0].total == Money(-15000));
    CHECK(st.notes.size() == 7);
}

TEST_CASE("Brokerage CSV: the row limit and the securities limit") {
    SECTION("more rows than any statement") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n";
        csv.reserve(kMaxImportItems * 40);
        for (size_t i = 0; i <= kMaxImportItems; ++i) csv += "09/01/2026,Dividend,AAPL,,,1.00\n";
        Mapping m;
        m.investment = true;
        m.roles = {Role::Date, Role::Action, Role::Symbol, Role::Quantity, Role::Price, Role::Amount};
        CHECK_THROWS_AS(parse(csv, m), std::runtime_error);
    }
    SECTION("more securities than any statement") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n";
        for (size_t i = 0; i <= kMaxImportSecurities; ++i) csv += "09/01/2026,Dividend,S" + std::to_string(i) + ",,,1.00\n";
        auto d = detect(csv);
        auto p = parse(csv, d.mapping);
        CHECK_THROWS_AS(toInvStatement(p), std::runtime_error);
    }
    SECTION("a line longer than any real row") {
        std::string csv = "Date,Action,Symbol,Quantity,Price,Amount\n09/01/2026,Buy,AAPL,1,1.00,-1.00,\"" +
                          std::string(kMaxImportLineBytes + 10, 'x') + "\"\n";
        CHECK_THROWS_AS(detect(csv), std::runtime_error);
    }
}

TEST_CASE("Brokerage CSV: pairing reinvestments stays fast on a huge crafted file") {
    // 60,000 reinvestments with no dividend, and 60,000 dividends of other days: comparing every
    // row with every other used to take minutes
    std::string csv = "Run Date,Action,Symbol,Quantity,Price,Amount\n";
    for (int i = 0; i < 60000; ++i) csv += "09/01/2026,REINVESTMENT,AAA,1,10,-10.00\n";
    for (int i = 0; i < 60000; ++i) csv += "09/02/2026,DIVIDEND RECEIVED,AAA,,,10.00\n";
    csv += "09/03/2026,DIVIDEND RECEIVED,BBB,,,5.00\n09/03/2026,REINVESTMENT,BBB,0.5,10,-5.00\n";
    auto t0 = std::chrono::steady_clock::now();
    auto det = csv::detect(csv);
    auto p = csv::parse(csv, det.mapping);
    auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(secs < 20);
    // the real pair still pairs
    bool paired = false;
    for (auto& r : p.rows)
        if (r.symbol == "BBB" && r.pairedWith >= 0) paired = true;
    CHECK(paired);
}
