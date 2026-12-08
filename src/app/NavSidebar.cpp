#include "NavSidebar.h"

#include "Invest.h"

#include <wx/dcbuffer.h>

#include <algorithm>
#include <wx/menu.h>

#include "AccountDialogs.h"
#include "Find.h"
#include "Schedule.h"
#include "views/FindView.h"
#include "Theme.h"
#include "Widgets.h"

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
            if (h >= 0 && h < static_cast<int>(items_.size()) && !items_[h].tip.empty()) SetToolTip(items_[h].tip);
            else UnsetToolTip();
            Refresh();
        }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetPosition());
        if (h >= 0) Activate(h);
    });
    Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetPosition());
        ShowMenu(h, e.GetPosition());
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (focus_ < 0 || focus_ >= static_cast<int>(items_.size()) || !Interactive(focus_)) {
            auto ii = InteractiveItems();
            focus_ = ii.empty() ? -1 : ii.front();
        }
        Refresh();
        e.Skip();
    });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        auto ii = InteractiveItems();
        if (ii.empty()) { e.Skip(); return; }
        auto pos = std::find(ii.begin(), ii.end(), focus_);
        int k = static_cast<int>(pos - ii.begin());
        if (pos == ii.end()) k = -1;
        int n = static_cast<int>(ii.size());
        switch (e.GetKeyCode()) {
            case WXK_DOWN: focus_ = ii[std::min(n - 1, k + 1)]; Refresh(); return;
            case WXK_UP: focus_ = ii[std::max(0, k - 1)]; Refresh(); return;
            case WXK_HOME: focus_ = ii.front(); Refresh(); return;
            case WXK_END: focus_ = ii.back(); Refresh(); return;
            case WXK_RETURN:
            case WXK_NUMPAD_ENTER:
            case WXK_SPACE:
                if (focus_ >= 0) Activate(focus_);
                return;
            case WXK_WINDOWS_MENU:
                if (focus_ >= 0) ShowMenu(focus_, items_[focus_].rect.GetBottomLeft());
                return;
            case WXK_TAB:
                if (auto* next = GetNextSibling()) next->SetFocus();
                return;
            case WXK_DELETE:
            case WXK_NUMPAD_DELETE:
                if (focus_ >= 0 && items_[focus_].kind == Item::Account) acctui::DeleteAccount(this, ctx_, items_[focus_].accountId);
                else if (focus_ >= 0 && items_[focus_].kind == Item::Search) findui::DeleteSearch(ctx_, items_[focus_].accountId);
                return;
            default:
                if (e.GetKeyCode() == WXK_F10 && e.ShiftDown() && focus_ >= 0) {
                    ShowMenu(focus_, items_[focus_].rect.GetBottomLeft());
                    return;
                }
                e.Skip();
        }
    });

    auto* acc = new SimpleAccessible(this);
    acc->count = [this] { return static_cast<int>(InteractiveItems().size()); };
    auto itemOf = [this](int id) -> const Item* {
        auto ii = InteractiveItems();
        return id >= 1 && id <= static_cast<int>(ii.size()) ? &items_[ii[id - 1]] : nullptr;
    };
    acc->name = [this, itemOf](int id) {
        if (id == 0) return wxString("Navigation");
        const Item* it = itemOf(id);
        if (!it) return wxString();
        if (it->kind == Item::Account) return it->label + ", " + theme::money(it->balance);
        if (it->kind == Item::Search) return it->label + ", saved search";
        if (it->badge > 0) return it->label + wxString::Format(", %d due", it->badge);
        return it->label;
    };
    acc->role = [itemOf](int id) {
        if (id == 0) return wxROLE_SYSTEM_PANE;
        const Item* it = itemOf(id);
        return it && it->kind == Item::Action ? wxROLE_SYSTEM_PUSHBUTTON : wxROLE_SYSTEM_LINK;
    };
    acc->rect = [itemOf](int id) { const Item* it = itemOf(id); return it ? it->rect : wxRect(); };
    acc->action = [this](int id) {
        auto ii = InteractiveItems();
        if (id >= 1 && id <= static_cast<int>(ii.size())) Activate(ii[id - 1]);
    };
    acc->actionName = [itemOf](int id) {
        const Item* it = itemOf(id);
        return it && it->kind == Item::Action ? wxString("Press") : wxString("Open");
    };
    acc->focusedChild = [this] {
        auto ii = InteractiveItems();
        auto pos = std::find(ii.begin(), ii.end(), focus_);
        return pos == ii.end() ? 0 : static_cast<int>(pos - ii.begin()) + 1;
    };
    SetAccessible(acc);
}

bool NavSidebar::Interactive(int i) const {
    auto k = items_[i].kind;
    return k == Item::Nav || k == Item::Account || k == Item::Action || k == Item::Search;
}

std::vector<int> NavSidebar::InteractiveItems() const {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(items_.size()); ++i)
        if (Interactive(i)) out.push_back(i);
    return out;
}

