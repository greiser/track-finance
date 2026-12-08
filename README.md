# Track Finance

A native personal finance tracker (C++20, wxWidgets 3.3, SQLite). The aim is to beat GnuCash 5.17 on
accounting depth, reports and desktop workflow, and Actual Budget on budgeting and transaction-entry UX,
in blind side-by-side screenshots.

## Layout

```
src/core/            ledger_core: UI-independent static library (no wx)
  Money.h            integer-cents money type (never double)
  Date.h             yyyymmdd date + month keys (yyyymm)
  Db.h               RAII sqlite3 wrapper (Db, Stmt, DbTxn)
  Types.h            Account / Transaction / Split, sign convention, ClearState
  Ledger.h           SQLite storage, account tree, register rows, balances, rollups, payees
  Budget.h           envelope math: assigned / activity / available with rollover, To Budget (per named budget)
  Budgets.h          multiple named budgets: list / create (blank, copy with scaling, from actual spending: average of
                     the last N months or the same months last year, whole units, chosen categories) / rename /
                     duplicate / delete / default; the active budget is remembered in the book
  ImportLimits.h     the one set of limits every import path reads a file from outside through: size (64 MB),
                     transactions (200,000) and records (250,000), a line or value (64 KB), splits on one
                     transaction (1,000), CSV columns (256), OFX statements (100) and elements (3,000,000),
                     securities (10,000), accounts and categories one QIF creates (5,000), name depth (10);
                     amounts (100 billion), shares and prices read once: unreadable ("1E5") or too large values
                     are skipped and said ("Skipped 2 transactions: the amount can't be read."), never 0.00
  QifImport.h        multi-account QIF, transfers paired, splits, category creation; scanQifBook refuses or notes
                     what the import would skip before anything is written (the review shows it)
  OfxImport.h        OFX 1.x/2.x parse -> plan (Match / New / Duplicate by FITID) -> apply; finds the account by the
                     remembered OFX id, the account number (full or last four) or "...1234" in its notes, only when
                     exactly one open account fits; refuses a card statement into an asset account; a payment already
                     imported from the other account (still under a category) becomes the transfer as a reviewed edit
                     of that transaction (category only; ticked by default only for Uncategorized; reconciled, closed,
                     split and investment transactions are shown as possible matches and never changed); the file's
                     account id is remembered on commit, and a different remembered id is replaced only when the user
                     ticks "remember". Files are untrusted: read through ImportLimits.h; FITIDs (255 printable
                     bytes, else hashed) are bounded
  InvImport.h        investment statements: OFX INVSTMTRS (bank lines, buys, sells, income, reinvestments, share
                     transfers, splits, SECLIST) and QIF !Type:Invst (Buy ... MiscExp and the X variants) -> plan
                     (securities by remembered CUSIP or ticker, a name only in a QIF, or created; a remembered CUSIP
                     whose security's symbol is not the file's ticker is a conflict the user resolves; a CUSIP is
                     remembered on its own only for a security the import creates or whose symbol is the file's
                     ticker, else only when the user ticks it, and can be forgotten in the security editor; a file
                     never renames a security or re-points a remembered CUSIP; duplicates by FITID or date + action + security + shares + amount;
                     transfers already entered matched) -> apply as Invest.h transactions in one DbTxn
  CsvImport.h        CSV / delimited bank exports: encoding, delimiter, quoting, junk lines, header, column roles,
                     date order, number and negative styles detected; parse with per-cell errors and a running
                     balance check; rows -> bank items with stable ids; duplicate matching (date window + amount +
                     payee + check number); mapping profiles keyed by header signature
  Reconcile.h        reconcile session (opening, cleared, difference, finish)
  Commands.h         undo/redo: fine-grained commands + whole-DB snapshot command
  Fixture.h          budget CSV import + reference fixture builder
  BalanceSheet.h     accounting identity as of a date (computed retained / current-year earnings)
  Spending.h         spending report model: payroll deductions vs out-of-pocket, budget vs actual, footed averages
  AccountOps.h       account number (letters / digits, up to 34, shown masked as ••1234), APR (thousandths of a
                     percent, optional effective date) and credit limit (cards and lines of credit) with credit status:
                     owed, available, utilization (warning above 30%, red above 90% or over), interest estimate
  AccountOps.h       account management: create (opening balance vs Equity:Opening Balances), edit/move, close
                     (balance sweep) / reopen, delete (empty only), move transactions; plain-language validation
  CategoryOps.h      income/expense categories: create (parent, description, tax line, monthly budget, hidden),
                     rename / edit / move, merge, hide / unhide, delete with a mandatory replacement (splits and
                     budget amounts move), tax summary by form line
  TaxLines.h         US tax form lines a category maps to (W-2 boxes, 1040, Schedules 1/A/B/C/D/E, 2441)
  Invest.h           (lots) lot methods FIFO / LIFO / highest cost / lowest cost / specific (per account for new sales,
                     stored with each sale), hand-picked lots per sale (specific identification), the lot report of a
                     holding (open and closed lots, sales per lot, short / long term at more than a year), reassigning
                     a past sale's lots with a preview and re-derived splits
  Invest.h           investments: securities (offline ticker names), manual price history, holding sub-accounts
                     with share quantities, buy / sell (FIFO or a chosen lot) / dividend / reinvest / interest / fee /
                     transfer / add and remove shares / split, lots replayed from history, market value, portfolio
  Quotes.h           online price quotes: providers (Yahoo Finance chart API, Nasdaq quote API; fallback order),
                     symbol mapping (exchange suffixes, class shares), response parsing, per-security settings, jobs
                     with the back-fill start, fetching through an injected HTTP function (provider health: an
                     unreachable provider is skipped for the rest of a run), merging (manual prices kept, one row per
                     security and date), last result per security
  Json.h             minimal JSON reader for provider responses (numbers kept as text)
  Transfer.h         transfers between your own accounts (pay a card from checking, move savings, a loan payment):
                     the accounts offered, checks, the one balanced transaction, the amount owed, where a card is
                     usually paid from, form defaults and the summary sentence
  Journal.h          general journal (period, accounts with their sub-accounts, words; debits first; totals with
                     debits = credits) and split editing checks (an account per line, two lines, no holdings,
                     balanced) with balance-to-an-account
  Find.h             find across all accounts: criteria (words, amount range, date presets, accounts, categories
                     split-level, status, kind, all/any), refine stages, in-memory index, saved searches, bulk changes
  Schedule.h         scheduled & recurring transactions: recurrence rules (once, daily, weekly / every N weeks,
                     twice a month, monthly on a day / last day / Nth weekday, every N months, yearly) with end
                     date or count and weekend / US bank holiday moves; schedules with a full template transaction;
                     due computation, enter / skip / postpone, auto-entry since last run, forecasts; loan payments
                     from an amortization table (final payment fix-up)
  Export.h           TableDoc: one exportable / printable table built from a report, register, find results,
                     holdings, budget month or the account list; CSV (BOM, raw or formatted numbers) and HTML writers;
                     whole-book CSV (one row per split) and account list
  PrintLayout.h      page layout of a TableDoc in points (Helvetica metrics): column widths, scale to fit width,
                     pagination (headings kept with their rows), header / repeated column header / "Page x of y";
                     draws onto an abstract Canvas shared by the PDF writer, the printer and the preview
  Pdf.h              minimal vector PDF writer (standard fonts, WinAnsi text: searchable), no libraries
  QifExport.h        whole-book QIF that re-imports into a new book with identical balances and splits
  Checks.h           check printing: "Print" queue, amount in words, next number, payee addresses, styles
                     (standard 3 per page, voucher with stubs), partial first sheet, alignment offsets, numbering
                     command (undoable)
  Attachments.h      receipts & documents: any number per transaction, embedded in the book (table attachment_blobs,
                     keyed by SHA-256, identical files stored once) or linked to a file path / URL (broken-link
                     check); type labels; list of every attachment with its transaction; stats; one undoable
                     command for any add / remove / rename / retype / replace; deleting a transaction keeps them for undo
  Sha256.h           SHA-256 (FIPS 180-4), no dependencies
  Reports.h          the report set as table models (columns, rows with hierarchy, subtotals, totals, KPIs, chart
                     series, a drill-down behind every figure): balance sheet, income statement, cash flow,
                     transaction report, budget vs actual, portfolio, capital gains, account summary, average daily
                     balance, trial balance, general journal, three charts; period presets; saved reports (undoable)
src/app/             track-finance.exe (wxWidgets)
  App.cpp            wWinMain: headless CLI modes, then wxApp
  Cli.*              argument parsing, --fixture, --bench-import
  MainFrame.*        shell: menu, sidebar, page book, status bar, navigation
  NavSidebar.*       left navigation + account list with balances
  Theme.*            ALL colors, fonts, spacing, money/date formatting helpers
  Widgets.*          shared custom controls: FlatButton, HeaderBar, SegmentedControl, SimpleAccessible (MSAA names/roles)
  Forms.*            modal card dialogs: ModalCard (dims the app), FormPanel (boxed fields), PickerBox
  AccountDialogs.*   new / edit / close / reopen / delete account UI, shared by sidebar, File menu, Accounts view
  CategoryDialogs.*  new / edit / move / merge / hide / delete category UI, shared by Categories, Budget, Register
  InvestDialogs.*    investment transaction form (all actions, live summary and postings), prices by hand, security editor
  QuoteDialogs.*     online quotes: the background update (worker thread, progress, stop, hide) and its card, the
                     price history card (chart, list, add / change / delete), the quote settings card, shot states
  Http.*             blocking HTTP GET over WinHTTP for worker threads (abortable; no extra DLL)
  BudgetDialogs.*    named budgets: New budget form (live per-category preview), Budgets manager, rename, the
                     budget switcher / Budget menu items (switch, compare, new, duplicate, rename, delete, manage)
  ScheduleDialogs.*  schedule editor (what + when + next dates), loan helper, amortization table, the due panel
                     ("since you last opened this book"), make recurring, enter / skip / pause / delete actions
  ViewBase.h         view contract (Reload / Navigate / ApplyState / Title)
  AppContext.h       what views get: ledger, command stack, navigate(), setStatus()
  Screenshot.*       --shot harness
  views/AccountsView.*   chart of accounts tree
  views/CategoriesView.* category list (Tools > Category List, Ctrl+Shift+C): tree, usage, actions panel
  views/HoldingsView.*   investment account: summary, holdings table (cash and total rows), investment transactions
  views/RegisterView.*   register + inline entry row; view modes Basic ledger / Auto-split / Transaction journal (View
                         menu Ctrl+Shift+1/2/3, the toolbar toggle; remembered per account)
  views/SplitEditor.*    inline split editor: every line of a transaction (account, memo, credit, debit), the remainder
                         filled in, live balance, refusal to save unbalanced, Balance to an account, new categories
  views/LotsView.*       lots of a holding (Investments > Lots, Ctrl+L, L on the holdings): open and closed lots with
                         holding period, sales with their lots, the account's lot method, the reassign card
  views/JournalView.*    General Journal (Tools, Ctrl+J): every transaction with all its splits, period / accounts /
                         search filters, totals debits = credits, export and print
  views/BudgetView.*     envelope budget month
  views/ReportsView.*    charts (spending, income vs expense, net worth) via wxGraphicsContext
  views/ImportView.*     import flow (OFX / CSV review and match, QIF, the register after an import)
  views/CsvMapPanel.*    CSV column mapping screen (role per column over a live parsed preview) + profiles dialog
  views/ReconcileView.*  reconcile screen
  views/FindView.*       Find across all accounts (Ctrl+Shift+F): criteria card, live totals, results register, saved searches
  views/SchedulesView.*  Bills & income (Ctrl+7): schedules grouped by what needs attention, 30-day totals and projected
                         balances, a side panel with the next dates (loan principal / interest) and actions
  views/ReportsHomeView.* Reports home (Ctrl+4, sidebar Reports): year-at-a-glance tiles, every report by group with a
                         live headline figure or mini chart, saved reports (open, rename, duplicate, delete)
  views/ReportView.*     one report: header (Save / Save as), options panel, KPIs, chart, table with drill-down;
                         the drill-down card, the name card, reportui:: helpers shared with the menu and Reports home
  views/ReportDraw.*     shared report drawing: money / percent text, cards, bars, donut, line, sparklines
  Attach.*           attachments UI: the viewer card (list with thumbnails, preview with zoom / fit / PDF pages,
                     type, Open / Save as / Replace / Rename / Remove, add, paste, link, drop), file chooser,
                     clipboard (copied files or an image), link card, the register's hover preview, shell thumbnails
                     (IShellItemImageFactory) for other types, temp copies for Open
  PdfRender.*        first page(s) of a PDF rendered by Windows (Windows.Data.Pdf through C++/WinRT; no library)
  views/AttachmentsView.* every attachment in the book (Tools > Attachments, Ctrl+8): totals, search, type
                     filter, sortable table with thumbnails, preview panel and actions
  ExportPrint.*      the Export card (CSV / PDF / HTML of the view, QIF / all splits / account list of the book, live
                     preview), the Print card (page-accurate preview, printer, page setup; a custom wxPrintout) and
                     the Print checks card (queue, numbers, styles, alignment, sheet preview, confirm / reprint)
tests/               Catch2 tests for ledger_core
tools/               env.bat, build.bat, test.bat, deps.bat, shoot_all.py/.bat
data/                shared sample dataset (see data/statement_sep.txt)
```

