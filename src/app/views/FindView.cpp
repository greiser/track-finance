#include "Export.h"
#include "ExportPrint.h"
#include "views/FindView.h"

#include <wx/checkbox.h>
#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/msgdlg.h>
#include <wx/listbox.h>
#include <wx/menu.h>
#include <wx/popupwin.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

#include "DateField.h"
#include "Forms.h"
#include "Invest.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = 20;     // page gutter (as the register)
constexpr int kRowH = 30;       // result row pitch
constexpr int kColHeadH = 34;
constexpr int kBandH = 96;
constexpr int kBarH = 48;
constexpr int kCellPad = 12;
constexpr int kLabelW = 80;     // criteria label column

namespace glyph {
constexpr wchar_t Search = 0xE721, Check = 0xE73E, Close = 0xE711, Transfer = 0xE8AB, Up = 0xE70E, Down = 0xE70D, Filter = 0xE71C,
                  Split = 0xE8C6;
}

const wxFont& iconFont(double pt) {
    static std::map<int, wxFont> cache;
    int key = static_cast<int>(pt * 10);
    auto it = cache.find(key);
    if (it == cache.end()) it = cache.emplace(key, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

void drawGlyph(wxDC& dc, wchar_t g, double pt, const wxColour& col, int cx, int cy) {
    dc.SetFont(iconFont(pt));
    dc.SetTextForeground(col);
    wxString s(g);
    auto sz = dc.GetTextExtent(s);
    dc.DrawText(s, cx - sz.x / 2, cy - sz.y / 2);
}

const wxFont& statFont() {
    static wxFont f = theme::fontAt(Font::NumericBold, 13);
    return f;
}

// Cleared-state marker, as the register draws it.
void drawClearMark(wxDC& dc, tf::ClearState st, int cx, int cy) {
    auto& c = colors();
    if (st == tf::ClearState::Reconciled) {
        theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, theme::blend(c.positive, c.surface, 0.12));
        drawGlyph(dc, glyph::Check, 6.5, *wxWHITE, cx, cy);
    } else if (st == tf::ClearState::Cleared) {
        theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.positiveSoft, c.positive);
        drawGlyph(dc, glyph::Check, 6.5, c.positive, cx, cy);
    } else {
        theme::fillRoundRect(dc, wxRect(cx - 7, cy - 7, 14, 14), 7, c.surface, c.borderStrong);
    }
}

// Draws text (ellipsized to width) with every occurrence of the searched words marked, the way a
// browser's find marks matches.
void drawMarked(wxDC& dc, const wxString& text, int x, int y, int width, const std::vector<wxString>& words) {
    if (width <= 0) return;
    wxString shown = wxControl::Ellipsize(text, dc, wxELLIPSIZE_END, width);
    if (!words.empty()) {
        wxString low = shown.Lower();
        wxColour mark = theme::blend(colors().warningSoft, colors().warning, 0.18);
        int h = dc.GetCharHeight();
        for (auto& w : words) {
            if (w.empty()) continue;
            size_t from = 0;
            while (true) {
                size_t p = low.find(w, from);
                if (p == wxString::npos) break;
                int x0 = x + dc.GetTextExtent(shown.Left(p)).x;
                int x1 = x + dc.GetTextExtent(shown.Left(p + w.length())).x;
                theme::fillRoundRect(dc, wxRect(x0 - 1, y - 1, x1 - x0 + 2, h + 2), 3, mark);
                from = p + w.length();
            }
        }
    }
    dc.DrawText(shown, x, y);
}

wxString stateName(tf::ClearState s) {
    switch (s) {
        case tf::ClearState::Reconciled: return "reconciled";
        case tf::ClearState::Cleared: return "cleared";
        default: return "uncleared";
    }
}

wxString plural(int n, const char* one, const char* many) { return wxString::Format("%d %s", n, n == 1 ? one : many); }

const wchar_t* kDot = L" \x00B7 ";
const wchar_t* kDash = L"\x2013";
}  // namespace

void FindColumns::layout(int width) {
    left = kMargin;
    right = std::max(width - kMargin, left + 900);
    w[Date] = 104;
    w[Account] = 128;
    w[Num] = 60;
    w[Amount] = 124;
    w[Status] = 48;
    int fixed = w[Date] + w[Account] + w[Num] + w[Amount] + w[Status];
    int flex = std::max(320, right - left - fixed);
    w[Payee] = flex * 30 / 100;
    w[Category] = flex * 36 / 100;
    w[Memo] = flex - w[Payee] - w[Category];
    int x0 = left;
    for (int i = 0; i < Count; ++i) {
        x[i] = x0;
        x0 += w[i];
    }
}

// ---------------------------------------------------------------- toggle chips

// A row of toggle chips (multi) or a segmented choice (radio). Keyboard: Left/Right move between
// chips, Space or Enter toggles; screen readers see check boxes (or radio buttons) with states.
class FindToggleChips : public wxWindow {
public:
    enum Mode { Multi, Radio };
    FindToggleChips(wxWindow* parent, const wxString& accName, std::vector<wxString> items, Mode mode)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          name_(accName), mode_(mode) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetItems(std::move(items));
        Bind(wxEVT_PAINT, &FindToggleChips::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest_(e.GetPosition());
            if (h != hover_) {
                hover_ = h;
                SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int h = HitTest_(e.GetPosition());
            mouseFocus_ = true;
            SetFocus();
            mouseFocus_ = false;
            if (h >= 0) {
                focus_ = h;
                UserToggle(h);
            }
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            // tabbing in starts on the first chip (a choice: on the chosen one)
            if (!mouseFocus_) focus_ = mode_ == Radio ? RadioSel() : 0;
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(items_.size());
            switch (e.GetKeyCode()) {
                case WXK_LEFT:
                case WXK_UP:
                    if (focus_ > 0) { --focus_; if (mode_ == Radio) UserToggle(focus_); Refresh(); }
                    return;
                case WXK_RIGHT:
                case WXK_DOWN:
                    if (focus_ + 1 < n) { ++focus_; if (mode_ == Radio) UserToggle(focus_); Refresh(); }
                    return;
                case WXK_HOME: focus_ = 0; Refresh(); return;
                case WXK_END: focus_ = n - 1; Refresh(); return;
                case WXK_SPACE:
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                    if (focus_ >= 0 && focus_ < n) UserToggle(focus_);
                    return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
            // a space typed as a character (not as the Space key) toggles too
            if (e.GetUnicodeKey() == ' ' && focus_ >= 0 && focus_ < static_cast<int>(items_.size())) { UserToggle(focus_); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) { return id == 0 ? name_ : items_[id - 1]; };
        acc->role = [this](int id) {
            if (id == 0) return wxROLE_SYSTEM_GROUPING;
            return mode_ == Radio ? wxROLE_SYSTEM_RADIOBUTTON : wxROLE_SYSTEM_CHECKBUTTON;
        };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1 && id <= static_cast<int>(on_.size())) {
                s |= wxACC_STATE_SYSTEM_FOCUSABLE;
                if (on_[id - 1]) s |= wxACC_STATE_SYSTEM_CHECKED;
                if (HasFocus() && focus_ == id - 1) s |= wxACC_STATE_SYSTEM_FOCUSED;
            }
            return s;
        };
        acc->rect = [this](int id) { return id >= 1 && id <= static_cast<int>(rects_.size()) ? rects_[id - 1] : wxRect(); };
        acc->action = [this](int id) {
            if (id >= 1 && id <= static_cast<int>(items_.size())) { focus_ = id - 1; UserToggle(id - 1); }
        };
        acc->actionName = [this](int) { return mode_ == Radio ? wxString("Select") : wxString("Toggle"); };
        acc->focusedChild = [this] { return focus_ + 1; };
        SetAccessible(acc);
    }

    void SetItems(std::vector<wxString> items) {
        items_ = std::move(items);
        on_.assign(items_.size(), false);
        if (mode_ == Radio && !on_.empty()) on_[0] = true;
        focus_ = 0;
        SetMinSize(DoGetBestClientSize());
        SetSize(DoGetBestClientSize());
        InvalidateBestSize();
        Refresh();
    }
    int Count() const { return static_cast<int>(items_.size()); }
    bool IsOn(int i) const { return i >= 0 && i < static_cast<int>(on_.size()) && on_[i]; }
    void SetOn(int i, bool v) {
        if (i < 0 || i >= static_cast<int>(on_.size())) return;
        if (mode_ == Radio) {
            std::fill(on_.begin(), on_.end(), false);
            on_[i] = true;
        } else {
            on_[i] = v;
        }
        Refresh();
    }
    int RadioSel() const {
        for (size_t i = 0; i < on_.size(); ++i)
            if (on_[i]) return static_cast<int>(i);
        return 0;
    }
    std::function<void(int)> onToggle;  // after the user toggles item i

protected:
    wxSize DoGetBestClientSize() const override {
        wxClientDC dc(const_cast<FindToggleChips*>(this));
        dc.SetFont(theme::font(Font::Body));
        auto& rects = const_cast<std::vector<wxRect>&>(rects_);
        rects.clear();
        int x = mode_ == Radio ? 2 : 0;
        for (auto& s : items_) {
            int w = dc.GetTextExtent(s).x + (mode_ == Radio ? 26 : 34);
            rects.emplace_back(x, mode_ == Radio ? 4 : 3, w, mode_ == Radio ? 28 : 30);
            x += w + (mode_ == Radio ? 0 : 6);
        }
        if (mode_ == Multi && !items_.empty()) x -= 6;
        return wxSize(x + (mode_ == Radio ? 2 : 0), 36);
    }

private:
    void UserToggle(int i) {
        if (mode_ == Radio) {
            if (on_[i]) return;
            SetOn(i, true);
        } else {
            on_[i] = !on_[i];
        }
        Refresh();
        if (onToggle) onToggle(i);
    }
    int HitTest_(const wxPoint& p) const {
        for (size_t i = 0; i < rects_.size(); ++i)
            if (rects_[i].Contains(p)) return static_cast<int>(i);
        return -1;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        wxColour bg = GetParent()->GetBackgroundColour();
        dc.SetBackground(wxBrush(bg));
        dc.Clear();
        dc.SetFont(theme::font(Font::Body));
        bool ring = HasFocus() && theme::focusRings();
        if (mode_ == Radio) {
            wxRect all(0, 2, GetClientSize().x, 32);
            theme::fillRoundRect(dc, all, theme::kRadius + 1, c.surfaceAlt, ring ? c.accent : c.border);
            for (size_t i = 0; i < items_.size(); ++i) {
                wxRect r = rects_[i];
                if (on_[i]) theme::fillRoundRect(dc, r, theme::kRadius, c.surface, c.borderStrong);
                else if (static_cast<int>(i) == hover_) theme::fillRoundRect(dc, r, theme::kRadius, c.border);
                dc.SetFont(on_[i] ? theme::font(Font::BodyBold) : theme::font(Font::Body));
                dc.SetTextForeground(on_[i] ? c.text : c.textMuted);
                auto sz = dc.GetTextExtent(items_[i]);
                dc.DrawText(items_[i], r.x + (r.width - sz.x) / 2, r.y + (r.height - sz.y) / 2);
                if (ring && static_cast<int>(i) == focus_) theme::fillRoundRect(dc, r, theme::kRadius, wxTransparentColour, c.accent);
            }
            return;
        }
        for (size_t i = 0; i < items_.size(); ++i) {
            wxRect r = rects_[i];
            bool on = on_[i], hov = static_cast<int>(i) == hover_;
            wxColour fill = on ? c.accentSoft : hov ? c.surfaceAlt : c.surface;
            wxColour stroke = on ? theme::blend(c.accent, c.surface, 0.35) : c.borderStrong;
            theme::fillRoundRect(dc, r, r.height / 2, fill, stroke);
            if (ring && static_cast<int>(i) == focus_) {
                wxRect o = r;
                o.Inflate(2);
                theme::fillRoundRect(dc, o, o.height / 2, wxTransparentColour, c.accent);
            }
            int tx = r.x + 17;
            if (on) drawGlyph(dc, glyph::Check, 7, c.accent, r.x + 13, r.y + r.height / 2);
            else theme::fillRoundRect(dc, wxRect(r.x + 9, r.y + r.height / 2 - 4, 8, 8), 4, c.surface, c.textFaint);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(on ? theme::blend(c.accent, c.text, 0.25) : c.text);
            auto sz = dc.GetTextExtent(items_[i]);
            dc.DrawText(items_[i], tx + 4, r.y + (r.height - sz.y) / 2);
        }
    }

    wxString name_;
    Mode mode_;
    std::vector<wxString> items_;
    std::vector<bool> on_;
    std::vector<wxRect> rects_;
    int hover_ = -1, focus_ = 0;
    bool mouseFocus_ = false;
};

// ---------------------------------------------------------------- category tokens

