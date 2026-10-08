#include "views/RegisterView.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <set>

#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = 20;       // page gutter around the table card
constexpr int kRowH = 28;         // grid row pitch (all item kinds)
constexpr int kColHeadH = 32;
constexpr int kEntryH = 44;
constexpr int kSummaryH = 104;
constexpr int kToolbarH = 46;
constexpr int kCellPad = 12;      // text inset inside a column

namespace glyph {
constexpr wchar_t Search = 0xE721, Check = 0xE73E, ChevronRight = 0xE76C, ChevronDown = 0xE70D, Transfer = 0xE8AB,
                  Close = 0xE711;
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
    w[Cleared] = 40;
    w[Balance] = 120;
    int fixed = w[Date] + w[Num] + w[Out] + w[In] + w[Cleared] + w[Balance];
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
};

class RegisterSummary : public wxWindow {
public:
    explicit RegisterSummary(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kSummaryH)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH));
        Bind(wxEVT_PAINT, &RegisterSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }
    void Set(RegisterSummaryData d) {
        d_ = std::move(d);
        Refresh();
    }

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
        int heroRight = x0 + std::max(dc.GetTextExtent(bal).x, tsz.x + ksz.x + 10);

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
        stats.push_back({"Reconciled", theme::money(d_.reconciled),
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
        int sw = std::min(330, sz.x - kMargin - statsRight - 8);
        if (sw >= 180 && d_.series.size() >= 2) DrawSpark(dc, wxRect(sz.x - kMargin - sw, 16, sw, 76), statsRight);
    }

    void DrawSpark(wxDC& dc, const wxRect& r, int dividerX) {
        auto& c = colors();
        (void)dividerX;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(r.x - 20, 22, r.x - 20, 86);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("Balance, last 12 months", r.x, r.y + 2);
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
            wxString lowLabel = "Low ";
            dc.DrawText(lowLabel, r.x, capY);
            int lx = r.x + dc.GetTextExtent(lowLabel).x;
            dc.SetTextForeground(c.text);
            wxString lowVal = theme::money(s[d_.lowIndex]);
            dc.DrawText(lowVal, lx, capY);
            lx += dc.GetTextExtent(lowVal).x;
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(" on " + theme::date(lowDate), lx, capY);
        }
        dc.SetTextForeground(c.textFaint);
        wxString range = theme::u8(tf::monthKeyLabel(d_.seriesStart.monthKey())) + wxString(L" \x2013 ") +
                         theme::u8(tf::monthKeyLabel(d_.seriesStart.addDays(static_cast<int>(s.size()) - 1).monthKey()));
        theme::drawTextRight(dc, range, r.GetRight() + 1, r.y + 2);
    }

    RegisterSummaryData d_;
};

// ---------------------------------------------------------------- search box

