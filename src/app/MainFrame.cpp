#include "MainFrame.h"

#include <wx/msw/wrapwin.h>
#include <wx/eventfilter.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/filefn.h>
#include <wx/iconbndl.h>
#include <wx/log.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/statusbr.h>

#include "AccountDialogs.h"
#include "BudgetDialogs.h"
#include "CategoryDialogs.h"
#include "InvestDialogs.h"
#include "QuoteDialogs.h"
#include "TransferDialogs.h"
#include "Help.h"
#include "Invest.h"
#include "NavSidebar.h"
#include "Theme.h"
#include "Attach.h"
#include "views/AccountsView.h"
#include "views/AttachmentsView.h"
#include "views/BudgetView.h"
#include "views/CategoriesView.h"
#include "views/FindView.h"
#include "Find.h"
#include "views/HoldingsView.h"
#include "views/JournalView.h"
#include "views/LotsView.h"
#include "views/CsvMapPanel.h"
#include "views/ImportView.h"
#include "views/ReconcileView.h"
#include "views/RegisterView.h"
#include "views/SchedulesView.h"
#include "ScheduleDialogs.h"
#include "views/ReportsView.h"
#include "views/ReportView.h"
#include "views/ReportsHomeView.h"
#include "Reports.h"
#include "Export.h"
#include "ExportPrint.h"

namespace {
enum MenuIds {
    ID_IMPORT = wxID_HIGHEST + 1,
    ID_RECONCILE,
    ID_VIEW_BUDGET,
    ID_VIEW_REPORTS,
    ID_VIEW_ACCOUNTS,
    ID_VIEW_REGISTER,
    ID_VIEW_IMPORT,
    ID_ACCT_NEW,
    ID_ACCT_EDIT,
    ID_ACCT_CLOSE,
    ID_ACCT_DELETE,
    ID_VIEW_CATEGORIES,
    ID_CAT_LIST,
    ID_TAX_SUMMARY,
    ID_CAT_NEW,
    ID_INV_BUY,
    ID_INV_SELL,
    ID_INV_DIV,
    ID_INV_PRICES,
    ID_INV_NEW,
    ID_INV_ONLINE,
    ID_INV_HISTORY,
    ID_INV_QUOTE_SETTINGS,
    ID_FIND,
    ID_FIND_NEW,
    ID_FIND_SAVE,
    ID_FIND_RENAME,
    ID_FIND_DELETE,
    ID_CSV_PROFILES,
    ID_VIEW_SCHEDULES,
    ID_SCHED_LIST,
    ID_SCHED_NEW,
    ID_SCHED_LOAN,
    ID_SCHED_DUE,
    ID_SCHED_SHOW_IN_REG,
    ID_FIND_SAVED_FIRST,  // saved searches: ID_FIND_SAVED_FIRST + index (up to 50)
    ID_FIND_SAVED_LAST = ID_FIND_SAVED_FIRST + 49,
    ID_BUDGET_BASE,       // Budget menu: budgetui::AppendBudgetItems ids
    ID_BUDGET_LAST = ID_BUDGET_BASE + budgetui::kMenuSpan - 1,
    ID_REPORT_KIND_FIRST,  // Reports menu: one item per standard report (ReportKind 1..14)
    ID_REPORT_KIND_LAST = ID_REPORT_KIND_FIRST + 20,
    ID_REPORT_DASH_SPENDING,
    ID_REPORT_DASH_INCOME,
    ID_REPORT_DASH_NETWORTH,
    ID_REPORT_SAVE,
    ID_REPORT_SAVE_AS,
    ID_REPORT_RENAME,
    ID_REPORT_DUPLICATE,
    ID_REPORT_DELETE,
    ID_REPORT_OPTIONS,
    ID_EXPORT,
    ID_EXPORT_PDF,
    ID_EXPORT_QIF,
    ID_EXPORT_CSV_ALL,
    ID_EXPORT_ACCOUNTS,
    ID_PRINT_CHECKS,
    ID_ATTACH,
    ID_ATTACH_PASTE,
    ID_ATTACH_LINK,
    ID_TRANSFER,
    ID_ATTACH_LIST,
    ID_REG_BASIC,
    ID_REG_AUTOSPLIT,
    ID_REG_JOURNAL,
    ID_GENERAL_JOURNAL,
    ID_INV_LOTS,
    ID_HELP_GUIDE,
    ID_REPORT_SAVED_FIRST,  // saved reports: ID_REPORT_SAVED_FIRST + index (up to 50)
    ID_REPORT_SAVED_LAST = ID_REPORT_SAVED_FIRST + 49,
};
}

MainFrame::MainFrame(AppContext& ctx, const wxSize& clientSize)
    : wxFrame(nullptr, wxID_ANY, "Track Finance"), ctx_(ctx) {
    SetIcons(wxIconBundle("appicon", nullptr));  // every size in app.rc's icon, for title bar and Alt+Tab
    SetBackgroundColour(theme::colors().appBg);
    BuildMenu();
    auto* sb = CreateStatusBar(2);
    int widths[] = {-1, 220};
    sb->SetStatusWidths(2, widths);

    auto* root = new wxBoxSizer(wxHORIZONTAL);
    sidebar_ = new NavSidebar(this, ctx_);
    sidebar_->onNavigate = [this](const NavRequest& r) { NavigateTo(r); };
    root->Add(sidebar_, 0, wxEXPAND);

    book_ = new wxSimplebook(this);
    book_->SetBackgroundColour(theme::colors().appBg);
    auto add = [&](ViewId id, ViewBase* v) {
        pageIndex_[id] = static_cast<int>(book_->GetPageCount());
        views_[id] = v;
        book_->AddPage(v, v->Title());
    };
    add(ViewId::Budget, new BudgetView(book_, ctx_));
    add(ViewId::Reports, new ReportsView(book_, ctx_));
    add(ViewId::Accounts, new AccountsView(book_, ctx_));
    add(ViewId::Register, new RegisterView(book_, ctx_));
    add(ViewId::Import, new ImportView(book_, ctx_));
    add(ViewId::Reconcile, new ReconcileView(book_, ctx_));
    add(ViewId::Categories, new CategoriesView(book_, ctx_));
    add(ViewId::Holdings, new HoldingsView(book_, ctx_));
    add(ViewId::Find, new FindView(book_, ctx_));
    add(ViewId::Schedules, new SchedulesView(book_, ctx_));
    add(ViewId::ReportsHome, new ReportsHomeView(book_, ctx_));
    add(ViewId::Report, new ReportView(book_, ctx_));
    add(ViewId::Attachments, new AttachmentsView(book_, ctx_));
    add(ViewId::Lots, new LotsView(book_, ctx_));
    add(ViewId::Journal, new JournalView(book_, ctx_));
    root->Add(book_, 1, wxEXPAND);
    SetSizer(root);

    ctx_.navigate = [this](const NavRequest& r) { NavigateTo(r); };
    ctx_.setStatus = [this](const wxString& s) { SetStatusText(s, 0); };
    ctx_.cmds->onChange = [this] { OnLedgerChanged(); };

    SetClientSize(clientSize);
    // back from another app (a receipt moved or renamed in Explorer): re-check linked files
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& e) {
        if (e.GetActive() && !ctx_.screenshotMode)
            CallAfter([this] {
                if (auto* v = CurrentView()) v->RefreshExternal();
            });
        e.Skip();
    });
    sidebar_->Reload();
    RebuildFindMenu();
    RebuildBudgetMenu();
    RebuildReportsMenu();
    UpdateTitle();
}