Each view is self-contained in its own `.h/.cpp`, so separate builders can own separate views. Views
only talk to the rest of the app through `AppContext` (`ctx_.ledger`, `ctx_.run(command)`,
`ctx_.navigate(...)`). Views must never call each other.

### Accounting model

* Double entry. Every transaction has at least two splits that sum to zero. `Ledger::addTransaction`
  throws if they do not.
* Sign convention (GnuCash style): a positive split amount is a debit. Assets and expenses increase
  with debits; liabilities, income and equity increase with credits. Raw balance = sum of splits.
  `displayBalance(type, raw)` flips the sign for liability, income and equity accounts.
  The register and sidebar show card balances raw (negative = owed), as the bank does.
* Account tree: the roots `Assets`, `Liabilities`, `Income`, `Expenses` and `Equity` are created
  with every new book. `AccountKind` (Bank, CreditCard, Cash, ...) is a UI hint within a type.
* Split state: `n` uncleared, `c` cleared (bank-confirmed, e.g. matched by OFX), `y` reconciled.
* Budget categories are the leaf Expense accounts. Budget rows are keyed (category, yyyymm).
  Rollover: positive available carries forward. Overspending resets to 0 and reduces next month's
  To Budget, unless the category has `carryNegative` set.
* The budget is cash based: funds are what reached the on-budget accounts. Expense splits inside a
  paycheck (a transaction with an Income split) are withholding: they are netted out of gross pay and
  are not envelope spending. Opening balances count as funds. See `Budget.h`.
* Every UI mutation goes through `CommandStack` and so can be undone. Bulk operations (imports,
  reconcile finish) use `makeSnapshot`, which snapshots the whole database before and after.

## Building

The prerequisites are MSVC 14.5x, the CMake and Ninja that ship with Visual Studio, and vcpkg at
`C:\vcpkg`. Deps are wxwidgets 3.3.1, sqlite3 and catch2, triplet x64-windows. They are prebuilt
**once** into `C:\dev\git\track-finance\vcpkg_installed` by `tools\deps.bat`.

```bat
tools\build.bat                 :: configure (first time) + build everything -> build\
tools\test.bat                  :: build + run ledger_tests
build\track-finance.exe         :: run (opens %APPDATA%\TrackFinance\default.tfdb)
build\track-finance.exe --db my.tfdb
```

`build.bat` passes `-DTF_VCPKG_INSTALLED=<dir>`. CMake turns this into `VCPKG_INSTALLED_DIR=<dir>`
and `VCPKG_MANIFEST_INSTALL=OFF`, so vcpkg **never** builds anything during configure. It only
consumes the prebuilt tree.

### Building in a git worktree (parallel builders)

Worktrees live under `C:\dev\git\tf-wt\<piece>` and **must** reuse the main checkout's prebuilt deps.
`build.bat` does this by default, because `TF_VCPKG_INSTALLED` defaults to
`C:/dev/git/track-finance/vcpkg_installed`.

```bat
git -C C:\dev\git\track-finance worktree add C:\dev\git\tf-wt\register -b piece/register
C:\dev\git\tf-wt\register\tools\build.bat
C:\dev\git\tf-wt\register\tools\test.bat
python C:\dev\git\tf-wt\register\tools\shoot_all.py C:\dev\git\tf-wt\register\out\shots
```

Overrides: set the env var `TF_VCPKG_INSTALLED` to use a different prebuilt tree, or `TF_BUILD_DIR`
to use a different build directory (default `build`). With plain CMake, use
`cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake -DTF_VCPKG_INSTALLED=C:/dev/git/track-finance/vcpkg_installed`.
Each worktree's `build\` is self-contained, and vcpkg's applocal step copies the DLLs next to the exe.

## Command line

```
track-finance.exe [--db <file>]
track-finance.exe --db <file> --shot <view> --out <png> [--size 1440x900] [--state <name>] [--data-dir <dir>]
track-finance.exe --fixture <db> [--data-dir <dir>]
track-finance.exe --bench-import <qif> --db <new.db>
track-finance.exe --update-prices --db <file>
```

* `--update-prices` runs Investments > Update Prices Online without a window and saves the book: one line per security
  (`VTI      ok     381.94 on 2026-10-09 4:00 PM EDT from Yahoo Finance (previous close 379.56); 8 added, ...` or
  `ZZZZQQ   error  Unknown symbol: ...`), then `updated=6 of 7`. Exit 0 when anything was updated, 1 when all failed.

* `--fixture` builds the reference book from `data/sample.qif` and `data/budget_2026.csv`.
  The data dir is resolved from `--data-dir`, then the env var `TF_DATA_DIR`, then by walking up
  from the exe until a folder containing `data/sample.qif` is found.
* `--bench-import` prints one line, e.g.
  `import_seconds=0.0593 records=511 transactions=491 transfers_paired=20 ...`. The time covers
  creating the book, importing the file and checkpointing it to disk.
* `--shot` loads the book **into memory** (the file is never modified) and fixes "today" to
  2026-09-30. It opens the view at exactly the requested Win32 client size, so a 1440x900 shot is
  1440x900 including the status bar and excluding the OS title bar and menu. It waits about 600 ms
  for layout and paint, captures with `PrintWindow(PW_CLIENTONLY|PW_RENDERFULLCONTENT)`, writes a PNG
  and exits 0. A bad view exits 2 and a capture failure exits 1.

