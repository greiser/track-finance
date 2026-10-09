#include "CategoryOps.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

#include "AccountOps.h"

namespace tf {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

[[noreturn]] void fail(const std::string& why) { throw std::invalid_argument(why); }

const Account& needCategory(const Ledger& l, Id id) {
    auto* a = l.account(id);
    if (!a) fail("That category no longer exists.");
    if (!isCategoryType(a->type)) fail(a->name + " is an account, not a category.");
    return *a;
}

bool inSubtree(const Ledger& l, Id root, Id id) {
    for (Id p = id; p != kNoId;) {
        if (p == root) return true;
        auto* a = l.account(p);
        p = a ? a->parentId : kNoId;
    }
    return false;
}

const char* typeWord(AccountType t) { return t == AccountType::Income ? "income" : "expense"; }

// The root a category of type t lives under (Income / Expenses), created if missing.
Id rootFor(Ledger& l, AccountType t) { return rootAccount(l, t); }
Id rootFor(const Ledger& l, AccountType t) {
    for (auto& a : l.accounts())
        if (a.parentId == kNoId && a.type == t && a.name == Ledger::rootName(t)) return a.id;
    for (auto& a : l.accounts())
        if (a.parentId == kNoId && a.type == t) return a.id;
    return kNoId;
}

void exec(Ledger& l, const char* sql, Id a) {
    auto st = l.db().prepare(sql);
    st.bind(1, a);
    st.run();
}
void exec(Ledger& l, const char* sql, Id a, Id b) {
    auto st = l.db().prepare(sql);
    st.bind(1, a).bind(2, b);
    st.run();
}

// Moves every split and budget amount of `from` to `to` (no checks). Returns counts.
ReassignResult reassign(Ledger& l, Id from, Id to) {
    ReassignResult r;
    {
        auto st = l.db().prepare("UPDATE splits SET account_id=? WHERE account_id=?");
        st.bind(1, to).bind(2, from);
        st.run();
        r.splits = l.db().changes();
    }
    {
        auto st = l.db().prepare("SELECT COUNT(*) FROM budget WHERE account_id=? AND assigned<>0");
        st.bind(1, from);
        if (st.step()) r.budgetCells = st.i32(0);
    }
    auto mv = l.db().prepare(
        "INSERT INTO budget(account_id,month,assigned) SELECT ?,month,assigned FROM budget WHERE account_id=? "
        "ON CONFLICT(account_id,month) DO UPDATE SET assigned=assigned+excluded.assigned");
    mv.bind(1, to).bind(2, from);
    mv.run();
    exec(l, "DELETE FROM budget WHERE account_id=?", from);
    exec(l, "DELETE FROM budget WHERE account_id=? AND assigned=0", to);
    return r;
}

void removeRows(Ledger& l, Id id) {
    for (const char* sql : {"DELETE FROM budget WHERE account_id=?", "DELETE FROM budget_category WHERE account_id=?",
                            "DELETE FROM category_meta WHERE account_id=?", "DELETE FROM reconciliations WHERE account_id=?",
                            "DELETE FROM accounts WHERE id=?"})
        exec(l, sql, id);
}

}  // namespace

bool isCategory(const Ledger& l, Id id) {
    auto* a = l.account(id);
    return a && a->parentId != kNoId && isCategoryType(a->type);
}

CategoryMeta categoryMeta(const Ledger& l, Id id) {
    CategoryMeta m;
    auto st = const_cast<Ledger&>(l).db().prepare("SELECT tax_related FROM category_meta WHERE account_id=?");
    st.bind(1, id);
    if (st.step()) m.taxRelated = st.i32(0) != 0;
    return m;
}

void setCategoryMeta(Ledger& l, Id id, const CategoryMeta& m) {
    if (!m.taxRelated) {
        exec(l, "DELETE FROM category_meta WHERE account_id=?", id);
    } else {
        auto st = l.db().prepare(
            "INSERT INTO category_meta(account_id,tax_related) VALUES(?,1) ON CONFLICT(account_id) DO UPDATE SET tax_related=1");
        st.bind(1, id);
        st.run();
    }
    l.touch();
}

std::vector<const Account*> categoryParentChoices(const Ledger& l, AccountType t, Id self) {
    std::vector<const Account*> out;
    for (auto& a : l.accounts()) {
        if (a.type != t) continue;
        if (a.parentId == kNoId) {
            if (a.name == Ledger::rootName(t) || out.empty()) out.insert(out.begin(), &a);
            continue;
        }
        if (a.hidden) continue;
        if (self != kNoId && inSubtree(l, self, a.id)) continue;
        out.push_back(&a);
    }
    return out;
}

std::string checkNewCategory(const Ledger& l, const CategorySpec& s) {
    if (!isCategoryType(s.type)) return "A category is either income or expense.";
    Id parent = s.parentId == kNoId ? rootFor(l, s.type) : s.parentId;
    if (parent != kNoId) {
        auto* p = l.account(parent);
        if (!p) return "The parent category no longer exists.";
        if (p->type != s.type)
            return "An " + std::string(typeWord(s.type)) + " category can't go inside " + p->name + ", which is " +
                   (p->type == AccountType::Income ? "income." : p->type == AccountType::Expense ? "an expense." : "not a category.");
    }
    return validateAccountName(l, parent, s.name);
}