// Suggestion list under the category box. A popup (no focus): the keyboard stays in the box.
class FindSuggestPopup : public wxPopupWindow {
public:
    explicit FindSuggestPopup(wxWindow* parent) : wxPopupWindow(parent, wxBORDER_NONE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &FindSuggestPopup::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = e.GetY() / kItemH;
            if (r >= 0 && r < static_cast<int>(items_.size()) && r != sel_) { sel_ = r; Refresh(); }
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int r = e.GetY() / kItemH;
            if (r >= 0 && r < static_cast<int>(items_.size()) && onPick) onPick(r);
        });
    }
    struct Item {
        wxString parent, leaf, note;
    };
    void Set(std::vector<Item> items) {
        items_ = std::move(items);
        sel_ = items_.empty() ? -1 : 0;
        SetSize(GetSize().x, std::max(1, static_cast<int>(items_.size())) * kItemH + 2);
        Refresh();
    }
    int Sel() const { return sel_; }
    void Move_(int d) {
        if (items_.empty()) return;
        sel_ = std::clamp(sel_ + d, 0, static_cast<int>(items_.size()) - 1);
        Refresh();
    }
    size_t Count() const { return items_.size(); }
    std::function<void(int)> onPick;
    static constexpr int kItemH = 30;

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto sz = GetClientSize();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        dc.SetPen(wxPen(c.borderStrong));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0, 0, sz.x, sz.y);
        for (size_t i = 0; i < items_.size(); ++i) {
            int y = 1 + static_cast<int>(i) * kItemH;
            if (static_cast<int>(i) == sel_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(1, y, sz.x - 2, kItemH);
            }
            dc.SetFont(theme::font(Font::Body));
            int ty = y + (kItemH - dc.GetCharHeight()) / 2;
            int x = 12;
            if (!items_[i].parent.empty()) {
                dc.SetTextForeground(c.textMuted);
                wxString p = items_[i].parent + wxString(L" \x203A ");
                dc.DrawText(p, x, ty);
                x += dc.GetTextExtent(p).x;
            }
            dc.SetTextForeground(c.text);
            dc.DrawText(items_[i].leaf, x, ty);
            if (!items_[i].note.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, items_[i].note, sz.x - 12, y + (kItemH - dc.GetCharHeight()) / 2);
            }
        }
    }
    std::vector<Item> items_;
    int sel_ = -1;
};

// The category criterion: chosen categories as removable chips, then a box to type more.
class FindCategoryTokens : public wxPanel {
public:
    FindCategoryTokens(wxWindow* parent, AppContext& ctx) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(300, 36), wxTAB_TRAVERSAL),
                                                            ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(300, 36));
        // a zero-size label right before the box gives it its accessible name ("Categories")
        auto* name = new wxStaticText(this, wxID_ANY, "Categories", wxPoint(0, 0), wxSize(0, 0));
        name->SetMinSize(wxSize(0, 0));
        text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        text_->SetFont(theme::font(Font::Body));
        text_->SetBackgroundColour(colors().surface);
        text_->SetHint(L"Type a category\x2026");
        text_->SetName("Categories");
        popup_ = new FindSuggestPopup(this);
        popup_->onPick = [this](int i) { Pick(i); };
        Bind(wxEVT_PAINT, &FindCategoryTokens::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            for (size_t i = 0; i < closeRects_.size(); ++i)
                if (closeRects_[i].Contains(e.GetPosition())) { Remove(static_cast<int>(i)); return; }
            text_->SetFocus();
        });
        text_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            Refresh();
            CallAfter([this] { if (wxWindow::FindFocus() != text_) popup_->Hide(); });
            e.Skip();
        });
        text_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Suggest(); e.Skip(); });
        text_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            bool open = popup_->IsShown();
            if (k == WXK_DOWN && !open) { Suggest(true); return; }
            if (open && (k == WXK_DOWN || k == WXK_UP)) { popup_->Move_(k == WXK_DOWN ? 1 : -1); return; }
            if (open && (k == WXK_RETURN || k == WXK_NUMPAD_ENTER || (k == WXK_TAB && !text_->IsEmpty()))) {
                if (popup_->Sel() >= 0) { Pick(popup_->Sel()); return; }
            }
            if (k == WXK_ESCAPE && open) { popup_->Hide(); return; }
            if (k == WXK_BACK && text_->IsEmpty() && !sel_.empty()) { Remove(static_cast<int>(sel_.size()) - 1); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) {
            wxString s = "Categories";
            if (sel_.empty()) return s + ": any";
            s += ": ";
            for (size_t i = 0; i < sel_.size(); ++i) s += (i ? ", " : "") + Label(sel_[i]);
            return s;
        };
        acc->role = [](int) { return wxROLE_SYSTEM_GROUPING; };
        SetAccessible(acc);
    }

    // id -> (parent path, leaf) for every category the user can pick
    void SetChoices(std::vector<std::pair<tf::Id, std::pair<wxString, wxString>>> c) {
        choices_ = std::move(c);
        // drop choices that no longer exist
        std::vector<tf::Id> keep;
        for (auto id : sel_)
            if (Find_(id)) keep.push_back(id);
        sel_ = keep;
        Place();
        Refresh();
    }
    const std::vector<tf::Id>& Selected() const { return sel_; }
    void SetSelected(const std::vector<tf::Id>& ids) {
        sel_.clear();
        for (auto id : ids)
            if (Find_(id)) sel_.push_back(id);
        Place();
        Refresh();
    }
    wxTextCtrl* Text() { return text_; }
    std::function<void()> onChange;
    wxString Label(tf::Id id) const {
        auto* c = Find_(id);
        return c ? c->second : wxString();
    }

private:
    const std::pair<wxString, wxString>* Find_(tf::Id id) const {
        for (auto& [cid, l] : choices_)
            if (cid == id) return &l;
        return nullptr;
    }
    void Suggest(bool force = false) {
        wxString q = text_->GetValue().Strip(wxString::both).Lower();
        if (q.empty() && !force) { popup_->Hide(); return; }
        std::vector<std::pair<int, size_t>> ranked;
        for (size_t i = 0; i < choices_.size(); ++i) {
            if (std::find(sel_.begin(), sel_.end(), choices_[i].first) != sel_.end()) continue;
            wxString leaf = choices_[i].second.second.Lower(), full = (choices_[i].second.first + ":" + choices_[i].second.second).Lower();
            int rank = q.empty() ? 3 : leaf.StartsWith(q) ? 0 : full.StartsWith(q) ? 1 : full.Contains(q) ? 2 : -1;
            if (rank >= 0) ranked.emplace_back(rank, i);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.first < b.first; });
        shown_.clear();
        std::vector<FindSuggestPopup::Item> items;
        for (auto& [r, i] : ranked) {
            if (items.size() >= 8) break;
            shown_.push_back(choices_[i].first);
            auto& lab = choices_[i].second;
            wxString note;
            bool hasKids = false;
            for (auto& ch : ctx_.ledger->children(choices_[i].first))
                if (!ch->hidden) hasKids = true;
            if (hasKids) note = "with subcategories";
            items.push_back({lab.first, lab.second, note});
        }
        if (items.empty()) { popup_->Hide(); return; }
        wxRect box = GetScreenRect();
        popup_->SetSize(box.x, box.GetBottom() + 3, std::max(box.width, 320), 10);
        popup_->Set(std::move(items));
        if (!popup_->IsShown()) popup_->Show();
    }
    void Pick(int i) {
        if (i < 0 || i >= static_cast<int>(shown_.size())) return;
        sel_.push_back(shown_[i]);
        text_->ChangeValue("");
        popup_->Hide();
        Place();
        Refresh();
        if (onChange) onChange();
    }
    void Remove(int i) {
        if (i < 0 || i >= static_cast<int>(sel_.size())) return;
        sel_.erase(sel_.begin() + i);
        Place();
        Refresh();
        if (onChange) onChange();
    }
    void Place() {
        wxClientDC dc(this);
        dc.SetFont(theme::font(Font::Body));
        tokRects_.clear();
        closeRects_.clear();
        auto sz = GetClientSize();
        int x = 6;
        for (auto id : sel_) {
            int w = dc.GetTextExtent(Label(id)).x + 34;
            wxRect r(x, 5, w, sz.y - 10);
            tokRects_.push_back(r);
            closeRects_.emplace_back(r.GetRight() - 20, r.y, 20, r.height);
            x += w + 6;
        }
        int h = text_->GetBestSize().y;
        int tx = x + 4;
        text_->SetSize(tx, (sz.y - h) / 2, std::max(60, sz.x - tx - 8), h);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        auto sz = GetClientSize();
        bool focus = wxWindow::FindFocus() == text_;
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius, c.surface, focus ? c.accent : c.borderStrong);
        if (focus) theme::fillRoundRect(dc, wxRect(1, 1, sz.x - 2, sz.y - 2), theme::kRadius - 1, c.surface, c.accent);
        dc.SetFont(theme::font(Font::Body));
        for (size_t i = 0; i < sel_.size(); ++i) {
            wxRect r = tokRects_[i];
            theme::fillRoundRect(dc, r, 4, c.accentSoft, theme::blend(c.accent, c.surface, 0.6));
            dc.SetTextForeground(theme::blend(c.accent, c.text, 0.25));
            dc.DrawText(Label(sel_[i]), r.x + 9, r.y + (r.height - dc.GetCharHeight()) / 2);
            drawGlyph(dc, glyph::Close, 6, c.accent, closeRects_[i].x + 9, r.y + r.height / 2);
            dc.SetFont(theme::font(Font::Body));
        }
    }

    AppContext& ctx_;
    wxTextCtrl* text_;
    FindSuggestPopup* popup_;
    std::vector<std::pair<tf::Id, std::pair<wxString, wxString>>> choices_;
    std::vector<tf::Id> sel_, shown_;
    std::vector<wxRect> tokRects_, closeRects_;
};

// ---------------------------------------------------------------- header band

struct FindBandData {
    wxString title, tag, subtitle;
    bool saved = false, edited = false;
    int count = 0, inCount = 0, outCount = 0, accounts = 0;
    tf::Money in, out, net;
    tf::Date first, last;
    wxString accountNote;
};

class FindBand : public wxWindow {
public:
    explicit FindBand(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kBandH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kBandH));
        Bind(wxEVT_PAINT, &FindBand::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Summary(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        acc->value = [this](int) { return Summary(); };
        SetAccessible(acc);
    }
    void Set(FindBandData d) {
        d_ = std::move(d);
        Refresh();
    }
    // What a screen reader (or a test) reads: the title and every total.
    wxString Summary() const {
        return wxString::Format("%s: %s, money in %s, money out %s, net %s", d_.title, plural(d_.count, "transaction", "transactions"),
                                theme::money(d_.in), theme::money(d_.out), theme::money(d_.net));
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        int x0 = kMargin + 2;
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        wxString title = wxControl::Ellipsize(d_.title, dc, wxELLIPSIZE_END, 330);
        dc.DrawText(title, x0, 14);
        auto tsz = dc.GetTextExtent(title);
        // tag pill: "Saved search" / "All accounts"
        dc.SetFont(theme::font(Font::SmallBold));
        auto gsz = dc.GetTextExtent(d_.tag);
        wxRect pill(x0 + tsz.x + 10, 14 + (tsz.y - gsz.y - 6) / 2 + 1, gsz.x + 16, gsz.y + 6);
        theme::fillRoundRect(dc, pill, pill.height / 2, d_.saved ? c.accentSoft : c.surface, d_.saved ? wxNullColour : c.border);
        dc.SetTextForeground(d_.saved ? c.accent : c.textMuted);
        dc.DrawText(d_.tag, pill.x + 8, pill.y + 3);
        int heroRight = pill.GetRight();
        if (d_.edited) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.warning);
            dc.DrawText("edited", pill.GetRight() + 8, pill.y + 3);
            heroRight += 8 + dc.GetTextExtent("edited").x;
        }
        // hero: the count
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(c.text);
        wxString n = wxString::Format("%d", d_.count);
        dc.DrawText(n, x0 - 1, 46);
        int nx = x0 - 1 + dc.GetTextExtent(n).x;
        dc.SetFont(theme::fontAt(Font::Body, 11.5));
        dc.SetTextForeground(c.textMuted);
        wxString what = d_.count == 1 ? " transaction" : " transactions";
        auto wsz = dc.GetTextExtent(what);
        dc.DrawText(what, nx, 46 + dc.GetCharHeight() / 2 + 3);
        heroRight = std::max(heroRight, nx + wsz.x);

        struct Stat {
            wxString label, value, caption;
            wxColour colour;
        };
        std::vector<Stat> stats;
        stats.push_back({"Money in", theme::money(d_.in), plural(d_.inCount, "deposit", "deposits"), d_.in.isZero() ? c.text : c.positive});
        stats.push_back({"Money out", theme::money(d_.out), plural(d_.outCount, "payment", "payments"), c.text});
        stats.push_back({"Net", theme::moneySigned(d_.net), d_.accountNote, d_.net.cents < 0 ? c.negative : d_.net.cents > 0 ? c.positive : c.text});
        wxString span = d_.first.valid() ? theme::date(d_.first) + wxString(kDash) + theme::date(d_.last) : wxString(L"\x2014");
        int months = d_.first.valid() ? (d_.last.year() - d_.first.year()) * 12 + d_.last.month() - d_.first.month() + 1 : 0;
        stats.push_back({"Dates", span, d_.first.valid() ? plural(months, "month", "months") : wxString("No matches"), c.text});
        int sx = std::max(heroRight + 56, x0 + 300);
        const int statW = 178;
        for (size_t i = 0; i < stats.size(); ++i) {
            int x = sx + static_cast<int>(i) * statW;
            if (i == 3) x += 6;
            if (x + 150 > sz.x) break;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 20, x - 20, 84);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].label, x, 20);
            dc.SetFont(i == 3 ? theme::fontAt(Font::NumericBold, 11) : statFont());
            dc.SetTextForeground(stats[i].colour);
            dc.DrawText(stats[i].value, x, i == 3 ? 42 : 39);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, stats[i].caption, x, 66, statW - 26 + (i == 3 ? 40 : 0));
        }
    }
    FindBandData d_;
};

// ---------------------------------------------------------------- criteria card (white, rounded)

class FindCard : public wxPanel {
public:
    explicit FindCard(wxWindow* parent) : wxPanel(parent, wxID_ANY) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            auto sz = GetClientSize();
            theme::fillRoundRect(dc, wxRect(kMargin, 0, sz.x - 2 * kMargin, sz.y), theme::kRadius + 2, c.surface, c.border);
            if (footerY > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.3)));
                dc.DrawLine(kMargin + 1, footerY, sz.x - kMargin - 1, footerY);
            }
            if (compactText.size()) {
                dc.SetFont(theme::font(Font::Body));
                drawGlyph(dc, glyph::Filter, 9, c.textMuted, kMargin + 22, sz.y / 2);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                theme::drawTextEllipsized(dc, compactText, kMargin + 40, (sz.y - dc.GetCharHeight()) / 2, sz.x - 2 * kMargin - 40 - compactRight);
            }
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }
    int footerY = 0;
    wxString compactText;
    int compactRight = 170;  // room for the "Edit criteria" button
};

