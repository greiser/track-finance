#include "views/SchedulesView.h"

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <map>

#include "Forms.h"
#include "ScheduleDialogs.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = 20;
constexpr int kHeaderH = 104;
constexpr int kToolbarH = 50;
constexpr int kColHeadH = 32;
constexpr int kRowH = 36;
constexpr int kSectionH = 32;
constexpr int kFooterH = 36;
constexpr int kDetailW = 324;
constexpr int kCellPad = 12;
constexpr wchar_t kGlyphSync = 0xE895, kGlyphBell = 0xEA8F, kGlyphLoan = 0xE825;
const wxString kDot = wxString(L" \x00B7 ");

void drawGlyph(wxDC& dc, wchar_t g, double pt, const wxColour& col, int x, int cy) {
    dc.SetFont(theme::fontAt(Font::Icon, pt));
    dc.SetTextForeground(col);
    wxString s(g);
    auto sz = dc.GetTextExtent(s);
    dc.DrawText(s, x, cy - sz.y / 2);
}

wxString amountText(const tf::Schedule& s, tf::Money m) {
    return (s.estimated ? wxString("~") : wxString()) + (m.cents > 0 ? "+" : "") + theme::money(m.abs());
}

wxColour amountColour(tf::Money m) { return m.cents > 0 ? colors().positive : colors().text; }

// The rule in words, a little shorter for the list ("Twice a month, 15th and last day").
wxString ruleShort(const tf::Recurrence& r) {
    wxString s = theme::u8(tf::describeRule(r));
    if (r.freq == tf::Freq::SemiMonthly) {
        s.Replace(" on the ", ", ");
        s.Replace(" and the ", " and ");
    }
    return s;
}

}  // namespace

void SchedColumns::layout(int l, int width) {
    left = l;
    right = l + std::max(760, width);
    w[Status] = 124;
    w[Next] = 100;
    w[Amount] = 100;
    w[Account] = 100;
    int flex = right - left - w[Status] - w[Next] - w[Amount] - w[Account];
    w[Name] = flex * 42 / 100;
    w[Repeats] = flex - w[Name];
    int x0 = left;
    for (int i = 0; i < Count; ++i) {
        x[i] = x0;
        x0 += w[i];
    }
}

// ---------------------------------------------------------------- header band

struct SchedHeaderData {
    int schedules = 0, attention = 0, overdue = 0;
    tf::Money attentionAmt;
    int outCount = 0, inCount = 0;
    tf::Money out, in;
    tf::Date horizon;
    struct Proj {
        wxString name;
        tf::Money now, then;
    };
    std::vector<Proj> proj;
};

class SchedHeader : public wxWindow {
public:
    explicit SchedHeader(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kHeaderH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kHeaderH));
        Bind(wxEVT_PAINT, &SchedHeader::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Describe(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(SchedHeaderData d) {
        d_ = std::move(d);
        Refresh();
    }
    wxString Describe() const {
        wxString s = wxString::Format("Bills and income, %d schedules. %d need attention, %s. Next 30 days: out %s, in %s.", d_.schedules,
                                      d_.attention, theme::money(d_.attentionAmt.abs()), theme::money(d_.out), theme::money(d_.in));
        for (auto& p : d_.proj) s += " " + p.name + " projected " + theme::money(p.then) + ".";
        return s;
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
        wxString title = "Bills & income";
        dc.DrawText(title, x0, 16);
        auto tsz = dc.GetTextExtent(title);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(wxString::Format("%d schedules", d_.schedules), x0 + tsz.x + 10, 16 + tsz.y - dc.GetCharHeight() - 3);
        // hero: what needs attention
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(d_.overdue ? c.negative : d_.attention ? c.warning : c.positive);
        wxString hero = d_.attention ? wxString::Format("%d due", d_.attention) : wxString("All caught up");
        dc.DrawText(hero, x0 - 1, 46);
        int hx = x0 + dc.GetTextExtent(hero).x + 10;
        if (d_.attention) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            wxString cap = (d_.overdue ? wxString::Format("%d overdue", d_.overdue) : wxString("none overdue")) + kDot +
                           theme::money(d_.attentionAmt.abs()) + (d_.attentionAmt.cents < 0 ? " out" : " in");
            dc.DrawText(cap, hx, 56);
            hx += dc.GetTextExtent(cap).x;
        }
        int sx = std::max(hx + 48, x0 + 330);
        struct Stat {
            wxString label, value, caption;
            wxColour col;
        };
        std::vector<Stat> stats;
        stats.push_back({"Out, next 30 days", theme::money(d_.out),
                         wxString::Format("%d payment%s", d_.outCount, d_.outCount == 1 ? "" : "s"), c.text});
        stats.push_back({"In, next 30 days", "+" + theme::money(d_.in), wxString::Format("%d deposit%s", d_.inCount, d_.inCount == 1 ? "" : "s"),
                         c.positive});
        tf::Money net = d_.in - d_.out;
        stats.push_back({"Net", theme::moneySigned(net), "through " + theme::date(d_.horizon), net.cents < 0 ? c.negative : c.positive});
        const int statW = 150;
        static wxFont statFont = theme::fontAt(Font::NumericBold, 13);
        for (size_t i = 0; i < stats.size(); ++i) {
            int x = sx + static_cast<int>(i) * statW;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 22, x - 20, 86);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].label, x, 22);
            dc.SetFont(statFont);
            dc.SetTextForeground(stats[i].col);
            dc.DrawText(stats[i].value, x, 41);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].caption, x, 68);
        }
        // projected balances
        int px = sx + static_cast<int>(stats.size()) * statW;
        int pw = sz.x - kMargin - px;
        if (pw >= 220 && !d_.proj.empty()) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(px - 20, 22, px - 20, 86);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Projected balance on " + theme::date(d_.horizon), px, 22);
            int y = 42;
            for (auto& p : d_.proj) {
                if (y > 80) break;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.text);
                theme::drawTextEllipsized(dc, p.name, px, y, 96);
                wxString now = theme::money(p.now);
                wxString then = theme::money(p.then);
                dc.SetFont(theme::font(Font::Numeric));
                int right = px + pw;
                dc.SetTextForeground(p.then.cents < 0 ? c.negative : c.text);
                theme::drawTextRight(dc, then, right, y - 1);
                int tw = dc.GetTextExtent(then).x;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                wxString arrow = now + wxString(L"  \x2192  ");
                if (pw > 300) theme::drawTextRight(dc, arrow, right - tw, y);
                y += 19;
            }
        }
    }
    SchedHeaderData d_;
};

