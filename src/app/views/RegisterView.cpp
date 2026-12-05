#include "Checks.h"
#include "Export.h"
#include "ExportPrint.h"
#include "views/RegisterView.h"

#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/timer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <set>

#include "AccountOps.h"
#include "Attach.h"
#include "Attachments.h"
#include "ScheduleDialogs.h"
#include "Transfer.h"
#include "TransferDialogs.h"
#include "Forms.h"
#include "Widgets.h"
#include "Journal.h"
#include "views/RegisterEntry.h"
#include "views/SplitEditor.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = 20;       // page gutter around the table card
constexpr int kRowH = 28;         // grid row pitch (all item kinds)
constexpr int kColHeadH = 32;
constexpr int kSummaryH = 104;
constexpr int kToolbarH = 46;
constexpr int kCellPad = 12;      // text inset inside a column

namespace glyph {
constexpr wchar_t Search = 0xE721, Check = 0xE73E, ChevronRight = 0xE76C, ChevronDown = 0xE70D, Transfer = 0xE8AB,
                  Close = 0xE711, Calendar = 0xE787, Attach = 0xE723, Link = 0xE71B, Globe = 0xE774, Warning = 0xE7BA;
}

wxString lowerW(const wxString& s) { return s.Lower(); }

const wxFont& iconFont(double pt) {
    static std::map<int, wxFont> cache;
    int key = static_cast<int>(pt * 10);
    auto it = cache.find(key);
    if (it == cache.end()) it = cache.emplace(key, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

const wxFont& statFont() {
    static wxFont f = theme::fontAt(Font::NumericBold, 13);
    return f;
}

void drawGlyph(wxDC& dc, wchar_t g, double pt, const wxColour& col, int cx, int cy) {
    dc.SetFont(iconFont(pt));
    dc.SetTextForeground(col);
    wxString s(g);
    auto sz = dc.GetTextExtent(s);
    dc.DrawText(s, cx - sz.x / 2, cy - sz.y / 2);
}

// Cleared-state marker: filled check (reconciled), outlined check (cleared), faint ring (uncleared).
void drawClearMark(wxDC& dc, tf::ClearState st, int cx, int cy, bool hover) {
    auto& c = colors();
    if (st == tf::ClearState::Reconciled) {
        theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, theme::blend(c.positive, c.surface, 0.12));
        drawGlyph(dc, glyph::Check, 6.5, *wxWHITE, cx, cy);
    } else if (st == tf::ClearState::Cleared) {
        theme::fillRoundRect(dc, wxRect(cx - 8, cy - 8, 16, 16), 8, c.positiveSoft, c.positive);
        drawGlyph(dc, glyph::Check, 6.5, c.positive, cx, cy);
    } else {
        theme::fillRoundRect(dc, wxRect(cx - 7, cy - 7, 14, 14), 7, c.surface, hover ? c.positive : c.borderStrong);
    }
}
}  // namespace

void RegisterColumns::layout(int width) {
    left = kMargin;
    right = std::max(width - kMargin, left + 900);
    w[Date] = 104;
    w[Num] = 56;
    w[Out] = 108;
    w[In] = 108;
    w[Attach] = 44;
    w[Cleared] = 40;
    w[Balance] = 120;
    int fixed = w[Date] + w[Num] + w[Attach] + w[Out] + w[In] + w[Cleared] + w[Balance];
    int flex = std::max(300, right - left - fixed);
    w[Payee] = flex * 31 / 100;
    w[Category] = flex * 36 / 100;
    w[Memo] = flex - w[Payee] - w[Category];
    int x0 = left;
    for (int i = 0; i < Count; ++i) {
        x[i] = x0;
        x0 += w[i];
    }
}

// ---------------------------------------------------------------- summary band

struct RegisterSummaryData {
    wxString name, kind;
    tf::Money balance, cleared, reconciled, unclearedAmt, monthIn, monthOut;
    int unclearedCount = 0;
    tf::Date reconciledThrough;
    wxString monthName;
    std::vector<tf::Money> series;  // end-of-day balance, oldest first
    tf::Date seriesStart;
    int lowIndex = -1;
    bool credit = false;            // a card / line of credit / loan with a limit or an APR
    tf::CreditStatus cs;
    tf::Date aprDate;
};

class RegisterSummary : public wxWindow {
public:
    explicit RegisterSummary(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kSummaryH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH));
        SetBackgroundColour(colors().appBg);  // child buttons paint on it
        Bind(wxEVT_PAINT, &RegisterSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }
    void Set(RegisterSummaryData d) {
        d_ = std::move(d);
        Refresh();
    }
    FlatButton* pay = nullptr;  // a child: placed next to the balance when shown

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        int x0 = kMargin + 2;

        // Name + kind, then the balance as the hero number.
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        dc.DrawText(d_.name, x0, 16);
        auto tsz = dc.GetTextExtent(d_.name);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        auto ksz = dc.GetTextExtent(d_.kind);
        dc.DrawText(d_.kind, x0 + tsz.x + 10, 16 + tsz.y - ksz.y - 3);
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(d_.balance.cents < 0 ? c.negative : c.text);
        wxString bal = theme::money(d_.balance, true);
        dc.DrawText(bal, x0 - 1, 48);
        auto bsz = dc.GetTextExtent(bal);
        int heroW = bsz.x;
        if (pay && pay->IsShown()) {
            // Pay card / Make payment sits right of the balance it pays, centred on it
            auto psz = pay->GetBestSize();
            wxPoint at(x0 + bsz.x + 16, 48 + (bsz.y - psz.y) / 2);
            if (pay->GetPosition() != at || pay->GetSize() != psz) pay->SetSize(wxRect(at, psz));
            heroW = bsz.x + 16 + psz.x;
        }
        int heroRight = x0 + std::max(heroW, tsz.x + ksz.x + 10);

        // Stat columns.
        struct Stat {
            wxString label, value, caption;
            wxColour valueColour;
        };
        wxString dot = wxString(L" \x00B7 ");
        std::vector<Stat> stats;
        stats.push_back({"Cleared balance", theme::money(d_.cleared),
                         d_.unclearedCount == 0 ? wxString("Everything cleared")
                                                : wxString::Format("%d uncleared", d_.unclearedCount) + dot +
                                                      theme::moneySigned(d_.unclearedAmt),
                         c.text});
        // a credit account shows its credit (limit, available, utilization, APR) in place of this
        if (!d_.credit) stats.push_back({"Reconciled", theme::money(d_.reconciled),
                         d_.reconciledThrough.valid() ? "Through " + theme::date(d_.reconciledThrough) : wxString("Never reconciled"),
                         c.text});
        tf::Money net = d_.monthIn - d_.monthOut;
        stats.push_back({d_.monthName + " activity", theme::moneySigned(net),
                         "In " + theme::money(d_.monthIn) + dot + "Out " + theme::money(d_.monthOut),
                         net.cents < 0 ? c.negative : c.positive});
        int sx = std::max(heroRight + 56, x0 + 250);
        const int statW = 176;
        for (size_t i = 0; i < stats.size(); ++i) {
            int x = sx + static_cast<int>(i) * statW;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 22, x - 20, 86);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].label, x, 22);
            dc.SetFont(statFont());
            dc.SetTextForeground(stats[i].valueColour);
            dc.DrawText(stats[i].value, x, 41);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, stats[i].caption, x, 68, statW - 28);
        }

        // Balance sparkline, right aligned.
        int statsRight = sx + static_cast<int>(stats.size()) * statW;
        if (d_.credit) {
            // credit in place of the balance sparkline: limit, available, utilization bar, APR
            DrawCredit(dc, statsRight + 20, sz.x - kMargin);
            return;
        }
        int sw = std::min(330, sz.x - kMargin - statsRight - 8);
        if (sw >= 180 && d_.series.size() >= 2) DrawSpark(dc, wxRect(sz.x - kMargin - sw, 16, sw, 76), statsRight);
    }

    void DrawCredit(wxDC& dc, int left, int right) {
        auto& c = colors();
        const auto& cs = d_.cs;
        const bool apr = cs.hasApr;
        const bool lim = cs.hasLimit;
        int cols = (lim ? 2 : 0) + (apr ? 1 : 0);
        if (cols == 0 || right - left < 160) return;
        int colW = std::min(220, (right - left) / cols);
        int x = right - cols * colW + 20;
        auto column = [&](const wxString& label, const wxString& value, const wxColour& valueCol, const wxString& caption) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 22, x - 20, 86);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(label, x, 22);
            dc.SetFont(statFont());
            dc.SetTextForeground(valueCol);
            dc.DrawText(value, x, 41);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, caption, x, 68, colW - 28);
            x += colW;
        };
        wxColour levelCol = cs.level == tf::CreditStatus::Level::High ? c.negative
                            : cs.level == tf::CreditStatus::Level::Warn ? c.warning
                                                                         : c.positive;
        if (lim) {
            wxString owed = cs.owed.cents >= 0 ? "Owes " + theme::money(cs.owed) : "Credit " + theme::money(-cs.owed);
            column("Available credit", cs.overLimit ? wxString("0.00") : theme::money(cs.available), cs.overLimit ? c.negative : c.text,
                   owed + " of " + theme::money(cs.limit));
            // utilization: the value, then a bar under it in the caption row
            wxString pct = theme::u8(tf::formatUtilization(cs.utilizationBp));
            int bx = x;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(bx - 20, 22, bx - 20, 86);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Utilization", bx, 22);
            dc.SetFont(statFont());
            dc.SetTextForeground(cs.level == tf::CreditStatus::Level::Ok ? c.text : levelCol);
            dc.DrawText(pct, bx, 41);
            int pw = dc.GetTextExtent(pct).x;
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(cs.overLimit ? c.negative : c.textMuted);
            wxString note = cs.overLimit ? wxString("Over the limit") : cs.level == tf::CreditStatus::Level::Ok ? wxString("Under 30%")
                                                                                                            : wxString("Above 30%");
            dc.DrawText(note, bx + pw + 8, 41 + dc.GetTextExtent("0").y / 2 + 1);
            int barW = colW - 40;
            wxRect track(bx, 72, barW, 8);
            theme::fillRoundRect(dc, track, 4, c.surfaceAlt, c.border);
            int fill = static_cast<int>(static_cast<int64_t>(barW) * std::min(cs.utilizationBp, 10000) / 10000);
            if (cs.utilizationBp > 0) theme::fillRoundRect(dc, wxRect(bx, 72, std::max(fill, 8), 8), 4, levelCol);
            // the 30% guide
            dc.SetPen(wxPen(c.textFaint));
            int gx = bx + barW * 30 / 100;
            dc.DrawLine(gx, 69, gx, 83);
            x += colW;
        }
        if (apr) {
            wxString cap = cs.monthlyInterest.cents > 0 ? "Est. interest " + theme::money(cs.monthlyInterest) + "/month"
                                                         : wxString("No interest on this balance");
            column(d_.aprDate.valid() ? "APR since " + theme::date(d_.aprDate) : wxString("APR"), theme::u8(tf::formatApr(cs.aprMilli)), c.text, cap);
        }
    }

    void DrawSpark(wxDC& dc, const wxRect& r, int dividerX) {
        auto& c = colors();
        (void)dividerX;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(r.x - 20, 22, r.x - 20, 86);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        // Only claim "12 months" when the series really spans them (a younger account shows
        // its whole history and says so).
        bool fullYear = d_.series.size() >= 360;
        wxString range = theme::u8(tf::monthKeyLabel(d_.seriesStart.monthKey())) + wxString(L" \x2013 ") +
                         theme::u8(tf::monthKeyLabel(d_.seriesStart.addDays(static_cast<int>(d_.series.size()) - 1).monthKey()));
        // Title left, date range right; in a narrow window shorten the title, then drop the range.
        wxString title = fullYear ? wxString("Daily balance, last 12 months") : wxString("Daily balance, all history");
        const int gap = 12;
        int rangeW = dc.GetTextExtent(range).x;
        if (dc.GetTextExtent(title).x + gap + rangeW > r.width) title = "Daily balance";
        bool showRange = dc.GetTextExtent(title).x + gap + rangeW <= r.width;
        dc.DrawText(title, r.x, r.y + 2);
        wxRect plot(r.x, r.y + 24, r.width, r.height - 44);
        const auto& s = d_.series;
        int64_t lo = s[0].cents, hi = s[0].cents;
        for (auto& m : s) {
            lo = std::min(lo, m.cents);
            hi = std::max(hi, m.cents);
        }
        if (hi == lo) hi = lo + 100;
        auto px = [&](size_t i) { return plot.x + static_cast<double>(i) * (plot.width - 1) / (s.size() - 1); };
        auto py = [&](int64_t v) { return plot.y + plot.height - static_cast<double>(v - lo) * plot.height / (hi - lo); };
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (gc) {
            gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
            wxGraphicsPath area = gc->CreatePath();
            wxGraphicsPath line = gc->CreatePath();
            area.MoveToPoint(px(0), plot.y + plot.height);
            for (size_t i = 0; i < s.size(); ++i) {
                double x = px(i), y = py(s[i].cents);
                area.AddLineToPoint(x, y);
                if (i == 0) line.MoveToPoint(x, y);
                else line.AddLineToPoint(x, y);
            }
            area.AddLineToPoint(px(s.size() - 1), plot.y + plot.height);
            area.CloseSubpath();
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateLinearGradientBrush(0, plot.y, 0, plot.y + plot.height,
                                                        wxColour(c.accent.Red(), c.accent.Green(), c.accent.Blue(), 46),
                                                        wxColour(c.accent.Red(), c.accent.Green(), c.accent.Blue(), 4)));
            gc->FillPath(area);
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.accent).Width(1.5)));
            gc->StrokePath(line);
            auto dotAt = [&](size_t i, const wxColour& col) {
                double x = px(i), y = py(s[i].cents);
                gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.appBg).Width(1.5)));
                gc->SetBrush(wxBrush(col));
                gc->DrawEllipse(x - 3.5, y - 3.5, 7, 7);
            };
            if (d_.lowIndex >= 0) dotAt(static_cast<size_t>(d_.lowIndex), c.negative);
            dotAt(s.size() - 1, c.accent);
        }
        dc.SetFont(theme::font(Font::Small));
        int capY = plot.y + plot.height + 5;
        if (d_.lowIndex >= 0) {
            tf::Date lowDate = d_.seriesStart.addDays(d_.lowIndex);
            dc.SetTextForeground(c.textMuted);
            wxString lowLabel = "Lowest ";
            dc.DrawText(lowLabel, r.x, capY);
            int lx = r.x + dc.GetTextExtent(lowLabel).x;
            dc.SetTextForeground(c.text);
            wxString lowVal = theme::money(s[d_.lowIndex]);
            dc.DrawText(lowVal, lx, capY);
            lx += dc.GetTextExtent(lowVal).x;
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(" on " + theme::date(lowDate), lx, capY);
        }
        if (showRange) {
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, range, r.GetRight() + 1, r.y + 2);
        }
    }

    RegisterSummaryData d_;
};

