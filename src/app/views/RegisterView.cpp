#include "views/RegisterView.h"

#include <wx/dcbuffer.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include <algorithm>

#include "Widgets.h"
#include "views/RegisterEntry.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = theme::kPadLarge;
constexpr int kColHeadH = 34;

wxString lowerW(const wxString& s) { return s.Lower(); }
}  // namespace

void RegisterColumns::layout(int width) {
    left = kMargin;
    right = std::max(width - kMargin, left + 900);
    w[Date] = 100;
    w[Num] = 64;
    w[Out] = 112;
    w[In] = 112;
    w[Cleared] = 34;
    w[Balance] = 124;
    int fixed = w[Date] + w[Num] + w[Out] + w[In] + w[Cleared] + w[Balance];
    int flex = std::max(300, right - left - fixed);
    w[Payee] = flex * 32 / 100;
    w[Category] = flex * 34 / 100;
    w[Memo] = flex - w[Payee] - w[Category];
    int x0 = left;
    for (int i = 0; i < Count; ++i) {
        x[i] = x0;
        x0 += w[i];
    }
}

// ---------------------------------------------------------------- column header

class RegisterColumnHeader : public wxWindow {
public:
    RegisterColumnHeader(wxWindow* parent, RegisterView* view)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kColHeadH)), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kColHeadH));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            auto& cols = view_->Columns();
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            bool cc = view_->IsCreditCard();
            const wxString names[] = {"DATE", "NUM", "PAYEE", "CATEGORY", "MEMO", cc ? "CHARGE" : "PAYMENT",
                                      cc ? "PAYMENT" : "DEPOSIT", "C", "BALANCE"};
            int y = kColHeadH - 22;
            for (int i = 0; i < RegisterColumns::Count; ++i) {
                bool right = i == RegisterColumns::Out || i == RegisterColumns::In || i == RegisterColumns::Balance;
                if (i == RegisterColumns::Cleared) {
                    auto sz = dc.GetTextExtent(names[i]);
                    dc.DrawText(names[i], cols.x[i] + (cols.w[i] - sz.x) / 2, y);
                } else if (right) {
                    theme::drawTextRight(dc, names[i], cols.x[i] + cols.w[i] - 12, y);
                } else {
                    dc.DrawText(names[i], cols.x[i] + 10, y);
                }
            }
        });
    }

private:
    RegisterView* view_;
};

// The inline entry row lives in RegisterEntry.cpp.

// ---------------------------------------------------------------- grid

class RegisterGrid : public wxScrolled<wxWindow> {
public:
    RegisterGrid(wxWindow* parent, RegisterView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, theme::kRowHeight);
        Bind(wxEVT_PAINT, &RegisterGrid::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateVirtual(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            sel_ = r;
            auto& cols = view_->Columns();
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            if (x >= cols.x[RegisterColumns::Cleared] && x < cols.x[RegisterColumns::Cleared] + cols.w[RegisterColumns::Cleared])
                view_->ToggleCleared(rows_[r].txnId, rows_[r].splitId);
            Refresh();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) view_->BeginEdit(rows_[r].txnId);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(rows_.size());
            switch (e.GetKeyCode()) {
                case WXK_DOWN: sel_ = std::min(n - 1, sel_ + 1); EnsureVisible(sel_); Refresh(); break;
                case WXK_UP: sel_ = std::max(0, sel_ - 1); EnsureVisible(sel_); Refresh(); break;
                case WXK_RETURN: if (sel_ >= 0 && sel_ < n) view_->BeginEdit(rows_[sel_].txnId); break;
                case WXK_DELETE: if (sel_ >= 0 && sel_ < n) view_->DeleteTxn(rows_[sel_].txnId); break;
                default: e.Skip();
            }
        });
    }

    void SetRows(std::vector<tf::RegisterRow> rows, const wxString& filter) {
        all_ = std::move(rows);
        std::reverse(all_.begin(), all_.end());  // newest first
        ApplyFilter(filter);
    }

    void ApplyFilter(const wxString& filter) {
        rows_.clear();
        auto f = lowerW(filter);
        for (auto& r : all_) {
            if (!f.empty()) {
                wxString hay = lowerW(theme::u8(r.payee) + " " + theme::u8(r.memo) + " " + view_->CategoryLabel(r.counterId) + " " +
                                      theme::u8(r.num) + " " + theme::money(r.amount.abs()));
                if (!hay.Contains(f)) continue;
            }
            rows_.push_back(r);
        }
        sel_ = std::min(sel_, static_cast<int>(rows_.size()) - 1);
        UpdateVirtual();
        Refresh();
    }

    void ScrollTop() { Scroll(0, 0); }
    void ScrollBottom() { Scroll(0, static_cast<int>(rows_.size())); }