// ---------------------------------------------------------------- column header

class SchedColumnHeader : public wxWindow {
public:
    SchedColumnHeader(wxWindow* parent, SchedulesView* v) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kColHeadH)), view_(v) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kColHeadH));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            auto& cols = view_->Columns();
            theme::fillRoundRect(dc, wxRect(cols.left, 0, cols.right - cols.left, kColHeadH + 20), theme::kRadius + 2, c.surface, c.border);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(cols.left + 1, kColHeadH - 1, cols.right - 1, kColHeadH - 1);
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            const wxString names[] = {"Status", "Name", "Account", "Repeats", "Next date", "Amount"};
            int y = (kColHeadH - dc.GetCharHeight()) / 2;
            for (int i = 0; i < SchedColumns::Count; ++i) {
                if (i == SchedColumns::Amount) theme::drawTextRight(dc, names[i], cols.x[i] + cols.w[i] - kCellPad, y);
                else dc.DrawText(names[i], cols.x[i] + kCellPad, y);
            }
        });
    }

private:
    SchedulesView* view_;
};

// ---------------------------------------------------------------- grid

class SchedGrid : public wxScrolled<wxWindow> {
public:
    SchedGrid(wxWindow* parent, SchedulesView* v)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(v) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, 4);
        Bind(wxEVT_PAINT, &SchedGrid::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) view_->Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0 && view_->Rows()[r].kind == SchedRow::Item) {
                view_->Select(r);
                view_->EditSelected();
            }
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) view_->Select(r);
            view_->ShowMenu(e.GetPosition());
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            if (view_->SelectedRow() < 0) Move(+1);
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            bool plain = !e.HasAnyModifiers();
            switch (k) {
                case WXK_DOWN: Move(+1); return;
                case WXK_UP: Move(-1); return;
                case WXK_HOME: Jump(0, +1); return;
                case WXK_END: Jump(static_cast<int>(view_->Rows().size()) - 1, -1); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                case WXK_F2: view_->EditSelected(); return;
                case WXK_DELETE: view_->DeleteSelected(); return;
                case WXK_INSERT: view_->NewSchedule(); return;
                case WXK_WINDOWS_MENU: view_->ShowMenu(SelRect().GetBottomLeft()); return;
                default: break;
            }
            if (k == WXK_F10 && e.ShiftDown()) { view_->ShowMenu(SelRect().GetBottomLeft()); return; }
            if (plain && k == 'E') { view_->EnterSelected(); return; }
            if (plain && k == 'S') { view_->SkipSelected(); return; }
            if (plain && k == 'P') { view_->PauseSelected(); return; }
            if (plain && k == 'L') { view_->NewLoan(); return; }
            if (plain && k == 'N') { view_->NewSchedule(); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(view_->Rows().size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Schedules");
            auto& r = view_->Rows()[id - 1];
            if (r.kind == SchedRow::Section) return r.title + wxString::Format(", %d", r.count);
            wxString s = schedui::ScheduleName(r.s) + ", " + schedui::StatusText(r.info, view_->Today());
            if (r.info.next) s += ", next " + theme::date(r.info.next->date) + ", " + amountText(r.s, r.info.next->amount);
            s += ", " + theme::u8(tf::describeRule(r.s.rec)) + ", " + r.account;
            if (r.s.mode == tf::ScheduleMode::Auto) s += ", entered automatically";
            return s;
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1 && id - 1 == view_->SelectedRow()) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            if (id >= 1) s |= wxACC_STATE_SYSTEM_SELECTABLE;
            return s;
        };
        acc->rect = [this](int id) { return RowRect(id - 1); };
        acc->action = [this](int id) {
            if (id >= 1) {
                view_->Select(id - 1);
                view_->EditSelected();
            }
        };
        acc->actionName = [](int) { return wxString("Edit"); };
        acc->focusedChild = [this] { return view_->SelectedRow() + 1; };
        SetAccessible(acc);
    }

    void Changed() {
        tops_.clear();
        int y = 0;
        for (auto& r : view_->Rows()) {
            tops_.push_back(y);
            y += r.kind == SchedRow::Section ? kSectionH : kRowH;
        }
        total_ = y;
        SetVirtualSize(-1, total_ + kFooterH + 16);
        Refresh();
    }
    void EnsureVisible(int r) {
        if (r < 0 || r >= static_cast<int>(tops_.size())) return;
        int unit = 4;
        int top = GetViewStart().y * unit;
        int h = GetClientSize().y - kFooterH;
        int rh = view_->Rows()[r].kind == SchedRow::Section ? kSectionH : kRowH;
        if (tops_[r] < top) Scroll(0, tops_[r] / unit);
        else if (tops_[r] + rh > top + h) Scroll(0, (tops_[r] + rh - h) / unit + 1);
        Refresh();
    }
    wxRect SelRect() const { return RowRect(view_->SelectedRow()); }
    void SetFooter(const wxString& s) {
        footer_ = s;
        Refresh();
    }

