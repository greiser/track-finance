// The Transfer form: move money between two of your accounts in ONE entry (pay a credit card from
// checking, move savings, make a loan payment). Opened by the register toolbar's Transfer button,
// Edit > Transfer Between Accounts (Ctrl+Shift+M) and, as "Pay card" / "Make payment", by a card's
// or loan's register header.
//
// The form picks From and To among the open bank, cash, card, loan and property accounts
// (tf::transferAccounts), takes an amount, a date, a payee and an optional memo, says in a
// sentence what will happen, and saves one balanced transaction with tf::makeAddTransaction (a
// snapshot when the payee is new, as the register entry row does), so Ctrl+Z removes it from both
// registers in one step. Cancel and Esc write nothing.
#pragma once
#include <string>
#include <wx/window.h>

#include "AppContext.h"

namespace xferui {

// `current`: the register's account (its side is preselected; kNoId from elsewhere). Returns the
// new transaction's id, or kNoId when cancelled.
tf::Id Transfer(wxWindow* parent, AppContext& ctx, tf::Id current);
// Pays into a card or loan: To is `payee`, the amount is what it owes (blank when nothing is), From
// is where it was paid from last time (else the first bank account).
tf::Id Pay(wxWindow* parent, AppContext& ctx, tf::Id payee);

// Label of the header button for a card or loan: "Pay card" / "Make payment".
wxString PayLabel(const tf::Account& a);

// Screenshot states (--shot transfer / pay_card): the form filled in, shown modelessly over the
// dimmed app. Returns it (owned by the frame) or nullptr.
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);

}  // namespace xferui
