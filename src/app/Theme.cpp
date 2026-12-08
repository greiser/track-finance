#include "Theme.h"

#include <wx/msw/wrapwin.h>

#include <wx/control.h>
#include <wx/dc.h>
#include <wx/dcgraph.h>
#include <wx/graphics.h>
#include <wx/settings.h>

#include <map>
#include <memory>

namespace theme {

const Palette& colors() {
    static Palette p = [] {
        Palette c;
        c.appBg = wxColour(0xF4, 0xF5, 0xF8);
        c.surface = wxColour(0xFF, 0xFF, 0xFF);
        c.surfaceAlt = wxColour(0xF8, 0xF9, 0xFB);
        c.border = wxColour(0xE4, 0xE7, 0xEC);
        c.borderStrong = wxColour(0xCF, 0xD4, 0xDC);
        c.text = wxColour(0x1C, 0x22, 0x2E);
        c.textMuted = wxColour(0x66, 0x70, 0x80);
        c.textFaint = wxColour(0x9A, 0xA3, 0xB2);
        c.accent = wxColour(0x5B, 0x4B, 0xDB);
        c.accentSoft = wxColour(0xEE, 0xEC, 0xFC);
        c.accentText = wxColour(0xFF, 0xFF, 0xFF);
        c.positive = wxColour(0x13, 0x7A, 0x3E);
        c.positiveSoft = wxColour(0xDD, 0xF3, 0xE4);
        c.negative = wxColour(0xC8, 0x2A, 0x2A);
        c.negativeSoft = wxColour(0xFB, 0xE3, 0xE3);
        c.warning = wxColour(0xA8, 0x6A, 0x00);
        c.warningSoft = wxColour(0xFD, 0xF1, 0xD6);
        c.sidebarBg = wxColour(0x1E, 0x24, 0x38);
        c.sidebarHover = wxColour(0x2A, 0x32, 0x4C);
        c.sidebarSelected = wxColour(0x36, 0x3F, 0x60);
        c.sidebarText = wxColour(0xE8, 0xEB, 0xF3);
        c.sidebarMuted = wxColour(0x8E, 0x98, 0xB3);
        c.headerBg = wxColour(0xFF, 0xFF, 0xFF);
        c.rowHover = wxColour(0xF4, 0xF3, 0xFE);
        c.rowSelected = wxColour(0xE9, 0xE6, 0xFD);
        const unsigned char chart[8][3] = {{0x5B, 0x4B, 0xDB}, {0x1F, 0x9D, 0x8B}, {0xE8, 0x8A, 0x1A}, {0xD9, 0x46, 0x6F},
                                           {0x3B, 0x82, 0xF6}, {0x8B, 0xA8, 0x2E}, {0xA8, 0x5C, 0xC9}, {0x7A, 0x86, 0x99}};
        for (int i = 0; i < 8; ++i) c.chart[i] = wxColour(chart[i][0], chart[i][1], chart[i][2]);
        return c;
    }();
    return p;
}

const wxFont& font(Font f) {
    static std::unique_ptr<wxFont> fonts[10];
    int i = static_cast<int>(f);
    if (!fonts[i]) {
        wxString face = "Segoe UI";
        auto make = [&](int pt, wxFontWeight w, const wxString& fc) {
            return std::make_unique<wxFont>(wxFontInfo(pt).FaceName(fc).Weight(w));
        };
        switch (f) {
            case Font::Body: fonts[i] = make(10, wxFONTWEIGHT_NORMAL, face); break;
            case Font::BodyBold: fonts[i] = make(10, wxFONTWEIGHT_SEMIBOLD, face); break;
            case Font::Small: fonts[i] = make(9, wxFONTWEIGHT_NORMAL, face); break;
            case Font::SmallBold: fonts[i] = make(9, wxFONTWEIGHT_SEMIBOLD, face); break;
            case Font::Title: fonts[i] = make(16, wxFONTWEIGHT_SEMIBOLD, face); break;
            case Font::Subtitle: fonts[i] = make(10, wxFONTWEIGHT_NORMAL, face); break;
            case Font::Numeric: fonts[i] = make(10, wxFONTWEIGHT_NORMAL, face); break;
            case Font::NumericBold: fonts[i] = make(10, wxFONTWEIGHT_SEMIBOLD, face); break;
            case Font::Big: fonts[i] = make(20, wxFONTWEIGHT_SEMIBOLD, face); break;
            case Font::Icon: {
                wxFont iconFont(wxFontInfo(11).FaceName("Segoe Fluent Icons"));
                if (!iconFont.IsOk() || iconFont.GetFaceName() != "Segoe Fluent Icons") iconFont = wxFont(wxFontInfo(11).FaceName("Segoe MDL2 Assets"));
                fonts[i] = std::make_unique<wxFont>(iconFont);
                break;
            }
        }
    }
    return *fonts[i];
}

wxFont fontAt(Font base, double pointSize) {
    wxFont f = font(base);
    f.SetFractionalPointSize(pointSize);
    return f;
}

wxString money(tf::Money m, bool symbol) { return wxString::FromUTF8(m.format(symbol)); }

wxString moneySigned(tf::Money m) {
    auto s = wxString::FromUTF8(m.format());
    return m.cents > 0 ? "+" + s : s;
}

wxString date(tf::Date d) { return d.valid() ? wxString::FromUTF8(d.us()) : wxString(); }

wxString u8(const std::string& s) {
    wxString r = wxString::FromUTF8(s);
    // not UTF-8 (an older import, a crafted book): shown as Windows-1252 rather than as nothing
    if (r.empty() && !s.empty()) r = wxString(s.data(), wxCSConv(wxFONTENCODING_CP1252), s.size());
    return r;
}

wxString upper(const wxString& s) {
    if (s.empty()) return s;
    std::wstring in = s.ToStdWstring();
    int n = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, in.c_str(), static_cast<int>(in.size()), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return s.Upper();
    std::wstring out(static_cast<size_t>(n), L' ');
    ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, in.c_str(), static_cast<int>(in.size()), out.data(), n, nullptr, nullptr, 0);
    return wxString(out);
}
std::string s8(const wxString& s) { return std::string(s.utf8_str()); }