class RegisterSearchBox : public wxPanel {
public:
    explicit RegisterSearchBox(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(300, 34)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(300, 34));
        text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
        text_->SetHint("Search transactions");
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
            const wxString names[] = {"Date", "Num", "Payee", "Category", "Memo", cc ? "Charge" : "Payment",
                                      cc ? "Payment" : "Deposit", "", "Balance"};
            int y = (kColHeadH - dc.GetTextExtent("Ag").y) / 2;
            for (int i = 0; i < RegisterColumns::Count; ++i) {
                bool right = i == RegisterColumns::Out || i == RegisterColumns::In || i == RegisterColumns::Balance;
                if (i == RegisterColumns::Cleared) {
                    drawGlyph(dc, glyph::Check, 8, c.textMuted, cols.x[i] + cols.w[i] / 2, kColHeadH / 2);
                    dc.SetFont(theme::font(Font::SmallBold));
                    dc.SetTextForeground(c.textMuted);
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

// ---------------------------------------------------------------- inline entry row

class RegisterEntryRow : public wxPanel {
public:
    RegisterEntryRow(wxWindow* parent, RegisterView* view, AppContext& ctx)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kEntryH)), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(-1, kEntryH));
        auto mk = [this](const wxString& hint, long style = 0) {
            auto* t = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER | style);
            t->SetHint(hint);
            t->SetFont(theme::font(Font::Body));
            t->SetBackgroundColour(colors().surface);
            t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Commit(); });
            t->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
            t->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
            t->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
                if (e.GetKeyCode() == WXK_ESCAPE) Clear();
                else e.Skip();
            });
            return t;
        };
        date_ = mk("Date");
        num_ = mk("Num");
        payee_ = mk("Payee");
        cat_ = mk("Category");
        memo_ = mk("Memo");
        out_ = mk("0.00", wxTE_RIGHT);
        in_ = mk("0.00", wxTE_RIGHT);
        save_ = new FlatButton(this, "Add", ButtonStyle::Primary);
        save_->onClick = [this] { Commit(); };
        payee_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            AutofillFromPayee();
            e.Skip();
        });
        Bind(wxEVT_PAINT, &RegisterEntryRow::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); e.Skip(); });
    }

    void Reset() {
        editing_ = tf::kNoId;
        Clear();
        payee_->AutoComplete(PayeeChoices());
        cat_->AutoComplete(view_->CategoryChoices());
    }

    void Clear() {
        editing_ = tf::kNoId;
        date_->ChangeValue(theme::date(view_->Today()));
        for (auto* t : {num_, payee_, cat_, memo_, out_, in_}) t->ChangeValue("");
        save_->SetLabelText("Add");
        Place();
        Refresh();
    }

    void Load(const tf::Transaction& t) {
        editing_ = t.id;
        editTxn_ = t;
        date_->ChangeValue(theme::date(t.date));
        num_->ChangeValue(theme::u8(t.num));
        payee_->ChangeValue(theme::u8(t.payee));
        memo_->ChangeValue(theme::u8(t.memo));
        tf::Money amt = t.amountFor(view_->AccountId());
        out_->ChangeValue(amt.cents < 0 ? theme::money(-amt) : wxString());
        in_->ChangeValue(amt.cents > 0 ? theme::money(amt) : wxString());
        tf::Id counter = tf::kNoId;
        for (auto& s : t.splits)
            if (s.accountId != view_->AccountId()) counter = s.accountId;
        cat_->ChangeValue(view_->CategoryLabel(counter));
        save_->SetLabelText("Save");
        Place();
        payee_->SetFocus();
        Refresh();
    }

    // Screenshot state: a half-typed new transaction.
    void Demo() {
        Clear();
        date_->ChangeValue("09/30/2026");
        payee_->ChangeValue("Trader Joe's");
        cat_->ChangeValue("Food:Groceries");
        memo_->ChangeValue("Weekly shop");
        out_->ChangeValue("86.42");
        payee_->SetFocus();
        payee_->SetInsertionPointEnd();
    }

    void FocusPayee() { payee_->SetFocus(); }

