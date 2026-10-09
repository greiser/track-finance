// Category management: income and expense categories are the Income / Expense accounts of the
// ledger (budget categories are the leaf Expense accounts). These operations sit on top of
// AccountOps and add what a category list needs (Quicken's Tools > Category List):
//   create (with a parent, description and tax flag), rename / edit / move, merge into another
//   category, hide / unhide, and delete. Deleting or merging never orphans a transaction: every
//   split of the removed category (and of its subcategories) is reassigned to a replacement
//   category, and its budget amounts are added to the replacement's, month by month.
//
// Every function validates its input and throws std::invalid_argument with a plain-language
// message. UI code wraps each call in makeSnapshot() (Commands.h), which makes it undoable.
//
// Tax relevance is stored per category in the `category_meta` table (created by Ledger): a
// "tax related" flag and, optionally, the tax form line the category reports on (TaxLines.h).
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"
#include "TaxLines.h"

namespace tf {

inline bool isCategoryType(AccountType t) { return t == AccountType::Income || t == AccountType::Expense; }
// True for a non-root Income / Expense account.
bool isCategory(const Ledger& l, Id id);

struct CategoryMeta {
    bool taxRelated = false;  // always true when taxLine is set
    std::string taxLine;      // TaxLines.h code, "" = no specific line
};
CategoryMeta categoryMeta(const Ledger& l, Id id);
void setCategoryMeta(Ledger& l, Id id, const CategoryMeta& m);

struct CategorySpec {
    std::string name;
    AccountType type = AccountType::Expense;  // Income or Expense
    Id parentId = kNoId;                      // kNoId = top level (the type's root)
    std::string description;
    bool taxRelated = false;
    std::string taxLine;          // TaxLines.h code (implies taxRelated); must fit the type
    Money monthlyBudget;          // expense only: assigned in every month budgetFrom..budgetTo
    int budgetFrom = 0, budgetTo = 0;  // yyyymm, inclusive
    bool hidden = false;          // create it hidden (kept for history, out of pickers)
};
// "" when the category can be created, else the reason.
std::string checkNewCategory(const Ledger& l, const CategorySpec& s);
Id createCategory(Ledger& l, const CategorySpec& s);
// Creates every missing level of a "Parent:Child" path under the type's root and returns the
// leaf (existing levels are reused, case-insensitively; hidden ones are shown again).
Id ensureCategoryPath(Ledger& l, AccountType t, const std::string& path);
// The existing category at a "Parent:Child" path under the type's root (case-insensitive,
// hidden ones included), or kNoId when any level is missing. ensureCategoryPath on such a path
// creates nothing; it only shows the hidden levels again.
Id findCategoryPath(const Ledger& l, AccountType t, const std::string& path);

// Parents a category of type t may be placed under: the type's root first, then every visible
// category of that type except `self` and its subtree. Display order.
std::vector<const Account*> categoryParentChoices(const Ledger& l, AccountType t, Id self = kNoId);

struct CategoryEdit {
    std::string name;
    Id parentId = kNoId;  // kNoId = top level
    AccountType type = AccountType::Expense;
    std::string description;
    bool taxRelated = false;
    std::string taxLine;
};
CategoryEdit currentCategory(const Ledger& l, Id id);
std::string checkCategoryEdit(const Ledger& l, Id id, const CategoryEdit& e);
// Applies a checked edit. The type (income/expense) may change only while nothing posts to the
// subtree; the subtree changes with it.
void editCategory(Ledger& l, Id id, const CategoryEdit& e);
void renameCategory(Ledger& l, Id id, const std::string& name);
void moveCategory(Ledger& l, Id id, Id newParent);  // kNoId = top level

struct CategoryUsage {
    int ownSplits = 0;      // transactions posted directly to the category
    int subtreeSplits = 0;  // including subcategories
    int children = 0;
    int descendants = 0;
    int budgetCells = 0;    // nonzero budget amounts in the subtree
    Money budgetTotal;      // sum of those amounts
};
CategoryUsage categoryUsage(const Ledger& l, Id id);

// Categories that can take over the transactions and budget amounts of `from` (and of its
// subcategories): visible leaves of the same type outside `from`'s subtree. The parent is
// included when it has no other subcategories (it becomes a leaf once `from` is gone).
std::vector<const Account*> replacementChoices(const Ledger& l, Id from);
// Quicken's rule: a subcategory's transactions go to its parent, when the parent qualifies.
Id suggestReplacement(const Ledger& l, Id from);
// True when deleting `id` must reassign transactions or budget amounts.
bool deleteNeedsReplacement(const Ledger& l, Id id);

struct ReassignResult {
    int splits = 0;       // splits moved to the replacement
    int budgetCells = 0;  // budget amounts added to the replacement
    int removed = 0;      // categories removed
};
// "" when `id` may be deleted (with a replacement when one is needed), else the reason.
std::string categoryDeleteBlocker(const Ledger& l, Id id);
// Deletes the category and its subcategories. When they hold transactions or budget amounts,
// `replacement` is required and receives all of them.
ReassignResult deleteCategory(Ledger& l, Id id, Id replacement = kNoId);
// "" when `from` can be merged into `into`, else the reason.
std::string checkMerge(const Ledger& l, Id from, Id into);
// Moves every transaction and budget amount of `from` into `into`, then removes `from`.
ReassignResult mergeCategory(Ledger& l, Id from, Id into);
// Hides (or shows) the category and its subcategories. Hidden categories leave the register
// pickers and the budget (unless money is still in them) but keep their history; showing one
// also shows its hidden parents.
void setCategoryHidden(Ledger& l, Id id, bool hidden);

// "" when `code` may be used for a category of type t (empty code always fits), else the reason.
std::string checkTaxLine(AccountType t, const std::string& code);
void setCategoryTaxLine(Ledger& l, Id id, const std::string& code);  // "" clears the line (keeps the flag)

// Tax summary: every tax-related category's own postings in [from, to], totalled by tax line in
// form order (TaxLines.h). Amounts are shown positive for both income and spending. Categories
// marked tax related without a line come last, in one group with line == nullptr.
struct TaxLineTotal {
    const TaxLine* line = nullptr;
    std::vector<Id> categories;  // display order
    std::vector<Money> amounts;  // per category, same order
    Money total;
    int transactions = 0;
};
std::vector<TaxLineTotal> taxSummary(const Ledger& l, Date from, Date to);

}  // namespace tf