private:
    wxRect RowRect(int r) const {
        if (r < 0 || r >= static_cast<int>(tops_.size())) return wxRect();
        auto& cols = view_->Columns();
        int h = view_->Rows()[r].kind == SchedRow::Section ? kSectionH : kRowH;
        return wxRect(cols.left, tops_[r] - GetViewStart().y * 4, cols.right - cols.left, h);
    }
    int RowAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        if (p.y > GetClientSize().y - kFooterH) return -1;
        for (size_t i = 0; i < tops_.size(); ++i) {
            int h = view_->Rows()[i].kind == SchedRow::Section ? kSectionH : kRowH;
            if (u.y >= tops_[i] && u.y < tops_[i] + h) return static_cast<int>(i);
        }
        return -1;
    }
    void Move(int dir) {
        auto& rows = view_->Rows();
        int n = static_cast<int>(rows.size());
        int i = view_->SelectedRow() + dir;
        while (i >= 0 && i < n && rows[i].kind != SchedRow::Item) i += dir;
        if (i >= 0 && i < n) {
            view_->Select(i);
            EnsureVisible(i);
        }
    }
    void Jump(int i, int dir) {
        auto& rows = view_->Rows();
        int n = static_cast<int>(rows.size());
        while (i >= 0 && i < n && rows[i].kind != SchedRow::Item) i += dir;
        if (i >= 0 && i < n) {
            view_->Select(i);
            EnsureVisible(i);
        }
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto& cols = view_->Columns();
        auto csz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(cols.left, 0, cols.right - cols.left, csz.y - 12);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left, 0, cols.left, csz.y - 12);
        dc.DrawLine(cols.right - 1, 0, cols.right - 1, csz.y - 12);
        auto& rows = view_->Rows();
        tf::Date today = view_->Today();
        if (rows.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No schedules yet. Press Insert (or + New schedule) to add a bill, a paycheck or a transfer;", cols.left + 24, 22);
            dc.DrawText(L"\x201CMake recurring\x2026\x201D on any register transaction turns it into one.", cols.left + 24, 44);
        }
        int off = GetViewStart().y * 4;
        const wxColour hair = theme::blend(c.border, c.surface, 0.35);
        const wxColour secBg = theme::blend(c.appBg, c.surface, 0.45);
        dc.SetFont(theme::font(Font::Body));
        int textH = dc.GetCharHeight();
        int bodyBottom = csz.y - kFooterH - 12;
        for (size_t i = 0; i < rows.size(); ++i) {
            auto& r = rows[i];
            int h = r.kind == SchedRow::Section ? kSectionH : kRowH;
            int y = tops_[i] - off;
            if (y + h < 0) continue;
            if (y > bodyBottom) break;
            wxRect rr(cols.left + 1, y, cols.right - cols.left - 2, h);
            if (r.kind == SchedRow::Section) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(secBg));
                dc.DrawRectangle(rr);
                dc.SetPen(wxPen(c.border));
                if (i > 0) dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
                dc.DrawLine(rr.x, y + h - 1, rr.GetRight() + 1, y + h - 1);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.text);
                int ty = y + (h - dc.GetCharHeight()) / 2;
                dc.DrawText(r.title, cols.x[0] + kCellPad, ty);
                int lx = cols.x[0] + kCellPad + dc.GetTextExtent(r.title).x;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString::Format("   %d", r.count), lx, ty);
                if (!r.total.isZero()) {
                    dc.SetFont(theme::font(Font::SmallBold));
                    dc.SetTextForeground(r.total.cents > 0 ? c.positive : c.textMuted);
                    theme::drawTextRight(dc, "net " + theme::moneySigned(r.total), cols.x[SchedColumns::Amount] + cols.w[SchedColumns::Amount] - kCellPad, ty);
                }
                continue;
            }
            bool sel = static_cast<int>(i) == view_->SelectedRow();
            if (sel || static_cast<int>(i) == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(sel ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(rr);
                if (sel) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(cols.left, y, 3, h);
                }
            }
            if (i > 0 && rows[i - 1].kind == SchedRow::Item) {
                dc.SetPen(wxPen(hair));
                dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
            }
            bool inactive = r.info.status == tf::SchedStatus::Paused || r.info.status == tf::SchedStatus::Ended;
            int ty = y + (h - textH) / 2;
            schedui::DrawStatusPill(dc, r.info.status, schedui::StatusText(r.info, today), cols.x[SchedColumns::Status] + kCellPad - 2, y + h / 2);
            // name (+ how it is entered)
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(inactive ? c.textMuted : c.text);
            wxString nm = schedui::ScheduleName(r.s);
            int nameW = cols.w[SchedColumns::Name] - 2 * kCellPad - 22;
            theme::drawTextEllipsized(dc, nm, cols.x[SchedColumns::Name] + kCellPad, ty, nameW);
            int nx = cols.x[SchedColumns::Name] + kCellPad + std::min(nameW, dc.GetTextExtent(nm).x) + 8;
            if (r.s.mode == tf::ScheduleMode::Auto) drawGlyph(dc, kGlyphSync, 7.5, c.textFaint, nx, y + h / 2);
            if (r.s.loan.active()) drawGlyph(dc, kGlyphLoan, 7.5, c.textFaint, nx + (r.s.mode == tf::ScheduleMode::Auto ? 16 : 0), y + h / 2);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, r.account, cols.x[SchedColumns::Account] + kCellPad, ty, cols.w[SchedColumns::Account] - 2 * kCellPad);
            theme::drawTextEllipsized(dc, ruleShort(r.s.rec), cols.x[SchedColumns::Repeats] + kCellPad, ty,
                                      cols.w[SchedColumns::Repeats] - 2 * kCellPad);
            if (r.info.next) {
                bool late = r.info.next->date < today;
                dc.SetTextForeground(late ? c.negative : inactive ? c.textMuted : c.text);
                dc.DrawText(theme::date(r.info.next->date), cols.x[SchedColumns::Next] + kCellPad, ty);
                dc.SetFont(theme::font(Font::Numeric));
                tf::Money m = r.info.next->amount;
                dc.SetTextForeground(inactive ? c.textMuted : amountColour(m));
                theme::drawTextRight(dc, amountText(r.s, m), cols.x[SchedColumns::Amount] + cols.w[SchedColumns::Amount] - kCellPad, ty);
            } else {
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(L"\x2014", cols.x[SchedColumns::Next] + kCellPad, ty);
                dc.SetFont(theme::font(Font::Numeric));
                theme::drawTextRight(dc, amountText(r.s, r.s.amount()), cols.x[SchedColumns::Amount] + cols.w[SchedColumns::Amount] - kCellPad, ty);
            }
        }
        if (!rows.empty()) {
            int endY = total_ - off;
            if (endY < bodyBottom) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(cols.left + 1, endY, cols.right - 1, endY);
            }
        }
        // sticky totals footer
        int fy = csz.y - kFooterH - 12;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(cols.left + 1, fy, cols.right - cols.left - 2, kFooterH);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left, fy, cols.right, fy);
        // card bottom corners
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.appBg));
        dc.DrawRectangle(cols.left - 1, csz.y - 12, cols.right - cols.left + 2, 12);
        theme::fillRoundRect(dc, wxRect(cols.left, fy - 8, cols.right - cols.left, kFooterH + 8), theme::kRadius + 2, wxTransparentColour, c.border);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(cols.left + 1, fy + 1, cols.right - cols.left - 2, kFooterH - 6);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(footer_, cols.left + kCellPad, fy + (kFooterH - textH) / 2 - 1);
        // focus ring around the list
        if (HasFocus() && theme::focusRings() && view_->SelectedRow() >= 0) {
            wxRect r = SelRect();
            theme::fillRoundRect(dc, r, 2, wxTransparentColour, c.accent);
        }
    }

    SchedulesView* view_;
    std::vector<int> tops_;
    int total_ = 0;
    int hover_ = -1;
    wxString footer_;
};