void MainFrame::RebuildReportsMenu() {
    if (!reportsMenu_) return;
    while (reportsMenu_->GetMenuItemCount() > reportsFixedItems_) reportsMenu_->Destroy(reportsMenu_->FindItemByPosition(reportsFixedItems_));
    savedReportIds_.clear();
    auto all = tf::savedReports(*ctx_.ledger);
    reportsMenu_->AppendSeparator();
    if (all.empty()) {
        reportsMenu_->Append(ID_REPORT_SAVED_FIRST, "(No saved reports yet)")->Enable(false);
        return;
    }
    for (size_t i = 0; i < all.size() && i < 50; ++i) {
        wxString label = theme::u8(all[i].name);
        label.Replace("&", "&&");
        if (i < 9) label = wxString::Format("&%d  ", static_cast<int>(i) + 1) + label;
        reportsMenu_->Append(ID_REPORT_SAVED_FIRST + static_cast<int>(i), label);
        savedReportIds_.push_back(all[i].id);
    }
}

void MainFrame::RebuildBudgetMenu() {
    if (!budgetMenu_) return;
    while (budgetMenu_->GetMenuItemCount() > 0) budgetMenu_->Destroy(budgetMenu_->FindItemByPosition(0));
    budgetui::AppendBudgetItems(*budgetMenu_, ctx_, ID_BUDGET_BASE, true);
}

void MainFrame::RebuildFindMenu() {
    if (!findMenu_) return;
    while (findMenu_->GetMenuItemCount() > findFixedItems_) findMenu_->Destroy(findMenu_->FindItemByPosition(findFixedItems_));
    savedIds_.clear();
    auto all = tf::savedSearches(*ctx_.ledger);
    findMenu_->AppendSeparator();
    if (all.empty()) {
        findMenu_->Append(ID_FIND_SAVED_FIRST, "(No saved searches yet)")->Enable(false);
        return;
    }
    for (size_t i = 0; i < all.size() && i < 50; ++i) {
        wxString label = theme::u8(all[i].name);
        label.Replace("&", "&&");
        if (i < 9) label = wxString::Format("&%d  ", static_cast<int>(i) + 1) + label;
        findMenu_->Append(ID_FIND_SAVED_FIRST + static_cast<int>(i), label);
        savedIds_.push_back(all[i].id);
    }
}

