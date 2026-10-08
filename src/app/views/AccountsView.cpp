#include "views/AccountsView.h"

#include <wx/dcbuffer.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>

#include "Widgets.h"

using theme::colors;
using theme::Font;

struct AccountRow {
    tf::Id id;
    int depth;
    bool hasChildren;
    wxString name, type;
    tf::Money balance, reconciled;  // display sign
    tf::AccountType acctType;
};

class AccountTreeCanvas : public wxScrolled<wxWindow> {
public:
    AccountTreeCanvas(wxWindow* parent, AppContext& ctx) : wxScrolled<wxWindow>(parent, wxID_ANY), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        SetScrollRate(0, theme::kRowHeight);
        Bind(wxEVT_PAINT, &AccountTreeCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            auto& row = visible_[r];
            int arrowX = kCardX + 16 + row.depth * 20;
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            if (row.hasChildren && x >= arrowX - 4 && x <= arrowX + 16) {
                if (collapsed_.count(row.id)) collapsed_.erase(row.id); else collapsed_.insert(row.id);
                Rebuild();
            }
            sel_ = r;
            Refresh();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            auto& row = visible_[r];
            if (row.acctType == tf::AccountType::Asset || row.acctType == tf::AccountType::Liability) {
                if (!row.hasChildren && ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Register, row.id});
            }
        });
    }

    void Load() {
        all_.clear();
        auto own = ctx_.ledger->allBalances();
        auto tot = ctx_.ledger->rollUp(own);
        std::unordered_map<tf::Id, tf::Money> recOwn;
        {
            auto st = ctx_.ledger->db().prepare("SELECT account_id,SUM(amount) FROM splits WHERE state='y' GROUP BY account_id");
            while (st.step()) recOwn[st.i64(0)] = tf::Money(st.i64(1));
        }
        auto rec = ctx_.ledger->rollUp(recOwn);
        auto& accts = ctx_.ledger->accounts();
        for (auto& a : accts) {
            if (a.hidden) continue;
            int depth = 0;
            for (char ch : a.fullName) depth += (ch == ':');
            bool kids = false;
            for (auto& b : accts)
                if (b.parentId == a.id) { kids = true; break; }
            AccountRow r{a.id, depth, kids, theme::u8(a.name), tf::accountTypeName(a.type),
                         tf::displayBalance(a.type, tot[a.id]), tf::displayBalance(a.type, rec[a.id]), a.type};
            if (a.kind == tf::AccountKind::Bank) r.type = "Bank";
            else if (a.kind == tf::AccountKind::CreditCard) r.type = "Credit Card";
            else if (a.kind == tf::AccountKind::Cash) r.type = "Cash";
            all_.push_back(r);
        }
        Rebuild();
    }

private:
    static constexpr int kCardX = theme::kPadLarge;
    static constexpr int kTop = theme::kPadLarge;
    static constexpr int kHeadH = 36;

    void Rebuild() {
        visible_.clear();
        std::vector<std::pair<int, tf::Id>> stack;  // collapsed ancestors by depth
        int hideBelow = 1 << 30;
        for (auto& r : all_) {
            if (r.depth > hideBelow) continue;
            hideBelow = 1 << 30;
            visible_.push_back(r);
            if (collapsed_.count(r.id)) hideBelow = r.depth;
        }
        SetVirtualSize(-1, kTop + kHeadH + static_cast<int>(visible_.size()) * theme::kRowHeight + kTop);
        Refresh();
    }

    int RowAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        int r = (u.y - kTop - kHeadH) / theme::kRowHeight;
        if (u.y < kTop + kHeadH || r < 0 || r >= static_cast<int>(visible_.size())) return -1;
        return r;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        auto vs = GetVirtualSize();
        auto cs = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        int w = std::max(cs.x, 600) - 2 * kCardX;
        int h = kHeadH + static_cast<int>(visible_.size()) * theme::kRowHeight;
        wxRect card(kCardX, kTop, w, h);
        theme::fillRoundRect(dc, card.Inflate(0, 0), theme::kRadius + 2, c.surface, c.border);
        int colBal = card.GetRight() - 20;
        int colRec = colBal - 170;
        int colType = colRec - 260;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("ACCOUNT", card.x + 16, kTop + 11);
        dc.DrawText("TYPE", colType, kTop + 11);
        theme::drawTextRight(dc, "RECONCILED", colRec, kTop + 11);
        theme::drawTextRight(dc, "BALANCE", colBal, kTop + 11);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, kTop + kHeadH - 1, card.GetRight(), kTop + kHeadH - 1);
        (void)vs;
        for (size_t i = 0; i < visible_.size(); ++i) {
            auto& r = visible_[i];
            int y = kTop + kHeadH + static_cast<int>(i) * theme::kRowHeight;
            wxRect rr(card.x + 1, y, card.width - 2, theme::kRowHeight);
            bool root = r.depth == 0;
            if (static_cast<int>(i) == sel_) { dc.SetBrush(wxBrush(c.rowSelected)); dc.SetPen(*wxTRANSPARENT_PEN); dc.DrawRectangle(rr); }
            else if (static_cast<int>(i) == hover_) { dc.SetBrush(wxBrush(c.rowHover)); dc.SetPen(*wxTRANSPARENT_PEN); dc.DrawRectangle(rr); }
            else if (root) { dc.SetBrush(wxBrush(c.surfaceAlt)); dc.SetPen(*wxTRANSPARENT_PEN); dc.DrawRectangle(rr); }
            if (i > 0) {
                dc.SetPen(wxPen(root ? c.border : theme::blend(c.border, c.surface, 0.5)));
                dc.DrawLine(card.x + 1, y, card.GetRight() - 1, y);
            }
            int x = card.x + 16 + r.depth * 20;
            int ty = y + (theme::kRowHeight - 18) / 2;
            dc.SetFont(theme::font(Font::Body));
            if (r.hasChildren) {
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(collapsed_.count(r.id) ? wxString::FromUTF8("\xE2\x96\xB8") : wxString::FromUTF8("\xE2\x96\xBE"), x, ty);
            }
            dc.SetFont(theme::font(root ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, r.name, x + 18, ty, colType - x - 30);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            if (!root) dc.DrawText(r.type, colType, ty);
            dc.SetFont(theme::font(root ? Font::NumericBold : Font::Numeric));
            dc.SetTextForeground(r.reconciled.isZero() ? c.textFaint : c.textMuted);
            theme::drawTextRight(dc, theme::money(r.reconciled), colRec, ty);
            dc.SetTextForeground(r.balance.cents < 0 ? c.negative : c.text);
            theme::drawTextRight(dc, theme::money(r.balance), colBal, ty);
        }
    }

    AppContext& ctx_;
    std::vector<AccountRow> all_, visible_;
    std::set<tf::Id> collapsed_;
    int hover_ = -1, sel_ = -1;
};

AccountsView::AccountsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Accounts");
    auto* imp = new FlatButton(header_, "Import...", ButtonStyle::Secondary);
    imp->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Import}); };
    header_->Right()->Add(imp, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new AccountTreeCanvas(this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
}

void AccountsView::Reload() {
    canvas_->Load();
    auto own = ctx_.ledger->allBalances();
    tf::Money nw;
    for (auto& a : ctx_.ledger->accounts())
        if (a.type == tf::AccountType::Asset || a.type == tf::AccountType::Liability) nw += own[a.id];
    tf::Date last = ctx_.ledger->lastTransactionDate();
    header_->SetSubtitle("Net worth " + theme::money(nw, true) + (last.valid() ? wxString(L"  \x00B7  through ") + theme::date(last) : wxString()));
}