// ---------------------------------------------------------------- detail panel

class SchedDetail : public wxPanel {
public:
    SchedDetail(wxWindow* parent, SchedulesView* v, AppContext& ctx)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(kDetailW, -1)), view_(v), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(kDetailW, -1));
        Bind(wxEVT_PAINT, &SchedDetail::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); Refresh(); e.Skip(); });
        enter_ = new FlatButton(this, "Enter now", ButtonStyle::Primary);
        skip_ = new FlatButton(this, "Skip", ButtonStyle::Secondary);
        edit_ = new FlatButton(this, L"Edit\x2026", ButtonStyle::Secondary);
        pause_ = new FlatButton(this, "Pause", ButtonStyle::Ghost);
        del_ = new FlatButton(this, "Delete", ButtonStyle::Danger);
        amort_ = new FlatButton(this, L"Amortization\x2026", ButtonStyle::Ghost);
        enter_->onClick = [this] { view_->EnterSelected(); };
        skip_->onClick = [this] { view_->SkipSelected(); };
        edit_->onClick = [this] { view_->EditSelected(); };
        pause_->onClick = [this] { view_->PauseSelected(); };
        del_->onClick = [this] { view_->DeleteSelected(); };
        amort_->onClick = [this] {
            if (auto* s = view_->Selected()) schedui::ShowAmortization(this, ctx_, s->id);
        };
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return accName_; };
        acc->role = [](int) { return wxROLE_SYSTEM_PANE; };
        SetAccessible(acc);
    }

    void Set(const tf::Schedule* s, const tf::ScheduleInfo* info) {
        has_ = s != nullptr;
        if (s) {
            s_ = *s;
            info_ = *info;
        }
        auto& L = *ctx_.ledger;
        upcoming_.clear();
        recent_.clear();
        if (has_) {
            tf::Date today = view_->Today();
            auto recs = tf::occRecords(L, s_.id);
            // next dates with the account's projected balance after each (all schedules counted)
            std::vector<tf::PendingOcc> next;
            if (!s_.paused) {
                tf::forEachOccurrence(s_.rec, [&](const tf::Occurrence& o) {
                    auto it = recs.find(o.nominal.ymd);
                    if (it != recs.end() && it->second.state != tf::OccState::Postponed) return true;
                    tf::Date d = it != recs.end() ? it->second.newDate : o.date;
                    next.push_back({s_.id, o, d, tf::occurrenceAmount(L, s_, o), it != recs.end()});
                    return next.size() < 6;
                });
            }
            tf::Date horizon = next.empty() ? today : next.back().date;
            auto fc = tf::forecast(L, today, horizon);
            tf::Money bal = L.balance(s_.accountId);
            for (auto& p : next) {
                tf::Money proj = bal;
                for (auto& f : fc)
                    if (f.date <= p.date) {
                        auto it = f.effects.find(s_.accountId);
                        if (it != f.effects.end()) proj += it->second;
                    }
                Line ln;
                ln.date = p.date;
                ln.amount = p.amount;
                ln.balance = proj;
                ln.late = p.date < today;
                if (s_.loan.active()) {
                    try {
                        auto t = tf::buildOccurrenceTxn(L, s_, p.occ, p.date);
                        ln.note = theme::money(t.amountFor(s_.loan.liabilityId)) + " principal + " + theme::money(t.amountFor(s_.loan.interestId)) +
                                  " interest";
                    } catch (...) {
                    }
                }
                upcoming_.push_back(ln);
            }
            std::vector<std::pair<tf::Date, Line>> rec;
            for (auto& [ymd, r] : recs) {
                if (r.state == tf::OccState::Postponed) continue;
                Line ln;
                ln.date = tf::adjustDate(r.nominal, s_.rec.adjust);
                ln.skipped = r.state == tf::OccState::Skipped;
                ln.autoEntered = r.autoEntered;
                if (r.state == tf::OccState::Entered)
                    if (auto t = L.transaction(r.txnId)) {
                        ln.date = t->date;
                        ln.amount = t->amountFor(s_.accountId);
                    }
                rec.push_back({ln.date, ln});
            }
            std::sort(rec.begin(), rec.end(), [](auto& a, auto& b) { return a.first > b.first; });
            for (size_t i = 0; i < rec.size() && i < 3; ++i) recent_.push_back(rec[i].second);
            entered_ = 0;
            for (auto& [ymd, r] : recs)
                if (r.state == tf::OccState::Entered) ++entered_;
            auto* a = L.account(s_.accountId);
            acctName_ = a ? theme::u8(a->name) : wxString();
            counter_ = schedui::CounterLabel(L, s_);
            pause_->SetLabelText(s_.paused ? "Resume" : "Pause");
            bool canEnter = info_.next.has_value() && !s_.paused;
            enter_->SetEnabledLook(canEnter);
            skip_->SetEnabledLook(canEnter);
            enter_->SetLabelText(canEnter && info_.next->date > today ? "Enter early" : "Enter now");
            if (s_.loan.active()) {
                auto rows = tf::amortize(s_.loan);
                loanBal_ = s_.loan.principal;
                for (auto& [ymd, r] : recs)
                    if (r.state == tf::OccState::Entered)
                        if (auto o = tf::occurrenceByNominal(s_.rec, r.nominal); o && o->index < static_cast<int>(rows.size()))
                            loanBal_ -= rows[o->index].principal;
                loanCount_ = static_cast<int>(rows.size());
            }
            accName_ = schedui::ScheduleName(s_) + ", " + schedui::StatusText(info_, today);
        } else {
            accName_ = "No schedule selected";
        }
        for (wxWindow* w : std::initializer_list<wxWindow*>{enter_, skip_, edit_, pause_, del_}) w->Show(has_);
        amort_->Show(has_ && s_.loan.active());
        Place();
        Refresh();
    }

