// Ledger: the SQLite-backed double-entry book. UI-independent.
//
// Ownership/threading: one Ledger per open file, used from one thread.
// Every mutating call bumps revision(); views compare against a cached revision to know
// when to reload. Mutations that must be undoable go through CommandStack (Commands.h).
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Db.h"
#include "Types.h"

namespace tf {

struct RegisterRow {
    Id txnId = kNoId;
    Id splitId = kNoId;        // first split of this txn in the register account
    Date date;
    std::string num;
    std::string payee;
    std::string memo;          // txn memo, or split memo if txn memo empty
    Id counterId = kNoId;      // the other account when exactly one, else kNoId
    std::string counterName;   // other account full name, or "-- Split --"
    int splitCount = 0;        // total splits in txn
    Money amount;              // raw signed amount on this account (sum of its splits)
    Money balance;             // running raw balance after this row
    ClearState state = ClearState::Uncleared;
    bool hasFitid = false;
};

struct MonthTotals {
    int monthKey = 0;  // yyyymm
    Money income;      // positive = earned
    Money expense;     // positive = spent
};

class Ledger {
public:
    // Opens (creating if needed) a ledger file. path ":memory:" gives a scratch ledger.
    explicit Ledger(const std::string& path);
    ~Ledger();

    Db& db() const { return db_; }  // db_ is mutable: read-only queries from const code
    const std::string& path() const { return path_; }
    uint64_t revision() const { return revision_; }
    void touch() { ++revision_; }
    // Re-read caches after the DB was replaced underneath (undo snapshots, restoreFrom).
    void reload();
    // After restoreFrom() with a book that may predate the current schema (screenshots load a
    // file into memory this way): add any missing columns/tables, then reload.
    void upgradeAndReload();

    // ---- accounts ----
    // All accounts in tree display order (type order, then path).
    const std::vector<Account>& accounts() const { return accounts_; }
    const Account* account(Id id) const;
    const Account* findAccount(const std::string& fullName) const;  // case-insensitive
    std::vector<const Account*> children(Id parent) const;          // kNoId = top level
    std::vector<Id> descendants(Id id, bool includeSelf = true) const;
    // Creates every missing level of "A:B:C". Missing parents get the same type, kind Generic.
    Id ensureAccount(const std::string& fullName, AccountType type, AccountKind kind = AccountKind::Generic);
    Id addAccount(const Account& a);  // a.parentId/name/type... ; returns new id
    void updateAccount(const Account& a);
    // Standard roots (created on new file): Assets, Liabilities, Income, Expenses, Equity
    static const char* rootName(AccountType t);
    // Leaf expense accounts (budget categories), in display order. Hidden ones only on request.
    std::vector<const Account*> budgetCategories(bool includeHidden = false) const;

    // ---- transactions ----
    // Inserts t (and its splits); fills ids. If t.id != 0 the id is reused (undo/redo).
    // Throws if splits do not balance or reference unknown accounts.
    Id addTransaction(Transaction& t);
    void updateTransaction(const Transaction& t);  // replaces all splits
    void deleteTransaction(Id id);
    std::optional<Transaction> transaction(Id id) const;
    std::vector<Transaction> transactions(Date from = Date(), Date to = Date(99991231)) const;
    int transactionCount() const;
    int splitCount(Id accountId) const;
    void setSplitState(Id splitId, ClearState s, Date reconcileDate = Date());
    void setSplitFitid(Id splitId, const std::string& fitid);
    // Split in `accountId` that carries this FITID, if any.
    std::optional<Id> findSplitByFitid(Id accountId, const std::string& fitid) const;

    // ---- register / balances ----
    std::vector<RegisterRow> registerRows(Id accountId) const;
    // Raw (debit-positive) balance; includeChildren sums the subtree. asOf inclusive.
    Money balance(Id accountId, std::optional<Date> asOf = std::nullopt, bool includeChildren = true) const;
    // Sum of splits in account with state Reconciled (or Cleared+Reconciled).
    Money reconciledBalance(Id accountId, bool includeCleared = false) const;
    // Own (not subtree) raw balance of every account.
    std::unordered_map<Id, Money> allBalances(std::optional<Date> asOf = std::nullopt) const;
    // Rolls own balances up to every ancestor.
    std::unordered_map<Id, Money> rollUp(const std::unordered_map<Id, Money>& own) const;
    // Own raw activity of each account between from..to inclusive.
    std::unordered_map<Id, Money> activity(Date from, Date to) const;
    std::vector<MonthTotals> incomeExpenseByMonth(int fromMonthKey, int toMonthKey) const;
    // Net worth (assets - liabilities, display sign) at the end of each month.
    std::vector<std::pair<int, Money>> netWorthByMonth(int fromMonthKey, int toMonthKey) const;
    // Own raw balances brought forward into a period that starts on `start`: everything dated
    // before `start`, plus opening-balance entries (transactions with an Equity split) dated on
    // `start` itself. A report whose period begins on the book's first day therefore opens at the
    // opening balances rather than at zero or after the first day's activity. Movement from here
    // to allBalances(end) is the period's income, expense and equity activity, so a net worth
    // roll-forward ties exactly.
    std::unordered_map<Id, Money> balancesBroughtForward(Date start) const;
    Date firstTransactionDate() const;
    Date lastTransactionDate() const;

    // ---- payees ----
    std::vector<std::string> payees() const;
    // Most recent counter-account used with this payee (case-insensitive), for autofill.
    std::optional<Id> lastCounterAccountForPayee(const std::string& payee, Id fromAccount) const;

    // ---- budget storage (math lives in Budget.h; named budgets in Budgets.h) ----
    // A book holds any number of named budgets (table `budgets`); every budget amount belongs to
    // one of them. The calls without a budget id act on the active budget (the one the Budget
    // view shows, remembered in the book's meta `active_budget`).
    Id activeBudget() const { return activeBudget_; }
    void setActiveBudget(Id budgetId);
    Money budgetAssigned(Id categoryId, int monthKey) const;
    Money budgetAssignedIn(Id budgetId, Id categoryId, int monthKey) const;
    void setBudgetAssigned(Id categoryId, int monthKey, Money amount);
    void setBudgetAssignedIn(Id budgetId, Id categoryId, int monthKey, Money amount);
    std::map<std::pair<Id, int>, Money> allBudgetAssignments() const;
    std::map<std::pair<Id, int>, Money> allBudgetAssignments(Id budgetId) const;
    bool carryNegative(Id categoryId) const;
    void setCarryNegative(Id categoryId, bool on);

    // ---- reconcile history ----
    void recordReconciliation(Id accountId, Date statementDate, Money statementBalance);
    std::optional<std::pair<Date, Money>> lastReconciliation(Id accountId) const;

    // ---- meta ----
    std::string meta(const std::string& key, const std::string& def = "") const;
    void setMeta(const std::string& key, const std::string& value);

private:
    void createSchema();
    void migrateBudgets();
    void loadActiveBudget();
    void loadAccounts();
    Id payeeId(const std::string& name);  // creates if missing; 0 for empty
    void writeAccountInfo(Id id, const Account& a);  // number / APR / limit row (removed when all empty)
    void insertSplits(const Transaction& t);

    std::string path_;
    mutable Db db_;
    uint64_t revision_ = 1;
    Id activeBudget_ = kNoId;
    std::vector<Account> accounts_;
    std::unordered_map<Id, size_t> accountIndex_;
    std::unordered_map<std::string, Id> payeeCache_;
};

}  // namespace tf
