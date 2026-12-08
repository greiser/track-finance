#include "Forms.h"

#include <wx/msw/wrapwin.h>
#include <dwmapi.h>

#include <wx/app.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/rawbmp.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cstdio>
#include <map>

#include "Screenshot.h"
#include "Theme.h"

#pragma comment(lib, "dwmapi.lib")

using theme::colors;
using theme::Font;

namespace {
constexpr int kCardPadX = 28;
constexpr int kFieldPadX = 12;
constexpr wchar_t kChevronDown = 0xE70D, kCloseGlyph = 0xE711;

const wxFont& glyphFont(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) {
        wxFont base = theme::font(Font::Icon);
        it = cache.emplace(pt, wxFont(wxFontInfo(pt).FaceName(base.GetFaceName()))).first;
    }
    return it->second;
}
}  // namespace

// ---------------------------------------------------------------- FormPanel

FormPanel::FormPanel(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxFULL_REPAINT_ON_RESIZE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(colors().surface);
    SetFont(theme::font(Font::Body));
    Bind(wxEVT_PAINT, &FormPanel::OnPaint, this);
}

// Children go while boxes_ still exists: each one's destroy handler below edits it.
FormPanel::~FormPanel() { DestroyChildren(); }

// A field removed while the form stays open (a split line) leaves no dangling box behind.
void FormPanel::Track(const Box& b) {
    boxes_.push_back(b);
    wxWindow* w = b.w;
    w->Bind(wxEVT_DESTROY, [this, w](wxWindowDestroyEvent& e) {
        if (e.GetWindow() == w) std::erase_if(boxes_, [w](const Box& x) { return x.w == w; });
        e.Skip();
    });
}

wxTextCtrl* FormPanel::AddText(const wxString& value, long style, const wxString& hint) {
    auto* t = new wxTextCtrl(this, wxID_ANY, value, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | style);
    t->SetBackgroundColour(colors().surface);
    t->SetForegroundColour(colors().text);
    t->SetFont(theme::font(Font::Body));
    if (!hint.empty()) t->SetHint(hint);
    t->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    t->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Track({t});
    return t;
}

wxStaticText* FormPanel::AddLabel(const wxString& text, bool muted) {
    auto* s = new wxStaticText(this, wxID_ANY, text);
    s->SetFont(theme::font(Font::Body));
    s->SetForegroundColour(muted ? colors().textMuted : colors().text);
    return s;
}

wxStaticText* FormPanel::AddNote(const wxString& text, const wxColour& colour) {
    auto* s = new wxStaticText(this, wxID_ANY, text);
    s->SetFont(theme::font(Font::Small));
    s->SetForegroundColour(colour);
    return s;
}

void FormPanel::AddCallout(wxWindow* w, const wxColour& fill, const wxColour& stroke) {
    Box b{w};
    b.callout = true;
    b.fill = fill;
    b.stroke = stroke;
    Track(b);
    w->SetBackgroundColour(fill);
}

void FormPanel::SetError(wxWindow* field, bool on) {
    for (auto& b : boxes_)
        if (b.w == field && b.error != on) { b.error = on; Refresh(); }
}

void FormPanel::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(GetBackgroundColour()));
    dc.Clear();
    wxWindow* focus = FindFocus();
    for (auto& b : boxes_) {
        if (!b.w->IsShown()) continue;
        wxRect r = b.w->GetRect();
        if (b.callout) {
            r.Inflate(kFieldPad + 4, kFieldPad);
            theme::fillRoundRect(dc, r, theme::kRadius + 2, b.fill, b.stroke);
            continue;
        }
        r.Inflate(kFieldPad, kFieldPad);
        bool focused = focus == b.w || forcedFocus == b.w;
        bool enabled = b.w->IsEnabled();
        wxColour stroke = b.error ? c.negative : focused ? c.accent : c.borderStrong;
        wxColour fill = enabled ? c.surface : c.surfaceAlt;
        if (focused || b.error) {
            // 2px ring: outer stroke + inner stroke
            theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
            wxRect in = r;
            in.Deflate(1);
            theme::fillRoundRect(dc, in, theme::kRadius - 1, fill, stroke);
        } else {
            theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
        }
    }
    if (paintOver) paintOver(dc);
}

// ---------------------------------------------------------------- PickerBox