// ---------------------------------------------------------------- results bar (selection actions)

class FindResultsBar : public wxPanel {
public:
    FindResultsBar(wxWindow* parent, FindView* view) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kBarH)), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        SetMinSize(wxSize(-1, kBarH));
        auto* s = new wxBoxSizer(wxHORIZONTAL);
        s->AddStretchSpacer(1);
        auto add = [&](const wxString& label, const wxString& acc, std::function<void()> fn, ButtonStyle st = ButtonStyle::Secondary) {
            auto* b = new FlatButton(this, label, st);
            b->SetAccessibleName(acc);
            b->onClick = std::move(fn);
            s->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
            return b;
        };
        open_ = add("Open in register", "Open in register (Enter)", [this] {
            auto sel = view_->Selection();
            if (!sel.empty()) view_->Jump(sel.front());
        });
        edit_ = add(L"Edit\x2026", "Edit transaction (F2)", [this] {
            auto sel = view_->Selection();
            if (!sel.empty()) view_->EditHit(sel.front());
        });
        recat_ = add(L"Recategorize\x2026", "Recategorize selected (C)", [this] { view_->RecategorizeSelection(); });
        clear_ = add("Mark cleared", "Mark selected cleared (Space)", [this] { view_->ToggleClearedSelection(); });
        del_ = add("Delete", "Delete selected (Delete)", [this] { view_->DeleteSelection(); }, ButtonStyle::Danger);
        export_ = add("Export", "Export the results (Ctrl+E)", [this] {
            tf::TableDoc d;
            if (view_->BuildExportDoc(d)) exportui::ExportDoc(view_, view_->Ctx(), &d);
        }, ButtonStyle::Ghost);
        s->AddSpacer(kMargin);
        SetSizer(s);
        Bind(wxEVT_PAINT, &FindResultsBar::OnPaint, this);
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return text_; };
        acc->role = [](int) { return wxROLE_SYSTEM_TOOLBAR; };
        SetAccessible(acc);
    }
    void Update_(int selected, tf::Money selNet, bool allCleared, bool canEdit) {
        auto& r = view_->Result();
        if (selected == 0) {
            text_ = r.hits.empty() ? wxString("No matches") : plural(static_cast<int>(r.hits.size()), "result", "results");
            sub_ = r.hits.empty() ? wxString("Loosen a criterion, or press Clear.") : wxString("Select rows to change them here");
        } else {
            text_ = plural(selected, "selected", "selected");
            sub_ = "net " + theme::moneySigned(selNet) + wxString(kDot) + "Ctrl+A selects all";
        }
        for (auto* b : {open_, edit_, recat_, clear_, del_}) b->SetEnabledLook(selected > 0);
        open_->SetEnabledLook(selected == 1);
        edit_->SetEnabledLook(selected == 1 && canEdit);
        clear_->SetLabelText(selected > 0 && allCleared ? "Mark uncleared" : "Mark cleared");
        export_->SetEnabledLook(!r.hits.empty());
        Layout();
        Refresh();
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        int y = (GetClientSize().y - 20) / 2 + 1;
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        dc.DrawText(text_, kMargin + 2, y);
        int x = kMargin + 2 + dc.GetTextExtent(text_).x + 10;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(sub_, x, y + 2);
    }
    FindView* view_;
    FlatButton *open_, *edit_, *recat_, *clear_, *del_, *export_;
    wxString text_, sub_;
};

// ---------------------------------------------------------------- column header (sortable)

class FindColumnHeader : public wxWindow {
public:
    FindColumnHeader(wxWindow* parent, FindView* view) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kColHeadH)), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kColHeadH));
        Bind(wxEVT_PAINT, &FindColumnHeader::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = ColAt(e.GetX());
            if (h != hover_) { hover_ = h; SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor); Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int h = ColAt(e.GetX());
            if (h >= 0) view_->SortBy(h);
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [] { return static_cast<int>(FindColumns::Count); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Result columns");
            wxString n = Name(id - 1);
            if (view_->SortColumn() == id - 1) n += view_->SortAscending() ? ", sorted ascending" : ", sorted descending";
            return n;
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_COLUMNHEADER; };
        acc->rect = [this](int id) {
            auto& cols = view_->Columns();
            return id >= 1 ? wxRect(cols.x[id - 1], 0, cols.w[id - 1], kColHeadH) : wxRect();
        };
        acc->action = [this](int id) { if (id >= 1) view_->SortBy(id - 1); };
        acc->actionName = [](int) { return wxString("Sort"); };
        SetAccessible(acc);
    }
    static wxString Name(int col) {
        static const wxString names[] = {"Date", "Account", "Num", "Payee", "Category", "Memo", "Amount", "Status"};
        return names[col];
    }
    bool AcceptsFocus() const override { return false; }

private:
    int ColAt(int x) const {
        auto& cols = view_->Columns();
        for (int i = 0; i < FindColumns::Count; ++i)
            if (x >= cols.x[i] && x < cols.x[i] + cols.w[i]) return i;
        return -1;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto& cols = view_->Columns();
        theme::fillRoundRect(dc, wxRect(cols.left, 0, cols.right - cols.left, kColHeadH + 20), theme::kRadius + 2, c.surface, c.border);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left + 1, kColHeadH - 1, cols.right - 1, kColHeadH - 1);
        dc.SetFont(theme::font(Font::SmallBold));
        int y = (kColHeadH - dc.GetTextExtent("Ag").y) / 2;
        for (int i = 0; i < FindColumns::Count; ++i) {
            bool sorted = view_->SortColumn() == i;
            dc.SetTextForeground(sorted || hover_ == i ? c.text : c.textMuted);
            dc.SetFont(theme::font(Font::SmallBold));
            wxString n = i == FindColumns::Status ? wxString() : Name(i);
            bool right = i == FindColumns::Amount;
            int tx;
            if (i == FindColumns::Status) {
                drawGlyph(dc, glyph::Check, 8, sorted || hover_ == i ? c.text : c.textMuted, cols.x[i] + cols.w[i] / 2 - (sorted ? 5 : 0), kColHeadH / 2);
                tx = cols.x[i] + cols.w[i] / 2 + 3;
            } else if (right) {
                int w = dc.GetTextExtent(n).x;
                tx = cols.x[i] + cols.w[i] - kCellPad - w - (sorted ? 14 : 0);
                dc.DrawText(n, tx, y);
                tx += w + 4;
            } else {
                dc.DrawText(n, cols.x[i] + kCellPad, y);
                tx = cols.x[i] + kCellPad + dc.GetTextExtent(n).x + 4;
            }
            if (sorted) drawGlyph(dc, view_->SortAscending() ? glyph::Up : glyph::Down, 6.5, c.accent, tx + 5, kColHeadH / 2 + 1);
        }
    }
    FindView* view_;
    int hover_ = -1;
};

// ---------------------------------------------------------------- results grid

class FindGrid : public wxScrolled<wxWindow> {
public:
    FindGrid(wxWindow* parent, FindView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &FindGrid::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateVirtual(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;  // no hover tint from wherever the pointer happens to be
            int r = RowAt(e.GetPosition());
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r < 0) return;
            Click(r, e.ControlDown(), e.ShiftDown());
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0 && !sel_.count(r)) Click(r, false, false);
            Menu(e.GetPosition());
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            if (r >= 0) view_->Jump(view_->Order()[r]);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(view_->Order().size());
            int page = std::max(1, GetClientSize().y / kRowH - 1);
            bool shift = e.ShiftDown();
            switch (e.GetKeyCode()) {
                case WXK_DOWN: MoveTo(cursor_ + 1, shift); return;
                case WXK_UP: MoveTo(cursor_ - 1, shift); return;
                case WXK_PAGEDOWN: MoveTo(cursor_ + page, shift); return;
                case WXK_PAGEUP: MoveTo(cursor_ - page, shift); return;
                case WXK_HOME: MoveTo(0, shift); return;
                case WXK_END: MoveTo(n - 1, shift); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                    if (cursor_ >= 0 && cursor_ < n) view_->Jump(view_->Order()[cursor_]);
                    return;
                case WXK_F2:
                    if (cursor_ >= 0 && cursor_ < n) view_->EditHit(view_->Order()[cursor_]);
                    return;
                case WXK_SPACE: view_->ToggleClearedSelection(); return;
                case WXK_DELETE: view_->DeleteSelection(); return;
                case WXK_WINDOWS_MENU: Menu(wxPoint(view_->Columns().x[FindColumns::Payee], (cursor_ - GetViewStart().y + 1) * kRowH)); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: break;
            }
            if (e.GetKeyCode() == WXK_F10 && shift) { Menu(wxPoint(view_->Columns().x[FindColumns::Payee], (cursor_ - GetViewStart().y + 1) * kRowH)); return; }
            if (e.ControlDown() && (e.GetKeyCode() == 'A')) { SelectAll(); return; }
            e.Skip();
        });
        Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
            wxChar ch = e.GetUnicodeKey();
            if (e.ControlDown() || e.AltDown()) { e.Skip(); return; }
            if (ch == 'c' || ch == 'C') { view_->RecategorizeSelection(); return; }
            if (ch == ' ') { view_->ToggleClearedSelection(); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(view_->Order().size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString::Format("Results, %d rows", static_cast<int>(view_->Order().size()));
            return RowText(id - 1);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1) {
                s |= wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
                if (sel_.count(id - 1)) s |= wxACC_STATE_SYSTEM_SELECTED;
                if (HasFocus() && cursor_ == id - 1) s |= wxACC_STATE_SYSTEM_FOCUSED;
            }
            return s;
        };
        acc->rect = [this](int id) {
            auto& cols = view_->Columns();
            int y = (id - 1 - GetViewStart().y) * kRowH;
            return wxRect(cols.left, y, cols.right - cols.left, kRowH);
        };
        acc->action = [this](int id) {
            if (id >= 1 && id <= static_cast<int>(view_->Order().size())) view_->Jump(view_->Order()[id - 1]);
        };
        acc->actionName = [](int) { return wxString("Open in register"); };
        acc->focusedChild = [this] { return cursor_ + 1; };
        SetAccessible(acc);
    }

    // After a rerun: keep the selection on the same rows (by transaction and account).
    void Reset(const std::set<std::pair<tf::Id, tf::Id>>& keepSel, std::pair<tf::Id, tf::Id> keepCursor) {
        sel_.clear();
        cursor_ = -1;
        auto& order = view_->Order();
        auto& hits = view_->Result().hits;
        for (int i = 0; i < static_cast<int>(order.size()); ++i) {
            auto& h = hits[order[i]];
            std::pair<tf::Id, tf::Id> k{h.txnId, h.accountId};
            if (keepSel.count(k)) sel_.insert(i);
            if (k == keepCursor) cursor_ = i;
        }
        if (cursor_ < 0 && !sel_.empty()) cursor_ = *sel_.begin();
        if (anchor_ >= static_cast<int>(order.size())) anchor_ = cursor_;
        hover_ = -1;
        UpdateVirtual();
        Refresh();
    }
    std::set<std::pair<tf::Id, tf::Id>> SelectedKeys() const {
        std::set<std::pair<tf::Id, tf::Id>> out;
        auto& order = view_->Order();
        auto& hits = view_->Result().hits;
        for (int i : sel_)
            if (i < static_cast<int>(order.size())) out.insert({hits[order[i]].txnId, hits[order[i]].accountId});
        return out;
    }
    std::pair<tf::Id, tf::Id> CursorKey() const {
        auto& order = view_->Order();
        if (cursor_ < 0 || cursor_ >= static_cast<int>(order.size())) return {tf::kNoId, tf::kNoId};
        auto& h = view_->Result().hits[order[cursor_]];
        return {h.txnId, h.accountId};
    }
    std::vector<int> SelectedHits() const {
        std::vector<int> out;
        auto& order = view_->Order();
        for (int i : sel_)
            if (i < static_cast<int>(order.size())) out.push_back(order[i]);
        return out;
    }
    int CursorHit() const {
        auto& order = view_->Order();
        return cursor_ >= 0 && cursor_ < static_cast<int>(order.size()) ? order[cursor_] : -1;
    }
    void SelectRow(int r) {
        int n = static_cast<int>(view_->Order().size());
        if (n == 0) return;
        Click(std::clamp(r, 0, n - 1), false, false);
    }
    void SelectAll() {
        sel_.clear();
        for (int i = 0; i < static_cast<int>(view_->Order().size()); ++i) sel_.insert(i);
        Refresh();
        view_->SelectionChanged();
    }
    void ScrollTop() { Scroll(0, 0); }

