// Form building blocks for the app's modal cards (account dialogs and future forms):
//   ModalCard   borderless rounded dialog with a title, a body and a footer; dims the app behind
//               it, Esc cancels, Enter runs the primary action.
//   FormPanel   white surface that paints rounded field boxes around borderless text controls
//               (labels stay plain wxStaticText siblings, so screen readers name the fields).
//   PickerBox   keyboard-driven drop-down in the same style (Up/Down change, Space/F4 open).
//   IconButton  small glyph button (e.g. the card's close X).
// Everything here is keyboard reachable and exposes accessible names and roles.
#pragma once
#include <functional>
#include <vector>
#include <wx/dialog.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include "Widgets.h"

class FormPanel : public wxPanel {
public:
    explicit FormPanel(wxWindow* parent);
    ~FormPanel() override;
    static constexpr int kFieldPad = 8;  // sizer border around a boxed text control
    // Borderless text control; add it to a sizer with wxALL kFieldPad so its box has room.
    wxTextCtrl* AddText(const wxString& value = {}, long style = 0, const wxString& hint = {});
    // Plain label (create it right before the control it names).
    wxStaticText* AddLabel(const wxString& text, bool muted = false);
    // Wrapped small text, e.g. help lines and errors.
    wxStaticText* AddNote(const wxString& text, const wxColour& colour);
    // Paints a soft rounded panel behind `w` (inflated by kFieldPad + 4 x kFieldPad).
    void AddCallout(wxWindow* w, const wxColour& fill, const wxColour& stroke = wxNullColour);
    void SetError(wxWindow* field, bool on);
    std::function<void(wxDC&)> paintOver;  // extra painting (header text, separators)
    wxWindow* forcedFocus = nullptr;       // screenshot states: draw this field as focused
    // A resizable card: true where a screen point is on the card's resize edge, so the panel lets the
    // card take the mouse there (the panel covers the whole card).
    std::function<bool(const wxPoint&)> onResizeEdge;
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;

private:
    struct Box {
        wxWindow* w;
        bool callout = false;
        bool error = false;
        wxColour fill, stroke;
    };
    void OnPaint(wxPaintEvent&);
    void Track(const Box& b);
    std::vector<Box> boxes_;
};

class PickerBox : public wxWindow {
public:
    PickerBox(wxWindow* parent, const wxString& accessibleName);
    void SetItems(std::vector<wxString> items, int sel = 0);
    void SetSelection(int i);
    int Selection() const { return sel_; }
    wxString Value() const { return sel_ >= 0 && sel_ < static_cast<int>(items_.size()) ? items_[sel_] : wxString(); }
    size_t Count() const { return items_.size(); }
    std::function<void(int)> onChange;
    // After onChange, when a typed letter picked the only item starting with it (the choice is
    // settled, so a form can move on to the next field).
    std::function<void(int)> onTypedPick;
    wxString placeholder = L"Choose…";  // shown while nothing is selected (SetItems(..., -1))

protected:
    wxSize DoGetBestClientSize() const override { return wxSize(200, 36); }

private:
    void OnPaint(wxPaintEvent&);
    void OpenMenu();
    void Change(int i);
    std::vector<wxString> items_;
    int sel_ = -1;
    bool hover_ = false;
    wxString name_;
};

class IconButton : public wxWindow {
public:
    IconButton(wxWindow* parent, wchar_t glyph, const wxString& accessibleName);
    std::function<void()> onClick;
    bool AcceptsFocusFromKeyboard() const override { return false; }
    // A toggle (show / hide): new glyph and name.
    void SetGlyph(wchar_t glyph, const wxString& accessibleName) {
        glyph_ = glyph;
        name_ = accessibleName;
        SetToolTip(accessibleName);
        Refresh();
    }

private:
    wchar_t glyph_;
    wxString name_;
    bool hover_ = false;
};

class ModalCard : public wxDialog {
public:
    ModalCard(wxWindow* parent, const wxString& title, const wxString& subtitle, int width);
    ~ModalCard() override;
    FormPanel* Body() { return panel_; }
    wxBoxSizer* Content() { return content_; }
    wxBoxSizer* FooterLeft() { return footLeft_; }
    wxBoxSizer* FooterRight() { return footRight_; }
    void SetHeading(const wxString& title, const wxString& subtitle);
    // Enter (outside a multi-line field or a focused button) runs this.
    std::function<void()> onAccept;
    // Focused (and, for a text field, fully selected) once the card is actually on screen, so
    // typing replaces the current value. Applied after Show, because showing resets selection.
    wxWindow* initialFocus = nullptr;
    // Lays out, sizes to content and centers on the main window.
    void Finish();
    // Resizes to the content after rows were shown or hidden.
    void Refit();
    // Grows (never shrinks) to fit content that got taller or wider while the card is open, and
    // keeps it inside the main window, so the footer buttons are never squeezed.
    void GrowToFit();
    // Modal with the app dimmed behind it. Returns wxID_OK / wxID_CANCEL.
    int RunModal();
    // Shows modelessly over a dimmed app (screenshot states).
    void ShowStatic();
    void Accept() { EndCard(wxID_OK); }
    // Retakes the dimmed picture of the app behind the card (it changed while the card was up).
    void RefreshBackdrop();
    // Keeps WS_CAPTION (so assistive tech sees a real dialog window, and Windows 11 gives it
    // rounded corners and a shadow) but removes the non-client area, so the card draws it all.
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
    void Cancel() { EndCard(wxID_CANCEL); }
    // Call before showing: the card's edges and corners resize it (a grip marks the bottom-right corner),
    // the content's stretchable items grow with it, and it opens at its natural size plus extraHeight,
    // shrunk if need be to fit inside the main window (never below its minimum layout).
    void EnableResize(int extraHeight = 0);

private:
    void EndCard(int code);
    int ResizeHit(const wxPoint& screen) const;  // HT* code for a resize edge, or 0
    bool resizable_ = false;
    int extraHeight_ = 0;
    void Dim(bool on);
    wxString title_, subtitle_;
    FormPanel* panel_;
    wxBoxSizer* content_;
    wxBoxSizer* footLeft_;
    wxBoxSizer* footRight_;
    IconButton* close_ = nullptr;
    wxWindow* dim_ = nullptr;
    int footerY_ = 0;
    bool modal_ = false;
};

// Asks before a delete, in the app's card: "Delete <what>?" with an optional line under the title
// and the reminder that Ctrl+Z brings it back. Enter deletes, Esc cancels. True to go ahead.
// A null parent uses the main window.
bool ConfirmDelete(wxWindow* parent, const wxString& what, const wxString& detail = wxString());
