#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

#include "AccountOps.h"
#include "Budget.h"
#include "CategoryOps.h"
#include "Commands.h"
#include "Fixture.h"
#include "QifImport.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {

void loadFixture(Ledger& l) {
    importQifFile(l, kData + "/sample.qif");
    importBudgetCsv(l, kData + "/budget_2026.csv", 2026);
}

Id idOf(const Ledger& l, const std::string& full) {
    auto* a = l.findAccount(full);
    REQUIRE(a != nullptr);
    return a->id;
}

Money splitSum(const Ledger& l, Id id) { return l.balance(id, std::nullopt, true); }

int64_t totalSplitCount(const Ledger& l) {
    auto st = const_cast<Ledger&>(l).db().prepare("SELECT COUNT(*) FROM splits");
    st.step();
    return st.i64(0);
}

Money budgetTotal(const Ledger& l) {
    Money m;
    for (auto& [k, v] : l.allBudgetAssignments()) m += v;
    return m;
}

int64_t orphanSplits(const Ledger& l) {
    auto st = const_cast<Ledger&>(l).db().prepare(
        "SELECT COUNT(*) FROM splits s LEFT JOIN accounts a ON a.id=s.account_id WHERE a.id IS NULL");
    st.step();
    return st.i64(0);
}

// Cash identity of the envelope budget (see Budget.h): To Budget + available == budget cash.
void checkBudgetIdentity(const Ledger& l, int monthKey) {
    BudgetEngine e(l);
    auto m = e.month(monthKey);
    CHECK(m.toBudget + m.available == m.budgetCash);
}

}  // namespace

TEST_CASE("Create expense and income categories with subcategories") {
    Ledger l(":memory:");
    CategorySpec pets;
    pets.name = "Pets";
    Id p = createCategory(l, pets);
    CHECK(l.account(p)->fullName == "Expenses:Pets");
    CHECK(l.account(p)->type == AccountType::Expense);

    CategorySpec vet;
    vet.name = "Vet";
    vet.parentId = p;
    vet.description = "Checkups and shots";
    vet.taxRelated = true;
    Id v = createCategory(l, vet);
    CHECK(l.account(v)->fullName == "Expenses:Pets:Vet");
    CHECK(l.account(v)->description == "Checkups and shots");
    CHECK(categoryMeta(l, v).taxRelated);
    CHECK_FALSE(categoryMeta(l, p).taxRelated);

    CategorySpec gig;
    gig.name = "Side Gig";
    gig.type = AccountType::Income;
    Id g = createCategory(l, gig);
    CHECK(l.account(g)->fullName == "Income:Side Gig");

    // Vet is the budget leaf now; Pets is its group.
    auto cats = l.budgetCategories();
    CHECK(std::any_of(cats.begin(), cats.end(), [&](const Account* a) { return a->id == v; }));
    CHECK(std::none_of(cats.begin(), cats.end(), [&](const Account* a) { return a->id == p; }));

    // validation: duplicates (case-insensitive), empty, colon, type mismatch with the parent
    CHECK_THROWS_AS(createCategory(l, pets), std::invalid_argument);
    CategorySpec dup = vet;
    dup.name = "vet";
    CHECK_THROWS_AS(createCategory(l, dup), std::invalid_argument);
    CategorySpec empty;
    CHECK_FALSE(checkNewCategory(l, empty).empty());
    CategorySpec colon;
    colon.name = "A:B";
    CHECK_FALSE(checkNewCategory(l, colon).empty());
    CategorySpec wrong;
    wrong.name = "Tips";
    wrong.type = AccountType::Income;
    wrong.parentId = p;
    CHECK_FALSE(checkNewCategory(l, wrong).empty());
    CategorySpec asset;
    asset.name = "Car";
    asset.type = AccountType::Asset;
    CHECK_FALSE(checkNewCategory(l, asset).empty());
    // the same name may exist under another parent
    CategorySpec vet2;
    vet2.name = "Vet";
    CHECK_NOTHROW(createCategory(l, vet2));
}

TEST_CASE("ensureCategoryPath creates missing levels and reuses existing ones") {
    Ledger l(":memory:");
    Id gym = ensureCategoryPath(l, AccountType::Expense, "Health : Gym Membership");
    CHECK(l.account(gym)->fullName == "Expenses:Health:Gym Membership");
    Id again = ensureCategoryPath(l, AccountType::Expense, "health:gym membership");
    CHECK(again == gym);
    Id tips = ensureCategoryPath(l, AccountType::Income, "Tips");
    CHECK(l.account(tips)->fullName == "Income:Tips");
    CHECK_THROWS_AS(ensureCategoryPath(l, AccountType::Expense, " : "), std::invalid_argument);
}

