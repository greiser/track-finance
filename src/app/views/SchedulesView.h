// Bills & income (View > Bills & Income, Ctrl+7; Tools > Scheduled Transactions): every schedule
// in one list, grouped into what needs attention (overdue / due), the next 30 days, later, and
// paused or ended, with its status, next date, amount ("~" when estimated, income in green),
// frequency in words and how it is entered. The header totals what is due now and what goes out
// and comes in over the next 30 days, with each account's projected balance. The side panel
// shows the selected schedule: its rule, the next dates (a loan: principal and interest of each)
// and what was entered, with Enter / Skip / Edit / Pause / Delete.
//
// Keys: Up/Down select, Enter or F2 edits, Insert (or N) new schedule, E enters the next
// occurrence now, S skips it, P pauses or resumes, Delete deletes (Ctrl+Z restores), L opens the
// loan helper, the menu key (Shift+F10) the context menu. Ctrl+Shift+R reviews what is due.
#pragma once
#include <vector>

#include "Schedule.h"
#include "ViewBase.h"

class SchedHeader;
class SchedGrid;
class SchedColumnHeader;
class SchedDetail;
class FlatButton;
class wxTextCtrl;
namespace schedui {
class ChoiceChips;
}

struct SchedColumns {
    enum Col { Status, Name, Account, Repeats, Next, Amount, Count };
    int x[Count] = {};
    int w[Count] = {};
    int left = 0, right = 0;
    void layout(int left, int width);
};

struct SchedRow {
    enum Kind { Section, Item } kind = Item;
    wxString title;           // Section
    int count = 0;            // Section
    tf::Money total;          // Section: next amounts
    tf::Schedule s;           // Item
    tf::ScheduleInfo info;    // Item
    wxString counter;         // "Housing > Rent"
    wxString account;
};

class SchedulesView : public ViewBase {
public:
    SchedulesView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    // "default"; screenshots: "selected" (the paycheck selected)
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Bills & income"; }

    const SchedColumns& Columns() const { return cols_; }
    const std::vector<SchedRow>& Rows() const { return rows_; }
    tf::Date Today() const;
    const tf::Schedule* Selected() const;
    void Select(int row);
    int SelectedRow() const { return sel_; }

    void NewSchedule();
    void NewLoan();
    void EditSelected();
    void DeleteSelected();
    void PauseSelected();
    void EnterSelected(bool datedToday = false);
    void SkipSelected();
    void ShowMenu(const wxPoint& pt);
    void ReviewDue();

private:
    void Rebuild();
    void Relayout();

    std::vector<SchedRow> rows_;
    std::vector<tf::Schedule> all_;
    int sel_ = -1;
    tf::Id selId_ = tf::kNoId;
    SchedColumns cols_;
    SchedHeader* header_ = nullptr;
    schedui::ChoiceChips* filter_ = nullptr;
    wxTextCtrl* search_ = nullptr;
    FlatButton* due_ = nullptr;
    FlatButton* loan_ = nullptr;
    FlatButton* add_ = nullptr;
    SchedColumnHeader* colHead_ = nullptr;
    SchedGrid* grid_ = nullptr;
    SchedDetail* detail_ = nullptr;
};
