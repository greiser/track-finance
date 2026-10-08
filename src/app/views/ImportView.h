// Import flow (one screen, three states):
//   Empty   -> drop zone / "Choose file..."
//   Preview -> OFX: target account (auto-mapped), per-item Match/New/Duplicate with proposed
//              payee+category; QIF: summary. One click "Import".
//   Done    -> result summary + "Reconcile now" (prefilled from the statement's ledger balance).
#pragma once
#include <memory>

#include "OfxImport.h"
#include "ViewBase.h"

class HeaderBar;
class FlatButton;
class ImportCanvas;
class wxChoice;

class ImportView : public ViewBase {
public:
    enum class Stage { Empty, PreviewOfx, PreviewQif, Done };
    ImportView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // "default"/"preview" (sample OFX), "empty", "done"
    wxString Title() const override { return "Import"; }

    bool LoadFile(const wxString& path);
    void ChooseFile();
    void DoImport();

    Stage GetStage() const { return stage_; }
    const tf::OfxPlan* Plan() const { return plan_.get(); }
    const wxString& FilePath() const { return path_; }
    const wxString& ResultText() const { return result_; }

private:
    void UpdateChrome();
    void FillAccountChoice();
    void Replan();

    Stage stage_ = Stage::Empty;
    wxString path_;
    wxString result_;
    std::unique_ptr<tf::OfxPlan> plan_;
    std::vector<tf::OfxStatement> stmts_;
    std::vector<tf::Id> choiceIds_;
    tf::Id lastAccount_ = tf::kNoId;
    HeaderBar* header_;
    wxChoice* account_;
    FlatButton* choose_;
    FlatButton* import_;
    FlatButton* reconcile_;
    ImportCanvas* canvas_;
};
