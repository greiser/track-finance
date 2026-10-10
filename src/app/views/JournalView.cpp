#include "views/JournalView.h"

#include <wx/checklst.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <set>

#include "DateField.h"
#include "Export.h"
#include "ExportPrint.h"
#include "Forms.h"
#include "Reports.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr int kMargin = 24;
constexpr int kHeaderH = 96;
constexpr int kColHeadH = 34;
constexpr int kEntryH = 32;
constexpr int kLineH = 26;
constexpr int kFootH = 44;
constexpr int kPad = 14;

const wxFont& statFont() {
    static wxFont f = theme::fontAt(Font::NumericBold, 13);
    return f;
}

wxColour typeColour(const tf::Account* a) {
    auto& c = colors();
    if (!a) return c.textFaint;
    switch (a->type) {
        case tf::AccountType::Asset: return a->kind == tf::AccountKind::Security ? c.chart[6] : c.chart[0];
        case tf::AccountType::Liability: return c.chart[3];
        case tf::AccountType::Income: return c.positive;
        case tf::AccountType::Expense: return c.chart[2];
        case tf::AccountType::Equity: return c.textMuted;
    }
    return c.textMuted;
}

const char* kPresets[] = {"This month", "Last month", "Quarter", "Year to date", "All"};

}  // namespace

// ---------------------------------------------------------------- header with the totals

class JournalHeader : public wxWindow {
public:
    explicit JournalHeader(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kHeaderH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kHeaderH));
        Bind(wxEVT_PAINT, &JournalHeader::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Spoken(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(const tf::Journal& j, const wxString& period, const wxString& filter) {
        n_ = static_cast<int>(j.entries.size());
        lines_ = j.lines;
        dr_ = j.debits;
        cr_ = j.credits;
        period_ = period;
        filter_ = filter;
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }
    wxString Spoken() const {
        return wxString::Format("General journal, %s, %d transactions, %d lines, total debits %s, total credits %s, %s", period_, n_, lines_,
                                theme::money(dr_), theme::money(cr_), dr_ == cr_ ? "debits equal credits" : "out of balance");
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        int x0 = kMargin + 2;
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        wxString t = "General journal";
        dc.DrawText(t, x0, 16);
        auto tsz = dc.GetTextExtent(t);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString kind = "every split as a debit or a credit";
        auto ksz = dc.GetTextExtent(kind);
        dc.DrawText(kind, x0 + tsz.x + 10, 16 + tsz.y - ksz.y - 3);
        dc.SetFont(theme::fontAt(Font::BodyBold, 15));
        dc.SetTextForeground(c.text);
        dc.DrawText(period_, x0, 50);
        int py = 50 + dc.GetCharHeight() + 2;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(filter_, x0, py);
        int left = x0 + std::max({tsz.x + ksz.x + 10, 300, dc.GetTextExtent(filter_).x + 20});

        struct Stat {
            wxString label, value, caption;
            wxColour col, capCol;
        };
        bool ok = dr_ == cr_;
        std::vector<Stat> st = {
            {"Transactions", wxString::Format("%d", n_), wxString::Format("%d lines", lines_), c.text, c.textMuted},
            {"Total debits", theme::money(dr_), "money into accounts, expenses", c.text, c.textMuted},
            {"Total credits", theme::money(cr_), "money out, income, owed", c.text, c.textMuted},
            {"Difference", theme::money(dr_ - cr_), ok ? wxString(L"\x2713  debits = credits") : wxString("out of balance"),
             ok ? c.text : c.negative, ok ? c.positive : c.negative},
        };
        int x = std::max(left + 40, sz.x - kMargin - reserve - 4 * 180 + 20);
        for (auto& s : st) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 22, 20, x - 22, 84);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(s.label, x, 20);
            dc.SetFont(statFont());
            dc.SetTextForeground(s.col);
            dc.DrawText(s.value, x, 39);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(s.capCol);
            dc.DrawText(s.caption, x, 64);
            x += 180;
        }
    }

public:
    int reserve = 0;  // room kept free at the right for buttons

private:
    int n_ = 0, lines_ = 0;
    tf::Money dr_, cr_;
    wxString period_, filter_;
};

// ---------------------------------------------------------------- the journal table