PickerBox::PickerBox(wxWindow* parent, const wxString& accessibleName)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
      name_(accessibleName) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_PAINT, &PickerBox::OnPaint, this);
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) {
        if (!IsEnabled()) return;
        SetFocus();
        OpenMenu();
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
    Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        int n = static_cast<int>(items_.size());
        if ((k == WXK_DOWN && e.AltDown()) || k == WXK_F4 || k == WXK_SPACE) { OpenMenu(); return; }
        if (k == WXK_DOWN || k == WXK_RIGHT) { if (sel_ + 1 < n) Change(sel_ + 1); return; }
        if (k == WXK_UP || k == WXK_LEFT) { if (sel_ > 0) Change(sel_ - 1); return; }
        if (k == WXK_HOME && n) { Change(0); return; }
        if (k == WXK_END && n) { Change(n - 1); return; }
        if (k == WXK_TAB) {
            HandleAsNavigationKey(e);
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
        // type-to-find: jump to the next item starting with the typed letter
        wxChar ch = e.GetUnicodeKey();
        if (ch == WXK_NONE || ch < 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
        wxString t = wxString(ch).Lower();
        int n = static_cast<int>(items_.size());
        auto starts = [&](int i) {
            wxString label = items_[i].Lower();
            label.Trim(false);
            return label.StartsWith(t);
        };
        for (int k = 1; k <= n; ++k) {
            int i = (sel_ + k) % n;
            if (starts(i)) {
                Change(i);
                int matches = 0;
                for (int j = 0; j < n; ++j) matches += starts(j);
                if (matches == 1 && onTypedPick) onTypedPick(i);
                return;
            }
        }
    });
    auto* acc = new SimpleAccessible(this);
    acc->name = [this](int) { return name_; };
    acc->role = [](int) { return wxROLE_SYSTEM_COMBOBOX; };
    acc->value = [this](int) { return Value().Strip(wxString::both); };
    acc->action = [this](int) { SetFocus(); OpenMenu(); };
    acc->actionName = [](int) { return wxString("Open"); };
    SetAccessible(acc);
    SetInitialSize(wxSize(200, 36));
}

void PickerBox::SetItems(std::vector<wxString> items, int sel) {
    items_ = std::move(items);
    sel_ = items_.empty() || sel < 0 ? -1 : std::min(sel, static_cast<int>(items_.size()) - 1);
    Refresh();
}

void PickerBox::SetSelection(int i) {
    if (i < 0 || i >= static_cast<int>(items_.size())) return;
    sel_ = i;
    Refresh();
}

void PickerBox::Change(int i) {
    if (i == sel_) return;
    sel_ = i;
    Refresh();
    if (onChange) onChange(sel_);
}

void PickerBox::OpenMenu() {
    if (items_.empty()) return;
    wxMenu m;
    for (size_t i = 0; i < items_.size(); ++i) {
        auto* it = m.AppendCheckItem(static_cast<int>(i) + 1, items_[i]);
        if (static_cast<int>(i) == sel_) it->Check(true);
    }
    int id = GetPopupMenuSelectionFromUser(m, wxPoint(0, GetClientSize().y + 2));
    if (id != wxID_NONE && id >= 1) Change(id - 1);
}

void PickerBox::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
    dc.Clear();
    wxRect r = GetClientRect();
    bool focused = HasFocus() && theme::focusRings();
    bool enabled = IsEnabled();
    wxColour fill = !enabled ? c.surfaceAlt : hover_ ? c.surfaceAlt : c.surface;
    wxColour stroke = focused ? c.accent : c.borderStrong;
    theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
    if (focused) {
        wxRect in = r;
        in.Deflate(1);
        theme::fillRoundRect(dc, in, theme::kRadius - 1, fill, stroke);
    }
    dc.SetFont(theme::font(Font::Body));
    dc.SetTextForeground(enabled ? c.text : c.textMuted);
    int th = dc.GetTextExtent("Ag").y;
    if (sel_ < 0 && !items_.empty()) dc.SetTextForeground(c.textMuted);
    theme::drawTextEllipsized(dc, sel_ < 0 && !items_.empty() ? placeholder : Value(), kFieldPadX, (r.height - th) / 2,
                              r.width - kFieldPadX - 34);
    dc.SetFont(glyphFont(8));
    dc.SetTextForeground(c.textMuted);
    wxString g(kChevronDown);
    auto gs = dc.GetTextExtent(g);
    dc.DrawText(g, r.width - 14 - gs.x, (r.height - gs.y) / 2);
}

