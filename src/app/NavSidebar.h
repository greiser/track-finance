// Left navigation: primary destinations, then the list of bank/card accounts with balances
// (click opens that account's register; right-click edits / closes / deletes), then
// "+ Add account". Custom drawn, keyboard navigable (Up/Down, Enter, menu key) and exposed to
// screen readers item by item.
#pragma once
#include <functional>
#include <vector>
#include <wx/window.h>

#include "AppContext.h"

class NavSidebar : public wxWindow {
public:
    NavSidebar(wxWindow* parent, AppContext& ctx);
    void Reload();                                  // re-read accounts/balances
    void SetCurrent(ViewId v, tf::Id accountId, tf::Id searchId = tf::kNoId);  // highlight
    std::function<void(const NavRequest&)> onNavigate;

private:
    struct Item {
        enum Kind { Nav, Section, Account, Total, Action, Note, Search } kind;
        wxString label;
        wxString glyph;
        ViewId view = ViewId::Accounts;
        tf::Id accountId = tf::kNoId;  // Search: the saved search id
        tf::Money balance;
        wxRect rect;
        int badge = 0;  // Nav: count shown as a pill (bills due)
        wxString tip;   // Account: masked number and credit (tooltip)
    };
    void OnPaint(wxPaintEvent&);
    void Layout_();
    int HitTest(const wxPoint& p) const;
    bool Interactive(int i) const;
    void Activate(int i);
    void ShowMenu(int i, const wxPoint& pt);
    std::vector<int> InteractiveItems() const;

    AppContext& ctx_;
    std::vector<Item> items_;
    int hover_ = -1;
    int focus_ = -1;  // keyboard focus item
    ViewId curView_ = ViewId::Budget;
    tf::Id curAccount_ = tf::kNoId;
    tf::Id curSearch_ = tf::kNoId;
};
