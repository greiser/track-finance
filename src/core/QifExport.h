// QIF export of the whole book (Quicken Interchange Format), written so that importing it into a
// new, empty book (QifImport.h) gives the same accounts, categories, transactions, splits,
// transfers and balances.
//
//   !Option:AutoSwitch / !Account list   every asset and liability account (Bank, Cash, CCard,
//                                        Oth A, Oth L), nested names as "Parent:Child"
//   !Type:Cat                            every income and expense category (I / E), with parents
//   per account: !Account + !Type:<t>    its transactions: D date, T amount, C cleared (* / X),
//                                        N num, P payee, M memo, L category or [transfer account],
//                                        or S / E / $ split lines
//
// A transaction is written once in full, in the register of the first asset / liability account it
// touches (in account order); every other asset / liability account it touches gets the usual
// mirror record (L[first account]) carrying that side's cleared state, which the importer pairs
// with the original instead of adding it twice. Opening balances are "[Own account]" (Quicken's
// convention); other equity accounts are written by full path ("Equity:Retained Earnings").
//
// Not in QIF: investment share quantities, prices and lots (holding accounts are exported as
// asset accounts with their money postings, so money balances still match), reconcile dates,
// budgets, schedules, saved reports and searches. A transaction that touches no asset or
// liability account cannot be written in a register and is counted in `skipped`.
#pragma once
#include <string>
#include <vector>

#include "Ledger.h"

namespace tf {

struct QifExportResult {
    std::string text;
    int accounts = 0;
    int categories = 0;
    int transactions = 0;   // written in full
    int mirrors = 0;        // transfer mirror records
    int skipped = 0;        // transactions with no asset / liability split
    int holdings = 0;       // investment holding accounts written as plain asset accounts
};

QifExportResult exportQif(const Ledger& l);

}  // namespace tf