| `--shot` view       | What it shows                                                  | `--state` options |
|---------------------|----------------------------------------------------------------|-------------------|
| `accounts`          | account tree with reconciled and total balances                |                   |
| `register`          | Checking register, newest first, entry row empty               | `top`, `bottom`, `entry` |
| `register_entry`    | Checking register with a half-typed new transaction            |                   |
| `budget`            | September 2026 envelope budget of "2026 Budget" (figures unchanged by named budgets), the budget switcher and Manage... in the header | `edit`, `yyyymm` |
| `budget_list`       | the Budgets manager over the budget: "2026 Budget" (open, default), "Lean 2026" (2026 Budget at 90%), "2027 draft" (2027 from the Jun-Aug average) with period, categories, amount a month, for the period and September's To Budget under each (the two extra budgets are added in memory) | |
| `budget_new`        | the New budget form filled in: "2027 Plan", Jan - Dec 2027, from actual spending, average of the last 3 months (Jun - Aug 2026); every category with its amount, 25 categories, 5,057.00 a month, 60,684.00 for the year | |
| `budget_compare`    | September of "2026 Budget" compared with "Lean 2026": Lean's amounts in a column beside Budgeted (arrows where they differ) and its To Budget in the rail | |
| `reports_spending`  | spending by category: KPIs, donut, monthly stacks with budget markers, budget-vs-actual table, tie-out to total expenses | `spending_month`, `spending_3m`, `spending_12m`, `spending_all` |
| `reports_income`    | income vs expense by month                                     |                   |
| `reports_networth`  | net worth line                                                 |                   |
| `import`            | preview of `data/checking_sep.ofx` (16 matched, 1 new); `done` = Checking register right after the import | `empty`, `done` |
| `reconcile`         | Checking reconcile after the Sep OFX import (balanced, #1051 outstanding) | `unbalanced` |
| `account_new`       | New account dialog over Accounts, filled in: Joint Checking, bank, 2,500.00 as of 10/01/2026 |  |
| `account_edit`      | Edit account dialog for Savings mid-rename to "High-Yield Savings" |  |
| `account_edit_credit` | Edit account dialog for the fixture's Credit Card: number masked as ••3391 (eye to reveal), APR 24.99% focused, credit limit 8,000.00 with what is owed and available |  |
| `credit_header`     | Credit Card register: header with the masked number, available credit 6,920.84 (owes 1,079.16 of 8,000.00), utilization 13% with its bar, APR 24.99% and the estimated interest 22.47 a month |  |
| `transfer`          | Checking register behind the Transfer form: From Checking (balance 14,671.28), To Credit Card (owes 1,079.16), 500.00 on 09/30/2026, payee "Credit card payment", the summary sentence and the "Balance owed 1,079.16" quick amount |  |
| `pay_card`          | Credit Card register behind its header's **Pay card**: Pay Credit Card, the amount owed 1,079.16, from Checking (its last payment came from there) |  |
| `import_cancel`     | review of `data/visa_sep.ofx` (card statement) found by the card's number (••3391): amounts as what is owed, Cancel (and Esc) in the header |  |
| `import_brokerage`  | review of `data/brokerage_sep.ofx` against the fixture's Brokerage: transfer in, buys, shares in, dividend, sale, reinvestment, interest (9 new), the 09/29 VTI dividend already in the account, AAPL a new security |  |
| `import_brokerage_csv` | `data/brokerage_sep.csv` (a Fidelity-style export of the same month: blank lines before, disclaimers after, newest first) on the brokerage mapping into the fixture's Brokerage: Run Date / Action / Symbol / Description / Quantity / Price / Commission / Fees / Amount mapped, Type and the settlement date ignored, each action read ("YOU BOUGHT ... -> Buy"), the reinvestment paired with its dividend, 4 buys, 1 sale, income 64.55, net cash +4,819.70 | `import_brokerage_csv_review` |
| `import_brokerage_csv_review` | its review: the same 9 new and 1 already in the account as `import_brokerage`, AAPL a new security |  |
| `account_close`     | Delete requested for Savings (has transactions): explains why, offers Close (balance sweep) or move-and-delete |  |
| `categories`        | Category list with tax lines: Health expanded, Medical (Schedule A, line 1) selected, actions panel | `reference` (default), `groceries`, `expanded` |
| `category_new`      | New category form: "Advertising" under a new "Side Gig Costs" expense category, 75.00 a month, Schedule C line 8 | |
| `category_delete`   | Deleting Groceries (80 transactions, budgeted): choose where they go, Dining Out picked | |
| `tax_summary`       | Tax summary dialog: 2026 to date, totals by form line (W-2, Schedule A, Schedule B) | |
| `holdings`          | The fixture's Brokerage account: total, cash, holdings value, unrealized and realized gain, value sparkline; holdings table (5 positions, cash, total) and its transactions | `selected` |
| `holding_buy`       | Buy form filled with the reference purchase: 10 AAPL (new security, name filled in) at 150.00 + 4.95 on 10/01/2026, with the summary and postings | |
| `find`              | Find with the reference criteria filled in: "insurance", amount between 10.00 and 200.00, 2026 year to date, all accounts; live totals and the 18 results with the words marked | |
| `find_results`      | The same search with the criteria folded into one line: totals in the header, the 18 results, a totals row, the newest selected with its actions | |
| `find_saved`        | Four saved searches in the sidebar, "Uncleared over 100" open and re-run live (16 results in Checking and the card, net +1,896.74) | |
| `csv_map`           | `data/chase_checking_sep.csv` (Chase checking export, newest first) on the mapping screen: Details and Type ignored, Posting Date / Description / Amount / Balance (check) / Check # mapped, every date and amount parsed, balance column agreeing on all 20 rows, totals | `csv_map=<file>` maps any file |
| `csv_review`        | the same file reviewed against the fixture's Checking (opened from its register): 3 new (payee and category learned from history), 16 matched (shows 10 + "Show 6 more"), 2 already in register (reconciled in August), #1051 outstanding; cleared after import = the file's closing balance 14,753.35 | `csv_review=<file>`, `csv_done` (after the import) |
| `holding_sell`      | After the reference buys, price and dividend (in memory): selling 5 AAPL at 180.00 on 10/07/2026, showing proceeds, FIFO cost basis 752.48 and realized gain +147.52 | |
| `schedules`         | Bills & income: the fixture's 17 schedules plus (in memory) a car loan, 20,000.00 at 6%, first payment 09/28; 4 due (Amazon Prime, the loan and the dental cleaning overdue, rent due tomorrow), the paycheck paid today, the gym paused; 30-day totals (out 3,164.79 in 12 payments, in +6,930.08) and projected balances (Checking 14,671.28 to 14,536.30); the loan selected with each payment's principal and interest | `loan`, `selected` |
| `schedule_edit`     | The semi-monthly paycheck in the editor: 15th and last day, business day before weekends and holidays, entered automatically, its gross-to-net split lines, and the next dates (10/30 moved from Sat 10/31, 11/13 from Sun 11/15) | |
| `schedule_due`      | The due panel: 3 overdue (Amazon Prime 3 days late, the car loan 286.66 principal + 100.00 interest, the dental cleaning with its estimated amount being changed to 135.00), rent due tomorrow, the 09/30 paycheck entered automatically, and the balances after them | |
| `register_scheduled`| Checking with the next 30 days of scheduled transactions as faded rows above the register (overdue in red), each with its projected balance | |
| `reports_home`      | Reports home: net income, spending, net worth and September's budget tiles; 16 reports in 5 groups with live figures and mini charts; three saved reports (added in memory: "Food by month", "Q3 vs Q2 income statement", "Checking cash flow"), the first selected with Open / Rename / Duplicate / Delete | `select=<name>` |
| `report_pnl`        | Income statement Jan 1 - Sep 30, 2026 compared with Jan - Sep 2025, which has no data, so the compare columns are left out with a one-line note: income 93,966.36, expenses 69,365.13, net income 24,601.23 (26.2% saved), % of income, the options panel | |
| `report_custom`     | Transaction report with the options filled in: Dining Out + Groceries, year to date, grouped by month with subtotals; total 8,480.07 in 146 transactions, a bar per month (Jan 961.81 ... Sep 1,179.40) | |
| `report_<kind>`     | any standard report with its standard options, e.g. `report_balance_sheet`, `report_cash_flow`, `report_budget_vs_actual`, `report_portfolio`, `report_capital_gains`, `report_account_summary`, `report_average_balance`, `report_trial_balance`, `report_general_journal`, `report_income_expense_chart`, `report_expense_donut`, `report_net_worth_chart`, `report_transactions`, `report_income_statement` | |
| `report_drill`      | `report_pnl` with the Groceries figure's 80 transactions open (they add up to 6,067.97) | |
| `report_save`       | `report_custom` with the Save report card open, named "Food by month" | |
| `export`            | the Export card over `report_pnl`: CSV selected (6 columns, 53 rows: Total income 93,966.36), the spreadsheet preview, the whole-book formats (QIF, every split, account list) and the prefilled path | |
| `print_preview`     | the Print card over `report_pnl`: page 1 of 2 at page width (header with the book, title, period, the three KPIs, column header), printer Microsoft Print to PDF, orientation, margins, fit, repeat headers, page numbers | |
| `attach`            | the attachments card of the Walgreens 09/08/2026 payment (-30.45) over the Checking register: the receipt image previewed (fit, 68%), the Rx summary PDF (tax) listed with its rendered first page, facts (PNG image, 440 x 716, 11.9 KB, kept in this book, added, SHA-256), the book's total (279.0 KB) | |
| `register_attach`   | Checking with paperclips on the rows that have attachments (2 on Walgreens, a red warning on Geico whose linked file has moved) and the hover preview of the Walgreens receipt | |
| `attachments`       | every attachment in the fixture: 10 on 9 transactions, 279.0 KB stored in the book (8 files), 2 links (1 broken), by type; the newest (Verizon bill, a PDF) previewed | |
| `quotes_update`     | Update prices online over the Brokerage holdings, after a fixed update on 09/30/2026 (in memory; no network): 5 of 6 updated (BND 73.55, MSFT 511.26, NVDA 186.05, VTI 303.42 from Yahoo Finance, VXUS 58.07 from Nasdaq, each with its day change, 4:00 PM time, "was ... manual" and the change in the holding's value), the added "Acme 401(k) Stable Value Fund" (ACMESV) failing with Unknown symbol; holdings 17,865.29 -> 18,004.32 (+139.03), net worth 64,513.29 -> 64,652.32 | `kept`: VTI's 09/30 price was typed (302.00) before the update; its row shows 302.00 "your price, kept", holding 0.00, headline 4 of 6 |
| `price_history`     | VTI's price history card after the same update plus (in memory) a year of daily closes: latest 303.42, +2.27 since the previous price, +43.62 (+16.79%) over a year, 52-week range 252.30 - 304.35, average cost 268.47 (+1,052.14); the 1-year chart with the two prices typed by hand and the buy / reinvest marked; the list with sources | |
| `quote_settings`    | the Online quotes card after the same update: provider order, update on open, back-fill; every security's on/off, quote symbol, provider and last result (ACMESV: Unknown symbol, focused) | |
| `lots`              | MSFT lots in the fixture's Brokerage with (in memory) 6 shares added 11/18/2024 at a 2,250.00 basis and 8 bought 05/14/2026 at 445.20 + 4.95: 3 open lots (2 left of the 2024 lot, long term, held 681 days; 12 and 8 short term with their long-term dates), 22 shares, basis 9,269.10, value 11,162.80 at 507.40, unrealized +1,893.70 (short +1,628.90, long +264.80); the 09/12/2026 sale of 4 at 498.00 less 4.95 from the 2024 lot (FIFO): proceeds 1,987.05, basis 1,500.00, realized +487.05 long term | |
| `lots_reassign`     | the same sale's lots card with the newest lot used instead: 4 of 4 chosen, basis 1,783.28 (was 1,500.00), realized +203.77 short term (was +487.05), cash unchanged | |
| `journal`           | General Journal for September 2026: 58 transactions, 128 lines, debits = credits = 20,389.02; the 09/15 paycheck selected with its 7 lines | `month=yyyymm`, `select=<payee>` (comma separated) |
| `register_journal`  | Checking as a transaction journal (every transaction with its lines as debits and credits) with the 09/30 paycheck edited inline: 7 lines, 4,807.69 = 4,807.69 balanced, the Social Security amount focused | |
| `register_autosplit`| Checking in auto-split: the 09/30 paycheck selected and open with all 7 lines, the new split transaction row above | |
| `check_print`       | Print checks from Checking with two checks marked "Print" (added in memory): 1,234.56 to ACME Plumbing (address on the check) and 87.05 to Pacific Power & Light, numbers 1052-1053, standard style, the sheet preview with the words "One thousand two hundred thirty-four and 56/100" / "Eighty-seven and 05/100" | |

Capture every view:

```bat
python tools\shoot_all.py out\shots          :: or tools\shoot_all.bat out\shots
```

To add a state, implement it in your view's `ApplyState()`. To add a new shot name, add it to
`shot::resolve()` in `src/app/Screenshot.cpp`.

## Import and reconcile: click count

The path is: OFX statement, then matched against the register, then reconciled to the statement balance.

| Step | Action | Clicks |
|------|--------|--------|
| 1 | Sidebar **Import** (or Ctrl+I, which skips step 2) | 1 |
| 2 | **Choose file...** | 1 |
| 3 | Pick the `.ofx` in the file dialog (double-click) | 2 |
| 4 | **Import: add 1, clear 16** (the button says exactly what happens: 1 new item is added, 16 register items are marked cleared). The account is auto-mapped by ACCTID or by the account description's last 4 digits; duplicates are skipped by FITID; register items are matched by amount, date ±5 days and check number | 1 |
| 5 | **Reconcile now**. The statement date and ending balance are prefilled from LEDGERBAL, and bank-matched items are pre-checked, so the difference is already 0.00 | 1 |
| 6 | **Finish reconcile** | 1 |

That is **7 clicks** from anywhere in the app. Ctrl+I saves one, and dropping the file onto the Import
view instead of steps 1-3 leaves **3 clicks**. GnuCash needs the import assistant (about 8 pages) plus
the reconcile dialogs, and Actual has no statement-balance reconcile prefill.

## CSV import: model and interaction count

File > **Import Statement, CSV or QIF...** (Ctrl+I) takes `.csv` and `.txt` beside OFX/QFX/QIF (a `.txt` is sniffed:
OFX, QIF or CSV); files can also be dropped on the Import screen. `CsvImport.h` detects everything about the file:

* **Text**: UTF-8, UTF-8 with BOM, UTF-16 with BOM, else Windows-1252; delimiter `,` `;` tab `|`; `"` or `'` quoting
  (quoted delimiters, doubled quotes and line breaks inside a field); blank lines; junk lines before the table (bank
  name, period) and after it ("Total", closing balance) are skipped and shown struck through.
* **Columns**: the header row is found under any preamble; each column's role comes from its name (English, German,
  French, Dutch, Spanish, Italian: "Transaction Date", "Buchungstag", "Soll"/"Haben", "Montant"...) and is checked
  against its contents; a file without a header is mapped from the values alone (date column, money columns, a
  CR/DR column, the longest text as payee). Roles: Date, Payee, Amount (signed), Debit, Credit, Memo, Category,
  Check #, Balance (check only), CR/DR, Ignore. A second date column ("Post Date") is ignored.
* **Values**: date order MDY / DMY / YMD with `/ - .` or no separator, 2-digit years, month names in six languages,
  times dropped; when every day is 12 or less the reading that keeps the file in date order wins and the screen
  says so. Numbers `1,234.56` or `1.234,56`; negatives `-12.34`, `(12.34)`, `12.34-`, `12.34 DR`, a CR/DR column,
  or separate debit and credit columns. A cell in the wrong style is an error, never a silent 100x.
* **Balance column**: each row's balance must equal the previous one plus its amount (newest-first files are walked
  backwards); if the amounts only agree flipped, Flip signs is set. When it agrees on every row, its closing balance
  is the statement balance, so the review ties the import to the bank and Reconcile is prefilled.

A file whose format is recognised with confidence (header names matched, dates unambiguous, every row reads, the
balance column agrees), or whose header signature has a stored **profile**, goes straight to the review. Anything
else opens the **mapping screen**: a role picker over every column, each row as it will import (raw date
`30.09.2026 -> 09/30/2026`, signed coloured amounts, ignored columns greyed, bad cells in red with the reason as a
tooltip, an "Imports as" column when debit/credit or a flip decide the sign) and the totals, all re-parsed on every
change. Into account, profile name, date format, number style, delimiter, encoding, lines to skip, header row and
Flip signs sit above it. Keyboard: Tab through the fields and the column pickers, Up/Down or a letter changes a
picker (D Date, P Payee, A Amount, I Ignore...), Space opens it, Enter goes on to the review.

