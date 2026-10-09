// Date entry for every date box in the app. Typing stays primary: the box is still the plain
// wxTextCtrl the form created (same tab order, same parsing with tf::Date::parse), and this adds
//   * Quicken keys in the box: + / = next day, - / _ previous day (only while the box holds a
//     complete date, so '-' typed as a separator still types), T today, PgUp / PgDn a month;
//   * a calendar button inside the box's right edge (mouse only, not a tab stop);
//   * a popup month calendar under the box, opened by the button, Alt+Down or F4. While it is
//     open the keyboard stays in the box: arrows move a day / week, PgUp / PgDn a month
//     (Ctrl: a year), Home / End the month's first / last day, T today, Enter picks, Esc or
//     Alt+Up closes without changing anything, Tab closes and moves on. Typing a date moves the
//     calendar to it. Clicking a day picks it; clicking anywhere else closes the popup.
// Every change goes through wxTextCtrl::SetValue, so wxEVT_TEXT fires exactly as for typing and
// live summaries update.
//
// The button is a child window of the text control (the edit's right margin keeps text clear of
// it), so it moves, hides and is destroyed with the box and the owning form needs no layout code.
#pragma once
#include <functional>
#include <wx/textctrl.h>
#include <wx/window.h>

#include "AppContext.h"
#include "Date.h"

class DateCalendarPopup;

class DateField : public wxWindow {
public:
    // Makes `text` a date field. `boxPad` is how far the field's painted box reaches beyond the
    // text control on each side (FormPanel boxes: FormPanel::kFieldPad); the popup opens under
    // the box. Attach after the owner binds its own wxEVT_CHAR_HOOK handlers on `text`, so the
    // open popup sees Enter and Esc first. Widens the control's min size by the button.
    static DateField* Attach(wxTextCtrl* text, const AppContext& ctx, wxSize boxPad = wxSize(8, 8));

    ~DateField() override;

    // Screen rectangle the popup opens under (default: the text control inflated by boxPad).
    std::function<wxRect()> anchorRect;

    wxTextCtrl* Text() const { return text_; }
    const AppContext& Context() const { return ctx_; }
    tf::Date Today() const;
    void OpenPopup();
    void ClosePopup();
    bool PopupShown() const;
    // Sets the box to `d` the way typing does (fires wxEVT_TEXT), caret at the end.
    void SetDate(tf::Date d);

    // The calendar popup currently open anywhere (screenshot compositing), or null.
    static wxWindow* ShownPopup();

    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }

private:
    DateField(wxTextCtrl* text, const AppContext& ctx, wxSize boxPad);
    void Place();
    void OnPaint(wxPaintEvent&);
    void OnTextKey(wxKeyEvent& e);   // wxEVT_CHAR_HOOK on the box
    void OnTextChar(wxKeyEvent& e);  // wxEVT_CHAR on the box
    void OnTextSize(wxSizeEvent& e);
    void OnTextChanged(wxCommandEvent& e);
    void OnTextKillFocus(wxFocusEvent& e);
    void Pick(tf::Date d);
    friend class DateCalendarPopup;

    wxTextCtrl* text_;
    const AppContext& ctx_;
    wxSize boxPad_;
    DateCalendarPopup* popup_ = nullptr;
    bool hover_ = false;
};