// ---------------------------------------------------------------- search box

class RegisterSearchBox : public wxPanel {
public:
    explicit RegisterSearchBox(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(172, 34)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(172, 34));
        text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
        text_->SetHint("Search");
        text_->SetName("Search transactions");
        text_->SetFont(theme::font(Font::Body));
        text_->SetBackgroundColour(colors().surface);
        text_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        text_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        text_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE && !text_->IsEmpty()) text_->Clear();
            else e.Skip();
        });
        text_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_PAINT, &RegisterSearchBox::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (!text_->IsEmpty() && e.GetX() > GetClientSize().x - 28) text_->Clear();
            text_->SetFocus();
        });
    }
    wxTextCtrl* Text() { return text_; }
    wxString GetValue() const { return text_->GetValue(); }
    void ChangeValue(const wxString& s) { text_->ChangeValue(s); Refresh(); }

private:
    void Place() {
        auto sz = GetClientSize();
        int h = text_->GetBestSize().y;
        text_->SetSize(32, (sz.y - h) / 2, sz.x - 32 - 64, h);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        auto sz = GetClientSize();
        bool focus = wxWindow::FindFocus() == text_;
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius, c.surface, focus ? c.accent : c.borderStrong);
        drawGlyph(dc, glyph::Search, 9.5, c.textMuted, 17, sz.y / 2);
        if (!text_->IsEmpty()) {
            drawGlyph(dc, glyph::Close, 7.5, c.textMuted, sz.x - 15, sz.y / 2);
        } else if (!focus) {
            // Shortcut hint as a small keycap.
            dc.SetFont(theme::font(Font::Small));
            wxString k = "Ctrl+F";
            auto ks = dc.GetTextExtent(k);
            wxRect cap(sz.x - ks.x - 18, (sz.y - ks.y - 4) / 2, ks.x + 10, ks.y + 4);
            theme::fillRoundRect(dc, cap, 4, c.surfaceAlt, c.border);
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(k, cap.x + 5, cap.y + 2);
        }
    }
    wxTextCtrl* text_;
};

// ---------------------------------------------------------------- view mode toggle

// Three small segments, each a drawn picture of its mode: basic ledger (single lines), auto-split
// (one transaction open) and transaction journal (every transaction open). Keyboard: Left / Right
// (or Home / End) when focused; screen readers see three radio buttons.
class RegisterModeToggle : public wxWindow {
public:
    explicit RegisterModeToggle(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(3 * kSeg + 4, 34), wxBORDER_NONE | wxWANTS_CHARS) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(3 * kSeg + 4, 34));
        SetName("Register view");
        Bind(wxEVT_PAINT, &RegisterModeToggle::OnPaint, this);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetX());
            if (h != hover_) {
                hover_ = h;
                SetToolTip(h >= 0 ? wxString(kTips[h]) : wxString());
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetX());
            if (h >= 0) Pick(h);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_LEFT: if (sel_ > 0) Pick(sel_ - 1); return;
                case WXK_RIGHT: if (sel_ < 2) Pick(sel_ + 1); return;
                case WXK_HOME: Pick(0); return;
                case WXK_END: Pick(2); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [] { return 3; };
        acc->name = [](int id) { return id == 0 ? wxString("Register view") : wxString(kNames[id - 1]); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
        acc->state = [this](int id) { return id > 0 && id - 1 == sel_ ? static_cast<long>(wxACC_STATE_SYSTEM_CHECKED) : 0L; };
        acc->rect = [](int id) { return wxRect(2 + (id - 1) * kSeg, 2, kSeg, 30); };
        acc->action = [this](int id) { if (id > 0) Pick(id - 1); };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->description = [](int id) { return id == 0 ? wxString("Basic ledger, Auto-split or Transaction journal (Left / Right)") : wxString(); };
        SetAccessible(acc);
    }
    std::function<void(int)> onChange;
    void SetSelection(int i) { sel_ = i; Refresh(); }
    int Selection() const { return sel_; }

private:
    static constexpr int kSeg = 34;
    static inline const wchar_t* kNames[3] = {L"Basic ledger", L"Auto-split ledger", L"Transaction journal"};
    static inline const wchar_t* kTips[3] = {L"Basic ledger: one line per transaction (Ctrl+Shift+1)",
                                             L"Auto-split: the selected transaction shows all its lines (Ctrl+Shift+2)",
                                             L"Transaction journal: every transaction shows all its lines (Ctrl+Shift+3)"};
    int HitTest(int x) const {
        int i = (x - 2) / kSeg;
        return x >= 2 && i >= 0 && i < 3 ? i : -1;
    }
    void Pick(int i) {
        if (i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange(i);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect r = GetClientRect();
        theme::fillRoundRect(dc, r, theme::kRadius + 1, c.surfaceAlt, HasFocus() && theme::focusRings() ? c.accent : c.border);
        for (int i = 0; i < 3; ++i) {
            wxRect seg(2 + i * kSeg, 2, kSeg, r.height - 4);
            bool sel = i == sel_;
            if (sel) theme::fillRoundRect(dc, seg, theme::kRadius, c.surface, c.border);
            else if (i == hover_) theme::fillRoundRect(dc, seg, theme::kRadius, c.border);
            wxColour ink = sel ? c.accent : c.textMuted;
            wxColour soft = sel ? theme::blend(c.accent, c.surface, 0.45) : theme::blend(c.textMuted, c.surfaceAlt, 0.45);
            int x0 = seg.x + 9, x1 = seg.GetRight() - 8;
            int y = seg.y + 7;
            dc.SetPen(*wxTRANSPARENT_PEN);
            auto bar = [&](int x, int yy, int w, const wxColour& col) {
                dc.SetBrush(wxBrush(col));
                dc.DrawRectangle(x, yy, w, 2);
            };
            if (i == 0) {
                for (int k = 0; k < 4; ++k) bar(x0, y + k * 4, x1 - x0, ink);
            } else if (i == 1) {
                bar(x0, y, x1 - x0, ink);
                bar(x0 + 4, y + 4, x1 - x0 - 4, soft);
                bar(x0 + 4, y + 8, x1 - x0 - 4, soft);
                bar(x0, y + 12, x1 - x0, ink);
            } else {
                bar(x0, y, x1 - x0, ink);
                bar(x0 + 4, y + 4, x1 - x0 - 4, soft);
                bar(x0, y + 8, x1 - x0, ink);
                bar(x0 + 4, y + 12, x1 - x0 - 4, soft);
            }
        }
    }
    int sel_ = 0, hover_ = -1;
};

// ---------------------------------------------------------------- column header (top of the table card)

class RegisterColumnHeader : public wxWindow {
public:
    RegisterColumnHeader(wxWindow* parent, RegisterView* view)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kColHeadH)), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kColHeadH));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            auto& cols = view_->Columns();
            theme::fillRoundRect(dc, wxRect(cols.left, 0, cols.right - cols.left, kColHeadH + 20), theme::kRadius + 2, c.surface,
                                 c.border);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(cols.left + 1, kColHeadH - 1, cols.right - 1, kColHeadH - 1);
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            bool cc = view_->IsCreditCard();
            bool lines = view_->Mode() != RegisterMode::Basic;
            const wxString names[] = {"Date", "Num", "Payee", "Category", "Memo", "", cc ? "Charge" : "Payment",
                                      cc ? "Payment" : "Deposit", "", "Balance"};
            int y = (kColHeadH - dc.GetTextExtent("Ag").y) / 2;
            if (view_->Mode() == RegisterMode::Journal) {
                // the journal's lines read as debits and credits: say so under the amount columns
                int y1 = 3, y2 = 3 + dc.GetTextExtent("Ag").y - 1;
                for (int i : {RegisterColumns::Out, RegisterColumns::In}) {
                    dc.SetFont(theme::font(Font::SmallBold));
                    dc.SetTextForeground(c.textMuted);
                    theme::drawTextRight(dc, names[i], cols.x[i] + cols.w[i] - kCellPad, y1);
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(c.textFaint);
                    theme::drawTextRight(dc, i == RegisterColumns::Out ? "credit" : "debit", cols.x[i] + cols.w[i] - kCellPad, y2);
                }
            }
            if (lines) {
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString(L"Category  \x00B7  lines"), cols.x[RegisterColumns::Category] + kCellPad, y);
            }
            for (int i = 0; i < RegisterColumns::Count; ++i) {
                bool right = i == RegisterColumns::Out || i == RegisterColumns::In || i == RegisterColumns::Balance;
                if (i == RegisterColumns::Attach) {
                    drawGlyph(dc, glyph::Attach, 8.5, c.textMuted, cols.x[i] + cols.w[i] / 2, kColHeadH / 2);
                    dc.SetFont(theme::font(Font::SmallBold));
                    dc.SetTextForeground(c.textMuted);
                } else if (i == RegisterColumns::Cleared) {
                    drawGlyph(dc, glyph::Check, 8, c.textMuted, cols.x[i] + cols.w[i] / 2, kColHeadH / 2);
                    dc.SetFont(theme::font(Font::SmallBold));
                    dc.SetTextForeground(c.textMuted);
                } else if ((lines && i == RegisterColumns::Category) ||
                           (view_->Mode() == RegisterMode::Journal && (i == RegisterColumns::Out || i == RegisterColumns::In))) {
                    // drawn above
                } else if (right) {
                    theme::drawTextRight(dc, names[i], cols.x[i] + cols.w[i] - kCellPad, y);
                } else {
                    dc.DrawText(names[i], cols.x[i] + kCellPad, y);
                }
            }
        });
    }

private:
    RegisterView* view_;
};

// The inline entry row lives in RegisterEntry.cpp.

// ---------------------------------------------------------------- grid