// ---------------------------------------------------------------- IconButton

IconButton::IconButton(wxWindow* parent, wchar_t glyph, const wxString& accessibleName)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(32, 32), wxBORDER_NONE), glyph_(glyph), name_(accessibleName) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetCursor(wxCursor(wxCURSOR_HAND));
    SetToolTip(accessibleName);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        if (hover_) theme::fillRoundRect(dc, GetClientRect(), theme::kRadius, c.surfaceAlt);
        dc.SetFont(glyphFont(10));
        dc.SetTextForeground(hover_ ? c.text : c.textMuted);
        wxString g(glyph_);
        auto gs = dc.GetTextExtent(g);
        auto sz = GetClientSize();
        dc.DrawText(g, (sz.x - gs.x) / 2, (sz.y - gs.y) / 2);
    });
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { if (onClick) onClick(); });
    auto* acc = new SimpleAccessible(this);
    acc->name = [this](int) { return name_; };
    acc->role = [](int) { return wxROLE_SYSTEM_PUSHBUTTON; };
    acc->action = [this](int) { if (onClick) onClick(); };
    SetAccessible(acc);
}

// ---------------------------------------------------------------- ModalCard

namespace {
// Child window covering the whole main window with a darkened picture of it, so the card reads
// as modal (like a web modal backdrop) without creating another top-level window.
class DimOverlay : public wxWindow {
public:
    explicit DimOverlay(wxWindow* top) : wxWindow(), top_(top) {
        wxImage img = shot::captureClient(top);
        HWND h = static_cast<HWND>(top->GetHWND());
        RECT rc;
        ::GetClientRect(h, &rc);
        // Siblings must clip against the overlay, or their repaints would draw over it.
        for (wxWindow* sib : top->GetChildren()) {
            if (sib->IsTopLevel()) continue;
            HWND sh = static_cast<HWND>(sib->GetHWND());
            ::SetWindowLongPtr(sh, GWL_STYLE, ::GetWindowLongPtr(sh, GWL_STYLE) | WS_CLIPSIBLINGS);
        }
        Create(top, wxID_ANY, wxPoint(0, 0), wxSize(rc.right - rc.left, rc.bottom - rc.top), wxBORDER_NONE | wxCLIP_SIBLINGS);
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetPicture(img);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            if (bmp_.IsOk()) dc.DrawBitmap(bmp_, 0, 0);
            else { dc.SetBackground(wxBrush(wxColour(0x60, 0x64, 0x70))); dc.Clear(); }
        });
        Raise();
        Update();
    }
    bool AcceptsFocus() const override { return false; }
    // Retakes the picture after the app behind changed (a background job finished while the
    // card was up), so the backdrop does not show stale text.
    void Recapture() {
        Hide();
        ::RedrawWindow(static_cast<HWND>(top_->GetHWND()), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        wxImage img = shot::captureClient(top_);
        SetPicture(img);
        Show();
        Raise();
        Refresh();
        Update();
    }

private:
    void SetPicture(wxImage& img) {
        if (img.IsOk()) {
            const wxColour tint(0x14, 0x18, 0x26);
            unsigned char* d = img.GetData();
            const double a = 0.42;
            for (long i = 0, n = static_cast<long>(img.GetWidth()) * img.GetHeight(); i < n; ++i) {
                d[i * 3 + 0] = static_cast<unsigned char>(d[i * 3 + 0] * (1 - a) + tint.Red() * a);
                d[i * 3 + 1] = static_cast<unsigned char>(d[i * 3 + 1] * (1 - a) + tint.Green() * a);
                d[i * 3 + 2] = static_cast<unsigned char>(d[i * 3 + 2] * (1 - a) + tint.Blue() * a);
            }
            bmp_ = wxBitmap(img);
        }
    }
    wxWindow* top_;
    wxBitmap bmp_;
};
}  // namespace

