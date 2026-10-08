// Reconcile an account against a statement.
//
// Layout: header (statement date + ending balance, prefilled from the last OFX import; Finish
// later / Finish), a balance equation card (starting + deposits - withdrawals = cleared vs
// statement, live difference), and one checklist table of every unreconciled item with its
// category, whether the bank file contains it, and the running cleared balance. A plain-language
// status line explains what is outstanding, suggests the item that would balance an
// out-of-balance statement, and offers a one-click adjustment transaction.
// Keyboard: Up/Down move, Space toggles, Ctrl+Enter finishes.
#pragma once
#include <memory>
#include <unordered_map>

#include "Reconcile.h"
#include "ViewBase.h"

class HeaderBar;
class FlatButton;
class ReconcileTable;
class ReconcileSummary;
class wxTextCtrl;

// Extra per-item display data taken from the register (not part of the core session).
struct ReconcileRowInfo {
    wxString category;         // "Utilities:Phone", "Transfer : Savings", "Split (6)"
    wxString memo;
    bool onStatement = false;  // the bank file contains this item (has a FITID)
};

class ReconcileView : public ViewBase {
public:
    ReconcileView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;  // "default", "unbalanced" (uncheck one item)
    wxString Title() const override { return "Reconcile"; }

    tf::ReconcileSession* Session() { return session_.get(); }
    const ReconcileRowInfo& Info(const tf::ReconcileItem& it) const;
    tf::Date LastReconciled() const { return lastDate_; }
    bool StatementFromBank() const { return fromBank_; }
    void Toggle(size_t index);
    void SetAll(bool on);
    void Finish();
    void FinishLater();
    void AddAdjustment();

private:
    void StartSession(bool keepState);
    void LoadRowInfo();
    void OnStatementEdited();
    void UpdateSummary();
    void UpdateSubtitle();

    tf::Id account_ = tf::kNoId;
    std::unique_ptr<tf::ReconcileSession> session_;
    std::unordered_map<tf::Id, ReconcileRowInfo> info_;  // by txn id
    tf::Date lastDate_;
    bool fromBank_ = false;
    bool userStatement_ = false;  // statement date/balance edited by the user
    tf::Date baseDate_;           // statement suggestion the session started from
    tf::Money baseBal_;
    HeaderBar* header_;
    wxTextCtrl* date_;
    wxTextCtrl* balance_;
    FlatButton* finish_;
    FlatButton* later_;
    ReconcileSummary* summary_;
    ReconcileTable* table_;
};