class JournalGrid : public wxScrolled<wxWindow> {
public:
    JournalGrid(wxWindow* parent, JournalView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kLineH);
        SetName("General journal");
        Bind(wxEVT_PAINT, &JournalGrid::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateVirtual(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (sel_ < 0 && !j_.entries.empty()) Select(0);
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int en = EntryAt(e.GetPosition());
            if (en >= 0) Select(en);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int en = EntryAt(e.GetPosition());
            if (en >= 0) {
                Select(en);
                view_->OpenSelected();
            }
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int en = EntryAt(e.GetPosition());
            if (en >= 0) Select(en);
            Menu(e.GetPosition());
        });
        Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
            if (e.GetPosition() != wxDefaultPosition) { e.Skip(); return; }
            Menu(sel_ >= 0 ? wxPoint(120, top_[static_cast<size_t>(sel_)] - GetViewStart().y * kLineH + kEntryH) : wxPoint(120, 20));
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;
            int en = EntryAt(e.GetPosition());
            if (en != hover_) { hover_ = en; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (ctx_.screenshotMode) return;
            hover_ = -1;
            Refresh();
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(j_.entries.size());
            switch (e.GetKeyCode()) {
                case WXK_DOWN: if (n) Select(std::min(n - 1, sel_ + 1)); return;
                case WXK_UP: if (n) Select(std::max(0, sel_ - 1)); return;
                case WXK_PAGEDOWN: if (n) Select(std::min(n - 1, sel_ + 10)); return;
                case WXK_PAGEUP: if (n) Select(std::max(0, sel_ - 10)); return;
                case WXK_HOME: if (n) Select(0); return;
                case WXK_END: if (n) Select(n - 1); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER: view_->OpenSelected(); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(j_.entries.size()); };
        acc->name = [this](int id) { return id == 0 ? wxString("General journal") : Spoken(id - 1); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->rect = [this](int id) {
            if (id < 1 || id > static_cast<int>(top_.size())) return wxRect();
            int y = top_[static_cast<size_t>(id - 1)] - GetViewStart().y * kLineH;
            return wxRect(0, y, GetClientSize().x, Height(id - 1));
        };
        acc->action = [this](int id) {
            if (id < 1) return;
            Select(id - 1);
            view_->OpenSelected();
        };
        acc->actionName = [](int) { return wxString("Open in register"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->description = [](int id) {
            return id == 0 ? wxString("Every transaction with its splits. Up and Down move, Enter opens the transaction in its register.") : wxString();
        };
        SetAccessible(acc);
    }

    void Set(tf::Journal j, const std::set<tf::Id>& filtered) {
        tf::Id keep = Selected();
        j_ = std::move(j);
        filtered_ = filtered;
        top_.clear();
        int y = 0;
        for (size_t i = 0; i < j_.entries.size(); ++i) {
            top_.push_back(y);
            y += Height(static_cast<int>(i));
        }
        total_ = y;
        sel_ = -1;
        for (size_t i = 0; i < j_.entries.size(); ++i)
            if (j_.entries[i].txnId == keep) sel_ = static_cast<int>(i);
        hover_ = -1;
        UpdateVirtual();
        Refresh();
    }
    tf::Id Selected() const { return sel_ >= 0 && sel_ < static_cast<int>(j_.entries.size()) ? j_.entries[static_cast<size_t>(sel_)].txnId : tf::kNoId; }
    const tf::JournalEntry* SelectedEntry() const { return sel_ >= 0 && sel_ < static_cast<int>(j_.entries.size()) ? &j_.entries[static_cast<size_t>(sel_)] : nullptr; }
    void Select(int i, bool center = false) {
        if (i < 0 || i >= static_cast<int>(j_.entries.size())) return;
        sel_ = i;
        int first = GetViewStart().y;
        int visible = GetClientSize().y / kLineH;
        int a = top_[static_cast<size_t>(i)] / kLineH, b = (top_[static_cast<size_t>(i)] + Height(i)) / kLineH + 1;
        if (center) Scroll(0, std::max(0, a - std::max(0, (visible - (b - a)) / 3)));
        else if (a < first) Scroll(0, a);
        else if (b > first + visible) Scroll(0, std::max(0, b - visible));
        Refresh();
    }
    bool SelectTxn(tf::Id t, bool center) {
        for (size_t i = 0; i < j_.entries.size(); ++i)
            if (j_.entries[i].txnId == t) {
                Select(static_cast<int>(i), center);
                return true;
            }
        return false;
    }

private:
    int Height(int i) const { return kEntryH + static_cast<int>(j_.entries[static_cast<size_t>(i)].lines.size()) * kLineH + 8; }
    void UpdateVirtual() { SetVirtualSize(-1, total_ + kFootH + 12); }
    int EntryAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        auto it = std::upper_bound(top_.begin(), top_.end(), u.y);
        if (it == top_.begin()) return -1;
        int i = static_cast<int>(it - top_.begin()) - 1;
        return u.y < top_[static_cast<size_t>(i)] + Height(i) ? i : -1;
    }
    wxString Spoken(int i) const {
        auto& e = j_.entries[static_cast<size_t>(i)];
        wxString s = theme::date(e.date) + ", " + (e.num.empty() ? wxString() : "number " + theme::u8(e.num) + ", ") + theme::u8(e.description) +
                     wxString::Format(", %d lines, ", static_cast<int>(e.lines.size()));
        for (size_t k = 0; k < e.lines.size(); ++k) {
            auto& ln = e.lines[k];
            if (k) s += "; ";
            s += theme::u8(ln.account) + (ln.debit.isZero() ? " credit " + theme::money(ln.credit) : " debit " + theme::money(ln.debit));
        }
        return s;
    }
    void Menu(const wxPoint& pt) {
        wxMenu m;
        m.Append(1, "&Open in register\tEnter")->Enable(sel_ >= 0);
        m.Append(2, wxString(L"Choose &accounts\x2026"));
        int id = GetPopupMenuSelectionFromUser(m, pt);
        if (id == 1) view_->OpenSelected();
        else if (id == 2) view_->ChooseAccounts();
    }

    struct Cols {
        int date, num, desc, memo, debit, credit, right;
    };
    Cols Geo() const {
        int w = GetClientSize().x;
        Cols c{};
        c.right = w - kMargin;
        c.credit = c.right - kPad;        // right edges
        c.debit = c.credit - 140;
        c.date = kMargin + kPad;
        c.num = c.date + 104;
        c.desc = c.num + 64;
        int flex = c.debit - 130 - c.desc;
        c.memo = c.desc + std::max(240, flex * 55 / 100);
        return c;
    }

public:
    void PaintColumnHeader(wxDC& dc, int width) const {
        auto& c = colors();
        auto L = Geo();
        (void)width;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int y = (kColHeadH - dc.GetCharHeight()) / 2;
        dc.DrawText("DATE", L.date, y);
        dc.DrawText("NUM", L.num, y);
        dc.DrawText(wxString(L"DESCRIPTION  \x00B7  ACCOUNT"), L.desc, y);
        dc.DrawText("MEMO", L.memo, y);
        theme::drawTextRight(dc, "DEBIT", L.debit, y);
        theme::drawTextRight(dc, "CREDIT", L.credit, y);
    }
    tf::Money Debits() const { return j_.debits; }
    tf::Money Credits() const { return j_.credits; }
    int Count() const { return static_cast<int>(j_.entries.size()); }
    int Lines() const { return j_.lines; }
    int DebitRight() const { return Geo().debit; }
    int CreditRight() const { return Geo().credit; }
    int DescLeft() const { return Geo().desc; }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto L = Geo();
        auto csz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        int cardL = kMargin, cardR = csz.x - kMargin;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(cardL, 0, cardR - cardL, csz.y);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cardL, 0, cardL, csz.y);
        dc.DrawLine(cardR - 1, 0, cardR - 1, csz.y);
        if (j_.entries.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No transactions in this period" + wxString(filtered_.empty() ? "." : " for the chosen accounts."), L.desc, 18);
            return;
        }
        DoPrepareDC(dc);
        int viewTop = GetViewStart().y * kLineH, viewBot = viewTop + csz.y;
        const wxColour hair = theme::blend(c.border, c.surface, 0.35);
        const wxColour band = theme::blend(c.surface, c.appBg, 0.55);
        auto it = std::upper_bound(top_.begin(), top_.end(), viewTop);
        size_t first = it == top_.begin() ? 0 : static_cast<size_t>(it - top_.begin()) - 1;
        for (size_t i = first; i < j_.entries.size(); ++i) {
            int y0 = top_[i];
            if (y0 > viewBot) break;
            const auto& e = j_.entries[i];
            int h = Height(static_cast<int>(i));
            bool sel = static_cast<int>(i) == sel_;
            wxRect block(cardL + 1, y0, cardR - cardL - 2, h);
            if (sel || static_cast<int>(i) == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(sel ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(block);
                if (sel) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(cardL + 1, y0, 3, h);
                }
            }
            // the transaction's own row: a soft band
            wxRect head(cardL + 1, y0 + 4, cardR - cardL - 2, kEntryH - 2);
            if (!sel && static_cast<int>(i) != hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(band));
                dc.DrawRectangle(head);
            }
            if (i > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(cardL + 1, y0, cardR - 1, y0);
            }
            int ty = head.y + (head.height - dc.GetCharHeight()) / 2;
            dc.SetFont(theme::font(Font::BodyBold));
            ty = head.y + (head.height - dc.GetCharHeight()) / 2;
            dc.SetTextForeground(c.text);
            dc.DrawText(theme::date(e.date), L.date, ty);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, theme::u8(e.num), L.num, ty, L.desc - L.num - 8);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(e.description), L.desc, ty, L.memo - L.desc - 12);
            if (!e.memo.empty() && e.memo != e.description) {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextEllipsized(dc, theme::u8(e.memo), L.memo, ty, L.debit - 120 - L.memo);
            }
            if (e.lines.size() > 2) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, wxString::Format("%d-way split", static_cast<int>(e.lines.size())), L.credit, ty + 1);
            }
            // lines
            int ly = y0 + kEntryH + 4;
            for (size_t k = 0; k < e.lines.size(); ++k, ly += kLineH) {
                const auto& ln = e.lines[k];
                bool credit = ln.debit.isZero() && !ln.credit.isZero();
                int lty = ly + (kLineH - dc.GetCharHeight()) / 2;
                if (k > 0) {
                    dc.SetPen(wxPen(hair));
                    dc.DrawLine(L.desc, ly, cardR - kPad, ly);
                }
                int ax = L.desc + (credit ? 28 : 0);
                auto* a = ctx_.ledger->account(ln.accountId);
                wxColour tc = typeColour(a);
                theme::fillRoundRect(dc, wxRect(ax, ly + kLineH / 2 - 4, 8, 8), 4, tc);
                bool mark = filtered_.count(ln.accountId) > 0;
                wxString path = theme::u8(ln.account);
                int colon = path.Find(':', true);
                dc.SetFont(theme::font(mark ? Font::BodyBold : Font::Body));
                int px = ax + 16, maxW = L.memo - px - 12;
                if (colon != wxNOT_FOUND) {
                    wxString parent = path.Left(colon + 1);
                    wxString leaf = path.Mid(colon + 1);
                    parent.Replace(":", wxString(L" \x203A "));
                    dc.SetTextForeground(c.textMuted);
                    int pw = std::min(dc.GetTextExtent(parent).x, std::max(0, maxW - dc.GetTextExtent(leaf).x));
                    theme::drawTextEllipsized(dc, parent, px, lty, pw);
                    dc.SetTextForeground(c.text);
                    theme::drawTextEllipsized(dc, leaf, px + pw, lty, maxW - pw);
                } else {
                    dc.SetTextForeground(c.text);
                    theme::drawTextEllipsized(dc, path, px, lty, maxW);
                }
                if (!ln.memo.empty() && ln.memo != e.memo && ln.memo != e.description) {
                    dc.SetFont(theme::font(Font::Body));
                    dc.SetTextForeground(c.textMuted);
                    theme::drawTextEllipsized(dc, theme::u8(ln.memo), L.memo, lty, L.debit - 120 - L.memo);
                }
                if (ln.state == tf::ClearState::Reconciled || ln.state == tf::ClearState::Cleared) {
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(ln.state == tf::ClearState::Reconciled ? c.positive : c.textFaint);
                    theme::drawTextRight(dc, ln.state == tf::ClearState::Reconciled ? wxString(L"\x2713 R") : wxString(L"\x2713 C"), L.debit - 120,
                                         lty + 1);
                }
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.text);
                if (!credit) theme::drawTextRight(dc, theme::money(ln.debit), L.debit, lty);
                else theme::drawTextRight(dc, theme::money(ln.credit), L.credit, lty);
            }
        }
        // totals under the last entry
        int fy = total_;
        dc.SetPen(wxPen(c.borderStrong));
        dc.DrawLine(cardL + 1, fy, cardR - 1, fy);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(cardL + 1, fy + 1, cardR - cardL - 2, kFootH);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        int ty = fy + (kFootH - dc.GetCharHeight()) / 2;
        dc.DrawText(wxString::Format("Total, %d transactions, %d lines", static_cast<int>(j_.entries.size()), j_.lines), L.desc, ty);
        dc.SetFont(theme::font(Font::NumericBold));
        theme::drawTextRight(dc, theme::money(j_.debits), L.debit, ty);
        theme::drawTextRight(dc, theme::money(j_.credits), L.credit, ty);
        dc.SetPen(wxPen(c.text));
        auto dbl = [&](int right, const wxString& s) {
            int w = dc.GetTextExtent(s).x;
            dc.DrawLine(right - w, ty + dc.GetCharHeight() + 2, right, ty + dc.GetCharHeight() + 2);
            dc.DrawLine(right - w, ty + dc.GetCharHeight() + 4, right, ty + dc.GetCharHeight() + 4);
        };
        dbl(L.debit, theme::money(j_.debits));
        dbl(L.credit, theme::money(j_.credits));
        bool ok = j_.debits == j_.credits;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(ok ? c.positive : c.negative);
        theme::drawTextRight(dc, ok ? wxString(L"\x2713  Debits = credits") : wxString("Out of balance"), L.debit - 150, ty + 1);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cardL, fy + kFootH + 1, cardR, fy + kFootH + 1);
    }

    JournalView* view_;
    AppContext& ctx_;
    tf::Journal j_;
    std::set<tf::Id> filtered_;
    std::vector<int> top_;
    int total_ = 0;
    int sel_ = -1, hover_ = -1;
};

