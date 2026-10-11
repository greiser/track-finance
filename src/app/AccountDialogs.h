// Account management UI: new / edit / close / reopen / delete. Shared by the sidebar
// ("+ Add account", right-click), the File menu and the Accounts view context menu.
//
// Every mutation runs through ctx.run(makeSnapshot(...)) and is undoable with Ctrl+Z. Fewest
// steps by design: the new-account form opens with the name focused and "Bank account" chosen,
// Enter creates; a close dialog preselects where the balance goes, Enter closes; deleting an
// empty account needs no confirmation (it is undoable), and deleting one with history explains
// why it can't and offers Close or moving its transactions instead.
#pragma once
#include <string>
#include <wx/window.h>

#include "AppContext.h"

class wxMenu;

namespace acctui {

// parentHint: an account (group) to create inside; its type preselects the account type.
void NewAccount(wxWindow* parent, AppContext& ctx, tf::Id parentHint = tf::kNoId);
void EditAccount(wxWindow* parent, AppContext& ctx, tf::Id id);
void CloseAccount(wxWindow* parent, AppContext& ctx, tf::Id id);
void ReopenAccount(wxWindow* parent, AppContext& ctx, tf::Id id);
void DeleteAccount(wxWindow* parent, AppContext& ctx, tf::Id id);

// Appends New / Edit / Close or Reopen / Delete for account `id` (kNoId: only New) using menu
// ids base..base+4, and returns true if `choice` (a selected id) was one of them and handled.
void AppendAccountItems(wxMenu& m, AppContext& ctx, tf::Id id, int base);
bool HandleAccountItem(int choice, wxWindow* parent, AppContext& ctx, tf::Id id, int base);

// Lines describing an account's number (masked) and credit for tooltips, e.g.
//   "••3391" / "Owes 1,678.00 of an 8,000.00 limit" / "Available 6,322.00   ▰▰▱▱▱▱▱▱▱▱ 21% used" /
//   "APR 24.99%: about 34.94 interest a month (estimate)". Empty when the account has none of them.
wxString DetailsTooltip(const tf::Account& a, tf::Money rawBalance);

// Screenshot states (--shot account_new / account_edit / account_close): shows the dialog
// modelessly, filled in, over the dimmed app. Returns it (owned by the frame) or nullptr.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace acctui