void MainFrame::BuildMenu() {
    auto* file = new wxMenu;
    file->Append(wxID_NEW, "&New Book...\tCtrl+N");
    file->Append(wxID_OPEN, "&Open Book...\tCtrl+O");
    file->AppendSeparator();
    file->Append(ID_ACCT_NEW, "New &Account...\tCtrl+Shift+N");
    file->Append(ID_ACCT_EDIT, "&Edit Account...\tF2");
    file->Append(ID_ACCT_CLOSE, "&Close or Reopen Account...");
    file->Append(ID_ACCT_DELETE, "&Delete Account...");
    file->AppendSeparator();
    file->Append(ID_IMPORT, "&Import Statement, CSV or QIF...\tCtrl+I");
    file->Append(ID_CSV_PROFILES, "CSV Import &Profiles...");
    file->Append(ID_RECONCILE, "&Reconcile Account...\tCtrl+R");
    file->AppendSeparator();
    file->Append(ID_EXPORT, "&Export...\tCtrl+E");
    file->Append(ID_EXPORT_PDF, "Export as P&DF...\tCtrl+Alt+P");
    file->Append(ID_EXPORT_QIF, "Export Book to &QIF...");
    file->Append(ID_EXPORT_CSV_ALL, "Export All &Transactions to CSV...");
    file->Append(ID_EXPORT_ACCOUNTS, "Export Account &List to CSV...");
    file->Append(wxID_PRINT, "&Print...\tCtrl+P");
    file->Append(wxID_PREVIEW, "Print Pre&view...");
    file->Append(wxID_PAGE_SETUP, "Page Set&up...");
    file->Append(ID_PRINT_CHECKS, "Print C&hecks...\tCtrl+K");
    file->AppendSeparator();
    file->Append(wxID_EXIT, "E&xit");
    auto* edit = new wxMenu;
    edit->Append(wxID_UNDO, "&Undo\tCtrl+Z");
    edit->Append(wxID_REDO, "&Redo\tCtrl+Y");
    edit->AppendSeparator();
    edit->Append(ID_FIND, "&Find in All Accounts...\tCtrl+Shift+F");
    edit->AppendSeparator();
    edit->Append(ID_TRANSFER, "&Transfer Between Accounts...\tCtrl+Shift+M");
    edit->AppendSeparator();
    edit->Append(ID_ATTACH, "&Attach File to Transaction...\tCtrl+Shift+A");
    edit->Append(ID_ATTACH_PASTE, "&Paste as Attachment\tCtrl+Shift+V");
    edit->Append(ID_ATTACH_LINK, "&Link Document to Transaction...");
    auto* find = findMenu_ = new wxMenu;
    find->Append(ID_FIND_NEW, "&New Search");
    find->Append(ID_FIND_SAVE, "&Save Search...\tCtrl+Shift+S");
    find->Append(ID_FIND_RENAME, "&Rename Search...");
    find->Append(ID_FIND_DELETE, "&Delete Search");
    findFixedItems_ = find->GetMenuItemCount();
    auto* view = new wxMenu;
    view->Append(ID_VIEW_BUDGET, "&Budget\tCtrl+1");
    view->Append(ID_VIEW_REGISTER, "&Register\tCtrl+2");
    view->Append(ID_VIEW_ACCOUNTS, "&Accounts\tCtrl+3");
    view->Append(ID_VIEW_REPORTS, "R&eports Home\tCtrl+4");
    view->Append(ID_VIEW_IMPORT, "&Import\tCtrl+5");
    view->Append(ID_VIEW_CATEGORIES, "&Categories\tCtrl+6");
    view->Append(ID_VIEW_SCHEDULES, "Bills && &Income\tCtrl+7");
    view->AppendSeparator();
    view->AppendRadioItem(ID_REG_BASIC, "Basic &Ledger\tCtrl+Shift+1");
    view->AppendRadioItem(ID_REG_AUTOSPLIT, "A&uto-Split Ledger\tCtrl+Shift+2");
    view->AppendRadioItem(ID_REG_JOURNAL, "Transaction &Journal\tCtrl+Shift+3");
    view->AppendSeparator();
    view->AppendCheckItem(ID_SCHED_SHOW_IN_REG, "&Scheduled Transactions in Registers");
    auto* tools = new wxMenu;
    tools->Append(ID_CAT_LIST, "&Category List\tCtrl+Shift+C");
    tools->Append(ID_CAT_NEW, "&New Category...\tCtrl+Shift+G");
    tools->Append(ID_TAX_SUMMARY, "&Tax Summary...\tCtrl+Shift+T");
    tools->Append(ID_ATTACH_LIST, "&Attachments\tCtrl+8");
    tools->Append(ID_GENERAL_JOURNAL, "General &Journal\tCtrl+J");
    tools->AppendSeparator();
    tools->Append(ID_SCHED_LIST, "&Scheduled Transactions (Bills && Income)");
    tools->Append(ID_SCHED_NEW, "New Sc&hedule...");
    tools->Append(ID_SCHED_LOAN, "&Loan Payments...");
    tools->Append(ID_SCHED_DUE, "&Review Due Bills...\tCtrl+Shift+R");
    auto* inv = new wxMenu;
    inv->Append(ID_INV_BUY, "&Buy...\tCtrl+B");
    inv->Append(ID_INV_SELL, "&Sell...\tCtrl+Shift+B");
    inv->Append(ID_INV_DIV, "&Dividend...\tCtrl+Shift+D");
    inv->Append(ID_INV_NEW, "Reinvest and &Other Actions...\tCtrl+T");
    inv->AppendSeparator();
    inv->Append(ID_INV_ONLINE, "Update Prices &Online\tF9");
    inv->Append(ID_INV_PRICES, "Enter Prices by &Hand...\tCtrl+Shift+P");
    inv->Append(ID_INV_HISTORY, "Price Histor&y...\tCtrl+Shift+H");
    inv->Append(ID_INV_QUOTE_SETTINGS, "Online &Quote Settings...");
    inv->AppendSeparator();
    inv->Append(ID_INV_LOTS, "&Lots...\tCtrl+L");
    auto* rep = reportsMenu_ = new wxMenu;
    rep->Append(ID_VIEW_REPORTS + 0, "Reports &Home");
    rep->AppendSeparator();
    {
        // the standard reports by group, as on Reports home
        bool firstGroup = true;
        for (auto& g : tf::reportGroups()) {
            if (!firstGroup) rep->AppendSeparator();
            firstGroup = false;
            for (auto k : g.kinds) {
                wxString label = wxString(tf::reportKindName(k));
                label.Replace("&", "&&");
                if (k == tf::ReportKind::IncomeStatement) label = "&Income Statement (Profit && Loss)";
                else if (k == tf::ReportKind::BalanceSheet) label = "&Balance Sheet";
                else if (k == tf::ReportKind::Transactions) label = "&Transaction Report";
                else if (k == tf::ReportKind::CashFlow) label = "&Cash Flow";
                else if (k == tf::ReportKind::BudgetVsActual) label = "B&udget vs Actual";
                rep->Append(ID_REPORT_KIND_FIRST + static_cast<int>(k), label);
            }
            if (std::string(g.name) == "Charts") {
                rep->Append(ID_REPORT_DASH_SPENDING, "&Spending Dashboard");
                rep->Append(ID_REPORT_DASH_INCOME, "Income vs Expense Dashboard");
                rep->Append(ID_REPORT_DASH_NETWORTH, "&Net Worth Dashboard");
            }
        }
    }
    rep->AppendSeparator();
    rep->Append(ID_REPORT_OPTIONS, "Show or Hide &Options\tCtrl+Shift+O");
    rep->Append(ID_REPORT_SAVE, "&Save Report\tCtrl+S");
    rep->Append(ID_REPORT_SAVE_AS, "Save Report &As...");
    rep->Append(ID_REPORT_RENAME, "&Rename Saved Report...");
    rep->Append(ID_REPORT_DUPLICATE, "&Duplicate Saved Report");
    rep->Append(ID_REPORT_DELETE, "Delete Saved Report");
    reportsFixedItems_ = rep->GetMenuItemCount();
    auto* bar = new wxMenuBar;
    bar->Append(file, "&File");
    bar->Append(edit, "&Edit");
    bar->Append(view, "&View");
    budgetMenu_ = new wxMenu;
    bar->Append(budgetMenu_, "&Budget");
    bar->Append(rep, "&Reports");
    bar->Append(find, "Fi&nd");
    bar->Append(inv, "&Investments");
    bar->Append(tools, "&Tools");
    auto* help = new wxMenu;
    help->Append(ID_HELP_GUIDE, "&User Guide\tF1");
    help->AppendSeparator();
    help->Append(wxID_ABOUT, "&About Track Finance");
    bar->Append(help, "&Help");
    SetMenuBar(bar);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { helpui::OpenUserGuide(this); }, ID_HELP_GUIDE);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { helpui::ShowAbout(this); }, wxID_ABOUT);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
        if (e.CanVeto() && !ConfirmLeaveAll()) {
            e.Veto();
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { budgetui::HandleBudgetItem(e.GetId(), this, ctx_, ID_BUDGET_BASE); }, ID_BUDGET_BASE, ID_BUDGET_LAST);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnOpen(); }, wxID_OPEN);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnNew(); }, wxID_NEW);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnImport(); }, ID_IMPORT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { csvui::ManageProfiles(this, ctx_); }, ID_CSV_PROFILES);
    // Export & print: the current view's table (a report, register, find results, holdings, budget)
    auto viewDoc = [this](tf::TableDoc& d) {
        auto* v = CurrentView();
        return v && v->BuildExportDoc(d);
    };
    Bind(wxEVT_MENU, [this, viewDoc](wxCommandEvent&) {
        tf::TableDoc d;
        bool has = viewDoc(d);
        exportui::ExportDoc(this, ctx_, has ? &d : nullptr, has ? exportui::Target::ViewCsv : exportui::Target::BookQif);
    }, ID_EXPORT);
    // straight to the PDF target with the path filled in: Ctrl+Alt+P, Enter (not Ctrl+Shift+E:
    // GPU overlays such as AMD Software take Ctrl+Shift+letter hotkeys system-wide)
    Bind(wxEVT_MENU, [this, viewDoc](wxCommandEvent&) {
        tf::TableDoc d;
        if (viewDoc(d)) exportui::ExportDoc(this, ctx_, &d, exportui::Target::ViewPdf);
        else SetStatusText("Nothing to export as PDF on this screen: open a report, a register, the budget, holdings, accounts or find results.", 0);
    }, ID_EXPORT_PDF);
    Bind(wxEVT_MENU, [this, viewDoc](wxCommandEvent& e) {
        tf::TableDoc d;
        bool has = viewDoc(d);
        auto t = e.GetId() == ID_EXPORT_QIF ? exportui::Target::BookQif : e.GetId() == ID_EXPORT_CSV_ALL ? exportui::Target::BookCsv : exportui::Target::AccountList;
        exportui::ExportDoc(this, ctx_, has ? &d : nullptr, t);
    }, ID_EXPORT_QIF, ID_EXPORT_ACCOUNTS);
    auto printIt = [this, viewDoc](wxCommandEvent&) {
        tf::TableDoc d;
        if (viewDoc(d)) exportui::PrintDoc(this, ctx_, d);
        else SetStatusText("Nothing to print on this screen: open a report, a register, the budget, holdings, accounts or find results.", 0);
    };
    Bind(wxEVT_MENU, printIt, wxID_PRINT);
    Bind(wxEVT_MENU, printIt, wxID_PREVIEW);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { exportui::PageSetup(this, ctx_); }, wxID_PAGE_SETUP);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        tf::Id acct = (current_ == ViewId::Register || current_ == ViewId::Reconcile) ? currentAccount_ : tf::kNoId;
        checkui::PrintChecks(this, ctx_, acct);
    }, ID_PRINT_CHECKS);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        NavRequest r{ViewId::Reconcile, currentAccount_};
        NavigateTo(r);
    }, ID_RECONCILE);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Categories) { static_cast<CategoriesView*>(View(ViewId::Categories))->NewCategory(false); return; }
        tf::Id sel = SelectedAccount();
        auto* a = ctx_.ledger->account(sel);
        bool group = a && CurrentView() == View(ViewId::Accounts) && (!ctx_.ledger->children(sel).empty() || a->parentId == tf::kNoId);
        acctui::NewAccount(this, ctx_, group ? sel : tf::kNoId);
    }, ID_ACCT_NEW);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Categories) {
            static_cast<CategoriesView*>(View(ViewId::Categories))->EditSelected();
            return;
        }
        if (current_ == ViewId::Find) {
            static_cast<FindView*>(View(ViewId::Find))->EditSelected();
            return;
        }
        if (current_ == ViewId::Schedules) {
            static_cast<SchedulesView*>(View(ViewId::Schedules))->EditSelected();
            return;
        }
        if (current_ == ViewId::ReportsHome || current_ == ViewId::Report) {
            // F2 on Reports home or a saved report renames the saved report
            tf::Id id = current_ == ViewId::Report ? static_cast<ReportView*>(View(ViewId::Report))->CurrentSaved()
                                                   : static_cast<ReportsHomeView*>(View(ViewId::ReportsHome))->SelectedSaved();
            if (id != tf::kNoId) reportui::RenameReport(this, ctx_, id);
            return;
        }
        acctui::EditAccount(this, ctx_, SelectedAccount());
    }, ID_ACCT_EDIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Categories) {
            catui::ToggleHidden(this, ctx_, static_cast<CategoriesView*>(View(ViewId::Categories))->SelectedCategory());
            return;
        }
        tf::Id id = SelectedAccount();
        auto* a = ctx_.ledger->account(id);
        if (a && a->hidden) acctui::ReopenAccount(this, ctx_, id);
        else acctui::CloseAccount(this, ctx_, id);
    }, ID_ACCT_CLOSE);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Categories) {
            catui::DeleteCategory(this, ctx_, static_cast<CategoriesView*>(View(ViewId::Categories))->SelectedCategory());
            return;
        }
        acctui::DeleteAccount(this, ctx_, SelectedAccount());
    }, ID_ACCT_DELETE);
    auto acctUi = [this](wxUpdateUIEvent& e) {
        if ((current_ == ViewId::ReportsHome || current_ == ViewId::Report) && e.GetId() == ID_ACCT_EDIT) {
            tf::Id id = current_ == ViewId::Report ? static_cast<ReportView*>(View(ViewId::Report))->CurrentSaved()
                                                   : static_cast<ReportsHomeView*>(View(ViewId::ReportsHome))->SelectedSaved();
            e.Enable(id != tf::kNoId);
            e.SetText("&Rename Saved Report...\tF2");
            return;
        }
        if (current_ == ViewId::Schedules && e.GetId() == ID_ACCT_EDIT) {
            // F2 on Bills & income edits the selected schedule
            e.Enable(static_cast<SchedulesView*>(View(ViewId::Schedules))->Selected() != nullptr);
            e.SetText("&Edit Schedule...\tF2");
            return;
        }
        if (current_ == ViewId::Find && e.GetId() == ID_ACCT_EDIT) {
            // F2 on the Find screen edits the selected result
            e.Enable(!static_cast<FindView*>(View(ViewId::Find))->Selection().empty());
            e.SetText("&Edit Transaction...\tF2");
            return;
        }
        if (current_ == ViewId::Categories) {
            // On the Categories screen the account commands act on the selected category.
            tf::Id id = static_cast<CategoriesView*>(View(ViewId::Categories))->SelectedCategory();
            auto* a = ctx_.ledger->account(id);
            bool cat = a && a->parentId != tf::kNoId;
            e.Enable(cat);
            wxString nm = a ? theme::u8(a->name) : wxString("Category");
            if (e.GetId() == ID_ACCT_EDIT) e.SetText("&Edit " + nm + "...\tF2");
            if (e.GetId() == ID_ACCT_CLOSE) e.SetText(a && a->hidden ? "S&how " + nm : "&Hide " + nm);
            if (e.GetId() == ID_ACCT_DELETE) e.SetText("&Delete " + nm + "...");
            return;
        }
        tf::Id id = SelectedAccount();
        auto* a = ctx_.ledger->account(id);
        e.Enable(a != nullptr && (e.GetId() == ID_ACCT_EDIT || a->parentId != tf::kNoId));
        if (e.GetId() == ID_ACCT_EDIT) e.SetText(a ? "&Edit " + theme::u8(a->name) + "...\tF2" : wxString("&Edit Account...\tF2"));
        if (e.GetId() == ID_ACCT_CLOSE)
            e.SetText(a ? (a->hidden ? "Re&open " : "&Close ") + theme::u8(a->name) + (a->hidden ? "" : "...") : wxString("&Close Account..."));
        if (e.GetId() == ID_ACCT_DELETE) e.SetText(a ? "&Delete " + theme::u8(a->name) + "..." : wxString("&Delete Account..."));
    };
    for (int id : {ID_ACCT_EDIT, ID_ACCT_CLOSE, ID_ACCT_DELETE}) Bind(wxEVT_UPDATE_UI, acctUi, id);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!ctx_.cmds->canUndo()) return;
        wxString lbl = theme::u8(ctx_.cmds->undoLabel());
        ctx_.cmds->undo();
        SetStatusText(wxString::Format(L"Undid “%s”.  Ctrl+Y redoes it.", lbl), 0);
    }, wxID_UNDO);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!ctx_.cmds->canRedo()) return;
        wxString lbl = theme::u8(ctx_.cmds->redoLabel());
        ctx_.cmds->redo();
        SetStatusText(wxString::Format(L"Redid “%s”.  Ctrl+Z undoes it.", lbl), 0);
    }, wxID_REDO);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
        e.Enable(ctx_.cmds->canUndo());
        e.SetText(ctx_.cmds->canUndo() ? "&Undo " + theme::u8(ctx_.cmds->undoLabel()) + "\tCtrl+Z" : wxString("&Undo\tCtrl+Z"));
    }, wxID_UNDO);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
        e.Enable(ctx_.cmds->canRedo());
        e.SetText(ctx_.cmds->canRedo() ? "&Redo " + theme::u8(ctx_.cmds->redoLabel()) + "\tCtrl+Y" : wxString("&Redo\tCtrl+Y"));
    }, wxID_REDO);
    // Find across all accounts
    auto findView = [this] { return static_cast<FindView*>(View(ViewId::Find)); };
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Find, tf::kNoId, "focus"}); }, ID_FIND);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Find, tf::kNoId, "new"}); }, ID_FIND_NEW);
    Bind(wxEVT_MENU, [this, findView](wxCommandEvent&) {
        // on a report, Ctrl+Shift+S saves the report as a new one
        if (current_ == ViewId::Report) {
            static_cast<ReportView*>(View(ViewId::Report))->SaveReportAs();
            return;
        }
        if (current_ != ViewId::Find) NavigateTo(NavRequest{ViewId::Find});
        findView()->SaveSearch();
    }, ID_FIND_SAVE);
    // Reports
    auto reportView = [this] { return static_cast<ReportView*>(View(ViewId::Report)); };
    auto homeView = [this] { return static_cast<ReportsHomeView*>(View(ViewId::ReportsHome)); };
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        NavRequest r{ViewId::Report};
        r.reportKind = e.GetId() - ID_REPORT_KIND_FIRST;
        NavigateTo(r);
    }, ID_REPORT_KIND_FIRST, ID_REPORT_KIND_LAST);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Reports, tf::kNoId, "spending"}); }, ID_REPORT_DASH_SPENDING);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Reports, tf::kNoId, "income_expense"}); }, ID_REPORT_DASH_INCOME);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Reports, tf::kNoId, "networth"}); }, ID_REPORT_DASH_NETWORTH);
    Bind(wxEVT_MENU, [this, reportView](wxCommandEvent&) { if (current_ == ViewId::Report) reportView()->SaveReport(); }, ID_REPORT_SAVE);
    Bind(wxEVT_MENU, [this, reportView](wxCommandEvent&) { if (current_ == ViewId::Report) reportView()->SaveReportAs(); }, ID_REPORT_SAVE_AS);
    Bind(wxEVT_MENU, [this, reportView](wxCommandEvent&) { if (current_ == ViewId::Report) reportView()->ToggleOptions(); }, ID_REPORT_OPTIONS);
    auto selectedReport = [this, reportView, homeView]() -> tf::Id {
        if (current_ == ViewId::Report) return reportView()->CurrentSaved();
        if (current_ == ViewId::ReportsHome) return homeView()->SelectedSaved();
        return tf::kNoId;
    };
    Bind(wxEVT_MENU, [this, selectedReport](wxCommandEvent&) {
        if (tf::Id id = selectedReport()) reportui::RenameReport(this, ctx_, id);
    }, ID_REPORT_RENAME);
    Bind(wxEVT_MENU, [this, selectedReport](wxCommandEvent&) {
        if (tf::Id id = selectedReport()) reportui::DuplicateReport(ctx_, id);
    }, ID_REPORT_DUPLICATE);
    Bind(wxEVT_MENU, [this, selectedReport](wxCommandEvent&) {
        if (tf::Id id = selectedReport()) reportui::DeleteReport(ctx_, id);
    }, ID_REPORT_DELETE);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) { e.Enable(current_ == ViewId::Report); }, ID_REPORT_SAVE, ID_REPORT_SAVE_AS);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) { e.Enable(current_ == ViewId::Report); }, ID_REPORT_OPTIONS);
    Bind(wxEVT_UPDATE_UI, [this, selectedReport](wxUpdateUIEvent& e) {
        tf::Id id = selectedReport();
        auto r = id != tf::kNoId ? tf::savedReport(*ctx_.ledger, id) : std::nullopt;
        e.Enable(r.has_value());
        wxString nm = r ? theme::u8(r->name) : wxString("Saved Report");
        nm.Replace("&", "&&");
        if (e.GetId() == ID_REPORT_RENAME) e.SetText(wxString(L"&Rename \x201C") + nm + wxString(L"\x201D..."));
        if (e.GetId() == ID_REPORT_DUPLICATE) e.SetText(wxString(L"&Duplicate \x201C") + nm + wxString(L"\x201D"));
        if (e.GetId() == ID_REPORT_DELETE) e.SetText(wxString(L"Delete \x201C") + nm + wxString(L"\x201D"));
    }, ID_REPORT_RENAME, ID_REPORT_DELETE);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        size_t i = static_cast<size_t>(e.GetId() - ID_REPORT_SAVED_FIRST);
        if (i < savedReportIds_.size()) {
            NavRequest r{ViewId::Report};
            r.reportId = savedReportIds_[i];
            NavigateTo(r);
        }
    }, ID_REPORT_SAVED_FIRST, ID_REPORT_SAVED_LAST);
    Bind(wxEVT_MENU, [this, findView](wxCommandEvent&) {
        if (findView()->CurrentSearch() != tf::kNoId) findui::RenameSearch(this, ctx_, findView()->CurrentSearch());
    }, ID_FIND_RENAME);
    Bind(wxEVT_MENU, [this, findView](wxCommandEvent&) {
        if (findView()->CurrentSearch() != tf::kNoId) findui::DeleteSearch(ctx_, findView()->CurrentSearch());
    }, ID_FIND_DELETE);
    auto searchUi = [this, findView](wxUpdateUIEvent& e) {
        tf::Id id = findView()->CurrentSearch();
        auto s = id != tf::kNoId ? tf::savedSearch(*ctx_.ledger, id) : std::nullopt;
        e.Enable(s.has_value() && current_ == ViewId::Find);
        wxString nm = s ? theme::u8(s->name) : wxString("Search");
        nm.Replace("&", "&&");
        if (e.GetId() == ID_FIND_RENAME) e.SetText(wxString(L"&Rename \x201C") + nm + wxString(L"\x201D..."));
        if (e.GetId() == ID_FIND_DELETE) e.SetText(wxString(L"&Delete \x201C") + nm + wxString(L"\x201D"));
    };
    Bind(wxEVT_UPDATE_UI, searchUi, ID_FIND_RENAME);
    Bind(wxEVT_UPDATE_UI, searchUi, ID_FIND_DELETE);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        size_t i = static_cast<size_t>(e.GetId() - ID_FIND_SAVED_FIRST);
        if (i < savedIds_.size()) {
            NavRequest r{ViewId::Find};
            r.searchId = savedIds_[i];
            NavigateTo(r);
        }
    }, ID_FIND_SAVED_FIRST, ID_FIND_SAVED_LAST);
    auto nav = [this](ViewId v) { return [this, v](wxCommandEvent&) { NavigateTo(NavRequest{v, currentAccount_}); }; };
    Bind(wxEVT_MENU, nav(ViewId::Budget), ID_VIEW_BUDGET);
    Bind(wxEVT_MENU, nav(ViewId::Register), ID_VIEW_REGISTER);
    Bind(wxEVT_MENU, nav(ViewId::Accounts), ID_VIEW_ACCOUNTS);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::ReportsHome}); }, ID_VIEW_REPORTS);
    Bind(wxEVT_MENU, nav(ViewId::Import), ID_VIEW_IMPORT);
    Bind(wxEVT_MENU, nav(ViewId::Categories), ID_VIEW_CATEGORIES);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Schedules}); }, ID_VIEW_SCHEDULES);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Schedules}); }, ID_SCHED_LIST);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        NavigateTo(NavRequest{ViewId::Schedules});
        static_cast<SchedulesView*>(View(ViewId::Schedules))->NewSchedule();
    }, ID_SCHED_NEW);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        NavigateTo(NavRequest{ViewId::Schedules});
        static_cast<SchedulesView*>(View(ViewId::Schedules))->NewLoan();
    }, ID_SCHED_LOAN);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { schedui::ShowDue(this, ctx_, false); }, ID_SCHED_DUE);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        ctx_.ledger->setMeta("register_show_scheduled", e.IsChecked() ? "1" : "0");
        OnLedgerChanged();
    }, ID_SCHED_SHOW_IN_REG);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) { e.Check(ctx_.ledger->meta("register_show_scheduled", "1") != "0"); }, ID_SCHED_SHOW_IN_REG);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Categories}); }, ID_CAT_LIST);
    // Transfer: in a register, from (or, for a card or loan, to) its account and selected there
    // afterwards; elsewhere the selected account (if it can take a transfer), else the first bank
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Register) { static_cast<RegisterView*>(View(ViewId::Register))->Transfer(); return; }
        xferui::Transfer(this, ctx_, SelectedAccount());
    }, ID_TRANSFER);
    // Attachments: the selected transaction of the current view (register, find results, the list)
    auto attachTarget = [this]() -> tf::Id {
        auto* v = CurrentView();
        return v ? v->SelectedTransaction() : tf::kNoId;
    };
    Bind(wxEVT_MENU, [this, attachTarget](wxCommandEvent&) {
        if (current_ == ViewId::Register) { static_cast<RegisterView*>(View(ViewId::Register))->AttachCommand(0); return; }
        attachui::Attachments(this, ctx_, attachTarget());
    }, ID_ATTACH);
    Bind(wxEVT_MENU, [this, attachTarget](wxCommandEvent&) {
        if (current_ == ViewId::Register) { static_cast<RegisterView*>(View(ViewId::Register))->AttachCommand(1); return; }
        attachui::Paste(ctx_, attachTarget());
    }, ID_ATTACH_PASTE);
    Bind(wxEVT_MENU, [this, attachTarget](wxCommandEvent&) {
        tf::Id t = attachTarget();
        if (t == tf::kNoId) { SetStatusText("Select a transaction first.", 0); return; }
        attachui::LinkTo(this, ctx_, t);
    }, ID_ATTACH_LINK);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Attachments}); }, ID_ATTACH_LIST);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { NavigateTo(NavRequest{ViewId::Journal}); }, ID_GENERAL_JOURNAL);
    // register view modes: the shown register (or the first bank register)
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        if (current_ != ViewId::Register) NavigateTo(NavRequest{ViewId::Register, currentAccount_});
        if (current_ != ViewId::Register) return;
        static_cast<RegisterView*>(View(ViewId::Register))->SetMode(static_cast<RegisterMode>(e.GetId() - ID_REG_BASIC));
    }, ID_REG_BASIC, ID_REG_JOURNAL);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
        auto* rv = static_cast<RegisterView*>(View(ViewId::Register));
        e.Check(rv && static_cast<int>(rv->Mode()) == e.GetId() - ID_REG_BASIC);
    }, ID_REG_BASIC, ID_REG_JOURNAL);
    // lots: the holding selected on the holdings screen, else the shown investment account's largest
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Holdings) {
            static_cast<HoldingsView*>(View(ViewId::Holdings))->ShowLots();
            return;
        }
        if (current_ == ViewId::Lots) return;
        tf::Id acct = tf::investmentAccountOf(*ctx_.ledger, currentAccount_);
        if (acct == tf::kNoId)
            for (auto& a : ctx_.ledger->accounts())
                if (tf::isInvestmentAccount(a) && !a.hidden) { acct = a.id; break; }
        if (acct == tf::kNoId) {
            SetStatusText("There is no investment account yet: lots come from buying shares in one.", 0);
            return;
        }
        NavigateTo(NavRequest{ViewId::Lots, acct});
    }, ID_INV_LOTS);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Categories) { static_cast<CategoriesView*>(View(ViewId::Categories))->NewCategory(false); return; }
        tf::Id made = catui::NewCategory(this, ctx_);
        if (made != tf::kNoId) NavigateTo(NavRequest{ViewId::Categories, made});
    }, ID_CAT_NEW);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (catui::ShowTaxSummary(this, ctx_)) {
            NavigateTo(NavRequest{ViewId::Categories});
            static_cast<CategoriesView*>(View(ViewId::Categories))->ShowTaxRelated();
        }
    }, ID_TAX_SUMMARY);
    // Investments: act on the shown investment account (or the first one, opened first).
    auto invAct = [this](int which) {
        return [this, which](wxCommandEvent&) {
            tf::Id acct = tf::investmentAccountOf(*ctx_.ledger, currentAccount_);
            if (current_ != ViewId::Holdings || acct == tf::kNoId) {
                if (acct == tf::kNoId)
                    for (auto& a : ctx_.ledger->accounts())
                        if (tf::isInvestmentAccount(a) && !a.hidden) { acct = a.id; break; }
                if (acct == tf::kNoId) {
                    if (wxMessageBox("There is no investment account yet. Create one now?", "Investments", wxYES_NO | wxICON_QUESTION, this) == wxYES)
                        acctui::NewAccount(this, ctx_);
                    return;
                }
                NavigateTo(NavRequest{ViewId::Holdings, acct});
            }
            auto* hv = static_cast<HoldingsView*>(View(ViewId::Holdings));
            switch (which) {
                case 0: hv->StartAction(tf::InvAction::Buy); break;
                case 1: hv->StartAction(tf::InvAction::Sell); break;
                case 2: hv->StartAction(tf::InvAction::Dividend); break;
                case 3: hv->UpdatePrices(); break;
                default: hv->StartAction(tf::InvAction::Reinvest); break;
            }
        };
    };
    Bind(wxEVT_MENU, invAct(0), ID_INV_BUY);
    Bind(wxEVT_MENU, invAct(1), ID_INV_SELL);
    Bind(wxEVT_MENU, invAct(2), ID_INV_DIV);
    Bind(wxEVT_MENU, invAct(3), ID_INV_PRICES);
    Bind(wxEVT_MENU, invAct(4), ID_INV_NEW);
    // Online quotes work from anywhere: no need to open the holdings first.
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Holdings) static_cast<HoldingsView*>(View(ViewId::Holdings))->UpdatePricesOnline();
        else quoteui::UpdateOnline(this, ctx_);
    }, ID_INV_ONLINE);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Holdings) {
            static_cast<HoldingsView*>(View(ViewId::Holdings))->ShowPriceHistory();
            return;
        }
        // the first holding of the first investment account, else the first security
        tf::Id sec = tf::kNoId, acct = tf::kNoId;
        for (auto& a : ctx_.ledger->accounts())
            if (tf::isInvestmentAccount(a) && !a.hidden) {
                auto p = tf::portfolio(*ctx_.ledger, a.id);
                if (!p.holdings.empty()) {
                    sec = p.holdings.front().security.id;
                    acct = a.id;
                    break;
                }
            }
        if (sec == tf::kNoId) {
            auto all = tf::securities(*ctx_.ledger);
            if (all.empty()) {
                wxMessageBox("There are no securities yet. Buy one first (Investments > Buy).", "Price history", wxOK | wxICON_INFORMATION, this);
                return;
            }
            sec = all.front().id;
        }
        quoteui::PriceHistory(this, ctx_, sec, acct);
    }, ID_INV_HISTORY);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (current_ == ViewId::Holdings) static_cast<HoldingsView*>(View(ViewId::Holdings))->ShowQuoteSettings();
        else quoteui::QuoteSettings(this, ctx_);
    }, ID_INV_QUOTE_SETTINGS);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
        e.SetText(current_ == ViewId::Categories ? wxString("New &Category...\tCtrl+Shift+N") : wxString("New &Account...\tCtrl+Shift+N"));
    }, ID_ACCT_NEW);
}

