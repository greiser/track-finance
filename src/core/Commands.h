// Undo/redo command layer. UI code mutates the ledger through CommandStack::run() so every
// user action is undoable. Two flavors:
//   - fine-grained commands (transaction add/edit/delete, budget assign, clear-state toggle)
//   - SnapshotCommand: wraps any bulk operation (import, reconcile finish) by snapshotting the
//     whole database before/after (sqlite backup API; the books are small, this is cheap).
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

class Command {
public:
    virtual ~Command() = default;
    virtual std::string label() const = 0;
    virtual void apply(Ledger& l) = 0;
    virtual void revert(Ledger& l) = 0;
};

class CommandStack {
public:
    explicit CommandStack(Ledger& l) : ledger_(l) {}
    void run(std::unique_ptr<Command> c);  // applies and pushes; clears redo
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    std::string undoLabel() const { return canUndo() ? undo_.back()->label() : std::string(); }
    std::string redoLabel() const { return canRedo() ? redo_.back()->label() : std::string(); }
    void undo();
    void redo();
    void clear() { undo_.clear(); redo_.clear(); }
    std::function<void()> onChange;  // UI hook: refresh views/menus

private:
    Ledger& ledger_;
    std::vector<std::unique_ptr<Command>> undo_, redo_;
    size_t limit_ = 200;
};

std::unique_ptr<Command> makeAddTransaction(Transaction t);
std::unique_ptr<Command> makeEditTransaction(Transaction before, Transaction after);
std::unique_ptr<Command> makeDeleteTransaction(Transaction t);
// budgetId kNoId: the budget active when the command first runs.
std::unique_ptr<Command> makeSetBudget(Id categoryId, int monthKey, Money before, Money after, Id budgetId = kNoId);
std::unique_ptr<Command> makeSetClearState(Id splitId, ClearState before, ClearState after);
// Runs `op` once on apply; undo/redo restore whole-database snapshots.
std::unique_ptr<Command> makeSnapshot(std::string label, std::function<void(Ledger&)> op);

}  // namespace tf