private:
    wxArrayString PayeeChoices() const {
        wxArrayString a;
        for (auto& p : ctx_.ledger->payees()) a.Add(theme::u8(p));
        return a;
    }

    void AutofillFromPayee() {
        if (!cat_->GetValue().empty() || payee_->GetValue().empty() || editing_ != tf::kNoId) return;
        if (auto c = ctx_.ledger->lastCounterAccountForPayee(theme::s8(payee_->GetValue()), view_->AccountId()))
            cat_->ChangeValue(view_->CategoryLabel(*c));
    }

    static constexpr int kFieldH = 28;

    wxRect FieldRect(int col) const {
        auto& cols = view_->Columns();
        return wxRect(cols.x[col] + 5, (kEntryH - kFieldH) / 2, cols.w[col] - 10, kFieldH);
    }

    void Place() {
        auto put = [&](wxTextCtrl* w, int col) {
            wxRect f = FieldRect(col);
            int h = w->GetBestSize().y;
            w->SetSize(f.x + 7, f.y + (f.height - h) / 2, f.width - 14, h);
        };
        put(date_, RegisterColumns::Date);
        put(num_, RegisterColumns::Num);
        put(payee_, RegisterColumns::Payee);
        put(cat_, RegisterColumns::Category);
        put(memo_, RegisterColumns::Memo);
        put(out_, RegisterColumns::Out);
        put(in_, RegisterColumns::In);
        auto& cols = view_->Columns();
        auto bs = save_->GetBestSize();
        int bw = std::max(bs.x, 64);
        save_->SetSize(cols.x[RegisterColumns::Balance] + cols.w[RegisterColumns::Balance] - bw - 6, (kEntryH - kFieldH) / 2, bw,
                       kFieldH);
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto& cols = view_->Columns();
        wxColour band = editing_ ? c.accentSoft : theme::blend(c.surfaceAlt, c.surface, 0.3);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(band));
        dc.DrawRectangle(cols.left, 0, cols.right - cols.left, kEntryH);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(cols.left, 0, cols.left, kEntryH);
        dc.DrawLine(cols.right - 1, 0, cols.right - 1, kEntryH);
        dc.DrawLine(cols.left, kEntryH - 1, cols.right, kEntryH - 1);
        wxWindow* focus = wxWindow::FindFocus();
        std::pair<int, wxTextCtrl*> fields[] = {{RegisterColumns::Date, date_}, {RegisterColumns::Num, num_},
                                                 {RegisterColumns::Payee, payee_}, {RegisterColumns::Category, cat_},
                                                 {RegisterColumns::Memo, memo_}, {RegisterColumns::Out, out_},
                                                 {RegisterColumns::In, in_}};
        for (auto& [col, ctl] : fields)
            theme::fillRoundRect(dc, FieldRect(col), 4, c.surface, focus == ctl ? c.accent : c.borderStrong);
        if (editing_) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.accent));
            dc.DrawRectangle(cols.left, 0, 3, kEntryH);
        }
    }

    void Commit() {
        auto fail = [this](const wxString& m) {
            if (ctx_.setStatus) ctx_.setStatus(m);
            wxBell();
        };
        auto d = tf::Date::parse(theme::s8(date_->GetValue()));
        if (!d) return fail("Enter a date like 09/30/2026");
        tf::Money amt;
        auto outS = out_->GetValue().Trim().Trim(false);
        auto inS = in_->GetValue().Trim().Trim(false);
        if (!outS.empty()) {
            auto m = tf::Money::parse(theme::s8(outS));
            if (!m) return fail("Payment amount is not a number");
            amt -= *m;
        }
        if (!inS.empty()) {
            auto m = tf::Money::parse(theme::s8(inS));
            if (!m) return fail("Deposit amount is not a number");
            amt += *m;
        }
        if (amt.isZero()) return fail("Enter an amount");
        AutofillFromPayee();
        tf::Id counter = view_->CategoryFromLabel(cat_->GetValue());
        if (counter == tf::kNoId) {
            if (cat_->GetValue().Trim().empty()) {
                counter = ctx_.ledger->ensureAccount("Expenses:Uncategorized", tf::AccountType::Expense);
            } else {
                // New category typed: create it under Expenses (or Income for deposits).
                bool income = amt.cents > 0;
                std::string full = std::string(income ? "Income:" : "Expenses:") + theme::s8(cat_->GetValue().Trim());
                counter = ctx_.ledger->ensureAccount(full, income ? tf::AccountType::Income : tf::AccountType::Expense);
            }
        }
        tf::Transaction t;
        if (editing_ != tf::kNoId) t = editTxn_;
        t.date = *d;
        t.num = theme::s8(num_->GetValue());
        t.payee = theme::s8(payee_->GetValue().Trim());
        t.memo = theme::s8(memo_->GetValue());
        if (editing_ != tf::kNoId && t.splits.size() == 2) {
            for (auto& s : t.splits) {
                if (s.accountId == view_->AccountId()) s.amount = amt;
                else { s.accountId = counter; s.amount = -amt; }
            }
            ctx_.run(tf::makeEditTransaction(editTxn_, t));
        } else {
            t.id = tf::kNoId;
            t.splits = {tf::Split{0, 0, view_->AccountId(), amt}, tf::Split{0, 0, counter, -amt}};
            ctx_.run(tf::makeAddTransaction(t));
        }
        if (ctx_.setStatus) ctx_.setStatus("Saved " + payee_->GetValue() + " " + theme::money(amt));
        Clear();
        date_->ChangeValue(theme::date(*d));  // keep date for rapid entry
        date_->SetFocus();
    }

    RegisterView* view_;
    AppContext& ctx_;
    wxTextCtrl *date_, *num_, *payee_, *cat_, *memo_, *out_, *in_;
    FlatButton* save_;
    tf::Id editing_ = tf::kNoId;
    tf::Transaction editTxn_;
};

