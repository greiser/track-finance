// Import flow (one screen, three states):
//   Empty   -> drop zone / "Choose file..."
//   Preview -> OFX review: a summary strip (target account, statement balance, projected cleared
//              balance after import, register balance) above one table grouped into
//              New / Matched / Already imported / In register but not on the statement.
//              Every bank item has an include checkbox; New items have a category picker; the
//              account is a picker too. One click "Import N transactions".
//              QIF: summary card.
//   MapCsv  -> CSV column mapping (CsvMapPanel): shown for a file whose format is new and not
//              recognised with confidence, or on "Edit mapping". A known format (stored profile, by
//              header signature) or a confidently detected one goes straight to the review, which
//              is the same table as OFX (duplicates, matches, new items with payee and category).
//              Into an investment account the columns take the brokerage roles (Action, Symbol,
//              Shares, Price, ...), and the review is the investment statement's (PreviewInv); a
//              brokerage format is mapped by a person the first time.
//   Done    -> the target account's register right after the import: a bank-reconciliation strip
//              (bank opening -> cleared = bank closing, not yet cleared, register balance), then
//              the register newest first, grouped into "this statement" and earlier, with every row
//              marked Added / Cleared by bank / Not yet cleared / Reconciled, a working filter, and
//              "Undo import" + "Reconcile now" (prefilled from the statement's ledger balance).
#pragma once
#include <memory>
#include <optional>
#include <vector>

#include "CsvImport.h"
#include "InvImport.h"
#include "OfxImport.h"
#include "ViewBase.h"

class HeaderBar;
class FlatButton;
class ImportCanvas;
class CsvMapPanel;

class ImportView : public ViewBase {
public:
    enum class Stage { Empty, PreviewOfx, PreviewQif, Done, MapCsv, PreviewInv };

    // One display row of the OFX review table (built from the plan + ledger, not in paint).
    struct Row {
        // Rewrite: a transaction already in another account that importing changes (its category
        // becomes the transfer into this account); AcctId: the file's account number disagrees with
        // what is remembered (one row: "remember" or just this time).
        enum class Kind { New, Match, Duplicate, Outstanding, Rewrite, AcctId };
        static constexpr int kAcctIdItem = -50;  // Row::item of the AcctId row
        Kind kind = Kind::New;
        int item = -1;             // index into plan items; -1 for Outstanding register items
        tf::Date date;
        wxString payee;
        wxString bank;             // bank's NAME (+ memo)
        wxString category;         // proposed (New) or the register's category (Match)
        wxString match;            // how it matched: "same day", "#1049", ...
        tf::Money amount;
        bool include = false;
        bool toggleable = false;
        bool catWarn = false;      // New: no category to go on (Uncategorized)
    };
    // Balance projection for the summary strip.
    struct Summary {
        wxString accountName;
        wxString accountHow;       // why this account was chosen
        bool accountRecognised = false;
        tf::Date stmtDate;
        bool hasStmtBalance = false;
        tf::Money stmtBalance;
        tf::Money clearedNow;      // cleared+reconciled through stmtDate, today
        tf::Money clearedAfter;    // ... after applying the plan as currently selected
        tf::Money registerNow, registerAfter;
        int newIncluded = 0, matchIncluded = 0, outstanding = 0;
        int rewrites = 0, rewriteIncluded = 0;
        wxString rewriteNote;              // "Will change 1 existing transaction in Checking: Uncategorized -> transfer to Visa"
        wxString acctIdNote;               // the AcctId section's explanation
        wxString notes;                    // what the parser skipped ("Skipped 1 transaction: ...")
        tf::Money outstandingSum;
        tf::Money deposits, withdrawals;   // included bank items
        tf::OfxStatementTotals bank;       // the bank's own arithmetic (all items)
        bool hasRec = false;               // last reconciliation (record, else last reconciled split)
        tf::Date recDate;
        tf::Money recBalance;
    };
    // One register row of the Done screen.
    struct DoneRow {
        enum class Mark { Added, Matched, Outstanding, Reconciled, Cleared, Open };
        Mark mark = Mark::Open;
        int band = 0;              // 0 after statement, 1 statement period, 2 before statement
        tf::RegisterRow r;
        wxString category;
    };
    enum class DoneFilter { All, ThisImport, Added, NotCleared };
    struct DoneInfo {
        tf::Id account = tf::kNoId;
        wxString accountName, file;
        int added = 0, matched = 0, duplicates = 0;
        tf::Date start, end, stmtDate;
        tf::OfxStatementTotals bank;
        tf::Money registerBefore, registerAfter, cleared, notCleared;
        int notClearedCount = 0;
        wxString notClearedWhat;
        bool hasRec = false;
        tf::Date recDate;
        tf::Money recBalance;
        std::vector<std::string> addedFitids, matchedFitids;
    };

