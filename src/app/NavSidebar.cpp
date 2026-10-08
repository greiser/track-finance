#include "NavSidebar.h"

#include <wx/dcbuffer.h>

#include "Theme.h"

using theme::colors;

NavSidebar::NavSidebar(wxWindow* parent, AppContext& ctx)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(theme::kSidebarWidth, -1), wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE),
      ctx_(ctx) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(colors().sidebarBg);
    SetMinSize(wxSize(theme::kSidebarWidth, -1));
    Bind(wxEVT_PAINT, &NavSidebar::OnPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Layout_(); Refresh(); e.Skip(); });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetPosition());
        if (h != hover_) {
            hover_ = h;
            SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
            Refresh();
        }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetPosition());
        if (h < 0 || !onNavigate) return;
        auto& it = items_[h];
        NavRequest r;
        r.view = it.view;
        r.accountId = it.accountId;
        onNavigate(r);
    });
}

void NavSidebar::Reload() {
    items_.clear();
    items_.push_back({Item::Nav, "Budget", wxString(theme::icon::Budget), ViewId::Budget});
    items_.push_back({Item::Nav, "Reports", wxString(theme::icon::Reports), ViewId::Reports});
    items_.push_back({Item::Nav, "All Accounts", wxString(theme::icon::Accounts), ViewId::Accounts});
    items_.push_back({Item::Nav, "Import", wxString(theme::icon::Import), ViewId::Import});
    items_.push_back({Item::Section, "ACCOUNTS"});
    auto bal = ctx_.ledger->allBalances();
    tf::Money total;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.hidden || a.placeholder) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        if (a.kind == tf::AccountKind::Generic && ctx_.ledger->splitCount(a.id) == 0) continue;
        Item it{Item::Account, theme::u8(a.name), {}, ViewId::Register, a.id};
        it.balance = bal[a.id];  // raw: liabilities show negative (owed), like a bank app
        total += it.balance;
        items_.push_back(it);
    }
    Item t{Item::Total, "Net worth"};
    t.balance = total;
    items_.push_back(t);
    Layout_();
    Refresh();
}

void NavSidebar::SetCurrent(ViewId v, tf::Id accountId) {
    curView_ = v;
    curAccount_ = accountId;
    Refresh();
}

void NavSidebar::Layout_() {
    int w = GetClientSize().x;
    int y = 64;  // below brand
    for (auto& it : items_) {
        switch (it.kind) {
            case Item::Nav: it.rect = wxRect(8, y, w - 16, 36); y += 38; break;
            case Item::Section: y += 14; it.rect = wxRect(16, y, w - 32, 24); y += 26; break;
            case Item::Account: it.rect = wxRect(8, y, w - 16, 32); y += 32; break;
            case Item::Total: y += 6; it.rect = wxRect(8, y, w - 16, 34); y += 34; break;
        }
    }
}

int NavSidebar::HitTest(const wxPoint& p) const {
    for (size_t i = 0; i < items_.size(); ++i)
        if ((items_[i].kind == Item::Nav || items_[i].kind == Item::Account) && items_[i].rect.Contains(p)) return static_cast<int>(i);
    return -1;
}

void NavSidebar::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(c.sidebarBg));
    dc.Clear();
    auto sz = GetClientSize();

    // brand
    theme::fillRoundRect(dc, wxRect(18, 20, 26, 26), 7, c.accent);
    dc.SetFont(theme::font(theme::Font::BodyBold));
    dc.SetTextForeground(*wxWHITE);
    auto tf = dc.GetTextExtent("tf");
    dc.DrawText("tf", 18 + (26 - tf.x) / 2, 20 + (26 - tf.y) / 2 - 1);
    dc.SetFont(wxFontInfo(12).FaceName("Segoe UI").Weight(wxFONTWEIGHT_SEMIBOLD));
    dc.SetTextForeground(c.sidebarText);
    dc.DrawText("Track Finance", 54, 22);

    for (size_t i = 0; i < items_.size(); ++i) {
        auto& it = items_[i];
        bool sel = (it.kind == Item::Nav && it.view == curView_ && curView_ != ViewId::Register) ||
                   (it.kind == Item::Account && curAccount_ == it.accountId &&
                    (curView_ == ViewId::Register || curView_ == ViewId::Reconcile));
        bool hov = static_cast<int>(i) == hover_;
        if (sel) theme::fillRoundRect(dc, it.rect, theme::kRadius, c.sidebarSelected);
        else if (hov) theme::fillRoundRect(dc, it.rect, theme::kRadius, c.sidebarHover);
        switch (it.kind) {
            case Item::Nav: {
                dc.SetFont(theme::font(theme::Font::Icon));
                dc.SetTextForeground(sel ? *wxWHITE : c.sidebarMuted);
                auto gsz = dc.GetTextExtent(it.glyph);
                dc.DrawText(it.glyph, it.rect.x + 12 + (16 - gsz.x) / 2, it.rect.y + (it.rect.height - gsz.y) / 2);
                dc.SetTextForeground(sel ? *wxWHITE : c.sidebarText);
                dc.SetFont(sel ? theme::font(theme::Font::BodyBold) : theme::font(theme::Font::Body));
                dc.DrawText(it.label, it.rect.x + 36, it.rect.y + 8);
                break;
            }
            case Item::Section:
                dc.SetFont(theme::font(theme::Font::SmallBold));
                dc.SetTextForeground(c.sidebarMuted);
                dc.DrawText(it.label, it.rect.x, it.rect.y + 4);
                break;
            case Item::Account: {
                dc.SetFont(theme::font(theme::Font::Body));
                dc.SetTextForeground(sel ? *wxWHITE : c.sidebarText);
                auto amt = theme::money(it.balance);
                int aw = dc.GetTextExtent(amt).x;
                theme::drawTextEllipsized(dc, it.label, it.rect.x + 12, it.rect.y + 7, it.rect.width - aw - 32);
                dc.SetTextForeground(it.balance.cents < 0 ? wxColour(0xF2, 0x9B, 0x9B) : (sel ? *wxWHITE : c.sidebarText));
                theme::drawTextRight(dc, amt, it.rect.GetRight() - 10, it.rect.y + 7);
                break;
            }
            case Item::Total: {
                dc.SetPen(wxPen(c.sidebarHover));
                dc.DrawLine(it.rect.x + 8, it.rect.y, it.rect.GetRight() - 8, it.rect.y);
                dc.SetFont(theme::font(theme::Font::BodyBold));
                dc.SetTextForeground(c.sidebarMuted);
                dc.DrawText(it.label, it.rect.x + 12, it.rect.y + 9);
                dc.SetTextForeground(c.sidebarText);
                theme::drawTextRight(dc, theme::money(it.balance), it.rect.GetRight() - 10, it.rect.y + 9);
                break;
            }
        }
    }
    // footer: file name
    dc.SetFont(theme::font(theme::Font::Small));
    dc.SetTextForeground(c.sidebarMuted);
    wxString file = theme::u8(ctx_.ledger->path());
    if (ctx_.screenshotMode) file = "sample.tfdb";
    file = file.AfterLast('\\').AfterLast('/');
    theme::drawTextEllipsized(dc, file, 18, sz.y - 30, sz.x - 36);
}
