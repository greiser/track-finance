// Visual design tokens. Every color, font and spacing constant used by the UI lives here so
// views stay consistent and the look can be tuned in one place.
#pragma once
#include <wx/colour.h>
#include <wx/font.h>
#include <wx/string.h>

#include "Date.h"
#include "Money.h"

class wxDC;
class wxGraphicsContext;
class wxWindow;

namespace theme {

// ---- palette ----
struct Palette {
    wxColour appBg;          // page background behind cards
    wxColour surface;        // cards, tables
    wxColour surfaceAlt;     // zebra rows / subtle fills
    wxColour border;         // hairlines
    wxColour borderStrong;
    wxColour text;           // primary text
    wxColour textMuted;      // secondary text, column headers
    wxColour textFaint;
    wxColour accent;         // primary actions, selection
    wxColour accentSoft;     // selection background
    wxColour accentText;     // text on accent
    wxColour positive;       // money in / available > 0
    wxColour positiveSoft;
    wxColour negative;       // overspent / money out emphasis
    wxColour negativeSoft;
    wxColour warning;
    wxColour warningSoft;
    wxColour sidebarBg;
    wxColour sidebarHover;
    wxColour sidebarSelected;
    wxColour sidebarText;
    wxColour sidebarMuted;
    wxColour headerBg;       // view header bar
    wxColour rowHover;
    wxColour rowSelected;
    wxColour chart[8];       // categorical series colors
};
const Palette& colors();

// ---- spacing (DIP; at 100% scale 1 DIP = 1 px) ----
constexpr int kSidebarWidth = 236;
constexpr int kHeaderHeight = 64;
constexpr int kToolbarHeight = 44;
constexpr int kRowHeight = 32;
constexpr int kGap = 8;
constexpr int kPad = 16;
constexpr int kPadLarge = 24;
constexpr int kRadius = 6;

// ---- typography ----
enum class Font { Body, BodyBold, Small, SmallBold, Title, Subtitle, Numeric, NumericBold, Big, Icon };
// Icon glyphs (Segoe Fluent Icons / Segoe MDL2 Assets code points) for Font::Icon.
namespace icon {
constexpr wchar_t Budget = 0xEB05, Reports = 0xE9D2, Accounts = 0xE825, Import = 0xE896, Reconcile = 0xE73E, Categories = 0xE8EC,
                  Find = 0xE721, SavedSearch = 0xE71C, Bills = 0xE787;
}
const wxFont& font(Font f);
// Copy of a theme font at another point size (fractional allowed), e.g. small icon glyphs.
wxFont fontAt(Font base, double pointSize);

// ---- helpers ----
wxString money(tf::Money m, bool symbol = false);  // "1,234.56"
wxString moneySigned(tf::Money m);                 // "+1,234.56" / "-1,234.56"
wxString date(tf::Date d);                         // "09/30/2026"
wxString u8(const std::string& s);                 // utf-8 -> wxString
// Upper case for display with full Unicode case mapping ("Empfänger" -> "EMPFÄNGER");
// wxString::Upper only maps ASCII in the C locale.
wxString upper(const wxString& s);
std::string s8(const wxString& s);                 // wxString -> utf-8
wxColour amountColour(tf::Money m);                // positive/negative/text
wxColour blend(const wxColour& a, const wxColour& b, double t);

// Fills a rounded rect via wxGraphicsContext (anti-aliased).
void fillRoundRect(wxDC& dc, const wxRect& r, int radius, const wxColour& fill, const wxColour& stroke = wxNullColour);
// Keyboard focus rings on custom controls. Off in screenshot mode, where default focus would
// otherwise decorate whichever control happens to own it.
bool focusRings();
void setFocusRings(bool on);
// Draws text truncated with an ellipsis to fit `width`.
void drawTextEllipsized(wxDC& dc, const wxString& s, int x, int y, int width);
// Right-aligns text so it ends at `right`.
void drawTextRight(wxDC& dc, const wxString& s, int right, int y);

// Segoe UI at an arbitrary point size/weight (cached), for one-off display sizes such as hero
// numbers. Prefer font(Font::...) for regular UI text.
const wxFont& fontOf(int pointSize, wxFontWeight weight = wxFONTWEIGHT_NORMAL);

}  // namespace theme
