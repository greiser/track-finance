#include "Widgets.h"

#include <wx/dcbuffer.h>
#include <wx/menuitem.h>

#include <algorithm>

#include "Theme.h"

using theme::colors;

// ---------------------------------------------------------------- SimpleAccessible

wxAccStatus SimpleAccessible::GetName(int id, wxString* out) {
    if (!name) return wxACC_NOT_IMPLEMENTED;
    *out = name(id);
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetRole(int id, wxAccRole* out) {
    if (!role) return wxACC_NOT_IMPLEMENTED;
    *out = role(id);
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetState(int id, long* out) {
    long s = 0;
    wxWindow* w = GetWindow();
    if (id == 0) {
        if (w->IsShown() && w->IsEnabled()) s |= wxACC_STATE_SYSTEM_FOCUSABLE;
        if (w->HasFocus()) s |= wxACC_STATE_SYSTEM_FOCUSED;
        if (!w->IsEnabled()) s |= wxACC_STATE_SYSTEM_UNAVAILABLE;
    }
    if (state) s |= state(id);
    *out = s;
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetValue(int id, wxString* out) {
    if (!value) return wxACC_NOT_IMPLEMENTED;
    *out = value(id);
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetDescription(int id, wxString* out) {
    if (!description) return wxACC_NOT_IMPLEMENTED;
    *out = description(id);
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetChildCount(int* out) {
    if (!count) return wxACC_NOT_IMPLEMENTED;  // real child windows: default handling
    *out = count();
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetChild(int id, wxAccessible** out) {
    if (!count) return wxACC_NOT_IMPLEMENTED;
    if (id == 0) { *out = this; return wxACC_OK; }
    if (id > count()) return wxACC_FAIL;
    *out = nullptr;  // simple element, described through this object with childId = id
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetParent(wxAccessible** out) {
    wxWindow* p = GetWindow()->GetParent();
    *out = p ? p->GetOrCreateAccessible() : nullptr;
    return *out ? wxACC_OK : wxACC_FALSE;
}
wxAccStatus SimpleAccessible::GetLocation(wxRect& r, int id) {
    wxWindow* w = GetWindow();
    if (id == 0) {
        r = w->GetScreenRect();
        return wxACC_OK;
    }
    if (!rect) return wxACC_NOT_IMPLEMENTED;
    wxRect c = rect(id);
    r = wxRect(w->ClientToScreen(c.GetTopLeft()), c.GetSize());
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::HitTest(const wxPoint& pt, int* id, wxAccessible** obj) {
    if (!count) return wxACC_NOT_IMPLEMENTED;
    wxWindow* w = GetWindow();
    wxPoint c = w->ScreenToClient(pt);
    *obj = nullptr;
    *id = 0;
    if (!w->GetClientRect().Contains(c)) return wxACC_FALSE;
    if (count && rect)
        for (int i = 1; i <= count(); ++i)
            if (rect(i).Contains(c)) { *id = i; break; }
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::DoDefaultAction(int id) {
    if (!action) return wxACC_NOT_IMPLEMENTED;
    // Run after the MSAA call returns: actions may open modal dialogs.
    GetWindow()->CallAfter([fn = action, id] { fn(id); });
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetDefaultAction(int id, wxString* out) {
    if (!action) return wxACC_NOT_IMPLEMENTED;
    *out = actionName ? actionName(id) : wxString("Press");
    return wxACC_OK;
}
wxAccStatus SimpleAccessible::GetFocus(int* id, wxAccessible** obj) {
    if (!count) return wxACC_NOT_IMPLEMENTED;
    *obj = nullptr;
    *id = 0;
    if (!GetWindow()->HasFocus()) return wxACC_FALSE;
    if (focusedChild) *id = std::max(0, focusedChild());
    return wxACC_OK;
}

// ---------------------------------------------------------------- FlatButton

FlatButton::FlatButton(wxWindow* parent, const wxString& label, ButtonStyle style)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE),
      label_(label), style_(style) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_PAINT, &FlatButton::OnPaint, this);
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = down_ = false; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { down_ = true; Refresh(); });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
        bool fire = down_ && enabled_;
        down_ = false;
        Refresh();
        if (fire && onClick) onClick();
    });
    Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (k == WXK_SPACE || k == WXK_RETURN || k == WXK_NUMPAD_ENTER) { Click(); return; }
        e.Skip();
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    auto* acc = new SimpleAccessible(this);
    acc->name = [this](int) { return wxStripMenuCodes(accName_.empty() ? label_ : accName_); };
    acc->role = [](int) { return wxROLE_SYSTEM_PUSHBUTTON; };
    acc->state = [this](int) { return enabled_ ? 0L : static_cast<long>(wxACC_STATE_SYSTEM_UNAVAILABLE); };
    acc->action = [this](int) { Click(); };
    SetAccessible(acc);
    SetInitialSize(DoGetBestClientSize());
}

void FlatButton::SetLabelText(const wxString& s) {
    label_ = s;
    SetInitialSize(DoGetBestClientSize());
    Refresh();
}

void FlatButton::SetEnabledLook(bool e) {
    enabled_ = e;
    Refresh();
}

wxSize FlatButton::DoGetBestClientSize() const {
    wxClientDC dc(const_cast<FlatButton*>(this));
    dc.SetFont(theme::font(theme::Font::BodyBold));
    auto sz = dc.GetTextExtent(label_);
    return wxSize(sz.x + 28, 32);
}

void FlatButton::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    wxColour parentBg = GetParent()->GetBackgroundColour();
    dc.SetBackground(wxBrush(parentBg));
    dc.Clear();
    wxRect r = GetClientRect();
    wxColour fill, text, stroke;
    switch (style_) {
        case ButtonStyle::Primary:
            fill = hover_ ? theme::blend(c.accent, *wxBLACK, 0.12) : c.accent;
            text = c.accentText;
            break;
        case ButtonStyle::Secondary:
            fill = hover_ ? c.surfaceAlt : c.surface;
            stroke = c.borderStrong;
            text = c.text;
            break;
        case ButtonStyle::Ghost:
            fill = hover_ ? c.accentSoft : parentBg;
            text = c.accent;
            break;
        case ButtonStyle::Danger:
            fill = hover_ ? c.negativeSoft : parentBg;
            text = c.negative;
            break;
    }
    if (!enabled_) {
        fill = theme::blend(fill, parentBg, 0.5);
        text = theme::blend(text, parentBg, 0.5);
    }
    if (HasFocus() && theme::focusRings()) {
        // keyboard focus ring: accent outline around the button
        theme::fillRoundRect(dc, r, theme::kRadius + 2, parentBg, c.accent);
        wxRect in = r;
        in.Deflate(2);
        theme::fillRoundRect(dc, in, theme::kRadius, fill, style_ == ButtonStyle::Primary ? c.accentSoft : stroke);
    } else {
        theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
    }
    dc.SetFont(theme::font(theme::Font::BodyBold));
    dc.SetTextForeground(text);
    auto sz = dc.GetTextExtent(label_);
    dc.DrawText(label_, (r.width - sz.x) / 2, (r.height - sz.y) / 2 - (down_ ? 0 : 1));
}

// ---------------------------------------------------------------- HeaderBar

HeaderBar::HeaderBar(wxWindow* parent, const wxString& title, const wxString& subtitle)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, theme::kHeaderHeight)), title_(title), subtitle_(subtitle) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(colors().headerBg);
    SetMinSize(wxSize(-1, theme::kHeaderHeight));
    Bind(wxEVT_PAINT, &HeaderBar::OnPaint, this);
    auto* outer = new wxBoxSizer(wxHORIZONTAL);
    outer->AddStretchSpacer(1);
    right_ = new wxBoxSizer(wxHORIZONTAL);
    outer->Add(right_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, theme::kPadLarge);
    SetSizer(outer);
}