private:
    void Click(int r, bool ctrl, bool shift) {
        if (shift && anchor_ >= 0) {
            if (!ctrl) sel_.clear();
            for (int i = std::min(anchor_, r); i <= std::max(anchor_, r); ++i) sel_.insert(i);
        } else if (ctrl) {
            if (sel_.count(r)) sel_.erase(r);
            else sel_.insert(r);
            anchor_ = r;
        } else {
            sel_ = {r};
            anchor_ = r;
        }
        cursor_ = r;
        EnsureVisible(r);
        Refresh();
        view_->SelectionChanged();
    }
    void MoveTo(int r, bool shift) {
        int n = static_cast<int>(view_->Order().size());
        if (n == 0) return;
        r = std::clamp(r, 0, n - 1);
        if (shift) {
            if (anchor_ < 0) anchor_ = std::max(0, cursor_);
            sel_.clear();
            for (int i = std::min(anchor_, r); i <= std::max(anchor_, r); ++i) sel_.insert(i);
        } else {
            sel_ = {r};
            anchor_ = r;
        }
        cursor_ = r;
        EnsureVisible(r);
        Refresh();
        view_->SelectionChanged();
    }
    void Menu(const wxPoint& pt) {
        auto sel = SelectedHits();
        if (sel.empty()) return;
        enum { kOpen = 1, kEdit, kRecat, kClear, kDelete, kAll };
        wxMenu m;
        m.Append(kOpen, "&Open in register\tEnter")->Enable(sel.size() == 1);
        m.Append(kEdit, L"&Edit\x2026\tF2")->Enable(sel.size() == 1);
        m.Append(kRecat, L"&Recategorize\x2026\tC");
        m.Append(kClear, "Mark &cleared / uncleared\tSpace");
        m.Append(kDelete, "&Delete\tDel");
        m.AppendSeparator();
        m.Append(kAll, "Select &all\tCtrl+A");
        switch (GetPopupMenuSelectionFromUser(m, pt)) {
            case kOpen: view_->Jump(sel.front()); break;
            case kEdit: view_->EditHit(sel.front()); break;
            case kRecat: view_->RecategorizeSelection(); break;
            case kClear: view_->ToggleClearedSelection(); break;
            case kDelete: view_->DeleteSelection(); break;
            case kAll: SelectAll(); break;
            default: break;
        }
    }
    void UpdateVirtual() { SetVirtualSize(-1, static_cast<int>(view_->Order().size() + 1) * kRowH + 24); }
    void EnsureVisible(int r) {
        if (r < 0) return;
        int first = GetViewStart().y;
        int visible = std::max(1, GetClientSize().y / kRowH);
        if (r < first) Scroll(0, r);
        else if (r >= first + visible) Scroll(0, r - visible + 1);
    }
    int RowAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        if (u.y < 0) return -1;
        int r = u.y / kRowH;
        return r < static_cast<int>(view_->Order().size()) ? r : -1;
    }
    wxString RowText(int r) const {
        auto& order = view_->Order();
        if (r < 0 || r >= static_cast<int>(order.size())) return {};
        auto& h = view_->Result().hits[order[r]];
        wxString cat = h.categoryId != tf::kNoId ? view_->CategoryLabel(h.categoryId) : wxString::Format("Split, %d categories", h.categoryCount);
        return wxString::Format("%s, %s, %s, %s, %s, %s", theme::date(h.date), view_->AccountLabel(h.accountId), theme::u8(h.payee), cat,
                                theme::moneySigned(h.amount), stateName(h.state));
    }
    void DrawCategory(wxDC& dc, const tf::FindHit& h, int x, int y, int width) {
        auto& c = colors();
        dc.SetFont(theme::font(Font::Body));
        if (h.categoryId == tf::kNoId) {
            if (h.categoryCount == 0) {
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(wxString(L"\x2014"), x, y);
                return;
            }
            dc.SetTextForeground(c.accent);
            dc.DrawText("Split", x, y);
            int sx = x + dc.GetTextExtent("Split").x;
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(wxString::Format(L"  %d categories", h.categoryCount), sx, y);
            return;
        }
        auto a = ctx_.ledger->account(h.categoryId);
        if (!a) return;
        int x0 = x;
        if (h.partial) {
            // one line of a split transaction: say so before the category
            dc.SetTextForeground(c.accent);
            wxString s = wxString(L"Split \x203A ");
            dc.DrawText(s, x, y);
            x += dc.GetTextExtent(s).x;
        }
        int avail = width - (x - x0);
        if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) {
            drawGlyph(dc, glyph::Transfer, 8.5, c.accent, x + 6, y + dc.GetCharHeight() / 2 + 1);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(a->name), x + 18, y, avail - 18);
            return;
        }
        wxString full = theme::u8(a->fullName);
        wxString label = a->type == tf::AccountType::Equity ? full : full.AfterFirst(':');
        int colon = label.Find(':', true);
        auto& mw = view_->MarkWords(2);
        if (colon == wxNOT_FOUND) {
            dc.SetTextForeground(c.text);
            drawMarked(dc, label, x, y, avail, mw);
            return;
        }
        wxString parent = label.Left(colon);
        parent.Replace(":", wxString(L" \x203A "));
        parent += wxString(L" \x203A ");
        wxString leaf = label.Mid(colon + 1);
        int leafW = dc.GetTextExtent(leaf).x;
        int parentW = std::min(dc.GetTextExtent(parent).x, std::max(0, avail - leafW));
        dc.SetTextForeground(c.textMuted);
        if (parentW > 12) drawMarked(dc, parent, x, y, parentW, mw);
        else parentW = 0;
        dc.SetTextForeground(c.text);
        drawMarked(dc, leaf, x + parentW, y, avail - parentW, mw);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto& cols = view_->Columns();
        auto csz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(cols.left, 0, cols.right - cols.left, csz.y);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left, 0, cols.left, csz.y);
        dc.DrawLine(cols.right - 1, 0, cols.right - 1, csz.y);
        auto& order = view_->Order();
        auto& hits = view_->Result().hits;
        if (order.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No transactions match. Loosen a criterion above, switch Match to Any, or press Clear.", cols.x[FindColumns::Account] + kCellPad, 16);
            return;
        }
        DoPrepareDC(dc);
        int first = std::max(0, GetViewStart().y - 1);
        int last = std::min(static_cast<int>(order.size()), first + csz.y / kRowH + 3);
        const wxColour hair = theme::blend(c.border, c.surface, 0.35);
        dc.SetFont(theme::font(Font::Body));
        int textH = dc.GetCharHeight();
        bool focus = HasFocus();
        for (int i = first; i < last; ++i) {
            auto& h = hits[order[i]];
            int y = i * kRowH;
            int ty = y + (kRowH - textH) / 2;
            wxRect rr(cols.left + 1, y, cols.right - cols.left - 2, kRowH);
            bool selected = sel_.count(i) > 0;
            if (selected || i == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(selected ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(rr);
                if (selected) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(cols.left, y, 3, kRowH);
                }
            }
            if (focus && i == cursor_ && theme::focusRings()) {
                dc.SetPen(wxPen(theme::blend(c.accent, c.surface, 0.4), 1, wxPENSTYLE_DOT));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRectangle(rr.x + 3, rr.y + 1, rr.width - 4, rr.height - 2);
            }
            if (i > 0) {
                dc.SetPen(wxPen(hair));
                dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
            }
            auto rightText = [&](const wxString& s, int col) { theme::drawTextRight(dc, s, cols.x[col] + cols.w[col] - kCellPad, ty); };
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::date(h.date), cols.x[FindColumns::Date] + kCellPad, ty);
            // account: a small coloured dot keeps accounts apart at a glance
            {
                int ax = cols.x[FindColumns::Account] + kCellPad;
                theme::fillRoundRect(dc, wxRect(ax, y + kRowH / 2 - 4, 8, 8), 4, view_->AccountColour(h.accountId));
                dc.SetTextForeground(c.text);
                theme::drawTextEllipsized(dc, view_->AccountLabel(h.accountId), ax + 14, ty, cols.w[FindColumns::Account] - kCellPad - 18);
            }
            dc.SetTextForeground(c.textMuted);
            drawMarked(dc, theme::u8(h.num), cols.x[FindColumns::Num] + kCellPad, ty, cols.w[FindColumns::Num] - kCellPad - 4, view_->MarkWords(3));
            dc.SetTextForeground(c.text);
            drawMarked(dc, theme::u8(h.payee), cols.x[FindColumns::Payee] + kCellPad, ty, cols.w[FindColumns::Payee] - 2 * kCellPad,
                       view_->MarkWords(0));
            DrawCategory(dc, h, cols.x[FindColumns::Category] + kCellPad, ty, cols.w[FindColumns::Category] - 2 * kCellPad);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            drawMarked(dc, theme::u8(h.memo), cols.x[FindColumns::Memo] + kCellPad, ty, cols.w[FindColumns::Memo] - 2 * kCellPad, view_->MarkWords(1));
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(h.amount.cents > 0 ? c.positive : c.text);
            rightText(h.amount.cents > 0 ? theme::moneySigned(h.amount) : theme::money(h.amount), FindColumns::Amount);
            drawClearMark(dc, h.state, cols.x[FindColumns::Status] + cols.w[FindColumns::Status] / 2, y + kRowH / 2);
        }
        // totals row: count, money in / out, and the net under the amounts
        int endY = static_cast<int>(order.size()) * kRowH;
        {
            auto& r = view_->Result();
            wxRect tr(cols.left + 1, endY, cols.right - cols.left - 2, kRowH + 2);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(theme::blend(c.appBg, c.surface, 0.45)));
            dc.DrawRectangle(tr);
            dc.SetPen(wxPen(c.borderStrong));
            dc.DrawLine(cols.left + 1, endY, cols.right - 1, endY);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(cols.left + 1, endY + kRowH + 2, cols.right - 1, endY + kRowH + 2);
            dc.SetFont(theme::font(Font::SmallBold));
            int ty = endY + (kRowH + 2 - dc.GetCharHeight()) / 2;
            dc.SetTextForeground(c.text);
            wxString n = wxString::Format("Total of %s", plural(static_cast<int>(order.size()), "transaction", "transactions"));
            dc.DrawText(n, cols.x[FindColumns::Date] + kCellPad, ty);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString io = "In " + theme::money(r.in) + wxString(kDot) + "Out " + theme::money(r.out);
            theme::drawTextRight(dc, io, cols.x[FindColumns::Memo] + cols.w[FindColumns::Memo] - kCellPad, ty);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(r.net.cents < 0 ? c.negative : r.net.cents > 0 ? c.positive : c.text);
            theme::drawTextRight(dc, r.net.cents > 0 ? theme::moneySigned(r.net) : theme::money(r.net),
                                 cols.x[FindColumns::Amount] + cols.w[FindColumns::Amount] - kCellPad, endY + (kRowH + 2 - dc.GetCharHeight()) / 2);
        }
    }

    FindView* view_;
    AppContext& ctx_;
    std::set<int> sel_;
    int cursor_ = -1, anchor_ = -1, hover_ = -1;
};

// ---------------------------------------------------------------- dialogs

