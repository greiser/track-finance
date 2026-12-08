Track Finance 1.0.0
===================

A personal finance tracker for Windows 10/11 (64-bit). Nothing to install:
unzip the folder anywhere and run track-finance.exe. Keep all the files in
this folder together; the app needs the .dll files next to it.

Your data
---------
On first launch the app creates an empty book named default.tfdb in
  %APPDATA%\TrackFinance
(that is C:\Users\<you>\AppData\Roaming\TrackFinance). AppData is a
hidden folder, so to open it, paste %APPDATA%\TrackFinance into the
File Explorer address bar (or press Win+R and paste it) and press Enter.
The default.tfdb-wal and default.tfdb-shm files next to it are normal
while the app is open.

To start over, close the app and delete the TrackFinance folder. To remove
the app, delete this folder and that one.

User guide
----------
Press F1 in the app (Help > User Guide), or open "User Guide\index.html"
in this folder with any web browser, for a
complete, illustrated guide to every screen, with keyboard shortcuts and
answers to common questions.

Things to try
-------------
1. Create accounts: "+ Add account" in the sidebar, or File > New Account
   (Ctrl+Shift+N). Rename, close, reopen or delete them by right-clicking an
   account under All Accounts. Accounts can hold an account number (shown
   as ••1234; the eye icon reveals it). Credit cards and loans take an APR,
   and cards a credit limit: the card's header then shows available credit,
   how much of the limit is used, and an estimate of the monthly interest.
   A Property account (house, car) takes its current value.
   Move money between accounts with Transfer (register toolbar, Edit >
   Transfer, Ctrl+Shift+M): one entry shows in both registers. A credit
   card's header has Pay card, which fills in the amount owed and the
   account you last paid it from. In the register you can also type an
   account name in Category ("Transfer : Credit Card").
2. Manage categories: Categories in the sidebar (Ctrl+Shift+C). Add, rename,
   move, merge, hide or delete income and expense categories; deleting one
   that is in use asks where its transactions should go. You can also type a
   new category name while entering a transaction to create it on the spot.
3. Investments: create an Investment account, then use Buy, Sell, Dividend,
   Update prices and More actions (reinvest, interest, fee, transfer cash,
   add/remove shares, split). Typing a new ticker in Buy adds the security.
   The account shows holdings with shares, price, market value, cost basis
   and gain/loss, plus its uninvested cash. Sells use first in, first out
   unless you pick a lot, and post the gain to Income > Capital Gains.
   F9 updates prices online (Yahoo Finance, no account needed). Right-click
   a holding > Lots to see tax lots and change which lots a sale used.
4. Dates: type a date, or click the calendar icon in any date box (or press
   Alt+Down) to pick one. In a date box, + and - move a day and T is today.
5. Import: File > Import (Ctrl+I) and choose samples\sample.qif (a year of
   checking, savings and card activity), samples\checking_sep.ofx, or a bank
   CSV such as samples\checking_sep.csv (columns are detected; the mapping
   is remembered per bank). Import works for any account: try
   samples\visa_sep.ofx into a credit card, or samples\brokerage_sep.ofx /
   brokerage_sep.qif into a new Investment account (buys, a sale,
   dividends and a reinvestment become holdings with cost basis). A
   brokerage CSV works too: samples\brokerage_sep.csv is a Fidelity-style
   activity export; into an Investment account its columns map to Action,
   Symbol, Shares, Price, Fees and Amount (Schwab, Vanguard and E*TRADE
   exports are recognised as well). Every
   step has Cancel (or Esc), which leaves the book unchanged; the review
   lists anything an import would change before you confirm.
6. Reconcile: select Checking, then Ctrl+R, and match it to the September
   statement in samples\statement_sep.txt.
7. Bills & income (Ctrl+7): recurring bills, paychecks and loans, with what
   is due and the projected balance. Right-click a transaction > Make
   recurring.
8. Find (Ctrl+Shift+F): search every account by text, amount, date,
   category and status; save searches to the sidebar.
9. Budgets: keep several named budgets (switcher at the top of the Budget
   view; Ctrl+Alt+B makes a new one from a copy or from past spending).
10. Reports (Ctrl+4): balance sheet, income statement, cash flow,
   transaction report, budget vs actual, portfolio, capital gains and more.
   Change the options and Save report to keep your version. Export (CSV,
   PDF, HTML) and Print are on every report; File > Print checks prints
   checks marked "Print" in the Num column.
11. Receipts: attach files to a transaction (drag a file onto it, or paste a
   screenshot); Ctrl+8 lists every attachment. The register's journal view
   (View menu) and Tools > General Journal (Ctrl+J) show every split.
12. A filled-in book: File > Open (Ctrl+O) and choose samples\sample-book.tfdb.
   Its dates run through 09/30/2026, and it includes a Brokerage account
   with five holdings, a budget, bills and receipts. If this folder is
   somewhere you can't save files (such as Program Files), the app offers
   to save a copy of the book, in Documents for example, and opens that.

Books you receive from someone else are checked when opened: anything
Track Finance did not create is refused, with an offer to open a cleaned
copy. Attachment links only open after asking, and program files never
open.

Deleting anything asks first (Enter deletes, Esc keeps it), and
Edit > Undo (Ctrl+Z) reverses almost everything.

License
-------
Track Finance is free software under the MIT License (LICENSE.txt). The
libraries it includes keep their own licenses: see THIRD-PARTY-NOTICES.txt,
or Help > About Track Finance.

Feedback
--------
Please report anything confusing, wrong or broken: what you did, what you
expected, and what happened. A screenshot helps.