namespace {
// The column header strip above the grid (part of the same card).
class JournalColHeader : public wxWindow {
public:
    JournalColHeader(wxWindow* parent, JournalGrid* grid) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kColHeadH)), grid_(grid) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kColHeadH));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            auto sz = GetClientSize();
            theme::fillRoundRect(dc, wxRect(kMargin, 0, sz.x - 2 * kMargin, kColHeadH + 16), theme::kRadius + 2, c.surface, c.border);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(kMargin + 1, kColHeadH - 1, sz.x - kMargin - 1, kColHeadH - 1);
            grid_->PaintColumnHeader(dc, sz.x);
        });
    }
    bool AcceptsFocus() const override { return false; }

private:
    JournalGrid* grid_;
};

// Accounts filter: a checklist of every account (none checked = all).
class AccountsCard : public ModalCard {
public:
    AccountsCard(wxWindow* parent, AppContext& ctx, const std::vector<tf::Id>& chosen)
        : ModalCard(parent, "Accounts in the journal", "Show the transactions with a split in these accounts (sub-accounts included). None: every transaction.", 520),
          ctx_(ctx) {
        auto* B = Body();
        auto* lbl = B->AddLabel("&Accounts");
        Content()->Add(lbl, 0, wxBOTTOM, 6);
        list_ = new wxCheckListBox(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 360));
        list_->SetFont(theme::font(Font::Body));
        for (auto& a : ctx_.ledger->accounts()) {
            if (a.parentId == tf::kNoId && a.name.empty()) continue;
            int depth = 0;
            for (const tf::Account* p = &a; p && p->parentId != tf::kNoId; p = ctx_.ledger->account(p->parentId)) ++depth;
            wxString label = wxString(' ', depth * 4) + theme::u8(a.name);
            if (a.hidden) label += " (closed)";
            int i = list_->Append(label);
            ids_.push_back(a.id);
            if (std::find(chosen.begin(), chosen.end(), a.id) != chosen.end()) list_->Check(static_cast<unsigned>(i));
        }
        Content()->Add(list_, 1, wxEXPAND);
        auto* none = new FlatButton(B, "All accounts", ButtonStyle::Ghost);
        none->SetAccessibleName("Clear the choice: every transaction");
        none->onClick = [this] {
            for (unsigned i = 0; i < list_->GetCount(); ++i) list_->Check(i, false);
        };
        FooterLeft()->Add(none, 0);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, "Show", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Accept(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Accept(); };
        initialFocus = list_;
        Finish();
    }
    std::vector<tf::Id> Chosen() const {
        std::vector<tf::Id> out;
        for (unsigned i = 0; i < list_->GetCount(); ++i)
            if (list_->IsChecked(i)) out.push_back(ids_[i]);
        return out;
    }