    // Investment statement review (PreviewInv): the strip above the table.
    struct InvSummary {
        wxString accountName, accountHow;
        bool accountRecognised = false;
        bool hasStmtCash = false;
        tf::Money stmtCash, cashNow, cashAfter;
        tf::Date stmtDate;
        int matchedSecs = 0, newSecs = 0, conflictSecs = 0, nNew = 0, nIncluded = 0, errors = 0;
        wxString newSymbols;
    };

    ImportView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    // "default"/"preview" (sample OFX), "empty", "done"; "csv_map" / "csv_review" (sample CSV);
    // "import_brokerage_csv" / "import_brokerage_csv_review" (sample brokerage CSV into Brokerage)
    bool ApplyState(const wxString& state) override;
    wxString Title() const override { return "Import"; }
    // after an import, the account it went into (the next CSV of a new format defaults to it)
    tf::Id SelectedAccount() const override { return stage_ == Stage::Done ? lastAccount_ : tf::kNoId; }

    bool LoadFile(const wxString& path);
    void ChooseFile();
    void DoImport();
    // The account the user was looking at when they started the import (CSV default target).
    void SetAccountHint(tf::Id account) { accountHint_ = account; }
    // Where Cancel goes back to: the view the user started the import from.
    void SetReturnTo(const NavRequest& r) { returnTo_ = r; hasReturn_ = true; }
    // Cancel (button or Esc) after a file was opened, at any step: nothing is written; back to
    // where the user was, with "Import cancelled - nothing was changed" in the status bar.
    void CancelImport();
    bool Cancellable() const { return stage_ == Stage::MapCsv || stage_ == Stage::PreviewOfx || stage_ == Stage::PreviewQif || stage_ == Stage::PreviewInv; }
    // The review's amounts are what is owed (a card, line of credit or loan): charges +, payments -.
    bool OwedView() const;
    // CSV / QIF statement into a card or loan: the file's signs the other way round.
    void FlipSigns();
    // The AcctId row: remember the file's account number for this account, or just this time.
    void ToggleRememberAcctId();
    // investment statement review
    const tf::InvPlan* InvPlan() const { return invPlan_.get(); }
    const InvSummary& InvSum() const { return invSum_; }
    void ToggleInvInclude(int item);
    void ToggleInvRemember(int sec);  // the "remember this statement id" tick of a matched security
    void SetInvSectionIncluded(tf::InvImportAction a, bool on);
    void PickInvOther(int item, const wxPoint& screenPos);
    void EditInvSecurity(int sec);
    wxString InvSymbol(int sec) const;          // the symbol a plan security has or gets
    tf::Money InvCashEffect(const tf::InvStmtItem& it) const;
    // CSV: back to the column mapping of the file under review / on to its review.
    void EditMapping();
    void ReviewCsv();
    bool IsCsv() const { return csv_; }
    const wxString& CsvFormatName() const { return csvFormat_; }

    // Review-table actions (called by the canvas).
    void ToggleInclude(int item);
    void SetSectionIncluded(Row::Kind kind, bool on);
    void PickCategory(int item, const wxPoint& screenPos);
    void PickAccount(const wxPoint& screenPos);

