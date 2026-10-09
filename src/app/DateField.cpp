#include "DateField.h"

#include <wx/msw/wrapwin.h>
#include <dwmapi.h>

#include <wx/app.h>
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/eventfilter.h>
#include <wx/popupwin.h>

#include <algorithm>
#include <array>

#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr wchar_t kCalendarGlyph = 0xE787, kChevronLeft = 0xE76B, kChevronRight = 0xE76C;

// Popup geometry (DIP)
constexpr int kPad = 12;
constexpr int kCellW = 36, kCellH = 32;
constexpr int kHeadH = 50;     // month label + arrows
constexpr int kDowH = 24;      // weekday initials
constexpr int kFootH = 44;     // Today link
constexpr int kNavSize = 28;
constexpr int kButtonW = 20;   // calendar button inside the box

DateField* s_open = nullptr;  // the field whose popup is showing

tf::Date parseText(const wxTextCtrl* t) {
    auto d = tf::Date::parse(theme::s8(t->GetValue()));
    return d ? *d : tf::Date();
}

// Closes the open calendar on a click anywhere outside it (and outside its button), and when
// the window it belongs to is deactivated, moved or minimized.
class OutsideClickFilter : public wxEventFilter {
public:
    int FilterEvent(wxEvent& e) override {
        if (!s_open || !s_open->PopupShown()) return Event_Skip;
        const wxEventType t = e.GetEventType();
        DateField* f = s_open;
        if (t == wxEVT_LEFT_DOWN || t == wxEVT_RIGHT_DOWN || t == wxEVT_MIDDLE_DOWN || t == wxEVT_LEFT_DCLICK ||
            t == wxEVT_RIGHT_DCLICK) {
            auto* w = wxDynamicCast(e.GetEventObject(), wxWindow);
            wxWindow* popup = DateField::ShownPopup();
            bool inside = false;
            for (wxWindow* p = w; p && !inside; p = p->IsTopLevel() && p != popup ? nullptr : p->GetParent())
                inside = p == popup || p == f;
            if (!inside) f->CallAfter([f] { f->ClosePopup(); });
        } else if ((t == wxEVT_ACTIVATE || t == wxEVT_MOVE || t == wxEVT_ICONIZE) && !f->Context().screenshotMode) {
            auto* w = wxDynamicCast(e.GetEventObject(), wxWindow);
            if (w && w == wxGetTopLevelParent(f->Text())) {
                if (t != wxEVT_ACTIVATE || !static_cast<wxActivateEvent&>(e).GetActive()) f->CallAfter([f] { f->ClosePopup(); });
            }
        }
        return Event_Skip;
    }
};
OutsideClickFilter s_filter;
bool s_filterOn = false;
}  // namespace

// ---------------------------------------------------------------- popup calendar