private:
    void UpdateVirtual() { SetVirtualSize(-1, static_cast<int>(rows_.size()) * theme::kRowHeight + 2 * theme::kPad); }

    void EnsureVisible(int r) {
        int first = GetViewStart().y;
        int visible = GetClientSize().y / theme::kRowHeight;
        if (r < first) Scroll(0, r);
        else if (r >= first + visible - 1) Scroll(0, r - visible + 2);
    }

    int RowAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        int r = (u.y - 4) / theme::kRowHeight;
        if (u.y < 4 || r < 0 || r >= static_cast<int>(rows_.size())) return -1;
        return r;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto& cols = view_->Columns();
        int total = static_cast<int>(rows_.size()) * theme::kRowHeight;
        wxRect card(cols.left, 4, cols.right - cols.left, std::max(total, theme::kRowHeight));
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        if (rows_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No transactions", card.x + 16, card.y + 7);
            return;
        }
        int first = std::max(0, GetViewStart().y - 1);
        int last = std::min(static_cast<int>(rows_.size()), first + GetClientSize().y / theme::kRowHeight + 3);
        for (int i = first; i < last; ++i) {
            auto& r = rows_[i];
            int y = 4 + i * theme::kRowHeight;
            wxRect rr(card.x + 1, y + (i == 0 ? 1 : 0), card.width - 2, theme::kRowHeight - (i == 0 ? 1 : 0));
            if (i == sel_ || i == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(i == sel_ ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(rr);
            }
            if (i > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.35)));
                dc.DrawLine(card.x + 1, y, card.GetRight(), y);
            }
            int ty = y + 7;
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::date(r.date), cols.x[RegisterColumns::Date] + 10, ty);
            theme::drawTextEllipsized(dc, theme::u8(r.num), cols.x[RegisterColumns::Num] + 10, ty, cols.w[RegisterColumns::Num] - 14);
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(r.payee), cols.x[RegisterColumns::Payee] + 10, ty, cols.w[RegisterColumns::Payee] - 18);
            wxString cat = r.splitCount > 2 ? wxString("Split (" + wxString::Format("%d", r.splitCount - 1) + ")")
                                            : view_->CategoryLabel(r.counterId);
            bool transfer = cat.StartsWith("Transfer");
            dc.SetTextForeground(r.splitCount > 2 || transfer ? c.accent : c.text);
            theme::drawTextEllipsized(dc, cat, cols.x[RegisterColumns::Category] + 10, ty, cols.w[RegisterColumns::Category] - 18);
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, theme::u8(r.memo), cols.x[RegisterColumns::Memo] + 10, ty, cols.w[RegisterColumns::Memo] - 18);
            dc.SetFont(theme::font(Font::Numeric));
            if (r.amount.cents < 0) {
                dc.SetTextForeground(c.text);
                theme::drawTextRight(dc, theme::money(-r.amount), cols.x[RegisterColumns::Out] + cols.w[RegisterColumns::Out] - 12, ty);
            } else {
                dc.SetTextForeground(c.positive);
                theme::drawTextRight(dc, theme::money(r.amount), cols.x[RegisterColumns::In] + cols.w[RegisterColumns::In] - 12, ty);
            }
            // cleared marker
            int cx = cols.x[RegisterColumns::Cleared] + cols.w[RegisterColumns::Cleared] / 2;
            int cy = y + theme::kRowHeight / 2;
            if (r.state == tf::ClearState::Reconciled) {
                theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.positive);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(*wxWHITE);
                auto sz = dc.GetTextExtent("R");
                dc.DrawText("R", cx - sz.x / 2, cy - sz.y / 2);
            } else if (r.state == tf::ClearState::Cleared) {
                theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.positiveSoft, c.positive);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.positive);
                auto sz = dc.GetTextExtent("C");
                dc.DrawText("C", cx - sz.x / 2, cy - sz.y / 2);
            } else {
                theme::fillRoundRect(dc, wxRect(cx - 7, cy - 7, 14, 14), 7, c.surface, c.borderStrong);
            }
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(r.balance.cents < 0 ? c.negative : c.text);
            theme::drawTextRight(dc, theme::money(r.balance), cols.x[RegisterColumns::Balance] + cols.w[RegisterColumns::Balance] - 12, ty);
        }
    }

    RegisterView* view_;
    AppContext& ctx_;
    std::vector<tf::RegisterRow> all_, rows_;
    int hover_ = -1, sel_ = -1;
};

// ---------------------------------------------------------------- view