class RegisterGrid : public wxScrolled<wxWindow> {
public:
    RegisterGrid(wxWindow* parent, RegisterView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &RegisterGrid::OnPaint, this);
        // screen readers (and UI tests) see the transactions as list items, the selected one marked
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Transactions");
            auto& it = items_[id - 1];
            if (it.kind == Item::Month) return theme::u8(tf::monthKeyLabel(it.monthKey, true)) + wxString::Format(", %d transactions", it.count);
            if (it.kind == Item::SchedHead) return wxString::Format("Scheduled, next 30 days, %d", it.count);
            if (it.kind == Item::Sched) {
                auto& s = sched_[it.sched];
                return "Scheduled " + theme::date(s.date) + ", " + s.name + ", " + (s.estimated ? wxString("about ") : wxString()) +
                       theme::moneySigned(s.amount) + ", projected balance " + theme::money(s.balance) +
                       (s.daysUntil < 0 ? wxString::Format(", %d days overdue", -s.daysUntil) : wxString());
            }
            auto& r = rows_[it.row];
            if (it.kind == Item::Editor) return wxString("Split editor");
            if (it.kind == Item::Child) {
                if (it.all) {
                    auto& sp = AllSplitsOf(r.txnId)[static_cast<size_t>(it.child)];
                    return "Line: " + view_->CategoryLabel(sp.accountId) + (sp.accountId == view_->AccountId() ? wxString(" (this account)") : wxString()) +
                           (sp.amount.cents >= 0 ? ", debit " + theme::money(sp.amount) : ", credit " + theme::money(-sp.amount)) +
                           (sp.memo.empty() ? wxString() : ", " + theme::u8(sp.memo));
                }
                return wxString("Split line");
            }
            wxString att;
            if (auto a = att_.find(r.txnId); a != att_.end())
                att = wxString::Format(", %d attachment%s", a->second.count, a->second.count == 1 ? "" : "s") +
                      (a->second.broken ? wxString(", link broken") : wxString());
            return theme::date(r.date) + ", " + theme::u8(r.payee) + ", " + theme::moneySigned(r.amount) + ", balance " + theme::money(r.balance) + att;
        };
        acc->role = [this](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1 && id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->rect = [this](int id) {
            auto& cols = view_->Columns();
            return wxRect(cols.left, (id - 1 - GetViewStart().y) * kRowH, cols.right - cols.left, kRowH);
        };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateVirtual(); Refresh(); e.Skip(); CallAfter([this] { PlaceEditor(); }); });
        for (auto evt : {wxEVT_SCROLLWIN_TOP, wxEVT_SCROLLWIN_BOTTOM, wxEVT_SCROLLWIN_LINEUP, wxEVT_SCROLLWIN_LINEDOWN, wxEVT_SCROLLWIN_PAGEUP,
                         wxEVT_SCROLLWIN_PAGEDOWN, wxEVT_SCROLLWIN_THUMBTRACK, wxEVT_SCROLLWIN_THUMBRELEASE})
            Bind(evt, [this](wxScrollWinEvent& e) { e.Skip(); CallAfter([this] { PlaceEditor(); }); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) { e.Skip(); CallAfter([this] { PlaceEditor(); }); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;  // the real mouse must not change a screenshot
            int r = ItemAt(e.GetPosition());
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            bool onMark = r >= 0 && items_[r].kind == Item::Txn && InCol(x, RegisterColumns::Cleared);
            bool onSplit = r >= 0 && items_[r].kind == Item::Txn && rows_[items_[r].row].splitCount > 2 && InCol(x, RegisterColumns::Category);
            bool onClip = r >= 0 && items_[r].kind == Item::Txn && InCol(x, RegisterColumns::Attach);
            SetCursor(wxCursor(onMark || onSplit || onClip || (r >= 0 && items_[r].kind == Item::Month) ? wxCURSOR_HAND : wxCURSOR_ARROW));
            if (r != hover_ || onMark != hoverMark_ || onClip != hoverClip_) {
                hover_ = r;
                hoverMark_ = onMark;
                hoverClip_ = onClip;
                Refresh();
            }
            // hovering a paperclip previews the attachments
            tf::Id clipTxn = onClip ? rows_[items_[r].row].txnId : tf::kNoId;
            if (clipTxn != tf::kNoId && att_.count(clipTxn)) {
                if (!HoverShownFor(clipTxn)) {
                    pendingHover_ = clipTxn;
                    pendingHoverRow_ = r;
                    hoverTimer_.StartOnce(280);
                }
            } else {
                pendingHover_ = tf::kNoId;
                hoverTimer_.Stop();
                HideHover();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (ctx_.screenshotMode) return;  // the real mouse must not change a screenshot
            hover_ = -1;
            hoverMark_ = hoverClip_ = false;
            pendingHover_ = tf::kNoId;
            hoverTimer_.Stop();
            HideHover();
            Refresh();
        });
        hoverTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
            if (pendingHover_ != tf::kNoId) ShowHover(pendingHover_, pendingHoverRow_);
        });
        // dropping files on a row attaches them to that transaction
        SetDropTarget(new GridDrop(this));
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = ItemAt(e.GetPosition());
            if (r < 0) return;
            auto& it = items_[r];
            if (it.kind == Item::Month) {
                ToggleMonth(it.monthKey);
                return;
            }
            if (it.kind == Item::SchedHead) {
                schedCollapsed_ = !schedCollapsed_;
                Rebuild();
                return;
            }
            if (it.kind == Item::Sched) {
                sel_ = r;
                Refresh();
                return;
            }
            if (it.kind == Item::Editor) return;
            SetSelItem(it.kind == Item::Child ? ParentOf(r) : r);
            if (r >= static_cast<int>(items_.size())) return;
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            if (sel_ >= 0 && items_[sel_].kind == Item::Txn && items_[sel_].row == it.row && it.kind == Item::Txn) {
                auto& row = rows_[it.row];
                if (InCol(x, RegisterColumns::Attach)) {
                    tf::Id t = row.txnId;
                    HideHover();
                    Refresh();
                    CallAfter([this, t] { view_->OpenAttachments(t); });
                    return;
                }
                if (InCol(x, RegisterColumns::Cleared)) view_->ToggleCleared(row.txnId, row.splitId);
                else if (mode_ == RegisterMode::Basic && row.splitCount > 2 && InCol(x, RegisterColumns::Category)) ToggleSplit(row.txnId);
            }
            Refresh();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = ItemAt(e.GetPosition());
            if (r < 0 || items_[r].kind == Item::Month || items_[r].kind == Item::SchedHead || items_[r].kind == Item::Editor) return;
            if (items_[r].kind == Item::Sched) {
                view_->EnterScheduled(sched_[items_[r].sched], false);
                return;
            }
            int p = items_[r].kind == Item::Child ? ParentOf(r) : r;
            auto& row = rows_[items_[p].row];
            if (mode_ == RegisterMode::Basic && row.splitCount > 2 && items_[r].kind == Item::Txn && InCol(CalcUnscrolledPosition(e.GetPosition()).x, RegisterColumns::Category))
                ToggleSplit(row.txnId);
            else view_->BeginEdit(row.txnId);
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = ItemAt(e.GetPosition());
            if (r >= 0 && items_[r].kind != Item::Month && items_[r].kind != Item::SchedHead && items_[r].kind != Item::Editor) {
                SetSelItem(items_[r].kind == Item::Child ? ParentOf(r) : r);
                Refresh();
            }
            ContextMenu(ClientToScreen(e.GetPosition()));
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            auto sel = SelectedRow();
            if (const RegisterSchedRow* sr = SelectedSched()) {
                switch (e.GetKeyCode()) {
                    case WXK_RETURN:
                    case WXK_NUMPAD_ENTER: view_->EnterScheduled(*sr, false); return;
                    case WXK_DELETE: view_->SkipScheduled(*sr); return;
                    default: break;
                }
            }
            if (e.GetKeyCode() == WXK_WINDOWS_MENU || (e.GetKeyCode() == WXK_F10 && e.ShiftDown())) {
                wxRect rr = sel_ >= 0 ? wxRect(view_->Columns().left, (sel_ - GetViewStart().y) * kRowH, 200, kRowH) : wxRect();
                ContextMenu(ClientToScreen(rr.GetBottomLeft() + wxPoint(view_->Columns().x[RegisterColumns::Payee], 0)));
                return;
            }
            switch (e.GetKeyCode()) {
                case WXK_DOWN: MoveSel(+1); break;
                case WXK_UP: MoveSel(-1); break;
                case WXK_HOME: sel_ = -1; MoveSel(+1); break;
                case WXK_END: sel_ = static_cast<int>(items_.size()); MoveSel(-1); break;
                case WXK_RIGHT:
                    if (mode_ == RegisterMode::Basic && sel && sel->splitCount > 2 && !expanded_.count(sel->txnId)) ToggleSplit(sel->txnId);
                    break;
                case WXK_LEFT:
                    if (mode_ == RegisterMode::Basic && sel && expanded_.count(sel->txnId)) ToggleSplit(sel->txnId);
                    break;
                case WXK_SPACE:
                    if (sel) view_->ToggleCleared(sel->txnId, sel->splitId);
                    break;
                case WXK_RETURN:
                    if (sel) view_->BeginEdit(sel->txnId);
                    break;
                case WXK_DELETE:
                    if (sel) view_->DeleteTxn(sel->txnId);
                    break;
                default: e.Skip();
            }
        });
    }

    void SetRows(std::vector<tf::RegisterRow> rows, const wxString& filter, RegisterStatusFilter status) {
        all_ = std::move(rows);
        std::reverse(all_.begin(), all_.end());  // newest first
        splitCache_.clear();
        allSplitCache_.clear();
        if (editTxn_ != tf::kNoId && !ctx_.ledger->transaction(editTxn_)) editTxn_ = tf::kNoId;
        ApplyFilter(filter, status);
    }

    void ApplyFilter(const wxString& filter, RegisterStatusFilter status) {
        tf::Id selTxn = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        filter_ = filter;
        status_ = status;
        rows_.clear();
        auto f = lowerW(filter.Strip(wxString::both));
        for (auto& r : all_) {
            if (status == RegisterStatusFilter::Uncleared && r.state != tf::ClearState::Uncleared) continue;
            if (status == RegisterStatusFilter::Cleared && r.state != tf::ClearState::Cleared) continue;
            if (status == RegisterStatusFilter::Reconciled && r.state != tf::ClearState::Reconciled) continue;
            if (!f.empty()) {
                wxString hay = lowerW(theme::u8(r.payee) + " " + theme::u8(r.memo) + " " + view_->CategoryLabel(r.counterId) + " " +
                                      theme::u8(r.num) + " " + theme::money(r.amount.abs()) + " " + theme::date(r.date));
                if (!hay.Contains(f)) continue;
            }
            rows_.push_back(r);
        }
        Rebuild();
        sel_ = -1;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == selTxn) sel_ = static_cast<int>(i);
    }

    int VisibleCount() const { return static_cast<int>(rows_.size()); }
    // Selects a transaction (jump from Find): opens its month, scrolls it to the middle of the
    // view. False when the current filter hides it.
    bool SelectTxn(tf::Id txnId) {
        int row = -1;
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].txnId == txnId) { row = static_cast<int>(i); break; }
        if (row < 0) return false;
        collapsed_.erase(rows_[row].date.monthKey());
        if (mode_ == RegisterMode::AutoSplit) openTxn_ = txnId;
        Rebuild();
        sel_ = -1;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == Item::Txn && items_[i].row == row) sel_ = static_cast<int>(i);
        if (sel_ >= 0) {
            // centre it once the page is laid out (it may be shown only after this call)
            CallAfter([this] {
                if (sel_ < 0) return;
                int visible = std::max(1, GetClientSize().y / kRowH);
                Scroll(0, std::max(0, sel_ - visible / 2));
                Refresh();
            });
        }
        Refresh();
        return sel_ >= 0;
    }
    void SetScheduled(std::vector<RegisterSchedRow> rows) { sched_ = std::move(rows); }
    void SetAttachments(std::map<tf::Id, tf::AttachSummary> a) { att_ = std::move(a); }
    tf::Id SelectedTxn() const { return SelectedRow() ? SelectedRow()->txnId : tf::kNoId; }
    // Screenshot state: the transaction selected and its attachments previewed as on hover.
    void DemoHover(tf::Id txnId) {
        if (!SelectTxn(txnId)) return;
        CallAfter([this, txnId] {
            CallAfter([this, txnId] { ShowHover(txnId, sel_); });
        });
    }
    void HideHover() {
        if (hoverCard_ && hoverCard_->IsShown()) hoverCard_->Hide();
    }
    const RegisterSchedRow* SelectedSched() const {
        if (sel_ < 0 || sel_ >= static_cast<int>(items_.size()) || items_[sel_].kind != Item::Sched) return nullptr;
        return &sched_[items_[sel_].sched];
    }
    void ContextMenu(const wxPoint& screenPt) {
        auto* tr = SelectedRow();
        view_->ShowRowMenu(tr ? tr->txnId : tf::kNoId, tr ? tr->splitId : tf::kNoId, SelectedSched(), screenPt);
    }
    void PlaceEditorNow() { PlaceEditor(); }
    void ScrollTop() { Scroll(0, 0); PlaceEditor(); }
    void ScrollBottom() { Scroll(0, static_cast<int>(items_.size())); PlaceEditor(); }
    void SetMode(RegisterMode m) {
        mode_ = m;
        allSplitCache_.clear();  // the order of the lines depends on the mode
        tf::Id selTxn = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        Rebuild();
        Reselect(selTxn);
    }
    // The inline editor covers the transaction's row and as many rows below as it needs.
    void BeginInline(tf::Id txnId, SplitEditor* ed) {
        editor_ = ed;
        editTxn_ = txnId;
        Rebuild();
        Reselect(txnId);
        EnsureEditorVisible();
    }
    void EndInline() {
        editTxn_ = tf::kNoId;
        Rebuild();
    }
    tf::Id InlineTxn() const { return editTxn_; }
    void EditorResized() {
        if (editTxn_ == tf::kNoId) return;
        tf::Id selTxn = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        int top = GetViewStart().y;
        Rebuild();
        Reselect(selTxn);
        Scroll(0, top);
        PlaceEditor();
        EnsureEditorVisible();
    }
    void EnsureEditorVisible() {
        int first = -1, n = 0;
        for (size_t i = 0; i < items_.size(); ++i)
            if ((items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == editTxn_) || (items_[i].kind == Item::Editor)) {
                if (first < 0) first = static_cast<int>(i);
                ++n;
            }
        if (first < 0) return;
        int top = GetViewStart().y;
        int visible = std::max(1, GetClientSize().y / kRowH);
        if (first < top) Scroll(0, first);
        else if (first + n > top + visible) Scroll(0, std::max(0, std::min(first, first + n - visible)));
        PlaceEditor();
    }
    // Expands the newest split transaction (screenshot state "split").
    void ExpandFirstSplit() {
        for (auto& r : rows_)
            if (r.splitCount > 2) {
                if (!expanded_.count(r.txnId)) ToggleSplit(r.txnId);
                return;
            }
    }