ViewBase* MainFrame::View(ViewId id) const {
    auto it = views_.find(id);
    return it == views_.end() ? nullptr : it->second;
}

ViewBase* MainFrame::CurrentView() const { return View(current_); }

tf::Id MainFrame::SelectedAccount() const {
    auto* v = CurrentView();
    tf::Id id = v ? v->SelectedAccount() : tf::kNoId;
    return ctx_.ledger->account(id) ? id : tf::kNoId;
}

void MainFrame::NavigateTo(const NavRequest& req) {
    NavRequest r = req;
    // an investment account (or one of its holdings) opens as its holdings overview
    if (r.view == ViewId::Register || r.view == ViewId::Holdings) {
        tf::Id inv = tf::investmentAccountOf(*ctx_.ledger, r.accountId);
        if (inv != tf::kNoId) {
            r.view = ViewId::Holdings;
            r.accountId = inv;
        } else if (r.view == ViewId::Holdings) {
            r.accountId = tf::kNoId;
            for (auto& a : ctx_.ledger->accounts())
                if (tf::isInvestmentAccount(a)) { r.accountId = a.id; break; }
            if (r.accountId == tf::kNoId) r.view = ViewId::Accounts;
        }
    }
    if ((r.view == ViewId::Register || r.view == ViewId::Reconcile) && r.accountId == tf::kNoId) {
        // default to the first bank account
        for (auto& a : ctx_.ledger->accounts())
            if (a.kind == tf::AccountKind::Bank) { r.accountId = a.id; break; }
    }
    if ((r.view == ViewId::Register || r.view == ViewId::Reconcile) && !ctx_.ledger->account(r.accountId)) r.view = ViewId::Accounts;
    current_ = r.view;
    if (r.accountId != tf::kNoId) currentAccount_ = r.accountId;
    auto* v = View(r.view);
    v->EnsureFresh();
    v->Navigate(r);
    v->RefreshExternal();
    if (!r.state.empty()) v->ApplyState(r.state);
    book_->ChangeSelection(static_cast<size_t>(pageIndex_[r.view]));
    tf::Id sideAcct = r.view == ViewId::Register || r.view == ViewId::Reconcile || r.view == ViewId::Holdings ? r.accountId : tf::kNoId;
    if (r.view == ViewId::Lots) {
        sideAcct = v->SelectedAccount();
        currentAccount_ = sideAcct;
    }
    sidebar_->SetCurrent(r.view == ViewId::Lots ? ViewId::Holdings : r.view, sideAcct,
                         r.view == ViewId::Find ? static_cast<FindView*>(View(ViewId::Find))->CurrentSearch() : tf::kNoId);
    UpdateTitle();
}

