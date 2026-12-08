<!-- Generated from index.html by tools/guide_md.py: edit the HTML, then run the script. -->

# Track Finance user guide

Everything the app does, screen by screen: accounts and the register, splits, reconciling, budgets, bills, investments, importing bank files and reports. Version 1.0.0 for Windows 10 and 11.

![The Checking register: account header with balances and a balance chart, toolbar, and transactions grouped by month.](img/register.webp)

*The register for a checking account. Screenshots throughout use the sample book, whose dates run to September 2026.*

1. **Unzip and run**: Run `track-finance.exe`. Nothing to install.
2. **Add an account**: **Add account** in the sidebar, or <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>N</kbd>.
3. **Bring in history**: Import a bank file with <kbd>Ctrl</kbd>+<kbd>I</kbd>, or type transactions.
4. **Set a budget**: Give each category a monthly amount on the Budget screen.
5. **Reconcile monthly**: Match the account to your statement with <kbd>Ctrl</kbd>+<kbd>R</kbd>.
6. **Undo anything**: <kbd>Ctrl</kbd>+<kbd>Z</kbd> reverses almost every change.

## Contents

- [Getting started](#start)
- [The main window](#window)
- [Accounts](#accounts)
- [The register](#register)
- [Split transactions](#splits)
- [Transfers and card payments](#transfers)
- [Reconciling](#reconcile)
- [Categories and taxes](#categories)
- [Budgets](#budgets)
- [Bills and income](#bills)
- [Find and saved searches](#find)
- [Receipts and attachments](#attachments)
- [Holdings and trades](#investments)
- [Prices](#prices)
- [Lots and capital gains](#lots)
- [Importing](#import)
- [Reports and dashboards](#reports)
- [Export and printing](#export)
- [Printing checks](#checks)
- [Keyboard shortcuts](#keys)
- [Questions and good to know](#faq)

<a id="start"></a>

## Getting started

*Unzip, run, and your book is saved as you work.*

### Installing

Unzip the folder anywhere and run `track-finance.exe`. Keep every file in the folder together: the app needs the `.dll` files next to it. To remove the app, delete the folder (and your data folder, below, if you want your books gone too).

### Books: where your data lives

Everything you enter is kept in a **book**, a single `.tfdb` file. On first launch the app creates `default.tfdb` in `%APPDATA%\TrackFinance`. AppData is hidden; to open it, paste `%APPDATA%\TrackFinance` into the File Explorer address bar and press Enter. The `-wal` and `-shm` files beside the book are normal while the app is open.

- **There is no Save command.** Every change is written to the book as you make it.
- **File › New Book** (<kbd>Ctrl</kbd>+<kbd>N</kbd>) creates an empty book; **File › Open Book** (<kbd>Ctrl</kbd>+<kbd>O</kbd>) opens another. If you pick an existing file for a new book and confirm the overwrite, that file is replaced with an empty book.
- The app always starts on `default.tfdb`. A book you opened with File › Open is not reopened next time. You can also open a book by double-clicking it, or start the app with `track-finance.exe --db "path\to\book.tfdb"`.
- To start over, close the app and delete the `%APPDATA%\TrackFinance` folder.

### Try the sample book

**File › Open Book** and choose `samples\sample-book.tfdb`: a year of checking, savings and card activity through 09/30/2026, a brokerage account with five holdings, a budget, bills and receipts. If the app's folder is somewhere you can't save (such as Program Files), it offers to **Save a copy…**, in Documents for example, and opens the copy. The original is not changed.

The `samples` folder also has files to practise importing and reconciling: `sample.qif`, `checking_sep.ofx`, `checking_sep.csv`, `visa_sep.ofx`, `brokerage_sep.ofx`/`.qif`/`.csv` and `statement_sep.txt`.

### Books you receive from someone else

A book is checked when it opens. One containing anything Track Finance did not create is refused with **Book not opened**, and you are offered **Open a cleaned copy…** with its accounts, transactions, budgets and attachments. A book holding values no real book has (an account numbered 0, amounts beyond 900 trillion) is refused with **Cannot open book**. Attachments in any book open only after asking, and programs or scripts never open. If such a book is set to update prices when it opens, the app asks once before contacting the price services.

If something unexpected goes wrong, the app shows **Something went wrong** with the reason and keeps running.

### Undo and redo

<kbd>Ctrl</kbd>+<kbd>Z</kbd> undoes and <kbd>Ctrl</kbd>+<kbd>Y</kbd> redoes; the Edit menu names the step, for example **Undo Rename Account**. The app keeps the last 200 steps for the current session. History is cleared when you open another book.

> **Deleting asks first.** Deleting a transaction, an account or category, a budget, a schedule, a saved search or report, or an attachment asks *Delete …?*: <kbd>Enter</kbd> deletes, <kbd>Esc</kbd> keeps it. Afterwards, <kbd>Ctrl</kbd>+<kbd>Z</kbd> still brings it back.

<a id="window"></a>

## The main window

*A sidebar to move around, a screen in the middle, messages at the bottom.*

- **Sidebar:** All Accounts, Bills & income (its red badge counts bills due), Budget, Categories, Find, Import and Reports. Under **ACCOUNTS** are your open accounts with balances, A to Z (saved searches are listed A to Z too); amounts owed show in pink. Hover a card to see its limit, available credit and an interest estimate. **Net worth** totals the listed accounts, and **Add account** creates one. **SAVED SEARCHES** appears once you save a search. The book's file name is at the bottom.
- Right-click an account in the sidebar to open its register, add, edit, close or delete accounts. In the sidebar, <kbd>↑</kbd><kbd>↓</kbd> move, <kbd>Enter</kbd> opens, <kbd>Del</kbd> deletes the account or saved search (after asking) and <kbd>Shift</kbd>+<kbd>F10</kbd> opens the menu.
- **Status bar:** what just happened, often with the key that undoes it, and the number of transactions in the book.
- **Help menu:** **User Guide** (<kbd>F1</kbd>) opens this guide in your web browser; **About Track Finance** shows the version, the MIT license and the libraries the app uses.
- **Screens by key:** <kbd>Ctrl</kbd>+<kbd>1</kbd> Budget, <kbd>2</kbd> Register, <kbd>3</kbd> Accounts, <kbd>4</kbd> Reports, <kbd>5</kbd> Import, <kbd>6</kbd> Categories, <kbd>7</kbd> Bills & income, <kbd>8</kbd> Attachments.
- The app opens on **All Accounts**, as does a book opened with File › Open; an empty book shows its add-account and import buttons there.

<a id="accounts"></a>

## Accounts

*Bank, cash, cards, loans, investments and property, all in one tree.*

![Accounts screen with assets, liabilities and net worth tiles, and the account tree with sparklines and balances.](img/accounts.webp)

*The Accounts screen (<kbd>Ctrl</kbd>+<kbd>3</kbd>).*

### The Accounts screen

- Tiles at the top: **Assets**, **Liabilities**, **Net worth** with its change this month, and **Net income** for the year. They are as of today; future-dated items are left out.
- The tree lists every account with a trend sparkline, this month's change, its share of the section, the reconciled date and the balance. Closed accounts stay listed, dimmed, with a **CLOSED** chip. Cards with a limit show what's available and turn amber above 30% used and red above 90%.
- The filter box (<kbd>Ctrl</kbd>+<kbd>F</kbd>) and the **All / Balance sheet / Income & expense** buttons narrow the list.
- <kbd>Enter</kbd> or double-click opens an account's register, <kbd>F2</kbd> edits, <kbd>Del</kbd> deletes, <kbd>←</kbd>/<kbd>→</kbd> fold groups, and typing letters jumps to a name.

### Adding an account

Click **Add account** in the sidebar, **+ New account** on the Accounts screen, or press <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>N</kbd>. Pick a type tile:

| Tile | For | Extra fields |
|---|---|---|
| Bank account | Checking, savings | Opening balance, account number |
| Cash | Wallet, petty cash | Opening balance |
| Investment | Brokerage, 401(k) | Opening cash, account number |
| Property | House, car | Current value |
| Credit card | A card you pay off | Amount owed, APR, credit limit |
| Loan | Mortgage, auto loan | Amount owed, APR |
| Category | Groceries, rent | An expense category (see [Categories](#categories)) |
| Income | Salary, interest | An income category |

![New account dialog with type tiles, name, opening balance and account number.](img/account_new.webp)

*New account.*

![Editing a credit card with APR and credit limit fields.](img/account_edit_credit.webp)

*A credit card takes an APR and a credit limit.*

- **Name** is required and must be unique among its siblings. It can't contain `: [ ] / |`.
- **Opening balance** (with an *as of* date, today by default) is recorded as a cleared “Opening Balance” transaction. For cards and loans, enter the amount owed as a positive number.
- **Account number** is optional. Imports use it to recognise the account, and elsewhere it shows masked as `••1234`; the eye button reveals it.
- **APR** (cards and loans) can carry a *since* date. **Credit limit** is for credit cards.
- **On budget** decides whether spending from this account counts in the monthly budget. It is on by default for bank, cash and card accounts.
- A summary line says exactly what will be created. After **Create account**, the new account's register opens.

### Credit cards and loans

A card with a limit or APR shows **Available credit**, **Utilization** (with a 30% guide mark) and **APR** with an estimated monthly interest (amount owed × APR ÷ 12) in its register header. Cards have a **Pay card** button and loans a **Make payment** button; see [Transfers](#transfers).

![Credit card register header showing available credit, utilization bar and APR with estimated interest.](img/credit_header.webp)

*A credit card's header.*

### Editing, closing and deleting

- **Edit** (<kbd>F2</kbd>) renames, moves the account under another parent and changes its details. History and reports are kept. The type is locked once transactions are posted.
- **Close** hides an account from the sidebar and pickers but keeps every transaction for reports. If it still has a balance, the dialog moves it to another account on a date you choose. A closed register is read-only.
- **Reopen** is immediate: right-click the account on the Accounts screen.
- **Delete** asks once, then removes an account with no transactions. If it has transactions, you choose between *Close it and keep its history* (recommended) and *Move all transactions, then delete*. An account that a bill or deposit schedule still uses can't be deleted until you change or delete the schedule.

![Close account dialog offering to move the remaining balance to another account.](img/account_close.webp)

*Closing an account that still has a balance.*

<a id="register"></a>

## The register

*One account's transactions, newest first, where you add, edit and clear them.*

### The header and toolbar

- The header shows the balance (red when negative), the **Cleared balance** with the count of uncleared items, the **Reconciled** date, this month's activity, and a chart of the daily balance that marks the lowest point.
- The toolbar has the status filter **All / Uncleared / Cleared / Reconciled**, a search box (<kbd>Ctrl</kbd>+<kbd>F</kbd>; it matches payee, memo, category, number, amount and date), the three view modes, **Show scheduled**, **Reconcile**, **Transfer** and **+ New transaction**. In a narrow window, Attach and Export move off the toolbar first; both are also on the File and Edit menus.
- Columns: Date, Num, Payee, Category, Memo, attachments, Payment, Deposit, cleared ✓, Balance. Credit cards read **Charge** and **Payment**.
- Transactions are grouped by month with totals. Click a month header to fold it.

### Entering a transaction

![The entry row with a payee typed and the payee suggestions popup showing last category, use count and recent amounts.](img/register_entry.webp)

*Typing a payee suggests its last category and amount, and shows what's left in the budget.*

In Basic mode the entry row sits above the list: Date, Num, Payee, Category, Memo, Payment, Deposit, then **Add**.

1. **Date** starts as today and is kept after each save, so a batch of entries keeps its date. See [date keys](#dates).
2. **Num** is optional. Type <kbd>+</kbd> for the next check number (one more than the highest in the account, or 1001 for the first), or `Print` to queue a check for [printing](#checks).
3. **Payee** suggests up to six past payees as you type, even from initials (“rcg”). Each suggestion shows its last category, how often you used it and its last amount. <kbd>Tab</kbd> or <kbd>Enter</kbd> fills the category, amount and (if it repeats) memo from the last time. <kbd>↓</kbd> in an empty box lists your most-used payees.
4. **Category** suggests categories with what's still available in this month's budget. Type a new name to create a category when you save (under Expenses, or Income for a deposit); `Parent:Child` creates it inside a parent. Type `Transfer : Savings` (or just `transfer savings`) to move money to another account instead. Text that starts with “Transfer” must name one of your open accounts: a mistyped name is refused rather than turned into a category.
5. **Payment** or **Deposit**, then <kbd>Enter</kbd> saves. <kbd>Esc</kbd> closes a popup; a second <kbd>Esc</kbd> clears the row.

Leaving Category empty uses the payee's last category, or *Uncategorized*. The strip under the row shows the category's budget for the month and the balance after this entry.

<a id="dates"></a>

### Typing dates

Type `9/30/2026`, `2026-09-30` or `20260930`; two-digit years below 70 mean the 2000s. In any date box, <kbd>T</kbd> is today, <kbd>+</kbd>/<kbd>-</kbd> move a day and <kbd>PgUp</kbd>/<kbd>PgDn</kbd> a month. <kbd>Alt</kbd>+<kbd>↓</kbd> (or the calendar icon) opens a calendar where arrows move by day or week, <kbd>PgUp</kbd>/<kbd>PgDn</kbd> by month, <kbd>Ctrl</kbd>+<kbd>PgUp</kbd>/<kbd>PgDn</kbd> by year, and <kbd>Enter</kbd> picks.

### Working with existing transactions

- **Edit:** double-click or press <kbd>Enter</kbd>. A simple transaction loads into the entry row (the button says **Save**); a split opens the split editor in place.
- **Clear:** click the ✓ circle or press <kbd>Space</kbd>. A faint ring is uncleared, an outlined check cleared, a filled green check reconciled. Reconciled transactions are locked, and nothing in a closed account can change.
- **Delete:** <kbd>Del</kbd> asks *Delete “payee”?*; <kbd>Enter</kbd> deletes and <kbd>Ctrl</kbd>+<kbd>Z</kbd> brings it back.
- **Right-click** for: Edit, Mark cleared, Delete, attachments (attach, paste, link, view), **Make recurring…**, and show or hide scheduled items.
- Drag a file onto a row to attach it. The paperclip column shows the count, or turns red if a linked file has gone missing.
- Changing account clears the search and status filter.

### Three ways to view a register

| Mode | Key | Shows |
|---|---|---|
| Basic ledger | <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>1</kbd> | One line per transaction. A split reads “Split · N categories”; click it (or <kbd>→</kbd>) to unfold its lines. |
| Auto-split | <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>2</kbd> | The selected transaction opens to show its lines. New transactions use the split editor. |
| Transaction journal | <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>3</kbd> | Every transaction with all its lines as debits and credits, this account's line in bold. |

The mode is remembered for each account. Switch with the three icons on the toolbar or the View menu.

<a id="splits"></a>

## Split transactions

*One payment, several categories: Groceries 100 and a fee 20 from Checking is two lines.*

![Auto-split register with a paycheck opened to show Salary and five deductions with their percentages.](img/register_autosplit.webp)

*Auto-split: the paycheck row is Checking's line, and the lines below are where the money came from and went.*

To enter a split, switch to Auto-split (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>2</kbd>) and click **+ New transaction**, or edit an existing split in any mode.

### How the lines read

- **Basic and Auto-split:** each line is a category (or another account) with its amount, as this account sees it. A payment from Checking of Groceries 100 and Bank Fees 20 is two lines, both under **Payment**. Checking's own line is not shown: it always takes the total (here 120.00, shown in the header), so the split is always balanced. The footer says *✓ Checking takes the total of the lines*.
- **Transaction journal:** every line is shown, Checking's included, with Payment as credit and Deposit as debit. Debits must equal credits; until they do the footer shows *Off by …*, and **Balance to…** puts the difference on an account you choose.
- Switching modes while the editor is open moves the typed amounts to the new reading.
- Once a side has two or more lines, each line shows its share of the total, for example 83.3% and 16.7%.

### Keys in the split editor

<kbd>Enter</kbd> saves, <kbd>Esc</kbd> cancels, <kbd>Ctrl</kbd>+<kbd>Ins</kbd> adds a line, <kbd>Ctrl</kbd>+<kbd>Del</kbd> removes the current one, and <kbd>Alt</kbd>+<kbd>↓</kbd> in an account box lists matching accounts. Account names complete as you type: `Groceries`, `Expenses:Groceries` and `Transfer : Savings` all work. A name that doesn't exist yet is marked *new category* and created when you save.

Typing a payee on a new split brings back all the lines of that payee's last split, ready to adjust.

![Transaction journal mode showing each transaction with all of its lines as debits and credits.](img/register_journal.webp)

*Transaction journal mode.*

<a id="transfers"></a>

## Transfers and card payments

*One entry that shows in both registers and moves both balances.*

![Transfer money dialog with From and To accounts, amount, date, payee and memo.](img/transfer.webp)

*Transfer (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>M</kbd>).*

![Pay card dialog with the amount owed filled in and the account last used to pay.](img/pay_card.webp)

*Pay card fills in what's owed.*

- Open it with the register's **Transfer** button or **Edit › Transfer Between Accounts**. Choose **From** and **To** (each shows its balance), the amount, date, and an optional payee and memo. A summary says which balance goes up and which goes down.
- Transfers work between open bank, cash, card, loan and property accounts. To move cash into or out of an investment account, use **Transfer cash in/out** on its Holdings screen.
- **Pay card** (cards) and **Make payment** (loans) open the same dialog with the amount owed filled in and the account you paid from last time.
- In the register you can also type `Transfer : Credit Card` as the category.

<a id="reconcile"></a>

## Reconciling

*Check the register against your statement, once a month.*

![Reconcile screen with statement date and ending balance, summary cards, and the list of transactions to tick.](img/reconcile.webp)

*Reconcile (<kbd>Ctrl</kbd>+<kbd>R</kbd>). Try it with Checking in the sample book and `samples\statement_sep.txt`.*

1. Open the account's register and press <kbd>Ctrl</kbd>+<kbd>R</kbd> (or **Reconcile**).
2. Enter the **Statement date** and **Ending balance**. If you imported a bank file, its closing date and balance are filled in; otherwise they start as today and the current cleared balance, so type the real figure from your statement.
3. Tick each item that appears on the statement (click or <kbd>Space</kbd>). Imported items already ticked show *On statement*; one marked *Bank has it* is in the bank file but unticked.
4. Watch the **Difference**. When it is off, the status line suggests which item to tick or untick. **Add … adjustment** records the difference as a transaction if you can't find it.
5. **Finish reconcile** (<kbd>Ctrl</kbd>+<kbd>Enter</kbd>) needs a difference of 0.00. Ticked items become reconciled and locked.

**Finish later** keeps your progress: ticked items become cleared. With either button, an item you leave unticked that is dated within the statement period becomes uncleared (it isn't on this statement), while items dated after the statement keep their state. The **Bank-to-book proof** at the bottom shows the statement balance less outstanding withdrawals, plus deposits in transit, against your register.

<a id="categories"></a>

## Categories and taxes

*Income and expense categories, with subcategories, budgets and tax lines.*

![Categories screen with the category tree, usage counts, and a detail panel with a 12-month spending chart.](img/categories.webp)

*Categories (<kbd>Ctrl</kbd>+<kbd>6</kbd>).*

- Filter with the search box (<kbd>Ctrl</kbd>+<kbd>F</kbd>) and the chips **All / Expenses / Income / Unused / Tax related**. **Show hidden** includes hidden ones.
- Select a category to see its transaction count, year-to-date total, this month's spending and budget, and a 12-month chart.
- <kbd>Ins</kbd> adds a category, <kbd>Shift</kbd>+<kbd>Ins</kbd> a subcategory of the selected one, <kbd>F2</kbd> edits or renames, <kbd>Ctrl</kbd>+<kbd>H</kbd> hides, <kbd>Ctrl</kbd>+<kbd>M</kbd> merges, <kbd>Del</kbd> deletes.
- **New category** (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>G</kbd>): name, Expense or Income, parent, a monthly budget (expenses), a description and a tax line.
- **Hide** keeps a category's history but leaves it out of pickers and the budget.
- **Merge** moves every transaction into another category of the same type and removes this one.
- **Delete** asks once, then removes an unused category. If it is in use, you choose where its transactions and budget amounts go, and <kbd>Ctrl</kbd>+<kbd>Z</kbd> puts everything back.
- A category's type (Expense or Income) is locked once it is used; merge it into one of the other type instead.

![New category dialog with name, type, parent, budget and tax line.](img/category_new.webp)

*New category.*

![Tax summary dialog totalling tax-related categories by form and line.](img/tax_summary.webp)

*Tax summary (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd>).*

### Tax summary

Give a category a tax line in its edit dialog, then **Tools › Tax Summary** totals the tax-related categories by form and line, for this year to date or all of last year. **Copy** puts the table on the clipboard for a spreadsheet, and **Map categories…** opens Categories showing just the tax-related ones.

<a id="budgets"></a>

## Budgets

*Give every dollar a job: unspent money carries into next month.*

![Budget screen with a month strip, category rows of carried in, budgeted, spent and available, and a To Budget panel.](img/budget.webp)

*The budget (<kbd>Ctrl</kbd>+<kbd>1</kbd>).*

- Each category row shows **Carried in** from last month, **Budgeted**, **Spent** and **Available**, with a bar of how much is used. Unspent money carries forward; overspending is taken from next month's To Budget.
- Click a Budgeted amount (or press <kbd>Enter</kbd>) to type. Sums like `100+40-15` work, and `+25` or `-25` adjusts the current amount. <kbd>Enter</kbd> or <kbd>Tab</kbd> saves and moves to the next category; <kbd>Esc</kbd> cancels.
- <kbd>PgUp</kbd>/<kbd>PgDn</kbd> change month and <kbd>Home</kbd> returns to this month.
- **To Budget** on the right is the money not yet assigned. *Every dollar has a job* means it's zero. The **Overspent** list has **Cover** buttons to move money from elsewhere.
- **Quick budget** fills every category at once: **Copy last month's budget** or **Average spent, last 3 months**. One <kbd>Ctrl</kbd>+<kbd>Z</kbd> undoes it.
- **Cash check** confirms the budget agrees with your on-budget account balances.

### Several budgets

A book can hold several named budgets, such as a lean plan and a normal one. They share transactions and categories but each has its own amounts. Switch with the name at the top left of the Budget screen or <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>1</kbd>…<kbd>9</kbd>.

- **New budget** (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>B</kbd>) covers 12 months from the month you pick. Start from a copy of another budget, from actual spending (average of 3, 6 or 12 months, or the same months last year), or blank, optionally scaled by a percentage.
- **Manage budgets** (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>M</kbd>) renames, duplicates, deletes and sets the **default** budget. The default is the one reports use, whichever budget is open.
- **Budget › Compare With** adds a column for another budget beside the open one.

![New budget dialog with name, year, start-from options and scale.](img/budget_new.webp)

*New budget.*

![Budget screen comparing two budgets side by side.](img/budget_compare.webp)

*Comparing two budgets.*

<a id="bills"></a>

## Bills and income

*Recurring bills, paychecks and loans, with what's due and your balance afterwards.*

![Bills and income screen listing schedules by status with amounts due, next dates and projected balances.](img/schedules.webp)

*Bills & income (<kbd>Ctrl</kbd>+<kbd>7</kbd>).*

- The header shows how many items are due or overdue, money out and in over the next 30 days, and each account's projected balance 30 days ahead.
- Schedules are listed as *Needs attention*, *Next 30 days*, *Later*, and *Paused and ended*. Filter with **All / Bills / Income / Transfers**.
- For the selected schedule: **Enter now** (<kbd>E</kbd>), **Skip** (<kbd>S</kbd>), **Edit…** (<kbd>Enter</kbd>), **Pause** (<kbd>P</kbd>) and **Delete**. Entered transactions stay even if you delete the schedule.

### Creating a schedule

**+ New schedule** (<kbd>Ins</kbd>), or right-click a transaction in a register › **Make recurring…**, which counts that transaction as the first payment.

- **What:** payee, name, type (Payment, Deposit or Transfer), amount (*Exactly* or *About* for bills that vary), account, category or a split, and memo.
- **When:** repeats once, daily, weekly, twice a month, monthly (by date or weekday, such as the last Friday) or yearly, every N periods; start and end (never, on a date, or after N times).
- **Weekends:** keep the date, or move to the business day before or after (US holidays count too).
- **When due:** *Remind me* or *Enter automatically*, a number of days ahead (3 by default).
- A preview lists the next dates as you go.

![Schedule editor with what and when sections and a preview of next dates.](img/schedule_edit.webp)

*Editing a schedule.*

![Bills and income due panel listing overdue and upcoming items with Enter, Skip and Postpone.](img/schedule_due.webp)

*Review due bills (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>R</kbd>).*

### Reviewing what's due

When a book opens, automatic schedules are entered, then (at most once a day) the **Since you last opened this book** panel lists what's overdue, due today and coming up. Adjust the date or amount on any row and choose **Enter**, **Skip** or **Postpone**. **Enter all** enters every row listed, including those coming up. Open the panel any time with <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>R</kbd>.

### Loans

**Tools › Loan Payments…** (or **Loan…** on Bills & income) sets up a loan from its amount, APR and term. It computes the monthly payment, splits each payment into principal and interest (with optional escrow), and can create the loan account with the amount owed. **Amortization…** shows the full table.

### Scheduled items in registers

Upcoming items for the next 30 days appear faded above a register's transactions, with the projected balance; <kbd>Enter</kbd> enters one early and <kbd>Del</kbd> skips it. Turn them on or off with **Show scheduled** or **View › Scheduled Transactions in Registers**.

<a id="find"></a>

## Find and saved searches

*Search every account at once, then act on the results.*

![Find screen with search criteria and a results table with totals of money in and out.](img/find_results.webp)

*Find (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>F</kbd>).*

- **Criteria:** words (in payee, memo, category or number), amount (equals, between, more or less than), date range, accounts, status, categories (with subcategories) and type (transfer, split, investment, with or without an attachment). Match all criteria or any.
- Results update as you type, with money in, money out and net. Click a column heading to sort.
- With results selected (<kbd>Shift</kbd>-click or <kbd>Ctrl</kbd>+<kbd>A</kbd> for several): <kbd>Enter</kbd> opens in the register, <kbd>F2</kbd> edits, <kbd>C</kbd> recategorizes, <kbd>Space</kbd> marks cleared, <kbd>Del</kbd> deletes (after asking), <kbd>Ctrl</kbd>+<kbd>E</kbd> exports.
- **Save search** (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>S</kbd>) adds it to the sidebar under **SAVED SEARCHES** and to the Find menu. Change a saved search, then **Save changes** or **Save as new…**.

<a id="attachments"></a>

## Receipts and attachments

*Keep receipts, invoices and statements with the transaction they belong to.*

- **Attach a file:** drag it onto a register row, or select the transaction and press <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>A</kbd>. Files up to 200 MB are stored inside the book.
- **Paste:** <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>V</kbd> attaches a copied file or a screenshot from the clipboard.
- **Link** instead of storing: **Edit › Link Document to Transaction…** takes a file path or web address. If a linked file moves, its paperclip turns red.
- The viewer shows images and PDFs with zoom and pages, and can open, save, replace, rename or remove an attachment. A PDF's small preview in lists and on hover appears once you have opened it in the viewer. Give each one a type: receipt, invoice, statement, warranty, tax or other.
- **All attachments** (<kbd>Ctrl</kbd>+<kbd>8</kbd>) lists every one with search and type filters. **Transactions without a receipt →** finds the ones still missing.
- For safety, Office documents, network paths and web links ask before opening, and programs or scripts never open. A file you save from a book with **Save as…** is marked as downloaded from the internet, so Windows checks it before it runs or opens it in Protected View.

![Attachment viewer showing a receipt image with its details.](img/attach.webp)

*The attachment viewer.*

![Attachments list of every attachment in the book.](img/attachments.webp)

*Every attachment (<kbd>Ctrl</kbd>+<kbd>8</kbd>).*

<a id="investments"></a>

## Holdings and trades

*Shares, prices, cost basis and gains for each investment account.*

![Holdings screen with cash, holdings value, unrealized and realized gain, a holdings table and the transaction history.](img/holdings.webp)

*An investment account opens on its holdings.*

- Create an **Investment** account, then open it from the sidebar. The header shows cash, the market value of holdings, unrealized gain and this year's realized gain and income.
- The holdings table lists shares, price (and its date), market value, cost basis, gain or loss and share of the account, then uninvested cash and the total.
- Below it is every investment transaction with its realized gain and the cash balance. <kbd>Enter</kbd> edits, <kbd>Del</kbd> deletes, <kbd>Ins</kbd> starts a buy.

### Recording trades and income

Use the toolbar buttons, the Investments menu, or single keys while the table has focus: <kbd>B</kbd> buy, <kbd>S</kbd> sell, <kbd>D</kbd> dividend, <kbd>P</kbd> enter prices, <kbd>U</kbd> update online, <kbd>H</kbd> price history, <kbd>L</kbd> lots.

| Action | Key | What it records |
|---|---|---|
| Buy | <kbd>Ctrl</kbd>+<kbd>B</kbd> | Shares and price; commission is added to the cost basis. A new ticker adds the security (known tickers fill in their name). |
| Sell | <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>B</kbd> | Shares and price; commission comes off the proceeds. The gain goes to Income › Capital Gains. |
| Dividend | <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>D</kbd> | Cash paid to the account, to Income › Dividends. |
| Reinvest | <kbd>Ctrl</kbd>+<kbd>T</kbd> | A dividend used to buy more shares. **Investments › Reinvest and Other Actions** opens the form here; its tabs reach every other action. |
| Interest, Fee | More actions | Cash to Income › Interest, or to Expenses › Investment Fees. |
| Transfer | More actions | Cash in from, or out to, another account. |
| Add / remove shares | More actions | Shares moved in or out with no cash, such as from another broker (with their cost basis). |
| Split | More actions | A stock split, such as 2 new shares for every 1 held. |

The form's summary shows the effect before you save: proceeds, cost basis, realized gain, and cash and shares before and after. If cash would go negative, it warns and the button reads **… anyway**.

![Buy form with security, shares, price, commission and a live summary.](img/holding_buy.webp)

*Buy.*

![Sell form with lot choice and realized gain in the summary.](img/holding_sell.webp)

*Sell, with the realized gain.*

<a id="prices"></a>

## Prices

*Update online with one key, or type prices yourself.*

- **Update online** (<kbd>F9</kbd>) fetches prices from Yahoo Finance, then Nasdaq. No account or key is needed. You can stop it, hide it while it runs, retry failures or undo the whole update. Prices you typed are never replaced.
- **Enter by hand** (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>P</kbd>): type new prices as of a date; empty ones stay as they are.
- **Price history** (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>H</kbd>) charts a security over 1 month to all time, with its 52-week range and your average cost. Add or change a price, or **Fill a year of history**.
- **Quote settings** (**Investments › Online Quote Settings…**): choose the source order, update when the book opens (remembered per computer: a book from someone else asks first), and set a quote symbol for each security. A price or date no market has is never stored. Use exchange suffixes such as `VOD.L` or `RY.TO`, and turn quotes off for a fund without a ticker.

![Update prices online panel with new prices, day change and effect on net worth.](img/quotes_update.webp)

*Updating prices (<kbd>F9</kbd>).*

![Price history chart for a security with a list of prices.](img/price_history.webp)

*Price history.*

<a id="lots"></a>

## Lots and capital gains

*Choose which shares a sale used, and see short- and long-term gains.*

![Lots screen for a holding listing each purchase lot and each sale with its realized gain.](img/lots.webp)

*Lots (<kbd>Ctrl</kbd>+<kbd>L</kbd>).*

- Each purchase is a lot: date, shares bought and remaining, cost, market value, unrealized gain, and holding period. Shares held more than a year are long term.
- **Lot method for new sales**, per account: first in first out (the default), last in first out, highest cost first, lowest cost first, or specific lots chosen at each sale. Past sales keep their lots.
- **Change lots of sale…** (<kbd>C</kbd>) reassigns a past sale's lots, filled by a method or by hand. Cash doesn't change; the realized gain is recalculated. <kbd>Ctrl</kbd>+<kbd>Z</kbd> restores the previous lots.
- The **Capital gains** report lists every sale by lot, short and long term.

<a id="import"></a>

## Importing

*Bank and brokerage files in, reviewed before anything changes.*

![Import review for a bank statement with new, matched and already imported transactions and the statement balance.](img/import.webp)

*Reviewing a bank statement before importing.*

Choose **File › Import Statement, CSV or QIF…** (<kbd>Ctrl</kbd>+<kbd>I</kbd>), or drop a file on the Import screen (<kbd>Ctrl</kbd>+<kbd>5</kbd>). OFX, QFX, QIF and CSV files are accepted, plus `.txt` files in any of those formats.

### Bank statements (OFX, QFX)

- The account is found by its number, or by the account you used last time for that file. You can change it.
- The review sorts every transaction into **New** (added as cleared; check the category), **Matched to register** (an uncleared entry with the same amount within 5 days, now marked cleared), **Already imported** (skipped) and **In register, not on statement** (for information).
- Payees are matched to your existing ones by their words, and new ones get the category that payee last used.
- Untick any row to leave it out this time. The **Import** button says exactly what will happen, such as *Import: add 1, clear 16*.

### CSV files

The columns are detected and the bank is often recognised (Chase, Bank of America, Capital One, American Express, Citi, Discover, Wells Fargo, Ally). On the mapping screen, check:

- The role of each column: date, payee, amount (or separate debit and credit columns), memo, category, check number, balance.
- Date and number formats, delimiter, encoding, lines to skip and the header row.
- **Flip signs** for files that show money out as positive.

Messages such as *All 21 rows read cleanly* confirm the mapping. The mapping is saved as a **profile**, so the next file with the same columns skips this step. Manage profiles in **File › CSV Import Profiles…**.

![CSV mapping screen with detected columns, date format and totals.](img/csv_map.webp)

*Mapping a CSV file's columns.*

![Brokerage import review listing buys, a sale, dividends and new securities.](img/import_brokerage.webp)

*A brokerage statement.*

### Brokerage files

Import OFX, investment QIF or brokerage CSV exports (Fidelity, Schwab, Vanguard, E\*TRADE) into an Investment account. Buys, sales, dividends and reinvestments become holdings with cost basis; securities are matched by ticker or CUSIP, and new ones are listed before they are created.

### QIF

A whole-book QIF (from another app) creates its accounts, categories and paired transfers. A single-account QIF is reviewed like a bank statement.

> **Nothing changes until you import.** **Cancel** or <kbd>Esc</kbd> at any step leaves the book as it was. After importing, **Undo import** or <kbd>Ctrl</kbd>+<kbd>Z</kbd> reverts all of it, and **Reconcile now** goes straight to reconciling.

<a id="reports"></a>

## Reports and dashboards

*Click any figure to see the transactions behind it.*

![Reports home with key figures and report tiles grouped by subject.](img/reports_home.webp)

*Reports home (<kbd>Ctrl</kbd>+<kbd>4</kbd>).*

| Report | Shows |
|---|---|
| Income statement | Income and expenses by category with subtotals; one total or each month or quarter; compare with the previous period or last year. |
| Cash flow | Money in and out of your accounts, by category and by account. |
| Budget vs actual | Budgeted, actual, difference and % used for the month and year to date. |
| Transaction report | Any transactions, filtered, grouped and subtotalled, with running totals and splits. **+ New custom report** starts here. |
| Balance sheet | What you own and owe on a date, investments at market value. |
| Account summary | Opening, change and closing balance of every account. |
| Average daily balance | Average, lowest and highest end-of-day balance per account. |
| Investment portfolio | Shares, price, value, cost and unrealized gain per holding. |
| Capital gains | Realized gains per sale and lot, short and long term. |
| Trial balance, General journal | Every account as a debit or credit; every transaction with all its splits. |
| Charts and dashboards | Income vs expense by month, expenses by category, net worth over time; Spending, Income vs Expense and Net Worth dashboards. |

### Changing a report

- **Hide/Show options** (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>O</kbd>) opens the panel: period (this month through last 12 months, all dates or custom), comparison, columns, budget, accounts, account levels, and rows with zero. The transaction report adds grouping, sorting, subtotals, running totals, splits, categories, payees, amounts and status.
- **Drill down:** click a figure, tile or chart bar (or press <kbd>Enter</kbd>) to list the transactions that add up to it, then **Open in register**.
- **Save report** (<kbd>Ctrl</kbd>+<kbd>S</kbd>) keeps your version under a name; <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>S</kbd> saves a copy. Saved reports appear on Reports home and at the end of the Reports menu, where they can be renamed, duplicated or deleted.
- **‹ All reports** (<kbd>Backspace</kbd>) returns to Reports home.

![Income statement report by month with the options panel.](img/report_pnl.webp)

*Income statement by month.*

![Spending dashboard with a donut of categories and monthly trend.](img/reports_spending.webp)

*Spending dashboard.*

### General journal

**Tools › General Journal** (<kbd>Ctrl</kbd>+<kbd>J</kbd>) lists every transaction with all its splits as debits and credits, for a period and the accounts you choose, with totals that must agree. <kbd>Enter</kbd> opens a transaction in its register.

<a id="export"></a>

## Export and printing

*Any list or report to CSV, PDF or a web page; the whole book to QIF.*

![Export dialog with CSV, PDF and web page for the current view, and QIF, transactions and account list for the whole book.](img/export.webp)

*Export (<kbd>Ctrl</kbd>+<kbd>E</kbd>).*

- **This view:** CSV for spreadsheets, PDF to share (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>P</kbd>), or a web page. Options: numbers as shown or raw, UTF-8 with BOM (for Excel), include split lines, and orientation and fit-to-width for PDF. **Copy to clipboard** pastes straight into a spreadsheet.
- **Whole book:** QIF to move to another app (investment holdings go as their money postings), every transaction to CSV, or the account list with balances.
- **Print** (<kbd>Ctrl</kbd>+<kbd>P</kbd>) shows a preview with printer, orientation, margins, fit to width, repeated headers and page numbers. **Save as PDF…** works without a printer.

<a id="checks"></a>

## Printing checks

*Type “Print” as the check number, then print them together.*

![Print checks dialog with the checks to print, first check number, style and a preview of the sheet.](img/check_print.webp)

*Print checks (<kbd>Ctrl</kbd>+<kbd>K</kbd>).*

1. Enter a payment with `Print` in the Num column. The register shows **Print checks (N)**.
2. Open **File › Print Checks**, tick the checks, and enter the number printed on the first blank check.
3. Choose the style (standard, 3 per page, or voucher with stubs) and how many checks are left on the first sheet. Payee addresses are remembered.
4. Use **Print alignment page…** and the Across/Down nudges (in inches) to line up with your stock. Print, or save as PDF.
5. Afterwards, say which check misprinted, if any. The rest get their numbers; misprinted ones stay marked Print.

<a id="keys"></a>

## Keyboard shortcuts

*The app can be used entirely from the keyboard. Menus list these too.*

### Anywhere

| Keys | Does |
|---|---|
| <kbd>Ctrl</kbd>+<kbd>1</kbd> … <kbd>7</kbd> | Budget, Register, Accounts, Reports, Import, Categories, Bills & income |
| <kbd>Ctrl</kbd>+<kbd>8</kbd> | All attachments |
| <kbd>F1</kbd> | This user guide |
| <kbd>Ctrl</kbd>+<kbd>Z</kbd> / <kbd>Ctrl</kbd>+<kbd>Y</kbd> | Undo / redo |
| <kbd>Ctrl</kbd>+<kbd>N</kbd> / <kbd>Ctrl</kbd>+<kbd>O</kbd> | New book / open book |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>N</kbd> | New account |
| <kbd>F2</kbd> | Edit the selected item |
| <kbd>Ctrl</kbd>+<kbd>I</kbd> | Import a file |
| <kbd>Ctrl</kbd>+<kbd>R</kbd> | Reconcile |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>M</kbd> | Transfer |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>F</kbd> | Find |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>R</kbd> | Review due bills |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>C</kbd> / <kbd>G</kbd> | Category list / new category |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd> | Tax summary |
| <kbd>Ctrl</kbd>+<kbd>J</kbd> | General journal |
| <kbd>Ctrl</kbd>+<kbd>E</kbd> / <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>P</kbd> | Export / export as PDF |
| <kbd>Ctrl</kbd>+<kbd>P</kbd> / <kbd>Ctrl</kbd>+<kbd>K</kbd> | Print / print checks |
| <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>B</kbd> / <kbd>M</kbd> | New budget / manage budgets |
| <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>1</kbd> … <kbd>9</kbd> | Open budget 1 to 9 |

### Register

| Keys | Does |
|---|---|
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>1</kbd> / <kbd>2</kbd> / <kbd>3</kbd> | Basic, Auto-split, Journal |
| <kbd>Enter</kbd> | Edit (or save, while editing) |
| <kbd>Space</kbd> | Cleared / uncleared |
| <kbd>Del</kbd> | Delete (asks first; <kbd>Ctrl</kbd>+<kbd>Z</kbd> undoes) |
| <kbd>Ctrl</kbd>+<kbd>F</kbd> | Search this register |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>A</kbd> / <kbd>V</kbd> | Attach a file / paste as attachment |
| <kbd>Ctrl</kbd>+<kbd>Ins</kbd> / <kbd>Ctrl</kbd>+<kbd>Del</kbd> | Split editor: add / remove a line |
| <kbd>Alt</kbd>+<kbd>↓</kbd> | Calendar, or the account list in a split |
| <kbd>T</kbd> <kbd>+</kbd> <kbd>-</kbd> | In a date: today, next day, previous day |
| <kbd>Esc</kbd> | Cancel the current entry |

### Investments

| Keys | Does |
|---|---|
| <kbd>Ctrl</kbd>+<kbd>B</kbd> / <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>B</kbd> | Buy / sell |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>D</kbd> | Dividend |
| <kbd>Ctrl</kbd>+<kbd>T</kbd> | Reinvest and other actions |
| <kbd>F9</kbd> | Update prices online |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>P</kbd> / <kbd>H</kbd> | Enter prices / price history |
| <kbd>Ctrl</kbd>+<kbd>L</kbd> | Lots |

### Reports

| Keys | Does |
|---|---|
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>O</kbd> | Show or hide options |
| <kbd>Ctrl</kbd>+<kbd>S</kbd> / <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>S</kbd> | Save report / save as |
| <kbd>Backspace</kbd> | Back to all reports |

<a id="faq"></a>

## Questions and good to know

*Answers to the questions asked most.*

### How do I split one payment across categories?

Switch the register to Auto-split (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>2</kbd>), click **+ New transaction**, and type one line per category with its amount under Payment. The account's own line fills in by itself. See [Split transactions](#splits).

### Why does my reconcile look balanced before I start?

Without an imported bank file, the ending balance starts as your current cleared balance. Type the ending balance from your statement first.

### I deleted something by mistake

Press <kbd>Ctrl</kbd>+<kbd>Z</kbd>. Undo covers the current session, back to the last 200 steps, until you open another book.

### How do I move my book to another computer?

Close the app and copy the `.tfdb` file (attachments you stored are inside it). Linked files stay where they were, so copy those too.

### What's remembered where?

Inside the book: register mode per account, showing scheduled items, budget comparison, check settings, payee addresses, page setup and CSV profiles. On this computer (`%APPDATA%\TrackFinance\settings.ini`): the last export and attachment folders and the UTF-8 with BOM choice. Window size and the open budget month are not remembered.

### Reporting a problem

Please send what you did, what you expected and what happened, with a screenshot if you can. If a book looks wrong, attaching the `.tfdb` file is the fastest way for us to see why.