private:
    AppContext& ctx_;
    wxCheckListBox* list_;
    std::vector<tf::Id> ids_;
};
}  // namespace

// ---------------------------------------------------------------- view

JournalView::JournalView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto& c = colors();
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new JournalHeader(this);
    header_->SetBackgroundColour(c.appBg);
    s->Add(header_, 0, wxEXPAND);
    {
        // Export / Print in the header's top right corner
        auto* exportBtn = new FlatButton(header_, wxString(L"Export\x2026"), ButtonStyle::Ghost);
        exportBtn->SetAccessibleName("Export the journal shown (Ctrl+E)");
        exportBtn->onClick = [this] {
            tf::TableDoc d;
            if (BuildExportDoc(d)) exportui::ExportDoc(this, ctx_, &d);
        };
        auto* printBtn = new FlatButton(header_, wxString(L"Print\x2026"), ButtonStyle::Ghost);
        printBtn->SetAccessibleName("Print the journal shown (Ctrl+P)");
        printBtn->onClick = [this] {
            tf::TableDoc d;
            if (BuildExportDoc(d)) exportui::PrintDoc(this, ctx_, d);
        };
        header_->reserve = 110;
        header_->Bind(wxEVT_SIZE, [this, exportBtn, printBtn](wxSizeEvent& e) {
            e.Skip();
            auto sz = header_->GetClientSize();
            auto eb = exportBtn->GetBestSize(), pb = printBtn->GetBestSize();
            int w = std::max(eb.x, pb.x);
            exportBtn->SetSize(sz.x - kMargin - w, 14, w, 30);
            printBtn->SetSize(sz.x - kMargin - w, 52, w, 30);
        });
    }

    auto* bar = new FormPanel(this);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    std::vector<wxString> items;
    for (auto* p : kPresets) items.push_back(p);
    period_ = new SegmentedControl(bar, items);
    period_->SetName("Period");
    period_->onChange = [this](int i) { ApplyPreset(i); };
    bs->Add(period_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    auto* fl = bar->AddLabel("&From", true);
    bs->Add(fl, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    from_ = bar->AddText({}, 0, "mm/dd/yyyy");
    from_->SetMinSize(wxSize(100, -1));
    bs->Add(from_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    auto* tl = bar->AddLabel("&to", true);
    bs->Add(tl, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 2);
    to_ = bar->AddText({}, 0, "mm/dd/yyyy");
    to_->SetMinSize(wxSize(100, -1));
    bs->Add(to_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    for (auto* t : {from_, to_}) {
        t->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            e.Skip();
            if (filling_) return;
            auto f = tf::Date::parse(theme::s8(from_->GetValue()));
            auto tt = tf::Date::parse(theme::s8(to_->GetValue()));
            if (!f || !tt) return;
            preset_ = -1;
            period_->SetSelection(-1);
            spec_.from = *f;
            spec_.to = *tt;
            Refilter();
        });
        DateField::Attach(t, ctx_);
    }
    accounts_ = new FlatButton(bar, wxString(L"All accounts \x25BE"), ButtonStyle::Secondary);
    accounts_->SetAccessibleName("Accounts shown: all. Choose accounts");
    accounts_->onClick = [this] { ChooseAccounts(); };
    bs->Add(accounts_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    bs->AddStretchSpacer(1);
    auto* sl = bar->AddLabel("&Search", true);
    bs->Add(sl, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    search_ = bar->AddText({}, 0, "payee, memo, account");
    search_->SetMinSize(wxSize(190, -1));
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
        e.Skip();
        if (filling_) return;
        spec_.text = theme::s8(search_->GetValue());
        Refilter();
    });
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    bs->AddSpacer(4);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(bs, 0, wxEXPAND | wxTOP | wxBOTTOM, 4);
    bar->SetSizer(outer);
    auto* barHost = new wxBoxSizer(wxHORIZONTAL);
    barHost->Add(bar, 1, wxEXPAND | wxLEFT | wxRIGHT, kMargin);
    s->Add(barHost, 0, wxEXPAND | wxBOTTOM, 12);
    (void)c;

    grid_ = new JournalGrid(this, this, ctx_);
    auto* colHead = new JournalColHeader(this, grid_);
    s->Add(colHead, 0, wxEXPAND);
    s->Add(grid_, 1, wxEXPAND | wxBOTTOM, 16);
    SetSizer(s);
    Bind(wxEVT_SIZE, [this, colHead](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this, colHead] { colHead->Refresh(); grid_->Refresh(); });
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'F' && e.ControlDown() && !e.ShiftDown()) {
            search_->SetFocus();
            search_->SelectAll();
            return;
        }
        if (e.GetKeyCode() == WXK_ESCAPE && FindFocus() == search_ && !search_->IsEmpty()) {
            search_->Clear();
            return;
        }
        e.Skip();
    });
    ApplyPreset(0);
}