// ---------------------------------------------------------------- grid

class RegisterGrid : public wxScrolled<wxWindow> {
public:
    RegisterGrid(wxWindow* parent, RegisterView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &RegisterGrid::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateVirtual(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = ItemAt(e.GetPosition());
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            bool onMark = r >= 0 && items_[r].kind == Item::Txn && InCol(x, RegisterColumns::Cleared);
            bool onSplit = r >= 0 && items_[r].kind == Item::Txn && rows_[items_[r].row].splitCount > 2 && InCol(x, RegisterColumns::Category);
            SetCursor(wxCursor(onMark || onSplit || (r >= 0 && items_[r].kind == Item::Month) ? wxCURSOR_HAND : wxCURSOR_ARROW));
            if (r != hover_ || onMark != hoverMark_) {
                hover_ = r;
                hoverMark_ = onMark;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; hoverMark_ = false; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = ItemAt(e.GetPosition());
            if (r < 0) return;
            auto& it = items_[r];
            if (it.kind == Item::Month) {
                ToggleMonth(it.monthKey);
                return;
            }
            sel_ = it.kind == Item::Child ? ParentOf(r) : r;
            int x = CalcUnscrolledPosition(e.GetPosition()).x;
            if (it.kind == Item::Txn) {
                auto& row = rows_[it.row];
                if (InCol(x, RegisterColumns::Cleared)) view_->ToggleCleared(row.txnId, row.splitId);
                else if (row.splitCount > 2 && InCol(x, RegisterColumns::Category)) ToggleSplit(row.txnId);
            }
            Refresh();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = ItemAt(e.GetPosition());
            if (r < 0 || items_[r].kind == Item::Month) return;
            int p = items_[r].kind == Item::Child ? ParentOf(r) : r;
            auto& row = rows_[items_[p].row];
            if (row.splitCount > 2) ToggleSplit(row.txnId);
            else view_->BeginEdit(row.txnId);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            auto sel = SelectedRow();
            switch (e.GetKeyCode()) {
                case WXK_DOWN: MoveSel(+1); break;
                case WXK_UP: MoveSel(-1); break;
                case WXK_HOME: sel_ = -1; MoveSel(+1); break;
                case WXK_END: sel_ = static_cast<int>(items_.size()); MoveSel(-1); break;
                case WXK_RIGHT:
                    if (sel && sel->splitCount > 2 && !expanded_.count(sel->txnId)) ToggleSplit(sel->txnId);
                    break;
                case WXK_LEFT:
                    if (sel && expanded_.count(sel->txnId)) ToggleSplit(sel->txnId);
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
    void ScrollTop() { Scroll(0, 0); }
    void ScrollBottom() { Scroll(0, static_cast<int>(items_.size())); }
    // Expands the newest split transaction (screenshot state "split").
    void ExpandFirstSplit() {
        for (auto& r : rows_)
            if (r.splitCount > 2) {
                if (!expanded_.count(r.txnId)) ToggleSplit(r.txnId);
                return;
            }
    }

private:
    struct Item {
        enum Kind { Month, Txn, Child } kind = Txn;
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
        while (i >= 0 && i < n && items_[i].kind != Item::Txn) i += dir;
        if (i >= 0 && i < n) sel_ = i;
        EnsureVisible(sel_);
        Refresh();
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

            auto& r = rows_[it.row];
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

            if (it.kind == Item::Child) {
                auto& sp = SplitsOf(r.txnId)[it.child];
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
            if (r.splitCount > 2) {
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
    std::vector<Item> items_;
    std::set<tf::Id> expanded_;
    std::set<int> collapsed_;
    std::map<tf::Id, std::vector<tf::Split>> splitCache_;
    wxString filter_;
    RegisterStatusFilter status_ = RegisterStatusFilter::All;
    int hover_ = -1, sel_ = -1;
    bool hoverMark_ = false;
};

// ---------------------------------------------------------------- view

RegisterView::RegisterView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    summary_ = new RegisterSummary(this);
    s->Add(summary_, 0, wxEXPAND);

    auto* bar = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, kToolbarH));
    bar->SetBackgroundColour(colors().appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    status_ = new SegmentedControl(bar, {"All", "Uncleared", "Cleared", "Reconciled"});
    status_->onChange = [this](int) { Refilter(); };
    search_ = new RegisterSearchBox(bar);
    search_->Text()->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Refilter(); e.Skip(); });
    auto* rec = new FlatButton(bar, "Reconcile", ButtonStyle::Secondary);
    rec->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, account_}); };
    auto* add = new FlatButton(bar, "+ New transaction", ButtonStyle::Primary);
    add->onClick = [this] { entry_->Clear(); entry_->FocusPayee(); };
    bs->Add(status_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin);
    bs->Add(search_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->AddStretchSpacer(1);
    bs->Add(rec, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bs->Add(add, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin);
    bar->SetSizer(bs);
    s->Add(bar, 0, wxEXPAND);

    colHeader_ = new RegisterColumnHeader(this, this);
    s->Add(colHeader_, 0, wxEXPAND | wxTOP, 4);
    entry_ = new RegisterEntryRow(this, this, ctx);
    s->Add(entry_, 0, wxEXPAND);
    grid_ = new RegisterGrid(this, this, ctx);
    s->Add(grid_, 1, wxEXPAND);
    SetSizer(s);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        cols_.layout(e.GetSize().x);
        e.Skip();
        CallAfter([this] { OnSizeChanged(); });
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'F' && e.ControlDown()) {
            search_->Text()->SetFocus();
            search_->Text()->SelectAll();
            return;
        }
        e.Skip();
    });
}

