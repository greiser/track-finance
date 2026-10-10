// Scheduled & recurring transactions: recurrence rules, the schedules stored in the book, due
// handling (enter / skip / postpone, auto-entry "since last run"), forecasts and loan
// amortization. UI-independent; every mutating call is meant to run inside a snapshot command
// (Commands.h makeSnapshot) so the UI can undo it.
//
// Model
//  * A schedule holds a full template transaction: payee, memo, its account (the one it is "for",
//    e.g. Checking) and every split, balanced. Amount() is the template's effect on that account
//    (negative = money out). `estimated` marks an "about" amount.
//  * The recurrence produces an ordered list of occurrences. Each has a stable index (0..), a
//    nominal date (what the rule says) and a date (the nominal date moved off weekends and US bank
//    holidays when the schedule asks for it). Occurrences are keyed by their nominal date, so
//    changing the weekend rule never loses track of what was entered.
//  * schedule_occ records what happened to an occurrence: Entered (with the transaction it
//    created or was linked to), Skipped, or Postponed (to a new date). Anything else is pending.
//  * Remind schedules show their pending occurrences from `remindDays` before the date; Auto
//    schedules are entered by runAutoEntries() when the book is opened (and on demand), and the
//    due panel lists them as entered until it has been seen.
//  * A loan schedule computes each occurrence's split from the amortization table: the payment
//    leaves the account, principal goes to the liability and interest to the expense category
//    (plus an optional escrow amount). The last payment pays off exactly what is left.
#pragma once
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

// ---------------------------------------------------------------- recurrence

enum class Freq : int { Once = 0, Daily = 1, Weekly = 2, SemiMonthly = 3, Monthly = 4, MonthlyNth = 5, Yearly = 6 };
enum class WeekendAdjust : int { None = 0, Before = 1, After = 2 };
enum class EndMode : int { Never = 0, OnDate = 1, AfterCount = 2 };
constexpr int kLastDay = 32;  // day-of-month value meaning "the last day of the month"

struct Recurrence {
    Freq freq = Freq::Monthly;
    int interval = 1;      // every N days / weeks / months / years
    int day1 = 1;          // Monthly, SemiMonthly (first day), Yearly: 1..31 or kLastDay (clamped to the month)
    int day2 = kLastDay;   // SemiMonthly: second day
    int weekday = 0;       // Weekly, MonthlyNth: 0 = Sunday .. 6 = Saturday
    int nth = 1;           // MonthlyNth: 1..4, or 5 = last
    int month = 1;         // Yearly: 1..12
    Date start;
    EndMode endMode = EndMode::Never;
    Date endDate;          // OnDate: last nominal date allowed (inclusive)
    int endCount = 0;      // AfterCount: number of occurrences
    WeekendAdjust adjust = WeekendAdjust::None;
};

struct Occurrence {
    int index = 0;  // 0-based position in the rule's sequence (loan payment number - 1)
    Date nominal;   // what the rule says
    Date date;      // after the weekend / holiday adjustment
};

// A rule whose day / weekday / month follow `start` (the editor's defaults).
Recurrence recurrenceFrom(Freq f, Date start);
// US bank holidays (Federal Reserve schedule: a Sunday holiday is observed on Monday).
bool isBankHoliday(Date d);
bool isBusinessDay(Date d);
Date adjustDate(Date d, WeekendAdjust a);
// Calls fn for each occurrence in order until it returns false, the rule ends, or a nominal date
// passes `limit`.
void forEachOccurrence(const Recurrence& r, const std::function<bool(const Occurrence&)>& fn, Date limit = Date(99991231));
// Occurrences whose (adjusted) date lies in [from, to].
std::vector<Occurrence> occurrencesBetween(const Recurrence& r, Date from, Date to);
// The first n occurrences.
std::vector<Occurrence> firstOccurrences(const Recurrence& r, int n);
std::optional<Occurrence> occurrenceByNominal(const Recurrence& r, Date nominal);
// Make recurring: the occurrence an existing transaction dated `txnDate` stands for, i.e. the one
// whose rule date or adjusted date is that day. None when the rule has no occurrence on that day.
std::optional<Occurrence> occurrenceForTxnDate(const Recurrence& r, Date txnDate);
// Total number of occurrences, or -1 when the rule never ends.
int occurrenceCount(const Recurrence& r);
// "1st", "22nd", "last day"
std::string dayOrdinal(int day);
// "Monthly on the 1st", "Twice a month on the 15th and last day", "Every 2 weeks on Friday",
// "Monthly on the second Tuesday", "Yearly on September 26", "Once on 10/05/2026".
std::string describeRule(const Recurrence& r);
// The rule plus its end and weekend handling: "..., 60 times", "..., until 12/31/2026",
// "...; business day before weekends and holidays".
std::string describeRuleFull(const Recurrence& r);
// Short label for lists: "Monthly", "Twice a month", "Every 2 weeks", "Yearly", "Once".
std::string freqShort(const Recurrence& r);
std::string validateRule(const Recurrence& r);  // empty when valid