void NavSidebar::Activate(int i) {
    if (i < 0 || i >= static_cast<int>(items_.size())) return;
    focus_ = i;
    auto it = items_[i];
    if (it.kind == Item::Action) {
        acctui::NewAccount(this, ctx_);
        return;
    }
    if (!onNavigate) return;
    NavRequest r;
    r.view = it.view;
    if (it.kind == Item::Search) r.searchId = it.accountId;
    else r.accountId = it.accountId;
    onNavigate(r);
}

void NavSidebar::ShowMenu(int i, const wxPoint& pt) {
    enum { kOpen = 1, kRename = 2, kDelete = 3, kNewSearch = 4, kAcct = 100 };
    if (i >= 0 && items_[i].kind == Item::Search) {
        tf::Id sid = items_[i].accountId;
        wxMenu m;
        m.Append(kOpen, "&Open search");
        m.Append(kRename, "&Rename...");
        m.Append(kDelete, "&Delete\tDel");
        m.AppendSeparator();
        m.Append(kNewSearch, "&New search");
        int choice = GetPopupMenuSelectionFromUser(m, pt);
        if (choice == kOpen) Activate(i);
        else if (choice == kRename) findui::RenameSearch(this, ctx_, sid);
        else if (choice == kDelete) findui::DeleteSearch(ctx_, sid);
        else if (choice == kNewSearch && onNavigate) onNavigate(NavRequest{ViewId::Find, tf::kNoId, "new"});
        return;
    }
    tf::Id id = (i >= 0 && items_[i].kind == Item::Account) ? items_[i].accountId : tf::kNoId;
    wxMenu m;
    if (id != tf::kNoId) {
        m.Append(kOpen, "&Open register");
        m.AppendSeparator();
    }
    acctui::AppendAccountItems(m, ctx_, id, kAcct);
    int choice = GetPopupMenuSelectionFromUser(m, pt);
    if (choice == kOpen) Activate(i);
    else acctui::HandleAccountItem(choice, this, ctx_, id, kAcct);
}

void NavSidebar::Reload() {
    items_.clear();
    // Each group (views, accounts, saved searches) lists alphabetically, ignoring case.
    auto appendSorted = [this](std::vector<Item>& group) {
        std::stable_sort(group.begin(), group.end(), [](const Item& a, const Item& b) { return a.label.CmpNoCase(b.label) < 0; });
        items_.insert(items_.end(), group.begin(), group.end());
    };
    std::vector<Item> nav;
    nav.push_back({Item::Nav, "Budget", wxString(theme::icon::Budget), ViewId::Budget});
    nav.push_back({Item::Nav, "Reports", wxString(theme::icon::Reports), ViewId::ReportsHome});
    nav.push_back({Item::Nav, "All Accounts", wxString(theme::icon::Accounts), ViewId::Accounts});
    nav.push_back({Item::Nav, "Categories", wxString(theme::icon::Categories), ViewId::Categories});
    {
        Item bills{Item::Nav, "Bills & income", wxString(theme::icon::Bills), ViewId::Schedules};
        bills.badge = tf::dueCount(*ctx_.ledger, ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today());
        nav.push_back(bills);
    }
    nav.push_back({Item::Nav, "Import", wxString(theme::icon::Import), ViewId::Import});
    nav.push_back({Item::Nav, "Find", wxString(theme::icon::Find), ViewId::Find});
    appendSorted(nav);
    items_.push_back({Item::Section, "ACCOUNTS"});
    auto bal = tf::valuedBalances(*ctx_.ledger);  // holdings at market value
    tf::Money total;
    int shownAccounts = 0;
    std::vector<Item> accts;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.hidden || a.placeholder) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        // empty generic groups (e.g. created by an import) are not destinations; an empty generic
        // leaf (a property just added) is
        if (a.kind == tf::AccountKind::Generic && ctx_.ledger->splitCount(a.id) == 0 && !ctx_.ledger->children(a.id).empty()) continue;
        if (a.parentId == tf::kNoId) continue;
        if (tf::isSecurityAccount(a)) continue;  // shown inside its investment account
        ++shownAccounts;
        Item it{Item::Account, theme::u8(a.name), {}, ViewId::Register, a.id};
        it.balance = bal[a.id];  // raw: liabilities show negative (owed), like a bank app
        if (tf::isInvestmentAccount(a))  // cash + market value of the holdings
            for (auto* ch : ctx_.ledger->children(a.id))
                if (tf::isSecurityAccount(*ch)) it.balance += bal[ch->id];
        total += it.balance;
        it.tip = acctui::DetailsTooltip(a, bal[a.id]);
        if (!it.tip.empty()) it.tip = theme::u8(a.name) + "\n" + it.tip;
        accts.push_back(it);
    }
    appendSorted(accts);
    if (shownAccounts == 0) items_.push_back({Item::Note, "No accounts yet"});
    Item t{Item::Total, "Net worth"};
    t.balance = total;
    items_.push_back(t);
    items_.push_back({Item::Action, "Add account", wxString(static_cast<wchar_t>(0xE710))});
    // Saved searches (Find across all accounts): one click re-runs them on the current data.
    auto searches = tf::savedSearches(*ctx_.ledger);
    if (!searches.empty()) {
        items_.push_back({Item::Section, "SAVED SEARCHES"});
        std::vector<Item> saved;
        for (auto& s : searches) saved.push_back({Item::Search, theme::u8(s.name), wxString(theme::icon::SavedSearch), ViewId::Find, s.id});
        appendSorted(saved);
    }
    if (focus_ >= static_cast<int>(items_.size())) focus_ = -1;
    Layout_();
    Refresh();
}

