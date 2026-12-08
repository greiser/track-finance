# Track Finance

**Personal finance for Windows, on your own computer.** Track your bank accounts, cards, loans and investments,
budget every dollar, and see where your money goes. Your data stays in a single file on your PC. There's no account
to create and no cloud. The only thing the app ever sends is a request for stock prices.

![The register for a checking account](docs/user-guide/img/register.webp)

Version 1.0.0 · Windows 10 and 11 · [User guide](docs/user-guide/README.md)

## What it does

- **Accounts and registers.** Bank, cash, credit cards, loans, investments and property, all in one place. Type a
  payee and press Tab: the category and amount fill in from the last time.
- **Bank imports.** Bring in OFX, QFX, QIF and CSV files from your bank. Every transaction is matched against what you
  already entered, and you review it all before anything changes.
- **Reconciling.** Check an account against its statement in a few clicks.
- **Envelope budgeting.** Give every dollar a job, carry leftovers into next month, and keep more than one budget to
  compare plans.
- **Bills and income.** Recurring payments and paychecks, reminders when they're due, and loan payment schedules.
- **Investments.** Holdings, cost basis, lots, dividends, realized and unrealized gains, and price updates with one key.
- **Reports.** Spending, income statement, cash flow, net worth, budget vs actual, capital gains and more. Click any
  figure to see the transactions behind it.
- **Receipts.** Attach a photo or PDF to a transaction, or paste one straight from the clipboard.
- **Export and print.** Any list or report to CSV, PDF or a web page; the whole book to QIF; checks on standard check
  paper.
- **Undo everything.** Ctrl+Z reverses almost any change, even a whole import.

## A quick tour

### Budget

Assign your income to categories each month and see what's left. The panel on the right shows money not yet
budgeted, take-home pay after taxes, and a check that your accounts match your budget.

![The monthly budget](docs/user-guide/img/budget.webp)

### Importing a bank statement

Choose the file and review it. New transactions are added, ones you already typed are matched and marked cleared,
and duplicates are skipped. The button tells you exactly what will happen.

![Reviewing a bank statement before importing it](docs/user-guide/img/import.webp)

### Reports

Sixteen ready-made reports with live figures. Change any report's options and save it for next time.

![The reports home](docs/user-guide/img/reports_home.webp)

### Investments

See every holding with its price, value, cost basis and gain. Buy, sell, record dividends and update prices online.

![An investment account with its holdings](docs/user-guide/img/holdings.webp)

### Bills and income

See what's due, what's late and what's coming in the next 30 days, and how your balances will look after it all goes
through.

![Bills and income](docs/user-guide/img/schedules.webp)

## Getting started

1. **Run it.** Unzip the app folder anywhere and run `track-finance.exe`. There's nothing to install. Keep the `.dll`
   files next to the program.
2. **Add an account.** Click **Add account** in the sidebar, or press Ctrl+Shift+N.
3. **Bring in your history.** Import a file from your bank with Ctrl+I, or type transactions in the register.
4. **Set a budget.** Give each category a monthly amount on the Budget screen (Ctrl+1).
5. **Reconcile monthly.** Match each account to its statement with Ctrl+R.

Want to look around first? Open the sample book: **File > Open Book**, then `samples\sample-book.tfdb`. It holds a
year of made-up checking, savings, card and brokerage activity, with a budget, bills and receipts.

### Where your data lives

Everything goes into a **book**, a single `.tfdb` file. The first one is created for you at
`%APPDATA%\TrackFinance\default.tfdb`. Changes are saved as you make them, so there's no Save button. To back up, copy
the book file while the app is closed. Use **File > New Book** and **File > Open Book** to keep separate books.

### Moving from another app

Export your data from your current program as **QIF** and import it with Ctrl+I. A whole-book QIF brings over your
accounts, categories and transfers. Brokerage history can come in as OFX, investment QIF or a CSV export.

## Keyboard shortcuts

Everything can be done from the keyboard. Some of the most useful shortcuts:

| Keys | Does |
|---|---|
| Ctrl+1 … Ctrl+8 | Budget, Register, Accounts, Reports, Import, Categories, Bills & income, Attachments |
| Ctrl+Shift+N | New account |
| Ctrl+I | Import a bank file |
| Ctrl+R | Reconcile |
| Ctrl+Shift+F | Find across all accounts |
| F9 | Update stock prices |
| Ctrl+E / Ctrl+P | Export / Print |
| Ctrl+Z / Ctrl+Y | Undo / Redo |
| F1 | Open the user guide |

The [user guide](docs/user-guide/README.md) has the [full list](docs/user-guide/README.md#keys) and walks through every screen.

## Privacy

Your books never leave your computer. The app connects to the internet only to fetch investment prices: when you
press F9, or when a book opens if you turned that on. It asks Yahoo Finance or Nasdaq for the ticker symbols you hold
and needs no sign-in or key. A book you receive from
someone else is checked before it opens, and its attachments open only after you confirm.

## License

Track Finance is free software under the [MIT License](LICENSE). The libraries it includes keep their own licenses; see
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). **Help > About Track Finance** in the app shows the version and the
same information.

## Building from source

Track Finance is written in C++20 with wxWidgets and SQLite. It builds on Windows with Visual Studio (MSVC), CMake and
vcpkg:

```bat
tools\deps.bat      :: once: build the libraries with vcpkg
tools\build.bat     :: build everything into build\
tools\test.bat      :: build and run the tests
build\track-finance.exe
python tools\package.py   :: release folder and zip in out\
```

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) covers the source layout, the accounting model, the command line and the
tests.