private:
    struct Line {
        tf::Date date;
        tf::Money amount, balance;
        wxString note;
        bool late = false, skipped = false, autoEntered = false;
    };

    int ButtonsY() const { return 190; }

    void Place() {
        int x = 20, y = ButtonsY();
        for (FlatButton* b : {enter_, skip_, edit_}) {
            b->SetPosition(wxPoint(x, y));
            x += b->GetSize().x + 8;
        }
        x = 14;
        y += 40;
        for (FlatButton* b : {pause_, del_, amort_}) {
            if (!b->IsShown()) continue;
            b->SetPosition(wxPoint(x, y));
            x += b->GetSize().x + 2;
        }
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto sz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y - 12), theme::kRadius + 2, c.surface, c.border);
        if (!has_) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Select a schedule to see its dates.", 20, 24);
            return;
        }
        tf::Date today = view_->Today();
        int x = 20, w = sz.x - 40;
        int y = 18;
        dc.SetFont(theme::fontOf(13, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(c.text);
        theme::drawTextEllipsized(dc, schedui::ScheduleName(s_), x, y, w - 120);
        schedui::DrawStatusPill(dc, info_.status, schedui::StatusText(info_, today),
                                sz.x - 20 - StatusW(dc, schedui::StatusText(info_, today)), y + 12);
        y += 30;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString who = theme::u8(s_.payee);
        theme::drawTextEllipsized(dc, (who.empty() ? wxString() : who + kDot) + acctName_ + wxString(L" \x2192 ") + counter_, x, y, w);
        y += 24;
        tf::Money amt = info_.next ? info_.next->amount : s_.amount();
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(amt.cents > 0 ? c.positive : c.text);
        wxString big = (s_.estimated ? wxString("~") : wxString()) + (amt.cents > 0 ? "+" : "-") + theme::money(amt.abs());
        dc.DrawText(big, x - 1, y);
        int bx = x + dc.GetTextExtent(big).x + 10;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(s_.estimated ? wxString("estimated") : info_.next ? "on " + theme::date(info_.next->date) : wxString(), bx, y + 12);
        y += 40;
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        wxString rule = theme::u8(tf::describeRule(s_.rec));
        theme::drawTextEllipsized(dc, rule, x, y, w);
        y += 20;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString how = s_.mode == tf::ScheduleMode::Auto
                           ? (s_.remindDays ? wxString::Format("Entered automatically %d days early", s_.remindDays) : wxString("Entered automatically on the day"))
                           : wxString::Format("Reminds you %d day%s ahead", s_.remindDays, s_.remindDays == 1 ? "" : "s");
        if (s_.rec.adjust != tf::WeekendAdjust::None) how += kDot + (s_.rec.adjust == tf::WeekendAdjust::Before ? "weekends: day before" : "weekends: day after");
        theme::drawTextEllipsized(dc, how, x, y, w);
        y += 18;
        wxString ends;
        if (s_.loan.active()) ends = wxString::Format("%d of %d paid", entered_, loanCount_) + kDot + "owed " + theme::money(loanBal_);
        else if (s_.rec.endMode == tf::EndMode::AfterCount) ends = wxString::Format("%d of %d done", entered_, s_.rec.endCount);
        else if (s_.rec.endMode == tf::EndMode::OnDate) ends = "Ends " + theme::date(s_.rec.endDate);
        else ends = s_.rec.freq == tf::Freq::Once ? wxString("Happens once") : wxString("No end date");
        theme::drawTextEllipsized(dc, ends, x, y, w);

        // buttons sit at ButtonsY .. +72
        y = ButtonsY() + 84;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(x, y - 8, sz.x - 20, y - 8);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(s_.paused ? "PAUSED: NOTHING IS DUE" : "NEXT DATES", x, y + 2);
        dc.SetFont(theme::font(Font::Small));
        theme::drawTextRight(dc, "balance after", sz.x - 20, y + 2);
        y += 24;
        bool loan = s_.loan.active();
        int lh = loan ? 38 : 26;
        for (auto& ln : upcoming_) {
            if (y + lh > sz.y - 150) break;
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(ln.late ? c.negative : c.textMuted);
            static const char* wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
            dc.DrawText(wd[ln.date.weekday()], x, y);
            dc.SetTextForeground(ln.late ? c.negative : c.text);
            dc.DrawText(theme::date(ln.date), x + 34, y);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(ln.amount.cents > 0 ? c.positive : c.text);
            theme::drawTextRight(dc, amountText(s_, ln.amount), x + 214, y);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(ln.balance.cents < 0 ? c.negative : c.textMuted);
            theme::drawTextRight(dc, theme::money(ln.balance), sz.x - 20, y + 1);
            if (!ln.note.empty()) {
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(ln.note, x + 34, y + 18);
            }
            y += lh;
        }
        if (upcoming_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(s_.paused ? "Resume it to see its dates." : "No more dates.", x, y);
            y += 22;
        }
        // recent
        y += 8;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(x, y, sz.x - 20, y);
        y += 10;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("RECENT", x, y);
        dc.SetFont(theme::font(Font::Small));
        theme::drawTextRight(dc, wxString::Format("%d entered", entered_), sz.x - 20, y);
        y += 22;
        if (recent_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Nothing entered yet.", x, y);
        }
        for (auto& ln : recent_) {
            if (y + 22 > sz.y - 16) break;
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::date(ln.date), x + 34, y);
            dc.SetFont(theme::font(Font::Small));
            wxString what = ln.skipped ? wxString("skipped") : ln.autoEntered ? wxString("entered automatically") : wxString("entered");
            dc.SetTextForeground(ln.skipped ? c.textFaint : c.positive);
            dc.DrawText(what, x + 120, y + 1);
            if (!ln.skipped) {
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, theme::money(ln.amount.abs()), sz.x - 20, y);
            }
            y += 22;
        }
    }

    int StatusW(wxDC& dc, const wxString& t) {
        dc.SetFont(theme::font(Font::SmallBold));
        return dc.GetTextExtent(t).x + 26;
    }

    SchedulesView* view_;
    AppContext& ctx_;
    bool has_ = false;
    tf::Schedule s_;
    tf::ScheduleInfo info_;
    std::vector<Line> upcoming_, recent_;
    wxString acctName_, counter_, accName_;
    int entered_ = 0, loanCount_ = 0;
    tf::Money loanBal_;
    FlatButton *enter_, *skip_, *edit_, *pause_, *del_, *amort_;
};