private:
    class GridDrop : public wxFileDropTarget {
    public:
        explicit GridDrop(RegisterGrid* g) : g_(g) {}
        wxDragResult OnDragOver(wxCoord x, wxCoord y, wxDragResult def) override {
            int r = g_->DropRowAt(wxPoint(x, y));
            if (r != g_->dropRow_) {
                g_->dropRow_ = r;
                g_->Refresh();
            }
            return r >= 0 ? (def == wxDragNone ? wxDragCopy : def) : wxDragNone;
        }
        void OnLeave() override {
            g_->dropRow_ = -1;
            g_->Refresh();
        }
        bool OnDropFiles(wxCoord x, wxCoord y, const wxArrayString& files) override {
            int r = g_->DropRowAt(wxPoint(x, y));
            g_->dropRow_ = -1;
            g_->Refresh();
            if (r < 0) return false;
            tf::Id t = g_->rows_[g_->items_[r].row].txnId;
            g_->sel_ = r;
            RegisterGrid* g = g_;
            g_->CallAfter([g, t, files] { attachui::AddPaths(g->ctx_, t, files); });
            return true;
        }

    private:
        RegisterGrid* g_;
    };
    int DropRowAt(const wxPoint& p) const {
        int r = ItemAt(p);
        if (r < 0) return -1;
        if (items_[r].kind == Item::Child) r = ParentOf(r);
        return items_[r].kind == Item::Txn ? r : -1;
    }
    bool HoverShownFor(tf::Id t) const { return hoverCard_ && hoverCard_->IsShown() && hoverCard_->Txn() == t; }
    void ShowHover(tf::Id txnId, int item) {
        if (item < 0 || item >= static_cast<int>(items_.size())) return;
        if (!hoverCard_) hoverCard_ = new attachui::HoverCard(this, ctx_);
        auto& cols = view_->Columns();
        int y = (item - GetViewStart().y) * kRowH;
        wxRect cell(cols.x[RegisterColumns::Attach], y, cols.w[RegisterColumns::Attach], kRowH);
        hoverCard_->ShowFor(txnId, wxRect(ClientToScreen(cell.GetPosition()), cell.GetSize()));
    }

    struct Item {
        enum Kind { Month, Txn, Child, SchedHead, Sched, Editor } kind = Txn;
        bool all = false;   // Child: one of all the lines (AutoSplit / Journal), debit / credit
        int sched = -1;     // index into sched_ (Sched)
        int row = -1;       // index into rows_ (Txn, Child)
        int child = -1;     // index into the split cache (Child)
        int monthKey = 0;   // Month
        int count = 0;      // Month: transactions in month
        tf::Money in, out;  // Month totals (out positive)
    };

    bool InCol(int x, int col) const {
        auto& cols = view_->Columns();
        return x >= cols.x[col] && x < cols.x[col] + cols.w[col];
    }

    const tf::RegisterRow* SelectedRow() const {
        if (sel_ < 0 || sel_ >= static_cast<int>(items_.size()) || items_[sel_].kind != Item::Txn) return nullptr;
        return &rows_[items_[sel_].row];
    }

    int ParentOf(int i) const {
        while (i > 0 && items_[i].kind != Item::Txn) --i;
        return i;
    }

    void MoveSel(int dir) {
        int n = static_cast<int>(items_.size());
        int i = sel_ + dir;
        while (i >= 0 && i < n && items_[i].kind != Item::Txn && items_[i].kind != Item::Sched) i += dir;
        if (i >= 0 && i < n) SetSelItem(i);
        EnsureVisible(sel_);
        Refresh();
    }
    // Selects item i; in AutoSplit the newly selected transaction opens (and the previous closes).
    void SetSelItem(int i) {
        bool changed = i != sel_;
        sel_ = i;
        if (!changed || mode_ != RegisterMode::AutoSplit) return;
        tf::Id t = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        if (t == openTxn_) return;
        openTxn_ = t;
        Rebuild();
        Reselect(t);
        // keep the opened lines in view
        if (sel_ >= 0) {
            int last = sel_;
            while (last + 1 < static_cast<int>(items_.size()) && items_[last + 1].kind == Item::Child) ++last;
            int first = GetViewStart().y, visible = std::max(1, GetClientSize().y / kRowH);
            if (last >= first + visible - 1) Scroll(0, std::max(0, std::min(sel_, last - visible + 2)));
        }
    }
    void Reselect(tf::Id txn) {
        sel_ = -1;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == txn) sel_ = static_cast<int>(i);
    }
    // Every split of a transaction: this account's first, then the debits, then the credits
    // (Auto-split: the lines on this account's side first, as the split editor lists them).
    const std::vector<tf::Split>& AllSplitsOf(tf::Id txnId) {
        auto it = allSplitCache_.find(txnId);
        if (it != allSplitCache_.end()) return it->second;
        std::vector<tf::Split> v;
        if (auto t = ctx_.ledger->transaction(txnId)) v = t->splits;
        tf::Id self = view_->AccountId();
        tf::Money own;
        for (auto& s : v)
            if (s.accountId == self) own += s.amount;
        bool debitsFirst = mode_ == RegisterMode::Journal || own.cents <= 0;
        std::stable_sort(v.begin(), v.end(), [self, debitsFirst](const tf::Split& a, const tf::Split& b) {
            bool ao = a.accountId == self, bo = b.accountId == self;
            if (ao != bo) return ao;
            return debitsFirst ? (a.amount.cents >= 0) > (b.amount.cents >= 0) : (a.amount.cents < 0) > (b.amount.cents < 0);
        });
        return allSplitCache_.emplace(txnId, std::move(v)).first->second;
    }
    // Puts the inline editor over its rows (or hides it).
    void PlaceEditor() {
        if (!editor_) return;
        int first = -1, n = 0;
        if (editTxn_ != tf::kNoId)
            for (size_t i = 0; i < items_.size(); ++i)
                if ((items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == editTxn_) || items_[i].kind == Item::Editor) {
                    if (first < 0) first = static_cast<int>(i);
                    ++n;
                }
        if (first < 0) {
            if (editor_->IsShown()) editor_->Hide();
            return;
        }
        wxPoint p = CalcScrolledPosition(wxPoint(0, first * kRowH));
        wxRect want(0, p.y, GetClientSize().x, n * kRowH);
        if (editor_->GetRect() != want) editor_->SetSize(want);
        if (!editor_->IsShown()) editor_->Show();
    }

    void ToggleMonth(int key) {
        if (collapsed_.count(key)) collapsed_.erase(key);
        else collapsed_.insert(key);
        tf::Id selTxn = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        Rebuild();
        sel_ = -1;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == selTxn) sel_ = static_cast<int>(i);
    }

    void ToggleSplit(tf::Id txnId) {
        if (expanded_.count(txnId)) expanded_.erase(txnId);
        else expanded_.insert(txnId);
        tf::Id selTxn = SelectedRow() ? SelectedRow()->txnId : tf::kNoId;
        Rebuild();
        sel_ = -1;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].kind == Item::Txn && rows_[items_[i].row].txnId == selTxn) sel_ = static_cast<int>(i);
    }

    // Other-account splits of a transaction, from this register's point of view.
    // A line's share of its side (debits or credits) among `lines`, once that side has two lines.
    static wxString ShareOf(const std::vector<tf::Split>& lines, const tf::Split& sp) {
        if (sp.amount.isZero()) return {};
        tf::Money side;
        int n = 0;
        for (auto& o : lines)
            if (!o.amount.isZero() && o.amount.isNegative() == sp.amount.isNegative()) {
                side += o.amount;
                ++n;
            }
        return n >= 2 ? theme::u8(tf::formatShare(sp.amount, side)) : wxString();
    }

    const std::vector<tf::Split>& SplitsOf(tf::Id txnId) {
        auto it = splitCache_.find(txnId);
        if (it != splitCache_.end()) return it->second;
        std::vector<tf::Split> v;
        if (auto t = ctx_.ledger->transaction(txnId))
            for (auto& s : t->splits)
                if (s.accountId != view_->AccountId()) v.push_back(s);
        return splitCache_.emplace(txnId, std::move(v)).first->second;
    }

    void Rebuild() {
        items_.clear();
        if (!sched_.empty() && status_ == RegisterStatusFilter::All) {
            Item h;
            h.kind = Item::SchedHead;
            wxString f = lowerW(filter_.Strip(wxString::both));
            std::vector<int> shown;
            for (size_t k = 0; k < sched_.size(); ++k)
                if (f.empty() || lowerW(sched_[k].name + " " + sched_[k].payee).Contains(f)) shown.push_back(static_cast<int>(k));
            for (int k : shown) {
                h.count++;
                if (sched_[k].amount.cents < 0) h.out += -sched_[k].amount;
                else h.in += sched_[k].amount;
            }
            if (!shown.empty()) {
                items_.push_back(h);
                if (!schedCollapsed_)
                    for (int k : shown) {
                        Item s;
                        s.kind = Item::Sched;
                        s.sched = k;
                        items_.push_back(s);
                    }
            }
        }
        int curMonth = -1;
        size_t monthItem = 0;
        for (size_t i = 0; i < rows_.size(); ++i) {
            auto& r = rows_[i];
            int mk = r.date.monthKey();
            if (mk != curMonth) {
                curMonth = mk;
                Item m;
                m.kind = Item::Month;
                m.monthKey = mk;
                items_.push_back(m);
                monthItem = items_.size() - 1;
            }
            auto& m = items_[monthItem];
            m.count++;
            if (r.amount.cents < 0) m.out += -r.amount;
            else m.in += r.amount;
            if (collapsed_.count(mk)) continue;
            Item t;
            t.kind = Item::Txn;
            t.row = static_cast<int>(i);
            items_.push_back(t);
            if (editor_ && editTxn_ != tf::kNoId && r.txnId == editTxn_) {
                // the editor's header sits on the transaction's own row; its lines and footer below
                for (int k = 1; k < editor_->RowsNeeded(); ++k) {
                    Item ed;
                    ed.kind = Item::Editor;
                    ed.row = static_cast<int>(i);
                    items_.push_back(ed);
                }
                continue;
            }
            if (mode_ == RegisterMode::Journal || (mode_ == RegisterMode::AutoSplit && r.txnId == openTxn_)) {
                auto& sp = AllSplitsOf(r.txnId);
                // Auto-split: the transaction's own row stands for this account's line; the lines below are the rest
                int ownLines = 0;
                for (auto& x : sp) ownLines += x.accountId == view_->AccountId() ? 1 : 0;
                for (size_t k = 0; k < sp.size(); ++k) {
                    if (mode_ == RegisterMode::AutoSplit && ownLines == 1 && k == 0) continue;
                    Item c;
                    c.kind = Item::Child;
                    c.all = true;
                    c.row = static_cast<int>(i);
                    c.child = static_cast<int>(k);
                    items_.push_back(c);
                }
                continue;
            }
            if (r.splitCount > 2 && expanded_.count(r.txnId)) {
                auto& sp = SplitsOf(r.txnId);
                for (size_t k = 0; k < sp.size(); ++k) {
                    Item c;
                    c.kind = Item::Child;
                    c.row = static_cast<int>(i);
                    c.child = static_cast<int>(k);
                    items_.push_back(c);
                }
            }
        }
        hover_ = -1;
        UpdateVirtual();
        PlaceEditor();
        Refresh();
    }

    void UpdateVirtual() { SetVirtualSize(-1, static_cast<int>(items_.size()) * kRowH + kPadBottom); }

    void EnsureVisible(int r) {
        if (r < 0) return;
        int first = GetViewStart().y;
        int visible = GetClientSize().y / kRowH;
        if (r < first) Scroll(0, r);
        else if (r >= first + visible - 1) Scroll(0, r - visible + 2);
    }

    int ItemAt(const wxPoint& p) const {
        auto u = CalcUnscrolledPosition(p);
        if (u.y < 0) return -1;
        int r = u.y / kRowH;
        return r < static_cast<int>(items_.size()) ? r : -1;
    }

    // Category cell: "Parent > Leaf" with a muted parent, transfer glyph for asset/liability
    // counter accounts, warning colour for uncategorized.
    void DrawCategory(wxDC& dc, tf::Id id, int x, int y, int width, bool muted) {
        auto& c = colors();
        auto a = ctx_.ledger->account(id);
        dc.SetFont(theme::font(Font::Body));
        if (!a) {
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(wxString(L"\x2014"), x, y);
            return;
        }
        wxColour main = muted ? c.textMuted : c.text;
        if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) {
            drawGlyph(dc, glyph::Transfer, 8.5, c.accent, x + 6, y + dc.GetCharHeight() / 2 + 1);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(main);
            theme::drawTextEllipsized(dc, theme::u8(a->name), x + 18, y, width - 18);
            return;
        }
        wxString full = theme::u8(a->fullName);
        wxString label = a->type == tf::AccountType::Equity ? full : full.AfterFirst(':');
        if (label.Lower().StartsWith("uncategorized")) {
            dc.SetTextForeground(c.warning);
            theme::drawTextEllipsized(dc, label, x, y, width);
            return;
        }
        int colon = label.Find(':', true);
        if (colon == wxNOT_FOUND) {
            dc.SetTextForeground(main);
            theme::drawTextEllipsized(dc, label, x, y, width);
            return;
        }
        wxString parent = label.Left(colon);
        parent.Replace(":", wxString(L" \x203A "));
        parent += wxString(L" \x203A ");
        wxString leaf = label.Mid(colon + 1);
        int leafW = dc.GetTextExtent(leaf).x;
        int parentW = std::min(dc.GetTextExtent(parent).x, std::max(0, width - leafW));
        dc.SetTextForeground(c.textMuted);
        if (parentW > 12) theme::drawTextEllipsized(dc, parent, x, y, parentW);
        else parentW = 0;
        dc.SetTextForeground(main);
        theme::drawTextEllipsized(dc, leaf, x + parentW, y, width - parentW);
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        auto& cols = view_->Columns();
        auto csz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        // Card body: runs to the bottom of the view.
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(cols.left, 0, cols.right - cols.left, csz.y);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left, 0, cols.left, csz.y);
        dc.DrawLine(cols.right - 1, 0, cols.right - 1, csz.y);
        if (items_.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            wxString msg = all_.empty() ? "No transactions yet. Type one in the row above and press Enter."
                                        : "No transactions match the current filter.";
            dc.DrawText(msg, cols.x[RegisterColumns::Payee] + kCellPad, 14);
            return;
        }
        DoPrepareDC(dc);
        int first = std::max(0, GetViewStart().y - 1);
        int last = std::min(static_cast<int>(items_.size()), first + csz.y / kRowH + 3);
        const wxColour hair = theme::blend(c.border, c.surface, 0.35);
        const wxColour monthBg = theme::blend(c.appBg, c.surface, 0.45);
        int textH = 0;
        {
            dc.SetFont(theme::font(Font::Body));
            textH = dc.GetCharHeight();
        }
        for (int i = first; i < last; ++i) {
            auto& it = items_[i];
            int y = i * kRowH;
            int ty = y + (kRowH - textH) / 2;
            wxRect rr(cols.left + 1, y, cols.right - cols.left - 2, kRowH);
            auto rightText = [&](const wxString& s, int col) { theme::drawTextRight(dc, s, cols.x[col] + cols.w[col] - kCellPad, ty); };

            if (it.kind == Item::SchedHead) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(i == hover_ ? theme::blend(c.accentSoft, c.border, 0.3) : theme::blend(c.accentSoft, c.surface, 0.4)));
                dc.DrawRectangle(rr);
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(rr.x, y + kRowH - 1, rr.GetRight() + 1, y + kRowH - 1);
                drawGlyph(dc, schedCollapsed_ ? glyph::ChevronRight : glyph::ChevronDown, 7, c.accent, cols.x[RegisterColumns::Date] + kCellPad + 4,
                          y + kRowH / 2);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.accent);
                int sty = y + (kRowH - dc.GetCharHeight()) / 2;
                wxString label = "Scheduled";
                dc.DrawText(label, cols.x[RegisterColumns::Date] + kCellPad + 16, sty);
                int lx = cols.x[RegisterColumns::Date] + kCellPad + 16 + dc.GetTextExtent(label).x;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString::Format("   next 30 days, %d upcoming %s   Enter enters one early, Delete skips it", it.count,
                                             it.count == 1 ? "item" : "items"),
                            lx, sty);
                dc.SetFont(theme::font(Font::SmallBold));
                if (!it.out.isZero()) {
                    dc.SetTextForeground(c.textMuted);
                    theme::drawTextRight(dc, theme::money(it.out), cols.x[RegisterColumns::Out] + cols.w[RegisterColumns::Out] - kCellPad, sty);
                }
                if (!it.in.isZero()) {
                    dc.SetTextForeground(theme::blend(c.positive, c.surface, 0.15));
                    theme::drawTextRight(dc, theme::money(it.in), cols.x[RegisterColumns::In] + cols.w[RegisterColumns::In] - kCellPad, sty);
                }
                continue;
            }
            if (it.kind == Item::Sched) {
                auto& s = sched_[it.sched];
                bool sel = i == sel_;
                if (sel || i == hover_) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(sel ? c.rowSelected : c.rowHover));
                    dc.DrawRectangle(rr);
                    if (sel) {
                        dc.SetBrush(wxBrush(c.accent));
                        dc.DrawRectangle(cols.left, y, 3, kRowH);
                    }
                }
                if (i > 0 && items_[i - 1].kind == Item::Sched) {
                    dc.SetPen(wxPen(hair));
                    dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
                }
                const wxColour faint = theme::blend(c.textMuted, c.surface, 0.25);
                wxFont italic = theme::font(Font::Body);
                italic.SetStyle(wxFONTSTYLE_ITALIC);
                dc.SetFont(italic);
                dc.SetTextForeground(s.daysUntil < 0 ? c.negative : faint);
                dc.DrawText(theme::date(s.date), cols.x[RegisterColumns::Date] + kCellPad, ty);
                drawGlyph(dc, glyph::Calendar, 8, s.daysUntil < 0 ? c.negative : c.accent, cols.x[RegisterColumns::Num] + kCellPad + 6, y + kRowH / 2);
                dc.SetFont(italic);
                dc.SetTextForeground(faint);
                theme::drawTextEllipsized(dc, s.payee.empty() ? s.name : s.payee, cols.x[RegisterColumns::Payee] + kCellPad, ty,
                                          cols.w[RegisterColumns::Payee] - 2 * kCellPad);
                int catX = cols.x[RegisterColumns::Category] + kCellPad;
                int catW = cols.w[RegisterColumns::Category] - 2 * kCellPad;
                if (s.counterId == tf::kNoId) {
                    dc.DrawText("Split", catX, ty);
                } else {
                    auto* a = ctx_.ledger->account(s.counterId);
                    wxString lbl = a ? view_->CategoryLabel(s.counterId) : wxString();
                    if (a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) lbl = "Transfer to " + theme::u8(a->name);
                    else lbl.Replace(":", wxString(L" \x203A "));
                    theme::drawTextEllipsized(dc, lbl, catX, ty, catW);
                }
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(s.daysUntil < 0 ? c.negative : c.accent);
                wxString when = s.daysUntil < 0 ? wxString::Format("Overdue %d day%s", -s.daysUntil, s.daysUntil == -1 ? "" : "s")
                                : s.daysUntil == 0 ? wxString("Due today")
                                : s.daysUntil == 1 ? wxString("Due tomorrow")
                                                   : wxString::Format("In %d days", s.daysUntil);
                dc.DrawText(when + (s.name != s.payee && !s.name.empty() ? "  " + s.name : wxString()), cols.x[RegisterColumns::Memo] + kCellPad, ty + 1);
                dc.SetFont(italic);
                wxString amt = (s.estimated ? wxString("~") : wxString()) + theme::money(s.amount.abs());
                if (s.amount.cents < 0) {
                    dc.SetTextForeground(faint);
                    rightText(amt, RegisterColumns::Out);
                } else {
                    dc.SetTextForeground(theme::blend(c.positive, c.surface, 0.35));
                    rightText(amt, RegisterColumns::In);
                }
                dc.SetTextForeground(s.balance.cents < 0 ? theme::blend(c.negative, c.surface, 0.3) : faint);
                rightText(theme::money(s.balance), RegisterColumns::Balance);
                continue;
            }
            if (it.kind == Item::Month) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(i == hover_ ? theme::blend(monthBg, c.border, 0.3) : monthBg));
                dc.DrawRectangle(rr);
                dc.SetPen(wxPen(c.border));
                if (i > 0) dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
                dc.DrawLine(rr.x, y + kRowH - 1, rr.GetRight() + 1, y + kRowH - 1);
                bool collapsed = collapsed_.count(it.monthKey) > 0;
                drawGlyph(dc, collapsed ? glyph::ChevronRight : glyph::ChevronDown, 7, c.textMuted, cols.x[RegisterColumns::Date] + kCellPad + 4,
                          y + kRowH / 2);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.text);
                wxString label = theme::u8(tf::monthKeyLabel(it.monthKey, true));
                int sty = y + (kRowH - dc.GetCharHeight()) / 2;
                dc.DrawText(label, cols.x[RegisterColumns::Date] + kCellPad + 16, sty);
                int lx = cols.x[RegisterColumns::Date] + kCellPad + 16 + dc.GetTextExtent(label).x;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString::Format("   %d transaction%s", it.count, it.count == 1 ? "" : "s"), lx, sty);
                dc.SetFont(theme::font(Font::SmallBold));
                if (!it.out.isZero()) {
                    dc.SetTextForeground(c.textMuted);
                    theme::drawTextRight(dc, theme::money(it.out), cols.x[RegisterColumns::Out] + cols.w[RegisterColumns::Out] - kCellPad, sty);
                }
                if (!it.in.isZero()) {
                    dc.SetTextForeground(theme::blend(c.positive, c.surface, 0.15));
                    theme::drawTextRight(dc, theme::money(it.in), cols.x[RegisterColumns::In] + cols.w[RegisterColumns::In] - kCellPad, sty);
                }
                continue;
            }

            if (it.kind == Item::Editor) continue;
            auto& r = rows_[it.row];
            if (it.kind == Item::Txn && editor_ && r.txnId == editTxn_ && editTxn_ != tf::kNoId) continue;
            bool selected = sel_ >= 0 && ParentOf(i) == sel_ && (i == sel_ || it.kind == Item::Child);
            if (selected || i == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(selected ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(rr);
                if (selected && i == sel_) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(cols.left, y, 3, kRowH);
                }
            }
            if (i > 0 && items_[i - 1].kind != Item::Month && it.kind != Item::Child) {
                dc.SetPen(wxPen(hair));
                dc.DrawLine(rr.x, y, rr.GetRight() + 1, y);
            }

            if (it.kind == Item::Child && it.all) {
                auto& sp = AllSplitsOf(r.txnId)[static_cast<size_t>(it.child)];
                if (!selected && i != hover_) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(theme::blend(c.surface, c.appBg, 0.45)));
                    dc.DrawRectangle(rr);
                }
                int cx = cols.x[RegisterColumns::Payee] + kCellPad + 6;
                dc.SetPen(wxPen(c.borderStrong));
                bool lastChild = i + 1 >= static_cast<int>(items_.size()) || items_[i + 1].kind != Item::Child;
                dc.DrawLine(cx, y - 2, cx, lastChild ? y + kRowH / 2 : y + kRowH);
                dc.DrawLine(cx, y + kRowH / 2, cx + 8, y + kRowH / 2);
                bool self = sp.accountId == view_->AccountId();
                bool journal = mode_ == RegisterMode::Journal;
                bool credit = sp.amount.cents < 0;
                // journal: debits first, credits a step to the right, as a journal reads
                int ax = cx + 14 + (credit && journal ? 18 : 0);
                if (self) {
                    auto* a = ctx_.ledger->account(sp.accountId);
                    drawGlyph(dc, glyph::Transfer, 8.5, c.accent, ax + 6, ty + textH / 2 + 1);
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(c.text);
                    theme::drawTextEllipsized(dc, a ? theme::u8(a->name) : wxString(), ax + 18, ty, cols.x[RegisterColumns::Memo] - ax - 30);
                } else {
                    DrawCategory(dc, sp.accountId, ax, ty, cols.x[RegisterColumns::Memo] - ax - kCellPad, false);
                }
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                if (!sp.memo.empty() && sp.memo != r.memo)
                    theme::drawTextEllipsized(dc, theme::u8(sp.memo), cols.x[RegisterColumns::Memo] + kCellPad, ty, cols.w[RegisterColumns::Memo] - 2 * kCellPad);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(self ? c.text : c.textMuted);
                // journal: credit under Payment, debit under Deposit; Auto-split reads as this
                // account does (a category paid for from it under Payment, like its own line)
                tf::Money shown = journal || self ? sp.amount : -sp.amount;
                if (shown.cents < 0) rightText(theme::money(-shown), RegisterColumns::Out);
                else rightText(theme::money(shown), RegisterColumns::In);
                dc.SetTextForeground(c.textMuted);
                // Auto-split: shares among the lines shown (this account's own line is the row above)
                int ownLines = 0;
                for (auto& x : AllSplitsOf(r.txnId)) ownLines += x.accountId == view_->AccountId() ? 1 : 0;
                bool ownShown = journal || ownLines != 1;
                rightText(ShareOf(ownShown ? AllSplitsOf(r.txnId) : SplitsOf(r.txnId), sp), RegisterColumns::Balance);
                if (sp.state != tf::ClearState::Uncleared) {
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(sp.state == tf::ClearState::Reconciled ? c.positive : c.textFaint);
                    wxString m = sp.state == tf::ClearState::Reconciled ? "R" : "C";
                    auto msz = dc.GetTextExtent(m);
                    dc.DrawText(m, cols.x[RegisterColumns::Cleared] + (cols.w[RegisterColumns::Cleared] - msz.x) / 2, y + (kRowH - msz.y) / 2);
                }
                continue;
            }
            if (it.kind == Item::Child) {
                auto& sp = SplitsOf(r.txnId)[it.child];
                if (!selected && i != hover_) {
                    // faint band: these lines break the parent's amount down; they are not
                    // separate movements of money in this account
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(theme::blend(c.surface, c.appBg, 0.45)));
                    dc.DrawRectangle(rr);
                }
                int cx = cols.x[RegisterColumns::Category] + kCellPad + 6;
                dc.SetPen(wxPen(c.borderStrong));
                bool lastChild = i + 1 >= static_cast<int>(items_.size()) || items_[i + 1].kind != Item::Child;
                dc.DrawLine(cx, y - 2, cx, lastChild ? y + kRowH / 2 : y + kRowH);
                dc.DrawLine(cx, y + kRowH / 2, cx + 8, y + kRowH / 2);
                DrawCategory(dc, sp.accountId, cx + 14, ty, cols.w[RegisterColumns::Category] - kCellPad - 26, true);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                if (sp.memo != r.memo)
                    theme::drawTextEllipsized(dc, theme::u8(sp.memo), cols.x[RegisterColumns::Memo] + kCellPad, ty,
                                          cols.w[RegisterColumns::Memo] - 2 * kCellPad);
                tf::Money effect = -sp.amount;  // what this line contributes to this account
                dc.SetTextForeground(c.textMuted);
                if (effect.cents < 0) rightText(theme::money(-effect), RegisterColumns::Out);
                else rightText(theme::money(effect), RegisterColumns::In);
                rightText(ShareOf(SplitsOf(r.txnId), sp), RegisterColumns::Balance);
                continue;
            }

            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::date(r.date), cols.x[RegisterColumns::Date] + kCellPad, ty);
            theme::drawTextEllipsized(dc, theme::u8(r.num), cols.x[RegisterColumns::Num] + kCellPad, ty,
                                      cols.w[RegisterColumns::Num] - kCellPad - 4);
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(r.payee), cols.x[RegisterColumns::Payee] + kCellPad, ty,
                                      cols.w[RegisterColumns::Payee] - 2 * kCellPad);
            int catX = cols.x[RegisterColumns::Category] + kCellPad;
            int catW = cols.w[RegisterColumns::Category] - 2 * kCellPad;
            bool linesShown = i + 1 < static_cast<int>(items_.size()) && items_[i + 1].kind == Item::Child && items_[i + 1].all;
            if (linesShown && r.splitCount > 2) {
                drawGlyph(dc, glyph::ChevronDown, 7, c.accent, catX + 5, y + kRowH / 2);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.accent);
                dc.DrawText("Split", catX + 16, ty);
                int sx = catX + 16 + dc.GetTextExtent("Split").x;
                dc.SetTextForeground(c.textMuted);
                int shown = 0;  // the lines listed below (Auto-split leaves out this account's own)
                for (int k = i + 1; k < static_cast<int>(items_.size()) && items_[k].kind == Item::Child; ++k) ++shown;
                dc.DrawText(wxString::Format(L"  %d lines", shown), sx, ty);
            } else if (r.splitCount > 2) {
                bool open = expanded_.count(r.txnId) > 0;
                drawGlyph(dc, open ? glyph::ChevronDown : glyph::ChevronRight, 7, c.accent, catX + 5, y + kRowH / 2);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.accent);
                dc.DrawText("Split", catX + 16, ty);
                int sx = catX + 16 + dc.GetTextExtent("Split").x;
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString::Format(L"  %d categories", r.splitCount - 1), sx, ty);
            } else {
                DrawCategory(dc, r.counterId, catX, ty, catW, false);
            }
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, theme::u8(r.memo), cols.x[RegisterColumns::Memo] + kCellPad, ty,
                                      cols.w[RegisterColumns::Memo] - 2 * kCellPad);
            dc.SetFont(theme::font(Font::Numeric));
            if (r.amount.cents < 0) {
                dc.SetTextForeground(c.text);
                rightText(theme::money(-r.amount), RegisterColumns::Out);
            } else {
                dc.SetTextForeground(c.positive);
                rightText(theme::money(r.amount), RegisterColumns::In);
            }
            drawClearMark(dc, r.state, cols.x[RegisterColumns::Cleared] + cols.w[RegisterColumns::Cleared] / 2, y + kRowH / 2,
                          i == hover_ && hoverMark_);
            {
                // paperclip: how many attachments (red when a linked file is missing); a faint one on
                // hover invites attaching
                int cx = cols.x[RegisterColumns::Attach] + cols.w[RegisterColumns::Attach] / 2;
                auto a = att_.find(r.txnId);
                if (a != att_.end()) {
                    bool hot = i == hover_ && hoverClip_;
                    wxColour col = a->second.broken ? c.negative : hot ? theme::blend(c.accent, c.text, 0.2) : c.accent;
                    if (hot) theme::fillRoundRect(dc, wxRect(cx - 17, y + 4, 34, kRowH - 8), 6, theme::blend(c.accentSoft, c.surface, 0.2));
                    int n = a->second.count;
                    int gx = n > 1 ? cx - 6 : cx;
                    drawGlyph(dc, a->second.broken ? glyph::Warning : glyph::Attach, a->second.broken ? 9 : 10.5, col, gx, y + kRowH / 2);
                    if (n > 1) {
                        dc.SetFont(theme::font(Font::SmallBold));
                        dc.SetTextForeground(col);
                        wxString cnt = wxString::Format("%d", n);
                        dc.DrawText(cnt, gx + 8, y + (kRowH - dc.GetCharHeight()) / 2);
                    }
                } else if (i == hover_ && !IsClosedView()) {
                    drawGlyph(dc, glyph::Attach, 9, hoverClip_ ? c.accent : c.borderStrong, cx, y + kRowH / 2);
                }
            }
            if (i == dropRow_) {
                // a file dragged over this row
                wxRect dr(cols.left + 2, y + 1, cols.right - cols.left - 4, kRowH - 2);
                dc.SetPen(wxPen(c.accent, 2, wxPENSTYLE_SHORT_DASH));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRoundedRectangle(dr, 5);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.accent);
                wxString msg = "Drop to attach to " + theme::u8(r.payee);
                theme::drawTextRight(dc, msg, cols.x[RegisterColumns::Attach] - 8, y + (kRowH - dc.GetCharHeight()) / 2);
            }
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(r.balance.cents < 0 ? c.negative : c.text);
            rightText(theme::money(r.balance), RegisterColumns::Balance);
        }
        // Closing hairline under the last item.
        int endY = static_cast<int>(items_.size()) * kRowH;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left + 1, endY, cols.right - 1, endY);
    }

    static constexpr int kPadBottom = 24;
    RegisterView* view_;
    AppContext& ctx_;
    std::vector<tf::RegisterRow> all_, rows_;
    std::vector<RegisterSchedRow> sched_;
    bool schedCollapsed_ = false;
    std::vector<Item> items_;
    std::set<tf::Id> expanded_;
    std::set<int> collapsed_;
    std::map<tf::Id, std::vector<tf::Split>> splitCache_;
    std::map<tf::Id, std::vector<tf::Split>> allSplitCache_;
    RegisterMode mode_ = RegisterMode::Basic;
    tf::Id openTxn_ = tf::kNoId;   // AutoSplit: the transaction shown open
    tf::Id editTxn_ = tf::kNoId;   // inline editor on this transaction
    SplitEditor* editor_ = nullptr;
    wxString filter_;
    RegisterStatusFilter status_ = RegisterStatusFilter::All;
    int hover_ = -1, sel_ = -1;
    bool hoverMark_ = false;
    bool hoverClip_ = false;
    bool IsClosedView() const {
        auto* a = ctx_.ledger->account(view_->AccountId());
        return a && a->hidden;
    }
    std::map<tf::Id, tf::AttachSummary> att_;
    attachui::HoverCard* hoverCard_ = nullptr;
    wxTimer hoverTimer_;
    tf::Id pendingHover_ = tf::kNoId;
    int pendingHoverRow_ = -1;
    int dropRow_ = -1;
};