RegisterView::RegisterView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Register");
    search_ = new wxTextCtrl(header_, wxID_ANY, "", wxDefaultPosition, wxSize(220, 30));
    search_->SetHint("Search");
    search_->SetFont(theme::font(Font::Body));
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { grid_->ApplyFilter(search_->GetValue()); });
    auto* rec = new FlatButton(header_, "Reconcile", ButtonStyle::Secondary);
    rec->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, account_}); };
    auto* add = new FlatButton(header_, "+ Add transaction", ButtonStyle::Primary);
    add->onClick = [this] { entry_->Clear(); entry_->FocusPayee(); };
    header_->Right()->Add(search_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    header_->Right()->Add(rec, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(add, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    colHeader_ = new RegisterColumnHeader(this, this);
    s->Add(colHeader_, 0, wxEXPAND | wxTOP, 8);
    entry_ = new RegisterEntryRow(this, this, ctx);
    s->Add(entry_, 0, wxEXPAND);
    grid_ = new RegisterGrid(this, this, ctx);
    s->Add(grid_, 1, wxEXPAND | wxTOP, 4);
    SetSizer(s);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        cols_.layout(e.GetSize().x);
        e.Skip();
        CallAfter([this] { OnSizeChanged(); });
    });
}

void RegisterView::OnSizeChanged() {
    cols_.layout(GetClientSize().x);
    colHeader_->Refresh();
    entry_->SendSizeEvent();
    entry_->Refresh();
    grid_->Refresh();
}

wxString RegisterView::Title() const {
    auto a = ctx_.ledger->account(account_);
    return a ? theme::u8(a->name) : wxString("Register");
}

bool RegisterView::IsCreditCard() const {
    auto a = ctx_.ledger->account(account_);
    return a && a->kind == tf::AccountKind::CreditCard;
}

wxString RegisterView::CategoryLabel(tf::Id id) const {
    auto a = ctx_.ledger->account(id);
    if (!a) return wxString();
    auto full = theme::u8(a->fullName);
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return "Transfer : " + theme::u8(a->name);
    if (a->type == tf::AccountType::Equity) return full;
    return full.AfterFirst(':');
}

tf::Id RegisterView::CategoryFromLabel(const wxString& s) const {
    auto it = categoryByLabel_.find(s.Lower().Trim().Trim(false));
    return it == categoryByLabel_.end() ? tf::kNoId : it->second;
}

void RegisterView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && req.accountId != account_) {
        account_ = req.accountId;
        search_->ChangeValue("");
        Reload();
        grid_->ScrollTop();
    }
}

void RegisterView::Reload() {
    categoryChoices_.clear();
    categoryByLabel_.clear();
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || a.id == account_ || a.parentId == tf::kNoId) continue;
        auto label = CategoryLabel(a.id);
        categoryChoices_.Add(label);
        categoryByLabel_[label.Lower()] = a.id;
    }
    if (account_ == tf::kNoId) return;
    cols_.layout(GetClientSize().x);
    grid_->SetRows(ctx_.ledger->registerRows(account_), search_->GetValue());
    entry_->Reset();
    UpdateHeader();
    colHeader_->Refresh();
}

void RegisterView::UpdateHeader() {
    auto a = ctx_.ledger->account(account_);
    if (!a) return;
    header_->SetTitle(theme::u8(a->name));
    tf::Money bal = ctx_.ledger->balance(account_);
    tf::Money cleared = ctx_.ledger->reconciledBalance(account_, true);
    tf::Money rec = ctx_.ledger->reconciledBalance(account_);
    wxString dot = wxString(L"  \x00B7  ");
    header_->SetSubtitle("Balance " + theme::money(bal, true) + dot + "Cleared " + theme::money(cleared, true) + dot + "Reconciled " +
                         theme::money(rec, true));
}

bool RegisterView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default" || state == "top") {
        grid_->ScrollTop();
        return true;
    }
    if (state == "bottom") {
        grid_->ScrollBottom();
        return true;
    }
    if (state == "entry") {
        entry_->Demo();
        return true;
    }
    return false;
}

void RegisterView::BeginEdit(tf::Id txnId) {
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    if (t->splits.size() > 2) {
        if (ctx_.setStatus) ctx_.setStatus("Split transactions open in the split editor (not yet implemented)");
        return;
    }
    entry_->Load(*t);
}

void RegisterView::DeleteTxn(tf::Id txnId) {
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    ctx_.run(tf::makeDeleteTransaction(*t));
    if (ctx_.setStatus) ctx_.setStatus("Deleted transaction (Ctrl+Z to undo)");
}

void RegisterView::ToggleCleared(tf::Id txnId, tf::Id splitId) {
    (void)txnId;
    auto rows = ctx_.ledger->registerRows(account_);
    for (auto& r : rows)
        if (r.splitId == splitId) {
            if (r.state == tf::ClearState::Reconciled) {
                if (ctx_.setStatus) ctx_.setStatus("Reconciled transactions are locked");
                return;
            }
            auto next = r.state == tf::ClearState::Cleared ? tf::ClearState::Uncleared : tf::ClearState::Cleared;
            ctx_.run(tf::makeSetClearState(splitId, r.state, next));
            return;
        }
}
