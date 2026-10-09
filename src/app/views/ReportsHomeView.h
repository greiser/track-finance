// Reports home (sidebar Reports, Ctrl+4): the year at a glance (net income, spending, net worth,
// this month's budget) as four tiles that open their reports; every standard report by group, each
// with a live headline figure or a small chart; and the saved reports with Open, Rename, Duplicate
// and Delete (each undoable). One click (or Enter) opens any report.
// Keyboard: arrows move through the tiles, reports and saved reports; Enter opens; on a saved
// report F2 renames, Ctrl+D duplicates and Delete deletes.
#pragma once
#include "ViewBase.h"

class HeaderBar;
class HomeCanvas;

class ReportsHomeView : public ViewBase {
public:
    ReportsHomeView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    // screenshots: "saved" adds (in memory) three saved reports
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Reports"; }
    tf::Id SelectedSaved() const;

private:
    HeaderBar* header_;
    HomeCanvas* canvas_;
};
