#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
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

TEST_CASE("findCategoryPath finds existing (and hidden) categories; ensureCategoryPath unhides them undoably") {
    Ledger l(":memory:");
    CommandStack cs(l);
    Id gig = ensureCategoryPath(l, AccountType::Income, "Side Gig");
    Id gear = ensureCategoryPath(l, AccountType::Expense, "Hobbies:Camera Gear");
    CHECK(findCategoryPath(l, AccountType::Income, "side gig") == gig);
    CHECK(findCategoryPath(l, AccountType::Expense, " hobbies : CAMERA GEAR ") == gear);
    CHECK(findCategoryPath(l, AccountType::Expense, "Side Gig") == kNoId);       // other type
    CHECK(findCategoryPath(l, AccountType::Expense, "Hobbies:Lenses") == kNoId);  // missing leaf
    CHECK(findCategoryPath(l, AccountType::Expense, "Camera Gear") == kNoId);     // not top level
    CHECK(findCategoryPath(l, AccountType::Expense, " : ") == kNoId);
    CHECK(findCategoryPath(l, AccountType::Asset, "Side Gig") == kNoId);

    setCategoryHidden(l, gig, true);
    REQUIRE(l.account(gig)->hidden);
    CHECK(findCategoryPath(l, AccountType::Income, "Side Gig") == gig);  // hidden still found
    size_t before = l.accounts().size();
    Id made = kNoId;
    cs.run(makeSnapshot("Show Category", [&made](Ledger& led) { made = ensureCategoryPath(led, AccountType::Income, "Side Gig"); }));
    CHECK(made == gig);
    CHECK_FALSE(l.account(gig)->hidden);
    CHECK(l.accounts().size() == before);  // no duplicate
    cs.undo();
    REQUIRE(l.account(gig));
    CHECK(l.account(gig)->hidden);
    cs.redo();
    CHECK_FALSE(l.account(gig)->hidden);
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

TEST_CASE("Tax line catalog: lookup, sides and labels") {
    REQUIRE(findTaxLine("SchC:8") != nullptr);
    CHECK(findTaxLine("SchC:8")->side == TaxSide::Expense);
    CHECK(taxLineLabel(*findTaxLine("SchC:8")) == "Schedule C, line 8: Advertising");
    CHECK(taxLineLabel(*findTaxLine("W2:2")) == "Form W-2, Box 2: Federal income tax withheld");
    CHECK(findTaxLine("") == nullptr);
    CHECK(findTaxLine("Nope:1") == nullptr);
    // codes are unique, and each side has lines
    for (auto& a : taxLines())
        for (auto& b : taxLines())
            if (&a != &b) CHECK(a.code != b.code);
    CHECK(taxLinesFor(TaxSide::Income).size() >= 5);
    CHECK(taxLinesFor(TaxSide::Expense).size() >= 20);
    CHECK(taxLineOrder("W2:1") < taxLineOrder("SchA:1"));
    CHECK(taxLineOrder("SchA:1") < taxLineOrder("SchC:8"));
}

TEST_CASE("Create a category with a tax line, a monthly budget and hidden, in one step") {
    Ledger l(":memory:");
    CategorySpec biz;
    biz.name = "Side Gig Costs";
    Id b = createCategory(l, biz);

    CategorySpec ads;
    ads.name = "Advertising";
    ads.parentId = b;
    ads.taxLine = "SchC:8";
    ads.monthlyBudget = Money(7500);
    ads.budgetFrom = 202609;
    ads.budgetTo = 202612;
    Id a = createCategory(l, ads);
    auto m = categoryMeta(l, a);
    CHECK(m.taxRelated);
    CHECK(m.taxLine == "SchC:8");
    CHECK(l.budgetAssigned(a, 202608).isZero());
    CHECK(l.budgetAssigned(a, 202609) == Money(7500));
    CHECK(l.budgetAssigned(a, 202612) == Money(7500));
    CHECK(l.budgetAssigned(a, 202701).isZero());
    CHECK_FALSE(l.account(a)->hidden);

    // a budget across the year end
    CategorySpec wrap;
    wrap.name = "Holiday";
    wrap.monthlyBudget = Money(100);
    wrap.budgetFrom = 202611;
    wrap.budgetTo = 202702;
    Id w = createCategory(l, wrap);
    CHECK(l.budgetAssigned(w, 202612) == Money(100));
    CHECK(l.budgetAssigned(w, 202701) == Money(100));
    CHECK(l.budgetAssigned(w, 202702) == Money(100));

    CategorySpec old;
    old.name = "Old Hobby";
    old.hidden = true;
    Id o = createCategory(l, old);
    CHECK(l.account(o)->hidden);

    // validation: an income line on an expense category, unknown line, income budget, negative budget
    CategorySpec bad;
    bad.name = "Wrong";
    bad.taxLine = "W2:1";
    CHECK_FALSE(checkNewCategory(l, bad).empty());
    CHECK_THROWS_AS(createCategory(l, bad), std::invalid_argument);
    bad.taxLine = "Nope:9";
    CHECK_FALSE(checkNewCategory(l, bad).empty());
    CategorySpec inc;
    inc.name = "Side Gig";
    inc.type = AccountType::Income;
    inc.taxLine = "SchC:1";
    CHECK(checkNewCategory(l, inc).empty());
    inc.monthlyBudget = Money(100);
    inc.budgetFrom = inc.budgetTo = 202609;
    CHECK_FALSE(checkNewCategory(l, inc).empty());
    CategorySpec neg;
    neg.name = "Neg";
    neg.monthlyBudget = Money(-100);
    neg.budgetFrom = neg.budgetTo = 202609;
    CHECK_FALSE(checkNewCategory(l, neg).empty());
}

TEST_CASE("Edit a category's tax line; type changes must keep the line valid") {
    Ledger l(":memory:");
    CategorySpec s;
    s.name = "Doctor";
    Id d = createCategory(l, s);
    CategoryEdit e = currentCategory(l, d);
    CHECK(e.taxLine.empty());
    e.taxLine = "SchA:1";
    editCategory(l, d, e);
    CHECK(categoryMeta(l, d).taxLine == "SchA:1");
    CHECK(currentCategory(l, d).taxRelated);
    // switching to income with an expense line is refused
    e.type = AccountType::Income;
    CHECK_FALSE(checkCategoryEdit(l, d, e).empty());
    // clearing the line but keeping "tax related"
    e = currentCategory(l, d);
    e.taxLine.clear();
    editCategory(l, d, e);
    CHECK(categoryMeta(l, d).taxRelated);
    CHECK(categoryMeta(l, d).taxLine.empty());
    // and not tax related at all
    e.taxRelated = false;
    editCategory(l, d, e);
    CHECK_FALSE(categoryMeta(l, d).taxRelated);
    // setCategoryTaxLine validates the side
    CHECK_THROWS_AS(setCategoryTaxLine(l, d, "SchB:1"), std::invalid_argument);
    setCategoryTaxLine(l, d, "SchA:1");
    CHECK(categoryMeta(l, d).taxLine == "SchA:1");
}

TEST_CASE("Tax summary totals tax-related categories by line, in form order") {
    Ledger l(":memory:");
    loadFixture(l);
    Id salary = idOf(l, "Income:Salary"), bonus = idOf(l, "Income:Bonus"), interest = idOf(l, "Income:Interest");
    Id medical = idOf(l, "Expenses:Health:Medical"), pharmacy = idOf(l, "Expenses:Health:Pharmacy");
    Id fed = idOf(l, "Expenses:Taxes:Federal");
    setCategoryTaxLine(l, salary, "W2:1");
    setCategoryTaxLine(l, bonus, "W2:1");
    setCategoryTaxLine(l, interest, "SchB:1");
    setCategoryTaxLine(l, medical, "SchA:1");
    setCategoryTaxLine(l, pharmacy, "SchA:1");
    setCategoryTaxLine(l, fed, "W2:2");
    setCategoryMeta(l, idOf(l, "Expenses:Gifts"), CategoryMeta{true, ""});  // tax related, no line

    Date from = Date::fromYMD(2026, 1, 1), to = Date::fromYMD(2026, 12, 31);
    auto sum = taxSummary(l, from, to);
    REQUIRE(sum.size() == 5);
    CHECK(sum[0].line->code == "W2:1");
    CHECK(sum[1].line->code == "W2:2");
    CHECK(sum[2].line->code == "SchA:1");
    CHECK(sum[3].line->code == "SchB:1");
    CHECK(sum[4].line == nullptr);
    // W-2 box 1 = salary + bonus received this year, shown positive
    auto shownIncome = [&](Id id) { return Money(-l.balance(id, std::nullopt, true).cents); };
    REQUIRE(sum[0].categories.size() == 2);
    CHECK(sum[0].total == shownIncome(salary) + shownIncome(bonus));
    CHECK(sum[0].total.cents > 0);
    CHECK(sum[2].total == splitSum(l, medical) + splitSum(l, pharmacy));
    CHECK(sum[2].transactions == l.splitCount(medical) + l.splitCount(pharmacy));
    // a date range outside the data has every line at zero
    auto none = taxSummary(l, Date::fromYMD(2020, 1, 1), Date::fromYMD(2020, 12, 31));
    for (auto& g : none) CHECK(g.total.isZero());
}

TEST_CASE("Merge and delete keep tax mappings sensible") {
    Ledger l(":memory:");
    loadFixture(l);
    Id medical = idOf(l, "Expenses:Health:Medical"), pharmacy = idOf(l, "Expenses:Health:Pharmacy");
    setCategoryTaxLine(l, pharmacy, "SchA:1");
    // merging a mapped category into an unmapped one carries the line over
    mergeCategory(l, pharmacy, medical);
    CHECK(categoryMeta(l, medical).taxLine == "SchA:1");
    // the target keeps its own line when it has one
    CategorySpec s;
    s.name = "Dental";
    s.parentId = idOf(l, "Expenses:Health");
    s.taxLine = "SchC:27a";  // deliberately different
    Id dental = createCategory(l, s);
    mergeCategory(l, dental, medical);
    CHECK(categoryMeta(l, medical).taxLine == "SchA:1");
    // deleting a mapped category drops its mapping row (no orphan meta)
    deleteCategory(l, medical, idOf(l, "Expenses:Health:Gym"));
    auto st = l.db().prepare("SELECT COUNT(*) FROM category_meta WHERE account_id=?");
    st.bind(1, medical);
    st.step();
    CHECK(st.i64(0) == 0);
}

TEST_CASE("Creating with tax line, budget and hidden is one undoable step") {
    Ledger l(":memory:");
    loadFixture(l);
    CommandStack cs(l);
    cs.run(makeSnapshot("New Category", [](Ledger& led) {
        CategorySpec s;
        s.name = "Advertising";
        s.taxLine = "SchC:8";
        s.monthlyBudget = Money(5000);
        s.budgetFrom = 202610;
        s.budgetTo = 202612;
        s.hidden = true;
        createCategory(led, s);
    }));
    Id a = idOf(l, "Expenses:Advertising");
    CHECK(l.budgetAssigned(a, 202611) == Money(5000));
    CHECK(l.account(a)->hidden);
    cs.undo();
    CHECK_FALSE(l.findAccount("Expenses:Advertising"));
    cs.redo();
    a = idOf(l, "Expenses:Advertising");
    CHECK(categoryMeta(l, a).taxLine == "SchC:8");
    CHECK(l.budgetAssigned(a, 202612) == Money(5000));
}

TEST_CASE("Books from before tax lines gain the column on open") {
    std::string path = (std::filesystem::temp_directory_path() / "tf_taxline_migrate.tfdb").string();
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(path + suffix, ec);
    }
    {
        Ledger l(path);
        l.db().exec("DROP TABLE category_meta");
        // exactly the table books made before tax lines hold (books are checked against it)
        l.db().exec("CREATE TABLE category_meta(\n  account_id INTEGER PRIMARY KEY REFERENCES accounts(id),\n  tax_related INTEGER NOT NULL DEFAULT 0)");
        Id d = l.addAccount([&] {
            Account a;
            a.parentId = l.findAccount("Expenses")->id;
            a.name = "Doctor";
            a.type = AccountType::Expense;
            return a;
        }());
        auto st = l.db().prepare("INSERT INTO category_meta(account_id,tax_related) VALUES(?,1)");
        st.bind(1, d);
        st.run();
    }
    {
        Ledger l(path);
        Id d = idOf(l, "Expenses:Doctor");
        CHECK(categoryMeta(l, d).taxRelated);
        CHECK(categoryMeta(l, d).taxLine.empty());
        setCategoryTaxLine(l, d, "SchA:1");
        CHECK(categoryMeta(l, d).taxLine == "SchA:1");
    }
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(path + suffix, ec);
    }
}