void NavSidebar::SetCurrent(ViewId v, tf::Id accountId, tf::Id searchId) {
    // every report screen (home, a report, the charts) lights up "Reports"
    if (v == ViewId::Reports || v == ViewId::Report) v = ViewId::ReportsHome;
    curView_ = v;
    curAccount_ = accountId;
    curSearch_ = searchId;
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
            case Item::Action: y += 2; it.rect = wxRect(8, y, w - 16, 32); y += 32; break;
            case Item::Note: it.rect = wxRect(8, y, w - 16, 28); y += 28; break;
            case Item::Search: it.rect = wxRect(8, y, w - 16, 32); y += 32; break;
        }
    }
}

int NavSidebar::HitTest(const wxPoint& p) const {
    for (size_t i = 0; i < items_.size(); ++i)
        if (Interactive(static_cast<int>(i)) && items_[i].rect.Contains(p)) return static_cast<int>(i);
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
        bool sel = (it.kind == Item::Nav && it.view == curView_ && curView_ != ViewId::Register &&
                    (curView_ != ViewId::Find || curSearch_ == tf::kNoId)) ||
                   (it.kind == Item::Search && curView_ == ViewId::Find && curSearch_ == it.accountId) ||
                   (it.kind == Item::Account && curAccount_ == it.accountId &&
                    (curView_ == ViewId::Register || curView_ == ViewId::Reconcile || curView_ == ViewId::Holdings));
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
                if (it.badge > 0) {
                    // bills due: a small count pill at the right edge
                    dc.SetFont(theme::font(theme::Font::SmallBold));
                    wxString n = wxString::Format("%d", it.badge);
                    auto ns = dc.GetTextExtent(n);
                    int bw = std::max(20, ns.x + 12), bh = 18;
                    wxRect b(it.rect.GetRight() - 10 - bw, it.rect.y + (it.rect.height - bh) / 2, bw, bh);
                    theme::fillRoundRect(dc, b, bh / 2, wxColour(0xE0, 0x4F, 0x4F));
                    dc.SetTextForeground(*wxWHITE);
                    dc.DrawText(n, b.x + (b.width - ns.x) / 2, b.y + (bh - ns.y) / 2);
                }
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
            case Item::Action: {
                bool lit = hov || (HasFocus() && theme::focusRings() && static_cast<int>(i) == focus_);
                dc.SetFont(theme::fontAt(theme::Font::Icon, 9));
                dc.SetTextForeground(lit ? c.sidebarText : c.sidebarMuted);
                auto gsz = dc.GetTextExtent(it.glyph);
                dc.DrawText(it.glyph, it.rect.x + 12 + (16 - gsz.x) / 2, it.rect.y + (it.rect.height - gsz.y) / 2);
                dc.SetFont(theme::font(theme::Font::Body));
                dc.DrawText(it.label, it.rect.x + 36, it.rect.y + 7);
                break;
            }
            case Item::Search: {
                dc.SetFont(theme::fontAt(theme::Font::Icon, 9));
                dc.SetTextForeground(sel ? *wxWHITE : c.sidebarMuted);
                auto gsz = dc.GetTextExtent(it.glyph);
                dc.DrawText(it.glyph, it.rect.x + 12 + (16 - gsz.x) / 2, it.rect.y + (it.rect.height - gsz.y) / 2);
                dc.SetFont(sel ? theme::font(theme::Font::BodyBold) : theme::font(theme::Font::Body));
                dc.SetTextForeground(sel ? *wxWHITE : c.sidebarText);
                theme::drawTextEllipsized(dc, it.label, it.rect.x + 36, it.rect.y + 7, it.rect.width - 46);
                break;
            }
            case Item::Note:
                dc.SetFont(theme::font(theme::Font::Small));
                dc.SetTextForeground(c.sidebarMuted);
                dc.DrawText(it.label, it.rect.x + 12, it.rect.y + 6);
                break;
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
    // keyboard focus ring
    if (HasFocus() && theme::focusRings() && focus_ >= 0 && focus_ < static_cast<int>(items_.size())) {
        wxRect r = items_[focus_].rect;
        theme::fillRoundRect(dc, r, theme::kRadius, wxTransparentColour, c.accent);
        // (fillRoundRect with a transparent fill draws just the outline)
    }
    // footer: file name
    dc.SetFont(theme::font(theme::Font::Small));
    dc.SetTextForeground(c.sidebarMuted);
    wxString file = theme::u8(ctx_.screenshotMode ? ctx_.shotSourcePath : ctx_.ledger->path());
    file = file.AfterLast('\\').AfterLast('/');
    theme::drawTextEllipsized(dc, file, 18, sz.y - 30, sz.x - 36);
}
