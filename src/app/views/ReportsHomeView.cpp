#include "views/ReportsHomeView.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "Budgets.h"
#include "Reports.h"
#include "Theme.h"
#include "Widgets.h"
#include "views/ReportDraw.h"
#include "views/ReportView.h"

using theme::colors;
using theme::Font;

namespace {

constexpr int kGutter = 24;
constexpr int kRowH = 52;
constexpr int kCardHead = 44;
constexpr int kSavedW = 376;
constexpr int kSavedRowH = 60;

struct HomeItem {
    enum Kind { Tile, Report, Legacy, Saved } kind = Report;
    int report = 0;
    wxString legacy;          // Reports view state for the existing charts
    tf::Id saved = tf::kNoId;
    wxString name, desc, figure, caption;
    int tone = 0;             // figure colour: 1 good, -1 bad
    int mini = 0;             // 0 none, 1 income/expense bars, 2 net worth line, 3 donut, 4 budget meter, 5 expense bars
    wchar_t glyph = 0;
    wxColour colour;
    wxRect rect;
};

struct GroupCard {
    wxString title;
    wxColour colour;
    std::vector<int> items;
    wxRect rect;
};

const wxFont& glyphFont(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) it = cache.emplace(pt, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

wchar_t glyphFor(tf::ReportKind k) {
    switch (k) {
        case tf::ReportKind::IncomeStatement: return 0xE8A5;     // document
        case tf::ReportKind::CashFlow: return 0xE8C7;            // card
        case tf::ReportKind::BudgetVsActual: return 0xEB05;      // pie
        case tf::ReportKind::Transactions: return 0xE8FD;        // list
        case tf::ReportKind::BalanceSheet: return 0xE825;        // bank
        case tf::ReportKind::AccountSummary: return 0xE7C3;      // page
        case tf::ReportKind::AverageBalance: return 0xE8EF;      // calculator
        case tf::ReportKind::Portfolio: return 0xE9D2;           // chart
        case tf::ReportKind::CapitalGains: return 0xE8C7;
        case tf::ReportKind::TrialBalance: return 0xE8EF;
        case tf::ReportKind::GeneralJournal: return 0xE8FD;
        case tf::ReportKind::IncomeExpenseChart: return 0xE9D2;
        case tf::ReportKind::ExpenseDonut: return 0xEB05;
        case tf::ReportKind::NetWorthChart: return 0xE9D2;
    }
    return 0xE8A5;
}

}  // namespace

class HomeCanvas : public wxScrolledCanvas {
public:
    HomeCanvas(wxWindow* parent, AppContext& ctx) : wxScrolledCanvas(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, 20);
        Bind(wxEVT_PAINT, &HomeCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            Relayout();
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitAt(e.GetPosition());
            SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
            if (h != hover_) {
                hover_ = h;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            hover_ = -1;
            Refresh();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int h = HitAt(e.GetPosition());
            if (h < 0) return;
            cur_ = h;
            if (items_[h].kind == HomeItem::Saved) {
                selSaved_ = items_[h].saved;
                SyncButtons();
                Refresh();
                return;  // one click selects; double-click or Open opens
            }
            Refresh();
            Activate(h);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int h = HitAt(e.GetPosition());
            if (h >= 0 && items_[h].kind == HomeItem::Saved) Activate(h);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (cur_ < 0 && !items_.empty()) cur_ = FirstReport();
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, &HomeCanvas::OnKey, this);
        auto add = [this](const wxString& label, ButtonStyle st) {
            auto* b = new FlatButton(this, label, st);
            return b;
        };
        open_ = add("Open", ButtonStyle::Primary);
        rename_ = add(L"Rename\x2026", ButtonStyle::Secondary);
        dup_ = add("Duplicate", ButtonStyle::Secondary);
        del_ = add("Delete", ButtonStyle::Danger);
        open_->SetAccessibleName("Open saved report (Enter)");
        rename_->SetAccessibleName("Rename saved report (F2)");
        dup_->SetAccessibleName("Duplicate saved report (Ctrl+D)");
        del_->SetAccessibleName("Delete saved report (Delete)");
        open_->onClick = [this] { OpenSaved(); };
        rename_->onClick = [this] {
            if (selSaved_ != tf::kNoId) reportui::RenameReport(wxGetTopLevelParent(this), ctx_, selSaved_);
        };
        dup_->onClick = [this] {
            if (selSaved_ == tf::kNoId) return;
            tf::Id made = reportui::DuplicateReport(ctx_, selSaved_);
            if (made != tf::kNoId) selSaved_ = made;
            Load();
        };
        del_->onClick = [this] { DeleteSaved(); };
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            if (id == 0) return wxString("Reports");
            auto& it = items_[id - 1];
            return it.name;
        };
        acc->description = [this](int id) {
            if (id == 0) return wxString("Standard and saved reports");
            auto& it = items_[id - 1];
            return it.desc + (it.figure.empty() ? wxString() : ". " + it.figure + " " + it.caption);
        };
        acc->role = [this](int id) {
            if (id == 0) return wxROLE_SYSTEM_LIST;
            return items_[id - 1].kind == HomeItem::Saved ? wxROLE_SYSTEM_LISTITEM : wxROLE_SYSTEM_LINK;
        };
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_FOCUSABLE | wxACC_STATE_SYSTEM_SELECTABLE;
            if (id - 1 == cur_) s |= wxACC_STATE_SYSTEM_FOCUSED;
            if (items_[id - 1].kind == HomeItem::Saved && items_[id - 1].saved == selSaved_) s |= wxACC_STATE_SYSTEM_SELECTED;
            return s;
        };
        acc->rect = [this](int id) {
            if (id <= 0) return wxRect();
            wxRect r = items_[id - 1].rect;
            r.y -= GetViewStart().y * 20;
            return r;
        };
        acc->action = [this](int id) {
            if (id > 0) {
                cur_ = id - 1;
                Activate(id - 1);
            }
        };
        acc->actionName = [](int) { return wxString("Open"); };
        acc->focusedChild = [this] { return cur_ + 1; };
        SetAccessible(acc);
    }

    void Load() {
        auto& L = *ctx_.ledger;
        tf::Date today = ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today();
        h_ = tf::reportHeadlines(L, today);
        items_.clear();
        groups_.clear();
        auto& c = colors();
        wxString ytd = theme::u8(tf::periodText(h_.from, h_.to));
        wxString monthName = theme::u8(tf::monthKeyLabel(h_.to.monthKey(), true));
        // ---- tiles ----
        auto tile = [&](tf::ReportKind k, const wxString& name, const wxString& figure, const wxString& caption, int tone, int mini) {
            HomeItem it;
            it.kind = HomeItem::Tile;
            it.report = static_cast<int>(k);
            it.name = name;
            it.desc = tf::reportKindName(k);
            it.figure = figure;
            it.caption = caption;
            it.tone = tone;
            it.mini = mini;
            items_.push_back(it);
        };
        double rate = h_.income.isZero() ? 0 : 100.0 * h_.net.toDouble() / h_.income.toDouble();
        tile(tf::ReportKind::IncomeStatement, "Net income, year to date", rdraw::signedMoney(h_.net),
             wxString::Format(L"%.1f%% of income saved \x00B7 income ", rate) + theme::money(h_.income),
             h_.net.cents >= 0 ? 1 : -1, 1);
        wxString top3;
        for (size_t i = 0; i < h_.topExpenses.size() && i < 3; ++i) top3 += (i ? ", " : "") + theme::u8(h_.topExpenses[i].first);
        tile(tf::ReportKind::ExpenseDonut, "Spending, year to date", theme::money(h_.expense), "most on " + top3, 0, 3);
        tf::Money nwChange = h_.netWorthByMonth.size() > 1 ? h_.netWorthByMonth.back() - h_.netWorthByMonth.front() : tf::Money();
        tile(tf::ReportKind::NetWorthChart, "Net worth", theme::money(h_.netWorth),
             rdraw::signedMoney(nwChange) + " since the end of " + theme::u8(tf::monthKeyLabel(h_.from.monthKey())).BeforeFirst(' '), 0, 2);
        double used = h_.budgetMonth.isZero() ? 0 : 100.0 * h_.actualMonth.toDouble() / h_.budgetMonth.toDouble();
        tile(tf::ReportKind::BudgetVsActual, "Budget, " + monthName, wxString::Format("%.1f%% used", used),
             theme::money(h_.actualMonth) + " of " + theme::money(h_.budgetMonth) + " budgeted", used > 100 ? -1 : 0, 4);
        // ---- groups ----
        auto figureFor = [&](tf::ReportKind k, HomeItem& it) {
            switch (k) {
                case tf::ReportKind::IncomeStatement:
                    it.figure = rdraw::signedMoney(h_.net);
                    it.caption = "net income";
                    it.tone = h_.net.cents >= 0 ? 1 : -1;
                    break;
                case tf::ReportKind::CashFlow:
                    it.figure = rdraw::signedMoney(h_.cashIn - h_.cashOut);
                    it.caption = "net, bank and cards";
                    it.tone = (h_.cashIn - h_.cashOut).cents >= 0 ? 1 : -1;
                    break;
                case tf::ReportKind::BudgetVsActual:
                    it.figure = theme::money(h_.budgetMonth - h_.actualMonth);
                    it.caption = "left in " + theme::u8(tf::monthKeyLabel(h_.to.monthKey())).BeforeFirst(' ');
                    it.tone = (h_.budgetMonth - h_.actualMonth).cents >= 0 ? 0 : -1;
                    break;
                case tf::ReportKind::Transactions:
                    it.figure = wxString::Format("%d", h_.transactions);
                    it.caption = "transactions";
                    break;
                case tf::ReportKind::BalanceSheet:
                    it.figure = theme::money(h_.netWorth);
                    it.caption = "net worth";
                    break;
                case tf::ReportKind::AccountSummary:
                    it.figure = theme::money(h_.assets);
                    it.caption = "assets";
                    break;
                case tf::ReportKind::AverageBalance: break;
                case tf::ReportKind::Portfolio:
                    it.figure = theme::money(h_.portfolioValue);
                    it.caption = rdraw::signedMoney(h_.unrealized) + " unrealized";
                    break;
                case tf::ReportKind::CapitalGains:
                    it.figure = rdraw::signedMoney(h_.realizedYtd);
                    it.caption = "realized";
                    it.tone = h_.realizedYtd.cents > 0 ? 1 : h_.realizedYtd.cents < 0 ? -1 : 0;
                    break;
                case tf::ReportKind::TrialBalance:
                    it.figure = wxString(L"\x2713 Balanced");
                    it.caption = "debits = credits";
                    it.tone = 1;
                    break;
                case tf::ReportKind::GeneralJournal:
                    it.figure = wxString::Format("%d", h_.transactions);
                    it.caption = "entries";
                    break;
                case tf::ReportKind::IncomeExpenseChart: it.mini = 1; break;
                case tf::ReportKind::ExpenseDonut: it.mini = 3; break;
                case tf::ReportKind::NetWorthChart: it.mini = 2; break;
            }
        };
        const wxColour groupCol[] = {c.chart[0], c.chart[1], c.chart[2], c.chart[7], c.chart[3]};
        int gi = 0;
        for (auto& g : tf::reportGroups()) {
            GroupCard card;
            card.title = g.name;
            card.colour = groupCol[gi % 5];
            for (auto k : g.kinds) {
                HomeItem it;
                it.kind = HomeItem::Report;
                it.report = static_cast<int>(k);
                it.name = tf::reportKindName(k);
                it.desc = tf::reportKindDescription(k);
                it.glyph = glyphFor(k);
                it.colour = card.colour;
                figureFor(k, it);
                card.items.push_back(static_cast<int>(items_.size()));
                items_.push_back(it);
            }
            if (std::string(g.name) == "Charts") {
                // the Reports dashboards, unchanged
                HomeItem sp;
                sp.kind = HomeItem::Legacy;
                sp.legacy = "spending";
                sp.name = "Spending dashboard";
                sp.desc = "Spending by category with budget, trend and monthly stacks";
                sp.glyph = 0xEB05;
                sp.colour = card.colour;
                sp.mini = 5;
                card.items.insert(card.items.begin(), static_cast<int>(items_.size()));
                items_.push_back(sp);
                HomeItem nw;
                nw.kind = HomeItem::Legacy;
                nw.legacy = "networth";
                nw.name = "Net worth dashboard";
                nw.desc = "Month-end balances per account with the roll-forward";
                nw.glyph = 0xE9D2;
                nw.colour = card.colour;
                nw.mini = 2;
                card.items.push_back(static_cast<int>(items_.size()));
                items_.push_back(nw);
            }
            groups_.push_back(card);
            ++gi;
        }
        // ---- saved ----
        saved_ = tf::savedReports(L);
        bool selFound = false;
        for (auto& s : saved_) {
            HomeItem it;
            it.kind = HomeItem::Saved;
            it.saved = s.id;
            it.name = theme::u8(s.name);
            it.desc = reportui::Describe(L, s.spec);
            it.glyph = glyphFor(s.spec.kind);
            items_.push_back(it);
            if (s.id == selSaved_) selFound = true;
        }
        if (!selFound) selSaved_ = saved_.empty() ? tf::kNoId : saved_.front().id;
        if (cur_ >= static_cast<int>(items_.size())) cur_ = static_cast<int>(items_.size()) - 1;
        Relayout();
        SyncButtons();
        Refresh();
    }

    tf::Id SelectedSaved() const { return selSaved_; }
    void SelectSaved(tf::Id id) {
        selSaved_ = id;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == HomeItem::Saved && items_[i].saved == id) cur_ = static_cast<int>(i);
        SyncButtons();
        Refresh();
    }
    int SavedCount() const { return static_cast<int>(saved_.size()); }