class DateCalendarPopup : public wxPopupWindow {
public:
    DateCalendarPopup(DateField* owner, wxWindow* parent) : wxPopupWindow(parent, wxBORDER_NONE), owner_(owner) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetFont(theme::font(Font::Body));
        SetSize(FromDIP(wxSize(2 * kPad + 7 * kCellW, kHeadH + kDowH + 6 * kCellH + 8 + kFootH)));
        Bind(wxEVT_PAINT, &DateCalendarPopup::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { SetHover(HitTest(e.GetPosition())); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { SetHover(kNone); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { Click(HitTest(e.GetPosition())); });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) { Click(HitTest(e.GetPosition())); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) { MoveMonths(e.GetWheelRotation() > 0 ? -1 : 1); });
        SetCursor(wxCursor(wxCURSOR_HAND));
    }
    ~DateCalendarPopup() override {
        if (owner_ && owner_->popup_ == this) owner_->popup_ = nullptr;
    }
    bool AcceptsFocus() const override { return false; }
    void Detach() { owner_ = nullptr; }

    tf::Date Cursor() const { return cursor_; }
    void SetCursorDate(tf::Date d) {
        if (!d.valid() || d == cursor_) return;
        cursor_ = d;
        Refresh();
    }
    void MoveDays(int n) { SetCursorDate(cursor_.addDays(n)); }
    void MoveMonths(int n) { SetCursorDate(cursor_.addMonths(n)); }
    void Open(tf::Date at, tf::Date today) {
        cursor_ = at;
        today_ = today;
        hover_ = kNone;
        // Windows 11: rounded corners like the app's menus and cards
        DWORD pref = 2;  // DWMWCP_ROUND
        ::DwmSetWindowAttribute(static_cast<HWND>(GetHWND()), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
        Refresh();
    }

    // Never take activation or focus: the keyboard stays in the date box.
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override {
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        return wxPopupWindow::MSWWindowProc(msg, wParam, lParam);
    }
    void MSWDismissUnfocusedPopup() override {
        if (owner_ && !owner_->Context().screenshotMode) owner_->CallAfter([o = owner_] { o->ClosePopup(); });
    }

private:
    // hit targets: 0..41 day cells, then these
    static constexpr int kNone = -1, kPrev = 100, kNext = 101, kToday = 102;

    wxRect CellRect(int i) const {
        int x = FromDIP(kPad) + (i % 7) * FromDIP(kCellW);
        int y = FromDIP(kHeadH + kDowH) + (i / 7) * FromDIP(kCellH);
        return wxRect(x, y, FromDIP(kCellW), FromDIP(kCellH));
    }
    wxRect NavRect(bool next) const {
        int w = GetClientSize().x;
        int x = w - FromDIP(kPad) - FromDIP(kNavSize) * (next ? 1 : 2) - (next ? 0 : FromDIP(4));
        return wxRect(x, (FromDIP(kHeadH) - FromDIP(kNavSize)) / 2 + FromDIP(2), FromDIP(kNavSize), FromDIP(kNavSize));
    }
    wxRect FootRect() const {
        auto sz = GetClientSize();
        return wxRect(0, sz.y - FromDIP(kFootH), sz.x, FromDIP(kFootH));
    }
    wxRect TodayRect() const {
        wxRect f = FootRect();
        return wxRect(FromDIP(kPad), f.y + FromDIP(6), f.width - 2 * FromDIP(kPad), f.height - FromDIP(12));
    }
    int HitTest(wxPoint p) const {
        if (NavRect(false).Contains(p)) return kPrev;
        if (NavRect(true).Contains(p)) return kNext;
        if (TodayRect().Contains(p)) return kToday;
        for (int i = 0; i < 42; ++i)
            if (CellRect(i).Contains(p)) return i;
        return kNone;
    }
    void SetHover(int h) {
        if (h == hover_) return;
        hover_ = h;
        Refresh();
    }
    void Click(int h) {
        if (!owner_) return;
        if (h == kPrev) return MoveMonths(-1);
        if (h == kNext) return MoveMonths(1);
        if (h == kToday) return owner_->Pick(today_);
        if (h >= 0 && h < 42) {
            auto grid = tf::Date::monthGrid(cursor_.year(), cursor_.month());
            owner_->Pick(grid[static_cast<size_t>(h)]);
        }
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        const wxSize sz = GetClientSize();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();

        // header: month and year, prev / next
        // "October" in the text colour, the year muted
        wxString title = theme::u8(tf::monthKeyLabel(cursor_.monthKey(), true));
        wxString monthName = title.BeforeLast(' '), year = title.AfterLast(' ');
        dc.SetFont(theme::fontOf(11, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(c.text);
        auto ts = dc.GetTextExtent(monthName);
        int hx = FromDIP(kPad) + FromDIP(8), hy = (FromDIP(kHeadH) - ts.y) / 2 + FromDIP(2);
        dc.DrawText(monthName, hx, hy);
        dc.SetFont(theme::fontOf(11, wxFONTWEIGHT_NORMAL));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(year, hx + ts.x + FromDIP(6), hy);
        for (bool next : {false, true}) {
            wxRect r = NavRect(next);
            bool hot = hover_ == (next ? kNext : kPrev);
            if (hot) theme::fillRoundRect(dc, r, theme::kRadius, c.accentSoft);
            dc.SetFont(theme::fontAt(Font::Icon, 9.5));
            dc.SetTextForeground(hot ? c.accent : c.text);
            wxString g(next ? kChevronRight : kChevronLeft);
            auto gs = dc.GetTextExtent(g);
            dc.DrawText(g, r.x + (r.width - gs.x) / 2, r.y + (r.height - gs.y) / 2);
        }

        // weekday initials
        static const char* const kDow[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
        dc.SetFont(theme::font(Font::SmallBold));
        for (int i = 0; i < 7; ++i) {
            wxRect r = CellRect(i);
            r.y = FromDIP(kHeadH);
            r.height = FromDIP(kDowH);
            dc.SetTextForeground(i == 0 || i == 6 ? c.textFaint : c.textMuted);
            auto s = dc.GetTextExtent(kDow[i]);
            dc.DrawText(kDow[i], r.x + (r.width - s.x) / 2, r.y + (r.height - s.y) / 2 - FromDIP(2));
        }

        // days
        auto grid = tf::Date::monthGrid(cursor_.year(), cursor_.month());
        const int inset = FromDIP(2);
        for (int i = 0; i < 42; ++i) {
            tf::Date d = grid[static_cast<size_t>(i)];
            wxRect r = CellRect(i);
            r.Deflate(inset);
            bool inMonth = d.month() == cursor_.month();
            bool weekend = i % 7 == 0 || i % 7 == 6;
            bool sel = d == cursor_, today = d == today_, hot = hover_ == i;
            wxColour fg = !inMonth ? c.textFaint : weekend ? c.textMuted : c.text;
            if (sel) {
                theme::fillRoundRect(dc, r, theme::kRadius, hot ? theme::blend(c.accent, c.text, 0.15) : c.accent);
                fg = c.accentText;
            } else if (today) {
                theme::fillRoundRect(dc, r, theme::kRadius, hot ? c.rowHover : c.surface, c.accent);
                fg = c.accent;
            } else if (hot) {
                theme::fillRoundRect(dc, r, theme::kRadius, c.rowSelected);
            }
            dc.SetFont(theme::font(sel || today ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(fg);
            wxString s = wxString::Format("%d", d.day());
            auto ss = dc.GetTextExtent(s);
            int ty = r.y + (r.height - ss.y) / 2;
            dc.DrawText(s, r.x + (r.width - ss.x) / 2, ty - (today ? FromDIP(2) : 0));
            if (today) {  // dot under today's number
                int dr = std::max(1, FromDIP(2));
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(sel ? c.accentText : c.accent));
                dc.DrawCircle(r.x + r.width / 2, r.GetBottom() - FromDIP(5), dr);
            }
        }

        // footer: Today link
        wxRect f = FootRect();
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, f.y, sz.x, f.y);
        wxRect tr = TodayRect();
        bool hot = hover_ == kToday;
        if (hot) theme::fillRoundRect(dc, tr, theme::kRadius, c.accentSoft);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.accent);
        auto ls = dc.GetTextExtent("Today");
        int lx = tr.x + FromDIP(8), ly = tr.y + (tr.height - ls.y) / 2;
        dc.DrawText("Today", lx, ly);
        static const char* const kDowLong[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
        wxString when = wxString(kDowLong[today_.weekday()]) + ", " + theme::date(today_);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.textMuted);
        auto ws = dc.GetTextExtent(when);
        dc.DrawText(when, tr.GetRight() - FromDIP(8) - ws.x, tr.y + (tr.height - ws.y) / 2);

        // hairline frame (Windows 11 rounds the window corners)
        dc.SetPen(wxPen(c.borderStrong));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0, 0, sz.x, sz.y);
    }

    DateField* owner_;
    tf::Date cursor_, today_;
    int hover_ = kNone;
};

// ---------------------------------------------------------------- DateField

DateField* DateField::Attach(wxTextCtrl* text, const AppContext& ctx, wxSize boxPad) { return new DateField(text, ctx, boxPad); }

DateField::DateField(wxTextCtrl* text, const AppContext& ctx, wxSize boxPad)
    : wxWindow(text, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), text_(text), ctx_(ctx), boxPad_(boxPad) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetCursor(wxCursor(wxCURSOR_HAND));
    SetToolTip("Choose a date (Alt+Down)");
    // the edit must not paint over its button
    HWND h = static_cast<HWND>(text_->GetHWND());
    ::SetWindowLongPtr(h, GWL_STYLE, ::GetWindowLongPtr(h, GWL_STYLE) | WS_CLIPCHILDREN);
    wxSize m = text_->GetMinSize();
    if (m.x > 0) text_->SetMinSize(wxSize(m.x + FromDIP(kButtonW), m.y));

    Bind(wxEVT_PAINT, &DateField::OnPaint, this);
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
    auto click = [this](wxMouseEvent&) {
        if (!text_->IsEnabled()) return;
        if (PopupShown()) return ClosePopup();
        // focus first: any focus change dismisses an open popup window
        if (wxWindow::FindFocus() != text_) text_->SetFocus();
        OpenPopup();
    };
    Bind(wxEVT_LEFT_DOWN, click);
    Bind(wxEVT_LEFT_DCLICK, click);

    // Method handlers (not lambdas) on the text control, so they disconnect when this goes away.
    text_->Bind(wxEVT_SIZE, &DateField::OnTextSize, this);
    text_->Bind(wxEVT_CHAR_HOOK, &DateField::OnTextKey, this);
    text_->Bind(wxEVT_CHAR, &DateField::OnTextChar, this);
    text_->Bind(wxEVT_TEXT, &DateField::OnTextChanged, this);
    text_->Bind(wxEVT_KILL_FOCUS, &DateField::OnTextKillFocus, this);

    auto* acc = new SimpleAccessible(this);
    acc->name = [](int) { return wxString("Choose date"); };
    acc->role = [](int) { return wxROLE_SYSTEM_PUSHBUTTON; };
    acc->description = [](int) { return wxString("Opens a month calendar (Alt+Down)"); };
    acc->action = [this](int) {
        text_->SetFocus();
        OpenPopup();
    };
    acc->actionName = [](int) { return wxString("Open"); };
    SetAccessible(acc);
    Place();
}

