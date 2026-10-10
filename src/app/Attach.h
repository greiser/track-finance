// Receipts & document attachments UI (Attachments.h is the storage).
//
//   attachui::Attachments   the smart entry point (register paperclip, Ctrl+Shift+A, context menus):
//                           a transaction without attachments goes straight to the file chooser,
//                           one with attachments opens the viewer card
//   attachui::ShowViewer    the viewer card: every attachment of one transaction in a list
//                           (thumbnails, type, size, where it is kept), a large preview (images
//                           decoded, PDF pages rendered by Windows, any other type through the
//                           Windows shell thumbnail), zoom / fit / pages, type label, Open in the
//                           default app, Save as, Replace, Rename, Remove; add files, paste,
//                           link to a file or web address; drop files anywhere on it. Every change
//                           is one undoable command (Ctrl+Z works inside the card too).
//   attachui::AddFiles      file chooser (several files at once)
//   attachui::AddPaths      dropped files
//   attachui::Paste         clipboard: copied files, or an image (stored as PNG)
//   attachui::LinkTo        link a file path or a web address instead of embedding it
//   HoverCard               the register's preview popup over a paperclip
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <wx/arrstr.h>
#include <wx/image.h>
#include <wx/popupwin.h>
#include <wx/window.h>

#include "AppContext.h"
#include "Attachments.h"

namespace attachui {

tf::Date Today(const AppContext& ctx);

// ---- previews ----
struct Rendered {
    wxImage img;          // the picture (invalid: draw a type badge instead)
    int pages = 0;        // PDF page count
    bool fromShell = false;
};
// Full-size picture for the viewer (cached per contents). page: PDF page (0-based).
Rendered Render(AppContext& ctx, const tf::Attachment& a, int page = 0);
// Thumbnail that fits `box` (cached). Invalid when there is nothing to show (draw a badge).
wxImage Thumbnail(AppContext& ctx, const tf::Attachment& a, wxSize box);
// Document badge (folded corner, coloured label: PDF, PNG, JPG, LINK...) filling `r`.
void DrawBadge(wxDC& dc, const wxRect& r, const tf::Attachment& a);
wxString TypeLabel(const tf::Attachment& a);   // "PNG image", "PDF document", "Web link"...
wxString ExtLabel(const tf::Attachment& a);    // "PNG", "PDF", "LINK"
wxColour KindColour(tf::AttachKind k);
wxString Where(const tf::Attachment& a, bool broken);  // "In this book", "Linked", "Link broken"
// One line about a transaction: "09/08/2026 · Walgreens · Checking · -30.45".
wxString TxnLine(AppContext& ctx, tf::Id txnId);

// ---- actions (each change is one undoable command) ----
void Attachments(wxWindow* parent, AppContext& ctx, tf::Id txnId);
void ShowViewer(wxWindow* parent, AppContext& ctx, tf::Id txnId, tf::Id select = tf::kNoId);
// Returns the new attachment ids (empty when nothing was attached).
std::vector<tf::Id> AddFiles(wxWindow* parent, AppContext& ctx, tf::Id txnId);
std::vector<tf::Id> AddPaths(AppContext& ctx, tf::Id txnId, const wxArrayString& paths);
std::vector<tf::Id> Paste(AppContext& ctx, tf::Id txnId);
std::vector<tf::Id> LinkTo(wxWindow* parent, AppContext& ctx, tf::Id txnId);
// Records without committing them (the entry row and investment forms attach after saving).
std::vector<tf::AttachmentRecord> RecordsFromPaths(AppContext& ctx, tf::Id txnId, const wxArrayString& paths, wxString* err);
std::vector<tf::AttachmentRecord> RecordsFromClipboard(AppContext& ctx, tf::Id txnId, wxString* what);
// The file chooser opens in the folder files were last picked from (a per-user preference on
// this computer, never the book), and remembers the new one.
// Deletes the read-only temp copies made to open or preview attachments (start-up and exit).
void CleanTempCopies();
bool ChooseFiles(wxWindow* parent, AppContext& ctx, wxArrayString& out);
bool ClipboardHasAttachable();
void Open(wxWindow* parent, AppContext& ctx, const tf::Attachment& a);
void SaveAs(wxWindow* parent, AppContext& ctx, const tf::Attachment& a);
bool Rename(wxWindow* parent, AppContext& ctx, const tf::Attachment& a);
void Remove(AppContext& ctx, const tf::Attachment& a);
bool Replace(wxWindow* parent, AppContext& ctx, const tf::Attachment& a);
void SetKind(AppContext& ctx, const tf::Attachment& a, tf::AttachKind k);
// Attaches records to a transaction saved after they were chosen (entry row, investment form).
void Commit(AppContext& ctx, tf::Id txnId, std::vector<tf::AttachmentRecord> recs);

// ---- the register's hover preview ----
class HoverCard : public wxPopupWindow {
public:
    HoverCard(wxWindow* parent, AppContext& ctx);
    // Shows the transaction's attachments next to `anchor` (screen coordinates).
    void ShowFor(tf::Id txnId, const wxRect& anchor);
    tf::Id Txn() const { return txn_; }
    static wxWindow* Shown();  // screenshots composite it

private:
    void OnPaint(wxPaintEvent&);
    AppContext& ctx_;
    tf::Id txn_ = tf::kNoId;
    std::vector<tf::Attachment> list_;
    std::vector<bool> broken_;
    wxImage thumb_;
    wxString line_;
};

// Screenshot: the viewer over the register for the Walgreens receipt ("attach").
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace attachui
