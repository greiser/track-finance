// Reconcile an account against a statement: statement date + ending balance (prefilled from
// the last OFX import), checklist of unreconciled items (bank-cleared ones pre-checked),
// live opening/cleared/difference summary, Finish enabled at difference 0 (undoable).
#pragma once
#include <memory>

#include "Reconcile.h"
#include "ViewBase.h"

class HeaderBar;
class FlatButton;
class ReconcileList;
class ReconcileSummary;
class wxTextCtrl;

class ReconcileView : public ViewBase {
public:
    ReconcileView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;  // "default", "unbalanced" (uncheck one item)
    wxString Title() const override { return "Reconcile"; }

    tf::ReconcileSession* Session() { return session_.get(); }
    void Toggle(size_t index);
    void Finish();
    void FinishLater();

private:
    void StartSession();
    void OnStatementEdited();
    void UpdateSummary();

    tf::Id account_ = tf::kNoId;
    std::unique_ptr<tf::ReconcileSession> session_;
    HeaderBar* header_;
    wxTextCtrl* date_;
    wxTextCtrl* balance_;
    FlatButton* finish_;
    FlatButton* later_;
    ReconcileSummary* summary_;
    ReconcileList* list_;
    bool finishedBanner_ = false;
};