private:
    int FirstReport() const {
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == HomeItem::Report) return static_cast<int>(i);
        return 0;
    }

    void Relayout() {
        auto sz = GetClientSize();
        int W = std::max(900, sz.x) - 2 * kGutter;
        int y = 16;
        // tiles
        int nt = 0;
        for (auto& it : items_) nt += it.kind == HomeItem::Tile ? 1 : 0;
        int tw = nt ? (W - (nt - 1) * 14) / nt : 0, ti = 0;
        for (auto& it : items_)
            if (it.kind == HomeItem::Tile) {
                it.rect = wxRect(kGutter + ti * (tw + 14), y, tw, 116);
                ++ti;
            }
        y += 116 + 18;
        int top = y;
        int LW = W - kSavedW - 18;
        int colW = (LW - 18) / 2;
        // two columns of group cards: column A takes the first and last groups
        std::vector<std::vector<int>> cols(2);
        if (groups_.size() == 5) {
            cols[0] = {0, 4};
            cols[1] = {1, 2, 3};
        } else {
            for (size_t g = 0; g < groups_.size(); ++g) cols[g % 2].push_back(static_cast<int>(g));
        }
        int bottom = y;
        for (int ci = 0; ci < 2; ++ci) {
            int cy = top;
            int x = kGutter + ci * (colW + 18);
            for (int g : cols[ci]) {
                auto& card = groups_[g];
                int h = kCardHead + static_cast<int>(card.items.size()) * kRowH + 8;
                card.rect = wxRect(x, cy, colW, h);
                for (size_t k = 0; k < card.items.size(); ++k) items_[card.items[k]].rect = wxRect(x + 8, cy + kCardHead + static_cast<int>(k) * kRowH, colW - 16, kRowH);
                cy += h + 16;
            }
            bottom = std::max(bottom, cy);
        }
        // saved reports card
        int sx = kGutter + LW + 18;
        int rows = std::max(1, static_cast<int>(saved_.size()));
        int savedH = std::max(bottom - 16 - top, kCardHead + rows * kSavedRowH + 140);
        savedRect_ = wxRect(sx, top, kSavedW, savedH);
        int sy = top + kCardHead;
        for (auto& it : items_)
            if (it.kind == HomeItem::Saved) {
                it.rect = wxRect(sx + 8, sy, kSavedW - 16, kSavedRowH);
                sy += kSavedRowH;
            }
        savedListBottom_ = sy;
        int vh = std::max(bottom, savedRect_.GetBottom() + 16) + 8;
        SetVirtualSize(sz.x, vh);
        PlaceButtons();
    }

    void PlaceButtons() {
        // under the saved list: Open, Rename, Duplicate, Delete for the selected report
        int y = std::max(savedListBottom_ + 12, savedRect_.y + kCardHead + kSavedRowH + 12);
        int x = savedRect_.x + 16;
        wxPoint off = CalcScrolledPosition(wxPoint(0, 0));
        for (auto* b : {open_, rename_, dup_, del_}) {
            wxSize bs = b->GetBestSize();
            b->SetSize(x + off.x, y + off.y, bs.x, bs.y);
            x += bs.x + 6;
        }
        actionsY_ = y;
    }

    void SyncButtons() {
        bool on = selSaved_ != tf::kNoId;
        for (auto* b : {open_, rename_, dup_, del_}) {
            b->Show(on);
            b->SetEnabledLook(on);
        }
        PlaceButtons();
    }

    int HitAt(wxPoint p) const {
        wxPoint cp = CalcUnscrolledPosition(p);
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].rect.Contains(cp)) return static_cast<int>(i);
        return -1;
    }

    void Activate(int i) {
        if (i < 0 || i >= static_cast<int>(items_.size())) return;
        auto& it = items_[i];
        switch (it.kind) {
            case HomeItem::Tile:
            case HomeItem::Report: {
                NavRequest r{ViewId::Report};
                r.reportKind = it.report;
                ctx_.navigate(r);
                break;
            }
            case HomeItem::Legacy: ctx_.navigate(NavRequest{ViewId::Reports, tf::kNoId, it.legacy}); break;
            case HomeItem::Saved: {
                selSaved_ = it.saved;
                OpenSaved();
                break;
            }
        }
    }

    void OpenSaved() {
        if (selSaved_ == tf::kNoId) return;
        NavRequest r{ViewId::Report};
        r.reportId = selSaved_;
        ctx_.navigate(r);
    }

    void DeleteSaved() {
        if (selSaved_ == tf::kNoId) return;
        // the next one takes the selection
        tf::Id next = tf::kNoId;
        for (size_t i = 0; i < saved_.size(); ++i)
            if (saved_[i].id == selSaved_) next = i + 1 < saved_.size() ? saved_[i + 1].id : (i > 0 ? saved_[i - 1].id : tf::kNoId);
        if (!reportui::DeleteReport(ctx_, selSaved_)) return;
        selSaved_ = next;
        Load();
    }

    void OnKey(wxKeyEvent& e) {
        int n = static_cast<int>(items_.size());
        int k = e.GetKeyCode();
        if (n == 0) { e.Skip(); return; }
        auto move = [&](int i) {
            cur_ = std::clamp(i, 0, n - 1);
            if (items_[cur_].kind == HomeItem::Saved) {
                selSaved_ = items_[cur_].saved;
                SyncButtons();
            }
            // keep it in view
            wxRect r = items_[cur_].rect;
            int top = GetViewStart().y * 20, h = GetClientSize().y;
            if (r.y < top) Scroll(0, std::max(0, (r.y - 8) / 20));
            else if (r.GetBottom() > top + h) Scroll(0, (r.GetBottom() - h + 28) / 20);
            Refresh();
        };
        bool onSaved = cur_ >= 0 && items_[cur_].kind == HomeItem::Saved;
        switch (k) {
            case WXK_DOWN:
            case WXK_RIGHT: move(cur_ + 1); return;
            case WXK_UP:
            case WXK_LEFT: move(cur_ - 1); return;
            case WXK_HOME: move(0); return;
            case WXK_END: move(n - 1); return;
            case WXK_RETURN:
            case WXK_NUMPAD_ENTER:
            case WXK_SPACE: Activate(cur_); return;
            case WXK_F2:
                if (onSaved) reportui::RenameReport(wxGetTopLevelParent(this), ctx_, selSaved_);
                return;
            case WXK_DELETE:
                if (onSaved) DeleteSaved();
                return;
            default: break;
        }
        if (onSaved && e.ControlDown() && k == 'D') {
            dup_->Click();
            return;
        }
        e.Skip();
    }

    // ---------------------------------------------------------------- painting

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        gc->Translate(0, -GetViewStart().y * 20);
        rdraw::Tx tx{*gc};
        bool focus = HasFocus() && theme::focusRings();
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == HomeItem::Tile) DrawTile(*gc, items_[i], static_cast<int>(i) == hover_, focus && static_cast<int>(i) == cur_);
        for (auto& g : groups_) {
            rdraw::card(*gc, g.rect);
            gc->SetBrush(wxBrush(g.colour));
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->DrawRoundedRectangle(g.rect.x + 18, g.rect.y + 17, 4, 14, 2);
            tx.At(g.title, g.rect.x + 30, g.rect.y + 14, theme::font(Font::BodyBold), c.text);
            tx.Right(wxString::Format("%d", static_cast<int>(g.items.size())), g.rect.GetRight() - 18, g.rect.y + 16, theme::font(Font::Small), c.textFaint);
            for (size_t k = 0; k < g.items.size(); ++k) {
                int idx = g.items[k];
                DrawRow(*gc, items_[idx], idx == hover_, focus && idx == cur_, k + 1 < g.items.size());
            }
        }
        DrawSaved(*gc, focus);
    }

    void DrawTile(wxGraphicsContext& gc, const HomeItem& it, bool hover, bool focus) {
        auto& c = colors();
        rdraw::Tx tx{gc};
        rdraw::card(gc, it.rect, hover ? c.surface : wxNullColour);
        if (hover || focus) {
            gc.SetBrush(*wxTRANSPARENT_BRUSH);
            gc.SetPen(wxPen(focus ? c.accent : c.borderStrong, focus ? 2 : 1));
            gc.DrawRoundedRectangle(it.rect.x + 0.5, it.rect.y + 0.5, it.rect.width - 1, it.rect.height - 1, theme::kRadius + 2);
        }
        double x = it.rect.x + 20, y = it.rect.y + 16;
        tx.At(it.name, x, y, theme::font(Font::Small), c.textMuted);
        wxColour fc = it.tone > 0 ? c.positive : it.tone < 0 ? c.negative : c.text;
        tx.At(it.figure, x, y + 18, theme::fontOf(19, wxFONTWEIGHT_SEMIBOLD), fc);
        tx.Fit(it.caption, x, it.rect.GetBottom() - 28, it.rect.width - 40, theme::font(Font::Small), c.textMuted);
        // mini chart at the top right, clear of the figure
        gc.SetFont(theme::fontOf(19, wxFONTWEIGHT_SEMIBOLD), fc);
        double figRight = x + tx.W(it.figure) + 14;
        int mw = std::min(96, static_cast<int>(it.rect.GetRight() - 18 - figRight));
        wxRect mr(it.rect.GetRight() - 18 - mw, it.rect.y + 16, mw, 46);
        if (it.mini == 4) mr = wxRect(static_cast<int>(x), it.rect.y + 70, it.rect.width - 40, 10);
        if (mw < 30 && it.mini != 4) return;
        switch (it.mini) {
            case 1: rdraw::sparkBars(gc, mr, h_.incomeByMonth, h_.expenseByMonth, c.positive, c.chart[0]); break;
            case 2: rdraw::sparkLine(gc, mr, h_.netWorthByMonth, c.chart[0]); break;
            case 3: {
                std::vector<tf::Money> v;
                tf::Money other;
                for (size_t i = 0; i < h_.topExpenses.size(); ++i) {
                    if (i < 6) v.push_back(h_.topExpenses[i].second);
                    else other += h_.topExpenses[i].second;
                }
                if (!other.isZero()) v.push_back(other);
                rdraw::donut(gc, mr.GetRight() - 24, mr.y + mr.height / 2.0 + 2, 25, 9, v, -1);
                break;
            }
            case 4: {
                double used = h_.budgetMonth.isZero() ? 0 : h_.actualMonth.toDouble() / h_.budgetMonth.toDouble();
                wxRect bar(mr.x, mr.y, mr.width, 8);
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.SetBrush(wxBrush(theme::blend(c.chart[0], c.surface, 0.82)));
                gc.DrawRoundedRectangle(bar.x, bar.y, bar.width, bar.height, 4);
                gc.SetBrush(wxBrush(used > 1 ? c.negative : c.chart[0]));
                gc.DrawRoundedRectangle(bar.x, bar.y, std::max(8.0, bar.width * std::min(1.0, used)), bar.height, 4);
                break;
            }
            default: break;
        }
    }

    void DrawRow(wxGraphicsContext& gc, const HomeItem& it, bool hover, bool focus, bool rule) {
        auto& c = colors();
        rdraw::Tx tx{gc};
        const wxRect& r = it.rect;
        if (hover || focus) {
            gc.SetBrush(wxBrush(focus ? c.rowSelected : c.rowHover));
            gc.SetPen(focus ? wxPen(c.accent) : *wxTRANSPARENT_PEN);
            gc.DrawRoundedRectangle(r.x + 0.5, r.y + 2.5, r.width - 1, r.height - 5, theme::kRadius);
        } else if (rule) {
            gc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
            gc.StrokeLine(r.x + 52, r.GetBottom(), r.GetRight() - 10, r.GetBottom());
        }
        // icon
        wxRect ic(r.x + 10, r.y + (r.height - 32) / 2, 32, 32);
        gc.SetBrush(wxBrush(theme::blend(it.colour, c.surface, 0.86)));
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.DrawRoundedRectangle(ic.x, ic.y, ic.width, ic.height, 8);
        if (it.glyph) {
            wxString g(it.glyph);
            gc.SetFont(glyphFont(11), it.colour);
            double gw, gh;
            gc.GetTextExtent(g, &gw, &gh);
            gc.DrawText(g, ic.x + (ic.width - gw) / 2, ic.y + (ic.height - gh) / 2);
        }
        double x = r.x + 54;
        double figW = 0;
        // the figure or a small chart on the right
        double right = r.GetRight() - 12;
        if (it.mini) {
            wxRect mr(static_cast<int>(right - 84), r.y + 12, 84, r.height - 24);
            switch (it.mini) {
                case 1: rdraw::sparkBars(gc, mr, h_.incomeByMonth, h_.expenseByMonth, c.positive, c.chart[0]); break;
                case 2: rdraw::sparkLine(gc, mr, h_.netWorthByMonth, c.chart[0]); break;
                case 5: rdraw::sparkBars(gc, mr, h_.expenseByMonth, {}, c.chart[0], c.chart[0]); break;
                case 3: {
                    std::vector<tf::Money> v;
                    for (size_t i = 0; i < h_.topExpenses.size() && i < 7; ++i) v.push_back(h_.topExpenses[i].second);
                    rdraw::donut(gc, mr.GetRight() - 14, mr.y + mr.height / 2.0, 14, 6, v, -1);
                    break;
                }
            }
            figW = 96;
        } else if (!it.figure.empty()) {
            wxColour fc = it.tone > 0 ? c.positive : it.tone < 0 ? c.negative : c.text;
            tx.Right(it.figure, right, r.y + 8, theme::font(Font::NumericBold), fc);
            tx.Right(it.caption, right, r.y + 27, theme::font(Font::Small), c.textMuted);
            gc.SetFont(theme::font(Font::NumericBold), c.text);
            figW = std::max(tx.W(it.figure), 0.0);
            gc.SetFont(theme::font(Font::Small), c.text);
            figW = std::max(figW, tx.W(it.caption)) + 14;
        }
        double avail = r.GetRight() - figW - 12 - x;
        tx.Fit(it.name, x, r.y + 8, avail, theme::font(Font::BodyBold), hover || focus ? c.accent : c.text);
        tx.Fit(it.desc, x, r.y + 27, avail, theme::font(Font::Small), c.textMuted);
    }

    void DrawSaved(wxGraphicsContext& gc, bool focus) {
        auto& c = colors();
        rdraw::Tx tx{gc};
        rdraw::card(gc, savedRect_);
        gc.SetBrush(wxBrush(c.accent));
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.DrawRoundedRectangle(savedRect_.x + 18, savedRect_.y + 17, 4, 14, 2);
        tx.At("Saved reports", savedRect_.x + 30, savedRect_.y + 14, theme::font(Font::BodyBold), c.text);
        tx.Right(wxString::Format("%d", static_cast<int>(saved_.size())), savedRect_.GetRight() - 18, savedRect_.y + 16, theme::font(Font::Small), c.textFaint);
        if (saved_.empty()) {
            double y = savedRect_.y + kCardHead + 8;
            tx.At("No saved reports yet", savedRect_.x + 22, y, theme::font(Font::Body), c.text);
            tx.At(L"Open any report, change its options and press", savedRect_.x + 22, y + 24, theme::font(Font::Small), c.textMuted);
            tx.At(L"Save report\x2026 (Ctrl+S). It appears here.", savedRect_.x + 22, y + 42, theme::font(Font::Small), c.textMuted);
        }
        for (size_t i = 0; i < items_.size(); ++i) {
            auto& it = items_[i];
            if (it.kind != HomeItem::Saved) continue;
            bool sel = it.saved == selSaved_;
            bool hv = static_cast<int>(i) == hover_;
            bool fc = focus && static_cast<int>(i) == cur_;
            const wxRect& r = it.rect;
            if (sel || hv) {
                gc.SetBrush(wxBrush(sel ? c.rowSelected : c.rowHover));
                gc.SetPen(fc ? wxPen(c.accent) : *wxTRANSPARENT_PEN);
                gc.DrawRoundedRectangle(r.x + 0.5, r.y + 2.5, r.width - 1, r.height - 5, theme::kRadius);
            }
            wxRect ic(r.x + 10, r.y + (r.height - 32) / 2, 32, 32);
            gc.SetBrush(wxBrush(theme::blend(c.accent, c.surface, 0.86)));
            gc.SetPen(*wxTRANSPARENT_PEN);
            gc.DrawRoundedRectangle(ic.x, ic.y, ic.width, ic.height, 8);
            wxString g(it.glyph ? it.glyph : wchar_t(0xE8A5));
            gc.SetFont(glyphFont(11), c.accent);
            double gw, gh;
            gc.GetTextExtent(g, &gw, &gh);
            gc.DrawText(g, ic.x + (ic.width - gw) / 2, ic.y + (ic.height - gh) / 2);
            tx.Fit(it.name, r.x + 54, r.y + 11, r.width - 64, theme::font(Font::BodyBold), sel ? c.accent : c.text);
            tx.Fit(it.desc, r.x + 54, r.y + 31, r.width - 64, theme::font(Font::Small), c.textMuted);
        }
        // tips under the actions
        double ty = actionsY_ + 48;
        if (!saved_.empty() && ty + 60 < savedRect_.GetBottom()) {
            gc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.3)));
            gc.StrokeLine(savedRect_.x + 18, ty - 10, savedRect_.GetRight() - 18, ty - 10);
            tx.At("Double-click or Enter opens.  F2 renames,", savedRect_.x + 22, ty, theme::font(Font::Small), c.textMuted);
            tx.At("Ctrl+D duplicates, Delete deletes; Ctrl+Z undoes.", savedRect_.x + 22, ty + 18, theme::font(Font::Small), c.textMuted);
            tx.At(L"Any report: change its options, then Save report\x2026", savedRect_.x + 22, ty + 44, theme::font(Font::Small), c.textMuted);
        }
    }

    AppContext& ctx_;
    tf::ReportHeadlines h_;
    std::vector<HomeItem> items_;
    std::vector<GroupCard> groups_;
    std::vector<tf::SavedReport> saved_;
    tf::Id selSaved_ = tf::kNoId;
    wxRect savedRect_;
    int savedListBottom_ = 0, actionsY_ = 0;
    int hover_ = -1, cur_ = -1;
    FlatButton *open_ = nullptr, *rename_ = nullptr, *dup_ = nullptr, *del_ = nullptr;
};

