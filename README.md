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
  Budget.h           envelope math: assigned / activity / available with rollover, To Budget
  QifImport.h        multi-account QIF, transfers paired, splits, category creation
  OfxImport.h        OFX 1.x/2.x parse -> plan (Match / New / Duplicate by FITID) -> apply
  Reconcile.h        reconcile session (opening, cleared, difference, finish)
  Commands.h         undo/redo: fine-grained commands + whole-DB snapshot command
  Fixture.h          budget CSV import + reference fixture builder
  BalanceSheet.h     accounting identity as of a date (computed retained / current-year earnings)
  Spending.h         spending report model: payroll deductions vs out-of-pocket, budget vs actual, footed averages
  AccountOps.h       account management: create (opening balance vs Equity:Opening Balances), edit/move, close
                     (balance sweep) / reopen, delete (empty only), move transactions; plain-language validation
  CategoryOps.h      income/expense categories: create (parent, description, tax line, monthly budget, hidden),
                     rename / edit / move, merge, hide / unhide, delete with a mandatory replacement (splits and
                     budget amounts move), tax summary by form line
  TaxLines.h         US tax form lines a category maps to (W-2 boxes, 1040, Schedules 1/A/B/C/D/E, 2441)
  Invest.h           investments: securities (offline ticker names), manual price history, holding sub-accounts
                     with share quantities, buy / sell (FIFO or a chosen lot) / dividend / reinvest / interest / fee /
                     transfer / add and remove shares / split, lots replayed from history, market value, portfolio
  Find.h             find across all accounts: criteria (words, amount range, date presets, accounts, categories
                     split-level, status, kind, all/any), refine stages, in-memory index, saved searches, bulk changes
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
  InvestDialogs.*    investment transaction form (all actions, live summary and postings), update prices, security editor
  ViewBase.h         view contract (Reload / Navigate / ApplyState / Title)
  AppContext.h       what views get: ledger, command stack, navigate(), setStatus()
  Screenshot.*       --shot harness
  views/AccountsView.*   chart of accounts tree
  views/CategoriesView.* category list (Tools > Category List, Ctrl+Shift+C): tree, usage, actions panel
  views/HoldingsView.*   investment account: summary, holdings table (cash and total rows), investment transactions
  views/RegisterView.*   register + inline entry row
  views/BudgetView.*     envelope budget month
  views/ReportsView.*    charts (spending, income vs expense, net worth) via wxGraphicsContext
  views/ImportView.*     import flow (OFX preview/match, QIF)
  views/ReconcileView.*  reconcile screen
  views/FindView.*       Find across all accounts (Ctrl+Shift+F): criteria card, live totals, results register, saved searches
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
```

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
| `budget`            | September 2026 envelope budget                                 | `edit`, `yyyymm` |
| `reports_spending`  | spending by category: KPIs, donut, monthly stacks with budget markers, budget-vs-actual table, tie-out to total expenses | `spending_month`, `spending_3m`, `spending_12m`, `spending_all` |
| `reports_income`    | income vs expense by month                                     |                   |
| `reports_networth`  | net worth line                                                 |                   |
| `import`            | preview of `data/checking_sep.ofx` (16 matched, 1 new); `done` = Checking register right after the import | `empty`, `done` |
| `reconcile`         | Checking reconcile after the Sep OFX import (balanced, #1051 outstanding) | `unbalanced` |
| `account_new`       | New account dialog over Accounts, filled in: Joint Checking, bank, 2,500.00 as of 10/01/2026 |  |
| `account_edit`      | Edit account dialog for Savings mid-rename to "High-Yield Savings" |  |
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
| `holding_sell`      | After the reference buys, price and dividend (in memory): selling 5 AAPL at 180.00 on 10/07/2026, showing proceeds, FIFO cost basis 752.48 and realized gain +147.52 | |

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
| Delete an empty account | right-click, Delete account: **2 clicks** (no confirmation; Ctrl+Z restores it) | 3 | 2 (no undo) |

The new-account form opens with the name focused and "Bank account" selected; the opening balance is entered as the
user reads it (money held, or amount owed for cards and loans) and posted as a cleared transaction against
Equity:Opening Balances on the chosen date. Closed accounts disappear from the sidebar, registers and pickers but stay
listed (dimmed, CLOSED) on the Accounts screen, where they can be reopened. A closed account's register is
read-only (no entry row, no new or edited transactions) until it is reopened. The balance-transfer picker only
preselects an account of the same type; otherwise the user must choose. F2 opens Edit with the whole name selected,
so typing replaces it. Ctrl+Z / Ctrl+Y report what they undid or redid in the status bar.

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

Deleting an empty category needs no confirmation (Ctrl+Z restores it). Deleting a parent deletes its subcategories and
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
date or last year; Copy puts it on the clipboard as tab-separated text. Merging keeps the target's line (or takes the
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
Ctrl+Shift+B, Dividend Ctrl+Shift+D, Other Ctrl+T, Update Prices Ctrl+Shift+P); toolbar buttons; right-click on a
holding or transaction; and keys on the tables: B, S, D, P, Enter (open the holding / edit the transaction), Delete,
Insert. The form's action tabs switch with Left/Right. Typing an unknown symbol creates the security with the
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
category, memo, amount); C recategorizes the selection, Space marks it cleared / uncleared, Delete deletes it; Ctrl+A
selects all, Shift/Ctrl+click and Shift+arrows extend. Each is one undoable command, and the results, totals and
balances follow at once. **Refine** starts a new, empty set of criteria that narrows the current results ("Back to
previous" undoes it). **Save search** (Ctrl+Shift+S) names it; saved searches are listed under **Saved searches** in
the sidebar and in the Find menu, re-run on the current data when opened, and can be renamed or deleted (right-click in
the sidebar, or the Find menu); changing an open saved search offers Save changes / Save as new. Saved searches live in
the book (`saved_searches`; older books gain the table when opened). The engine keeps an in-memory index per ledger
revision: 10,000 transactions build in well under a second and filter in milliseconds.

| Sub-task (reference task) | Ours | Actual | GnuCash |
|---|---|---|---|
| Payee or memo contains "insurance", amount 10-200, 2026 to date, all accounts | Ctrl+Shift+F, type, Tab + Right Right Space (Category off), Tab B (Between), 10, Tab 200, Tab Tab Y (year to date): **7** | about 21 (no between: 4 conditions) | 23 (5 rows) |
| Save it as "Insurance 2026" | Ctrl+Shift+S, name, Enter: **2** | 2 | not possible |
| Reopen the saved search | one click in the sidebar: **1** | 4 | - |
| Refine the results (on or after 07/01) | Refine, click From, type the date: **3** | 4 (add a condition) | 7 (criteria not shown) |

## Tests

`tools\test.bat` runs these Catch2 suites (84 cases, 4476 assertions):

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
* Investments: fixed-point shares and prices (128-bit rounding), securities (offline names, validation, rename follows the
  holding account), the reference task (buys with commission, manual price, dividend, FIFO sale: cash 5,025.05, AAPL
  basis 752.47, realized 147.52 posted to Income:Capital Gains, market value and unrealized gain, balance sheet identity),
  edit and delete with recalculation (GnuCash's end state 10,295.05), FIFO across lots with commissions on both sides,
  a specific lot, overselling refused (also when an edit or delete would break a later sale), re-derived gains after an
  earlier purchase changes, split / reinvest / interest / fee / transfers / add and remove shares, the negative-cash
  warning, price history, undo/redo through snapshot commands, the investment register, migration of a pre-investment
  book, and the fixture brokerage (other balances unchanged); every test checks that the books balance.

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