void MainFrame::OnLedgerChanged() {
    sidebar_->Reload();
    RebuildFindMenu();
    RebuildBudgetMenu();
    RebuildReportsMenu();
    // the shown register's account may have been deleted (or un-created by undo)
    if ((current_ == ViewId::Register || current_ == ViewId::Reconcile || current_ == ViewId::Holdings) && !ctx_.ledger->account(currentAccount_)) {
        currentAccount_ = tf::kNoId;
        NavigateTo(NavRequest{ViewId::Accounts});
    }
    for (auto& [id, v] : views_) v->Invalidate();
    if (auto* v = CurrentView()) v->EnsureFresh();
    // the open saved search may have been deleted, or a new one saved
    sidebar_->SetCurrent(current_, current_ == ViewId::Register || current_ == ViewId::Reconcile || current_ == ViewId::Holdings ? currentAccount_ : tf::kNoId,
                         current_ == ViewId::Find ? static_cast<FindView*>(View(ViewId::Find))->CurrentSearch() : tf::kNoId);
    UpdateTitle();
}

void MainFrame::UpdateTitle() {
    wxString file = theme::u8(ctx_.ledger->path()).AfterLast('\\').AfterLast('/');
    auto* v = CurrentView();
    SetTitle((v ? v->Title() + " - " : wxString()) + file + " - Track Finance");
    int n = static_cast<int>(ctx_.ledger->transactionCount());
    SetStatusText(wxString::Format(n == 1 ? "%d transaction in book" : "%d transactions in book", n), 1);
}