// ---------------------------------------------------------------- view

SchedulesView::SchedulesView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new SchedHeader(this);
    s->Add(header_, 0, wxEXPAND);

    auto* bar = new FormPanel(this);
    bar->SetBackgroundColour(colors().appBg);
    bar->SetMinSize(wxSize(-1, kToolbarH));
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    filter_ = new schedui::ChoiceChips(bar, "Show", {"All", "Bills", "Income", "Transfers"});
    filter_->onChange = [this](int) { Rebuild(); };
    auto* sl = bar->AddLabel("Filter", true);
    sl->Hide();
    search_ = bar->AddText({}, 0, "Filter schedules");
    search_->SetName("Filter schedules");
    search_->SetMinSize(wxSize(220, -1));
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Rebuild(); e.Skip(); });
    search_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE && !search_->IsEmpty()) search_->Clear();
        else if (e.GetKeyCode() == WXK_DOWN || e.GetKeyCode() == WXK_RETURN) grid_->SetFocus();
        else e.Skip();
    });
    due_ = new FlatButton(bar, "Review due", ButtonStyle::Secondary);
    due_->onClick = [this] { ReviewDue(); };
    loan_ = new FlatButton(bar, L"Loan\x2026", ButtonStyle::Secondary);
    loan_->SetAccessibleName("New loan payment schedule");
    loan_->onClick = [this] { NewLoan(); };
    add_ = new FlatButton(bar, "+ New schedule", ButtonStyle::Primary);
    add_->onClick = [this] { NewSchedule(); };
    bs->Add(filter_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin);
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 22);
    bs->AddStretchSpacer(1);
    bs->Add(due_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(loan_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(add_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin);
    bar->SetSizer(bs);
    s->Add(bar, 0, wxEXPAND);

    auto* body = new wxBoxSizer(wxHORIZONTAL);
    auto* left = new wxBoxSizer(wxVERTICAL);
    colHead_ = new SchedColumnHeader(this, this);
    left->Add(colHead_, 0, wxEXPAND | wxTOP, 4);
    grid_ = new SchedGrid(this, this);
    left->Add(grid_, 1, wxEXPAND);
    body->Add(left, 1, wxEXPAND);
    detail_ = new SchedDetail(this, this, ctx_);
    body->Add(detail_, 0, wxEXPAND | wxTOP | wxRIGHT, 4);
    body->AddSpacer(kMargin - 4);
    s->Add(body, 1, wxEXPAND);
    SetSizer(s);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this] { Relayout(); });
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'F' && e.GetModifiers() == wxMOD_CONTROL) {
            search_->SetFocus();
            search_->SelectAll();
            return;
        }
        if (e.GetKeyCode() == WXK_INSERT && !e.HasAnyModifiers()) {
            NewSchedule();
            return;
        }
        // single-key commands work anywhere on the screen except while typing in a box or a
        // chip group (where letters pick an option)
        wxWindow* f = wxWindow::FindFocus();
        bool typing = dynamic_cast<wxTextCtrl*>(f) || dynamic_cast<schedui::ChoiceChips*>(f);
        if (!typing && !e.HasAnyModifiers() && f != grid_) {
            switch (e.GetKeyCode()) {
                case 'E': EnterSelected(); return;
                case 'S': SkipSelected(); return;
                case 'P': PauseSelected(); return;
                case 'L': NewLoan(); return;
                case 'N': NewSchedule(); return;
                case WXK_DELETE: DeleteSelected(); return;
                default: break;
            }
        }
        e.Skip();
    });
}

