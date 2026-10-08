// Small custom-drawn controls shared by views (flat buttons, header bar, segmented control).
#pragma once
#include <functional>
#include <vector>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/window.h>
#include <wx/access.h>

// Accessibility bridge for custom-drawn windows: each callback answers one MSAA question.
// Element 0 is the window itself; 1..count() are its simple (non-window) children.
class SimpleAccessible : public wxAccessible {
public:
    explicit SimpleAccessible(wxWindow* w) : wxAccessible(w) {}
    std::function<int()> count;                          // child elements (default 0)
    std::function<wxString(int)> name;                   // element name
    std::function<wxAccRole(int)> role;
    std::function<long(int)> state;                      // extra wxACC_STATE_* bits
    std::function<wxString(int)> value;
    std::function<wxString(int)> description;
    std::function<wxRect(int)> rect;                     // client coords of a child element
    std::function<void(int)> action;                     // default action (click)
    std::function<wxString(int)> actionName;
    std::function<int()> focusedChild;                   // 0 = self

    wxAccStatus GetName(int id, wxString* out) override;
    wxAccStatus GetRole(int id, wxAccRole* out) override;
    wxAccStatus GetState(int id, long* out) override;
    wxAccStatus GetValue(int id, wxString* out) override;
    wxAccStatus GetDescription(int id, wxString* out) override;
    wxAccStatus GetChildCount(int* out) override;
    wxAccStatus GetChild(int id, wxAccessible** out) override;
    wxAccStatus GetParent(wxAccessible** out) override;
    wxAccStatus GetLocation(wxRect& r, int id) override;
    wxAccStatus HitTest(const wxPoint& pt, int* id, wxAccessible** obj) override;
    wxAccStatus DoDefaultAction(int id) override;
    wxAccStatus GetDefaultAction(int id, wxString* out) override;
    wxAccStatus GetFocus(int* id, wxAccessible** obj) override;
};

enum class ButtonStyle { Primary, Secondary, Ghost, Danger };

class FlatButton : public wxWindow {
public:
    FlatButton(wxWindow* parent, const wxString& label, ButtonStyle style = ButtonStyle::Secondary);
    std::function<void()> onClick;
    void SetLabelText(const wxString& s);
    void SetEnabledLook(bool enabled);
    bool IsEnabledLook() const { return enabled_; }
    void Click() { if (enabled_ && onClick) onClick(); }
    const wxString& LabelText() const { return label_; }
    // What screen readers announce when it should say more than the visible label.
    void SetAccessibleName(const wxString& s) { accName_ = s; }

protected:
    wxSize DoGetBestClientSize() const override;

private:
    void OnPaint(wxPaintEvent&);
    wxString label_, accName_;
    ButtonStyle style_;
    bool hover_ = false, down_ = false, enabled_ = true;
};

// Title + subtitle on the left, arbitrary controls on the right (add via Right()).
class HeaderBar : public wxPanel {
public:
    HeaderBar(wxWindow* parent, const wxString& title, const wxString& subtitle = {});
    void SetTitle(const wxString& t);
    void SetSubtitle(const wxString& s);
    wxBoxSizer* Right() { return right_; }

private:
    void OnPaint(wxPaintEvent&);
    wxString title_, subtitle_;
    wxBoxSizer* right_;
};

class SegmentedControl : public wxWindow {
public:
    SegmentedControl(wxWindow* parent, std::vector<wxString> items);
    int Selection() const { return sel_; }
    void SetSelection(int i);
    std::function<void(int)> onChange;

protected:
    wxSize DoGetBestClientSize() const override;

private:
    void OnPaint(wxPaintEvent&);
    int HitTest(int x) const;
    std::vector<wxString> items_;
    std::vector<int> widths_;
    int sel_ = 0, hover_ = -1;
};