tf::Date JournalView::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

void JournalView::ApplyPreset(int preset) {
    preset_ = preset;
    tf::Date t = Today();
    tf::Date from, to;
    switch (preset) {
        case 0: from = t.firstOfMonth(); to = from.addMonths(1).addDays(-1); break;
        case 1: from = t.firstOfMonth().addMonths(-1); to = t.firstOfMonth().addDays(-1); break;
        case 2: {
            int q = (t.month() - 1) / 3;
            from = tf::Date::fromYMD(t.year(), q * 3 + 1, 1);
            to = from.addMonths(3).addDays(-1);
            break;
        }
        case 3: from = tf::Date::fromYMD(t.year(), 1, 1); to = t; break;
        default: {
            tf::Date a = ctx_.ledger->firstTransactionDate(), b = ctx_.ledger->lastTransactionDate();
            from = a.valid() ? a : t;
            to = b.valid() && b > t ? b : t;
            break;
        }
    }
    spec_.from = from;
    spec_.to = to;
    period_->SetSelection(preset);
    filling_ = true;
    from_->ChangeValue(theme::date(from));
    to_->ChangeValue(theme::date(to));
    filling_ = false;
    Refilter();
}

void JournalView::Reload() { Refilter(); }

void JournalView::Refilter() {
    journal_ = tf::generalJournal(*ctx_.ledger, spec_);
    std::set<tf::Id> marked;
    for (tf::Id a : spec_.accounts)
        for (tf::Id d : ctx_.ledger->descendants(a, true)) marked.insert(d);
    grid_->Set(journal_, marked);
    wxString period = theme::u8(tf::periodText(spec_.from, spec_.to));
    wxString filter;
    if (spec_.accounts.empty()) {
        filter = "All accounts";
    } else {
        for (size_t i = 0; i < spec_.accounts.size() && i < 3; ++i) {
            auto* a = ctx_.ledger->account(spec_.accounts[i]);
            if (!a) continue;
            if (!filter.empty()) filter += ", ";
            filter += theme::u8(a->name);
        }
        if (spec_.accounts.size() > 3) filter += wxString::Format(" and %d more", static_cast<int>(spec_.accounts.size()) - 3);
    }
    accounts_->SetLabelText((spec_.accounts.empty() ? wxString("All accounts") : filter) + wxString(L" \x25BE"));
    accounts_->SetAccessibleName("Accounts shown: " + (spec_.accounts.empty() ? wxString("all") : filter) + ". Choose accounts");
    accounts_->GetParent()->Layout();
    wxString sub = filter + (spec_.text.empty() ? wxString() : wxString(L"  \x00B7  matching \x201C") + theme::u8(spec_.text) + wxString(L"\x201D"));
    header_->Set(journal_, period, sub);
}

