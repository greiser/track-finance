// Application shell: menu bar, nav sidebar, page book of views, status bar.
#pragma once
#include <map>
#include <memory>
#include <wx/frame.h>
#include <wx/simplebook.h>

#include "AppContext.h"

class NavSidebar;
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

private:
    void BuildMenu();
    void UpdateTitle();
    void OnOpen();
    void OnNew();
    void OnImport();

    AppContext& ctx_;
    NavSidebar* sidebar_ = nullptr;
    wxSimplebook* book_ = nullptr;
    std::map<ViewId, ViewBase*> views_;
    std::map<ViewId, int> pageIndex_;
    ViewId current_ = ViewId::Budget;
    tf::Id currentAccount_ = tf::kNoId;
};