// ---------------------------------------------------------------- loans

struct LoanTerms {
    Money principal;          // amount borrowed
    int64_t aprE4 = 0;        // annual rate in 1/10000 of a percent: 6% = 60000
    int months = 0;           // number of monthly payments
    Money payment;            // principal + interest per month; zero = computed from the term
    Id liabilityId = kNoId;   // where principal goes
    Id interestId = kNoId;    // expense category for interest
    Money escrow;             // optional extra each month (taxes / insurance)
    Id escrowId = kNoId;
    bool active() const { return principal.cents > 0; }
};

struct AmortRow {
    int n = 0;          // 1-based payment number
    Date date;
    Money payment;      // principal + interest (escrow not included)
    Money principal;
    Money interest;
    Money escrow;
    Money balance;      // after this payment
};

// Monthly interest on a balance, rounded half up to the cent.
Money loanInterest(Money balance, int64_t aprE4);
// Level payment that repays `principal` in `months` payments (rounded to the cent).
Money loanPayment(Money principal, int64_t aprE4, int months);
// Payments needed at `payment` a month (0 when the payment does not cover the interest).
int loanMonthsForPayment(Money principal, int64_t aprE4, Money payment);
// The table: each payment's interest is the rounded monthly interest on the balance, the rest is
// principal; the last payment is whatever pays the balance off exactly. Dates from `rec` when
// given (else blank).
std::vector<AmortRow> amortize(const LoanTerms& t, const Recurrence* rec = nullptr);
// "6", "6.5%", "5.875" -> aprE4
std::optional<int64_t> parseRate(const std::string& s);
std::string formatRate(int64_t aprE4);  // "6%", "5.875%"

// ---------------------------------------------------------------- schedules

enum class ScheduleMode : int { Remind = 0, Auto = 1 };

struct ScheduleSplit {
    Id accountId = kNoId;
    Money amount;     // ledger sign (debit positive)
    std::string memo;
};

struct Schedule {
    Id id = kNoId;
    std::string name;
    std::string payee;
    std::string memo;
    Id accountId = kNoId;                // the account the schedule is for
    std::vector<ScheduleSplit> splits;   // the whole template, including accountId's split
    bool estimated = false;              // "about" amount
    Recurrence rec;
    ScheduleMode mode = ScheduleMode::Remind;
    int remindDays = 3;                  // Remind: shown this many days ahead; Auto: entered this many days ahead
    bool paused = false;
    LoanTerms loan;

    // Effect on accountId (negative = money out).
    Money amount() const;
    // The single counter account (category or transfer), or kNoId for a split template.
    Id counterId() const;
    bool isTransfer(const Ledger& l) const;
};

// Builds a two-split template: `amount` is the effect on `account` (negative = money out).
void setSimpleTemplate(Schedule& s, Id account, Id counter, Money amount, const std::string& memo = {});

enum class OccState : int { Entered = 1, Skipped = 2, Postponed = 3 };
struct OccRecord {
    Date nominal;
    OccState state = OccState::Entered;
    Id txnId = kNoId;       // Entered
    Date newDate;           // Postponed
    bool autoEntered = false;
    bool seen = true;       // auto-entered and not yet shown in the due panel: false
    Date handledOn;
};
using OccRecords = std::map<int, OccRecord>;  // keyed by nominal.ymd

std::vector<Schedule> listSchedules(const Ledger& l);
std::optional<Schedule> getSchedule(const Ledger& l, Id id);
std::string validateSchedule(const Ledger& l, const Schedule& s);  // empty when valid
Id insertSchedule(Ledger& l, Schedule s);   // throws std::runtime_error with validateSchedule's message
void updateSchedule(Ledger& l, const Schedule& s);
void deleteSchedule(Ledger& l, Id id);       // keeps the transactions it entered
void setSchedulePaused(Ledger& l, Id id, bool paused);
OccRecords occRecords(const Ledger& l, Id scheduleId);
// Schedules that post to (or from) an account, for account delete checks.
int schedulesUsingAccount(const Ledger& l, Id accountId);

// The amount an occurrence posts to the schedule's account (loan: that payment's total).
Money occurrenceAmount(const Ledger& l, const Schedule& s, const Occurrence& o);
// The transaction an occurrence would create, dated `date`. `amount` (effect on the schedule's
// account) overrides the template: the difference goes to the only counter split, a loan's
// principal, or the largest line of a split template, so the transaction stays balanced.
Transaction buildOccurrenceTxn(const Ledger& l, const Schedule& s, const Occurrence& o, Date date,
                               std::optional<Money> amount = std::nullopt);