ModalCard::ModalCard(wxWindow* parent, const wxString& title, const wxString& subtitle, int width)
    : wxDialog(wxGetTopLevelParent(parent), wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxCAPTION),
      title_(title), subtitle_(subtitle) {
    SetBackgroundColour(colors().surface);
    panel_ = new FormPanel(this);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel_, 1, wxEXPAND);
    SetSizer(outer);

    auto* v = new wxBoxSizer(wxVERTICAL);
    v->AddSpacer(1);  // replaced by SetHeading()
    content_ = new wxBoxSizer(wxVERTICAL);
    v->Add(content_, 0, wxEXPAND | wxLEFT | wxRIGHT, kCardPadX);
    v->AddSpacer(22);
    auto* foot = new wxBoxSizer(wxHORIZONTAL);
    footLeft_ = new wxBoxSizer(wxHORIZONTAL);
    footRight_ = new wxBoxSizer(wxHORIZONTAL);
    foot->Add(footLeft_, 0, wxALIGN_CENTER_VERTICAL);
    foot->AddStretchSpacer(1);
    foot->Add(footRight_, 0, wxALIGN_CENTER_VERTICAL);
    v->Add(foot, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, 16);
    v->SetMinSize(wxSize(width, -1));
    panel_->SetSizer(v);
    SetHeading(title, subtitle);

    close_ = new IconButton(panel_, kCloseGlyph, "Close");
    close_->onClick = [this] { Cancel(); };
    panel_->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        close_->SetPosition(wxPoint(GetClientSize().x - 32 - 16, 18));
        // footer separator sits just above the footer row
        footerY_ = footRight_->GetPosition().y - 16;
        if (footLeft_->GetItemCount()) footerY_ = std::min(footerY_, footLeft_->GetPosition().y - 16);
        e.Skip();
    });

    panel_->paintOver = [this](wxDC& dc) {
        auto& c = colors();
        auto sz = panel_->GetClientSize();
        // footer band
        if (footerY_ > 0) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(0, footerY_, sz.x, sz.y - footerY_);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(0, footerY_, sz.x, footerY_);
        }
        if (resizable_) {  // resize grip: dots in the bottom-right corner
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.textFaint));
            const int s = FromDIP(4), d = FromDIP(2);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j <= i; ++j)
                    dc.DrawRectangle(sz.x - FromDIP(6) - (i - j) * s - d, sz.y - FromDIP(6) - j * s - d, d, d);
        }
        dc.SetFont(theme::fontOf(15, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(c.text);
        auto th = dc.GetTextExtent(title_);
        dc.DrawText(title_, kCardPadX, 22);
        if (!subtitle_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, subtitle_, kCardPadX, 22 + th.y + 2, sz.x - 2 * kCardPadX - 24);
        }
        // hairline frame (the window itself is borderless)
        dc.SetPen(wxPen(c.borderStrong));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0, 0, sz.x, sz.y);
    };

    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (k == WXK_ESCAPE) { Cancel(); return; }
        if ((k == WXK_RETURN || k == WXK_NUMPAD_ENTER) && !e.HasAnyModifiers()) {
            wxWindow* f = FindFocus();
            if (auto* t = dynamic_cast<wxTextCtrl*>(f); t && t->IsMultiLine()) { e.Skip(); return; }
            if (auto* b = dynamic_cast<FlatButton*>(f)) { b->Click(); return; }
            if (onAccept) onAccept();
            return;
        }
        // Ctrl+A selects the whole field (single-line edit controls do not do it themselves)
        if (k == 'A' && e.GetModifiers() == wxMOD_CONTROL) {
            if (auto* t = dynamic_cast<wxTextCtrl*>(FindFocus())) { t->SelectAll(); return; }
        }
        if (k == WXK_SPACE && !e.HasAnyModifiers()) {
            if (auto* b = dynamic_cast<FlatButton*>(FindFocus())) { b->Click(); return; }
        }
        // Alt+letter: focus the control after the label carrying that mnemonic
        if (e.AltDown() && !e.ControlDown() && k >= 'A' && k <= 'Z') {
            const auto& kids = panel_->GetChildren();
            for (auto it = kids.begin(); it != kids.end(); ++it) {
                auto* st = dynamic_cast<wxStaticText*>(*it);
                if (!st || !st->IsShown()) continue;
                wxString lbl = st->GetLabel();
                int amp = lbl.Find('&');
                if (amp == wxNOT_FOUND || amp + 1 >= static_cast<int>(lbl.length())) continue;
                if (wxToupper(lbl[amp + 1]) != k) continue;
                for (auto jt = std::next(it); jt != kids.end(); ++jt)
                    if ((*jt)->IsShown() && (*jt)->IsEnabled() && (*jt)->AcceptsFocusFromKeyboard() && !dynamic_cast<wxStaticText*>(*jt)) {
                        (*jt)->SetFocus();
                        if (auto* t = dynamic_cast<wxTextCtrl*>(*jt)) t->SelectAll();
                        return;
                    }
            }
        }
        e.Skip();
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { Cancel(); });
    // Announce the borderless card as a dialog named by its title.
    auto* acc = new SimpleAccessible(this);
    acc->name = [this](int) { return title_; };
    acc->role = [](int) { return wxROLE_SYSTEM_DIALOG; };
    SetAccessible(acc);
}