TEST_CASE("Rename and move categories keep their transactions and budget") {
    Ledger l(":memory:");
    loadFixture(l);
    Id groceries = idOf(l, "Expenses:Food:Groceries");
    int n = l.splitCount(groceries);
    REQUIRE(n > 0);
    Money bal = splitSum(l, groceries);
    Money sep = l.budgetAssigned(groceries, 202609);
    REQUIRE_FALSE(sep.isZero());

    renameCategory(l, groceries, "Supermarket");
    CHECK(l.account(groceries)->fullName == "Expenses:Food:Supermarket");
    CHECK(l.splitCount(groceries) == n);

    Id shopping = idOf(l, "Expenses:Shopping");
    moveCategory(l, groceries, shopping);
    CHECK(l.account(groceries)->fullName == "Expenses:Shopping:Supermarket");
    CHECK(splitSum(l, groceries) == bal);
    CHECK(l.budgetAssigned(groceries, 202609) == sep);
    moveCategory(l, groceries, kNoId);  // top level
    CHECK(l.account(groceries)->fullName == "Expenses:Supermarket");

    // invalid edits
    Id food = idOf(l, "Expenses:Food");
    Id coffee = idOf(l, "Expenses:Food:Coffee");
    CHECK_THROWS_AS(moveCategory(l, food, coffee), std::invalid_argument);  // into itself
    CHECK_THROWS_AS(renameCategory(l, coffee, "Dining Out"), std::invalid_argument);  // sibling clash
    CHECK_THROWS_AS(moveCategory(l, coffee, idOf(l, "Income:Salary")), std::invalid_argument);  // other type
    CHECK_THROWS_AS(renameCategory(l, idOf(l, "Expenses"), "Spending"), std::invalid_argument);  // root
    CategoryEdit e = currentCategory(l, coffee);
    e.type = AccountType::Income;
    CHECK_FALSE(checkCategoryEdit(l, coffee, e).empty());  // has transactions

    // an unused category may switch type; its budget rows go away
    CategorySpec s;
    s.name = "Raffle";
    Id raffle = createCategory(l, s);
    l.setBudgetAssigned(raffle, 202610, Money(1000));
    CategoryEdit re = currentCategory(l, raffle);
    re.type = AccountType::Income;
    re.parentId = kNoId;
    editCategory(l, raffle, re);
    CHECK(l.account(raffle)->fullName == "Income:Raffle");
    CHECK(l.budgetAssigned(raffle, 202610).isZero());
}

TEST_CASE("Delete an empty category directly") {
    Ledger l(":memory:");
    CategorySpec s;
    s.name = "Pets";
    Id p = createCategory(l, s);
    CHECK_FALSE(deleteNeedsReplacement(l, p));
    auto r = deleteCategory(l, p);
    CHECK(r.removed == 1);
    CHECK(r.splits == 0);
    CHECK_FALSE(l.findAccount("Expenses:Pets"));
    CHECK_THROWS_AS(deleteCategory(l, idOf(l, "Expenses")), std::invalid_argument);
}

TEST_CASE("Delete a category with transactions reassigns every split and its budget amounts") {
    Ledger l(":memory:");
    loadFixture(l);
    Id groceries = idOf(l, "Expenses:Food:Groceries");
    Id dining = idOf(l, "Expenses:Food:Dining Out");
    int nG = l.splitCount(groceries), nD = l.splitCount(dining);
    Money balG = splitSum(l, groceries), balD = splitSum(l, dining);
    Money bG = l.budgetAssigned(groceries, 202609), bD = l.budgetAssigned(dining, 202609);
    int64_t splitsBefore = totalSplitCount(l);
    Money budgetBefore = budgetTotal(l);
    Money expensesBefore = splitSum(l, idOf(l, "Expenses"));

    REQUIRE(deleteNeedsReplacement(l, groceries));
    // a replacement is mandatory, and must be another expense leaf outside the subtree
    CHECK_THROWS_AS(deleteCategory(l, groceries), std::invalid_argument);
    CHECK_THROWS_AS(deleteCategory(l, groceries, groceries), std::invalid_argument);
    CHECK_THROWS_AS(deleteCategory(l, groceries, idOf(l, "Income:Salary")), std::invalid_argument);
    CHECK_THROWS_AS(deleteCategory(l, groceries, idOf(l, "Expenses:Food")), std::invalid_argument);  // still a group
    CHECK(l.findAccount("Expenses:Food:Groceries"));  // nothing happened

    auto r = deleteCategory(l, groceries, dining);
    CHECK(r.splits == nG);
    CHECK(r.removed == 1);
    CHECK(r.budgetCells > 0);
    CHECK_FALSE(l.findAccount("Expenses:Food:Groceries"));
    CHECK(l.splitCount(dining) == nG + nD);
    CHECK(splitSum(l, dining) == balG + balD);
    CHECK(l.budgetAssigned(dining, 202609) == bG + bD);
    CHECK(totalSplitCount(l) == splitsBefore);  // nothing orphaned or lost
    CHECK(orphanSplits(l) == 0);
    CHECK(budgetTotal(l) == budgetBefore);
    CHECK(splitSum(l, idOf(l, "Expenses")) == expensesBefore);
    checkBudgetIdentity(l, 202609);
}