void JournalView::Navigate(const NavRequest& req) {
    if (req.txnId != tf::kNoId) grid_->SelectTxn(req.txnId, true);
}

bool JournalView::ApplyState(const wxString& stateIn) {
    if (stateIn.Contains(",")) {
        bool ok = true;
        wxString rest = stateIn;
        while (!rest.empty()) {
            wxString part = rest.BeforeFirst(',');
            rest = rest.AfterFirst(',');
            ok = ApplyState(part) && ok;
        }
        return ok;
    }
    const wxString& state = stateIn;
    if (state.empty() || state == "default") {
        grid_->SetFocus();
        return true;
    }
    if (state.StartsWith("month=")) {
        long ym = 0;
        state.Mid(6).ToLong(&ym);
        tf::Date from = tf::Date::fromYMD(static_cast<int>(ym / 100), static_cast<int>(ym % 100), 1);
        if (!from.valid()) return false;
        filling_ = true;
        from_->ChangeValue(theme::date(from));
        to_->ChangeValue(theme::date(from.addMonths(1).addDays(-1)));
        filling_ = false;
        spec_.from = from;
        spec_.to = from.addMonths(1).addDays(-1);
        preset_ = -1;
        period_->SetSelection(from.monthKey() == Today().monthKey() ? 0 : -1);
        Refilter();
        grid_->SetFocus();
        return true;
    }
    if (state.StartsWith("select=")) {
        wxString who = state.Mid(7);
        auto st = ctx_.ledger->db().prepare(
            "SELECT t.id FROM transactions t JOIN payees p ON p.id=t.payee_id WHERE p.name=? AND t.date BETWEEN ? AND ? ORDER BY t.date, t.id");
        st.bindAll(theme::s8(who), spec_.from.ymd, spec_.to.ymd);
        if (st.step()) grid_->SelectTxn(st.i64(0), true);
        grid_->SetFocus();
        return true;
    }
    return false;
}