ModalCard::~ModalCard() { Dim(false); }

WXLRESULT FormPanel::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    if (msg == WM_NCHITTEST && onResizeEdge &&
        onResizeEdge(wxPoint(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)))))
        return HTTRANSPARENT;  // the card underneath answers with its resize edge
    return wxPanel::MSWWindowProc(msg, wParam, lParam);
}

int ModalCard::ResizeHit(const wxPoint& p) const {
    if (!resizable_) return 0;
    RECT r;
    ::GetWindowRect(static_cast<HWND>(const_cast<ModalCard*>(this)->GetHWND()), &r);
    const int b = FromDIP(6), corner = FromDIP(16);
    bool left = p.x < r.left + b, right = p.x >= r.right - b, top = p.y < r.top + b, bottom = p.y >= r.bottom - b;
    // the grip: a larger corner target at the bottom right
    if (p.x >= r.right - corner && p.y >= r.bottom - corner) return HTBOTTOMRIGHT;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return 0;
}

void ModalCard::EnableResize(int extraHeight) {
    resizable_ = true;
    extraHeight_ = extraHeight;
    SetWindowStyleFlag(GetWindowStyleFlag() | wxRESIZE_BORDER);
    if (auto* item = panel_->GetSizer()->GetItem(content_)) item->SetProportion(1);
    panel_->onResizeEdge = [this](const wxPoint& p) { return ResizeHit(p) != 0; };
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        panel_->Refresh();  // the footer band and the grip follow the new size
    });
}

WXLRESULT ModalCard::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    if (msg == WM_NCCALCSIZE && wParam) return 0;  // client area = whole window
    if (msg == WM_NCHITTEST && resizable_) {
        if (int hit = ResizeHit(wxPoint(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)))))
            return hit;
    }
    if (msg == WM_NCACTIVATE) return wxDialog::MSWWindowProc(msg, wParam, -1);  // no caption repaint
    return wxDialog::MSWWindowProc(msg, wParam, lParam);
}

void ModalCard::SetHeading(const wxString& title, const wxString& subtitle) {
    title_ = title;
    subtitle_ = subtitle;
    SetTitle(title);
    wxClientDC dc(panel_);
    dc.SetFont(theme::fontOf(15, wxFONTWEIGHT_SEMIBOLD));
    int h = 22 + dc.GetTextExtent(title_).y;
    if (!subtitle_.empty()) {
        dc.SetFont(theme::font(Font::Body));
        h += 2 + dc.GetTextExtent(subtitle_).y;
    }
    h += 20;
    auto* v = panel_->GetSizer();
    if (v && v->GetItemCount()) {
        v->GetItem(static_cast<size_t>(0))->AssignSpacer(wxSize(1, h));
    }
    panel_->Refresh();
}

void ModalCard::Refit() {
    // The window has no non-client area (see MSWWindowProc), so window size == content size.
    panel_->Layout();
    wxSize best = GetSizer()->GetMinSize();
    SetMinSize(wxDefaultSize);
    SetMaxSize(wxDefaultSize);
    SetSize(best);
    Layout();
}