void MainFrame::RunSchedulesOnOpen() {
    // Keys or clicks that arrive before the deferred call runs mean the user is already busy: the
    // due panel then stays closed (the status bar and the Bills & income badge say what is due)
    // instead of grabbing the keyboard mid-typing.
    // The filter is registered only while it is owned: the deleter (run when the deferred call
    // finishes, or when it is dropped unrun because the frame goes away) unregisters it, and
    // Stop() unregisters it as soon as the panel decision is made.
    struct InputWatch : wxEventFilter {
        bool seen = false, active = false;
        void Start() {
            wxEvtHandler::AddFilter(this);
            active = true;
        }
        void Stop() {
            if (active) wxEvtHandler::RemoveFilter(this);
            active = false;
        }
        int FilterEvent(wxEvent& e) override {
            auto t = e.GetEventType();
            if (t == wxEVT_KEY_DOWN || t == wxEVT_CHAR_HOOK || t == wxEVT_LEFT_DOWN || t == wxEVT_RIGHT_DOWN || t == wxEVT_MOUSEWHEEL) seen = true;
            return Event_Skip;
        }
    };
    std::shared_ptr<InputWatch> watch(new InputWatch, [](InputWatch* w) {
        w->Stop();
        delete w;
    });
    watch->Start();
    CallAfter([this, watch] {
        // asked right before the panel would open, after the auto entries ran: input already
        // dispatched, or still waiting in the queue (typed while the book was being read)
        auto busy = [this, watch] {
            MSG m;
            bool queued = ::PeekMessage(&m, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE) ||
                          ::PeekMessage(&m, nullptr, WM_LBUTTONDOWN, WM_MBUTTONDBLCLK, PM_NOREMOVE);
            bool b = watch->seen || queued || ::GetForegroundWindow() != static_cast<HWND>(GetHWND());
            watch->Stop();  // decided: not needed while the panel is open
            return b;
        };
        try {
            schedui::RunOnOpen(this, ctx_, busy);
        } catch (...) {
            watch->Stop();
            throw;
        }
        watch->Stop();
        // prices online in the background when the book asks for it (off by default)
        quoteui::UpdateOnOpen(this, ctx_);
    });
}