// ---------------------------------------------------------------- view

RegisterView::RegisterView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    summary_ = new RegisterSummary(this);
    s->Add(summary_, 0, wxEXPAND);
    payBtn_ = summary_->pay = new FlatButton(summary_, "Pay card", ButtonStyle::Secondary);
    payBtn_->onClick = [this] { PayAccount(); };
    payBtn_->Hide();

    auto* bar = bar_ = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, kToolbarH));
    bar->SetBackgroundColour(colors().appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    status_ = new SegmentedControl(bar, {"All", "Uncleared", "Cleared", "Reconciled"});
    status_->onChange = [this](int) { Refilter(); };
    modeToggle_ = new RegisterModeToggle(bar);
    modeToggle_->onChange = [this](int m) { SetMode(static_cast<RegisterMode>(m)); };
    search_ = new RegisterSearchBox(bar);
    search_->Text()->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Refilter(); e.Skip(); });
    schedBtn_ = new FlatButton(bar, "Scheduled", ButtonStyle::Ghost);
    schedBtn_->onClick = [this] { SetShowScheduled(!ShowScheduled()); };
    printChecks_ = new FlatButton(bar, "Print checks", ButtonStyle::Ghost);
    printChecks_->SetToolTip("Print the checks marked \"Print\" (Ctrl+K)");
    printChecks_->onClick = [this] { checkui::PrintChecks(this, ctx_, account_); };
    printChecks_->Hide();
    exportBtn_ = new FlatButton(bar, "Export", ButtonStyle::Ghost);
    exportBtn_->SetAccessibleName("Export this register (Ctrl+E)");
    exportBtn_->SetToolTip("CSV, PDF or a web page (Ctrl+E); Ctrl+P prints");
    exportBtn_->onClick = [this] {
        tf::TableDoc d;
        if (BuildExportDoc(d)) exportui::ExportDoc(this, ctx_, &d);
    };
    attachBtn_ = new FlatButton(bar, L"Attach\x2026", ButtonStyle::Ghost);
    attachBtn_->SetAccessibleName("Attach a receipt to the selected transaction (Ctrl+Shift+A)");
    attachBtn_->SetToolTip("Attach receipts or documents to the selected transaction (Ctrl+Shift+A); or drop files on its row");
    attachBtn_->onClick = [this] {
        tf::Id t = SelectedTransaction();
        if (t == tf::kNoId) {
            if (ctx_.setStatus) ctx_.setStatus("Select a transaction first, then Attach (or drop files on its row).");
            wxBell();
            return;
        }
        OpenAttachments(t);
    };
    auto* rec = rec_ = new FlatButton(bar, "Reconcile", ButtonStyle::Secondary);
    rec->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, account_}); };
    auto* add = add_ = new FlatButton(bar, "+ New transaction", ButtonStyle::Primary);
    add->onClick = [this] { NewTransaction(); };
    // One entry that shows in both registers (paying a card from checking, moving savings). The
    // entry row does the same when its Category names an account ("Transfer : Savings").
    transferBtn_ = new FlatButton(bar, "Transfer", ButtonStyle::Secondary);
    transferBtn_->SetAccessibleName("Transfer money to or from another account (Ctrl+Shift+M)");
    transferBtn_->SetToolTip("Move money between your accounts in one entry, e.g. pay a credit card from checking (Ctrl+Shift+M)");
    transferBtn_->onClick = [this] { Transfer(); };
    bs->Add(status_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin);
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->Add(modeToggle_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
    bs->AddStretchSpacer(1);
    bs->Add(printChecks_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(attachBtn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(exportBtn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(schedBtn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bs->Add(rec, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(transferBtn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(add, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin);
    bar->SetSizer(bs);
    // FitToolbar() fits the buttons to the window; never let them widen the view past it
    bar->SetMinSize(wxSize(200, kToolbarH));
    s->Add(bar, 0, wxEXPAND);

    colHeader_ = new RegisterColumnHeader(this, this);
    s->Add(colHeader_, 0, wxEXPAND | wxTOP, 4);
    entry_ = new RegisterEntryRow(this, this, ctx);
    s->Add(entry_, 0, wxEXPAND);
    newSplit_ = new SplitEditor(this, this, ctx, false);
    newSplit_->Hide();
    s->Add(newSplit_, 0, wxEXPAND | wxTOP, 4);
    grid_ = new RegisterGrid(this, this, ctx);
    s->Add(grid_, 1, wxEXPAND);
    gridEditor_ = new SplitEditor(grid_, this, ctx, true);
    gridEditor_->Hide();
    SetSizer(s);
    newSplit_->onSizeChanged = [this] { LayoutNewSplit(); };
    newSplit_->onSaved = [this](tf::Id id) {
        newSplit_->StartNew();
        LayoutNewSplit();
        grid_->SelectTxn(id);
        newSplit_->FocusPayee();
    };
    newSplit_->onCancel = [this] {
        newSplit_->StartNew();
        LayoutNewSplit();
        grid_->SetFocus();
    };
    gridEditor_->onSizeChanged = [this] { grid_->EditorResized(); };
    gridEditor_->onSaved = [this](tf::Id id) { EndInline(id); };
    gridEditor_->onCancel = [this] { EndInline(grid_->InlineTxn()); };
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        cols_.layout(e.GetSize().x);
        e.Skip();
        CallAfter([this] { OnSizeChanged(); });
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'F' && e.ControlDown() && !e.ShiftDown()) {
            search_->Text()->SetFocus();
            search_->Text()->SelectAll();
            return;
        }
        e.Skip();
    });
}

void RegisterView::LayoutNewSplit() {
    newSplit_->SetMinSize(wxSize(-1, newSplit_->HeightNeeded() + 10));
    Layout();
    newSplit_->Refresh();
}

void RegisterView::ShowEntryForMode() {
    bool closed = IsClosed();
    bool split = mode_ != RegisterMode::Basic;
    bool editingInline = grid_->InlineTxn() != tf::kNoId;
    bool showEntry = !closed && !split;
    bool showSplit = !closed && split && !editingInline;
    bool changed = entry_->IsShown() != showEntry || newSplit_->IsShown() != showSplit;
    entry_->Show(showEntry);
    newSplit_->Show(showSplit);
    if (showSplit) newSplit_->SetMinSize(wxSize(-1, newSplit_->HeightNeeded() + 10));
    if (changed) Layout();
}

void RegisterView::SetMode(RegisterMode m, bool remember) {
    if (remember && account_ != tf::kNoId) ctx_.ledger->setMeta("register_mode:" + std::to_string(account_), std::to_string(static_cast<int>(m)));
    bool was = mode_ != RegisterMode::Basic;
    mode_ = m;
    if (newSplit_) newSplit_->SyncMode();
    if (gridEditor_) gridEditor_->SyncMode();
    modeToggle_->SetSelection(static_cast<int>(m));
    grid_->SetMode(m);
    if (!was && m != RegisterMode::Basic) newSplit_->StartNew();
    ShowEntryForMode();
    colHeader_->Refresh();
    if (ctx_.setStatus) {
        const char* what[] = {"Basic ledger: one line per transaction.", "Auto-split: the selected transaction shows all its lines; Enter edits them.",
                              "Transaction journal: every transaction shows all its lines as debits and credits; Enter edits one."};
        ctx_.setStatus(wxString(what[static_cast<int>(m)]) + "  (View menu, Ctrl+Shift+1 / 2 / 3; remembered for this account)");
    }
}

void RegisterView::NewTransaction() {
    if (RefuseIfClosed()) return;
    if (grid_->InlineTxn() != tf::kNoId) EndInline(grid_->InlineTxn());
    if (mode_ != RegisterMode::Basic) {
        newSplit_->StartNew();
        ShowEntryForMode();
        LayoutNewSplit();
        newSplit_->FocusPayee();
        return;
    }
    entry_->Clear();
    entry_->FocusPayee();
}

void RegisterView::Transfer() {
    if (RefuseIfClosed()) return;
    SelectAfterTransfer(xferui::Transfer(this, ctx_, account_));
}

void RegisterView::PayAccount() {
    if (RefuseIfClosed()) return;
    SelectAfterTransfer(xferui::Pay(this, ctx_, account_));
}

void RegisterView::SelectAfterTransfer(tf::Id txnId) {
    if (txnId == tf::kNoId) return;
    if (grid_->InlineTxn() != tf::kNoId) EndInline(grid_->InlineTxn());
    auto t = ctx_.ledger->transaction(txnId);
    if (t && !t->amountFor(account_).isZero()) {
        grid_->SelectTxn(txnId);
        grid_->SetFocus();
    }
}

// Fits the toolbar to the window. The search box gives up a little width first, then the buttons
// with a menu equivalent give way, from the least used: Attach (Edit > Attach File, Ctrl+Shift+A),
// Export (Ctrl+E), Show scheduled (View menu), then "+ New transaction" shortens to "+ New", the
// view-mode toggle goes (View menu, Ctrl+Shift+1/2/3) and last Reconcile (Ctrl+R). Search, the
// status filter, Transfer and New stay.
void RegisterView::FitToolbar() {
    if (!bar_) return;
    const int avail = bar_->GetClientSize().x;
    if (avail <= 0) return;
    auto bw = [](wxWindow* w) { return w->GetBestSize().x; };
    bool closed = IsClosed();
    if (add_->LabelText() != "+ New transaction") add_->SetLabelText("+ New transaction");
    constexpr int kSearchW = 172, kSearchNarrowW = 150;
    // always there: margins, status filter, search, (Transfer, New)
    int need = kMargin + bw(status_) + 12 + kSearchW + kMargin + 4;
    if (!closed) need += bw(transferBtn_) + 8 + bw(add_);
    if (printChecks_->IsShown()) need += bw(printChecks_) + 4;
    struct Opt {
        wxWindow* w;
        int extra;
        bool show = true;
    };
    // in the order they give way
    Opt opts[] = {{attachBtn_, 4}, {exportBtn_, 4}, {schedBtn_, 4}, {nullptr, 0}, {modeToggle_, 10}, {rec_, 8}};
    int total = need;
    for (auto& o : opts)
        if (o.w && (o.w != rec_ || !closed)) total += bw(o.w) + o.extra;
    // first the search box gives up a little width
    int searchW = total > avail ? kSearchNarrowW : kSearchW;
    total -= kSearchW - searchW;
    if (search_->GetMinSize().x != searchW) {
        search_->SetMinSize(wxSize(searchW, 34));
        search_->SetSize(wxSize(searchW, 34));
    }
    for (auto& o : opts) {
        if (total <= avail) break;
        if (!o.w) {
            // shorten the primary button
            if (closed) continue;
            int before = bw(add_);
            add_->SetLabelText("+ New");
            total -= before - bw(add_);
            continue;
        }
        if (o.w == rec_ && closed) continue;
        o.show = false;
        total -= bw(o.w) + o.extra;
    }
    for (auto& o : opts)
        if (o.w) o.w->Show(o.show && (o.w != rec_ || !closed));
    add_->SetAccessibleName(add_->LabelText() == "+ New" ? "New transaction" : "");
    bar_->Layout();
}

void RegisterView::EditInline(tf::Id txnId) {
    if (RefuseIfClosed()) return;
    if (!gridEditor_->Load(txnId)) return;
    grid_->BeginInline(txnId, gridEditor_);
    ShowEntryForMode();
    gridEditor_->FocusPayee();
}

void RegisterView::EndInline(tf::Id select) {
    grid_->EndInline();
    gridEditor_->Hide();
    ShowEntryForMode();
    if (mode_ != RegisterMode::Basic) {
        newSplit_->StartNew();
        LayoutNewSplit();
    }
    if (select != tf::kNoId) grid_->SelectTxn(select);
    grid_->SetFocus();
}

void RegisterView::OnSizeChanged() {
    FitToolbar();
    cols_.layout(GetClientSize().x);
    summary_->Refresh();
    colHeader_->Refresh();
    entry_->SendSizeEvent();
    entry_->Refresh();
    newSplit_->SendSizeEvent();
    newSplit_->Refresh();
    grid_->Refresh();
    grid_->PlaceEditorNow();
    gridEditor_->SendSizeEvent();
}

tf::Date RegisterView::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

bool RegisterView::BuildExportDoc(tf::TableDoc& out) const {
    if (!ctx_.ledger->account(account_)) return false;
    out = tf::docFromRegister(*ctx_.ledger, account_);
    return true;
}

wxString RegisterView::Title() const {
    auto a = ctx_.ledger->account(account_);
    return a ? theme::u8(a->name) : wxString("Register");
}

bool RegisterView::IsCreditCard() const {
    auto a = ctx_.ledger->account(account_);
    return a && a->kind == tf::AccountKind::CreditCard;
}

wxString RegisterView::CategoryLabel(tf::Id id) const {
    auto a = ctx_.ledger->account(id);
    if (!a) return wxString();
    auto full = theme::u8(a->fullName);
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return "Transfer : " + theme::u8(a->name);
    if (a->type == tf::AccountType::Equity) return full;
    return full.AfterFirst(':');
}

tf::Id RegisterView::CategoryFromLabel(const wxString& s) const {
    wxString key = s.Lower().Trim().Trim(false);
    auto it = categoryByLabel_.find(key);
    if (it != categoryByLabel_.end()) return it->second;
    if (wxString rest; key.StartsWith("transfer", &rest)) {
        rest = rest.Trim(false);
        if (rest.StartsWith(":")) rest = rest.Mid(1).Trim(false);
        it = categoryByLabel_.find("transfer : " + rest);
        if (it != categoryByLabel_.end()) return it->second;
    }
    return tf::kNoId;
}

bool RegisterView::IsTransferText(const wxString& s) { return s.Lower().Trim(false).StartsWith("transfer"); }

void RegisterView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && req.accountId != account_) {
        if (grid_->InlineTxn() != tf::kNoId) {
            grid_->EndInline();
            gridEditor_->Hide();
        }
        account_ = req.accountId;
        search_->ChangeValue("");
        status_->SetSelection(0);
        std::string m = ctx_.ledger->meta("register_mode:" + std::to_string(account_), "0");
        int mi = std::atoi(m.c_str());
        mode_ = mi >= 0 && mi <= 2 ? static_cast<RegisterMode>(mi) : RegisterMode::Basic;
        modeToggle_->SetSelection(static_cast<int>(mode_));
        grid_->SetMode(mode_);
        Reload();
        grid_->ScrollTop();
    }
    if (req.txnId != tf::kNoId) {
        if (!grid_->SelectTxn(req.txnId)) {
            // the search box or status filter hides it: show everything, then select it
            search_->ChangeValue("");
            status_->SetSelection(0);
            Refilter();
            grid_->SelectTxn(req.txnId);
        }
        grid_->SetFocus();
    }
}

void RegisterView::Refilter() {
    grid_->ApplyFilter(search_->GetValue(), static_cast<RegisterStatusFilter>(status_->Selection()));
}

void RegisterView::Reload() {
    categoryChoices_.clear();
    categoryByLabel_.clear();
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || a.id == account_ || a.parentId == tf::kNoId) continue;
        if (a.kind == tf::AccountKind::Security) continue;  // holdings move only through investment actions
        auto label = CategoryLabel(a.id);
        categoryChoices_.Add(label);
        categoryByLabel_[label.Lower()] = a.id;
    }
    if (account_ == tf::kNoId) return;
    cols_.layout(GetClientSize().x);
    auto rows = ctx_.ledger->registerRows(account_);
    UpdateSummary(rows);
    {
        int toPrint = 0;
        for (auto& r : rows)
            if (tf::isToPrint(r.num) && r.amount.cents < 0) ++toPrint;
        printChecks_->SetLabelText(wxString::Format("Print checks (%d)", toPrint));
        printChecks_->SetAccessibleName(wxString::Format("Print %d checks (Ctrl+K)", toPrint));
        if (printChecks_->IsShown() != (toPrint > 0)) printChecks_->Show(toPrint > 0);
        printChecks_->GetParent()->Layout();
    }
    {
        std::vector<RegisterSchedRow> sr;
        bool on = ShowScheduled();
        schedBtn_->SetLabelText(on ? "Hide scheduled" : "Show scheduled");
        schedBtn_->SetAccessibleName(on ? "Hide scheduled transactions" : "Show scheduled transactions");
        schedBtn_->GetParent()->Layout();
        if (on && !IsClosed()) {
            auto& L = *ctx_.ledger;
            tf::Date today = Today();
            tf::Money bal = L.balance(account_);
            std::map<tf::Id, tf::Schedule> byId;
            for (auto& s : tf::listSchedules(L)) byId[s.id] = s;
            for (auto& f : tf::forecast(L, today, today.addDays(30))) {
                auto it = f.effects.find(account_);
                if (it == f.effects.end() || it->second.isZero()) continue;
                auto& s = byId[f.scheduleId];
                RegisterSchedRow r;
                r.scheduleId = f.scheduleId;
                r.occ = f.occ;
                r.date = f.date;
                r.amount = it->second;
                bal += it->second;
                r.balance = bal;
                r.name = theme::u8(s.name);
                r.payee = theme::u8(s.payee);
                r.estimated = s.estimated;
                r.daysUntil = f.date.toDays() - today.toDays();
                if (s.accountId == account_) r.counterId = s.loan.active() ? tf::kNoId : s.counterId();
                else r.counterId = s.accountId;  // the other side of a transfer
                sr.push_back(r);
            }
            std::reverse(sr.begin(), sr.end());  // newest first, like the register
        }
        grid_->SetScheduled(std::move(sr));
    }
    grid_->SetAttachments(tf::attachmentSummaries(*ctx_.ledger));
    grid_->SetRows(std::move(rows), search_->GetValue(), static_cast<RegisterStatusFilter>(status_->Selection()));
    entry_->Reset();
    newSplit_->Relayout();
    if (!newSplit_->HasFocusInside()) newSplit_->StartNew();
    if (grid_->InlineTxn() != tf::kNoId) gridEditor_->Relayout();
    else if (gridEditor_->IsShown()) gridEditor_->Hide();
    // A closed account keeps its history readable but takes no new postings: no entry row,
    // no "+ New transaction", no reconcile until it is reopened.
    bool closed = IsClosed();
    if (add_->IsShown() == closed) {
        add_->Show(!closed);
        rec_->Show(!closed);
        transferBtn_->Show(!closed);
        add_->GetParent()->Layout();
    }
    {
        // a card or loan pays from its header: Pay card / Make payment
        auto* a = ctx_.ledger->account(account_);
        bool pay = a && !closed && tf::isPayable(*a) && tf::isTransferAccount(*ctx_.ledger, *a);
        if (pay) {
            wxString label = xferui::PayLabel(*a);
            payBtn_->SetLabelText(label);
            payBtn_->SetAccessibleName(label + " " + theme::u8(a->name) + ": transfer the amount owed from a bank account");
            payBtn_->SetToolTip(wxString::Format("Pay %s from a bank account in one entry (amount owed %s)", theme::u8(a->name),
                                                 theme::money(tf::amountOwed(*ctx_.ledger, account_))));
        }
        payBtn_->Show(pay);
        summary_->Refresh();
    }
    FitToolbar();
    ShowEntryForMode();
    Layout();
    colHeader_->Refresh();
}

