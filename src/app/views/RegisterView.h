// Account register: newest-first transaction list with running balance, grouped by month
// (collapsible, with per-month in/out totals), expandable split transactions, a status filter
// (all / uncleared / cleared / reconciled), live search, and an always-ready inline entry row
// (Enter to save, autocomplete payee/category, payee -> category autofill). The summary band
// shows the balance, cleared / reconciled position, this month's activity and a 12-month
// balance sparkline with its low point. Click the status column (or press Space) to toggle
// cleared, double-click or Enter to edit, Delete to remove.
#pragma once
#include <map>
#include <vector>

#include "ViewBase.h"

class RegisterSummary;
class RegisterGrid;
class RegisterEntryRow;
class RegisterColumnHeader;
class RegisterSearchBox;
class SegmentedControl;
class FlatButton;

// Column geometry shared by header, entry row and grid.
struct RegisterColumns {
    enum Col { Date, Num, Payee, Category, Memo, Out, In, Cleared, Balance, Count };
    int x[Count] = {};
    int w[Count] = {};
    int left = 0, right = 0;
    void layout(int width);
};

// Which clear states the grid shows.
enum class RegisterStatusFilter { All = 0, Uncleared, Cleared, Reconciled };

class RegisterView : public ViewBase {
public:
    RegisterView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;  // "default", "entry", "top", "bottom", "split"
    wxString Title() const override;

    tf::Id AccountId() const { return account_; }
    tf::Id SelectedAccount() const override { return account_; }
    const RegisterColumns& Columns() const { return cols_; }
    bool IsCreditCard() const;
    // Category display name <-> account id (e.g. "Food:Groceries", "Transfer : Savings").
    wxString CategoryLabel(tf::Id id) const;
    tf::Id CategoryFromLabel(const wxString& s) const;
    const wxArrayString& CategoryChoices() const { return categoryChoices_; }
    tf::Date Today() const;

    void BeginEdit(tf::Id txnId);
    void DeleteTxn(tf::Id txnId);
    void ToggleCleared(tf::Id txnId, tf::Id splitId);

private:
    void OnSizeChanged();
    void UpdateSummary(const std::vector<tf::RegisterRow>& rowsAsc);
    void Refilter();
    bool IsClosed() const;        // the shown account is closed (hidden): history is read-only
    bool RefuseIfClosed();        // explains and returns true when the account is closed

    tf::Id account_ = tf::kNoId;
    RegisterColumns cols_;
    RegisterSummary* summary_;
    SegmentedControl* status_;
    FlatButton* add_ = nullptr;
    FlatButton* rec_ = nullptr;
    RegisterSearchBox* search_;
    RegisterColumnHeader* colHeader_;
    RegisterEntryRow* entry_;
    RegisterGrid* grid_;
    wxArrayString categoryChoices_;
    std::map<wxString, tf::Id> categoryByLabel_;
};