tf::Id JournalView::SelectedTransaction() const { return grid_->Selected(); }

void JournalView::OpenSelected() {
    auto* e = grid_->SelectedEntry();
    if (!e) return;
    // the register of its first bank, card or cash account, else its first asset / liability account
    tf::Id target = tf::kNoId;
    for (int pass = 0; pass < 2 && target == tf::kNoId; ++pass)
        for (auto& ln : e->lines) {
            auto* a = ctx_.ledger->account(ln.accountId);
            if (!a) continue;
            bool bank = a->kind == tf::AccountKind::Bank || a->kind == tf::AccountKind::CreditCard || a->kind == tf::AccountKind::Cash;
            bool bs = a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability;
            if ((pass == 0 && bank) || (pass == 1 && bs)) { target = a->id; break; }
        }
    if (target == tf::kNoId && !e->lines.empty()) target = e->lines.front().accountId;
    NavRequest r{ViewId::Register, target};
    r.txnId = e->txnId;
    ctx_.navigate(r);
}

void JournalView::ChooseAccounts() {
    AccountsCard card(wxGetTopLevelParent(this), ctx_, spec_.accounts);
    if (card.RunModal() != wxID_OK) return;
    spec_.accounts = card.Chosen();
    Refilter();
    grid_->SetFocus();
}