bool RegisterView::IsClosed() const {
    auto a = ctx_.ledger->account(account_);
    return a && a->hidden;
}

bool RegisterView::RefuseIfClosed() {
    if (!IsClosed()) return false;
    if (ctx_.setStatus) ctx_.setStatus("This account is closed. Reopen it (Accounts view, right-click > Reopen) to change its transactions.");
    wxBell();
    return true;
}

void RegisterView::UpdateSummary(const std::vector<tf::RegisterRow>& rowsAsc) {
    auto a = ctx_.ledger->account(account_);
    if (!a) return;
    RegisterSummaryData d;
    d.name = theme::u8(a->name);
    switch (a->kind) {
        case tf::AccountKind::Bank: d.kind = "Bank account"; break;
        case tf::AccountKind::CreditCard: d.kind = "Credit card"; break;
        case tf::AccountKind::Cash: d.kind = "Cash"; break;
        case tf::AccountKind::Investment: d.kind = "Investment"; break;
        case tf::AccountKind::Loan: d.kind = "Loan"; break;
        default: d.kind = theme::u8(tf::accountTypeName(a->type)); break;
    }
    if (a->hidden) d.kind += L" Â· Closed (read-only)";
    if (!a->number.empty()) d.kind += L" Â· " + theme::u8(tf::maskAccountNumber(a->number));
    d.balance = ctx_.ledger->balance(account_);
    d.cs = tf::creditStatus(*a, ctx_.ledger->balance(account_, std::nullopt, false));
    d.credit = d.cs.hasLimit || d.cs.hasApr;
    d.aprDate = a->aprDate;
    d.cleared = ctx_.ledger->reconciledBalance(account_, true);
    d.reconciled = ctx_.ledger->reconciledBalance(account_);
    d.unclearedAmt = d.balance - d.cleared;
    tf::Date today = Today();
    int curMonth = today.monthKey();
    tf::Date lastRec;
    for (auto& r : rowsAsc) {
        if (r.state == tf::ClearState::Uncleared) d.unclearedCount++;
        if (r.state == tf::ClearState::Reconciled && r.date > lastRec) lastRec = r.date;
        if (r.date.monthKey() == curMonth) {
            if (r.amount.cents < 0) d.monthOut += -r.amount;
            else d.monthIn += r.amount;
        }
    }
    if (auto lr = ctx_.ledger->lastReconciliation(account_)) lastRec = lr->first;
    d.reconciledThrough = lastRec;
    d.monthName = theme::u8(tf::monthKeyLabel(curMonth, true)).BeforeFirst(' ');

    // Daily end-of-day balance over the last 12 months (or since the first transaction).
    if (!rowsAsc.empty()) {
        tf::Date start = today.addMonths(-12).addDays(1);
        if (rowsAsc.front().date > start) start = rowsAsc.front().date;
        int days = today.toDays() - start.toDays() + 1;
        if (days >= 2) {
            d.seriesStart = start;
            d.series.assign(days, tf::Money());
            size_t k = 0;
            tf::Money bal;
            int startDays = start.toDays();
            for (int i = 0; i < days; ++i) {
                while (k < rowsAsc.size() && rowsAsc[k].date.toDays() <= startDays + i) bal = rowsAsc[k++].balance;
                d.series[i] = bal;
            }
            d.lowIndex = 0;
            for (int i = 1; i < days; ++i)
                if (d.series[i].cents < d.series[d.lowIndex].cents) d.lowIndex = i;
        }
    }
    summary_->Set(std::move(d));
}