The **review** is the OFX review: New (payee cleaned up, title case only for ALL-CAPS bank text; category learned
from the payee's history, else the file's category column, which names an existing category or creates it; a file
category with any money going out is an expense category, so its money-in rows are refunds into it, not a second
income category of the same name; money in with nothing to go on is Income > Uncategorized, money out
Uncategorized; the category column shows exactly what each row gets, a category the import will create marked
"(new)"), Matched to register (an uncleared hand-entered item with the
same amount within 5 days and a similar payee, or within 2 days, or the same check number: import clears it and
stamps the row's id), Already in register (the row's id is already there, or a reconciled / bank-confirmed item
matches it: skipped), and register items the file does not have. Each row has an include checkbox (Space), new rows
a category picker (Enter); the account is a picker too (Home, Enter). The summary shows the file's balance, the
cleared balance after import and the register balance after it. Ctrl+Enter imports; the whole import is one undo
step (Ctrl+Z, or Undo import). "Edit mapping" (Ctrl+M) goes back to the columns. Importing again what is already
there does nothing.

Every row gets a stable id from its date, amount, description, memo, check number and how many identical rows came
before it in the file (two identical coffees on one day are two items), so re-importing a file, or an overlapping
export of the same account, adds nothing twice. A new format's account defaults to an account named in the file
name, else the account in view unless another format already goes there, else a bank account no format goes to
yet. A new profile is named after a recognised bank format when it fits the account ("Chase checking" into a bank
account), else after the bank and the account ("Chase Checking" for a Chase credit-card layout imported into
Checking), else after the file. The **profile** (mapping and account) is saved when the import is committed, before the undoable import, so
undoing an import keeps the mapping; profiles are renamed and deleted (undoably) in File > CSV Import Profiles...
or the mapping screen's Profiles... button. Profiles live in the book (`csv_profiles`; older books gain the table
when opened).