namespace {

// "Housing:Renters Insurance" style labels for every account a transaction can post to.
struct CategoryCatalog {
    wxArrayString labels;
    std::map<wxString, tf::Id> byLabel;  // lower-case label -> id
};

wxString categoryLabelOf(const tf::Ledger& L, tf::Id id) {
    auto a = L.account(id);
    if (!a) return {};
    auto full = theme::u8(a->fullName);
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return "Transfer : " + theme::u8(a->name);
    if (a->type == tf::AccountType::Equity) return full;
    return full.AfterFirst(':');
}

CategoryCatalog catalog(const tf::Ledger& L, tf::Id exclude, bool categoriesOnly) {
    CategoryCatalog c;
    for (auto& a : L.accounts()) {
        if (a.placeholder || a.hidden || a.id == exclude || a.parentId == tf::kNoId || a.kind == tf::AccountKind::Security) continue;
        if (categoriesOnly && a.type != tf::AccountType::Income && a.type != tf::AccountType::Expense) continue;
        auto label = categoryLabelOf(L, a.id);
        c.labels.Add(label);
        c.byLabel[label.Lower()] = a.id;
    }
    return c;
}

class EditHitDialog : public ModalCard {
public:
    EditHitDialog(wxWindow* parent, AppContext& ctx, const tf::Transaction& t, tf::Id account)
        : ModalCard(parent, "Edit transaction", {}, 620), ctx_(ctx), before_(t), account_(account) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        auto* a = L.account(account_);
        simple_ = t.splits.size() == 2 && !invTxn(L, t);
        for (auto& s : t.splits)
            if (s.accountId == account_) amount_ += s.amount;
        SetHeading("Edit transaction", (a ? "In " + theme::u8(a->name) : wxString()) + wxString(kDot) +
                                           (simple_ ? wxString("Ctrl+Z undoes the change") : wxString("Split: amounts and categories change in the register")));
        cat_ = catalog(L, account_, false);
        auto* v = Content();
        auto* grid = new wxFlexGridSizer(2, 6, 12);
        grid->AddGrowableCol(1, 1);
        auto row = [&](const wxString& label, wxWindow* w) {
            grid->Add(B->AddLabel(label), 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(w, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        };
        // labels are created right before their fields so screen readers name the fields
        grid->Add(B->AddLabel("&Date"), 0, wxALIGN_CENTER_VERTICAL);
        date_ = B->AddText(theme::date(t.date), 0, "mm/dd/yyyy");
        date_->SetMinSize(wxSize(120, -1));
        grid->Add(date_, 0, wxALL, FormPanel::kFieldPad);
        DateField::Attach(date_, ctx_);
        grid->Add(B->AddLabel("&Payee"), 0, wxALIGN_CENTER_VERTICAL);
        payee_ = B->AddText(theme::u8(t.payee));
        {
            wxArrayString pl;
            for (auto& p : L.payees()) pl.Add(theme::u8(p));
            payee_->AutoComplete(pl);
        }
        grid->Add(payee_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        grid->Add(B->AddLabel("&Category"), 0, wxALIGN_CENTER_VERTICAL);
        tf::Id other = tf::kNoId;
        for (auto& s : t.splits)
            if (s.accountId != account_) other = s.accountId;
        category_ = B->AddText(simple_ ? categoryLabelOf(L, other) : wxString::Format("Split, %d lines", static_cast<int>(t.splits.size()) - 1));
        category_->AutoComplete(cat_.labels);
        category_->Enable(simple_);
        grid->Add(category_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        grid->Add(B->AddLabel("&Memo"), 0, wxALIGN_CENTER_VERTICAL);
        memo_ = B->AddText(theme::u8(t.memo));
        grid->Add(memo_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        grid->Add(B->AddLabel("&Amount"), 0, wxALIGN_CENTER_VERTICAL);
        auto* arow = new wxBoxSizer(wxHORIZONTAL);
        amount_txt_ = B->AddText(theme::u8(amount_.format()), wxTE_RIGHT, "0.00");
        amount_txt_->SetMinSize(wxSize(120, -1));
        amount_txt_->Enable(simple_);
        arow->Add(amount_txt_, 0, wxALL, FormPanel::kFieldPad);
        auto* hint = B->AddNote(L"Negative = money out of " + (a ? theme::u8(a->name) : wxString("the account")), c.textMuted);
        arow->Add(hint, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        grid->Add(arow, 0, wxEXPAND);
        (void)row;
        v->Add(grid, 0, wxEXPAND);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->Add(err_, 0, wxEXPAND | wxTOP, 6);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, "Save", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = simple_ ? amount_txt_ : payee_;
        Finish();
    }

private:
    static bool invTxn(const tf::Ledger& L, const tf::Transaction& t) {
        auto st = L.db().prepare("SELECT 1 FROM inv_txn WHERE txn_id=?");
        st.bind(1, t.id);
        return st.step();
    }
    void Fail(const wxString& msg, wxWindow* field) {
        err_->SetLabel(msg);
        err_->Show();
        Body()->SetError(field, true);
        Refit();
        field->SetFocus();
    }
    void Submit() {
        for (auto* f : {date_, category_, amount_txt_}) Body()->SetError(f, false);
        auto d = tf::Date::parse(theme::s8(date_->GetValue()));
        if (!d) return Fail("Enter a date like 09/30/2026.", date_);
        tf::Transaction after = before_;
        after.date = *d;
        after.payee = theme::s8(payee_->GetValue().Strip(wxString::both));
        after.memo = theme::s8(memo_->GetValue());
        if (simple_) {
            auto m = tf::Money::parse(theme::s8(amount_txt_->GetValue()));
            if (!m) return Fail("Enter an amount like -14.00 (negative is money out).", amount_txt_);
            auto it = cat_.byLabel.find(category_->GetValue().Strip(wxString::both).Lower());
            if (it == cat_.byLabel.end()) return Fail("Pick a category from the list (start typing its name).", category_);
            for (auto& s : after.splits) {
                if (s.accountId == account_) s.amount = *m;
                else {
                    s.amount = -*m;
                    s.accountId = it->second;
                }
            }
        }
        if (after.date == before_.date && after.payee == before_.payee && after.memo == before_.memo && after.splits.size() == before_.splits.size()) {
            bool same = true;
            for (size_t i = 0; i < after.splits.size(); ++i)
                if (after.splits[i].amount != before_.splits[i].amount || after.splits[i].accountId != before_.splits[i].accountId) same = false;
            if (same) { Cancel(); return; }
        }
        ctx_.run(tf::makeEditTransaction(before_, after));
        if (ctx_.setStatus) ctx_.setStatus(L"Saved the change. Ctrl+Z undoes it.");
        Accept();
    }

    AppContext& ctx_;
    tf::Transaction before_;
    tf::Id account_;
    tf::Money amount_;
    bool simple_ = false;
    CategoryCatalog cat_;
    wxTextCtrl *date_, *payee_, *category_, *memo_, *amount_txt_;
    wxStaticText* err_;
};

// Pick a category: type to filter, arrows to move, Enter to apply.
class PickCategoryDialog : public ModalCard {
public:
    PickCategoryDialog(wxWindow* parent, AppContext& ctx, const wxString& title, const wxString& subtitle)
        : ModalCard(parent, title, subtitle, 520), ctx_(ctx) {
        auto& c = colors();
        auto* B = Body();
        cat_ = catalog(*ctx_.ledger, tf::kNoId, true);
        auto* v = Content();
        v->Add(B->AddLabel("Move them to &category"), 0, wxBOTTOM, 2);
        filter_ = B->AddText({}, 0, L"Type part of a name\x2026");
        v->Add(filter_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        list_ = new wxListBox(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 220), 0, nullptr, wxLB_SINGLE | wxBORDER_SIMPLE);
        list_->SetFont(theme::font(Font::Body));
        list_->SetName("Categories");
        v->Add(list_, 0, wxEXPAND | wxTOP, 6);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->Add(err_, 0, wxEXPAND | wxTOP, 6);
        Fill();
        filter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Fill(); });
        filter_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(list_->GetCount());
            if ((k == WXK_DOWN || k == WXK_UP) && n) {
                int s = list_->GetSelection();
                s = std::clamp(s + (k == WXK_DOWN ? 1 : -1), 0, n - 1);
                list_->SetSelection(s);
                return;
            }
            e.Skip();
        });
        list_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) { Submit(); });
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, "Recategorize", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = filter_;
        Finish();
    }
    tf::Id Chosen() const { return chosen_; }

private:
    void Fill() {
        wxString q = filter_->GetValue().Strip(wxString::both).Lower();
        list_->Freeze();
        list_->Clear();
        ids_.clear();
        std::vector<std::pair<int, size_t>> ranked;
        for (size_t i = 0; i < cat_.labels.size(); ++i) {
            wxString l = cat_.labels[i].Lower();
            wxString leaf = l.AfterLast(':');
            int rank = q.empty() ? 2 : leaf.StartsWith(q) ? 0 : l.StartsWith(q) ? 1 : l.Contains(q) ? 2 : -1;
            if (rank >= 0) ranked.emplace_back(rank, i);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (auto& [r, i] : ranked) {
            list_->Append(cat_.labels[i]);
            ids_.push_back(cat_.byLabel[cat_.labels[i].Lower()]);
        }
        if (!ids_.empty()) list_->SetSelection(0);
        list_->Thaw();
    }
    void Submit() {
        int s = list_->GetSelection();
        if (s < 0 || s >= static_cast<int>(ids_.size())) {
            err_->SetLabel("No category matches. Type part of its name.");
            err_->Show();
            Refit();
            return;
        }
        chosen_ = ids_[s];
        Accept();
    }
    AppContext& ctx_;
    CategoryCatalog cat_;
    wxTextCtrl* filter_;
    wxListBox* list_;
    wxStaticText* err_;
    std::vector<tf::Id> ids_;
    tf::Id chosen_ = tf::kNoId;
};

class NameSearchDialog : public ModalCard {
public:
    NameSearchDialog(wxWindow* parent, AppContext& ctx, const wxString& title, const wxString& subtitle, const wxString& name, tf::Id except,
                     const wxString& okLabel)
        : ModalCard(parent, title, subtitle, 500), ctx_(ctx), except_(except) {
        auto& c = colors();
        auto* B = Body();
        auto* v = Content();
        v->Add(B->AddLabel("&Name"), 0, wxBOTTOM, 2);
        name_ = B->AddText(name, 0, "e.g. Insurance 2026");
        v->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        auto* note = B->AddNote(L"It appears under Saved searches in the sidebar and in the Find menu, and re-runs on your current data each time you open it.",
                                c.textMuted);
        note->Wrap(500 - 56);
        v->Add(note, 0, wxTOP, 4);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->Add(err_, 0, wxEXPAND | wxTOP, 6);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, okLabel, ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = name_;
        Finish();
    }
    std::string Name() const { return theme::s8(name_->GetValue().Strip(wxString::both)); }

private:
    void Submit() {
        auto problem = tf::validateSearchName(*ctx_.ledger, Name(), except_);
        if (!problem.empty()) {
            err_->SetLabel(theme::u8(problem));
            err_->Show();
            Body()->SetError(name_, true);
            Refit();
            name_->SetFocus();
            return;
        }
        Accept();
    }
    AppContext& ctx_;
    tf::Id except_;
    wxTextCtrl* name_;
    wxStaticText* err_;
};

}  // namespace

namespace findui {

bool RenameSearch(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto s = tf::savedSearch(*ctx.ledger, id);
    if (!s) return false;
    NameSearchDialog dlg(parent, ctx, "Rename saved search", wxString::Format(L"\x201C%s\x201D", theme::u8(s->name)), theme::u8(s->name), id, "Rename");
    if (dlg.RunModal() != wxID_OK) return false;
    auto after = *s;
    after.name = dlg.Name();
    if (after.name == s->name) return false;
    ctx.run(tf::makeUpdateSearch(*s, after));
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Renamed to \x201C%s\x201D. Ctrl+Z undoes it.", theme::u8(after.name)));
    return true;
}

void DeleteSearch(AppContext& ctx, tf::Id id) {
    auto s = tf::savedSearch(*ctx.ledger, id);
    if (!s) return;
    if (!ConfirmDelete(nullptr, wxString(L"the saved search \x201C") + theme::u8(s->name) + L"\x201D")) return;
    ctx.run(tf::makeDeleteSearch(*s));
    if (ctx.setStatus) ctx.setStatus(wxString::Format(L"Deleted the saved search \x201C%s\x201D. Ctrl+Z restores it.", theme::u8(s->name)));
}

}  // namespace findui

// ---------------------------------------------------------------- view

FindView::FindView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    band_ = new FindBand(this);
    s->Add(band_, 0, wxEXPAND);
    card_ = new FindCard(this);
    s->Add(card_, 0, wxEXPAND);
    BuildCard();
    bar_ = new FindResultsBar(this, this);
    s->Add(bar_, 0, wxEXPAND | wxTOP, 4);
    head_ = new FindColumnHeader(this, this);
    s->Add(head_, 0, wxEXPAND);
    grid_ = new FindGrid(this, this, ctx);
    s->Add(grid_, 1, wxEXPAND);
    SetSizer(s);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        cols_.layout(e.GetSize().x);
        e.Skip();
        CallAfter([this] {
            cols_.layout(GetClientSize().x);
            head_->Refresh();
            grid_->Refresh();
            card_->Refresh();
        });
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        // Ctrl+F here goes to the words box (the per-register Ctrl+F stays in registers)
        if (e.ControlDown() && !e.AltDown() && (e.GetKeyCode() == 'F')) {
            ApplyState("focus");
            return;
        }
        if (e.GetKeyCode() == WXK_ESCAPE && wxWindow::FindFocus() == text_ && !text_->IsEmpty()) {
            text_->Clear();
            return;
        }
        // Enter in a criteria box goes to the results
        if ((e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) && !e.HasAnyModifiers()) {
            wxWindow* f = wxWindow::FindFocus();
            if (f && f != grid_ && (f == text_ || f == amtA_ || f == amtB_ || f == from_ || f == to_)) {
                ReadCriteria();
                grid_->SetFocus();
                if (!result_.hits.empty()) grid_->SelectRow(0);
                return;
            }
        }
        e.Skip();
    });
}