bool RegisterView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default" || state == "top") {
        // The latest paycheck opened, so its gross-to-net breakdown is visible.
        grid_->ExpandFirstSplit();
        grid_->ScrollTop();
        grid_->SetFocus();
        return true;
    }
    if (state == "bottom") {
        grid_->ScrollBottom();
        grid_->SetFocus();
        return true;
    }
    if (state == "split") {
        grid_->ExpandFirstSplit();
        grid_->ScrollTop();
        grid_->SetFocus();
        return true;
    }
    if (state == "entry") {
        entry_->Demo();
        return true;
    }
    if (state == "journal" || state == "autosplit") {
        // the mode for this screenshot only (the book in memory); the latest paycheck edited inline
        SetMode(state == "journal" ? RegisterMode::Journal : RegisterMode::AutoSplit, false);
        auto st = ctx_.ledger->db().prepare(
            "SELECT t.id FROM transactions t WHERE t.id IN (SELECT txn_id FROM splits WHERE account_id=?) "
            "AND (SELECT COUNT(*) FROM splits x WHERE x.txn_id=t.id)>2 ORDER BY t.date DESC, t.id DESC LIMIT 1");
        st.bind(1, account_);
        tf::Id t = st.step() ? st.i64(0) : tf::kNoId;
        grid_->ScrollTop();
        if (t != tf::kNoId) {
            if (state == "journal") {
                EditInline(t);
                CallAfter([this] { gridEditor_->DemoFocus(3, 3); });
            } else {
                grid_->SelectTxn(t);
                grid_->SetFocus();
            }
        }
        return true;
    }
    if (state == "calendar") {
        entry_->DemoCalendar();
        return true;
    }
    if (state == "attach" || state == "attach_hover") {
        // the Walgreens receipt row selected (its paperclip previewed on hover for "attach_hover")
        auto st = ctx_.ledger->db().prepare(
            "SELECT t.id FROM transactions t JOIN payees p ON p.id=t.payee_id WHERE p.name='Walgreens' AND t.date=20260908");
        tf::Id t = st.step() ? st.i64(0) : tf::kNoId;
        grid_->ScrollTop();
        if (state == "attach_hover") grid_->DemoHover(t);
        else grid_->SelectTxn(t);
        grid_->SetFocus();
        return true;
    }
    return false;
}

