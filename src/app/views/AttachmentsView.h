// Every attachment in the book (Tools > Attachments, Ctrl+Shift+L).
//
// The header says what the book holds: how many attachments on how many transactions, the bytes
// actually stored in the book (identical files once) and links, broken ones counted. A search box
// (name, payee, account, amount, date) and a type filter narrow the table; "Without a receipt"
// opens Find with that criterion. The table (thumbnail, name, type, date, payee, account, amount,
// size, where it is kept) sorts by any column; the panel on the right previews the selected one
// with Open, Save as, Go to transaction and Remove. Keyboard: arrows, Enter opens the transaction's
// attachments, Ctrl+Enter goes to the transaction, F2 renames, Delete removes (Ctrl+Z restores),
// Ctrl+S saves a copy.
#pragma once
#include <vector>

#include "Attachments.h"
#include "ViewBase.h"

class AttachTable;
class AttachSide;
class AttachBand;
class SegmentedControl;
class FlatButton;
class wxTextCtrl;

class AttachmentsView : public ViewBase {
public:
    AttachmentsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    bool ApplyState(const wxString& state) override;  // screenshots: "default" (the newest selected)
    wxString Title() const override { return "Attachments"; }
    tf::Id SelectedTransaction() const override;
    void RefreshExternal() override { Reload(); }
    bool BuildExportDoc(tf::TableDoc& out) const override;

    // ---- used by the table and the side panel ----
    const std::vector<tf::AttachmentListRow>& Rows() const { return shown_; }
    int SortColumn() const { return sortCol_; }
    bool SortAscending() const { return sortAsc_; }
    void SortBy(int col);
    void SelectionChanged();
    const tf::AttachmentListRow* Selected() const;
    void OpenSelected();     // Enter: the transaction's attachments, this one shown
    void GoToSelected();     // Ctrl+Enter: the transaction in its register
    void RemoveSelected();
    void RenameSelected();
    void SaveSelected();
    void OpenFileSelected();  // the file in its app
    AppContext& Ctx() { return ctx_; }

private:
    void Refilter();
    void ApplySort();

    AttachBand* band_;
    wxTextCtrl* search_;
    SegmentedControl* kind_;
    FlatButton* missing_;
    AttachTable* table_;
    AttachSide* side_;
    std::vector<tf::AttachmentListRow> all_, shown_;
    int sortCol_ = 3;  // date
    bool sortAsc_ = false;
};
