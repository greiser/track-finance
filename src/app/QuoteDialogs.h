// Online price quotes UI.
//
//   Update prices online (F9, Investments menu, holdings toolbar, U in the holdings tables):
//   fetches every security with online quotes on, off the UI thread. A card shows the progress
//   and, per security, the new price, its day change, the quote's date and exchange time, the
//   source, the history added and what it did to the holding's value; errors (unknown symbol,
//   network down, rate limited, timed out) say what to do. Stop cancels (what finished is kept,
//   nothing is half-written); Esc hides the card and the update carries on in the background
//   (status bar). Results are applied in one undoable step.
//
//   Price history (Enter on a holding, Ctrl+Shift+H): the security's chart (range 1M..All,
//   manual prices and trades marked) and every price with its source; add, change or delete
//   prices; fetch this security now or fill a year of history.
//
//   Quote settings: every security's on/off, quote symbol (VOD.L, RY.TO, BRK-B...) and provider
//   (automatic, or only one), the provider order, update when the book opens, back-fill.
#pragma once
#include <functional>
#include <string>
#include <wx/string.h>
#include <wx/window.h>

#include "AppContext.h"
#include "Ledger.h"

namespace quoteui {

// Starts "Update prices online" (or shows the one running) and shows its card. only: just that
// security (also when its quotes are off); fullYear: back-fill a whole year for it.
void UpdateOnline(wxWindow* parent, AppContext& ctx, tf::Id only = tf::kNoId, bool fullYear = false);
// After a book is opened: updates in the background (no card) when the book asks for it.
void UpdateOnOpen(wxWindow* frame, AppContext& ctx);
// The preference key holding this computer's yes or no to updating this book's prices on open.
wxString AutoOpenKey(const AppContext& ctx);
// Price history of one security (account: the holding to show shares / cost from, may be kNoId).
void PriceHistory(wxWindow* parent, AppContext& ctx, tf::Id securityId, tf::Id account = tf::kNoId);
// Online quote settings of every security (focus: that security's row).
void QuoteSettings(wxWindow* parent, AppContext& ctx, tf::Id focusSecurity = tf::kNoId);

// "Updating prices: 3 of 6" while an update runs, else "".
wxString RunningText();
// "updated online today 4:05 PM" after an update, else "".
wxString UpdatedStamp(const AppContext& ctx);
// Called whenever the background update's progress changes (the holdings view shows it).
void SetProgressListener(void* owner, std::function<void()> fn);
void RemoveProgressListener(void* owner);

// Screenshot support (in-memory book only; nothing touches the network):
//   AddShotQuotes: a fixed update of the fixture's securities on 09/30/2026 (5 updated, the
//   added "Acme 401(k) Stable Value" fund with an unknown symbol), applied as an update would.
//   AddShotHistory: a year of daily VTI closes (source Yahoo Finance) around the fixture's prices.
void AddShotQuotes(tf::Ledger& l, const AppContext& ctx);
void AddShotHistory(tf::Ledger& l);
// "quotes_update", "price_history", "quote_settings": shown modelessly over the dimmed app.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace quoteui
