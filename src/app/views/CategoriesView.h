// Category list (Quicken's Tools > Category List, Ctrl+Shift+C).
//
// Header: title, counts and this year's totals. Toolbar: live filter (name, path, description),
// show (all / expense / income / unused / tax related), "show hidden", expand / collapse all and
// "+ New category".
// Table: income and expense categories as a tree (subcategories indented under their parent)
// with type, description, tax flag, usage (transactions, subcategories included for a group),
// this year's total and a Hide checkbox. Hidden categories stay listed (dimmed) while
// "show hidden" is on, so they can be shown again.
// Side panel: the selected category's facts (12-month bars, budget this month) and its actions:
// Edit or rename, New subcategory, Move, Merge, Hide or Show, Delete.
//
// Keyboard: Up/Down/Home/End/PgUp/PgDn move, Left/Right collapse/expand, Enter or F2 edits,
// Insert adds a category, Shift+Insert a subcategory of the selection, Delete deletes (asking
// where transactions go), Ctrl+H hides or shows, Ctrl+M merges, Space toggles Hide, typing jumps
// to a category, Ctrl+F filters, the menu key opens the context menu.
#pragma once
#include "ViewBase.h"

class HeaderBar;
class CategoryTreeCanvas;
class CategoryKpiStrip;
class CategorySearchBox;
class CategoryDetailPanel;
class SegmentedControl;
class FlatButton;
class wxCheckBox;
class wxPanel;

class CategoriesView : public ViewBase {
public:
    CategoriesView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Categories"; }
    // The selected category (or Income / Expenses root), kNoId when none.
    tf::Id SelectedCategory() const;
    void SelectCategory(tf::Id id);
    // Menu / shortcut actions on the selection.
    void NewCategory(bool sub);
    void EditSelected();  // edit form; afterwards selects the merge target when the form merged
    void FocusList();
    void ShowTaxRelated();  // the Tax related filter, for mapping tax lines

private:
    void OnSelection();
    void FitToolbar();
    HeaderBar* header_;
    CategoryKpiStrip* kpis_;
    CategorySearchBox* search_;
    SegmentedControl* scope_;
    wxCheckBox* showHidden_;
    wxPanel* bar_;
    FlatButton *taxes_, *expand_, *add_;
    CategoryTreeCanvas* canvas_;
    CategoryDetailPanel* detail_;
};
