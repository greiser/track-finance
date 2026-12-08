#include "Screenshot.h"

#include <wx/msw/wrapwin.h>

#include <wx/app.h>
#include <wx/bitmap.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/dcscreen.h>
#include <wx/filename.h>
#include <wx/timer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include "AccountDialogs.h"
#include "Attach.h"
#include "BudgetDialogs.h"
#include "Budgets.h"
#include "CategoryDialogs.h"
#include "CategoryOps.h"
#include "Help.h"
#include "DateField.h"
#include "Export.h"
#include "ExportPrint.h"
#include "Find.h"
#include "Invest.h"
#include "InvestDialogs.h"
#include "MainFrame.h"
#include "OfxImport.h"
#include "QuoteDialogs.h"
#include "Reports.h"
#include "ScheduleDialogs.h"
#include "Theme.h"
#include "TransferDialogs.h"
#include "ViewBase.h"
#include "views/LotsView.h"
#include "views/ReportView.h"

namespace shot {

bool resolve(const std::string& view, const std::string& stateOverride, AppContext& ctx, NavRequest& r) {
    r = NavRequest();
    if (view == "accounts" || view == "about") r.view = ViewId::Accounts;  // about: the About card over Accounts
    else if (view == "register") { r.view = ViewId::Register; r.state = "top"; }
    else if (view == "register_entry") { r.view = ViewId::Register; r.state = "entry"; }
    else if (view == "register_calendar") { r.view = ViewId::Register; r.state = "calendar"; }
    else if (view == "register_attach") { r.view = ViewId::Register; r.state = "attach_hover"; }
    else if (view == "attach") { r.view = ViewId::Register; r.state = "attach"; }
    else if (view == "attachments") { r.view = ViewId::Attachments; }
    else if (view == "register_scheduled") {
        // Checking with the next 30 days of scheduled transactions shown (in-memory copy only)
        r.view = ViewId::Register;
        r.state = "top";
        schedui::AddShotLoan(*ctx.ledger);
        ctx.ledger->setMeta("register_show_scheduled", "1");
    }
    else if (view == "budget" || view == "budget_list" || view == "budget_new" || view == "budget_compare") {
        // the fixture's "2026 Budget" (active, unchanged) plus, in memory only, "Lean 2026" and
        // "2027 draft"; budget_list / budget_new open the manager / the New budget form over it
        r.view = ViewId::Budget;
        budgetui::AddShotBudgets(*ctx.ledger, ctx.today);
        if (view == "budget_compare") {
            if (auto lean = tf::findBudget(*ctx.ledger, "Lean 2026")) ctx.ledger->setMeta("budget_compare", std::to_string(lean->id));
        }
    }
    else if (view == "reports_spending") { r.view = ViewId::Reports; r.state = "spending"; }
    else if (view == "reports_income") { r.view = ViewId::Reports; r.state = "income_expense"; }
    else if (view == "reports_networth") { r.view = ViewId::Reports; r.state = "networth"; }
    else if (view == "reports_home") {
        // Reports home with (in-memory copy only) three saved reports, "Food by month" selected
        r.view = ViewId::ReportsHome;
        r.state = "select=Food by month";
        auto& L = *ctx.ledger;
        if (tf::savedReports(L).empty()) {
            auto idOf = [&](const char* n) { auto a = L.findAccount(n); return a ? a->id : tf::kNoId; };
            tf::ReportSpec food = tf::defaultReportSpec(tf::ReportKind::Transactions);
            for (const char* n : {"Expenses:Food:Dining Out", "Expenses:Food:Groceries"})
                if (tf::Id id = idOf(n)) food.categories.push_back(id);
            food.groupBy = tf::GroupBy::Month;
            tf::ReportSpec q3 = tf::defaultReportSpec(tf::ReportKind::IncomeStatement);
            q3.period = tf::PeriodPreset::Custom;
            q3.from = tf::Date(20260701);
            q3.to = tf::Date(20260930);
            q3.compare = tf::CompareMode::PreviousPeriod;
            tf::ReportSpec chk = tf::defaultReportSpec(tf::ReportKind::CashFlow);
            if (tf::Id id = idOf("Assets:Checking")) chk.accounts.push_back(id);
            chk.period = tf::PeriodPreset::LastQuarter;
            tf::insertReport(L, tf::SavedReport{tf::kNoId, "Food by month", food, 1, 20260915});
            tf::insertReport(L, tf::SavedReport{tf::kNoId, "Q3 vs Q2 income statement", q3, 2, 20260920});
            tf::insertReport(L, tf::SavedReport{tf::kNoId, "Checking cash flow", chk, 3, 20260928});
        }
    }
    else if (view == "report_pnl" || view == "report_drill" || view == "export" || view == "print_preview") { r.view = ViewId::Report; r.state = "pnl"; }
    else if (view == "check_print") {
        // Checking with two checks marked "Print" (in memory only): 1,234.56 to ACME Plumbing, 87.05
        r.view = ViewId::Register;
        r.state = "top";
        checkui::AddShotChecks(*ctx.ledger);
        if (auto* chk = ctx.ledger->findAccount("Assets:Checking")) r.accountId = chk->id;
    }
    else if (view == "report_custom" || view == "report_save") { r.view = ViewId::Report; r.state = "custom"; }
    else if (view.rfind("report_", 0) == 0 && tf::reportKindFromKey(view.substr(7))) {
        // any standard report with its standard options: report_<kind key>, e.g. report_balance_sheet
        r.view = ViewId::Report;
        r.state = wxString::FromUTF8("kind=" + view.substr(7));
    }
    else if (view == "import") { r.view = ViewId::Import; r.state = "preview"; }
    else if (view == "csv_map" || view == "csv_review") { r.view = ViewId::Import; r.state = view; }
    // the review of data/visa_sep.ofx with its Cancel button; a brokerage OFX into the fixture's Brokerage
    else if (view == "import_cancel" || view == "import_brokerage") { r.view = ViewId::Import; r.state = view; }
    // data/brokerage_sep.csv into the fixture's Brokerage: the brokerage column mapping, its review
    else if (view == "import_brokerage_csv" || view == "import_brokerage_csv_review") { r.view = ViewId::Import; r.state = view; }
    else if (view == "transfer" || view == "pay_card") {
        // transfer: the Transfer form from the Checking register (500.00 to the card);
        // pay_card: the credit card header's Pay card (the balance owed, from Checking)
        r.view = ViewId::Register;
        r.state = "top";
        if (auto* a = ctx.ledger->findAccount(view == "transfer" ? "Assets:Checking" : "Liabilities:Credit Card")) r.accountId = a->id;
    }
    else if (view == "credit_header") {
        // the fixture's credit card register: limit, available, utilization, APR in the header
        r.view = ViewId::Register;
        r.state = "top";
        if (auto* card = ctx.ledger->findAccount("Liabilities:Credit Card")) r.accountId = card->id;
    }
    else if (view == "account_new" || view == "account_new_property" || view == "account_edit" || view == "account_close" || view == "account_edit_credit") {
        // The Accounts screen behind a dialog (opened by run() once the screen has painted).
        r.view = ViewId::Accounts;
        if (view == "account_edit_credit") {
            if (auto* card = ctx.ledger->findAccount("Liabilities:Credit Card")) r.accountId = card->id;
        } else if (view != "account_new" && view != "account_new_property") {
            if (auto* sav = ctx.ledger->findAccount("Assets:Savings")) r.accountId = sav->id;
        }
    }
    else if (view == "categories" || view == "category_delete" || view == "tax_summary") {
        r.view = ViewId::Categories;
        // categories: Health expanded, Medical (a Schedule A line) selected;
        // category_delete: Food expanded, Groceries selected behind the dialog
        r.state = view == "categories" ? "reference" : "groceries";
    } else if (view == "category_new") {
        // Pre-step: an expense category "Side Gig Costs" (in-memory copy only), selected, so the
        // form adds "Advertising" as its subcategory, mapped to Schedule C line 8.
        r.view = ViewId::Categories;
        tf::CategorySpec gig;
        gig.name = "Side Gig Costs";
        gig.description = "Weekend photography business";
        if (!ctx.ledger->findAccount("Expenses:Side Gig Costs")) r.accountId = tf::createCategory(*ctx.ledger, gig);
    }
    else if (view == "holdings" || view == "holding_buy" || view == "holding_sell" || view == "holding_buy_calendar") {
        // The fixture's brokerage account. holding_sell first records the reference task up to
        // the sale (in memory only): buy 10 AAPL at 150.00 + 4.95, 20 VTI at 220.00, AAPL priced
        // 175.00 on 10/05, a 30.00 VTI dividend.
        r.view = ViewId::Holdings;
        auto* found = ctx.ledger->findAccount("Assets:Brokerage");
        if (!found) return false;
        const tf::Id acct = found->id;  // (account pointers do not survive adding accounts)
        r.accountId = acct;
        if (view == "holding_sell" && !tf::findSecurity(*ctx.ledger, "AAPL")) {
            auto& L = *ctx.ledger;
            tf::Security s;
            s.symbol = "AAPL";
            tf::Id aapl = tf::createSecurity(L, s);
            tf::Id vti = tf::findSecurity(L, "VTI")->id;
            auto trade = [&](tf::Id sec, const char* q, const char* p, int64_t comm, int ymd) {
                tf::InvTxn t;
                t.accountId = acct;
                t.action = tf::InvAction::Buy;
                t.securityId = sec;
                t.qty = *tf::parseQty(q);
                t.price = *tf::parsePrice(p);
                t.commission = tf::Money(comm);
                t.date = tf::Date(ymd);
                tf::recordInvTxn(L, t, true);
            };
            trade(aapl, "10", "150.00", 495, 20261001);
            trade(vti, "20", "220.00", 0, 20261002);
            tf::setPrice(L, aapl, tf::Date(20261005), *tf::parsePrice("175.00"));
            tf::InvTxn d;
            d.accountId = acct;
            d.action = tf::InvAction::Dividend;
            d.securityId = vti;
            d.amount = tf::Money(3000);
            d.date = tf::Date(20261006);
            tf::recordInvTxn(L, d, true);
        }
    }
    else if (view == "quotes_update" || view == "price_history" || view == "quote_settings") {
        // The Brokerage holdings behind the card, after (in memory only, no network) a fixed
        // online update on 09/30/2026: 5 fixture securities updated, an added 401(k) fund with
        // an unknown symbol. price_history first adds a year of VTI daily closes.
        r.view = ViewId::Holdings;
        auto* found = ctx.ledger->findAccount("Assets:Brokerage");
        if (!found) return false;
        r.accountId = found->id;
        if (view == "price_history") quoteui::AddShotHistory(*ctx.ledger);
        // --state kept: VTI's 09/30 price was typed by hand first (302.00); the update keeps it
        if (view == "quotes_update" && stateOverride == "kept")
            if (auto vti = tf::findSecurity(*ctx.ledger, "VTI")) tf::setPrice(*ctx.ledger, vti->id, tf::Date(20260930), 3020000);
        quoteui::AddShotQuotes(*ctx.ledger, ctx);
    }
    else if (view == "lots" || view == "lots_reassign") {
        // MSFT in the fixture's Brokerage with (in memory only) two more lots: 6 shares brought in
        // from another broker on 11/18/2024 (cost basis 2,250.00, long term now) and 8 bought at
        // 445.20 + 4.95 on 05/14/2026; the fixture's 09/12/2026 sale of 4 then takes, first in first
        // out, 4 of the 2024 lot (partially sold). lots_reassign opens the sale's lots card with the
        // newest lot used instead.
        auto& L = *ctx.ledger;
        auto* found = L.findAccount("Assets:Brokerage");
        auto msft = tf::findSecurity(L, "MSFT");
        if (!found || !msft) return false;
        const tf::Id acct = found->id;
        auto h = tf::findHoldingAccount(L, acct, msft->id);
        if (!h) return false;
        if (tf::holdingLots(L, *h).lots.size() < 2) {
            tf::InvTxn add;
            add.accountId = acct;
            add.action = tf::InvAction::AddShares;
            add.securityId = msft->id;
            add.qty = *tf::parseQty("6");
            add.amount = tf::Money(225000);
            add.date = tf::Date(20241118);
            add.memo = "Moved from the old broker";
            tf::recordInvTxn(L, add, true);
            tf::InvTxn buy;
            buy.accountId = acct;
            buy.action = tf::InvAction::Buy;
            buy.securityId = msft->id;
            buy.qty = *tf::parseQty("8");
            buy.price = *tf::parsePrice("445.20");
            buy.commission = tf::Money(495);
            buy.date = tf::Date(20260514);
            tf::recordInvTxn(L, buy, true);
        }
        r.view = ViewId::Lots;
        r.accountId = *h;
        r.state = "default";
    }
    else if (view == "journal") {
        // Tools > General Journal for September 2026, the mid-month paycheck selected
        r.view = ViewId::Journal;
        r.state = "month=202609,select=Northwind Analytics";
    }
    else if (view == "register_journal" || view == "register_autosplit") {
        // Checking as a transaction journal with the latest paycheck (7 lines) edited inline;
        // register_autosplit: auto-split with that paycheck selected and open
        r.view = ViewId::Register;
        r.state = view == "register_journal" ? "journal" : "autosplit";
        if (auto* chk = ctx.ledger->findAccount("Assets:Checking")) r.accountId = chk->id;
    }
    else if (view == "find" || view == "find_results") {
        // the reference search: "insurance", 10.00 to 200.00, 2026 to date, all accounts
        r.view = ViewId::Find;
        r.state = view == "find" ? "builder" : "results";
    } else if (view == "find_saved") {
        // Pre-step (in-memory copy only): four saved searches, then "Uncleared over 100" opened.
        r.view = ViewId::Find;
        r.state = "saved";
        auto& L = *ctx.ledger;
        if (tf::savedSearches(L).empty()) {
            auto idOf = [&](const char* n) { auto a = L.findAccount(n); return a ? a->id : tf::kNoId; };
            tf::FindSpec ins;
            ins.current().text = "insurance";
            ins.current().amountOp = tf::AmountOp::Between;
            ins.current().amountA = tf::Money(1000);
            ins.current().amountB = tf::Money(20000);
            ins.current().datePreset = tf::DatePreset::YearToDate;
            tf::FindSpec unc;
            unc.current().uncleared = true;
            unc.current().amountOp = tf::AmountOp::Greater;
            unc.current().amountA = tf::Money(10000);
            for (const char* n : {"Assets:Checking", "Liabilities:Credit Card"})
                if (tf::Id id = idOf(n)) unc.current().accounts.push_back(id);
            tf::FindSpec dining;
            if (tf::Id id = idOf("Expenses:Food:Dining Out")) dining.current().categories.push_back(id);
            else dining.current().text = "dining";
            dining.current().datePreset = tf::DatePreset::ThisYear;
            tf::FindSpec big;
            big.current().amountOp = tf::AmountOp::Greater;
            big.current().amountA = tf::Money(100000);
            big.current().kindTransfer = true;
            big.current().matchAny = false;
            tf::insertSearch(L, tf::SavedSearch{tf::kNoId, "Insurance 2026", ins, 1});
            tf::Id shown = tf::insertSearch(L, tf::SavedSearch{tf::kNoId, "Uncleared over 100", unc, 2});
            tf::insertSearch(L, tf::SavedSearch{tf::kNoId, "Dining out this year", dining, 3});
            tf::insertSearch(L, tf::SavedSearch{tf::kNoId, "Transfers over 1,000", big, 4});
            r.searchId = shown;
        }
    }
    else if (view == "schedules" || view == "schedule_edit" || view == "schedule_due") {
        // The fixture's bills, paycheck, transfers and subscriptions, plus (in-memory copy only)
        // a car loan with its first payment overdue. schedules: the loan selected, with its
        // principal / interest split; schedule_edit: the semi-monthly paycheck in the editor;
        // schedule_due: the due panel.
        r.view = ViewId::Schedules;
        schedui::AddShotLoan(*ctx.ledger);
        r.state = view == "schedules" ? "loan" : "selected";
    }
    else if (view == "reconcile") {
        r.view = ViewId::Reconcile;
        // Pre-step: import the September statement so the reconcile screen shows a realistic,
        // bank-matched state (operates on the in-memory copy; the --db file is never modified).
        wxString ofx = wxFileName(ctx.dataDir, "checking_sep.ofx").GetFullPath();
        if (wxFileExists(ofx)) {
            auto sts = tf::parseOfxFile(theme::s8(ofx));
            if (auto acct = tf::findAccountForStatement(*ctx.ledger, sts.front())) {
                tf::applyOfxImport(*ctx.ledger, tf::planOfxImport(*ctx.ledger, *acct, sts.front()));
                r.accountId = *acct;
            }
        }
    } else {
        return false;
    }
    if (!stateOverride.empty()) r.state = stateOverride;
    return true;
}

wxImage captureClient(wxWindow* win) {
    HWND hwnd = static_cast<HWND>(win->GetHWND());
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return wxImage();
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    // PW_CLIENTONLY | PW_RENDERFULLCONTENT: works even if partially occluded.
    BOOL ok = PrintWindow(hwnd, mem, 0x1 | 0x2);
    if (!ok) {
        POINT pt{0, 0};
        ClientToScreen(hwnd, &pt);
        BitBlt(mem, 0, 0, w, h, screen, pt.x, pt.y, SRCCOPY);
    }
    SelectObject(mem, old);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    GetDIBits(mem, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    wxImage img(w, h, false);
    unsigned char* dst = img.GetData();
    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
        dst[i * 3 + 0] = px[i * 4 + 2];
        dst[i * 3 + 1] = px[i * 4 + 1];
        dst[i * 3 + 2] = px[i * 4 + 0];
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return img;
}

wxImage captureWindow(wxWindow* win) {
    HWND hwnd = static_cast<HWND>(win->GetHWND());
    RECT rc;
    GetWindowRect(hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return wxImage();
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    PrintWindow(hwnd, mem, 0x2);  // PW_RENDERFULLCONTENT, whole window
    SelectObject(mem, old);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    GetDIBits(mem, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    wxImage img(w, h, false);
    unsigned char* dst = img.GetData();
    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
        dst[i * 3 + 0] = px[i * 4 + 2];
        dst[i * 3 + 1] = px[i * 4 + 1];
        dst[i * 3 + 2] = px[i * 4 + 0];
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return img;
}

namespace {
// Pastes a top-level dialog onto the captured frame image where it sits on screen, the way
// the desktop compositor shows it: rounded corners (Windows 11) and a soft drop shadow.
void compositeDialog(wxImage& base, wxWindow* frame, wxWindow* dlg) {
    wxImage d = captureWindow(dlg);
    if (!d.IsOk()) return;
    HWND fh = static_cast<HWND>(frame->GetHWND());
    POINT o{0, 0};
    ClientToScreen(fh, &o);
    wxPoint p = dlg->GetScreenPosition();
    int ox = p.x - o.x, oy = p.y - o.y;
    const int W = base.GetWidth(), H = base.GetHeight(), dw = d.GetWidth(), dh = d.GetHeight();
    unsigned char* b = base.GetData();
    const unsigned char* s = d.GetData();
    const double radius = 8.0;
    // shadow: darken with a smooth falloff around the (rounded) card, offset downwards
    const int spread = 22, dy = 8;
    for (int y = oy - spread + dy; y < oy + dh + spread + dy; ++y) {
        if (y < 0 || y >= H) continue;
        for (int x = ox - spread; x < ox + dw + spread; ++x) {
            if (x < 0 || x >= W) continue;
            double cx = std::clamp<double>(x, ox + radius, ox + dw - radius);
            double cy = std::clamp<double>(y - dy, oy + radius, oy + dh - radius);
            double dist = std::hypot(x - cx, (y - dy) - cy) - radius;
            if (dist < 0) dist = 0;
            double a = 0.30 * std::exp(-(dist * dist) / (2.0 * 9.0 * 9.0));
            if (a < 0.002) continue;
            unsigned char* q = b + (static_cast<size_t>(y) * W + x) * 3;
            for (int k = 0; k < 3; ++k) q[k] = static_cast<unsigned char>(q[k] * (1 - a));
        }
    }
    for (int y = 0; y < dh; ++y) {
        int by = oy + y;
        if (by < 0 || by >= H) continue;
        for (int x = 0; x < dw; ++x) {
            int bx = ox + x;
            if (bx < 0 || bx >= W) continue;
            // coverage of the rounded rect at this pixel (1px anti-aliasing)
            double cx = std::clamp<double>(x + 0.5, radius, dw - radius);
            double cy = std::clamp<double>(y + 0.5, radius, dh - radius);
            double dist = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
            double cov = std::clamp(radius + 0.5 - dist, 0.0, 1.0);
            if (cov <= 0) continue;
            unsigned char* q = b + (static_cast<size_t>(by) * W + bx) * 3;
            const unsigned char* sp = s + (static_cast<size_t>(y) * dw + x) * 3;
            for (int k = 0; k < 3; ++k) q[k] = static_cast<unsigned char>(q[k] * (1 - cov) + sp[k] * cov + 0.5);
        }
    }
}

class ShotTimer : public wxTimer {
public:
    ShotTimer(MainFrame* f, std::string out, int* code) : frame_(f), out_(std::move(out)), code_(code) {}
    std::function<wxWindow*()> pre;  // runs once the view has painted (opens a dialog); then capture later
    void Notify() override {
        if (pre) {
            dialog_ = pre();
            pre = nullptr;
            wxTheApp->ProcessPendingEvents();
            StartOnce(700);
            return;
        }
        frame_->Raise();
        frame_->Refresh();
        frame_->Update();
        if (dialog_) { dialog_->Refresh(); dialog_->Update(); }
        wxTheApp->ProcessPendingEvents();
        wxImage img = captureClient(frame_);
        if (img.IsOk() && dialog_) compositeDialog(img, frame_, dialog_);
        // the register's attachment preview popup
        if (wxWindow* hov = attachui::HoverCard::Shown(); img.IsOk() && hov) {
            hov->Refresh();
            hov->Update();
            compositeDialog(img, frame_, hov);
        }
        // an open date calendar is its own top-level popup, above the frame and any dialog
        if (wxWindow* cal = DateField::ShownPopup(); img.IsOk() && cal) {
            cal->Refresh();
            cal->Update();
            compositeDialog(img, frame_, cal);
        }
        bool ok = img.IsOk() && img.SaveFile(wxString::FromUTF8(out_), wxBITMAP_TYPE_PNG);
        if (ok) std::printf("shot=%s size=%dx%d\n", out_.c_str(), img.GetWidth(), img.GetHeight());
        else std::fprintf(stderr, "capture/save failed: %s\n", out_.c_str());
        std::fflush(stdout);
        *code_ = ok ? 0 : 1;
        frame_->Close(true);
        delete this;
    }

private:
    MainFrame* frame_;
    std::string out_;
    int* code_;
    wxWindow* dialog_ = nullptr;
};
}  // namespace

void run(MainFrame* frame, AppContext& ctx, const std::string& view, const std::string& state, const std::string& out, int* exitCode) {
    NavRequest req;
    // the book is loaded into memory: printed and exported headers name the file it came from
    if (!ctx.shotSourcePath.empty() && ctx.ledger->meta("display_name").empty()) {
        wxFileName fn(wxString::FromUTF8(ctx.shotSourcePath));
        ctx.ledger->setMeta("display_name", theme::s8(fn.GetName()));
    }
    if (!resolve(view, state, ctx, req)) {
        std::fprintf(stderr, "unknown --shot view '%s'\n", view.c_str());
        *exitCode = 2;
        frame->Close(true);
        return;
    }
    // resolve() may have changed the ledger (pre-step): refresh sidebar/views before navigating.
    frame->OnLedgerChanged();
    frame->NavigateTo(req);  // applies req.state
    frame->Layout();
    auto* t = new ShotTimer(frame, out, exitCode);
    if (view == "category_new" || view == "category_delete" || view == "tax_summary") {
        t->pre = [frame, &ctx, view] { return catui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "holding_buy" || view == "holding_sell" || view == "holding_buy_calendar") {
        t->pre = [frame, &ctx, view] { return invui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "quotes_update" || view == "price_history" || view == "quote_settings") {
        t->pre = [frame, &ctx, view] { return quoteui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "budget_list" || view == "budget_new") {
        t->pre = [frame, &ctx, view] { return budgetui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "schedule_edit" || view == "schedule_due") {
        t->pre = [frame, &ctx, view] { return schedui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "export" || view == "print_preview") {
        t->pre = [frame, &ctx, view] {
            tf::TableDoc d;
            if (!frame->View(ViewId::Report)->BuildExportDoc(d)) return static_cast<wxWindow*>(nullptr);
            return exportui::ShowForShot(frame, ctx, d, wxString::FromUTF8(view));
        };
        t->StartOnce(450);
        return;
    }
    if (view == "attach") {
        t->pre = [frame, &ctx] { return attachui::ShowForShot(frame, ctx, "attach"); };
        t->StartOnce(450);
        return;
    }
    if (view == "register_attach") {
        t->StartOnce(900);  // the hover preview opens after layout
        return;
    }
    if (view == "about") {
        t->pre = [frame] { return helpui::ShowAboutForShot(frame); };
        t->StartOnce(450);
        return;
    }
    if (view == "transfer" || view == "pay_card") {
        t->pre = [frame, &ctx, view] { return xferui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    if (view == "check_print") {
        t->pre = [frame, &ctx] {
            auto* chk = ctx.ledger->findAccount("Assets:Checking");
            return checkui::ShowForShot(frame, ctx, chk ? chk->id : tf::kNoId);
        };
        t->StartOnce(450);
        return;
    }
    if (view == "lots_reassign") {
        t->pre = [frame] { return static_cast<LotsView*>(frame->View(ViewId::Lots))->ShowForShot("use_last"); };
        t->StartOnce(450);
        return;
    }
    if (view == "register_journal" || view == "journal") {
        t->StartOnce(800);  // the inline editor is placed after layout
        return;
    }
    if (view == "report_drill" || view == "report_save") {
        t->pre = [frame, view] {
            auto* rv = static_cast<ReportView*>(frame->View(ViewId::Report));
            return rv->ShowForShot(view == "report_drill" ? "drill" : "save");
        };
        t->StartOnce(450);
        return;
    }
    if (view.rfind("account_", 0) == 0) {
        t->pre = [frame, &ctx, view] { return acctui::ShowForShot(frame, ctx, view); };
        t->StartOnce(450);
        return;
    }
    t->StartOnce(600);
}

}  // namespace shot
