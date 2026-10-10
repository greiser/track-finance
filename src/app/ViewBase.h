// Base class for the main views hosted in MainFrame's page book.
//
// Contract for view owners:
//  * Reload(): rebuild everything from the ledger. Called lazily by the shell when the view is
//    shown and ledger->revision() changed since the last load.
//  * Navigate(req): the shell passes account ids etc. Default stores nothing.
//  * ApplyState(name): put the view in a named, deterministic state for screenshots
//    (e.g. "entry" for register inline entry). Return false for unknown names.
//  * Title(): shown in the window title / status bar.
#pragma once
#include <wx/panel.h>

#include "AppContext.h"
#include "Theme.h"

namespace tf {
struct TableDoc;
}

class ViewBase : public wxPanel {
public:
    ViewBase(wxWindow* parent, AppContext& ctx) : wxPanel(parent, wxID_ANY), ctx_(ctx) {
        SetBackgroundColour(theme::colors().appBg);
    }
    virtual void Reload() = 0;
    virtual void Navigate(const NavRequest& req) { (void)req; }
    virtual bool ApplyState(const wxString& state) { return state.empty() || state == "default"; }
    virtual wxString Title() const = 0;
    // The account the user is looking at (register) or has selected (account tree), for the
    // shell's Edit / Close / Delete Account commands. kNoId when none.
    virtual tf::Id SelectedAccount() const { return tf::kNoId; }
    // The transaction the user is looking at (selected in a register, find results, holdings or
    // the attachments list), for Edit > Attach File / Paste as Attachment. kNoId when none.
    virtual tf::Id SelectedTransaction() const { return tf::kNoId; }
    // Something outside the book may have changed (the app was re-activated, the view shown
    // again): re-check what depends on it, e.g. whether linked attachment files still exist.
    // Must not disturb what the user is doing (no reload of entry fields).
    virtual void RefreshExternal() {}
    // Unsaved edits the view would lose (the app closes, another book opens): ask to save or
    // discard them. False when the user cancels, so the caller stays put.
    virtual bool ConfirmLeave() { return true; }
    // What File > Export / Print (Ctrl+E / Ctrl+P) and the view's Export button work on: the
    // table on screen as a printable / exportable document. False when the view has none.
    virtual bool BuildExportDoc(tf::TableDoc& out) const { (void)out; return false; }

    void EnsureFresh() {
        if (loadedRevision_ != ctx_.ledger->revision()) {
            loadedRevision_ = ctx_.ledger->revision();
            Reload();
        }
    }
    void Invalidate() { loadedRevision_ = 0; }

protected:
    AppContext& ctx_;

private:
    uint64_t loadedRevision_ = 0;
};