DateField::~DateField() {
    if (s_open == this) {
        s_open = nullptr;
        if (s_filterOn) {
            wxEvtHandler::RemoveFilter(&s_filter);
            s_filterOn = false;
        }
    }
    if (popup_) {
        popup_->Detach();
        popup_->Destroy();
        popup_ = nullptr;
    }
}

tf::Date DateField::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

wxWindow* DateField::ShownPopup() { return s_open && s_open->PopupShown() ? s_open->popup_ : nullptr; }

bool DateField::PopupShown() const { return popup_ && popup_->IsShown(); }

void DateField::Place() {
    wxSize cs = text_->GetClientSize();
    int bw = FromDIP(kButtonW);
    SetSize(std::max(0, cs.x - bw), 0, bw, cs.y);
    // keep typed text clear of the button
    ::SendMessage(static_cast<HWND>(text_->GetHWND()), EM_SETMARGINS, EC_RIGHTMARGIN, MAKELONG(0, bw));
}

void DateField::OnTextSize(wxSizeEvent& e) {
    Place();
    e.Skip();
}

void DateField::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    bool enabled = text_->IsEnabled();
    dc.SetBackground(wxBrush(enabled ? text_->GetBackgroundColour() : c.surfaceAlt));
    dc.Clear();
    wxSize sz = GetClientSize();
    bool hot = enabled && (hover_ || PopupShown());
    int side = std::min(sz.x, sz.y) - FromDIP(1);
    wxRect box((sz.x - side) / 2, (sz.y - side) / 2, side, side);
    if (hot) theme::fillRoundRect(dc, box, FromDIP(4), c.accentSoft);
    dc.SetFont(theme::fontAt(Font::Icon, 10.0));
    dc.SetTextForeground(!enabled ? c.textFaint : hot ? c.accent : c.textMuted);
    wxString g(kCalendarGlyph);
    auto gs = dc.GetTextExtent(g);
    dc.DrawText(g, (sz.x - gs.x) / 2, (sz.y - gs.y) / 2);
}