void HeaderBar::SetTitle(const wxString& t) {
    title_ = t;
    Refresh();
}

void HeaderBar::SetSubtitle(const wxString& s) {
    subtitle_ = s;
    Refresh();
}

void HeaderBar::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(c.headerBg));
    dc.Clear();
    auto sz = GetClientSize();
    dc.SetPen(wxPen(c.border));
    dc.DrawLine(0, sz.y - 1, sz.x, sz.y - 1);
    dc.SetFont(theme::font(theme::Font::Title));
    dc.SetTextForeground(c.text);
    auto th = dc.GetTextExtent(title_);
    int x = theme::kPadLarge;
    if (subtitle_.empty()) {
        dc.DrawText(title_, x, (sz.y - th.y) / 2);
    } else {
        dc.SetFont(theme::font(theme::Font::Small));
        auto sh = dc.GetTextExtent(subtitle_);
        int total = th.y + sh.y;
        int y = (sz.y - total) / 2;
        dc.SetFont(theme::font(theme::Font::Title));
        dc.DrawText(title_, x, y);
        dc.SetFont(theme::font(theme::Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(subtitle_, x + 1, y + th.y);
    }
}

// ---------------------------------------------------------------- SegmentedControl

SegmentedControl::SegmentedControl(wxWindow* parent, std::vector<wxString> items)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE),
      items_(std::move(items)) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &SegmentedControl::OnPaint, this);
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetX());
        if (h != hover_) { hover_ = h; Refresh(); }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        int h = HitTest(e.GetX());
        if (h >= 0 && h != sel_) {
            sel_ = h;
            Refresh();
            if (onChange) onChange(sel_);
        }
    });
    // keyboard: Left / Right (Home / End) pick the neighbouring segment while it has the focus
    auto pick = [this](int i) {
        int n = static_cast<int>(items_.size());
        if (i < 0 || i >= n || i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange(sel_);
    };
    Bind(wxEVT_KEY_DOWN, [this, pick](wxKeyEvent& e) {
        int n = static_cast<int>(items_.size());
        switch (e.GetKeyCode()) {
            case WXK_LEFT: pick(sel_ <= 0 ? 0 : sel_ - 1); return;
            case WXK_RIGHT: pick(sel_ < 0 ? 0 : std::min(n - 1, sel_ + 1)); return;
            case WXK_HOME: pick(0); return;
            case WXK_END: pick(n - 1); return;
            default: e.Skip();
        }
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    // screen readers see the segments as radio buttons, the selected one checked
    auto* acc = new SimpleAccessible(this);
    acc->count = [this] { return static_cast<int>(items_.size()); };
    acc->name = [this](int id) { return id == 0 ? GetName() : items_[static_cast<size_t>(id - 1)]; };
    acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
    acc->state = [this](int id) { return id > 0 && id - 1 == sel_ ? static_cast<long>(wxACC_STATE_SYSTEM_CHECKED) : 0L; };
    acc->rect = [this](int id) {
        int x = 2;
        for (int i = 0; i < id - 1 && i < static_cast<int>(widths_.size()); ++i) x += widths_[static_cast<size_t>(i)];
        int w = id >= 1 && id - 1 < static_cast<int>(widths_.size()) ? widths_[static_cast<size_t>(id - 1)] : 0;
        return wxRect(x, 2, w, GetClientSize().y - 4);
    };
    acc->action = [this, pick](int id) { if (id > 0) pick(id - 1); };
    acc->actionName = [](int) { return wxString("Select"); };
    SetAccessible(acc);
    SetInitialSize(DoGetBestClientSize());
}

void SegmentedControl::SetSelection(int i) {
    sel_ = i;
    Refresh();
}

wxSize SegmentedControl::DoGetBestClientSize() const {
    wxClientDC dc(const_cast<SegmentedControl*>(this));
    dc.SetFont(theme::font(theme::Font::BodyBold));
    auto& w = const_cast<std::vector<int>&>(widths_);
    w.clear();
    int total = 4;
    for (auto& s : items_) {
        int cw = dc.GetTextExtent(s).x + 28;
        w.push_back(cw);
        total += cw;
    }
    return wxSize(total, 34);
}

int SegmentedControl::HitTest(int x) const {
    int cx = 2;
    for (size_t i = 0; i < widths_.size(); ++i) {
        if (x >= cx && x < cx + widths_[i]) return static_cast<int>(i);
        cx += widths_[i];
    }
    return -1;
}

void SegmentedControl::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
    dc.Clear();
    wxRect r = GetClientRect();
    theme::fillRoundRect(dc, r, theme::kRadius + 1, c.surfaceAlt, HasFocus() && theme::focusRings() ? c.accent : c.border);
    dc.SetFont(theme::font(theme::Font::BodyBold));
    int x = 2;
    for (size_t i = 0; i < items_.size(); ++i) {
        wxRect seg(x, 2, widths_[i], r.height - 4);
        bool sel = static_cast<int>(i) == sel_;
        if (sel) theme::fillRoundRect(dc, seg, theme::kRadius, c.surface, c.border);
        else if (static_cast<int>(i) == hover_) theme::fillRoundRect(dc, seg, theme::kRadius, c.border);
        dc.SetTextForeground(sel ? c.text : c.textMuted);
        auto sz = dc.GetTextExtent(items_[i]);
        dc.DrawText(items_[i], seg.x + (seg.width - sz.x) / 2, seg.y + (seg.height - sz.y) / 2);
        x += widths_[i];
    }
}
