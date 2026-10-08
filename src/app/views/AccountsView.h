// Chart of accounts: tree with type, reconciled and total balances (display sign).
// Double-click (or Enter) on an asset/liability opens its register.
#pragma once
#include <set>
#include <vector>

#include "ViewBase.h"

class HeaderBar;
class AccountTreeCanvas;

class AccountsView : public ViewBase {
public:
    AccountsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    wxString Title() const override { return "Accounts"; }

private:
    HeaderBar* header_;
    AccountTreeCanvas* canvas_;
};