void DateField::SetDate(tf::Date d) {
    if (!d.valid()) return;
    text_->SetValue(theme::date(d));  // fires wxEVT_TEXT, as typing does
    text_->SetInsertionPointEnd();
}

void DateField::OpenPopup() {
    if (PopupShown() || !text_->IsEnabled()) return;
    if (s_open && s_open != this) s_open->ClosePopup();
    if (!popup_) popup_ = new DateCalendarPopup(this, wxGetTopLevelParent(text_));
    tf::Date at = parseText(text_);
    popup_->Open(at.valid() ? at : Today(), Today());

    wxRect a = anchorRect ? anchorRect() : text_->GetScreenRect().Inflate(boxPad_);
    wxSize sz = popup_->GetSize();
    int disp = wxDisplay::GetFromWindow(text_);
    wxRect work = wxDisplay(disp == wxNOT_FOUND ? 0u : static_cast<unsigned>(disp)).GetClientArea();
    const int gap = FromDIP(4);
    int x = a.x, y = a.GetBottom() + 1 + gap;
    if (y + sz.y > work.GetBottom() && a.y - gap - sz.y >= work.y) y = a.y - gap - sz.y;
    x = std::max(work.x, std::min(x, work.GetRight() + 1 - sz.x));
    popup_->SetPosition(wxPoint(x, y));
    popup_->Show();
    popup_->Raise();
    s_open = this;
    if (!s_filterOn) {
        wxEvtHandler::AddFilter(&s_filter);
        s_filterOn = true;
    }
    Refresh();
}