void RegisterView::OnSizeChanged() {
    cols_.layout(GetClientSize().x);
    summary_->Refresh();
    colHeader_->Refresh();
    entry_->SendSizeEvent();
    entry_->Refresh();
    grid_->Refresh();
}

tf::Date RegisterView::Today() const { return ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today(); }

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
    auto it = categoryByLabel_.find(s.Lower().Trim().Trim(false));
    return it == categoryByLabel_.end() ? tf::kNoId : it->second;
}

void RegisterView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && req.accountId != account_) {
        account_ = req.accountId;
        search_->ChangeValue("");
        status_->SetSelection(0);
        Reload();
        grid_->ScrollTop();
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
        auto label = CategoryLabel(a.id);
        categoryChoices_.Add(label);
        categoryByLabel_[label.Lower()] = a.id;
    }
    if (account_ == tf::kNoId) return;
    cols_.layout(GetClientSize().x);
    auto rows = ctx_.ledger->registerRows(account_);
    UpdateSummary(rows);
    grid_->SetRows(std::move(rows), search_->GetValue(), static_cast<RegisterStatusFilter>(status_->Selection()));
    entry_->Reset();
    colHeader_->Refresh();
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
    d.balance = ctx_.ledger->balance(account_);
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
    return false;
}

void RegisterView::BeginEdit(tf::Id txnId) {
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    if (t->splits.size() > 2) {
        if (ctx_.setStatus) ctx_.setStatus("Split transactions open in the split editor (not yet implemented)");
        return;
    }
    entry_->Load(*t);
}

void RegisterView::DeleteTxn(tf::Id txnId) {
    auto t = ctx_.ledger->transaction(txnId);
    if (!t) return;
    ctx_.run(tf::makeDeleteTransaction(*t));
    if (ctx_.setStatus) ctx_.setStatus("Deleted transaction (Ctrl+Z to undo)");
}

void RegisterView::ToggleCleared(tf::Id txnId, tf::Id splitId) {
    (void)txnId;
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
