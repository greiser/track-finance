// Find across all accounts (Edit > Find, Ctrl+Shift+F).
//
// One screen: the criteria card on top (every criterion visible and editable at once: words,
// where to look, amount with a real "between", date presets, accounts, categories, status, kind,
// match all / any), the live totals in the header (count, money in, money out, net), and one
// register of the results across every account below. Results update on every keystroke.
//
// Results: sortable columns (click a header), multi-select (Ctrl/Shift+click, Shift+arrows,
// Ctrl+A). Enter or double-click opens the transaction in its own register, selected. F2 edits,
// C recategorizes, Space marks cleared / uncleared, Delete deletes; each is one undoable command.
// Refine starts a new, empty set of criteria that narrows the current results.
// Saved searches (Save search..., Ctrl+Shift+S) are listed in the sidebar and the Find menu and
// re-run on the current data whenever they are opened.
#pragma once
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <wx/arrstr.h>

#include "Find.h"
#include "ViewBase.h"

class FormPanel;
class PickerBox;
class FlatButton;
class wxTextCtrl;
class wxStaticText;
class wxCheckBox;
class FindToggleChips;
class FindCategoryTokens;
class FindBand;
class FindCard;
class FindResultsBar;
class FindColumnHeader;
class FindGrid;

namespace findui {
// Rename / delete a saved search from anywhere (sidebar, Find menu). Undoable.
bool RenameSearch(wxWindow* parent, AppContext& ctx, tf::Id id);
void DeleteSearch(AppContext& ctx, tf::Id id);
}  // namespace findui

// Result grid geometry shared by the column header and the grid.
struct FindColumns {
    enum Col { Date, Account, Num, Payee, Category, Memo, Amount, Status, Count };
    int x[Count] = {};
    int w[Count] = {};
    int left = 0, right = 0;
    void layout(int width);
};

class FindView : public ViewBase {
public:
    FindView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    // The open saved search has changes: Save changes / Discard / Cancel.
    bool ConfirmLeave() override;
    bool Edited() const { return searchId_ != tf::kNoId && !(spec_ == savedSpec_); }
    // "focus" (Ctrl+Shift+F: criteria shown, words selected), "new" (blank search),
    // screenshots: "builder", "results", "saved".
    bool ApplyState(const wxString& state) override;
    wxString Title() const override;
    bool BuildExportDoc(tf::TableDoc& out) const override;
    AppContext& Ctx() const { return ctx_; }
    tf::Id SelectedTransaction() const override;

    tf::Id CurrentSearch() const { return searchId_; }
    void NewSearch();
    void SaveSearch();     // name and save (or save changes to the open saved search)
    void SaveSearchAs();   // always a new saved search
    void Refine();
    void UndoRefine();
    void SetCompact(bool compact);  // criteria folded into one summary line

    // ---- used by the internal widgets ----
    const FindColumns& Columns() const { return cols_; }
    const tf::FindResult& Result() const { return result_; }
    const std::vector<int>& Order() const { return order_; }
    int SortColumn() const { return sortCol_; }
    bool SortAscending() const { return sortAsc_; }
    void SortBy(int col);
    wxString AccountLabel(tf::Id id) const;
    wxString CategoryLabel(tf::Id id) const;  // "Housing:Renters Insurance", "Transfer : Savings"
    wxColour AccountColour(tf::Id id) const;  // the account's dot in the results
    wxString Describe(const tf::FindCriteria& c) const;  // one-line summary of the criteria
    bool CategoryFilterActive() const { return !spec_.current().categories.empty(); }
    const std::vector<wxString>& MarkWords(int field) const { return markWords_[field]; }  // 0 payee, 1 memo, 2 category, 3 num

    // actions on the grid selection (indices into Result().hits)
    std::vector<int> Selection() const;
    void Jump(int hit);
    void EditHit(int hit);
    void EditSelected();  // F2: the row with the keyboard cursor (or the first selected)
    void RecategorizeSelection();
    void ToggleClearedSelection();
    void DeleteSelection();
    void SelectionChanged();

private:
    void BuildCard();
    void ReadCriteria();      // controls -> spec_.current(), then Rerun
    void WriteCriteria();     // spec_.current() -> controls
    void Rerun();
    void ApplySort();
    void UpdateChrome();      // header band, footer buttons, bar
    void SyncAmountUi();
    void SyncDateUi(bool fillDates);
    void LoadSaved(tf::Id id);
    tf::Date Today() const;
    std::vector<tf::RowRef> SelectedRefs() const;

    tf::FindIndex index_;
    tf::FindSpec spec_;
    tf::Id searchId_ = tf::kNoId;
    tf::FindSpec savedSpec_;
    wxString savedName_;
    tf::FindResult result_;
    std::vector<int> order_;
    int sortCol_ = FindColumns::Date;
    bool sortAsc_ = false;
    bool suppress_ = false;
    bool compact_ = false;
    FindColumns cols_;
    std::vector<wxString> markWords_[4];

    std::vector<tf::Id> accountIds_;  // chip i+1 -> account
    std::map<wxString, tf::Id> categoryByLabel_;
    wxArrayString categoryChoices_;

    FindBand* band_ = nullptr;
    FindCard* card_ = nullptr;
    FormPanel* form_ = nullptr;
    wxTextCtrl* text_ = nullptr;
    FindToggleChips* lookIn_ = nullptr;
    PickerBox* amtOp_ = nullptr;
    wxTextCtrl* amtA_ = nullptr;
    wxStaticText* amtAnd_ = nullptr;
    wxTextCtrl* amtB_ = nullptr;
    FindToggleChips* amtSign_ = nullptr;
    PickerBox* datePreset_ = nullptr;
    wxTextCtrl* from_ = nullptr;
    wxTextCtrl* to_ = nullptr;
    FindToggleChips* accounts_ = nullptr;
    FindToggleChips* status_ = nullptr;
    FindCategoryTokens* cats_ = nullptr;
    wxCheckBox* subcats_ = nullptr;
    FindToggleChips* kind_ = nullptr;
    FindToggleChips* match_ = nullptr;
    wxStaticText* refineNote_ = nullptr;
    FlatButton* clear_ = nullptr;
    FlatButton* refine_ = nullptr;
    FlatButton* undoRefine_ = nullptr;
    FlatButton* save_ = nullptr;
    FlatButton* saveAs_ = nullptr;
    FlatButton* fold_ = nullptr;
    FindResultsBar* bar_ = nullptr;
    FindColumnHeader* head_ = nullptr;
    FindGrid* grid_ = nullptr;
};
