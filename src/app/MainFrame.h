// Application shell: menu bar, nav sidebar, page book of views, status bar.
#pragma once
#include <map>
#include <memory>
#include <vector>
#include <wx/frame.h>
#include <wx/simplebook.h>

#include "AppContext.h"

class NavSidebar;
class wxMenu;
class ViewBase;

class MainFrame : public wxFrame {
public:
    MainFrame(AppContext& ctx, const wxSize& clientSize);
    void NavigateTo(const NavRequest& req);
    ViewBase* View(ViewId id) const;
    ViewBase* CurrentView() const;
    // Account selected in / shown by the current view (for the account commands), or kNoId.
    tf::Id SelectedAccount() const;
    // Called after any ledger change (commands, imports): refresh sidebar + visible view.
    void OnLedgerChanged();
    // After a book is opened: enter what Auto schedules have due, then show the due panel.
    void RunSchedulesOnOpen();

private:
    void BuildMenu();
    void UpdateTitle();
    void OnOpen();
    // Every view with unsaved edits asks to save or discard them; false when one was cancelled.
    bool ConfirmLeaveAll();
    void OnNew();
    void OnImport();
    void RebuildFindMenu();  // saved searches at the bottom of the Find menu
    void RebuildBudgetMenu();  // named budgets: switch, compare, new, duplicate, rename, delete, manage
    void RebuildReportsMenu();  // saved reports at the bottom of the Reports menu

    AppContext& ctx_;
    NavSidebar* sidebar_ = nullptr;
    wxSimplebook* book_ = nullptr;
    std::map<ViewId, ViewBase*> views_;
    std::map<ViewId, int> pageIndex_;
    ViewId current_ = ViewId::Budget;
    tf::Id currentAccount_ = tf::kNoId;
    wxMenu* findMenu_ = nullptr;
    wxMenu* budgetMenu_ = nullptr;
    size_t findFixedItems_ = 0;
    std::vector<tf::Id> savedIds_;
    wxMenu* reportsMenu_ = nullptr;
    size_t reportsFixedItems_ = 0;
    std::vector<tf::Id> savedReportIds_;
};
