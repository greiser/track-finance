#include "Widgets.h"

#include <wx/dcbuffer.h>

#include "Theme.h"

using theme::colors;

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
    }
    if (!enabled_) {
        fill = theme::blend(fill, parentBg, 0.5);
        text = theme::blend(text, parentBg, 0.5);
    }
    theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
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
    theme::fillRoundRect(dc, r, theme::kRadius + 1, c.surfaceAlt, c.border);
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
