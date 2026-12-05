// One report on screen (Reports > any report, or a saved report): the header with the report's
// name, period and Save / Save as; the options panel on the left (period presets and custom dates,
// compare, columns, detail level, accounts, categories, payees, amount, text, status, grouping,
// sorting, running totals, splits, budget), every change applied at once; and the report itself:
// KPIs, a chart where the report has one, and the table with right-aligned tabular figures.
//
// Drill-down: every figure in the table, every KPI and every bar / slice / point of a chart opens
// the transactions behind it (they add up to the figure); Enter there opens one in its register.
// Keyboard: Up / Down move through the rows, Left / Right through the row's figures, Enter drills,
// Space or Left / Right on a group folds it; Ctrl+S saves, Ctrl+Shift+S saves as a new report;
// Ctrl+O shows / hides the options; Backspace or Alt+Left goes back to Reports home.
#pragma once
#include <memory>
#include <string>

#include "Reports.h"
#include "ViewBase.h"

class ReportHeaderBand;
class ReportOptions;
class ReportCanvas;
class FlatButton;

namespace reportui {
// Asks for a report name (validated against the saved reports). False when cancelled.
bool AskName(wxWindow* parent, AppContext& ctx, const wxString& title, const wxString& subtitle, const wxString& initial, tf::Id except,
             const wxString& okLabel, std::string& out);
// Rename / duplicate / delete a saved report (undoable). Used by Reports home and the menu.
bool RenameReport(wxWindow* parent, AppContext& ctx, tf::Id id);
tf::Id DuplicateReport(AppContext& ctx, tf::Id id);
bool DeleteReport(AppContext& ctx, tf::Id id);  // false when not deleted (asked first)
// The transactions behind a figure, in a modal card. `figure` is what the cell shows.
// Modeless (screenshots): returns the card.
wxWindow* ShowDrill(wxWindow* parent, AppContext& ctx, const tf::Drill& drill, tf::Money figure, bool modal = true);
// A one-line description of a saved report: "Transaction report · Year to date · by month".
wxString Describe(const tf::Ledger& l, const tf::ReportSpec& s);
}  // namespace reportui

class ReportView : public ViewBase {
public:
    ReportView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    // screenshots: "pnl" (income statement Jan-Sep 2026 vs Jan-Sep 2025), "custom" (transaction
    // report: Dining Out + Groceries, by month, subtotals); also "kind=<key>" opens a standard report
    bool ApplyState(const wxString& state) override;
    wxString Title() const override;
    bool BuildExportDoc(tf::TableDoc& out) const override;

    void OpenKind(tf::ReportKind k);
    void OpenSaved(tf::Id id);
    void SaveReport();    // saves changes to the open saved report, or asks for a name
    void SaveReportAs();  // always a new saved report
    void ToggleOptions();
    tf::Id CurrentSaved() const { return savedId_; }
    bool Modified() const { return savedId_ == tf::kNoId || spec_ != savedSpec_; }
    const tf::ReportSpec& Spec() const { return spec_; }
    const tf::ReportTable& Table() const { return table_; }
    tf::Date Today() const;
    // screenshots: "drill" (the Groceries figure's transactions), "save" (the Save report card)
    wxWindow* ShowForShot(const wxString& what);

    // used by the options panel and the canvas
    void SetSpec(const tf::ReportSpec& s);
    void Drill(int drill, tf::Money figure);
    void OpenTransaction(tf::Id txnId, tf::Id accountId);

private:
    void Rebuild();
    void SyncHeader();

    tf::ReportSpec spec_, savedSpec_;
    tf::Id savedId_ = tf::kNoId;
    std::string savedName_;
    tf::ReportTable table_;
    bool optionsShown_ = true;
    ReportHeaderBand* header_ = nullptr;
    ReportOptions* options_ = nullptr;
    ReportCanvas* canvas_ = nullptr;
    FlatButton* optsBtn_ = nullptr;
    FlatButton* saveBtn_ = nullptr;
    FlatButton* saveAsBtn_ = nullptr;
    std::shared_ptr<tf::Id> pendingSave_;
};
