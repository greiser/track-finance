#include "views/ReconcileView.h"

#include <wx/dcbuffer.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kRowH = 32;
constexpr int kSummaryH = 96;
}

class ReconcileSummary : public wxWindow {
public:
    ReconcileSummary(wxWindow* parent, ReconcileView* view) : wxWindow(parent, wxID_ANY), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH + theme::kPadLarge));
        Bind(wxEVT_PAINT, &ReconcileSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto* s = view_->Session();
        if (!s) return;
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = sz.x - theme::kPadLarge;
        wxRect card(left, theme::kPadLarge, right - left, kSummaryH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);
        struct Cell {
            wxString label;
            tf::Money v;
            wxString op;
        };
        Cell cells[] = {{"Opening (reconciled)", s->opening(), ""},
                        {"Deposits", s->checkedDeposits(), "+"},
                        {"Withdrawals", -s->checkedWithdrawals(), wxString(L"\x2212")},
                        {"Cleared balance", s->clearedBalance(), "="},
                        {"Statement balance", s->statementBalance(), ""}};
        int diffW = 260;
        int cw = (card.width - diffW) / 5;
        for (int i = 0; i < 5; ++i) {
            int x = card.x + 20 + i * cw;
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(cells[i].label, x, card.y + 24);
            dc.SetFont(theme::font(Font::Title));
            dc.SetTextForeground(c.text);
            dc.DrawText(theme::money(cells[i].v, true), x, card.y + 44);
            if (!cells[i].op.empty()) {
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, cells[i].op, x - 10, card.y + 44);
            }
        }
        tf::Money diff = s->difference();
        bool ok = diff.isZero();
        wxRect d(card.GetRight() - diffW + 8, card.y + 12, diffW - 20, kSummaryH - 24);
        theme::fillRoundRect(dc, d, 8, ok ? c.positiveSoft : c.warningSoft);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(ok ? c.positive : c.warning);
        dc.DrawText(ok ? wxString(L"BALANCED  \x2713") : wxString("DIFFERENCE"), d.x + 16, d.y + 12);
        dc.SetFont(theme::font(Font::Big));
        dc.DrawText(theme::money(diff, true), d.x + 16, d.y + 32);
    }
    ReconcileView* view_;
};

class ReconcileList : public wxScrolled<wxWindow> {
public:
    ReconcileList(wxWindow* parent, ReconcileView* view)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &ReconcileList::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) view_->Toggle(static_cast<size_t>(r));
        });
    }
    void Update() {
        auto* s = view_->Session();
        int n = s ? static_cast<int>(s->items().size()) : 0;
        SetVirtualSize(-1, 36 + n * kRowH + theme::kPadLarge);
        Refresh();
    }

private:
    int RowAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        auto* s = view_->Session();
        int r = (u.y - 36) / kRowH;
        if (!s || u.y < 36 || r >= static_cast<int>(s->items().size())) return -1;
        return r;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto* s = view_->Session();
        if (!s) return;
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = sz.x - theme::kPadLarge;
        auto& items = s->items();
        int n = static_cast<int>(items.size());
        wxRect card(left, 0, right - left, 36 + std::max(1, n) * kRowH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);
        int cChk = left + 16, cDate = left + 56, cNum = left + 170, cPayee = left + 250, cOut = right - 200, cIn = right - 20;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("DATE", cDate, 11);
        dc.DrawText("NUM", cNum, 11);
        dc.DrawText("PAYEE", cPayee, 11);
        theme::drawTextRight(dc, "WITHDRAWAL", cOut, 11);
        theme::drawTextRight(dc, "DEPOSIT", cIn, 11);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, 35, card.GetRight(), 35);
        if (n == 0) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Everything in this account is reconciled.", cDate, 36 + 7);
        }
        for (int i = 0; i < n; ++i) {
            auto& it = items[i];
            int y = 36 + i * kRowH;
            if (i == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowHover));
                dc.DrawRectangle(card.x + 1, y, card.width - 2, kRowH);
            }
            if (i > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.35)));
                dc.DrawLine(card.x + 1, y, card.GetRight() - 1, y);
            }
            int cy = y + kRowH / 2, ty = y + 7;
            wxRect box(cChk, cy - 8, 16, 16);
            if (it.checked) {
                theme::fillRoundRect(dc, box, 4, c.accent);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(*wxWHITE);
                auto cs = dc.GetTextExtent(wxString(L"\x2713"));
                dc.DrawText(wxString(L"\x2713"), box.x + (16 - cs.x) / 2, box.y + (16 - cs.y) / 2);
            } else {
                theme::fillRoundRect(dc, box, 4, c.surface, c.borderStrong);
            }
            wxColour fg = it.afterStatement ? c.textFaint : c.text;
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(it.afterStatement ? c.textFaint : c.textMuted);
            dc.DrawText(theme::date(it.date), cDate, ty);
            dc.DrawText(theme::u8(it.num), cNum, ty);
            dc.SetTextForeground(fg);
            theme::drawTextEllipsized(dc, theme::u8(it.payee), cPayee, ty, cOut - 140 - cPayee);
            dc.SetFont(theme::font(Font::Numeric));
            if (it.amount.cents < 0) theme::drawTextRight(dc, theme::money(-it.amount), cOut, ty);
            else {
                dc.SetTextForeground(it.afterStatement ? c.textFaint : c.positive);
                theme::drawTextRight(dc, theme::money(it.amount), cIn, ty);
            }
        }
    }
    ReconcileView* view_;
    int hover_ = -1;
};

