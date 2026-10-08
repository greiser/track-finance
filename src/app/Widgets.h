// Small custom-drawn controls shared by views (flat buttons, header bar, segmented control).
#pragma once
#include <functional>
#include <vector>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/window.h>

enum class ButtonStyle { Primary, Secondary, Ghost };

class FlatButton : public wxWindow {
public:
    FlatButton(wxWindow* parent, const wxString& label, ButtonStyle style = ButtonStyle::Secondary);
    std::function<void()> onClick;
    void SetLabelText(const wxString& s);
    void SetEnabledLook(bool enabled);

protected:
    wxSize DoGetBestClientSize() const override;

private:
    void OnPaint(wxPaintEvent&);
    wxString label_;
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