bool JournalView::BuildExportDoc(tf::TableDoc& out) const {
    tf::ReportTable t;
    t.kind = tf::ReportKind::GeneralJournal;
    t.title = "General journal";
    t.period = tf::periodText(spec_.from, spec_.to);
    auto col = [&](const char* title, tf::CellKind k, int chars, bool wide) {
        tf::ReportColumn c;
        c.title = title;
        c.kind = k;
        c.minChars = chars;
        c.wide = wide;
        t.columns.push_back(c);
    };
    col("Date", tf::CellKind::Date, 10, false);
    col("Num", tf::CellKind::Text, 5, false);
    col("Description", tf::CellKind::Text, 18, true);
    col("Account", tf::CellKind::Text, 20, true);
    col("Memo", tf::CellKind::Text, 12, false);
    col("Debit", tf::CellKind::Money, 11, false);
    col("Credit", tf::CellKind::Money, 11, false);
    auto text = [](const std::string& s) {
        tf::ReportCell c;
        c.kind = tf::CellKind::Text;
        c.text = s;
        return c;
    };
    auto money = [](tf::Money m) {
        tf::ReportCell c;
        c.kind = tf::CellKind::Money;
        c.money = m;
        return c;
    };
    for (auto& e : journal_.entries) {
        bool first = true;
        int head = -1;
        for (auto& ln : e.lines) {
            tf::ReportRow r;
            r.kind = first ? tf::RowKind::Detail : tf::RowKind::Split;
            r.depth = first ? 0 : 1;
            r.txnId = e.txnId;
            r.accountId = ln.accountId;
            r.cells.resize(7);
            if (first) {
                r.cells[0].kind = tf::CellKind::Date;
                r.cells[0].date = e.date;
                r.cells[1] = text(e.num);
                r.cells[2] = text(e.description);
                head = static_cast<int>(t.rows.size());
            } else {
                r.parent = head;
            }
            r.cells[3] = text(ln.account);
            r.cells[4] = text(ln.memo);
            if (!ln.debit.isZero() || ln.credit.isZero()) r.cells[5] = money(ln.debit);
            else r.cells[6] = money(ln.credit);
            t.rows.push_back(r);
            first = false;
        }
    }
    tf::ReportRow tot;
    tot.kind = tf::RowKind::Total;
    tot.cells.resize(7);
    tot.cells[0] = text("Total");
    tot.cells[2] = text(std::to_string(journal_.entries.size()) + " transactions");
    tot.cells[5] = money(journal_.debits);
    tot.cells[6] = money(journal_.credits);
    t.rows.push_back(tot);
    t.detailRows = static_cast<int>(journal_.entries.size());
    t.balanced = journal_.balanced();
    out = tf::docFromReport(*ctx_.ledger, t);
    return true;
}