void DateField::ClosePopup() {
    if (popup_ && popup_->IsShown()) popup_->Hide();
    if (s_open == this) {
        s_open = nullptr;
        if (s_filterOn) {
            wxEvtHandler::RemoveFilter(&s_filter);
            s_filterOn = false;
        }
    }
    Refresh();
}

void DateField::Pick(tf::Date d) {
    ClosePopup();
    if (wxWindow::FindFocus() != text_) text_->SetFocus();
    SetDate(d);
}

void DateField::OnTextKey(wxKeyEvent& e) {
    const int k = e.GetKeyCode();
    const int mods = e.GetModifiers();
    if (PopupShown()) {
        auto* p = popup_;
        switch (k) {
            case WXK_ESCAPE: ClosePopup(); return;
            case WXK_RETURN:
            case WXK_NUMPAD_ENTER: Pick(p->Cursor()); return;
            case WXK_F4:
                if (mods == wxMOD_NONE) { ClosePopup(); return; }
                break;
            case WXK_TAB: ClosePopup(); e.Skip(); return;
            case WXK_LEFT: case WXK_NUMPAD_LEFT: p->MoveDays(-1); return;
            case WXK_RIGHT: case WXK_NUMPAD_RIGHT: p->MoveDays(1); return;
            case WXK_UP: case WXK_NUMPAD_UP:
                if (mods == wxMOD_ALT) ClosePopup();
                else p->MoveDays(-7);
                return;
            case WXK_DOWN: case WXK_NUMPAD_DOWN:
                if (mods == wxMOD_ALT) ClosePopup();
                else p->MoveDays(7);
                return;
            case WXK_PAGEUP: case WXK_NUMPAD_PAGEUP: p->MoveMonths(mods == wxMOD_CONTROL ? -12 : -1); return;
            case WXK_PAGEDOWN: case WXK_NUMPAD_PAGEDOWN: p->MoveMonths(mods == wxMOD_CONTROL ? 12 : 1); return;
            case WXK_HOME: case WXK_NUMPAD_HOME: p->SetCursorDate(p->Cursor().firstOfMonth()); return;
            case WXK_END: case WXK_NUMPAD_END: p->SetCursorDate(p->Cursor().lastOfMonth()); return;
            default: break;
        }
        e.Skip();
        return;
    }
    if ((k == WXK_DOWN && mods == wxMOD_ALT) || (k == WXK_F4 && mods == wxMOD_NONE)) {
        OpenPopup();
        return;
    }
    if ((k == WXK_PAGEUP || k == WXK_PAGEDOWN) && mods == wxMOD_NONE) {
        tf::Date d = parseText(text_);
        SetDate((d.valid() ? d : Today()).addMonths(k == WXK_PAGEUP ? -1 : 1));
        return;
    }
    e.Skip();
}

void DateField::OnTextChar(wxKeyEvent& e) {
    const wxChar ch = e.GetUnicodeKey();
    if (ch == WXK_NONE || ch < 32 || e.ControlDown() || e.AltDown()) {
        e.Skip();
        return;
    }
    long from = 0, to = 0;
    text_->GetSelection(&from, &to);
    bool partial = from != to && !(from == 0 && to == text_->GetLastPosition());
    auto d = tf::dateShortcut(theme::s8(text_->GetValue()), partial, static_cast<char32_t>(ch), Today());
    if (!d) {
        e.Skip();  // a character to type
        return;
    }
    if (PopupShown()) {
        // in the calendar the keys move the highlighted day instead of the box
        if (ch == 't' || ch == 'T') popup_->SetCursorDate(Today());
        else popup_->MoveDays(ch == '+' || ch == '=' ? 1 : -1);
        return;
    }
    SetDate(*d);
}

void DateField::OnTextChanged(wxCommandEvent& e) {
    // typing a complete date while the calendar is open moves the calendar to it
    if (PopupShown()) {
        tf::Date d = parseText(text_);
        if (d.valid()) popup_->SetCursorDate(d);
    }
    e.Skip();
}

void DateField::OnTextKillFocus(wxFocusEvent& e) {
    if (ctx_.screenshotMode) {  // the harness raises the frame over its dialog before capturing
        e.Skip();
        return;
    }
    CallAfter([this] {
        if (PopupShown() && wxWindow::FindFocus() != text_) ClosePopup();
    });
    e.Skip();
}