void SchedulesView::Relayout() {
    int w = GetClientSize().x;
    cols_.layout(kMargin, w - kMargin - kDetailW - 16 - kMargin);
    header_->Refresh();
    colHead_->Refresh();
    grid_->Refresh();
}

tf::Date SchedulesView::Today() const { return schedui::Today(ctx_); }

void SchedulesView::Reload() {
    all_ = tf::listSchedules(*ctx_.ledger);
    Rebuild();
}

void SchedulesView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId) selId_ = req.accountId;  // a schedule id (from a register row)
    Rebuild();
    // the list takes the keyboard, so Insert / E / S / Enter work at once
    if (!ctx_.screenshotMode) CallAfter([this] { grid_->SetFocus(); });
}

void SchedulesView::Rebuild() {
    auto& L = *ctx_.ledger;
    tf::Date today = Today();
    tf::Date horizon = today.addDays(30);
    cols_.layout(kMargin, GetClientSize().x - kMargin - kDetailW - 16 - kMargin);
    int f = filter_->Selection();
    wxString q = search_->GetValue().Lower().Strip(wxString::both);
    std::vector<SchedRow> attention, soon, later, inactive;
    SchedHeaderData hd;
    hd.horizon = horizon;
    int counts[4] = {0, 0, 0, 0};
    for (auto& s : all_) {
        SchedRow r;
        r.s = s;
        r.info = tf::scheduleInfo(L, s, today);
        auto* a = L.account(s.accountId);
        r.account = a ? theme::u8(a->name) : wxString();
        r.counter = schedui::CounterLabel(L, s);
        bool transfer = s.isTransfer(L);
        bool income = !transfer && !s.loan.active() && s.amount().cents > 0;
        int kind = transfer ? 3 : income ? 2 : 1;
        counts[0]++;
        counts[kind]++;
        hd.schedules++;
        if (f != 0 && f != kind) continue;
        if (!q.empty()) {
            wxString hay = (schedui::ScheduleName(s) + " " + theme::u8(s.payee) + " " + r.counter + " " + r.account).Lower();
            if (!hay.Contains(q)) continue;
        }
        switch (r.info.status) {
            case tf::SchedStatus::Overdue:
            case tf::SchedStatus::Due: attention.push_back(r); break;
            case tf::SchedStatus::Paused:
            case tf::SchedStatus::Ended: inactive.push_back(r); break;
            default:
                if (r.info.next && r.info.next->date <= horizon) soon.push_back(r);
                else later.push_back(r);
        }
    }
    filter_->SetItemLabel(0, wxString::Format("All %d", counts[0]));
    filter_->SetItemLabel(1, wxString::Format("Bills %d", counts[1]));
    filter_->SetItemLabel(2, wxString::Format("Income %d", counts[2]));
    filter_->SetItemLabel(3, wxString::Format("Transfers %d", counts[3]));
    filter_->GetParent()->Layout();
    auto byNext = [](const SchedRow& a, const SchedRow& b) {
        tf::Date da = a.info.next ? a.info.next->date : tf::Date(99991231), db = b.info.next ? b.info.next->date : tf::Date(99991231);
        if (da != db) return da < db;
        return a.s.name < b.s.name;
    };
    for (auto* v : {&attention, &soon, &later}) std::stable_sort(v->begin(), v->end(), byNext);
    std::stable_sort(inactive.begin(), inactive.end(), [](const SchedRow& a, const SchedRow& b) { return a.s.name < b.s.name; });
    rows_.clear();
    auto add = [&](const wxString& title, std::vector<SchedRow>& v) {
        if (v.empty()) return;
        SchedRow h;
        h.kind = SchedRow::Section;
        h.title = title;
        h.count = static_cast<int>(v.size());
        for (auto& r : v)
            if (r.info.next && r.info.status != tf::SchedStatus::Paused) h.total += r.info.status == tf::SchedStatus::Overdue || r.info.status == tf::SchedStatus::Due
                                                                                       ? r.info.dueAmount
                                                                                       : r.info.next->amount;
        rows_.push_back(h);
        for (auto& r : v) rows_.push_back(r);
    };
    add("Needs attention", attention);
    add("Next 30 days", soon);
    add("Later", later);
    add("Paused and ended", inactive);

    // header + footer numbers from the forecast (every active schedule)
    auto fc = tf::forecast(L, today, horizon);
    std::map<tf::Id, tf::Money> effect;
    std::map<tf::Id, int> touches;
    int outN = 0, inN = 0;
    for (auto& fi : fc) {
        for (auto& [id, m] : fi.effects) {
            effect[id] += m;
            touches[id]++;
        }
        auto s = std::find_if(all_.begin(), all_.end(), [&](const tf::Schedule& x) { return x.id == fi.scheduleId; });
        bool transfer = s != all_.end() && s->isTransfer(L);
        if (fi.overdue || fi.date <= today.addDays(s != all_.end() ? s->remindDays : 0)) {
            // counted in "needs attention"
        }
        if (fi.date < today) continue;
        if (transfer) continue;
        if (fi.amount.cents < 0) {
            hd.out += -fi.amount;
            ++outN;
        } else {
            hd.in += fi.amount;
            ++inN;
        }
    }
    hd.outCount = outN;
    hd.inCount = inN;
    for (auto& r : attention) {
        hd.attention += r.info.pendingDue;
        hd.attentionAmt += r.info.dueAmount;
        if (r.info.status == tf::SchedStatus::Overdue) ++hd.overdue;
    }
    std::vector<std::pair<tf::Id, tf::Money>> eff(effect.begin(), effect.end());
    // the accounts most bills touch first (the checking account), then by how much they move
    std::sort(eff.begin(), eff.end(), [&](auto& a, auto& b) {
        if (touches[a.first] != touches[b.first]) return touches[a.first] > touches[b.first];
        return a.second.abs() > b.second.abs();
    });
    for (auto& [id, m] : eff) {
        auto* a = L.account(id);
        if (!a || hd.proj.size() >= 3) continue;
        tf::Money now = L.balance(id);
        hd.proj.push_back({theme::u8(a->name), now, now + m});
    }
    header_->Set(hd);
    tf::Money net = hd.in - hd.out;
    grid_->SetFooter(wxString::Format("Next 30 days, to %s", theme::date(horizon)) + kDot + wxString::Format("%d payments ", outN) +
                     theme::money(hd.out) + kDot + wxString::Format("%d deposits +", inN) + theme::money(hd.in) + kDot + "net " +
                     theme::moneySigned(net) + kDot + "transfers not counted");
    due_->SetLabelText(hd.attention ? wxString::Format("Review due (%d)", hd.attention) : wxString("Review due"));
    due_->GetParent()->Layout();

    // selection
    sel_ = -1;
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].kind == SchedRow::Item && rows_[i].s.id == selId_) sel_ = static_cast<int>(i);
    if (sel_ < 0)
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].kind == SchedRow::Item) { sel_ = static_cast<int>(i); break; }
    grid_->Changed();
    if (sel_ >= 0) {
        selId_ = rows_[sel_].s.id;
        detail_->Set(&rows_[sel_].s, &rows_[sel_].info);
    } else {
        detail_->Set(nullptr, nullptr);
    }
}