Id createCategory(Ledger& l, const CategorySpec& s) {
    if (auto why = checkNewCategory(l, s); !why.empty()) fail(why);
    DbTxn tx(l.db());
    Account a;
    a.parentId = s.parentId == kNoId ? rootFor(l, s.type) : s.parentId;
    a.name = trim(s.name);
    a.type = s.type;
    a.kind = AccountKind::Generic;
    a.description = trim(s.description);
    Id id = l.addAccount(a);
    if (s.taxRelated) setCategoryMeta(l, id, CategoryMeta{true});
    tx.commit();
    return id;
}

Id ensureCategoryPath(Ledger& l, AccountType t, const std::string& path) {
    if (!isCategoryType(t)) fail("A category is either income or expense.");
    std::vector<std::string> parts;
    std::string cur;
    for (char c : path) {
        if (c == ':') { parts.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    parts.push_back(trim(cur));
    parts.erase(std::remove(parts.begin(), parts.end(), std::string()), parts.end());
    if (parts.empty()) fail("Enter a name for the category.");
    DbTxn tx(l.db());
    Id parent = rootFor(l, t);
    for (auto& name : parts) {
        Id found = kNoId;
        for (auto* c : l.children(parent))
            if (lower(c->name) == lower(name)) { found = c->id; break; }
        if (found == kNoId) {
            CategorySpec s;
            s.name = name;
            s.type = t;
            s.parentId = parent;
            found = createCategory(l, s);
        } else if (l.account(found)->hidden) {
            setCategoryHidden(l, found, false);
        }
        parent = found;
    }
    tx.commit();
    return parent;
}

CategoryEdit currentCategory(const Ledger& l, Id id) {
    const Account& a = needCategory(l, id);
    CategoryEdit e;
    e.name = a.name;
    e.parentId = a.parentId;
    e.type = a.type;
    e.description = a.description;
    e.taxRelated = categoryMeta(l, id).taxRelated;
    return e;
}

std::string checkCategoryEdit(const Ledger& l, Id id, const CategoryEdit& e) {
    const Account& a = needCategory(l, id);
    if (a.parentId == kNoId) return a.name + " is a built-in group; it can't be renamed or moved.";
    if (!isCategoryType(e.type)) return "A category is either income or expense.";
    if (e.type != a.type) {
        auto u = categoryUsage(l, id);
        if (u.subtreeSplits > 0)
            return a.name + " has transactions, so it can't switch between income and expense. Merge it into a category of the other kind instead.";
    }
    Id parent = e.parentId == kNoId ? rootFor(l, e.type) : e.parentId;
    const Account* p = l.account(parent);
    if (!p) return "Choose where the category belongs.";
    if (p->type != e.type) return "It can't go inside " + p->name + " because that is " + (p->type == AccountType::Income ? "income." : "an expense.");
    if (inSubtree(l, id, parent)) return "A category can't be placed inside itself.";
    return validateAccountName(l, parent, e.name, id);
}

void editCategory(Ledger& l, Id id, const CategoryEdit& e) {
    if (auto why = checkCategoryEdit(l, id, e); !why.empty()) fail(why);
    Account a = *l.account(id);
    DbTxn tx(l.db());
    AccountType oldType = a.type;
    a.name = trim(e.name);
    a.parentId = e.parentId == kNoId ? rootFor(l, e.type) : e.parentId;
    a.type = e.type;
    a.description = trim(e.description);
    l.updateAccount(a);
    if (a.type != oldType) {
        for (Id d : l.descendants(id, false)) {
            Account c = *l.account(d);
            c.type = a.type;
            l.updateAccount(c);
        }
        // budget amounts only make sense on expense categories
        if (a.type == AccountType::Income)
            for (Id d : l.descendants(id, true)) exec(l, "DELETE FROM budget WHERE account_id=?", d);
    }
    setCategoryMeta(l, id, CategoryMeta{e.taxRelated});
    tx.commit();
}

void renameCategory(Ledger& l, Id id, const std::string& name) {
    CategoryEdit e = currentCategory(l, id);
    e.name = name;
    editCategory(l, id, e);
}

void moveCategory(Ledger& l, Id id, Id newParent) {
    CategoryEdit e = currentCategory(l, id);
    e.parentId = newParent;
    editCategory(l, id, e);
}

CategoryUsage categoryUsage(const Ledger& l, Id id) {
    needCategory(l, id);
    CategoryUsage u;
    u.ownSplits = l.splitCount(id);
    auto sub = l.descendants(id, true);
    u.descendants = static_cast<int>(sub.size()) - 1;
    u.children = static_cast<int>(l.children(id).size());
    auto& db = const_cast<Ledger&>(l).db();
    for (Id d : sub) {
        u.subtreeSplits += d == id ? u.ownSplits : l.splitCount(d);
        auto st = db.prepare("SELECT COUNT(*), COALESCE(SUM(assigned),0) FROM budget WHERE account_id=? AND assigned<>0");
        st.bind(1, d);
        if (st.step()) {
            u.budgetCells += st.i32(0);
            u.budgetTotal += Money(st.i64(1));
        }
    }
    return u;
}

std::vector<const Account*> replacementChoices(const Ledger& l, Id from) {
    const Account& f = needCategory(l, from);
    std::vector<const Account*> out;
    for (auto& a : l.accounts()) {
        if (a.type != f.type || a.parentId == kNoId || a.hidden) continue;
        if (inSubtree(l, from, a.id)) continue;
        bool leafAfter = true;
        for (auto* c : l.children(a.id))
            if (!inSubtree(l, from, c->id)) { leafAfter = false; break; }
        if (leafAfter) out.push_back(&a);
    }
    return out;
}

Id suggestReplacement(const Ledger& l, Id from) {
    const Account& f = needCategory(l, from);
    for (auto* a : replacementChoices(l, from))
        if (a->id == f.parentId) return a->id;
    return kNoId;
}

bool deleteNeedsReplacement(const Ledger& l, Id id) {
    auto u = categoryUsage(l, id);
    return u.subtreeSplits > 0 || u.budgetCells > 0;
}

std::string categoryDeleteBlocker(const Ledger& l, Id id) {
    const Account& a = needCategory(l, id);
    if (a.parentId == kNoId) return a.name + " is a built-in group; it can't be deleted.";
    if (deleteNeedsReplacement(l, id) && replacementChoices(l, id).empty())
        return "There is no other " + std::string(typeWord(a.type)) + " category to take " + a.name +
               "'s transactions. Create one first.";
    return {};
}

ReassignResult deleteCategory(Ledger& l, Id id, Id replacement) {
    if (auto why = categoryDeleteBlocker(l, id); !why.empty()) fail(why);
    const Account& a = *l.account(id);
    std::string name = a.name;
    bool needs = deleteNeedsReplacement(l, id);
    if (needs) {
        if (replacement == kNoId)
            fail(name + " has transactions or budget amounts. Choose the category that takes them over.");
        auto choices = replacementChoices(l, id);
        if (std::none_of(choices.begin(), choices.end(), [&](const Account* c) { return c->id == replacement; }))
            fail("Choose another " + std::string(typeWord(a.type)) + " category (not " + name + " or one of its subcategories).");
    }
    auto sub = l.descendants(id, true);
    DbTxn tx(l.db());
    ReassignResult r;
    for (Id d : sub) {
        if (needs) {
            auto part = reassign(l, d, replacement);
            r.splits += part.splits;
            r.budgetCells += part.budgetCells;
        }
    }
    // children first (foreign keys reference the parent)
    for (auto it = sub.rbegin(); it != sub.rend(); ++it) {
        removeRows(l, *it);
        ++r.removed;
    }
    tx.commit();
    l.reload();
    return r;
}

std::string checkMerge(const Ledger& l, Id from, Id into) {
    const Account& f = needCategory(l, from);
    if (f.parentId == kNoId) return f.name + " is a built-in group; it can't be merged.";
    if (!l.account(into)) return "Choose the category to merge into.";
    const Account& t = needCategory(l, into);
    if (from == into) return "Choose a different category to merge into.";
    if (t.type != f.type)
        return "Income can only merge into income, and expenses into expenses. " + t.name + " is " +
               (t.type == AccountType::Income ? "income." : "an expense.");
    if (t.parentId == kNoId) return "Choose a category, not the " + t.name + " group itself.";
    if (inSubtree(l, from, into)) return t.name + " is inside " + f.name + ". Choose a category outside it.";
    if (t.hidden) return t.name + " is hidden. Show it first, or choose another category.";
    if (!l.children(from).empty())
        return f.name + " has subcategories. Merge or move them first, or delete " + f.name + " to fold them all into one category.";
    for (auto* c : l.children(into))
        if (c->id != from) return t.name + " is a group with subcategories. Choose one of its subcategories.";
    return {};
}

ReassignResult mergeCategory(Ledger& l, Id from, Id into) {
    if (auto why = checkMerge(l, from, into); !why.empty()) fail(why);
    DbTxn tx(l.db());
    ReassignResult r = reassign(l, from, into);
    removeRows(l, from);
    r.removed = 1;
    tx.commit();
    l.reload();
    return r;
}

void setCategoryHidden(Ledger& l, Id id, bool hidden) {
    const Account& a0 = needCategory(l, id);
    if (a0.parentId == kNoId) fail(a0.name + " is a built-in group; it can't be hidden.");
    DbTxn tx(l.db());
    for (Id d : l.descendants(id, true)) {
        Account a = *l.account(d);
        if (a.hidden != hidden) {
            a.hidden = hidden;
            l.updateAccount(a);
        }
    }
    if (!hidden) {
        for (Id p = l.account(id)->parentId; p != kNoId;) {
            Account a = *l.account(p);
            if (a.hidden) {
                a.hidden = false;
                l.updateAccount(a);
            }
            p = a.parentId;
        }
    }
    tx.commit();
}

}  // namespace tf