ReportsHomeView::ReportsHomeView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Reports");
    auto* custom = new FlatButton(header_, "+ New custom report", ButtonStyle::Primary);
    custom->SetToolTip("A transaction report to filter, group and save");
    custom->onClick = [this] {
        NavRequest r{ViewId::Report};
        r.reportKind = static_cast<int>(tf::ReportKind::Transactions);
        ctx_.navigate(r);
    };
    header_->Right()->Add(custom, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new HomeCanvas(this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
}

void ReportsHomeView::Reload() {
    canvas_->Load();
    tf::Date today = ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today();
    int n = 0;
    for (auto& g : tf::reportGroups()) n += static_cast<int>(g.kinds.size());
    n += 2;  // the two dashboards
    header_->SetSubtitle(wxString::Format(L"%d reports in %d groups \x00B7 %d saved \x00B7 figures for ", n, static_cast<int>(tf::reportGroups().size()),
                                          canvas_->SavedCount()) +
                         theme::u8(tf::periodText(tf::Date::fromYMD(today.year(), 1, 1), today)));
}

bool ReportsHomeView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default" || state == "saved") {
        canvas_->SetFocus();
        return true;
    }
    if (state.StartsWith("select=")) {
        if (auto r = tf::findSavedReport(*ctx_.ledger, theme::s8(state.Mid(7)))) canvas_->SelectSaved(r->id);
        return true;
    }
    return false;
}

tf::Id ReportsHomeView::SelectedSaved() const { return canvas_->SelectedSaved(); }
