// Export, print and check printing UI.
//
//   exportui::ExportDoc      the Export card (Ctrl+E, the Export buttons on reports, registers, find
//                            results, holdings and the budget): CSV / PDF / HTML of what is on
//                            screen, or the whole book as QIF, every split as CSV, or the account
//                            list; a live preview of the file; the path, prefilled
//   exportui::PrintDoc       the Print card (Ctrl+P, File > Print / Print Preview, the Print buttons):
//                            a page-accurate preview (page navigation, zoom), printer, orientation,
//                            margins, fit to width, repeated headers, page numbers; prints through
//                            the wx print framework (a custom wxPrintout drawing the same pages as
//                            the PDF writer) or saves a PDF
//   checkui::PrintChecks     the Print checks card (Ctrl+K, the register's Print checks button):
//                            checks marked "Print", first number, style, partial first sheet,
//                            payee address, alignment offsets (saved) with an alignment test page,
//                            and a preview of the sheet; after printing, confirm or reprint from N,
//                            then the numbers are assigned (one undo step)
#pragma once
#include <string>
#include <wx/string.h>
#include <wx/window.h>

#include "AppContext.h"
#include "Export.h"
#include "PrintLayout.h"

namespace exportui {

enum class Target { ViewCsv = 0, ViewPdf, ViewHtml, BookQif, BookCsv, AccountList };

// The Export card. `doc` may be null (no exportable view): only the whole-book targets are offered.
void ExportDoc(wxWindow* parent, AppContext& ctx, const tf::TableDoc* doc, Target initial = Target::ViewCsv);
// The Print card with its preview.
void PrintDoc(wxWindow* parent, AppContext& ctx, const tf::TableDoc& doc);
// File > Page Setup...: the system page setup dialog (paper size, orientation, margins).
void PageSetup(wxWindow* parent, AppContext& ctx);
// The book's saved print options (orientation, margins, fit, repeat, numbers).
tf::PageSetup LoadPageSetup(const tf::Ledger& l, const tf::TableDoc* doc);

// screenshots: "export" (the Export card over the shown view), "print_preview"
wxWindow* ShowForShot(wxWindow* parent, AppContext& ctx, const tf::TableDoc& doc, const wxString& what);

}  // namespace exportui

namespace checkui {

// The Print checks card for `account` (kNoId: the first account with checks to print).
void PrintChecks(wxWindow* parent, AppContext& ctx, tf::Id account);
// screenshots: the card over Checking, nothing printed.
wxWindow* ShowForShot(wxWindow* parent, AppContext& ctx, tf::Id account);
// Adds the two reference checks to print (in memory, screenshots).
void AddShotChecks(tf::Ledger& l);

}  // namespace checkui
