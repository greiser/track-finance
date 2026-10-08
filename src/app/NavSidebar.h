// Left navigation: primary destinations, then the list of bank/card accounts with balances
// (click opens that account's register). Custom drawn.
#pragma once
#include <functional>
#include <vector>
#include <wx/window.h>

#include "AppContext.h"

class NavSidebar : public wxWindow {
public:
    NavSidebar(wxWindow* parent, AppContext& ctx);
    void Reload();                                  // re-read accounts/balances
    void SetCurrent(ViewId v, tf::Id accountId);    // highlight
    std::function<void(const NavRequest&)> onNavigate;

private:
    struct Item {
        enum Kind { Nav, Section, Account, Total } kind;
        wxString label;
        wxString glyph;
        ViewId view = ViewId::Accounts;
        tf::Id accountId = tf::kNoId;
        tf::Money balance;
        wxRect rect;
    };
    void OnPaint(wxPaintEvent&);
    void Layout_();
    int HitTest(const wxPoint& p) const;

    AppContext& ctx_;
    std::vector<Item> items_;
    int hover_ = -1;
    ViewId curView_ = ViewId::Budget;
    tf::Id curAccount_ = tf::kNoId;
};
