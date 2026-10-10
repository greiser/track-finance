// Scheduled & recurring transactions UI, shared by the Bills & income view, the register (faded
// upcoming rows, "Make recurring..."), the menus and app start-up:
//   * the schedule editor (one card: what is paid, when, and the next dates it produces),
//   * the loan helper (payment from principal, rate and term, amortization preview) and the full
//     amortization table,
//   * the due panel ("since last run"): every overdue and due occurrence with Enter, Skip,
//     Postpone, an editable date and amount, Enter all; auto-entered ones listed as entered.
// Every change is one undoable snapshot command (Ctrl+Z).
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <algorithm>
#include <wx/dcbuffer.h>
#include <wx/window.h>

#include "AppContext.h"
#include "Schedule.h"
#include "Theme.h"
#include "Widgets.h"

class wxDC;

namespace schedui {


// A row of pill buttons, one selected (a radio group): Left / Right / Home / End or the first
// letter changes it; screen readers see a group of radio buttons.
class ChoiceChips : public wxWindow {
public:
    ChoiceChips(wxWindow* parent, const wxString& name, std::vector<wxString> items)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          name_(name), items_(std::move(items)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetName(name);
        Bind(wxEVT_PAINT, &ChoiceChips::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetPosition());
            if (h != hover_) { hover_ = h; Refresh(); }
            SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (!IsEnabled()) return;
            SetFocus();
            int h = HitTest(e.GetPosition());
            if (h >= 0) Change(h);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(items_.size());
            switch (e.GetKeyCode()) {
                case WXK_LEFT:
                case WXK_UP: if (sel_ > 0) Change(sel_ - 1); return;
                case WXK_RIGHT:
                case WXK_DOWN: if (sel_ + 1 < n) Change(sel_ + 1); return;
                case WXK_HOME: Change(0); return;
                case WXK_END: Change(n - 1); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
            wxChar ch = e.GetUnicodeKey();
            if (ch == WXK_NONE || ch <= 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
            wxString t = wxString(ch).Lower();
            int n = static_cast<int>(items_.size());
            for (int k = 1; k <= n; ++k) {
                int i = (sel_ + k) % n;
                if (items_[i].Lower().StartsWith(t)) { Change(i); return; }
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) { return id == 0 ? name_ : items_[id - 1]; };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
        acc->value = [this](int id) { return id == 0 && sel_ >= 0 ? items_[sel_] : wxString(); };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1) {
                s |= wxACC_STATE_SYSTEM_FOCUSABLE | wxACC_STATE_SYSTEM_SELECTABLE;
                if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_CHECKED | wxACC_STATE_SYSTEM_SELECTED;
                if (!IsEnabled()) s |= wxACC_STATE_SYSTEM_UNAVAILABLE;
            }
            return s;
        };
        acc->rect = [this](int id) { return id >= 1 && id <= static_cast<int>(rects_.size()) ? rects_[id - 1] : wxRect(); };
        acc->action = [this](int id) { if (id >= 1 && IsEnabled()) { SetFocus(); Change(id - 1); } };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
        Measure();
    }
    int Selection() const { return sel_; }
    void SetSelection(int i) {
        sel_ = i;
        Refresh();
    }
    void SetItemLabel(int i, const wxString& s) {
        items_[i] = s;
        Measure();
        Refresh();
    }
    std::function<void(int)> onChange;

protected:
    wxSize DoGetBestClientSize() const override { return best_; }

private:
    void Measure() {
        wxClientDC dc(this);
        dc.SetFont(theme::font(theme::Font::Body));
        rects_.clear();
        int x = 0;
        for (auto& s : items_) {
            int w = dc.GetTextExtent(s).x + 26;
            rects_.push_back(wxRect(x, 1, w, 32));
            x += w + 6;
        }
        best_ = wxSize(std::max(0, x - 6), 34);
        SetMinSize(best_);
        InvalidateBestSize();
    }
    int HitTest(const wxPoint& p) const {
        for (size_t i = 0; i < rects_.size(); ++i)
            if (rects_[i].Contains(p)) return static_cast<int>(i);
        return -1;
    }
    void Change(int i) {
        if (i < 0 || i >= static_cast<int>(items_.size()) || i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange(i);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = theme::colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        bool en = IsEnabled();
        bool focus = HasFocus() && theme::focusRings();
        dc.SetFont(theme::font(theme::Font::Body));
        for (size_t i = 0; i < items_.size(); ++i) {
            wxRect r = rects_[i];
            bool sel = static_cast<int>(i) == sel_;
            wxColour fill = sel ? c.accentSoft : (static_cast<int>(i) == hover_ && en ? c.surfaceAlt : c.surface);
            wxColour stroke = sel ? c.accent : c.borderStrong;
            wxColour text = sel ? c.accent : c.text;
            if (!en) {
                fill = c.surfaceAlt;
                stroke = c.border;
                text = sel ? c.textMuted : c.textFaint;
            }
            theme::fillRoundRect(dc, r, r.height / 2, fill, stroke);
            if (sel && focus) {
                wxRect in = r;
                in.Deflate(1);
                theme::fillRoundRect(dc, in, in.height / 2, fill, stroke);
            }
            dc.SetTextForeground(text);
            auto sz = dc.GetTextExtent(items_[i]);
            dc.DrawText(items_[i], r.x + (r.width - sz.x) / 2, r.y + (r.height - sz.y) / 2);
        }
    }

    wxString name_;
    std::vector<wxString> items_;
    std::vector<wxRect> rects_;
    wxSize best_;
    int sel_ = 0, hover_ = -1;
};

tf::Date Today(const AppContext& ctx);

// Short status text for a schedule: "3 days late", "Due tomorrow", "Paid 09/30", "In 6 days",
// "Scheduled", "Ended", "Paused".
wxString StatusText(const tf::ScheduleInfo& info, tf::Date today);
// Pill colours for a status: text and fill.
void StatusColours(tf::SchedStatus s, wxColour& text, wxColour& fill);
// Draws a status pill (dot + text) with its left edge at x, centred on cy. Returns its width.
int DrawStatusPill(wxDC& dc, tf::SchedStatus s, const wxString& text, int x, int cy);
// "Housing > Rent", "Transfer to Savings", "Split, 6 lines", "Loan: principal and interest".
wxString CounterLabel(const tf::Ledger& l, const tf::Schedule& s);
wxString ScheduleName(const tf::Schedule& s);

// Editors. NewSchedule: `prefill` seeds the form (Make recurring), `linkTxn` is linked as the
// first occurrence when the schedule starts on its date. Return the schedule id, or kNoId.
tf::Id NewSchedule(wxWindow* parent, AppContext& ctx, std::optional<tf::Schedule> prefill = std::nullopt, tf::Id linkTxn = tf::kNoId);
bool EditSchedule(wxWindow* parent, AppContext& ctx, tf::Id id);
tf::Id NewLoan(wxWindow* parent, AppContext& ctx);
void ShowAmortization(wxWindow* parent, AppContext& ctx, tf::Id id);
// The register's "Make recurring...": the editor filled from the transaction, its rhythm guessed
// from the payee's history.
void MakeRecurring(wxWindow* parent, AppContext& ctx, tf::Id txnId, tf::Id accountId);

// Immediate (undoable) actions.
void DeleteSchedule(AppContext& ctx, tf::Id id);
void TogglePause(AppContext& ctx, tf::Id id);
// Enters / skips one occurrence. `date` invalid = its own date. Returns false on error (status set).
bool EnterOccurrence(AppContext& ctx, tf::Id id, tf::Date nominal, tf::Date date = tf::Date(),
                     std::optional<tf::Money> amount = std::nullopt);
bool SkipOccurrence(AppContext& ctx, tf::Id id, tf::Date nominal);
// The next pending occurrence of a schedule (entered early when it is in the future).
bool EnterNext(AppContext& ctx, tf::Id id, bool datedToday = false);
bool SkipNext(AppContext& ctx, tf::Id id);

// The due panel. onOpen: shown by app start-up (says what was entered automatically).
void ShowDue(wxWindow* parent, AppContext& ctx, bool onOpen = false);
// App start-up / book opened: enter what Auto schedules have due (one undoable step), then show
// the due panel when anything is due or was just entered, at most once a day per book and not
// when the user is already busy (typed or clicked since the book opened, or the app is in the
// background); otherwise the status bar says what is due (the sidebar badge stays).
void RunOnOpen(wxWindow* frame, AppContext& ctx, const std::function<bool()>& userBusy = {});

// Screenshot states: schedule_edit (the paycheck in the editor), schedule_due (the due panel).
wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which);
// Screenshot pre-step (in-memory copy only): a car loan (liability with its balance, an interest
// category) and its payment schedule, first payment 09/28/2026.
void AddShotLoan(tf::Ledger& l);

}  // namespace schedui