void RegisterView::RefreshExternal() {
    if (account_ == tf::kNoId) return;
    grid_->SetAttachments(tf::attachmentSummaries(*ctx_.ledger));
    grid_->Refresh();
}

tf::Id RegisterView::SelectedTransaction() const {
    tf::Id t = entry_->EditingTxn();
    return t != tf::kNoId ? t : grid_->SelectedTxn();
}

void RegisterView::AttachCommand(int which) {
    if (RefuseIfClosed()) return;
    wxWindow* f = FindFocus();
    bool inEntry = false;
    for (wxWindow* w = f; w; w = w->GetParent())
        if (w == entry_) inEntry = true;
    if (inEntry && entry_->EditingTxn() == tf::kNoId) {
        if (which == 0) entry_->AttachClicked();
        else entry_->PasteForNew();
        return;
    }
    tf::Id t = SelectedTransaction();
    if (t == tf::kNoId) {
        if (ctx_.setStatus) ctx_.setStatus("Select a transaction first; then Ctrl+Shift+A attaches a file and Ctrl+Shift+V pastes one.");
        wxBell();
        return;
    }
    if (which == 0) OpenAttachments(t);
    else attachui::Paste(ctx_, t);
}

void RegisterView::OpenAttachments(tf::Id txnId) {
    if (RefuseIfClosed()) return;
    attachui::Attachments(this, ctx_, txnId);
}

void RegisterView::BeginEdit(tf::Id txnId) {
    if (RefuseIfClosed()) return;
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    if (mode_ != RegisterMode::Basic || t->splits.size() > 2) {
        EditInline(txnId);
        return;
    }
    entry_->Load(*t);
}

void RegisterView::DeleteTxn(tf::Id txnId) {
    if (RefuseIfClosed()) return;
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    wxString what = t->payee.empty() ? wxString("this transaction") : wxString(L"\x201C") + theme::u8(t->payee) + L"\x201D";
    if (!ConfirmDelete(this, what, theme::date(t->date))) return;
    ctx_.run(tf::makeDeleteTransaction(*t));
    if (ctx_.setStatus) ctx_.setStatus("Deleted transaction (Ctrl+Z to undo)");
}

bool RegisterView::ShowScheduled() const { return ctx_.ledger->meta("register_show_scheduled", "1") != "0"; }

void RegisterView::SetShowScheduled(bool on) {
    ctx_.ledger->setMeta("register_show_scheduled", on ? "1" : "0");
    Reload();
    if (ctx_.setStatus)
        ctx_.setStatus(on ? "Scheduled transactions for the next 30 days are shown above the register (faded). Enter enters one early."
                          : "Scheduled transactions are hidden in registers (View > Scheduled Transactions in Registers shows them).");
}

void RegisterView::EnterScheduled(const RegisterSchedRow& r, bool datedToday) {
    if (RefuseIfClosed()) return;
    schedui::EnterOccurrence(ctx_, r.scheduleId, r.occ.nominal, datedToday ? Today() : r.date);
}

void RegisterView::SkipScheduled(const RegisterSchedRow& r) { schedui::SkipOccurrence(ctx_, r.scheduleId, r.occ.nominal); }

void RegisterView::ShowRowMenu(tf::Id txnId, tf::Id splitId, const RegisterSchedRow* sched, const wxPoint& screenPt) {
    enum { kEnter = 1, kEnterToday, kSkip, kEditSched, kOpenBills, kEdit, kDelete, kClear, kRecurring, kToggle, kAttView, kAttFile, kAttPaste, kAttLink };
    wxMenu m;
    RegisterSchedRow sr;
    if (sched) {
        sr = *sched;
        m.Append(kEnter, "&Enter now, dated " + theme::date(sr.date) + "\tEnter");
        m.Append(kEnterToday, "Enter dated &today (" + theme::date(Today()) + ")");
        m.Append(kSkip, "&Skip this one\tDel");
        m.AppendSeparator();
        m.Append(kEditSched, L"Edit &schedule\x2026");
        m.Append(kOpenBills, "Open &Bills && income");
    } else if (txnId != tf::kNoId) {
        auto t = ctx_.ledger->transaction(txnId);
        m.Append(kEdit, "&Edit transaction\tEnter");
        m.Append(kClear, "Mark cleared / &uncleared\tSpace");
        m.Append(kDelete, "&Delete transaction\tDel");
        m.AppendSeparator();
        int nAtt = static_cast<int>(tf::attachmentsFor(*ctx_.ledger, txnId).size());
        if (nAtt > 0) m.Append(kAttView, wxString::Format(L"View &attachments (%d)\x2026\tCtrl+Shift+A", nAtt));
        m.Append(kAttFile, nAtt > 0 ? wxString(L"Attach another &file\x2026") : wxString(L"Attach &file\x2026\tCtrl+Shift+A"));
        m.Append(kAttPaste, "&Paste as attachment\tCtrl+Shift+V");
        m.Append(kAttLink, L"&Link to a file or web address\x2026");
        m.AppendSeparator();
        m.Append(kRecurring, L"Make &recurring\x2026");
        (void)t;
    }
    if (m.GetMenuItemCount()) m.AppendSeparator();
    m.Append(kToggle, ShowScheduled() ? "&Hide scheduled transactions" : "S&how scheduled transactions");
    int choice = GetPopupMenuSelectionFromUser(m, ScreenToClient(screenPt));
    switch (choice) {
        case kEnter: EnterScheduled(sr, false); break;
        case kEnterToday: EnterScheduled(sr, true); break;
        case kSkip: SkipScheduled(sr); break;
        case kEditSched: schedui::EditSchedule(this, ctx_, sr.scheduleId); break;
        case kOpenBills: ctx_.navigate(NavRequest{ViewId::Schedules, sr.scheduleId}); break;
        case kEdit: BeginEdit(txnId); break;
        case kClear: ToggleCleared(txnId, splitId); break;
        case kDelete: DeleteTxn(txnId); break;
        case kRecurring:
            if (!RefuseIfClosed()) schedui::MakeRecurring(this, ctx_, txnId, account_);
            break;
        case kToggle: SetShowScheduled(!ShowScheduled()); break;
        case kAttView: attachui::ShowViewer(this, ctx_, txnId); break;
        case kAttFile:
            if (!RefuseIfClosed()) attachui::AddFiles(this, ctx_, txnId);
            break;
        case kAttPaste:
            if (!RefuseIfClosed()) attachui::Paste(ctx_, txnId);
            break;
        case kAttLink:
            if (!RefuseIfClosed()) attachui::LinkTo(this, ctx_, txnId);
            break;
        default: break;
    }
}

void RegisterView::ToggleCleared(tf::Id txnId, tf::Id splitId) {
    (void)txnId;
    if (RefuseIfClosed()) return;
    auto rows = ctx_.ledger->registerRows(account_);
    for (auto& r : rows)
        if (r.splitId == splitId) {
            if (r.state == tf::ClearState::Reconciled) {
                if (ctx_.setStatus) ctx_.setStatus("Reconciled transactions are locked");
                return;
            }
            auto next = r.state == tf::ClearState::Cleared ? tf::ClearState::Uncleared : tf::ClearState::Cleared;
            ctx_.run(tf::makeSetClearState(splitId, r.state, next));
            return;
        }
}
