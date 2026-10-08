// Envelope budget for one month: groups/categories with Assigned (click to edit), Activity,
// Available (rollover), plus a summary strip (Income, Assigned, Spent, To Budget).
#pragma once
#include "Budget.h"
#include "ViewBase.h"

class HeaderBar;
class BudgetCanvas;
class FlatButton;

class BudgetView : public ViewBase {
public:
    BudgetView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // "default", "edit" (assigned editor open), "yyyymm"
    wxString Title() const override { return "Budget"; }

    int Month() const { return month_; }
    void SetMonth(int monthKey);
    const tf::BudgetMonth& Data() const { return data_; }
    void CommitAssigned(tf::Id categoryId, tf::Money amount);

private:
    int month_ = 0;
    tf::BudgetMonth data_;
    HeaderBar* header_;
    FlatButton* monthLabel_;
    BudgetCanvas* canvas_;
};
