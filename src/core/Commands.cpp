#include "Commands.h"

#include "Attachments.h"

namespace tf {

void CommandStack::run(std::unique_ptr<Command> c) {
    c->apply(ledger_);
    undo_.push_back(std::move(c));
    if (undo_.size() > limit_) undo_.erase(undo_.begin());
    redo_.clear();
    if (onChange) onChange();
}

void CommandStack::undo() {
    if (undo_.empty()) return;
    auto c = std::move(undo_.back());
    undo_.pop_back();
    c->revert(ledger_);
    redo_.push_back(std::move(c));
    if (onChange) onChange();
}

void CommandStack::redo() {
    if (redo_.empty()) return;
    auto c = std::move(redo_.back());
    redo_.pop_back();
    c->apply(ledger_);
    undo_.push_back(std::move(c));
    if (onChange) onChange();
}

namespace {

class AddTxn : public Command {
public:
    explicit AddTxn(Transaction t) : t_(std::move(t)) {}
    std::string label() const override { return "Add Transaction"; }
    void apply(Ledger& l) override { l.addTransaction(t_); }  // keeps id on redo
    void revert(Ledger& l) override { l.deleteTransaction(t_.id); }

private:
    Transaction t_;
};

class EditTxn : public Command {
public:
    EditTxn(Transaction b, Transaction a) : before_(std::move(b)), after_(std::move(a)) {}
    std::string label() const override { return "Edit Transaction"; }
    void apply(Ledger& l) override { l.updateTransaction(after_); }
    void revert(Ledger& l) override { l.updateTransaction(before_); }

private:
    Transaction before_, after_;
};

// Keeps the transaction's attachments (with their contents), so undo brings them back too.
class DelTxn : public Command {
public:
    explicit DelTxn(Transaction t) : t_(std::move(t)) {}
    std::string label() const override { return "Delete Transaction"; }
    void apply(Ledger& l) override {
        att_ = captureAttachmentsFor(l, t_.id);
        l.deleteTransaction(t_.id);
    }
    void revert(Ledger& l) override {
        DbTxn tx(l.db());
        l.addTransaction(t_);
        for (auto& r : att_) {
            AttachmentRecord copy = r;
            writeAttachment(l, copy);
        }
        tx.commit();
        l.touch();
    }

private:
    Transaction t_;
    std::vector<AttachmentRecord> att_;
};

// Remembers which budget it changed (the active one when first applied). Undo / redo of a change
// made in another budget switches back to that budget, so the change is visible.
class SetBudget : public Command {
public:
    SetBudget(Id c, int m, Money b, Money a, Id budget) : cat_(c), month_(m), before_(b), after_(a), budget_(budget) {}
    std::string label() const override { return "Assign Budget"; }
    void apply(Ledger& l) override {
        if (budget_ == kNoId) budget_ = l.activeBudget();
        else l.setActiveBudget(budget_);
        l.setBudgetAssignedIn(budget_, cat_, month_, after_);
    }
    void revert(Ledger& l) override {
        l.setActiveBudget(budget_);
        l.setBudgetAssignedIn(budget_, cat_, month_, before_);
    }

private:
    Id cat_;
    int month_;
    Money before_, after_;
    Id budget_;
};

class SetClear : public Command {
public:
    SetClear(Id s, ClearState b, ClearState a) : split_(s), before_(b), after_(a) {}
    std::string label() const override { return "Toggle Cleared"; }
    void apply(Ledger& l) override { l.setSplitState(split_, after_); }
    void revert(Ledger& l) override { l.setSplitState(split_, before_); }

private:
    Id split_;
    ClearState before_, after_;
};

class Snapshot : public Command {
public:
    Snapshot(std::string label, std::function<void(Ledger&)> op) : label_(std::move(label)), op_(std::move(op)) {}
    std::string label() const override { return label_; }
    void apply(Ledger& l) override {
        if (!after_) {
            before_ = std::make_unique<Db>(":memory:");
            before_->restoreFrom(l.db());
            op_(l);
            after_ = std::make_unique<Db>(":memory:");
            after_->restoreFrom(l.db());
        } else {
            l.db().restoreFrom(*after_);
            l.reload();
        }
    }
    void revert(Ledger& l) override {
        l.db().restoreFrom(*before_);
        l.reload();
    }

private:
    std::string label_;
    std::function<void(Ledger&)> op_;
    std::unique_ptr<Db> before_, after_;
};

}  // namespace

std::unique_ptr<Command> makeAddTransaction(Transaction t) { return std::make_unique<AddTxn>(std::move(t)); }
std::unique_ptr<Command> makeEditTransaction(Transaction b, Transaction a) { return std::make_unique<EditTxn>(std::move(b), std::move(a)); }
std::unique_ptr<Command> makeDeleteTransaction(Transaction t) { return std::make_unique<DelTxn>(std::move(t)); }
std::unique_ptr<Command> makeSetBudget(Id c, int m, Money b, Money a, Id budget) { return std::make_unique<SetBudget>(c, m, b, a, budget); }
std::unique_ptr<Command> makeSetClearState(Id s, ClearState b, ClearState a) { return std::make_unique<SetClear>(s, b, a); }
std::unique_ptr<Command> makeSnapshot(std::string label, std::function<void(Ledger&)> op) {
    return std::make_unique<Snapshot>(std::move(label), std::move(op));
}

}  // namespace tf