void ModalCard::GrowToFit() {
    if (!GetSizer()) return;
    panel_->Layout();
    wxSize best = GetSizer()->GetMinSize();
    wxSize cur = GetSize();
    if (best.y <= cur.y && best.x <= cur.x) return;
    wxSize ns(std::max(best.x, cur.x), std::max(best.y, cur.y));
    SetMinSize(wxDefaultSize);
    SetMaxSize(wxDefaultSize);
    SetSize(ns);
    if (IsShown() && GetParent()) {
        // keep the card inside the main window's client area
        HWND h = static_cast<HWND>(GetParent()->GetHWND());
        RECT rc;
        ::GetClientRect(h, &rc);
        POINT o{0, 0};
        ::ClientToScreen(h, &o);
        int top = static_cast<int>(o.y) + 8, bottom = static_cast<int>(o.y) + (rc.bottom - rc.top) - 8;
        wxPoint p = GetPosition();
        if (p.y + ns.y > bottom) SetPosition(wxPoint(p.x, std::max(top, bottom - ns.y)));
    }
    Layout();
    Refresh();
}

void ModalCard::Finish() {
    Refit();
    if (resizable_) {
        // its minimum is the content's minimum layout; it opens taller by extraHeight_, within the main window
        wxSize minSz = GetSize();
        wxSize want(minSz.x, minSz.y + extraHeight_);
        if (wxWindow* top = GetParent()) {
            wxSize room = top->GetClientSize() - wxSize(16, 16);
            want.x = std::max(minSz.x, std::min(want.x, room.x));
            want.y = std::max(minSz.y, std::min(want.y, room.y));
        }
        SetMinSize(minSz);
        SetSize(want);
        Layout();
    }
    wxWindow* top = GetParent();
    if (top) {
        wxRect pr = top->GetScreenRect();
        HWND h = static_cast<HWND>(top->GetHWND());
        RECT rc;
        ::GetClientRect(h, &rc);
        POINT o{0, 0};
        ::ClientToScreen(h, &o);
        wxSize sz = GetSize();
        int x = static_cast<int>(o.x) + ((rc.right - rc.left) - sz.x) / 2;
        int y = static_cast<int>(o.y) + ((rc.bottom - rc.top) - sz.y) / 2;
        (void)pr;
        SetPosition(wxPoint(x, std::max(static_cast<int>(o.y) + 8, y - 10)));
    }
    // Windows 11: rounded corners and the system shadow for the borderless card
    HWND hwnd = static_cast<HWND>(GetHWND());
    DWORD pref = 2;  // DWMWCP_ROUND
    ::DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
    // mnemonic underlines appear when Alt is pressed, as in other Windows dialogs
    ::SendMessage(hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEACCEL), 0);
}

void ModalCard::RefreshBackdrop() {
    if (dim_) static_cast<DimOverlay*>(dim_)->Recapture();
}

void ModalCard::Dim(bool on) {
    if (on && !dim_ && GetParent()) {
        dim_ = new DimOverlay(GetParent());
    } else if (!on && dim_) {
        dim_->Destroy();
        dim_ = nullptr;
    }
}

int ModalCard::RunModal() {
    Finish();
    Dim(true);
    modal_ = true;
    if (initialFocus) {
        CallAfter([this] {
            if (!initialFocus) return;
            initialFocus->SetFocus();
            if (auto* t = wxDynamicCast(initialFocus, wxTextCtrl)) t->SelectAll();
        });
    }
    int rc = ShowModal();
    modal_ = false;
    Dim(false);
    return rc;
}

void ModalCard::ShowStatic() {
    Finish();
    Dim(true);
    Show();
    Raise();
}

void ModalCard::EndCard(int code) {
    if (modal_ && IsModal()) {
        Dim(false);
        EndModal(code);
    } else {
        Dim(false);
        Hide();
    }
}

bool ConfirmDelete(wxWindow* parent, const wxString& what, const wxString& detail) {
    if (!parent) parent = wxTheApp ? wxTheApp->GetTopWindow() : nullptr;
    ModalCard card(parent, "Delete " + what + "?", detail, 520);
    auto* B = card.Body();
    auto* t = B->AddLabel("Ctrl+Z brings it back.");
    card.Content()->Add(t, 0, wxEXPAND | wxBOTTOM, 4);
    auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
    auto* ok = new FlatButton(B, "Delete", ButtonStyle::Danger);
    cancel->onClick = [&card] { card.Cancel(); };
    ok->onClick = [&card] { card.Accept(); };
    card.FooterRight()->Add(cancel, 0);
    card.FooterRight()->Add(ok, 0, wxLEFT, 8);
    card.onAccept = [&card] { card.Accept(); };
    card.initialFocus = ok;
    return card.RunModal() == wxID_OK;
}