void FindView::BuildCard() {
    auto& c = colors();
    form_ = new FormPanel(card_);
    auto* cs = new wxBoxSizer(wxVERTICAL);
    cs->Add(form_, 0, wxEXPAND | wxLEFT | wxRIGHT, kMargin + 4);
    card_->SetSizer(cs);
    auto* F = form_;
    auto* outer = new wxBoxSizer(wxVERTICAL);
    auto* grid = new wxFlexGridSizer(4, 2, 0);
    grid->AddGrowableCol(1, 1);
    auto label = [&](const wxString& t) {
        auto* l = F->AddLabel(t, true);
        l->SetMinSize(wxSize(kLabelW, -1));
        return l;
    };
    auto label2 = [&](const wxString& t) {
        auto* l = F->AddLabel(t, true);
        l->SetMinSize(wxSize(62, -1));
        return l;
    };

    // row 1: words + where to look
    grid->Add(label("&Search"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 18);
    text_ = F->AddText({}, 0, L"Words in the payee, memo, category or number");
    text_->SetMinSize(wxSize(420, -1));
    grid->Add(text_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
    grid->Add(label2("&Look in"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 14);
    lookIn_ = new FindToggleChips(F, "Look in", {"Payee", "Memo", "Category", "Num"}, FindToggleChips::Multi);
    grid->Add(lookIn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 18);

    // row 2: amount + date
    grid->Add(label("&Amount"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 18);
    {
        auto* r = new wxBoxSizer(wxHORIZONTAL);
        amtOp_ = new PickerBox(F, "Amount comparison");
        std::vector<wxString> ops;
        for (int i = 0; i <= static_cast<int>(tf::AmountOp::Less); ++i) ops.push_back(tf::amountOpLabel(static_cast<tf::AmountOp>(i)));
        amtOp_->SetItems(ops, 0);
        amtOp_->SetMinSize(wxSize(124, 36));
        r->Add(amtOp_, 0, wxALIGN_CENTER_VERTICAL | wxTOP | wxBOTTOM | wxRIGHT, 4);
        amtA_ = F->AddText({}, wxTE_RIGHT, "0.00");
        amtA_->SetName("Amount");
        amtA_->SetMinSize(wxSize(76, -1));
        r->Add(amtA_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        amtAnd_ = F->AddLabel("and", true);
        r->Add(amtAnd_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 6);
        amtB_ = F->AddText({}, wxTE_RIGHT, "0.00");
        amtB_->SetName("Amount up to");
        amtB_->SetMinSize(wxSize(76, -1));
        r->Add(amtB_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        amtSign_ = new FindToggleChips(F, "Compare", {"Any sign", "Signed"}, FindToggleChips::Radio);
        r->Add(amtSign_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        grid->Add(r, 1, wxEXPAND);
    }
    grid->Add(label2("&Date"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 14);
    {
        auto* r = new wxBoxSizer(wxHORIZONTAL);
        datePreset_ = new PickerBox(F, "Date range");
        std::vector<wxString> ps;
        for (int i = 0; i <= static_cast<int>(tf::DatePreset::Custom); ++i) ps.push_back(tf::datePresetLabel(static_cast<tf::DatePreset>(i)));
        datePreset_->SetItems(ps, 0);
        datePreset_->SetMinSize(wxSize(128, 36));
        r->Add(datePreset_, 0, wxALIGN_CENTER_VERTICAL | wxTOP | wxBOTTOM, 4);
        auto* fromL = F->AddLabel("from", true);  // also names the box for screen readers
        r->Add(fromL, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 6);
        from_ = F->AddText({}, 0, "From");
        from_->SetName("From date");
        from_->SetMinSize(wxSize(92, -1));
        r->Add(from_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        auto* toL = F->AddLabel("to", true);
        r->Add(toL, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 6);
        to_ = F->AddText({}, 0, "To");
        to_->SetName("To date");
        to_->SetMinSize(wxSize(92, -1));
        r->Add(to_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        grid->Add(r, 0, wxEXPAND | wxRIGHT, 18);
        DateField::Attach(from_, ctx_);
        DateField::Attach(to_, ctx_);
    }

    // row 3: accounts + status
    grid->Add(label("Acc&ounts"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 18);
    accounts_ = new FindToggleChips(F, "Accounts", {"All accounts"}, FindToggleChips::Multi);
    grid->Add(accounts_, 0, wxALIGN_CENTER_VERTICAL | wxTOP | wxBOTTOM, 4);
    grid->Add(label2("Stat&us"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 14);
    status_ = new FindToggleChips(F, "Status", {"Uncleared", "Cleared", "Reconciled"}, FindToggleChips::Multi);
    grid->Add(status_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 18);

    // row 4: categories + kind
    grid->Add(label("&Categories"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 18);
    {
        auto* r = new wxBoxSizer(wxHORIZONTAL);
        cats_ = new FindCategoryTokens(F, ctx_);
        r->Add(cats_, 1, wxALIGN_CENTER_VERTICAL | wxTOP | wxBOTTOM | wxRIGHT, 4);
        subcats_ = new wxCheckBox(F, wxID_ANY, "Include su&bcategories");
        subcats_->SetValue(true);
        subcats_->SetBackgroundColour(c.surface);
        subcats_->SetFont(theme::font(Font::Body));
        r->Add(subcats_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        grid->Add(r, 1, wxEXPAND);
    }
    grid->Add(label2("T&ype"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 14);
    // the last two chips are the attachment criterion (one or the other): a receipt is attached / missing
    kind_ = new FindToggleChips(F, "Type and attachments", {"Transfer", "Split", "Investment", "Attached", "Not attached"}, FindToggleChips::Multi);
    grid->Add(kind_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 18);
    outer->AddSpacer(8);
    outer->Add(grid, 0, wxEXPAND);
    outer->AddSpacer(10);

    // footer: match all/any, refine note, actions
    auto* foot = new wxBoxSizer(wxHORIZONTAL);
    auto* ml = F->AddLabel("&Match", true);
    ml->SetMinSize(wxSize(kLabelW, -1));
    foot->Add(ml, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 18);
    match_ = new FindToggleChips(F, "Match", {"All criteria", "Any criterion"}, FindToggleChips::Radio);
    foot->Add(match_, 0, wxALIGN_CENTER_VERTICAL);
    refineNote_ = F->AddNote({}, c.textMuted);
    refineNote_->SetFont(theme::font(Font::Body));
    foot->Add(refineNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 16);
    fold_ = new FlatButton(F, "Hide criteria", ButtonStyle::Ghost);
    fold_->SetAccessibleName("Hide criteria (show only the results)");
    fold_->onClick = [this] { SetCompact(true); };
    foot->Add(fold_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    clear_ = new FlatButton(F, "Clear", ButtonStyle::Secondary);
    clear_->onClick = [this] {
        if (searchId_ != tf::kNoId && spec_.stages.size() == 1 && spec_ == savedSpec_) { NewSearch(); return; }
        spec_.current() = tf::FindCriteria{};
        WriteCriteria();
        Rerun();
        text_->SetFocus();
    };
    foot->Add(clear_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    undoRefine_ = new FlatButton(F, "Back to previous", ButtonStyle::Secondary);
    undoRefine_->SetAccessibleName("Back to the search before Refine");
    undoRefine_->onClick = [this] { UndoRefine(); };
    foot->Add(undoRefine_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    refine_ = new FlatButton(F, L"Refine\x2026", ButtonStyle::Secondary);
    refine_->SetAccessibleName("Refine: narrow these results with new criteria");
    refine_->onClick = [this] { Refine(); };
    foot->Add(refine_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    saveAs_ = new FlatButton(F, L"Save as new\x2026", ButtonStyle::Secondary);
    saveAs_->onClick = [this] { SaveSearchAs(); };
    foot->Add(saveAs_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    save_ = new FlatButton(F, L"Save search\x2026", ButtonStyle::Primary);
    save_->SetAccessibleName("Save search (Ctrl+Shift+S)");
    save_->onClick = [this] { SaveSearch(); };
    foot->Add(save_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
    foot->AddSpacer(10);
    outer->Add(foot, 0, wxEXPAND | wxBOTTOM, 10);
    F->SetSizer(outer);
    F->paintOver = [this](wxDC& dc) {
        // hairline above the footer
        auto& c = colors();
        int y = match_->GetPosition().y - 6;
        dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.2)));
        dc.DrawLine(0, y, form_->GetClientSize().x, y);
    };

    // compact (folded) summary line: an "Edit criteria" button on the card
    auto* editBtn = new FlatButton(card_, "Edit criteria", ButtonStyle::Ghost);
    editBtn->SetAccessibleName("Edit criteria (Ctrl+Shift+F)");
    editBtn->onClick = [this] { SetCompact(false); text_->SetFocus(); };
    editBtn->Hide();
    editBtn->SetName("edit_criteria");
    auto* er = new wxBoxSizer(wxHORIZONTAL);
    er->AddStretchSpacer(1);
    er->Add(editBtn, 0, wxTOP | wxBOTTOM, 7);
    er->AddSpacer(kMargin + 10);
    cs->Add(er, 0, wxEXPAND);

    // ---- wiring: every change re-runs at once ----
    auto changed = [this] { if (!suppress_) ReadCriteria(); };
    text_->Bind(wxEVT_TEXT, [changed](wxCommandEvent& e) { changed(); e.Skip(); });
    lookIn_->onToggle = [changed](int) { changed(); };
    amtOp_->onChange = [this, changed](int) {
        SyncAmountUi();
        changed();
    };
    // a comparison picked by its letter (B for Between) moves on to the first amount
    amtOp_->onTypedPick = [this](int i) {
        if (static_cast<tf::AmountOp>(i) == tf::AmountOp::Any || !amtA_->IsShown()) return;
        amtA_->SetFocus();
        amtA_->SelectAll();
    };
    amtA_->Bind(wxEVT_TEXT, [changed](wxCommandEvent& e) { changed(); e.Skip(); });
    amtB_->Bind(wxEVT_TEXT, [changed](wxCommandEvent& e) { changed(); e.Skip(); });
    amtA_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
        // "10..200" typed in the first box: spread it over the operator and both boxes
        auto p = tf::parseAmountInput(theme::s8(amtA_->GetValue()));
        if (p && (p->op == tf::AmountOp::Between || p->op == tf::AmountOp::Greater || p->op == tf::AmountOp::Less) &&
            !amtA_->GetValue().Strip(wxString::both).IsNumber()) {
            CallAfter([this] { WriteCriteria(); });
        }
        e.Skip();
    });
    amtSign_->onToggle = [changed](int) { changed(); };
    datePreset_->onChange = [this, changed](int) {
        SyncDateUi(true);
        changed();
    };
    auto dateTyped = [this, changed](wxCommandEvent& e) {
        if (!suppress_ && datePreset_->Selection() != static_cast<int>(tf::DatePreset::Custom)) {
            datePreset_->SetSelection(static_cast<int>(tf::DatePreset::Custom));
        }
        changed();
        e.Skip();
    };
    from_->Bind(wxEVT_TEXT, dateTyped);
    to_->Bind(wxEVT_TEXT, dateTyped);
    accounts_->onToggle = [this, changed](int i) {
        if (i == 0) {
            for (int k = 1; k < accounts_->Count(); ++k) accounts_->SetOn(k, false);
            accounts_->SetOn(0, true);
        } else {
            bool any = false;
            for (int k = 1; k < accounts_->Count(); ++k) any |= accounts_->IsOn(k);
            accounts_->SetOn(0, !any);
        }
        changed();
    };
    status_->onToggle = [changed](int) { changed(); };
    kind_->onToggle = [this, changed](int i) {
        if (i == 3 && kind_->IsOn(3)) kind_->SetOn(4, false);
        if (i == 4 && kind_->IsOn(4)) kind_->SetOn(3, false);
        changed();
    };
    match_->onToggle = [changed](int) { changed(); };
    cats_->onChange = [changed] { changed(); };
    subcats_->Bind(wxEVT_CHECKBOX, [changed](wxCommandEvent&) { changed(); });
    WriteCriteria();
}

tf::Date FindView::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

bool FindView::BuildExportDoc(tf::TableDoc& out) const {
    out = tf::docFromFind(*ctx_.ledger, result_, theme::s8(Describe(spec_.current())));
    if (searchId_ != tf::kNoId && !savedName_.empty()) {
        out.title = theme::s8(savedName_);
        out.fileStem = tf::safeFileStem(out.title);
    }
    return true;
}

wxString FindView::Title() const { return searchId_ != tf::kNoId ? savedName_ : wxString("Find"); }

wxString FindView::AccountLabel(tf::Id id) const {
    auto a = ctx_.ledger->account(id);
    if (!a) return {};
    if (tf::isSecurityAccount(*a)) {
        if (auto p = ctx_.ledger->account(a->parentId)) return theme::u8(p->name) + wxString(L" \x203A ") + theme::u8(a->name);
    }
    return theme::u8(a->name);
}

wxString FindView::CategoryLabel(tf::Id id) const { return categoryLabelOf(*ctx_.ledger, id); }

wxColour FindView::AccountColour(tf::Id id) const {
    // the account's place in the Accounts row (a holding takes its investment account's colour)
    auto a = ctx_.ledger->account(id);
    if (a && tf::isSecurityAccount(*a)) id = a->parentId;
    for (size_t i = 0; i < accountIds_.size(); ++i)
        if (accountIds_[i] == id) return colors().chart[i % 8];
    return colors().textFaint;
}

wxString FindView::Describe(const tf::FindCriteria& c) const {
    std::vector<wxString> parts;
    if (c.textActive()) {
        wxString where;
        if (!(c.inPayee && c.inMemo && c.inCategory && c.inNum)) {
            std::vector<wxString> w;
            if (c.inPayee) w.push_back("payee");
            if (c.inMemo) w.push_back("memo");
            if (c.inCategory) w.push_back("category");
            if (c.inNum) w.push_back("num");
            for (size_t i = 0; i < w.size(); ++i) where += (i ? (i + 1 == w.size() ? " or " : ", ") : " in ") + w[i];
        }
        parts.push_back(wxString(L"\x201C") + theme::u8(c.text) + wxString(L"\x201D") + where);
    }
    if (c.amountActive()) {
        wxString s;
        switch (c.amountOp) {
            case tf::AmountOp::Equal: s = theme::money(c.amountA); break;
            case tf::AmountOp::Between: s = theme::money(std::min(c.amountA, c.amountB)) + wxString(kDash) + theme::money(std::max(c.amountA, c.amountB)); break;
            case tf::AmountOp::Greater: s = "over " + theme::money(c.amountA); break;
            case tf::AmountOp::Less: s = "under " + theme::money(c.amountA); break;
            default: break;
        }
        parts.push_back(s + (c.amountSigned ? " (signed)" : ""));
    }
    if (c.dateActive()) {
        auto [f, t] = tf::resolveDates(c, Today());
        if (c.datePreset == tf::DatePreset::Custom)
            parts.push_back((f.ymd > 0 ? theme::date(f) : wxString("any")) + wxString(kDash) + (t.ymd < 99991231 ? theme::date(t) : wxString("any")));
        else
            parts.push_back(theme::u8(tf::datePresetLabel(c.datePreset)));
    }
    if (!c.accounts.empty()) {
        wxString s;
        for (size_t i = 0; i < c.accounts.size(); ++i) s += (i ? (i + 1 == c.accounts.size() ? " or " : ", ") : "") + AccountLabel(c.accounts[i]);
        parts.push_back(s);
    } else {
        parts.push_back("all accounts");
    }
    if (!c.categories.empty()) {
        wxString s;
        for (size_t i = 0; i < c.categories.size(); ++i) {
            auto a = ctx_.ledger->account(c.categories[i]);
            s += (i ? ", " : "") + (a ? theme::u8(a->name) : wxString("?"));
        }
        parts.push_back(s);
    }
    if (c.statusActive()) {
        std::vector<wxString> w;
        if (c.uncleared) w.push_back("uncleared");
        if (c.cleared) w.push_back("cleared");
        if (c.reconciled) w.push_back("reconciled");
        wxString s;
        for (size_t i = 0; i < w.size(); ++i) s += (i ? " or " : "") + w[i];
        parts.push_back(s);
    }
    if (c.kindActive()) {
        std::vector<wxString> w;
        if (c.kindTransfer) w.push_back("transfers");
        if (c.kindSplit) w.push_back("splits");
        if (c.kindInvestment) w.push_back("investments");
        wxString s;
        for (size_t i = 0; i < w.size(); ++i) s += (i ? " or " : "") + w[i];
        parts.push_back(s);
    }
    if (c.attachActive()) parts.push_back(c.attachments == 1 ? wxString("with attachments") : wxString("no attachment"));
    wxString out;
    wxString sep = c.matchAny ? wxString(" OR ") : wxString(kDot);
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? sep : wxString()) + parts[i];
    return out;
}

void FindView::Reload() {
    auto& L = *ctx_.ledger;
    // account chips: the accounts a register shows (the sidebar's list)
    std::vector<wxString> names{"All accounts"};
    accountIds_.clear();
    for (auto& a : L.accounts()) {
        if (a.hidden || a.placeholder || a.parentId == tf::kNoId) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        if (tf::isSecurityAccount(a)) continue;
        if (a.kind == tf::AccountKind::Generic && L.splitCount(a.id) == 0 && !L.children(a.id).empty()) continue;
        accountIds_.push_back(a.id);
        names.push_back(theme::u8(a.name));
    }
    bool sameAccounts = accounts_->Count() == static_cast<int>(names.size());
    if (!sameAccounts) accounts_->SetItems(names);
    // category choices (expense and income, parents included: a parent includes its subcategories)
    std::vector<std::pair<tf::Id, std::pair<wxString, wxString>>> choices;
    for (auto& a : L.accounts()) {
        if (a.parentId == tf::kNoId || a.hidden) continue;
        if (a.type != tf::AccountType::Expense && a.type != tf::AccountType::Income) continue;
        wxString path = theme::u8(a.fullName).AfterFirst(':');
        wxString parent = path.Contains(":") ? path.BeforeLast(':') : wxString();
        parent.Replace(":", wxString(L" \x203A "));
        choices.push_back({a.id, {parent, theme::u8(a.name)}});
    }
    cats_->SetChoices(std::move(choices));
    // drop ids that no longer exist (an undone account, a deleted category)
    for (auto& st : spec_.stages) {
        auto keep = [&](std::vector<tf::Id>& v) { v.erase(std::remove_if(v.begin(), v.end(), [&](tf::Id id) { return !L.account(id); }), v.end()); };
        keep(st.accounts);
        keep(st.categories);
    }
    // the open saved search may have been renamed, deleted (or restored) underneath
    if (searchId_ != tf::kNoId) {
        if (auto s = tf::savedSearch(L, searchId_)) {
            savedName_ = theme::u8(s->name);
            savedSpec_ = s->spec;
        } else {
            searchId_ = tf::kNoId;
            savedName_.clear();
        }
    }
    index_.build(L);
    WriteCriteria();
    Rerun();
    Layout();
}

void FindView::Navigate(const NavRequest& req) {
    if (req.searchId != tf::kNoId && req.searchId != searchId_) {
        if (!ConfirmLeave()) return;  // keeps the edited search open
        LoadSaved(req.searchId);
    }
}

bool FindView::ConfirmLeave() {
    if (!Edited()) return true;
    if (ctx_.screenshotMode) return true;
    wxMessageDialog dlg(wxGetTopLevelParent(this),
                        wxString::Format(L"Save the changes to the saved search \x201C%s\x201D?", savedName_),
                        "Find", wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_QUESTION);
    dlg.SetExtendedMessage("Discard keeps the saved search as it was.");
    dlg.SetYesNoCancelLabels("&Save changes", "&Discard", "Cancel");
    int r = dlg.ShowModal();
    if (r == wxID_CANCEL) return false;
    if (r == wxID_YES) {
        SaveSearch();
    } else {
        spec_ = savedSpec_;
        WriteCriteria();
        Rerun();
        if (ctx_.setStatus) ctx_.setStatus(wxString::Format(L"Discarded the changes to \x201C%s\x201D.", savedName_));
    }
    return true;
}

void FindView::LoadSaved(tf::Id id) {
    auto s = tf::savedSearch(*ctx_.ledger, id);
    if (!s) return;
    searchId_ = id;
    savedName_ = theme::u8(s->name);
    savedSpec_ = s->spec;
    spec_ = s->spec;
    if (!index_.fresh(*ctx_.ledger)) index_.build(*ctx_.ledger);
    WriteCriteria();
    Rerun();
    grid_->ScrollTop();
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"\x201C%s\x201D: %s on today\x2019s data.", savedName_, plural(static_cast<int>(result_.hits.size()), "match", "matches")));
}

void FindView::NewSearch() {
    searchId_ = tf::kNoId;
    savedName_.clear();
    spec_ = tf::FindSpec{};
    WriteCriteria();
    Rerun();
    SetCompact(false);
    ctx_.navigate(NavRequest{ViewId::Find});
    text_->SetFocus();
}

bool FindView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "focus") {
        SetCompact(false);
        text_->SetFocus();
        text_->SelectAll();
        return true;
    }
    if (state == "new") {
        NewSearch();
        return true;
    }
    if (state == "builder" || state == "results") {
        // the reference search: "insurance", 10.00 to 200.00, 2026 to date, all accounts
        searchId_ = tf::kNoId;
        spec_ = tf::FindSpec{};
        auto& c = spec_.current();
        c.text = "insurance";
        c.amountOp = tf::AmountOp::Between;
        c.amountA = tf::Money(1000);
        c.amountB = tf::Money(20000);
        c.datePreset = tf::DatePreset::YearToDate;
        WriteCriteria();
        Rerun();
        if (state == "results") {
            SetCompact(true);
            grid_->SetFocus();
            grid_->SelectRow(0);
        } else {
            grid_->SetFocus();
        }
        return true;
    }
    if (state == "saved") {
        grid_->SetFocus();
        grid_->SelectRow(0);
        return true;
    }
    if (state == "attached" || state == "not_attached") {
        // from the Attachments list: transactions with / without a receipt
        searchId_ = tf::kNoId;
        spec_ = tf::FindSpec{};
        spec_.current().attachments = state == "attached" ? 1 : 2;
        SetCompact(false);
        WriteCriteria();
        Rerun();
        grid_->SetFocus();
        return true;
    }
    return false;
}

tf::Id FindView::SelectedTransaction() const {
    auto sel = Selection();
    return sel.empty() ? tf::kNoId : result_.hits[sel.front()].txnId;
}

void FindView::SetCompact(bool compact) {
    compact_ = compact;
    form_->Show(!compact);
    wxWindow* edit = card_->FindWindow("edit_criteria");
    if (edit) edit->Show(compact);
    UpdateChrome();
    Layout();
    card_->Refresh();
}

void FindView::WriteCriteria() {
    suppress_ = true;
    const auto& c = spec_.current();
    text_->ChangeValue(theme::u8(c.text));
    lookIn_->SetOn(0, c.inPayee);
    lookIn_->SetOn(1, c.inMemo);
    lookIn_->SetOn(2, c.inCategory);
    lookIn_->SetOn(3, c.inNum);
    amtOp_->SetSelection(static_cast<int>(c.amountOp));
    amtA_->ChangeValue(c.amountActive() ? theme::money(c.amountA) : wxString());
    amtB_->ChangeValue(c.amountOp == tf::AmountOp::Between ? theme::money(c.amountB) : wxString());
    amtSign_->SetOn(c.amountSigned ? 1 : 0, true);
    datePreset_->SetSelection(static_cast<int>(c.datePreset));
    if (c.datePreset == tf::DatePreset::Custom) {
        from_->ChangeValue(c.from.valid() ? theme::date(c.from) : wxString());
        to_->ChangeValue(c.to.valid() ? theme::date(c.to) : wxString());
    } else {
        SyncDateUi(true);
    }
    for (int k = 0; k < accounts_->Count(); ++k) accounts_->SetOn(k, false);
    bool any = false;
    for (size_t i = 0; i < accountIds_.size(); ++i)
        if (std::find(c.accounts.begin(), c.accounts.end(), accountIds_[i]) != c.accounts.end()) {
            accounts_->SetOn(static_cast<int>(i) + 1, true);
            any = true;
        }
    accounts_->SetOn(0, !any);
    cats_->SetSelected(c.categories);
    subcats_->SetValue(c.includeSubcategories);
    status_->SetOn(0, c.uncleared);
    status_->SetOn(1, c.cleared);
    status_->SetOn(2, c.reconciled);
    kind_->SetOn(0, c.kindTransfer);
    kind_->SetOn(1, c.kindSplit);
    kind_->SetOn(2, c.kindInvestment);
    kind_->SetOn(3, c.attachments == 1);
    kind_->SetOn(4, c.attachments == 2);
    match_->SetOn(c.matchAny ? 1 : 0, true);
    SyncAmountUi();
    suppress_ = false;
}

void FindView::SyncAmountUi() {
    auto op = static_cast<tf::AmountOp>(amtOp_->Selection());
    bool between = op == tf::AmountOp::Between;
    if (amtB_->IsShown() != between || amtAnd_->IsShown() != between) {
        amtB_->Show(between);
        amtAnd_->Show(between);
        form_->Layout();
        form_->Refresh();
    }
}

void FindView::SyncDateUi(bool fillDates) {
    auto preset = static_cast<tf::DatePreset>(datePreset_->Selection());
    if (!fillDates || preset == tf::DatePreset::Custom) return;
    bool old = suppress_;
    suppress_ = true;
    if (preset == tf::DatePreset::Any) {
        from_->ChangeValue("");
        to_->ChangeValue("");
    } else {
        tf::FindCriteria c;
        c.datePreset = preset;
        auto [f, t] = tf::resolveDates(c, Today());
        from_->ChangeValue(theme::date(f));
        to_->ChangeValue(theme::date(t));
    }
    suppress_ = old;
}

void FindView::ReadCriteria() {
    auto& c = spec_.current();
    c.text = theme::s8(text_->GetValue());
    c.inPayee = lookIn_->IsOn(0);
    c.inMemo = lookIn_->IsOn(1);
    c.inCategory = lookIn_->IsOn(2);
    c.inNum = lookIn_->IsOn(3);
    // amount: the operator picker, or what was typed ("10..200", ">100" set the operator)
    auto op = static_cast<tf::AmountOp>(amtOp_->Selection());
    wxString aText = amtA_->GetValue().Strip(wxString::both), bText = amtB_->GetValue().Strip(wxString::both);
    auto pa = tf::parseAmountInput(theme::s8(aText));
    auto pb = tf::Money::parse(theme::s8(bText));
    form_->SetError(amtA_, !aText.empty() && !pa);
    form_->SetError(amtB_, op == tf::AmountOp::Between && !bText.empty() && !pb);
    c.amountOp = tf::AmountOp::Any;
    c.amountA = c.amountB = tf::Money();
    if (pa && pa->op != tf::AmountOp::Any) {
        if (pa->op != tf::AmountOp::Equal) {
            c.amountOp = pa->op;
            c.amountA = pa->a;
            c.amountB = pa->b;
        } else {
            c.amountOp = op == tf::AmountOp::Any ? tf::AmountOp::Equal : op;
            c.amountA = pa->a;
            if (c.amountOp == tf::AmountOp::Between) {
                if (pb) c.amountB = *pb;
                else { c.amountOp = tf::AmountOp::Greater; c.amountA = pa->a - tf::Money(1); }  // "at least"
            }
        }
    } else if (aText.empty() && op == tf::AmountOp::Between && pb) {
        c.amountOp = tf::AmountOp::Less;
        c.amountA = *pb + tf::Money(1);  // "at most"
    }
    if (c.amountOp != op && !aText.empty() && pa && pa->op != tf::AmountOp::Equal) {
        // typed syntax wins: show it in the picker (without re-entering here)
        amtOp_->SetSelection(static_cast<int>(c.amountOp));
    } else if (op == tf::AmountOp::Any && c.amountOp == tf::AmountOp::Equal) {
        amtOp_->SetSelection(static_cast<int>(tf::AmountOp::Equal));
    }
    SyncAmountUi();
    c.amountSigned = amtSign_->RadioSel() == 1;
    // dates
    c.datePreset = static_cast<tf::DatePreset>(datePreset_->Selection());
    c.from = c.to = tf::Date();
    form_->SetError(from_, false);
    form_->SetError(to_, false);
    if (c.datePreset == tf::DatePreset::Custom) {
        wxString f = from_->GetValue().Strip(wxString::both), t = to_->GetValue().Strip(wxString::both);
        if (auto d = tf::Date::parse(theme::s8(f))) c.from = *d;
        else form_->SetError(from_, !f.empty());
        if (auto d = tf::Date::parse(theme::s8(t))) c.to = *d;
        else form_->SetError(to_, !t.empty());
        if (!c.from.valid() && !c.to.valid()) c.datePreset = tf::DatePreset::Any;
    }
    c.accounts.clear();
    for (size_t i = 0; i < accountIds_.size(); ++i)
        if (accounts_->IsOn(static_cast<int>(i) + 1)) c.accounts.push_back(accountIds_[i]);
    c.categories = cats_->Selected();
    c.includeSubcategories = subcats_->GetValue();
    c.uncleared = status_->IsOn(0);
    c.cleared = status_->IsOn(1);
    c.reconciled = status_->IsOn(2);
    c.kindTransfer = kind_->IsOn(0);
    c.kindSplit = kind_->IsOn(1);
    c.kindInvestment = kind_->IsOn(2);
    c.attachments = kind_->IsOn(3) ? 1 : kind_->IsOn(4) ? 2 : 0;
    c.matchAny = match_->RadioSel() == 1;
    // a custom date keeps its preset Custom even when cleared mid-typing
    if (datePreset_->Selection() == static_cast<int>(tf::DatePreset::Custom) && c.datePreset == tf::DatePreset::Any) {
        // nothing typed yet: no date filter, but the picker stays on Custom
    }
    Rerun();
}

void FindView::Rerun() {
    // words to mark in the results, per field (payee, memo, category, num)
    for (auto& v : markWords_) v.clear();
    for (auto& st : spec_.stages) {
        wxString cur;
        bool quoted = false;
        std::vector<wxString> words;
        auto flush = [&] {
            wxString t = cur.Strip(wxString::both).Lower();
            if (!t.empty()) words.push_back(t);
            cur.clear();
        };
        for (wxUniChar ch : theme::u8(st.text)) {
            if (ch == '"') { flush(); quoted = !quoted; }
            else if (!quoted && (ch == ' ' || ch == '\t')) flush();
            else cur += ch;
        }
        flush();
        bool in[4] = {st.inPayee, st.inMemo, st.inCategory, st.inNum};
        for (int f = 0; f < 4; ++f)
            if (in[f]) markWords_[f].insert(markWords_[f].end(), words.begin(), words.end());
    }
    auto keepSel = grid_ ? grid_->SelectedKeys() : std::set<std::pair<tf::Id, tf::Id>>{};
    auto keepCur = grid_ ? grid_->CursorKey() : std::pair<tf::Id, tf::Id>{};
    if (!index_.fresh(*ctx_.ledger)) index_.build(*ctx_.ledger);
    result_ = index_.run(spec_, Today());
    ApplySort();
    if (grid_) grid_->Reset(keepSel, keepCur);
    UpdateChrome();
}

void FindView::ApplySort() {
    order_.resize(result_.hits.size());
    for (size_t i = 0; i < order_.size(); ++i) order_[i] = static_cast<int>(i);
    auto& h = result_.hits;
    auto key = [&](const tf::FindHit& x) -> wxString {
        switch (sortCol_) {
            case FindColumns::Account: return AccountLabel(x.accountId).Lower();
            case FindColumns::Payee: return theme::u8(x.payee).Lower();
            case FindColumns::Category: return x.categoryId ? CategoryLabel(x.categoryId).Lower() : wxString("~split");
            case FindColumns::Memo: return theme::u8(x.memo).Lower();
            default: return {};
        }
    };
    std::vector<wxString> keys;
    if (sortCol_ == FindColumns::Account || sortCol_ == FindColumns::Payee || sortCol_ == FindColumns::Category || sortCol_ == FindColumns::Memo) {
        keys.reserve(h.size());
        for (auto& x : h) keys.push_back(key(x));
    }
    auto numOf = [](const std::string& s) -> long long {
        if (s.empty()) return -1;
        try { return std::stoll(s); } catch (...) { return -1; }
    };
    std::stable_sort(order_.begin(), order_.end(), [&](int a, int b) {
        const auto& x = h[a];
        const auto& y = h[b];
        int cmp = 0;
        switch (sortCol_) {
            case FindColumns::Date: cmp = x.date < y.date ? -1 : x.date > y.date ? 1 : (x.txnId < y.txnId ? -1 : x.txnId > y.txnId ? 1 : 0); break;
            case FindColumns::Num: {
                auto nx = numOf(x.num), ny = numOf(y.num);
                cmp = nx < ny ? -1 : nx > ny ? 1 : 0;
                break;
            }
            case FindColumns::Amount: cmp = x.amount < y.amount ? -1 : x.amount > y.amount ? 1 : 0; break;
            case FindColumns::Status: cmp = static_cast<char>(x.state) - static_cast<char>(y.state); break;
            default: cmp = keys[a].compare(keys[b]); break;
        }
        if (cmp == 0) return x.date > y.date;  // ties: newest first
        return sortAsc_ ? cmp < 0 : cmp > 0;
    });
}

void FindView::SortBy(int col) {
    if (col == sortCol_) sortAsc_ = !sortAsc_;
    else {
        sortCol_ = col;
        sortAsc_ = !(col == FindColumns::Date || col == FindColumns::Amount);  // dates and amounts: biggest first
    }
    auto keepSel = grid_->SelectedKeys();
    auto keepCur = grid_->CursorKey();
    ApplySort();
    grid_->Reset(keepSel, keepCur);
    head_->Refresh();
    if (ctx_.setStatus)
        ctx_.setStatus("Sorted by " + FindColumnHeader::Name(col) + (sortAsc_ ? ", ascending" : ", descending") + ". Click again to reverse.");
}

void FindView::UpdateChrome() {
    if (!band_ || !bar_) return;
    FindBandData d;
    bool saved = searchId_ != tf::kNoId;
    d.saved = saved;
    d.title = saved ? savedName_ : wxString("Find");
    d.tag = saved ? wxString("Saved search") : wxString("All accounts");
    d.edited = saved && !(spec_ == savedSpec_);
    d.count = static_cast<int>(result_.hits.size());
    d.in = result_.in;
    d.out = result_.out;
    d.net = result_.net;
    std::set<tf::Id> accts;
    for (auto& h : result_.hits) {
        if (h.amount.cents > 0) d.inCount++;
        else if (h.amount.cents < 0) d.outCount++;
        // a holding counts as its investment account (the Accounts row shows those)
        tf::Id acct = h.accountId;
        if (auto a = ctx_.ledger->account(acct); a && tf::isSecurityAccount(*a)) acct = a->parentId;
        accts.insert(acct);
        if (!d.first.valid() || h.date < d.first) d.first = h.date;
        if (!d.last.valid() || h.date > d.last) d.last = h.date;
    }
    if (accts.size() == 1) d.accountNote = "in " + AccountLabel(*accts.begin());
    else d.accountNote = wxString::Format("across %d accounts", static_cast<int>(accts.size()));
    band_->Set(d);

    // footer
    bool refined = spec_.stages.size() > 1;
    if (refined) {
        tf::FindSpec base = spec_;
        base.stages.pop_back();
        tf::FindResult prev = index_.run(base, Today());
        wxString what;
        for (size_t i = 0; i < base.stages.size(); ++i) what += (i ? wxString(L" \x203A ") : wxString()) + Describe(base.stages[i]);
        refineNote_->SetLabel(wxString::Format(L"Refining %s: %s", plural(static_cast<int>(prev.hits.size()), "result", "results"), what));
        refineNote_->SetForegroundColour(colors().accent);
    } else {
        refineNote_->SetLabel(L"Results update as you type \x00B7 Enter goes to the results");
        refineNote_->SetForegroundColour(colors().textFaint);
    }
    undoRefine_->Show(refined);
    bool dirty = saved && !(spec_ == savedSpec_);
    save_->SetLabelText(saved ? (dirty ? wxString("Save changes") : wxString(L"Rename\x2026")) : wxString(L"Save search\x2026"));
    save_->SetAccessibleName(saved ? (dirty ? wxString("Save changes to the saved search") : wxString("Rename the saved search"))
                                   : wxString("Save search (Ctrl+Shift+S)"));
    saveAs_->Show(saved && dirty);
    clear_->SetLabelText(saved && !dirty && !refined ? wxString("New search") : wxString("Clear"));
    form_->Layout();
    // compact summary
    wxString sum;
    for (size_t i = 0; i < spec_.stages.size(); ++i) sum += (i ? wxString(L"  \x203A  ") : wxString()) + Describe(spec_.stages[i]);
    card_->compactText = compact_ ? sum : wxString();
    card_->Refresh();

    // results bar
    auto sel = Selection();
    tf::Money selNet;
    bool allCleared = !sel.empty();
    bool canEdit = false;
    for (int i : sel) {
        selNet += result_.hits[i].amount;
        if (result_.hits[i].state == tf::ClearState::Uncleared) allCleared = false;
    }
    if (sel.size() == 1) canEdit = true;
    bar_->Update_(static_cast<int>(sel.size()), selNet, allCleared, canEdit);
}

std::vector<int> FindView::Selection() const { return grid_ ? grid_->SelectedHits() : std::vector<int>{}; }

void FindView::SelectionChanged() { UpdateChrome(); }

std::vector<tf::RowRef> FindView::SelectedRefs() const {
    std::vector<tf::RowRef> out;
    for (int i : Selection()) out.push_back({result_.hits[i].txnId, result_.hits[i].accountId});
    return out;
}

void FindView::Jump(int hit) {
    if (hit < 0 || hit >= static_cast<int>(result_.hits.size())) return;
    auto& h = result_.hits[hit];
    NavRequest r{ViewId::Register, h.accountId};
    r.txnId = h.txnId;
    ctx_.navigate(r);
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"%s, %s in %s. Ctrl+Shift+F returns to the results.", theme::date(h.date), theme::u8(h.payee),
                                        AccountLabel(h.accountId)));
}

void FindView::EditHit(int hit) {
    if (hit < 0 || hit >= static_cast<int>(result_.hits.size())) return;
    auto& h = result_.hits[hit];
    auto t = ctx_.ledger->transaction(h.txnId);
    if (!t) return;
    if (auto a = ctx_.ledger->account(h.accountId); a && a->hidden) {
        if (ctx_.setStatus) ctx_.setStatus("This account is closed. Reopen it to change its transactions.");
        wxBell();
        return;
    }
    if (h.investment) {
        if (ctx_.setStatus) ctx_.setStatus("Investment transactions are edited in the account's holdings (Enter opens it).");
        wxBell();
        return;
    }
    EditHitDialog dlg(this, ctx_, *t, h.accountId);
    dlg.RunModal();
    grid_->SetFocus();
}

void FindView::EditSelected() {
    auto sel = Selection();
    if (sel.empty()) return;
    int cur = grid_->CursorHit();
    EditHit(cur >= 0 && std::find(sel.begin(), sel.end(), cur) != sel.end() ? cur : sel.front());
}

void FindView::RecategorizeSelection() {
    auto refs = SelectedRefs();
    if (refs.empty()) return;
    int splits = 0;
    for (int i : Selection())
        if (result_.hits[i].split || result_.hits[i].investment) ++splits;
    wxString sub = splits ? wxString::Format(L"%s left as they are (split or investment)", plural(splits, "transaction is", "transactions are"))
                          : wxString("Ctrl+Z undoes it");
    PickCategoryDialog dlg(this, ctx_, wxString::Format("Recategorize %s", plural(static_cast<int>(refs.size()), "transaction", "transactions")), sub);
    if (dlg.RunModal() != wxID_OK || dlg.Chosen() == tf::kNoId) { grid_->SetFocus(); return; }
    tf::Id cat = dlg.Chosen();
    auto out = std::make_shared<tf::BulkOutcome>();
    ctx_.run(tf::makeSnapshot(wxString::Format("Recategorize %s", plural(static_cast<int>(refs.size()), "Transaction", "Transactions")).ToStdString(),
                              [refs, cat, out](tf::Ledger& L) { *out = tf::recategorize(L, refs, cat); }));
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"Moved %s to %s%s. Ctrl+Z undoes it.", plural(out->changed, "transaction", "transactions"), CategoryLabel(cat),
                                        out->skipped ? wxString::Format(L" (%d split or investment left as is)", out->skipped) : wxString()));
    grid_->SetFocus();
}

void FindView::ToggleClearedSelection() {
    auto refs = SelectedRefs();
    if (refs.empty()) return;
    bool allCleared = true;
    for (int i : Selection())
        if (result_.hits[i].state == tf::ClearState::Uncleared) allCleared = false;
    bool toCleared = !allCleared;
    auto out = std::make_shared<tf::BulkOutcome>();
    ctx_.run(tf::makeSnapshot(toCleared ? "Mark Cleared" : "Mark Uncleared",
                              [refs, toCleared, out](tf::Ledger& L) { *out = tf::markCleared(L, refs, toCleared); }));
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"Marked %s %s (reconciled ones stay reconciled). Ctrl+Z undoes it.", plural(out->changed, "transaction", "transactions"),
                                        toCleared ? "cleared" : "uncleared"));
}

void FindView::DeleteSelection() {
    auto refs = SelectedRefs();
    if (refs.empty()) return;
    std::set<tf::Id> txns;
    for (auto& r : refs) txns.insert(r.txnId);
    for (int i : Selection())
        if (auto a = ctx_.ledger->account(result_.hits[i].accountId); a && a->hidden) {
            if (ctx_.setStatus) ctx_.setStatus("A selected transaction is in a closed account. Reopen it to change its transactions.");
            wxBell();
            return;
        }
    if (!ConfirmDelete(this, plural(static_cast<int>(txns.size()), "transaction", "transactions"))) return;
    auto out = std::make_shared<tf::BulkOutcome>();
    ctx_.run(tf::makeSnapshot(wxString::Format("Delete %s", plural(static_cast<int>(txns.size()), "Transaction", "Transactions")).ToStdString(),
                              [refs, out](tf::Ledger& L) { *out = tf::deleteRows(L, refs); }));
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"Deleted %s%s. Ctrl+Z restores %s.", plural(out->changed, "transaction", "transactions"),
                                        out->skipped ? wxString::Format(L" (%d investment left: delete it in its holdings)", out->skipped) : wxString(),
                                        out->changed == 1 ? "it" : "them"));
}

void FindView::SaveSearch() {
    if (searchId_ != tf::kNoId) {
        auto s = tf::savedSearch(*ctx_.ledger, searchId_);
        if (!s) return;
        if (spec_ == savedSpec_) {
            findui::RenameSearch(this, ctx_, searchId_);
            return;
        }
        auto after = *s;
        after.spec = spec_;
        ctx_.run(tf::makeUpdateSearch(*s, after));
        savedSpec_ = spec_;
        UpdateChrome();
        if (ctx_.setStatus) ctx_.setStatus(wxString::Format(L"Saved the changes to \x201C%s\x201D. Ctrl+Z undoes it.", savedName_));
        return;
    }
    SaveSearchAs();
}

void FindView::SaveSearchAs() {
    wxString suggestion = Describe(spec_.current());
    if (suggestion.length() > 40) suggestion = suggestion.Left(40).BeforeLast(' ');
    NameSearchDialog dlg(this, ctx_, "Save search", plural(static_cast<int>(result_.hits.size()), "result today", "results today"), suggestion,
                         tf::kNoId, "Save");
    if (dlg.RunModal() != wxID_OK) return;
    auto id = std::make_shared<tf::Id>(tf::kNoId);
    ctx_.run(tf::makeSaveSearch(dlg.Name(), spec_, id));
    searchId_ = *id;
    savedName_ = theme::u8(dlg.Name());
    savedSpec_ = spec_;
    UpdateChrome();
    ctx_.navigate(NavRequest{ViewId::Find, tf::kNoId, {}, tf::kNoId, searchId_});  // sidebar highlight
    if (ctx_.setStatus)
        ctx_.setStatus(wxString::Format(L"Saved \x201C%s\x201D. It is in the sidebar and the Find menu; Ctrl+Z undoes it.", savedName_));
}

void FindView::Refine() {
    if (spec_.current().empty()) {
        if (ctx_.setStatus) ctx_.setStatus("Set a criterion first; Refine then narrows its results with new criteria.");
        wxBell();
        return;
    }
    spec_.stages.emplace_back();
    WriteCriteria();
    Rerun();
    SetCompact(false);
    text_->SetFocus();
    if (ctx_.setStatus) ctx_.setStatus(L"Refining: new criteria narrow the current results. \x201C" L"Back to previous\x201D undoes it.");
}

void FindView::UndoRefine() {
    if (spec_.stages.size() < 2) return;
    spec_.stages.pop_back();
    WriteCriteria();
    Rerun();
}
