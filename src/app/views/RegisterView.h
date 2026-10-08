// Account register: newest-first transaction list with running balance, an always-ready
// inline entry row at the top (Enter to save, autocomplete payee/category, payee -> category
// autofill), click the C column to toggle cleared, double-click to edit, Delete to remove.
#pragma once
#include <map>
#include <vector>

#include "ViewBase.h"

class HeaderBar;
class RegisterGrid;
class RegisterEntryRow;
class RegisterColumnHeader;
class wxTextCtrl;
class FlatButton;

// Column geometry shared by header, entry row and grid.
struct RegisterColumns {
    enum Col { Date, Num, Payee, Category, Memo, Out, In, Cleared, Balance, Count };
    int x[Count] = {};
    int w[Count] = {};
    int left = 0, right = 0;
    void layout(int width);
};

class RegisterView : public ViewBase {
public:
    RegisterView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;  // "default", "entry", "top", "bottom"
    wxString Title() const override;

    tf::Id AccountId() const { return account_; }
    const RegisterColumns& Columns() const { return cols_; }
    bool IsCreditCard() const;
    // Category display name <-> account id (e.g. "Food:Groceries", "Transfer : Savings").
    wxString CategoryLabel(tf::Id id) const;
    tf::Id CategoryFromLabel(const wxString& s) const;
    const wxArrayString& CategoryChoices() const { return categoryChoices_; }

    void BeginEdit(tf::Id txnId);
    void DeleteTxn(tf::Id txnId);
    void ToggleCleared(tf::Id txnId, tf::Id splitId);

private:
    void OnSizeChanged();
    void UpdateHeader();

    tf::Id account_ = tf::kNoId;
    RegisterColumns cols_;
    HeaderBar* header_;
    wxTextCtrl* search_;
    RegisterColumnHeader* colHeader_;
    RegisterEntryRow* entry_;
    RegisterGrid* grid_;
    wxArrayString categoryChoices_;
    std::map<wxString, tf::Id> categoryByLabel_;
};