TEST_CASE("Delete a parent category folds its subcategories into the replacement") {
    Ledger l(":memory:");
    loadFixture(l);
    Id food = idOf(l, "Expenses:Food");
    Id shoppingOnline = idOf(l, "Expenses:Shopping:Online");
    Money foodBal = splitSum(l, food), onlineBal = splitSum(l, shoppingOnline);
    Money foodBudget;
    for (Id d : l.descendants(food)) foodBudget += l.budgetAssigned(d, 202609);
    Money onlineBudget = l.budgetAssigned(shoppingOnline, 202609);
    auto u = categoryUsage(l, food);
    CHECK(u.children == 3);
    CHECK(u.subtreeSplits > 0);

    auto r = deleteCategory(l, food, shoppingOnline);
    CHECK(r.removed == 4);
    CHECK(r.splits == u.subtreeSplits);
    CHECK_FALSE(l.findAccount("Expenses:Food"));
    CHECK_FALSE(l.findAccount("Expenses:Food:Coffee"));
    CHECK(splitSum(l, shoppingOnline) == foodBal + onlineBal);
    CHECK(l.budgetAssigned(shoppingOnline, 202609) == foodBudget + onlineBudget);
    CHECK(orphanSplits(l) == 0);
    checkBudgetIdentity(l, 202609);
}

TEST_CASE("A subcategory's parent is suggested when it becomes a leaf") {
    Ledger l(":memory:");
    CategorySpec pets;
    pets.name = "Pets";
    Id p = createCategory(l, pets);
    CategorySpec vet;
    vet.name = "Vet";
    vet.parentId = p;
    Id v = createCategory(l, vet);
    CHECK(suggestReplacement(l, v) == p);
    CategorySpec food;
    food.name = "Food";
    food.parentId = p;
    createCategory(l, food);
    CHECK(suggestReplacement(l, v) == kNoId);  // Pets keeps another subcategory
    auto choices = replacementChoices(l, v);
    CHECK(std::none_of(choices.begin(), choices.end(), [&](const Account* a) { return a->id == p || a->id == v; }));
}

TEST_CASE("Merge moves transactions and budget amounts, then removes the source") {
    Ledger l(":memory:");
    loadFixture(l);
    Id coffee = idOf(l, "Expenses:Food:Coffee");
    Id dining = idOf(l, "Expenses:Food:Dining Out");
    int nC = l.splitCount(coffee), nD = l.splitCount(dining);
    Money sum = splitSum(l, coffee) + splitSum(l, dining);
    Money b8 = l.budgetAssigned(coffee, 202608) + l.budgetAssigned(dining, 202608);
    Money budgetBefore = budgetTotal(l);

    CHECK_FALSE(checkMerge(l, coffee, coffee).empty());
    CHECK_FALSE(checkMerge(l, coffee, idOf(l, "Income:Salary")).empty());
    CHECK_FALSE(checkMerge(l, idOf(l, "Expenses:Food"), dining).empty());  // has subcategories
    CHECK_FALSE(checkMerge(l, coffee, idOf(l, "Expenses:Auto")).empty());  // group target
    CHECK(checkMerge(l, coffee, dining).empty());

    auto r = mergeCategory(l, coffee, dining);
    CHECK(r.splits == nC);
    CHECK(r.removed == 1);
    CHECK_FALSE(l.findAccount("Expenses:Food:Coffee"));
    CHECK(l.splitCount(dining) == nC + nD);
    CHECK(splitSum(l, dining) == sum);
    CHECK(l.budgetAssigned(dining, 202608) == b8);
    CHECK(budgetTotal(l) == budgetBefore);
    CHECK(orphanSplits(l) == 0);
    checkBudgetIdentity(l, 202609);

    // income merges into income
    Id bonus = idOf(l, "Income:Bonus");
    Id salary = idOf(l, "Income:Salary");
    Money inc = splitSum(l, bonus) + splitSum(l, salary);
    mergeCategory(l, bonus, salary);
    CHECK(splitSum(l, salary) == inc);
}

