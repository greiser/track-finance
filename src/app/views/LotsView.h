// Lots of one holding (Investments > Lots..., L or the Lots button on the holdings screen, the
// holdings row's context menu).
//
// Summary band: the holding's market value, shares in open lots, cost basis and average cost,
// unrealized gain split short / long term, realized gain split short / long term.
// Toolbar: the other holdings of the account (one click switches), the account's lot method for
// new sales (FIFO, LIFO, highest cost, lowest cost, specific) and "Change lots..." for the
// selected sale.
// Lots table: every acquisition with shares bought and remaining, cost per share, cost basis
// (commission included), market value, unrealized gain and its holding period: short or long
// term and the date it turns long term (a bar shows how far along it is). Sold-out lots stay
// listed, dimmed, as "Closed".
// Sales table: every sale with the lots it used, each with shares, proceeds, basis, realized
// gain and term. Enter (or double-click, or "Change lots...") opens the reassign card for the
// sale: lots held on the sale date with the shares taken from each (typed, or one click "Use"
// on a lot, or a strategy: first in, last in, highest cost, lowest cost), a live preview of the
// cost basis and realized gain before -> after, and Save, which rewrites the sale's splits
// (one undoable change; Ctrl+Z restores the previous lots).
#pragma once
#include "Invest.h"
#include "ViewBase.h"

class LotsSummary;
class LotsTable;
class SalesTable;
class SegmentedControl;
class FlatButton;
class PickerBox;
class wxStaticText;

class LotsView : public ViewBase {
public:
    LotsView(wxWindow* parent, AppContext& ctx);
    void Reload() override;
    // accountId: a holding account (or an investment account: its largest holding). txnId: a
    // sale to select; state "reassign" opens its card.
    void Navigate(const NavRequest& req) override;
    bool ApplyState(const wxString& state) override;
    wxString Title() const override;
    tf::Id SelectedAccount() const override { return inv_; }
    tf::Id SelectedTransaction() const override;

    // The reassign card of a sale (modal). True when it saved.
    bool ReassignSale(tf::Id saleTxnId);
    void ReassignSelected();
    // Screenshot: the reassign card shown modelessly for the selected sale.
    wxWindow* ShowForShot(const wxString& which);

private:
    void SetHolding(tf::Id holding);
    void LayoutTables();
    void UpdateButtons();
    void ChangeMethod(int m);

    tf::Id inv_ = tf::kNoId;
    tf::Id holding_ = tf::kNoId;
    std::vector<tf::Id> holdingIds_;  // switcher order
    tf::HoldingLots lots_;
    LotsSummary* summary_ = nullptr;
    SegmentedControl* switcher_ = nullptr;
    wxWindow* switcherHost_ = nullptr;
    PickerBox* method_ = nullptr;
    FlatButton* change_ = nullptr;
    wxStaticText* lotsTitle_ = nullptr;
    wxStaticText* lotsNote_ = nullptr;
    wxStaticText* salesTitle_ = nullptr;
    wxStaticText* salesNote_ = nullptr;
    LotsTable* lotsTable_ = nullptr;
    SalesTable* salesTable_ = nullptr;
    bool filling_ = false;
};