wxColour amountColour(tf::Money m) {
    if (m.cents > 0) return colors().positive;
    if (m.cents < 0) return colors().negative;
    return colors().textMuted;
}

wxColour blend(const wxColour& a, const wxColour& b, double t) {
    auto mix = [t](unsigned char x, unsigned char y) { return static_cast<unsigned char>(x + (y - x) * t + 0.5); };
    return wxColour(mix(a.Red(), b.Red()), mix(a.Green(), b.Green()), mix(a.Blue(), b.Blue()));
}

void fillRoundRect(wxDC& dc, const wxRect& r, int radius, const wxColour& fill, const wxColour& stroke) {
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (!gc) {
        dc.SetBrush(wxBrush(fill));
        dc.SetPen(stroke.IsOk() ? wxPen(stroke) : *wxTRANSPARENT_PEN);
        dc.DrawRoundedRectangle(r, radius);
        return;
    }
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    gc->SetBrush(wxBrush(fill));
    gc->SetPen(stroke.IsOk() ? wxPen(stroke) : *wxTRANSPARENT_PEN);
    double inset = stroke.IsOk() ? 0.5 : 0.0;
    gc->DrawRoundedRectangle(r.x + inset, r.y + inset, r.width - 2 * inset, r.height - 2 * inset, radius);
}

namespace {
bool g_focusRings = true;
}
bool focusRings() { return g_focusRings; }
void setFocusRings(bool on) { g_focusRings = on; }

void drawTextEllipsized(wxDC& dc, const wxString& s, int x, int y, int width) {
    if (width <= 0) return;
    dc.DrawText(wxControl::Ellipsize(s, dc, wxELLIPSIZE_END, width), x, y);
}

void drawTextRight(wxDC& dc, const wxString& s, int right, int y) {
    auto sz = dc.GetTextExtent(s);
    dc.DrawText(s, right - sz.x, y);
}

const wxFont& fontOf(int pointSize, wxFontWeight weight) {
    static std::map<std::pair<int, int>, std::unique_ptr<wxFont>> cache;
    auto& f = cache[{pointSize, static_cast<int>(weight)}];
    if (!f) f = std::make_unique<wxFont>(wxFontInfo(pointSize).FaceName("Segoe UI").Weight(weight));
    return *f;
}

}  // namespace theme
