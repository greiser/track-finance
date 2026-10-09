// Investment UI: the transaction form (buy, sell, dividend, reinvest, interest, fee, transfer,
// add/remove shares, split), price updates and the security editor (name, type, price history,
// lots). Used by the Holdings view and the Investments menu.
//
// The transaction form is one card with the action as a strip of tabs at the top (Left/Right
// keys switch it). Typing a symbol that is not in the book creates the security with the
// transaction: its name and type are filled from a built-in ticker list and can be changed.
// While typing, a summary on the right shows what will be recorded: cost or proceeds,
// commission, cost basis (FIFO, or the lot chosen), realized gain, cash and shares before and
// after, and the double-entry postings. Selling more than is held is refused; a transaction
// that would leave cash negative is explained and needs a second press ("Buy anyway").
// Every save is one undoable command.
#pragma once
#include <string>
#include <wx/window.h>

#include "AppContext.h"
#include "Invest.h"

namespace invui {

// New transaction in investment account `account`. securityId preselects a holding. *saved gets
// the new transaction's id (kNoId when nothing was saved).
bool NewTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::InvAction action, tf::Id securityId = tf::kNoId,
                    tf::Id* saved = nullptr);
// Saving an edit that would leave a later dividend with no shares behind it says so in the form
// first ("Save changes anyway").
bool EditTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id txnId);
// Deletes at once (undoable); explains when a later sale depends on it, and asks first when it
// would leave a later dividend or reinvestment with no shares behind it (naming them).
bool DeleteTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id txnId);
// Prices of every holding of `account` on one date; focusSecurity's field gets the focus.
bool UpdatePrices(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id focusSecurity = tf::kNoId);
// Symbol, name, type, price history and lots of one security.
bool EditSecurity(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id securityId);

// Screenshot states: "holding_buy" (the reference AAPL purchase, filled in) and "holding_sell"
// (selling 5 AAPL). Shown modelessly over the dimmed app; returns the dialog.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace invui