bool SchedulesView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") {
        grid_->SetFocus();
        return true;
    }
    if (state == "loan" || state == "selected") {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].kind == SchedRow::Item && (state == "loan" ? rows_[i].s.loan.active() : rows_[i].s.name == "Paycheck")) Select(static_cast<int>(i));
        grid_->SetFocus();
        return true;
    }
    return false;
}

const tf::Schedule* SchedulesView::Selected() const {
    return sel_ >= 0 && sel_ < static_cast<int>(rows_.size()) && rows_[sel_].kind == SchedRow::Item ? &rows_[sel_].s : nullptr;
}

void SchedulesView::Select(int row) {
    if (row < 0 || row >= static_cast<int>(rows_.size()) || rows_[row].kind != SchedRow::Item) return;
    sel_ = row;
    selId_ = rows_[row].s.id;
    detail_->Set(&rows_[row].s, &rows_[row].info);
    grid_->Refresh();
}

void SchedulesView::NewSchedule() {
    tf::Id id = schedui::NewSchedule(this, ctx_);
    if (id) {
        selId_ = id;
        Reload();
    }
    grid_->SetFocus();
}

void SchedulesView::NewLoan() {
    tf::Id id = schedui::NewLoan(this, ctx_);
    if (id) {
        selId_ = id;
        Reload();
    }
    grid_->SetFocus();
}

void SchedulesView::EditSelected() {
    if (auto* s = Selected()) {
        tf::Id id = s->id;
        schedui::EditSchedule(this, ctx_, id);
        grid_->SetFocus();
    }
}

void SchedulesView::DeleteSelected() {
    if (auto* s = Selected()) schedui::DeleteSchedule(ctx_, s->id);
}

void SchedulesView::PauseSelected() {
    if (auto* s = Selected()) schedui::TogglePause(ctx_, s->id);
}

void SchedulesView::EnterSelected(bool datedToday) {
    if (auto* s = Selected()) schedui::EnterNext(ctx_, s->id, datedToday);
}

void SchedulesView::SkipSelected() {
    if (auto* s = Selected()) schedui::SkipNext(ctx_, s->id);
}

void SchedulesView::ReviewDue() { schedui::ShowDue(this, ctx_, false); }

void SchedulesView::ShowMenu(const wxPoint& pt) {
    enum { kEdit = 1, kEnter, kEnterToday, kSkip, kPause, kDelete, kAmort, kNew, kLoan, kDue };
    const tf::Schedule* s = Selected();
    wxMenu m;
    if (s) {
        auto info = tf::scheduleInfo(*ctx_.ledger, *s, Today());
        wxString when = info.next ? " (" + theme::date(info.next->date) + ")" : wxString();
        m.Append(kEdit, L"&Edit schedule\x2026\tEnter");
        m.AppendSeparator();
        m.Append(kEnter, "E&nter next" + when + "\tE")->Enable(info.next.has_value() && !s->paused);
        m.Append(kEnterToday, "Enter next, dated &today")->Enable(info.next.has_value() && !s->paused);
        m.Append(kSkip, "&Skip next" + when + "\tS")->Enable(info.next.has_value() && !s->paused);
        m.AppendSeparator();
        m.Append(kPause, s->paused ? "&Resume\tP" : "&Pause\tP");
        if (s->loan.active()) m.Append(kAmort, L"&Amortization table\x2026");
        m.Append(kDelete, "&Delete schedule\tDel");
        m.AppendSeparator();
    }
    m.Append(kNew, L"&New schedule\x2026\tIns");
    m.Append(kLoan, L"New &loan payments\x2026\tL");
    m.Append(kDue, L"Review &due\x2026\tCtrl+Shift+R");
    int choice = GetPopupMenuSelectionFromUser(m, grid_->ClientToScreen(pt) - ClientToScreen(wxPoint(0, 0)));
    tf::Id id = s ? s->id : tf::kNoId;
    switch (choice) {
        case kEdit: EditSelected(); break;
        case kEnter: schedui::EnterNext(ctx_, id); break;
        case kEnterToday: schedui::EnterNext(ctx_, id, true); break;
        case kSkip: schedui::SkipNext(ctx_, id); break;
        case kPause: schedui::TogglePause(ctx_, id); break;
        case kAmort: schedui::ShowAmortization(this, ctx_, id); break;
        case kDelete: schedui::DeleteSchedule(ctx_, id); break;
        case kNew: NewSchedule(); break;
        case kLoan: NewLoan(); break;
        case kDue: ReviewDue(); break;
        default: break;
    }
}