bool MainFrame::ConfirmLeaveAll() {
    for (auto& [id, v] : views_)
        if (!v->ConfirmLeave()) return false;
    return true;
}

void MainFrame::OnOpen() {
    if (!ConfirmLeaveAll()) return;
    wxFileDialog dlg(this, "Open book", "", "", "Track Finance books (*.tfdb;*.db)|*.tfdb;*.db|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() != wxID_OK) return;
    if (ctx_.openLedger && ctx_.openLedger(theme::s8(dlg.GetPath()))) {
        ctx_.cmds->onChange = [this] { OnLedgerChanged(); };
        // the previous book's last message (an undo hint, an export) no longer applies
        SetStatusText(wxString("Opened ") + wxFileName(dlg.GetPath()).GetFullName() + ".", 0);
        OnLedgerChanged();
        NavigateTo(NavRequest{ViewId::Accounts});
        RunSchedulesOnOpen();
    }
}

void MainFrame::OnNew() {
    if (!ConfirmLeaveAll()) return;
    wxFileDialog dlg(this, "New book", "", "untitled.tfdb", "Track Finance books (*.tfdb)|*.tfdb", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    if (wxFileExists(dlg.GetPath())) {
        wxLogNull quiet;  // the overwrite prompt already confirmed; report failure via openLedger
        wxRemoveFile(dlg.GetPath());
    }
    if (ctx_.openLedger && ctx_.openLedger(theme::s8(dlg.GetPath()))) {
        ctx_.cmds->onChange = [this] { OnLedgerChanged(); };
        // the previous book's last message (an undo hint, an export) no longer applies
        SetStatusText(wxString("Created ") + wxFileName(dlg.GetPath()).GetFullName() + ".", 0);
        OnLedgerChanged();
        NavigateTo(NavRequest{ViewId::Accounts});
        RunSchedulesOnOpen();
    }
}

void MainFrame::OnImport() {
    // the account being looked at is where a new CSV format goes by default
    tf::Id hint = tf::kNoId;
    if (auto* v = CurrentView()) hint = v->SelectedAccount();
    wxFileDialog dlg(this, "Import", "", "",
                     "Bank files (*.ofx;*.qfx;*.qif;*.csv;*.txt)|*.ofx;*.qfx;*.qif;*.csv;*.txt|OFX / QFX statements (*.ofx;*.qfx)|*.ofx;*.qfx|"
                     "CSV exports (*.csv;*.txt)|*.csv;*.txt|QIF (*.qif)|*.qif|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() != wxID_OK) return;
    // Cancel at any step of the review comes back here
    NavRequest back{current_, currentAccount_};
    bool fromElsewhere = current_ != ViewId::Import;
    NavigateTo(NavRequest{ViewId::Import});
    auto* iv = static_cast<ImportView*>(View(ViewId::Import));
    iv->SetAccountHint(hint);
    if (fromElsewhere) iv->SetReturnTo(back);
    iv->LoadFile(dlg.GetPath());
}