**Brokerage CSVs** (Fidelity, Schwab, Vanguard, E*TRADE "Activity / History" exports). The mapping follows the account
the rows go to: into an investment account the columns take the brokerage roles (Date, Action, Symbol, Security name,
Shares, Price, Commission, Fees, Amount, Memo, Ignore) and the screen is headed "Map brokerage columns"; any other
account takes the bank roles. A file whose header reads like a brokerage export (an Action column and a Symbol or
Quantity column) defaults to the investment account the user was in, else the first one, and is detected by name
("Run Date", "Action", "Price ($)", "Fees & Comm", "Transaction Type", "Investment Name", "Net Amount" over
"Principal Amount", "TransactionDate"...; Fidelity's "Type" of Cash / Margin and the settlement date are ignored).
Choosing an account of the other kind, on the mapping or in the review, reads the file again for it. Each row's
action text is classified ("YOU BOUGHT", "Buy", "Sold", "REINVESTMENT", "Reinvest Shares", "DIVIDEND RECEIVED",
"Qualified Dividend", "Capital gain (LT)", "INTEREST EARNED", "Margin Interest" (a fee), "Foreign Tax Paid", "Journal",
"MoneyLink Transfer", "Funds Received", "Qty Added"...; the earliest action word wins, so "YOU BOUGHT ... DIVIDEND
GROWTH FUND" is a buy) and shown beside the file's words, with an "Imports as" column ("Buy 10 AAPL", "Dividend VTI
29.40"). Signs come from the action (a buy's amount may be negative or positive, a sale's quantity negative or
positive), a transfer's direction from its amount, shares moved without cash from the quantity. A reinvestment row and
the dividend row it reinvests (same day, security and amount) are one reinvestment; a reinvestment with no such row
took cash, so it is the buy it was. Anything else (unknown words, stock splits, settlement-fund sweeps, a negative
dividend, a fee refund) is never guessed: the row is "Left out" with the reason on the mapping, and listed with its
line and text in the review. The rows become an investment statement with ids `csv:<hash>` (date, action, security,
shares, amount, occurrence) and go through the investment review: securities matched by ticker or proposed new,
duplicates by id or by the same date / action / security / shares / amount (so a CSV after the OFX of the same month
adds nothing), transfers given their other account; one undoable step creates holdings with their cost. The profile
is saved under the brokerage reading of the header ("inv:..."), apart from any bank mapping of the same file; with
it the next export goes straight to the review. A brokerage mapping without an Action column brings each row's amount
into the account's cash only, and the screen says so.

| Sub-task (reference task) | Ours | Actual | GnuCash |
|---|---|---|---|
| First import of a recognised bank file, from its account | Ctrl+I, pick the file, Ctrl+Enter: **3** | 3 | 64 (no column guessing, 36 for categories) |
| ... when the account in view is another one | + click the account, pick the right one (or Home, Enter, arrows, Enter): **5** | 3 (imports where it was opened) | 64 |
| Next file in the same format (new rows) | Ctrl+I, pick, Ctrl+Enter, mapping and account from the profile: **3** | 3 | 12 (profile chosen by hand) |
| Re-import of the same file | Ctrl+I, pick: **2** (every row "Already in register", nothing to import) | 3 | 12 (re-clears) |
| A new format that needs mapping | Ctrl+I, pick, one key per column to change, Enter, Ctrl+Enter: **4 + changes** | 3 + 2 per field | 20+ |

## Reports: model and interaction count

Reports home (sidebar **Reports**, View > Reports Home, Ctrl+4) lists every report by group, each with a live figure:

| Group | Reports |
|---|---|
| Income & spending | Income statement (P&L), Cash flow, Budget vs actual, Transaction report |
| Net worth & accounts | Balance sheet, Account summary, Average daily balance |
| Investments | Investment portfolio, Capital gains |
| Accounting | Trial balance, General journal |
| Charts | Spending dashboard, Income vs expense (bars), Expenses by category (donut), Net worth over time (line), Net worth dashboard |

The three existing Reports tabs (Spending, Income vs Expense, Net Worth) are unchanged; they open from Reports home and
the Reports menu. Every report is built in `ledger_core` (`Reports.h`) as a table model, so the figures are tested and
export / print can reuse them:

* **Options** (left panel, applied as you change them): period presets (this / last month, this / last quarter, year to
  date, this / last year, last 12 months, all dates) or custom dates; an as-of date for the balance sheet, portfolio and
  trial balance; compare (previous period / same period last year; for the balance sheet the month before, a year
  earlier or any date) with $ and % change (when the compared period has no income or expenses, or the compared
  date no balances, the columns are left out and one line says so); one column per month or quarter; account levels; rows with zero; accounts,
  categories (a parent includes its children; type to find, Enter ticks), payees, amount range, text, cleared status;
  group by category / account / payee / month / week with subtotals; sort; running total; splits; which budget.
* **Figures**: tabular, right-aligned, true minus signs; gains and under-budget green, losses and overspending red;
  identity checks shown as a line (assets = liabilities + equity; debits = credits; net cash flow = change in balance;
  capital gains = the gains booked to Income:Capital Gains).
* **Drill-down**: click any figure, KPI, bar, slice or point (or move to it with the arrows and press Enter): the
  transactions behind it, with "these add up to the figure"; Enter opens one in its register.
* **Signs**: the income statement shows income and expenses as positive amounts; the balance sheet shows liabilities and
  equity as positive amounts; the transaction report and journal show raw split amounts (an expense or a deposit is
  positive), so they add up with SQL directly.
* **Investments** count at market value (shares x latest price on or before the date) on the balance sheet, account
  summary and net worth, with the unrealized gain as an equity line. Capital gains are per lot (FIFO or the chosen lot),
  proceeds shared between lots by shares, short term when held a year or less.
* **Saved reports** (table `saved_reports`, created when an older book is opened; the options are stored as text, so
  new options need no migration): Save report... (Ctrl+S) names and saves; once saved, Ctrl+S saves changes and Save
  as... (Ctrl+Shift+S) makes a copy. Saved reports are on Reports home and at the bottom of the Reports menu; Open
  (Enter, double-click), Rename (F2), Duplicate (Ctrl+D), Delete (Delete, after one question) are each one undoable
  command (Ctrl+Z). The options panel shows and hides with its header button or Ctrl+Shift+O (Ctrl+O stays File > Open
  Book).

| Sub-task | Ours | GnuCash 5.17 | Actual |
|---|---|---|---|
| Profit & loss for the year to date | sidebar Reports, Income statement: **2 clicks** (or Reports > Income Statement) | 3 | no P&L (custom report: 9) |
| ... for Jan - Sep 2026 | + type the two dates: **2 clicks + 2 fields** | + Options dialog | - |
| Transaction report for Dining Out + Groceries by month | Reports, Transaction report, click the category filter, type "din" Enter, "groc" Enter, Group by > Month: **9** (ticking the two boxes instead also needs the list scrolled: both are below the fold) | 18 | 9 |
| Save it as "Food by month" | Ctrl+S (or Save report...), type the name, Enter: **1 click + 1 field + Enter** | 3-4 | 2 clicks + name |
| Open it again | Reports home, double-click it (or Reports menu > Food by month): **2** | 2 | 1 (dashboard card) |
| Rename / delete it, undo | select, F2 + name + Enter / Delete; Ctrl+Z | 2-3, no undo | 2-3, no undo |
| See the transactions behind a figure | **1 click** on it | not possible | not possible |

## Account management: interaction count

Entry points: sidebar **+ Add account**, File > **New Account...** (Ctrl+Shift+N), the Accounts view toolbar
**+ New account**, and right-click (or the menu key) on any account in the Accounts view or the sidebar: New / Edit /
Close or Reopen / Delete. F2 edits the selected or shown account; Delete in the Accounts tree deletes. Every operation
is one undoable command (Edit > Undo).

| Sub-task (reference task) | Ours | Actual | GnuCash |
|---------------------------|------|--------|---------|
| Create "Joint Checking", bank, 2,500.00 as of 10/01/2026 | Ctrl+Shift+N (or 1 click), type name, Tab Tab Tab, amount, Tab, date, Enter: **1 key + Enter** | 4 clicks + 1 key | 9 |
| Rename it (you land in its register) | F2, type, Enter: **0 clicks, 2 keys** | 1 click + 1 key | 5 |
| Close it (balance must go somewhere) | right-click, Close account..., Enter (target and date prefilled): **2 clicks + 1 key** | 4 clicks + 1 key | 4 (no balance handling) |
| Delete an account with transactions | right-click, Delete account...: **2 clicks**, blocked with the reason, Close or move-then-delete offered | 3 | 4 (not blocked) |
| Delete an empty account | right-click, Delete account, Enter: **2 clicks + 1 key** (asks once; Ctrl+Z restores it) | 3 | 2 (no undo) |

The new-account form opens with the name focused and "Bank account" selected; the opening balance is entered as the
user reads it (money held, or amount owed for cards and loans) and posted as a cleared transaction against
Equity:Opening Balances on the chosen date. Closed accounts disappear from the sidebar, registers and pickers but stay
listed (dimmed, CLOSED) on the Accounts screen, where they can be reopened. A closed account's register is
read-only (no entry row, no new or edited transactions) until it is reopened. The balance-transfer picker only
preselects an account of the same type; otherwise the user must choose. F2 opens Edit with the whole name selected,
so typing replaces it. Ctrl+Z / Ctrl+Y report what they undid or redid in the status bar.

## Transfers between accounts: model and interaction count

A transfer (paying a credit card from checking, moving money to savings, a loan payment) is **one** balanced
transaction with two splits: it shows in both registers, moves both balances and touches no category, so the budget
never counts it as spending (moving money to an off-budget account takes it out of the budget's cash instead). Entry
points: the register toolbar's **Transfer** button, Edit > **Transfer Between Accounts...** (Ctrl+Shift+M, from any
screen), a card's or loan's register header (**Pay card** / **Make payment**), and the entry row itself: typing an
account in Category picks "Transfer : Savings" (the field's placeholder says "Category or Transfer : account" where it
fits; "Transfer: Savings" and "transfer savings" work too). Text starting with "Transfer" that names no open account is
refused with the reason, never saved as a new category. The form preselects the register's account as From, or as To in a card or loan register (you pay into it); Pay
card fills the amount owed and the account the card was last paid from (else the first bank account), with a
"Balance owed" quick amount. A sentence says what will happen ("Moves 500.00 from Checking to Credit Card on 10/13/2026:
Checking goes down and the amount owed on Credit Card goes down. Not spending: no budget category changes."); errors
show under their field. Investment accounts are not offered: cash moves in and out of a brokerage account through its
Transfer in / Transfer out actions. Ctrl+Z removes the transfer from both registers in one step; Cancel or Esc writes
nothing.

| Sub-task | Ours |
|---|---|
| From the Checking register, pay 500.00 to the credit card | Transfer (or Ctrl+Shift+M), choose Credit Card in To (focused), Tab, 500, Enter |
| From the card's register, pay its whole balance | Pay card, Enter: **1 click + 1 key** |

## Category management: interaction count

Entry points: sidebar **Categories**, Tools > **Category List** (Ctrl+Shift+C, as in Quicken), View > Categories (Ctrl+6),
Tools > **New Category...** (Ctrl+Shift+G, from anywhere), the Budget's **+ Add category** link, the "+" on a budget group
row, right-click on budget rows, and the register's category field (create on the fly). In the list: Insert = new,
Shift+Insert = new subcategory of the selection, F2/Enter = edit or rename, Ctrl+M = merge, Ctrl+H or Space = hide/show,
Delete = delete, type-ahead jumps to a category, the menu key opens the context menu. The side panel repeats every action
as a button. Every operation is one undoable command (Edit > Undo).

| Sub-task (reference task, from the main window) | Ours | Quicken | Actual |
|---|---|---|---|
| Open the category list | Ctrl+Shift+C: **1** | 2 | 0 (it is the budget) |
| Expense category "Pets" | Insert, type, Enter: **2 keys** | 6 | 1 click + 1 key |
| Subcategory "Vet" of Pets (Pets is selected after creating it) | Shift+Insert, type, Enter: **2 keys** | 9 | 1 click + 1 key (group/category only) |
| Income category "Side Gig" | Insert, type, Tab, I, Enter: **4 keys** | 6 | 1 click + 1 key (after scrolling) |
| New category while entering a transaction ("Gym Membership") | type it, Enter (the first suggestion is "New expense category"): **1 key**, the row keeps everything typed | 5 | not supported |
| Rename Pets to Pet Care | F2, type, Enter: **2 keys** | 6 | 2 clicks + 2 keys |
| Delete a category with transactions | Delete, type part of the replacement, Enter: **2 keys** (the replacement is mandatory; splits and budget amounts move) | 7 | 3 clicks + 1 key |
| Merge two categories | Ctrl+M, type part of the target, Enter: **2 keys** | 7 | no merge (delete with transfer) |
| Hide a category | Ctrl+H (or Space, or the Hide checkbox): **1 key** | 4 | 2 clicks |

Deleting an empty category asks once (Enter deletes, Esc keeps it; Ctrl+Z restores it). Deleting a parent deletes its subcategories and
moves all their transactions to the replacement; a subcategory's parent is preselected when it would become a leaf.
Merge is for a single category (a group's subcategories must be merged or moved first). Hidden categories leave the
register pickers and the budget list, keep their history, and still count in the budget while they hold money (so
To Budget never changes when you hide one); "Show hidden" in the list shows them dimmed so they can be shown again.
In the register, "Parent:Child" creates a subcategory, and "Choose type and parent..." (Ctrl+Enter) opens the full form.
Typing the name of a hidden category offers "Unhide" first (Ctrl+Z hides it again). After a category is picked or
created, the cursor goes to the amount it implies (Deposit for income, Payment / Charge otherwise), or to Memo when an
amount is already there. After a merge the list selects the target; after a delete, the row now in its place. In a
narrow window (down to 1100 px) the toolbar's search box shrinks, then Expand all and Tax summary leave the toolbar
(they stay in the context menu and Tools menu), and the list drops its tax line column (the side panel shows it).

The new-category form holds everything on one card: name, Expense / Income, parent, a monthly budget (set for this
month through December; expense only), description, the **tax line** and "Hidden". The tax line picker lists real form
lines for the chosen type (for example "Schedule C, line 8: Advertising", "Schedule A, line 1: Medical and dental
expenses", "Form W-2, Box 1: Wages, tips, other compensation") and shows what belongs on the selected line; the
sentence under the form says exactly what will be created. The list shows each category's line ("Sch A 1 · Medical and
dental expenses") in full, and the side panel shows the form, line, title and description. **Tax summary** (toolbar,
or Tools > Tax Summary..., Ctrl+Shift+T) totals every tax-related category by form line in form order for this year to
date or last year; Copy puts it on the clipboard as tab-separated text, and Map categories... opens Categories
filtered to Tax related. Merging keeps the target's line (or takes the
source's when the target has none). Older books gain the tax-line column when opened.

## Investments: model and interaction count

An investment account (New account > Investment, "Opening cash") holds **cash** (its own splits) and one sub-account per
security it holds, kind Security, whose splits carry share quantities; a holding's money balance is its remaining cost
basis. Every action is one balanced transaction plus a row in `inv_txn` that keeps what was entered; the postings are
derived from it (see `Invest.h`). Buy commissions are added to the cost basis, sell commissions come off the proceeds,
and a sale's realized gain (net proceeds - cost basis) is posted to Income:Capital Gains. Cost basis is **first in, first
out** by default, or a lot chosen on the sell form. Lots are replayed from the history, so editing or deleting any
transaction re-derives every later sale and split; a change that would leave a later sale without shares is refused.
Prices are entered by hand (with dates, as a history) and each trade also records its price; market value is shares x
the latest price. Net worth, the sidebar, the Accounts screen (a computed "Unrealized gains" equity row keeps Equity =
Assets - Liabilities) and the net worth report (an "Investment gains, unrealized" line in the roll-forward) count
holdings at market value. Books made before investments existed gain the new columns and tables when opened.

Entry points: the account in the sidebar or Accounts opens its holdings; the Investments menu (Buy Ctrl+B, Sell
Ctrl+Shift+B, Dividend Ctrl+Shift+D, Reinvest and Other Actions Ctrl+T (the form opens on Reinvest; its tabs reach every action), Update Prices Online F9, Enter Prices by Hand Ctrl+Shift+P, Price
History Ctrl+Shift+H, Online Quote Settings); toolbar buttons; right-click on a holding or transaction; and keys on the
tables: B, S, D, U (update online), P (prices by hand), H / Enter (the holding's price history; edit the transaction),
Delete, Insert. The form's action tabs switch with Left/Right. Typing an unknown symbol creates the security with the
transaction (name and type filled from a built-in ticker list). Selling more than is held is refused; a transaction that
leaves cash negative says so and the button reads "Buy anyway". Every save is one undoable command (Ctrl+Z).

| Sub-task (reference task, keyboard, from the Brokerage holdings) | Ours | Empower | GnuCash |
|---|---|---|---|
| Create "Brokerage" with 10,000.00 cash | Ctrl+Shift+N, name, Tab, Right Right (Investment), Tab Tab, 10000, Tab, date, Enter: **1 click-equivalent + Enter** | 4 clicks | 8 |
| Add AAPL and buy 10 at 150.00 + 4.95 on 10/01 | Ctrl+B, AAPL, Tab x3 (name and type prefilled), 10, Tab, 150, Tab, 4.95, Tab, date, Enter: **1 key + Enter** | 3 (no buy: holding only, no price, date or cash) | 16 + 18 |
| AAPL price 175.00 on 10/05 | Ctrl+Shift+P, 175 in AAPL's field, date, Enter: **1 key + Enter** | not possible for a public ticker | 7 |
| 30.00 dividend from VTI | Ctrl+Shift+D, VTI, Tab, 30, Enter: **1 key + Enter** | not supported | 21 |
| Sell 5 AAPL at 180.00 (gain computed) | Ctrl+Shift+B, AAPL, Tab, 5, Tab, 180, Enter: **1 key + Enter**; basis 752.48 and gain 147.52 shown before saving | not supported | 25 (gain typed by hand) |
| Edit the VTI purchase to 25 shares | select it, Enter, change shares, Enter: **2** | 2 (shares only) | 6 |
| Delete the dividend | select it, Delete: **2** (Ctrl+Z restores it) | 2 | 3 (no undo) |

Result (as GnuCash's): cash 3,895.05, AAPL 5 shares (basis 752.47, value 900.00), VTI 25 shares (5,500.00), realized
gain 147.52, account total 10,295.05.

## Multiple named budgets: model and interaction count

A book holds any number of named budgets (`budgets` table; every amount in `budget` carries its `budget_id`). Each
budget is a complete set of amounts per category and month; transactions, categories, balances and the funds that reach
the budget are the book's. So envelopes, carry-over, Available and To Budget are computed per budget
(`BudgetEngine(ledger, budgetId)`), and changing one budget never moves a figure in another. A book made before named
budgets is migrated when opened, in one transaction: its budget becomes "<year> Budget" (the year of its first amount),
every amount copied unchanged, active and default.

* **Active** budget: what the Budget view shows and edits, the register's envelope hints and the spending report's
  starting choice. Remembered in the book (meta `active_budget`), so reopening the book opens it again.
* **Default** budget: the book's main budget (marked in the lists); it takes over when the open budget is deleted.
* **Switcher**: the budget's name with a drop-down beside the month title (click, Space, Enter or F4 opens it; Up/Down
  switch at once), and **Manage...** next to it. The menu (also the **Budget** menu in the menu bar) lists the budgets
  (Ctrl+Alt+1..9 switch from anywhere), **Compare With**, New (Ctrl+Alt+B), Duplicate, Rename, Make default, Delete and
  Manage (Ctrl+Alt+M). In a narrow window the switcher moves to the subtitle line.
* **Compare**: another budget's amounts in a column beside Budgeted (an arrow where it is higher or lower), its total in
  the column header, its To Budget in the rail; the column's x (or Compare With > No comparison) closes it.
* **New budget** (one form): name, year and first month (12 months), start from **Copy a budget** (default: the open
  one; same period = an exact copy, another period moves the months), **Actual spending** (average of the last 3, 6 or
  12 full months, or the same months last year; per category, rounded to whole dollars, payroll withholding left out),
  or **Blank**; **Scale to N%** (scaled amounts are whole dollars); and which categories, each listed with the amount it
  will get, with group totals and All / None / With amounts. The summary says exactly what will be created. Enter
  creates it and opens it.
* **Budgets manager**: every budget with its period, categories, the amount a month, for the period and this month's To
  Budget. Enter opens, F2 renames, Ctrl+D duplicates, Del deletes (after one question; Ctrl+Z or the Undo link restores
  it with every amount), Insert creates, Make default. The last budget cannot be deleted.
* Reports: the spending report's **Budget:** picker (shown when the book has 2+ budgets) chooses which budget "budget vs
  actual" uses.

Every change to the set of budgets is one undoable command. Switching and comparing are view state (not undoable).

| Sub-task (from the Budget view) | Ours | Quicken | GnuCash |
|---|---|---|---|
| Create a budget copied from the open one | Ctrl+Alt+B, type the name, Enter: **3** | 7 (6 keeping "My Budget 2") | 7 |
| Create a budget from the last 3 months' spending | Ctrl+Alt+B, name, Alt+A, Enter: **4** | 7 (categories only, no amounts per category) | 7 + 6 estimate (parent rows only) |
| Switch budget | Ctrl+Alt+2: **1** (or click the switcher, click the budget: 2) | 2 (4 from elsewhere) | 5 (1 if its tab is open) |
| Rename | click the switcher, Rename, type, Enter: **4** | 7-9 | 4 (Options dialog) |
| Duplicate | click the switcher, Duplicate: **2** | 7 | 3 + rename |
| Delete (undoable) | click the switcher, Delete: **2** (Ctrl+Z restores) | 7 | 3 (no undo) |
| Compare two budgets | click the switcher, Compare With, the budget: **3** | not possible (one budget at a time) | not possible |

## Find across all accounts: model and interaction count

Edit > **Find in All Accounts** (Ctrl+Shift+F; the register's own Ctrl+F box stays), the sidebar's **Find**, or the **Find**
menu. One screen holds every criterion at once, so nothing is added row by row: words (in payee, memo and split memos,
category, num; "quoted phrases"), amount (equals, **between**, more than, less than; either sign or signed; typing
`10..200`, `>100` or `<50` in the amount box sets the operator too), date (any, this month, last month, year to date,
this year, last year, last 12 months, or a typed / picked custom range), accounts, categories (type to pick; parents
include their subcategories), status (uncleared / cleared / reconciled) and type (transfer / split / investment), with
**Match all** or **any**. Results update on every keystroke, and the header shows the count, money in, money out and net
(also a totals row under the results). Enter in a criteria box goes to the results.

A result row is a transaction as it appears in one account's register (a transfer is a row in each account). When
categories are chosen, a split transaction contributes only its matching lines (the paycheck's Health:Insurance line
is -186.40, not the whole deposit), so the totals are the money in those categories. Columns sort on click (again to
reverse). Enter or double-click opens the transaction in its own register, selected; F2 edits it (date, payee,
category, memo, amount); C recategorizes the selection, Space marks it cleared / uncleared, Delete deletes it (after one question); Ctrl+A
selects all, Shift/Ctrl+click and Shift+arrows extend. Each is one undoable command, and the results, totals and
balances follow at once. **Refine** starts a new, empty set of criteria that narrows the current results ("Back to
previous" undoes it). **Save search** (Ctrl+Shift+S) names it; saved searches are listed under **Saved searches** in
the sidebar and in the Find menu, re-run on the current data when opened, and can be renamed or deleted (right-click in
the sidebar, or the Find menu); changing an open saved search marks it "edited" and offers Save changes / Save as new; opening another saved search, another book or closing the app with the changes unsaved asks Save changes / Discard / Cancel. Saved searches live in
the book (`saved_searches`; older books gain the table when opened). The engine keeps an in-memory index per ledger
revision: 10,000 transactions build in well under a second and filter in milliseconds.

| Sub-task (reference task) | Ours | Actual | GnuCash |
|---|---|---|---|
| Payee or memo contains "insurance", amount 10-200, 2026 to date, all accounts | Ctrl+Shift+F, type, Tab + Right Right Space (Category off), Tab B (Between; the letter moves on to the first amount), 10, Tab 200, Tab Tab Y (year to date): **7** | about 21 (no between: 4 conditions) | 23 (5 rows) |
| Save it as "Insurance 2026" | Ctrl+Shift+S, name, Enter: **2** | 2 | not possible |
| Reopen the saved search | one click in the sidebar: **1** | 4 | - |
| Refine the results (on or after 07/01) | Refine, click From, type the date: **3** | 4 (add a condition) | 7 (criteria not shown) |

## Scheduled & recurring transactions: model and interaction count

**Bills & income** (sidebar, with a red count of what is due; View > Bills & Income, Ctrl+7; Tools > Scheduled
Transactions) lists every schedule grouped into *Needs attention* (overdue / due), *Next 30 days*, *Later* and *Paused and
ended*, each with a status pill (`3 days late`, `Due tomorrow`, `Paid today`, `In 6 days`, `Scheduled`, `Paused`,
`Ended`), name, account, the rule in words, the next date and amount (`~` for an estimate, income in green). The header
shows how many are due, what goes out and comes in over the next 30 days, and the projected balance of each account on
day 30. The side panel shows the selected schedule: amount, rule, how it is entered, the next six dates with the account's
balance after each (a loan: principal + interest of each payment), what was entered recently, and Enter now / Skip / Edit /
Pause / Delete / Amortization. Keys in the list: Insert or N new, Enter or F2 edit, E enter the next one now (early when it
is in the future), S skip it, P pause / resume, Delete delete, L loan helper, the menu key for the context menu.

A **schedule** holds a full template transaction: payee, name, account, category or transfer account, memo and any number
of split lines (a paycheck's gross pay and withholding), an exact or "about" amount, and a rule: once, daily / every N
days, weekly / every N weeks on a weekday, twice a month on two days (e.g. the 15th and the last day), monthly / every N
months on a day, the last day or the Nth weekday, yearly; a start date; never ending, ending on a date or after N times;
weekends and US bank holidays kept, moved to the business day before, or after. Days past a month's end fall on its last
day (the 31st is Feb 28, a Feb 29 yearly date is Feb 28 in other years). **Remind** schedules come up N days ahead (3 by
default); **Enter automatically** schedules are entered when the book is opened (N days early if asked). Occurrences are
keyed by their nominal date, so changing the weekend rule never loses track of what was entered.

**Due handling.** When a book is opened, everything Auto schedules have due is entered (one undoable step), then the **due
panel** ("Since you last opened this book") opens by itself on the book's first opening of the day, unless you already
typed or clicked while the book was loading or the app is in the background; otherwise the status bar says what is due
and what was entered, and the red count on Bills & income stays. Any time, Tools > Review Due Bills, Ctrl+Shift+R, or
"Review due" on Bills & income opens it. The panel lists
every overdue, due-today and coming-up occurrence with an editable date and amount and **Enter**, **Skip** and **Postpone**
(to the date in the box, or a week later), plus **Enter all**; what was entered automatically is listed as entered. Each
action is one undoable command (Ctrl+Z in the panel puts the row back). A changed amount goes to the only category, a loan's
principal (extra principal) or the largest split line, so the transaction stays balanced. Entered occurrences are normal
register transactions linked to their schedule (`schedule_occ`). In registers, the next 30 days of scheduled transactions
are faded rows above the newest month (overdue in red) with the projected balance; Enter enters one early (dated its own
date; "Enter dated today" in the context menu), Delete skips it; View > Scheduled Transactions in Registers, the register's
Show / Hide scheduled button or the context menu turn them off. **Make recurring...** (right-click or the menu key on any
register transaction) opens the editor filled from it, with the rhythm guessed from the payee's history (weekly, every two
weeks, twice a month, monthly, quarterly, twice a year, yearly) and the amount marked "about" when it varies; the transaction
counts as the first occurrence.

**Loan helper** (Loan... on Bills & income, Tools > Loan Payments..., L): name, lender, amount, APR, term or payment, first
payment date, the account it is paid from, the loan account (existing, or a new liability with the amount owed as its
opening balance), the interest category (created when new) and an optional escrow amount and category. It shows the
payment, total interest, payoff date and the first payments and the last as you type, and the full amortization table.
Interest each month is the balance x APR / 12 rounded half up to the cent; the last payment pays off exactly what is left.
20,000.00 at 6% for 60 months: 386.66 a month, the first 100.00 interest + 286.66 principal, the second 98.57 + 288.09.

Schedules live in the book (`schedules`, `schedule_splits`, `schedule_occ`); older books gain the tables when opened and
nothing else changes. Accounts and categories used by a schedule follow merges and moves, cannot be deleted while a
schedule uses them (a category asks for a replacement), and deleting a schedule keeps the transactions it entered.

| Sub-task (reference task, new book) | Ours | Actual | GnuCash | Quicken |
|---|---|---|---|---|
| Rent 1,500.00 monthly on the 1st from 09/01, entered automatically | Ctrl+7, Insert, payee, amount, category (new "Rent" created), start date (the day follows it), Enter automatically, Enter: **8** | 11 clicks + 5 fields | 3 + 14 | 14 |
| Paycheck 2,000.00 twice a month, 15th and last day | Insert, payee "Paycheck" (Deposit is inferred), amount, category, Twice a month, start date (15th and last day follow it), Enter: **7** | 13 clicks + 5 fields | 16 | 10 + frequency |
| Car loan 20,000.00 at 6%, 60 payments | Loan..., amount, rate, first date, Enter (term 60, Checking, the loan account and "Loan Interest" prefilled): **5** | not supported | 20 (32 creating accounts) | wizard |
| Enter everything that is due | the panel opens with the day's first opening: **Enter all = 1** (later: Ctrl+Shift+R, Enter all = 2) | 2 per item | 1 (+3 from the menu) | 3 per item |
| Skip one / change an amount while entering | **1** / type it, Enter: **2** | 2 / - | 3 / - | 3 / 5 |
| Make a register transaction recurring | right-click, Make recurring..., Enter: **3** | - | Schedule button + dialog | - |
| Delete a schedule (and undo it) | Delete: **1** (Ctrl+Z restores it) | - | - | 4 |

## Export, print & checks: model and interaction count

**Export** (File > Export... Ctrl+E, or the Export button on every report, register, find results, holdings and the
budget; File > Export as PDF..., Ctrl+Alt+P, opens it on the PDF tile). One card: the format as tiles (this view: CSV, PDF, web page; the whole book: QIF, every split as CSV, the
account list), the options of that format (numbers as shown or raw, UTF-8 BOM, split lines; orientation and fit for
PDF), a live preview (the CSV as a spreadsheet opens it, the PDF's first page, the first QIF lines) and the path,
prefilled in the last export folder (the last folder any export, PDF or check file went to: a per-user setting on this
computer, never the book; Documents the first time) with a name that says what it is ("Income statement Jan - Sep 2026.csv"). Enter
exports; the status bar says how many rows went where. Every report is a table model (`Reports.h`), so a CSV holds the
figures and totals exactly as on screen. The register export is oldest first with Payment, Deposit, a signed Amount
and the running Balance (one row per transaction; split lines optional). PDF: vector, paginated, a header with the
book, report and period, the KPIs, the column header repeated on every page and "Page x of y"; the fonts carry a
ToUnicode map and the title is UTF-16, so copied or extracted text keeps dashes, curly quotes and accents.

**QIF** writes every asset and liability account (nested names as `Parent:Child`), every category (I / E), and each
transaction once in full (splits, transfers as `[Account]`, opening balances as `[Own account]`) plus Quicken's mirror
record on the other side of a transfer, which the importer pairs and uses for that side's cleared state. Importing it
into a new book gives identical balances and splits (tested on the fixture). Investment holdings go as their money
postings (cost), so balances match; share quantities, prices and lots are not part of this QIF.

**Print** (File > Print... Ctrl+P, File > Print Preview, the Print buttons). The Print card is the preview: the real
pages (page width or whole page, zoom - / +, Page Up / Page Down, Ctrl+wheel), the printer (Windows' list; the last one
used is preselected), orientation, margins (narrow / normal / wide), scale to fit the page width, repeated column
headers, page numbers, split lines. Print sends it through the wx print framework with a custom `wxPrintout` that
draws the same pages as the PDF writer (vector text, not a picture); "System print dialog..." offers copies and page
ranges; Save as PDF writes the PDF directly. File > Page Setup... is the system dialog (paper size, orientation,
margins). The options are remembered in the book.

**Checks.** Type `Print` as a payment's number (Quicken's convention). The register then shows **Print checks (n)**;
File > Print Checks... (Ctrl+K) opens the card: the checks to print (tick or untick), the first check number
(one more than the account's highest, 1001 for the first; Num's "+" in the entry row uses the same rule), standard (3 to a Letter sheet) or voucher (1 per page with two stubs listing
the splits), checks left on a used first sheet (3 / 2 / 1), printer, the payee's address (saved for next time), and
alignment offsets across / down in inches (saved in the book), with an alignment test page. The preview shows the
sheet as it will print. After printing (or saving a PDF) one question: did they print correctly? Enter = yes, and the
checks get their numbers as one undoable step (Ctrl+Z puts `Print` back); or type the first misprinted number and it
and the ones after stay queued for reprinting.

| Sub-task | Ours | GnuCash 5.17 | Quicken |
|---|---|---|---|
| Export the open report to CSV | Ctrl+E (or Export), Enter: **2** | 5 (HTML only) | 5 (Excel) |
| ... to PDF | Ctrl+Alt+P, Enter: **2** (or Export, PDF tile, Enter: 3) | 2 (no options) | 4 |
| Export a register to CSV | Ctrl+E, Enter: **2** | 19 (10 at best) | 5 (copy) |
| Whole book to QIF | Ctrl+E, QIF tile, Enter: **3** (or File > Export Book to QIF, Enter: **3**) | not available | 7 |
| Print a report to a PDF printer | Ctrl+P, Print, file name, Save: **4** (printer remembered) | 4 (no preview) | 10 |
| Preview and turn pages | Ctrl+P, Page Down: **2** | not available | 2 |
| Print the queued checks | Print checks (or Ctrl+K), Print, Enter on "printed correctly": **3** | 13 (one check) | 5 |
| ... to PDF starting at 2001 | Ctrl+K, type 2001, Save as PDF, name, Save, Enter: **6** | - | - |
| Align checks | type across / down, Print alignment page: **3** (saved) | 5 (no test page) | 11 |

## Receipts & document attachments: model and interaction count

A transaction holds any number of attachments: receipts, invoices, statements, warranties, tax documents or anything
else (the type label is guessed from the file name and can be changed). By default a file is **embedded**: its bytes go
into the book (`attachment_blobs`, keyed by SHA-256, so the book stays one file to back up and an identical file
attached twice is stored once); the row in `attachments` keeps the transaction, shown name, original file name, type,
mime type, size, hash, date added and position. A **link** keeps only a file path or a web address (GnuCash style);
a file link whose target was moved or renamed shows as broken (a red mark in the register and the list), and links are
re-checked whenever the app is re-activated. Older books gain both tables when opened; nothing else changes.

**Books are shared, so a link is untrusted.** Every link is decoded and resolved once (`resolveLink`): a local-drive
file, a network path (UNC, `file://host/...` in any spelling), an http / https web address or a mailto address; every
other scheme (ms-msdt:, search-ms:, shell:, javascript:, ...), device paths, double or encoded separators, control
characters, alternate data streams, trailing dots or spaces, 8.3 short names and the characters Windows forbids in
names are refused ("This kind of link is not opened from a book", with Copy link). Only local-drive links are ever
looked at by themselves (broken marks, previews); a network link shows "network location, not checked" and is read
only when the user opens it, after a confirmation that shows the full target. **Open** (`decideOpen`) hands the shell
only the resolved target, and only file types on an allowlist: PDF, pictures (png, jpg, gif, bmp, tif, webp, heic),
txt directly; Word, Excel, PowerPoint, OpenDocument and CSV files (a spreadsheet app opens those) after a
confirmation naming the type; everything
else (programs, scripts, shortcuts, macro-enabled Office files, no extension, "invoice.pdf.exe") is not opened and offers
Save as... or Show in folder (Cancel is the default button for a program file). **Save as** marks the copy it writes as
downloaded from the internet too, so Windows checks it (SmartScreen, Protected View) when it is opened later. Web and mail links open after a confirmation. An embedded file opens as a read-only temp
copy with a sanitized name, marked as downloaded from the internet (Zone.Identifier, ZoneId=3, so Office uses Protected
View; an Office file whose copy cannot be marked is not opened); temp copies are deleted when the app starts and exits. The folders the file choosers and exports start in are a
per-user setting on this computer (`%APPDATA%\TrackFinance\settings.ini`, or the file `TF_SETTINGS` names), never stored in the
book, and only a local-drive folder is used.

Ways in: the register's paperclip column (click: the viewer, or straight to the file chooser when there is nothing
yet; hover: a preview of the receipt and the list), the **Attach...** button over the register, Edit > **Attach File
to Transaction** (Ctrl+Shift+A), Edit > **Paste as Attachment** (Ctrl+Shift+V: a copied file, or an image such as a
screenshot, stored as PNG), Edit > **Link Document to Transaction**, the row's context menu, **dropping files on a
register row** (the row lights up with "Drop to attach to ..."), the paperclip in the entry row (files chosen, dropped
or pasted while typing a new transaction are attached when it is saved), the investment transaction form
(**Attach...**) and the holdings transactions' context menu.

The **viewer** lists the transaction's attachments with thumbnails, type, size and where each is kept, and previews the
selected one: images decoded in the app, PDF pages rendered by Windows (Windows.Data.Pdf, page up / down; a PDF's
thumbnail in lists and the hover preview appears only once it has been opened here, so a book's PDF is not parsed just
by scrolling past it), other types
nothing else (a type icon: no shell thumbnail handler ever reads a book's file); zoom (+ / -, Ctrl+wheel), fit (0), actual size (1), drag to pan. Open (Enter)
starts the default app (an embedded file opens as a temp copy), Save as (Ctrl+S) writes a byte-identical copy, Replace,
Rename (F2), Remove (Delete), the type picker; Insert / Ctrl+O adds files, Ctrl+V pastes, Ctrl+L links, files can be
dropped anywhere on the card, and Ctrl+Z / Ctrl+Y undo and redo inside it. Every change is one undoable command;
**deleting a transaction keeps its attachments** (with their contents) so Ctrl+Z brings them back. Contents nothing
uses any more are dropped the next time the book is opened. **Tools > Attachments** (Ctrl+8) lists every
attachment with its date, payee, account, amount, type and size, the bytes the book stores, links and broken ones;
search and type filter; "Transactions without a receipt" opens Find with that criterion. Find has **Attached** /
**Not attached** chips. Import and export are unchanged (QIF / CSV carry no attachments).

| Sub-task (from the main window) | Ours | Quicken | GnuCash 5.17 |
|---|---|---|---|
| Attach a receipt file to a transaction | open the account, click the row's paperclip (the chooser opens), pick, Open: **4** (drag the file onto the row: **2**) | 8 | 7 |
| Attach an image from the clipboard | open the account, select the row, Ctrl+Shift+V: **3** | 6 | not possible |
| Link a web address | open the account, right-click the row, Link..., type it, Enter: **5** | - | 6 |
| See which transactions have documents | **0** (the paperclip column is always there, with a count) | 4 (column off by default) | 2 (double-line mode) |
| View a receipt | open the account, hover its paperclip: **1** (preview) / click it: **2** (viewer) | 3 | 1 (external app only, after the 2 above) |
| Open it in its app | + Enter: **3** | 4 | 1 |
| Save a copy | open the account, paperclip, Ctrl+S, Save: **4** | 8 | not possible |
| Remove one (undoable) | open the account, paperclip, Delete: **3** | 6 (no undo) | 7 (no undo) |
| List every document | Ctrl+8: **1** (or Tools > Attachments: 2) | not available | 3 |

## Online price quotes: model and interaction count

**Providers.** Two free sources that need no API key and no account, tried in a configurable order with automatic
fallback (checked October 2026; saved real responses in `tests/data/quotes`):

* **Yahoo Finance chart API** `https://query1.finance.yahoo.com/v8/finance/chart/<SYM>?period1=..&period2=..&interval=1d`:
  one request gives the latest quote (`meta.regularMarketPrice` at `regularMarketTime`, in the exchange's time zone) and the
  daily closes for the back-fill. US stocks, ETFs, mutual funds (VFIAX) and other exchanges by suffix (VOD.L, RY.TO,
  SAP.DE). Unknown symbols answer 404 "No data found, symbol may be delisted".
* **Nasdaq quote API** `https://api.nasdaq.com/api/quote/<SYM>/info?assetclass=stocks|etf|mutualfunds` and
  `.../historical?...&fromdate=&todate=`: US listings; after hours the regular session's close ("Closed at Oct 9, 2026
  4:00 PM ET") is used, not the extended-hours trade; the asset class is tried in turn (ETF first for an ETF).
* **Stooq** (`stooq.com/q/l/?s=aapl.us&f=sd2t2ohlcv&h&e=csv`, `/q/d/l/`) was the classic free CSV source, but it now answers
  404, and its history download answers a JavaScript proof-of-work page, so it is not used.

**HTTP.** WinHTTP, called directly on a worker thread (`Http.h`). wxWebRequest would need wxWidgets' net library
(`wxbase331u_net_vc_x64_custom.dll`), which `build\` does not ship; its Windows backend is this same WinHTTP, which is part
of Windows (`winhttp.dll`), so the app still ships as the exe plus the same 13 DLLs. Timeouts 10 s (connect) / 20 s
(receive); Stop aborts the request in flight.

**Testing hooks.** `TF_QUOTES_BASEURL` replaces both providers' base URL (e.g. `http://127.0.0.1:9` to simulate being
offline, or a local mock serving `/v8/finance/chart/<SYM>` and `/api/quote/<SYM>/...`); `TF_QUOTES_YAHOO_URL` /
`TF_QUOTES_NASDAQ_URL` replace one. Screenshots never touch the network: the shot states apply a fixed result.

**Per security** (Online quote settings): on/off (bonds and "other" start off: they have no public quote), a quote symbol
when it differs from the ticker (VOD.L, RY.TO, BRK-B; a Stooq-style `.US` is dropped; class shares are written BRK-B for
Yahoo and BRK.B for Nasdaq automatically), and the provider (automatic = the book's order, or only one). For the book:
provider order, **update when the book opens** (off by default; runs in the background, status bar only), and back-fill.
The book's update-on-open setting is honoured only once this computer agreed for that book: ticking it here, or
answering Yes when a book that has it on is opened ("Update prices online", asked once, default No), so a received
book cannot make the app contact the providers by itself.

**What an update does.** For every security with quotes on: the latest quote (date and exchange time) and, unless turned
off, the daily closes since the security's last stored price (manual or online), at most a year back (a security
without prices gets a year), so the price chart and the net worth report have real data. It runs off the UI thread; the
card shows each security as it comes in. Results are written in **one transaction and one undo step** when the run ends
(Stop keeps what finished; "not checked" for the rest). One price per security per date: an online price of the same
date is corrected, a **price typed by hand is never replaced** (it stays marked Manual; typing a price over an online one
makes it manual). Errors are per security and plain: Unknown symbol (with what to fix), Network unavailable ("nothing was
changed"), Timed out, Rate limited (HTTP 429, with Retry-After), Provider error (also an answer whose price is not
between 0 and 10 million a share, or whose date is outside 1900 to 2200 or after tomorrow: never stored). A provider that cannot be reached is
skipped for the rest of the run, so being offline fails in seconds; a run that reached nobody writes nothing at all (no
status, no stamp, no undo step) and offers Try again. The holdings note shows "updated online today 4:05 PM" (or the
progress while a hidden update runs) and the last result of each security is in the settings.

**The result card.** One row per security: the price the book now uses, the market's day change, the exchange time,
source and history added, and the change in the holding's value (always the book's price after the update against the
one before, so it matches the holdings screen and the card's own holdings / net worth totals). When a price typed by
hand already exists for the quote's date, the row shows that typed price ("your price, kept"), the online price only as
"online 381.94" under the day change, 0.00 for the holding, and the headline does not count it as updated ("4 of 6
prices updated, 1 typed price kept"); a security whose price was already current is not counted either. **Enter**
closes the card (Esc too, Done); **Space** or a double-click opens the selected row (price history, or the quote
settings for a failed one). The dimmed app behind the card is re-pictured when the update finishes, so the holdings
note and status bar show the finished result, not the progress.

| Sub-task | Ours | Quicken | GnuCash 5.17 |
|---|---|---|---|
| Update every quote | **F9** from anywhere, or the holdings' Update online button: **1** (+ Enter to close) | 3 (+1 to close the summary) | 3, and nothing happens without Finance::Quote + Perl |
| See which failed and why | **0**: in the result list, with what to do | +1 (See a report; reasons are generic) | no feedback |
| Fix or exclude a failing security | Space on its row (the card starts on it) opens the settings at it, then **3** to turn it off (Shift+Tab, Space, Enter) | 5 | impossible (controls disabled) |
| A year of daily history | **0** for a new security (with every update); 2 for an existing one (H, Fill a year of history) | 6 | not available |
| Price history chart | **1** (Enter on the holding, or Ctrl+Shift+H) | 5 | 4, a list with no chart |
| When were prices updated | **0** (holdings note, the card, each security's last result) | 2 | not shown |
| Quote source settings | **2** (Investments, Online Quote Settings), all securities on one card | 5 (Tools, One Step Update, Settings, ...) | 5 per security |

Real check (October 9, 2026, after the close): VTI 381.94, MSFT 535.07, NVDA 229.28, BND 70.22, VXUS 84.82, AAPL 336.64
stored as Yahoo's `regularMarketPrice` for 10/09, 8 daily closes back-filled for each fixture security (09/30 - 10/09) and
252 for AAPL (no stored price: a year), no duplicate dates; ZZZZQQ reported as Unknown symbol while the others updated.

## Untrusted books and files

Books are shared and attached to bug reports, and import files come from anywhere, so the app treats both as
untrusted.

* **Book structure.** A book whose database holds anything Track Finance did not create (a trigger, a view, an altered
  table) is not opened; the user may open a cleaned copy holding only its plain data (`BookSchema.h`). The cleaned copy
  cannot be saved over the original, however the path is spelled.
* **Book values.** A book holding a value no book made by the app can hold is not opened ("Cannot open book", naming
  what was found): an account numbered 0 or below, an amount beyond 900 trillion, a share quantity beyond 1 billion,
  a price beyond 10 million a share, or amounts whose sizes add up to more than any real book (so no sum overflows).
  Typing is held to the same limits: Amount, Shares and Price refuse larger numbers (and "--5").
* **Errors.** An error nothing else catches is shown ("Something went wrong", at most once every few seconds) and the
  app keeps running; the online price update reports one as that security's failure.
* **Imports.** Every file goes through `ImportLimits.h`. A CSV setting that would break a limit (a large UTF-8 file
  read as UTF-16) is put back with the reason; a brokerage file beyond a limit is refused at Review with the reason.
  OFX text honours its declared character set (`CHARSET:1252`, an ISO-8859 or windows-1252 XML encoding) and falls back
  to Windows-1252 when it is not UTF-8; OFX and CSV text loses control characters and the invisible direction and
  zero-width marks that can make one payee read as another (QIF already did). Reinvestments pair with their
  dividends through an index (linear time).
* **Attachments.** See Receipts below: an allowlist decides what opens; Save as writes a copy marked as downloaded
  from the internet; a program file's refusal has Cancel as its default; a PDF from a book is rendered only after it
  is opened in the viewer; files over 200 MB are refused before they are read.
* **Online prices.** Updating when a book opens needs this computer's agreement for that book (asked once); prices
  outside 0 to 10 million a share, and dates outside 1900 to 2200 or after tomorrow, are never stored.

## Tests

`tools\test.bat` runs these Catch2 suites (169 cases, 7185 assertions):

* QIF import of `data/sample.qif`
  * 511 records, 20 transfers paired, 491 transactions.
  * Ending balances: Checking 14,671.28, Savings 26,650.27, Card -1,079.16.
  * Checking low point is 1,418.68 on Jan 12.
  * The reconciled balance through Aug 31 equals the statement opening balance, 14,296.02.
* OFX
  * Parsing gives 17 items and ledger balance 14,824.28.
  * Matching gives 16 Match and 1 New (the ATM fee rebate is categorized as Expenses:Bank Fees).
  * Re-importing the same file gives 17 duplicates.
  * The implied statement opening (closing - net) equals the reconciled balance, 14,296.02.
  * A bank item is never matched to an already reconciled split.
* Reconcile
  * After the OFX import the session is balanced immediately and check #1051 stays outstanding.
  * A manual reconcile works.
  * An out-of-balance finish throws.
  * Finish and Finish later treat unticked items alike: within the statement period they become uncleared, after it
    they keep their state.
* Net worth roll-forward: the period opens at the opening balances (16,105.97, not Jan 1 after rent), and every month's change equals income - expenses.
* Spending report: payroll deductions separated from out-of-pocket spending (spending + withheld = total expenses,
  tied to ledger activity), refunds netted, per-leaf budget vs actual, every column foots.
* Budget: rollover, overspending absorbed into To Budget, carry-negative categories, refunds, fixture values,
  payroll withholding netted into take-home pay (not overspending), opening balances as funds, and the cash
  identity To Budget + category balances = on-budget account balances for every month of the fixture.
* Undo/redo: transaction add, budget assign, and the snapshot undo of a whole QIF import.
* Balance sheet: Assets - Liabilities = Equity + retained earnings + fiscal-YTD net income, future items excluded.
* Categories: create (expense, income, subcategory, tax flag, validation), path creation and lookup (a typed path that
  names a hidden category finds it and shows it again, undoably, with no duplicate), rename and move (history and
  budget kept, type change only when unused), delete empty, delete with transactions (replacement required, every split
  and budget amount reassigned, nothing orphaned, budget identity holds), delete a parent with subcategories, parent
  suggestion, merge (splits and budget amounts summed, income into income), hide/unhide (subtree, parents, hidden money
  still in the budget), and undo/redo of each through snapshot commands on the fixture book.
* Accounts: create with opening balance (asset and liability signs, Equity:Opening Balances), placement and type
  checks, name validation (empty, colon, case-insensitive duplicates), edit (rename, notes, move, type change only
  when empty, roots locked), close (transfer required for a balance, hidden from pickers, history kept), reopen,
  delete (blocked with transactions or sub-accounts, budget rows removed), move transactions (budget merged), and
  undo/redo of each on the fixture book.

* Find: words / phrases across payee, memo, split memos, category and num; amount equals / between / more / less,
  absolute and signed; date presets; accounts; categories with and without subcategories and split-level amounts;
  status and kind; match all vs any; refine stages; amount-box parsing; spec text round trip; every count and total
  checked against independent SQL on the fixture; saved searches persist across reopening, re-run live, are undoable
  (save, rename, delete) and an older book gains the table; bulk recategorize / mark cleared / delete with undo; speed
  on 10,000 transactions.
* CSV import: records (quoted commas, doubled quotes, embedded newlines, CRLF, blank lines), encodings (BOM,
  UTF-16, Windows-1252), delimiter and quote detection, every date form (orders, separators, 2-digit years, month
  names, times) and ambiguity, number and negative styles, detection of the Chase sample (roles, balance column,
  newest first) and of a European file (preamble, `;`, Debit/Credit, Windows-1252, trailing junk), a headerless
  CR/DR file, sign flip from the balance column, per-cell errors, mapping round trip; the tester's scenario end to
  end (new book, two formats, re-import = all duplicates, same header again uses the profile and learned
  categories, undo restores the balances and keeps the profile); duplicate matching on the fixture (2 reconciled
  duplicates, 16 matched, 3 new; cleared = closing 14,753.35), identical rows, opening balances never matching,
  ids from other imports; profiles (save, signature lookup, rename, delete, distinct names) and migration of an
  older book.
* Brokerage CSV import (`test_csv_brokerage.cpp`): header detection for Fidelity (the sample), Schwab (`$`, "as of"
  dates, a totals line), Vanguard (a holdings table before, ISO dates, net over principal amount) and E*TRADE; a
  bank file is not a brokerage one and read for an investment account is the cash only; the mapping round trip and
  the two role menus; action words of each broker classified, unknown ones / splits / sweeps / corrections left out
  with the reason and listed by line; signs of buys, sales, income, fees, transfers and Flip signs; the file's cash
  figure winning over a rounded price; reinvestment pairing (Schwab, Vanguard) and an unpaired one as a buy;
  `brokerage_sep.csv` giving the same book as `brokerage_sep.ofx` (cash 4,819.70, VTI 20.1176 at 5,030.00, AAPL 3 at
  482.97, MSFT 3 at 900.00, realized 268.12), re-import (and the same rows in another order) all duplicates by id,
  the OFX after the CSV all duplicates; numbers beyond the bounds or unreadable as errors, never 0; the row, line and
  securities limits.
* Schedules: recurrence generation (31st and last day of the month, Feb 29 yearly, semi-monthly incl. a collapsed
  30th / last day, Nth and last weekday, every N weeks / days / months, once), weekend and US bank holiday moves (the
  fixture's paycheck dates), end by count and by date; amortization (386.66, interest rounding, final payment fix-up,
  payment given, zero rate, rates); the tester's scenario on 10/09/2026 (auto-entered rent, the exact due list, entering a
  paycheck at 2,050.00, skipping Netflix, the loan's principal / interest splits, Checking = 5,647.85, every transaction
  balanced and linked); status (overdue, due window, paid, upcoming, scheduled, paused, ended); postpone, entering early,
  amount changes on split and loan templates; validation, make recurring, delete with undo / redo, accounts in use and
  merged categories; forecasts and projected balances; migration of an older book; the fixture's schedules change no
  transaction or balance.
* Attachments: SHA-256 test vectors; stored and loaded byte-identical (binary data with NULs, the blob table's hash and
  size, a saved copy hashes the same); identical files stored once (stats: attached vs stored bytes); remove, rename,
  retype and replace undo and redo with the same ids and contents; deleting a transaction (and a bulk delete through a
  snapshot) keeps them for undo; file links, file:// URIs, broken links when the file is moved, web links; type and
  mime guesses; migration of an older book (tables added, transactions and balances unchanged, Find works); the
  fixture's receipts equal the files in data/receipts, Find "has attachment" / "none" and spec round trip, persistence
  across reopening; unused contents dropped on reopen.
* Online quotes: the JSON reader; parsing the saved real responses (Yahoo: AAPL a year, VTI with today's null bar,
  VOD.L in GBp, RY.TO in CAD, the VFIAX fund, an unknown symbol, a 429 body; Nasdaq: the after-hours close, ETF and fund
  classes, the wrong-class answer, history newest first); transport failures (refused, timed out, 429 with Retry-After,
  5xx); symbol mapping (suffixes, class shares, indices, `.US`); fetching with fallback (unknown at Yahoo -> Nasdaq with
  its history, rate limited -> Nasdaq and Yahoo skipped afterwards, offline fails fast with no further requests, stop);
  the base URL override; applying (back-fill from the day after the last price, the manual price kept and still manual,
  re-applying adds nothing, a year's fill de-duplicated, an online correction, typing over an online price, market value,
  undo to the start); a failed and an offline update (nothing written); settings and preferences (bonds / "other" off,
  pinned provider, latest only); migration of an older book (columns added, every price manual, net worth unchanged).
* Investments: fixed-point shares and prices (128-bit rounding), securities (offline names, validation, rename follows the
  holding account), the reference task (buys with commission, manual price, dividend, FIFO sale: cash 5,025.05, AAPL
  basis 752.47, realized 147.52 posted to Income:Capital Gains, market value and unrealized gain, balance sheet identity),
  edit and delete with recalculation (GnuCash's end state 10,295.05), FIFO across lots with commissions on both sides,
  a specific lot, overselling refused (also when an edit or delete would break a later sale), re-derived gains after an
  earlier purchase changes, split / reinvest / interest / fee / transfers / add and remove shares, the negative-cash
  warning, price history, undo/redo through snapshot commands, the investment register, migration of a pre-investment
  book, and the fixture brokerage (other balances unchanged); every test checks that the books balance.
* Transfers: one balanced transaction (checking -500.00, the card's amount owed -500.00, no budget activity, one undo
  removes it from both), checks in plain words (no investment accounts, no closed ones), the accounts offered, the
  amount owed (zero for a credit balance), where a card is paid from (its last payment's bank account, a later charge
  ignored, a closed source skipped), form defaults per register, and the summary sentence.

## Conventions for builders

* Colors, fonts and spacing come only from `Theme.h`. Add tokens there rather than literal colors in views.
* Use `theme::money()` and `theme::date()` for display. Money stays `tf::Money` (int64 cents) end to end.
* Use `theme::u8()` and `theme::s8()` for UTF-8 conversion between core strings and wxString. Keep source
  files ASCII: write `wxString(L"\x2022")`, not literal Unicode.
* Mutations go through `ctx_.run(tf::make...)`, which makes them undoable and refreshes the UI. Do
  not write to the ledger directly from views.
* Views redraw from `Reload()`. The shell calls `EnsureFresh()` whenever `ledger->revision()` changes.
* Screenshot determinism: no blinking or animation when `ctx_.screenshotMode` is set, use `ctx_.today`
  rather than the clock, and keep focus away from text fields unless the state is about entry.