    Stage GetStage() const { return stage_; }
    const tf::OfxPlan* Plan() const { return plan_.get(); }
    const wxString& FilePath() const { return path_; }
    const wxString& ResultText() const { return result_; }
    const std::vector<std::string>& QifNotes() const { return qifNotes_; }  // whole-book QIF: what is (was) skipped
    const std::vector<Row>& Rows() const { return rows_; }
    const Summary& Sum() const { return sum_; }
    int IncludedCount() const;
    const DoneInfo& Done() const { return done_; }
    const std::vector<DoneRow>& DoneRows() const { return doneRows_; }
    DoneFilter GetDoneFilter() const { return doneFilter_; }
    void SetDoneFilter(DoneFilter f);
    void UndoImport();
    // "Salary 4,807.69 gross, 5 deductions" / "Housing > Rent" / "Transfer -> Savings"
    wxString TxnCategoryLabel(const tf::Transaction& t, tf::Id account) const;

private:
    bool LoadCsv(const std::string& bytes);
    void UseCsvKindOf(tf::Id account);
    bool ShowCsv(bool direct);
    bool ReviewParsedCsv(const tf::csv::Parsed& parsed);
    bool ReviewParsedCsvOrThrow(const tf::csv::Parsed& parsed);
    void SwitchCsvAccount(tf::Id account);
    std::optional<tf::csv::Profile> CsvProfileToSave(tf::Id account) const;
    bool LoadInvestments(std::vector<tf::InvStatement> sts);
    void ReplanInv(tf::Id account);
    void BuildInvModel();
    void DoImportInv();
    void Reset();
    tf::Id DefaultAccount(bool brokerage = false) const;
    void UpdateChrome();
    void Replan(tf::Id account);
    void BuildModel();
    void TidyPayees();
    void BuildDone();
    bool LastReconciled(tf::Id account, tf::Date& date, tf::Money& bal) const;
    wxString CategoryLabel(tf::Id accountId) const;
    // The category a New row gets on import, exactly: the chosen one, the one the import creates
    // from the file's category text (marked "new"), else Uncategorized (warn set).
    wxString PlannedCategoryLabel(const tf::OfxPlanItem& it, bool* warn) const;

    Stage stage_ = Stage::Empty;
    wxString path_;
    wxString result_;
    std::vector<std::string> qifNotes_;
    std::unique_ptr<tf::OfxPlan> plan_;
    std::unique_ptr<tf::InvPlan> invPlan_;
    InvSummary invSum_;
    bool qifStmt_ = false;        // a one-register QIF reviewed like a statement
    bool qifFlipped_ = false;     // its signs flipped by the user (kept across account changes)
    int acctAmbiguous_ = 0;       // OFX: accounts the file's number fits equally (none was chosen)
    NavRequest returnTo_;
    bool hasReturn_ = false;
    std::vector<tf::OfxStatement> stmts_;
    std::vector<Row> rows_;
    Summary sum_;
    tf::Id lastAccount_ = tf::kNoId;
    DoneInfo done_;
    std::vector<DoneRow> doneRows_;
    DoneFilter doneFilter_ = DoneFilter::All;
    FlatButton* undo_;
    HeaderBar* header_;
    FlatButton* choose_;
    FlatButton* import_;
    FlatButton* reconcile_;
    FlatButton* cancel_ = nullptr;
    FlatButton* flip_ = nullptr;
    ImportCanvas* canvas_;
    // ---- CSV
    bool csv_ = false;
    std::string csvBytes_;
    tf::csv::Detection csvDet_;
    tf::csv::Mapping csvMap_;
    tf::Id csvAccount_ = tf::kNoId;
    wxString csvProfileName_;    // name to save the profile under
    wxString csvAutoName_;       // the suggested name (follows the account until the user renames it)
    void SuggestProfileName();
    wxString csvFormat_;         // shown: the profile or known format name
    bool csvFromProfile_ = false;
    bool csvAccountChosen_ = false;  // the user picked the account (not a guess)
    tf::Id csvProfileAccount_ = tf::kNoId;
    tf::Id accountHint_ = tf::kNoId;
    CsvMapPanel* map_ = nullptr;
    FlatButton* editMap_ = nullptr;
    FlatButton* profiles_ = nullptr;
};