struct PendingOcc {
    Id scheduleId = kNoId;
    Occurrence occ;
    Date date;          // when it is due (postponed: the new date)
    Money amount;       // effect on the schedule's account
    bool postponed = false;
};
// Occurrences not yet entered or skipped whose due date is on or before upTo, oldest first.
std::vector<PendingOcc> pendingOccurrences(const Ledger& l, const Schedule& s, Date upTo, const OccRecords* recs = nullptr);
// The first occurrence that is neither entered nor skipped (overdue or future), if any.
std::optional<PendingOcc> nextPending(const Ledger& l, const Schedule& s, const OccRecords* recs = nullptr);

enum class SchedStatus { Overdue, Due, Paid, Upcoming, Scheduled, Ended, Paused };
const char* statusName(SchedStatus s);  // "Overdue", "Due", ...
struct ScheduleInfo {
    SchedStatus status = SchedStatus::Scheduled;
    std::optional<PendingOcc> next;  // first pending occurrence
    int pendingDue = 0;              // pending occurrences due by today (+ remind window)
    Money dueAmount;                 // their total (schedule account's view)
    Date lastEntered;                // date of the latest entered occurrence's transaction
    int daysUntil = 0;               // next->date - today (negative = late)
};
ScheduleInfo scheduleInfo(const Ledger& l, const Schedule& s, Date today, const OccRecords* recs = nullptr);

// Enters one occurrence (records the link). Returns the new transaction id.
Id enterOccurrence(Ledger& l, Id scheduleId, Date nominal, Date date, std::optional<Money> amount = std::nullopt,
                   bool autoEntered = false, Date today = Date());
void skipOccurrence(Ledger& l, Id scheduleId, Date nominal, Date today = Date());
void postponeOccurrence(Ledger& l, Id scheduleId, Date nominal, Date newDate);
// Links an existing transaction as an occurrence's entry (make-recurring, history).
void linkOccurrence(Ledger& l, Id scheduleId, Date nominal, Id txnId);
// Enters every pending occurrence of every active Auto schedule due by today (+ its days ahead).
// Returns how many were entered; they stay "unseen" for the due panel.
int runAutoEntries(Ledger& l, Date today);
// Marks auto-entered occurrences as seen by the due panel.
void markAutoEntriesSeen(Ledger& l);

struct DueEntry {
    Id scheduleId = kNoId;
    std::string name;
    Occurrence occ;
    Date date;           // due date (postponed date when moved)
    Money amount;
    bool estimated = false;
    bool entered = false;   // auto-entered since the panel was last seen
    Id txnId = kNoId;
    int daysLate = 0;       // today - date (negative: due ahead)
};
// What the due panel lists: every pending occurrence of every active schedule due by today (for
// Remind schedules, from remindDays ahead), plus auto-entered occurrences not yet seen.
std::vector<DueEntry> dueEntries(const Ledger& l, Date today);
int dueCount(const Ledger& l, Date today);  // pending (not entered) entries only
// Book opened: whether the due panel opens by itself. It does at most once a day per book
// (lastShown: the day it last opened by itself, from the book's meta), only when something is due
// or was entered automatically, and never while the user is already typing or clicking, or the app
// is in the background (userBusy). Otherwise the Bills & income badge and the status bar say it.
bool dueOpensByItself(Date lastShown, Date today, bool anythingDue, bool userBusy);

// Pending and future occurrences dated on or before `to` (overdue ones included), across every
// active schedule; per account effects for projections.
struct ForecastItem {
    Id scheduleId = kNoId;
    Occurrence occ;
    Date date;
    Money amount;                     // effect on the schedule's account
    std::map<Id, Money> effects;      // effect on each asset / liability account it touches
    bool overdue = false;
};
std::vector<ForecastItem> forecast(const Ledger& l, Date today, Date to);

// Template from an existing transaction ("Make recurring..."): monthly on its day, starting on its
// date (the caller links the transaction itself as the first occurrence).
Schedule scheduleFromTransaction(const Ledger& l, const Transaction& t, Id accountId);

// Loan payments: a monthly schedule for `months` payments starting on `firstPayment`, from
// `fromAccount`, splitting principal / interest (/ escrow) from the amortization table.
struct LoanSpec {
    std::string name;
    std::string payee;
    Id fromAccount = kNoId;
    Date firstPayment;
    LoanTerms terms;
    ScheduleMode mode = ScheduleMode::Remind;
    int remindDays = 3;
};
Schedule makeLoanSchedule(const Ledger& l, const LoanSpec& spec);

}  // namespace tf