TEST_CASE("Hide and unhide categories; hidden history stays in the budget") {
    Ledger l(":memory:");
    loadFixture(l);
    Id food = idOf(l, "Expenses:Food");
    Id coffee = idOf(l, "Expenses:Food:Coffee");
    BudgetEngine e(l);
    auto before = e.month(202609);

    setCategoryHidden(l, food, true);
    CHECK(l.account(food)->hidden);
    CHECK(l.account(coffee)->hidden);  // subcategories follow
    auto cats = l.budgetCategories();
    CHECK(std::none_of(cats.begin(), cats.end(), [&](const Account* a) { return a->id == coffee; }));
    // the money is still accounted for: totals and the cash identity are unchanged
    auto after = e.month(202609);
    CHECK(after.toBudget == before.toBudget);
    CHECK(after.available == before.available);
    auto* line = after.line(coffee);
    REQUIRE(line != nullptr);
    CHECK(line->hidden);
    checkBudgetIdentity(l, 202609);
    CHECK(l.splitCount(coffee) > 0);  // history kept

    // showing a subcategory shows its parent too
    setCategoryHidden(l, coffee, false);
    CHECK_FALSE(l.account(coffee)->hidden);
    CHECK_FALSE(l.account(food)->hidden);
    CHECK(l.account(idOf(l, "Expenses:Food:Groceries"))->hidden);
    setCategoryHidden(l, food, false);
    CHECK_FALSE(l.account(idOf(l, "Expenses:Food:Groceries"))->hidden);

    // an unused hidden category is not an envelope
    CategorySpec s;
    s.name = "Retired";
    Id ret = createCategory(l, s);
    setCategoryHidden(l, ret, true);
    CHECK(e.month(202609).line(ret) == nullptr);
    CHECK_THROWS_AS(setCategoryHidden(l, idOf(l, "Expenses"), true), std::invalid_argument);
}

TEST_CASE("Category operations are undoable through snapshot commands") {
    Ledger l(":memory:");
    loadFixture(l);
    CommandStack cs(l);
    Id groceries = idOf(l, "Expenses:Food:Groceries");
    Id dining = idOf(l, "Expenses:Food:Dining Out");
    int nG = l.splitCount(groceries);
    Money bG = l.budgetAssigned(groceries, 202609);
    Money bD = l.budgetAssigned(dining, 202609);

    cs.run(makeSnapshot("New Category", [](Ledger& led) {
        CategorySpec s;
        s.name = "Pets";
        Id p = createCategory(led, s);
        CategorySpec v;
        v.name = "Vet";
        v.parentId = p;
        createCategory(led, v);
    }));
    CHECK(l.findAccount("Expenses:Pets:Vet"));
    cs.run(makeSnapshot("Rename Category", [](Ledger& led) { renameCategory(led, led.findAccount("Expenses:Pets")->id, "Pet Care"); }));
    CHECK(l.findAccount("Expenses:Pet Care:Vet"));
    cs.run(makeSnapshot("Delete Category", [groceries, dining](Ledger& led) { deleteCategory(led, groceries, dining); }));
    CHECK_FALSE(l.findAccount("Expenses:Food:Groceries"));
    cs.run(makeSnapshot("Hide Category", [dining](Ledger& led) { setCategoryHidden(led, dining, true); }));
    CHECK(l.account(dining)->hidden);

    cs.undo();  // hide
    CHECK_FALSE(l.account(dining)->hidden);
    cs.undo();  // delete
    REQUIRE(l.findAccount("Expenses:Food:Groceries"));
    CHECK(l.splitCount(groceries) == nG);
    CHECK(l.budgetAssigned(groceries, 202609) == bG);
    CHECK(l.budgetAssigned(dining, 202609) == bD);
    cs.undo();  // rename
    CHECK(l.findAccount("Expenses:Pets:Vet"));
    cs.undo();  // create
    CHECK_FALSE(l.findAccount("Expenses:Pets"));
    cs.redo();
    cs.redo();
    cs.redo();
    CHECK(l.findAccount("Expenses:Pet Care:Vet"));
    CHECK_FALSE(l.findAccount("Expenses:Food:Groceries"));
    CHECK(l.budgetAssigned(dining, 202609) == bG + bD);
}
