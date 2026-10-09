// Category management UI: new / edit (rename, move, type, description, tax) / merge / hide /
// delete. Shared by the Categories screen, the budget, the register entry row (create on the
// fly) and the menus.
//
// Every mutation runs through ctx.run(makeSnapshot(...)) and is undoable with Ctrl+Z. Fewest
// steps by design: the new-category form opens with the name focused and Expense chosen, Enter
// creates; deleting an empty category needs no confirmation (it is undoable); deleting one with
// transactions or budget amounts asks only where they go (type to filter, Enter), so nothing is
// ever left uncategorized.
#pragma once
#include <string>
#include <wx/string.h>
#include <wx/window.h>

#include "AppContext.h"

class wxMenu;

namespace catui {

// "Food › Groceries" (the path without the Income / Expenses root).
wxString PathLabel(const tf::Ledger& l, tf::Id id);

// Opens the new-category form. parentHint: a category (or root) to create inside; its type
// wins over `type`. Returns the new category's id, or kNoId when cancelled.
tf::Id NewCategory(wxWindow* parent, AppContext& ctx, tf::AccountType type = tf::AccountType::Expense,
                   tf::Id parentHint = tf::kNoId, const wxString& name = {});
// Edit form (rename, move, type, description, tax). focusParent: open with the parent picker
// focused ("Move to..."). Returns the category to select afterwards: the merge target when the
// form's Merge... was used, else `id`.
tf::Id EditCategory(wxWindow* parent, AppContext& ctx, tf::Id id, bool focusParent = false);
void DeleteCategory(wxWindow* parent, AppContext& ctx, tf::Id id);
// Returns the category `id` was merged into, or kNoId when nothing was merged.
tf::Id MergeCategory(wxWindow* parent, AppContext& ctx, tf::Id id);
void ToggleHidden(wxWindow* parent, AppContext& ctx, tf::Id id);

// Tools > Tax Summary: tax-related categories totalled by form line (this year / last year).
// Returns true when the user asked to go map categories (open the category list).
bool ShowTaxSummary(wxWindow* parent, AppContext& ctx);

// Context-menu items for category `id` (kNoId: only New) using ids base..base+7. Handle returns
// true when `choice` was one of them. `select` receives the category to select afterwards: one
// made from the menu, or the target of a merge (kNoId: keep the selection).
void AppendCategoryItems(wxMenu& m, AppContext& ctx, tf::Id id, int base);
bool HandleCategoryItem(int choice, wxWindow* parent, AppContext& ctx, tf::Id id, int base, tf::Id* select = nullptr);

// Screenshot states (--shot category_new / category_delete): shows the dialog modelessly,
// filled in, over the dimmed app. Returns it (owned by the frame) or nullptr.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace catui
