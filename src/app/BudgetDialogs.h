// Named budgets UI: the New budget form, the Budgets manager (rename, duplicate, delete, set
// default, open) and the shared actions behind the Budget menu and the budget switcher.
//
// Every change to the set of budgets runs as one undoable snapshot command (Ctrl+Z restores a
// deleted budget with every amount). Switching the active budget and choosing a comparison are
// view state, not edits: they are remembered in the book (meta) and not put on the undo stack.
#pragma once
#include <string>
#include <wx/string.h>
#include <wx/window.h>

#include "AppContext.h"

class wxMenu;

namespace budgetui {

// Opens the New budget form. Returns the new budget (made active), or kNoId when cancelled.
tf::Id NewBudget(wxWindow* parent, AppContext& ctx);
// The Budgets manager. Returns when closed; Open switches to the selected budget.
void ManageBudgets(wxWindow* parent, AppContext& ctx);
// Rename form for one budget. Returns true when renamed.
bool RenameBudget(wxWindow* parent, AppContext& ctx, tf::Id id);
// Exact copy named "<name> 2" (the next free name), made active. Returns it.
tf::Id DuplicateBudget(AppContext& ctx, tf::Id id);
// Deletes (undoable; no confirmation). The last budget cannot be deleted (says why).
bool DeleteBudget(wxWindow* parent, AppContext& ctx, tf::Id id);
void SetDefault(AppContext& ctx, tf::Id id);
// Makes `id` the active budget (remembered in the book) and refreshes the app.
void SwitchTo(AppContext& ctx, tf::Id id);

// Budget compared beside the active one in the Budget view (kNoId = none). Remembered in the book.
tf::Id CompareBudget(const tf::Ledger& l);
void SetCompare(AppContext& ctx, tf::Id id);

// Menu items for the budget switcher / Budget menu, ids base..base+kMenuSpan-1. Handle returns
// true when `choice` was one of them.
constexpr int kMenuSpan = 120;
void AppendBudgetItems(wxMenu& m, AppContext& ctx, int base, bool withAccelerators);
bool HandleBudgetItem(int choice, wxWindow* parent, AppContext& ctx, int base);

// Screenshot states. AddShotBudgets: (in-memory copy only) "Lean 2026" (2026 Budget at 90%) and
// "2027 draft" (2027 from the average of the last 3 months), the fixture's budget stays active.
void AddShotBudgets(tf::Ledger& l, tf::Date today);
// --shot budget_list / budget_new: shows the dialog modelessly over the dimmed app.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace budgetui