ReconcileView::ReconcileView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Reconcile");
    auto mkLabel = [this](const wxString& t) {
        auto* l = new wxStaticText(header_, wxID_ANY, t);
        l->SetFont(theme::font(Font::Small));
        l->SetForegroundColour(theme::colors().textMuted);
        return l;
    };
    date_ = new wxTextCtrl(header_, wxID_ANY, "", wxDefaultPosition, wxSize(110, 30), wxTE_PROCESS_ENTER);
    balance_ = new wxTextCtrl(header_, wxID_ANY, "", wxDefaultPosition, wxSize(130, 30), wxTE_PROCESS_ENTER | wxTE_RIGHT);
    for (auto* t : {date_, balance_}) {
        t->SetFont(theme::font(Font::Body));
        t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { OnStatementEdited(); });
    }
    later_ = new FlatButton(header_, "Finish later", ButtonStyle::Secondary);
    later_->onClick = [this] { FinishLater(); };
    finish_ = new FlatButton(header_, "Finish reconcile", ButtonStyle::Primary);
    finish_->onClick = [this] { Finish(); };
    auto* r = header_->Right();
    r->Add(mkLabel("Statement date"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    r->Add(date_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 16);
    r->Add(mkLabel("Ending balance"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    r->Add(balance_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 16);
    r->Add(later_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    r->Add(finish_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    summary_ = new ReconcileSummary(this, this);
    s->Add(summary_, 0, wxEXPAND);
    list_ = new ReconcileList(this, this);
    s->Add(list_, 1, wxEXPAND | wxTOP, 16);
    SetSizer(s);
}

void ReconcileView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && (req.accountId != account_ || !session_)) {
        account_ = req.accountId;
        StartSession();
    }
}

void ReconcileView::Reload() {
    if (account_ != tf::kNoId) StartSession();
}

void ReconcileView::StartSession() {
    auto a = ctx_.ledger->account(account_);
    if (!a) return;
    header_->SetTitle("Reconcile " + theme::u8(a->name));
    tf::Date d = ctx_.screenshotMode ? ctx_.today : tf::Date::today();
    tf::Money bal = ctx_.ledger->reconciledBalance(account_, true);
    wxString source = "Enter the statement's ending balance";
    auto last = ctx_.ledger->lastReconciliation(account_);
    if (auto sug = tf::ReconcileSession::suggestedStatement(*ctx_.ledger, account_)) {
        if (!last || sug->first > last->first) {
            d = sug->first;
            bal = sug->second;
            source = "Prefilled from the imported bank statement";
        }
    }
    if (last) source += "  " + wxString::FromUTF8("\xE2\x80\xA2") + "  last reconciled " + theme::date(last->first);
    header_->SetSubtitle(source);
    session_ = std::make_unique<tf::ReconcileSession>(*ctx_.ledger, account_, d, bal);
    date_->ChangeValue(theme::date(d));
    balance_->ChangeValue(theme::money(bal));
    header_->Layout();
    UpdateSummary();
    list_->SetFocus();  // keep the caret out of the statement fields (deterministic shots)
}

void ReconcileView::OnStatementEdited() {
    if (!session_) return;
    auto d = tf::Date::parse(theme::s8(date_->GetValue()));
    auto b = tf::Money::parse(theme::s8(balance_->GetValue()));
    if (d && b) session_->setStatement(*d, *b);
    UpdateSummary();
}

void ReconcileView::UpdateSummary() {
    bool ok = session_ && session_->balanced();
    finish_->SetEnabledLook(ok);
    summary_->Refresh();
    list_->Update();
}

void ReconcileView::Toggle(size_t index) {
    if (!session_) return;
    session_->toggle(index);
    UpdateSummary();
}

void ReconcileView::Finish() {
    if (!session_ || !session_->balanced()) {
        if (ctx_.setStatus) ctx_.setStatus("Difference must be 0.00 to finish");
        wxBell();
        return;
    }
    auto* s = session_.get();
    int n = 0;
    for (auto& it : s->items()) n += it.checked;
    ctx_.run(tf::makeSnapshot("Reconcile", [s](tf::Ledger&) { s->finish(); }));
    if (ctx_.setStatus) ctx_.setStatus(wxString::Format("Reconciled %d transactions (Ctrl+Z to undo)", n));
    ctx_.navigate(NavRequest{ViewId::Register, account_});
}

void ReconcileView::FinishLater() {
    if (!session_) return;
    auto* s = session_.get();
    ctx_.run(tf::makeSnapshot("Save reconcile progress", [s](tf::Ledger&) { s->postpone(); }));
    ctx_.navigate(NavRequest{ViewId::Register, account_});
}

bool ReconcileView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "unbalanced" && session_ && !session_->items().empty()) {
        session_->toggle(0);
        UpdateSummary();
        return true;
    }
    return false;
}
