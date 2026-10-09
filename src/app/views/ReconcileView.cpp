#include "views/ReconcileView.h"

#include <algorithm>
#include <vector>

#include <wx/dcbuffer.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include "DateField.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kRowH = 28;
constexpr int kSummaryH = 90;
constexpr int kToolbarH = 46;
constexpr int kColHeadH = 30;
constexpr int kFooterH = 40;
constexpr int kProofH = 48;  // bank-to-book proof band under the totals

constexpr wchar_t kIcoCheck = 0xE73E;     // CheckMark
constexpr wchar_t kIcoWarn = 0xE7BA;      // Warning
constexpr wchar_t kIcoDone = 0xE930;      // Completed (circle check)
constexpr wchar_t kIcoInfo = 0xE946;      // Info

wxString glyph(wchar_t c) { return wxString(c, 1); }
const wxString kMinus(L"\x2212");
const wxString kDot(L"  \x00B7  ");

// "1,234.56" with a real minus sign for negatives.
wxString amt(tf::Money m, bool symbol = false) {
    if (m.cents < 0) return kMinus + theme::money(-m, symbol);
    return theme::money(m, symbol);
}

int textW(wxDC& dc, const wxString& s) { return dc.GetTextExtent(s).x; }

// 16x16 checkbox; `mixed` draws a dash (header tri-state).
void drawCheck(wxDC& dc, const wxRect& box, bool on, bool mixed, bool faint) {
    auto& c = colors();
    if (on || mixed) {
        theme::fillRoundRect(dc, box, 4, faint ? theme::blend(c.accent, c.surface, 0.45) : c.accent);
        dc.SetPen(wxPen(*wxWHITE, 2));
        if (mixed) {
            dc.DrawLine(box.x + 4, box.y + 8, box.x + 12, box.y + 8);
        } else {
            wxPoint pts[3] = {{box.x + 4, box.y + 8}, {box.x + 7, box.y + 11}, {box.x + 12, box.y + 5}};
            dc.DrawLines(3, pts);
        }
    } else {
        theme::fillRoundRect(dc, box, 4, c.surface, c.borderStrong);
    }
}
}  // namespace

// ============================================================================ summary card

class ReconcileSummary : public wxWindow {
public:
    ReconcileSummary(wxWindow* parent, ReconcileView* view) : wxWindow(parent, wxID_ANY), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kSummaryH + 16 + 12));
        Bind(wxEVT_PAINT, &ReconcileSummary::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto* s = view_->Session();
        if (!s) return;
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = sz.x - theme::kPadLarge;
        wxRect card(left, 16, right - left, kSummaryH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);

        int nDep = 0, nWd = 0, nChk = 0, nAll = 0;
        for (auto& it : s->items()) {
            if (it.afterStatement && !it.checked) continue;
            ++nAll;
            if (!it.checked) continue;
            ++nChk;
            (it.amount.cents >= 0 ? nDep : nWd)++;
        }
        auto plural = [](int n, const char* one, const char* many) {
            return wxString::Format("%d %s", n, n == 1 ? one : many);
        };
        tf::Date last = view_->LastReconciled();
        struct Cell {
            wxString label, value, caption, op;
            bool strong = false;
        };
        Cell cells[] = {
            {"Starting balance", amt(s->opening(), true),
             last.valid() ? "reconciled " + theme::date(last) : wxString("nothing reconciled yet"), ""},
            {"Deposits", amt(s->checkedDeposits(), true), plural(nDep, "item checked", "items checked"), "+"},
            {"Withdrawals", amt(-s->checkedWithdrawals(), true), plural(nWd, "item checked", "items checked"), kMinus},
            {"Cleared balance", amt(s->clearedBalance(), true), wxString::Format("%d of %d items", nChk, nAll), "=", true},
            {"Statement balance", amt(s->statementBalance(), true),
             (view_->StatementFromBank() ? "bank file, " : "entered, ") + theme::date(s->statementDate()), ""},
        };
        const int diffW = 248;
        int cw = (card.width - diffW - 28) / 5;
        for (int i = 0; i < 5; ++i) {
            int x = card.x + 24 + i * cw;
            if (i == 4) {  // separate "what the bank says" from "what you checked"
                int sx = x - 22;
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(sx, card.y + 16, sx, card.GetBottom() - 16);
                x += 4;
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(cells[i].label, x, card.y + 14);
            dc.SetFont(theme::font(Font::Title));
            dc.SetTextForeground(c.text);
            dc.DrawText(cells[i].value, x, card.y + 31);
            if (!cells[i].op.empty()) {
                dc.SetTextForeground(c.textFaint);
                theme::drawTextRight(dc, cells[i].op, x - 12, card.y + 31);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(cells[i].caption, x, card.y + 61);
        }

        tf::Money diff = s->difference();
        bool ok = diff.isZero();
        wxRect d(card.GetRight() - diffW - 10, card.y + 10, diffW, kSummaryH - 20);
        theme::fillRoundRect(dc, d, 7, ok ? c.positiveSoft : c.warningSoft);
        wxColour fg = ok ? c.positive : c.warning;
        dc.SetFont(theme::font(Font::Icon));
        dc.SetTextForeground(fg);
        dc.DrawText(glyph(ok ? kIcoDone : kIcoWarn), d.x + 16, d.y + 10);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.DrawText(ok ? wxString("Balanced") : wxString("Difference"), d.x + 38, d.y + 9);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(theme::blend(fg, c.surface, 0.2));
        theme::drawTextRight(dc, ok ? wxString("Ready to finish") : wxString("Finish needs 0.00"), d.GetRight() - 16, d.y + 9);
        dc.SetFont(theme::font(Font::Big));
        dc.SetTextForeground(fg);
        dc.DrawText(amt(diff, true), d.x + 16, d.y + 28);
    }
    ReconcileView* view_;
};

// ============================================================================ table

class ReconcileTable : public wxWindow {
public:
    ReconcileTable(wxWindow* parent, ReconcileView* view)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ReconcileTable::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { ClampScroll(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetPosition());
            bool hand = r >= 0 || HitButton(e.GetPosition()) >= 0;
            SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
            if (r != hover_) { hover_ = r; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * kRowH * 3;
            ClampScroll();
            Refresh();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int b = HitButton(e.GetPosition());
            if (b >= 0) { OnButton(b); return; }
            int r = RowAt(e.GetPosition());
            if (r >= 0) {
                sel_ = r;
                view_->Toggle(visible_[r]);
            }
        });
        Bind(wxEVT_KEY_DOWN, &ReconcileTable::OnKey, this);
    }

    // Rebuilds the filtered row list; keeps the selection on the same item when possible.
    void Update() {
        auto* s = view_->Session();
        size_t selItem = sel_ >= 0 && sel_ < static_cast<int>(visible_.size()) ? visible_[sel_] : SIZE_MAX;
        visible_.clear();
        if (s) {
            auto& items = s->items();
            for (size_t i = 0; i < items.size(); ++i) {
                bool show = filter_ == 0 || (filter_ == 1 ? !items[i].checked : items[i].checked);
                if (show) visible_.push_back(i);
            }
        }
        auto it = std::find(visible_.begin(), visible_.end(), selItem);
        if (it != visible_.end()) sel_ = static_cast<int>(it - visible_.begin());
        else sel_ = std::min(sel_, static_cast<int>(visible_.size()) - 1);
        ClampScroll();
        Refresh();
    }
    // Selects the first unchecked item (what the user most likely wants to look at).
    void SelectFirstOpen() {
        auto* s = view_->Session();
        sel_ = visible_.empty() ? -1 : 0;
        if (s)
            for (size_t r = 0; r < visible_.size(); ++r)
                if (!s->items()[visible_[r]].checked && !s->items()[visible_[r]].afterStatement) { sel_ = static_cast<int>(r); break; }
        EnsureVisible();
        Refresh();
    }

private:
    enum Btn { BtnAll = 0, BtnOpen, BtnChecked, BtnHeadCheck, BtnAdjust, BtnCount };

    wxRect Card() const {
        auto sz = GetClientSize();
        return wxRect(theme::kPadLarge, 0, sz.x - 2 * theme::kPadLarge, sz.y - theme::kPadLarge);
    }
    int BodyTop() const { return kToolbarH + kColHeadH; }
    int BodyBottom() const { return Card().GetBottom() - kFooterH - kProofH; }
    int BodyHeight() const { return std::max(0, BodyBottom() - BodyTop()); }
    void ClampScroll() {
        int maxS = std::max(0, static_cast<int>(visible_.size()) * kRowH - BodyHeight());
        scroll_ = std::clamp(scroll_, 0, maxS);
    }
    void EnsureVisible() {
        if (sel_ < 0) return;
        int top = sel_ * kRowH, bottom = top + kRowH;
        if (top < scroll_) scroll_ = top;
        if (bottom > scroll_ + BodyHeight()) scroll_ = bottom - BodyHeight();
        ClampScroll();
    }
    int RowAt(const wxPoint& p) const {
        wxRect card = Card();
        if (p.y < BodyTop() || p.y >= BodyBottom() || p.x < card.x || p.x > card.GetRight()) return -1;
        int r = (p.y - BodyTop() + scroll_) / kRowH;
        return r < static_cast<int>(visible_.size()) ? r : -1;
    }
    int HitButton(const wxPoint& p) const {
        for (int i = 0; i < BtnCount; ++i)
            if (btn_[i].Contains(p)) return i;
        return -1;
    }
    void OnButton(int b) {
        if (b <= BtnChecked) {
            filter_ = b;
            scroll_ = 0;
            Update();
        } else if (b == BtnHeadCheck) {
            auto* s = view_->Session();
            if (!s) return;
            bool all = true;
            for (auto& it : s->items())
                if (!it.afterStatement && !it.checked) all = false;
            view_->SetAll(!all);
        } else if (b == BtnAdjust) {
            view_->AddAdjustment();
        }
    }
    void OnKey(wxKeyEvent& e) {
        int k = e.GetKeyCode();
        int n = static_cast<int>(visible_.size());
        auto move = [&](int to) {
            if (n == 0) return;
            sel_ = std::clamp(to, 0, n - 1);
            EnsureVisible();
            Refresh();
        };
        if (k == WXK_DOWN) move(sel_ + 1);
        else if (k == WXK_UP) move(sel_ - 1);
        else if (k == WXK_HOME) move(0);
        else if (k == WXK_END) move(n - 1);
        else if (k == WXK_PAGEDOWN) move(sel_ + BodyHeight() / kRowH);
        else if (k == WXK_PAGEUP) move(sel_ - BodyHeight() / kRowH);
        else if (k == WXK_SPACE && sel_ >= 0 && sel_ < n) {
            size_t item = visible_[sel_];
            view_->Toggle(item);
            if (filter_ == 0) move(sel_ + 1);  // tick and advance, like checking off a list
        } else if ((k == WXK_RETURN || k == WXK_NUMPAD_ENTER) && e.ControlDown()) view_->Finish();
        else e.Skip();
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        for (auto& b : btn_) b = wxRect();
        auto* s = view_->Session();
        if (!s) return;
        auto& items = s->items();
        wxRect card = Card();
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);
        const int L = card.x, R = card.GetRight();

        // ---- columns
        const int xChk = L + 18, xDate = L + 50, xNum = L + 150, xPayee = L + 206;
        const int rBal = R - 22, rDep = R - 168, rWd = R - 286;
        const int xBank = R - 486, xCat = R - 690;

        // ---- toolbar: status sentence + filter tabs
        int nOpen = 0, nChecked = 0, nTotal = 0, nNotInBank = 0;
        const tf::ReconcileItem* lone = nullptr;
        for (auto& it : items) {
            if (it.afterStatement && !it.checked) continue;
            ++nTotal;
            if (it.checked) ++nChecked;
            else {
                ++nOpen;
                lone = &it;
                if (!view_->Info(it).onStatement) ++nNotInBank;
            }
        }
        tf::Money diff = s->difference();
        bool ok = diff.isZero();
        wxString lead, rest;
        if (ok) {
            lead = "Balanced.";
            if (nOpen == 0) rest = wxString::Format(" All %d items match the statement.", nChecked);
            else if (nOpen == 1) {
                auto& info = view_->Info(*lone);
                wxString what = lone->num.empty() ? theme::u8(lone->payee) : "Check #" + theme::u8(lone->num) + " to " + theme::u8(lone->payee);
                rest = wxString::Format(" %s, %s on %s, is %s and stays outstanding.", what, theme::money(lone->amount.cents < 0 ? -lone->amount : lone->amount),
                                        theme::date(lone->date), info.onStatement ? "unchecked" : "not on this statement");
            } else
                rest = wxString::Format(" %d items are not on this statement and stay outstanding.", nOpen);
        } else {
            lead = "Out of balance by " + theme::money(diff.cents < 0 ? -diff : diff) + ".";
            const tf::ReconcileItem* fix = nullptr;
            for (auto& it : items)
                if (!it.checked && it.amount == diff) { fix = &it; break; }
                else if (it.checked && it.amount == -diff && !fix) fix = &it;
            if (fix)
                rest = wxString::Format(" %s %s (%s, %s) to balance.", fix->checked ? "Untick" : "Tick", theme::u8(fix->payee),
                                        theme::u8(fix->date.us().substr(0, 5)), theme::money(fix->amount.cents < 0 ? -fix->amount : fix->amount));
            else
                rest = " Check the items that appear on your statement, or record the difference as an adjustment.";
        }
        int ty = (kToolbarH - 18) / 2;
        dc.SetFont(theme::font(Font::Icon));
        dc.SetTextForeground(ok ? c.positive : c.warning);
        dc.DrawText(glyph(ok ? kIcoDone : kIcoInfo), L + 18, ty + 2);

        // filter tabs (right), drawn first so the sentence can be ellipsized against them
        struct Tab { wxString label; int count; };
        Tab tabs[3] = {{"All", nTotal}, {"Unchecked", nOpen}, {"Checked", nChecked}};
        int tx = R - 16;
        dc.SetFont(theme::font(Font::BodyBold));
        for (int i = 2; i >= 0; --i) {
            wxString lbl = wxString::Format("%s  %d", tabs[i].label, tabs[i].count);
            int w = textW(dc, lbl) + 22;
            wxRect r(tx - w, (kToolbarH - 28) / 2, w, 28);
            btn_[i] = r;
            bool sel = filter_ == i;
            if (sel) theme::fillRoundRect(dc, r, 6, c.accentSoft);
            dc.SetFont(theme::font(sel ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(sel ? c.accent : c.textMuted);
            auto ts = dc.GetTextExtent(lbl);
            dc.DrawText(lbl, r.x + (r.width - ts.x) / 2, r.y + (r.height - ts.y) / 2);
            dc.SetFont(theme::font(Font::BodyBold));
            tx = r.x - 4;
        }
        int sentenceRight = tx - 16;
        if (!ok) {  // one-click adjustment transaction
            wxString lbl = "Add " + amt(diff) + " adjustment";
            dc.SetFont(theme::font(Font::BodyBold));
            int w = textW(dc, lbl) + 24;
            wxRect r(tx - 12 - w, (kToolbarH - 28) / 2, w, 28);
            theme::fillRoundRect(dc, r, 6, c.surface, c.borderStrong);
            dc.SetTextForeground(c.text);
            auto ts = dc.GetTextExtent(lbl);
            dc.DrawText(lbl, r.x + (r.width - ts.x) / 2, r.y + (r.height - ts.y) / 2);
            btn_[BtnAdjust] = r;
            sentenceRight = r.x - 16;
        }
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(ok ? c.positive : c.warning);
        int sx = L + 42;
        dc.DrawText(lead, sx, ty);
        sx += textW(dc, lead);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        theme::drawTextEllipsized(dc, rest, sx, ty, sentenceRight - sx);

        // ---- column header
        int hy = kToolbarH;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(L + 1, hy, R, hy);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(L + 1, hy + 1, card.width - 2, kColHeadH - 1);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(L + 1, hy + kColHeadH, R, hy + kColHeadH);
        bool allOn = nOpen == 0 && nChecked > 0, mixed = nChecked > 0 && nOpen > 0;
        wxRect hbox(xChk, hy + (kColHeadH - 16) / 2, 16, 16);
        drawCheck(dc, hbox, allOn, mixed, false);
        btn_[BtnHeadCheck] = hbox.Inflate(6);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hty = hy + (kColHeadH - dc.GetCharHeight()) / 2;
        dc.DrawText("DATE", xDate, hty);
        dc.DrawText("NUM", xNum, hty);
        dc.DrawText("PAYEE", xPayee, hty);
        dc.DrawText("CATEGORY", xCat, hty);
        dc.DrawText("BANK", xBank, hty);
        theme::drawTextRight(dc, "WITHDRAWAL", rWd, hty);
        theme::drawTextRight(dc, "DEPOSIT", rDep, hty);
        theme::drawTextRight(dc, "CLEARED BALANCE", rBal, hty);

        // ---- body (clipped)
        int top = BodyTop(), bottom = BodyBottom();
        {
            wxDCClipper clip(dc, wxRect(L + 1, top + 1, card.width - 2, bottom - top - 1));
            // running cleared balance over all items, in session order
            std::vector<tf::Money> running(items.size());
            tf::Money run = s->opening();
            size_t lastChecked = SIZE_MAX;
            for (size_t i = 0; i < items.size(); ++i) {
                if (items[i].checked) { run += items[i].amount; lastChecked = i; }
                running[i] = run;
            }
            if (visible_.empty()) {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(items.empty() ? "Everything in this account is reconciled." : "No items in this filter.", xDate, top + 12);
            }
            bool focused = HasFocus();
            for (size_t r = 0; r < visible_.size(); ++r) {
                int y = top + static_cast<int>(r) * kRowH - scroll_;
                if (y + kRowH < top || y > bottom) continue;
                auto& it = items[visible_[r]];
                auto& info = view_->Info(it);
                bool isSel = static_cast<int>(r) == sel_;
                if (isSel || static_cast<int>(r) == hover_) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(isSel ? c.rowSelected : c.rowHover));
                    dc.DrawRectangle(L + 1, y + 1, card.width - 2, kRowH - 1);
                    if (isSel && focused) {
                        dc.SetBrush(wxBrush(c.accent));
                        dc.DrawRectangle(L + 1, y + 1, 3, kRowH - 1);
                    }
                }
                if (r > 0) {
                    dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                    dc.DrawLine(L + 1, y, R - 1, y);
                }
                bool faint = it.afterStatement;
                int cy = y + kRowH / 2;
                drawCheck(dc, wxRect(xChk, cy - 8, 16, 16), it.checked, false, faint);
                dc.SetFont(theme::font(Font::Body));
                int yy = cy - dc.GetCharHeight() / 2;
                dc.SetTextForeground(faint ? c.textFaint : c.textMuted);
                dc.DrawText(theme::date(it.date), xDate, yy);
                dc.DrawText(theme::u8(it.num), xNum, yy);
                // payee + memo (faint) in one cell
                dc.SetTextForeground(faint ? c.textFaint : c.text);
                wxString payee = theme::u8(it.payee);
                int pw = xCat - 20 - xPayee;
                int used = std::min(textW(dc, payee), pw);
                theme::drawTextEllipsized(dc, payee, xPayee, yy, pw);
                if (!info.memo.empty() && used + 40 < pw) {
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(c.textFaint);
                    theme::drawTextEllipsized(dc, info.memo, xPayee + used + 10, cy - dc.GetCharHeight() / 2, pw - used - 10);
                    dc.SetFont(theme::font(Font::Body));
                }
                bool transfer = info.category.StartsWith("Transfer") || info.category.StartsWith("Split");
                dc.SetTextForeground(faint ? c.textFaint : (transfer ? c.accent : c.textMuted));
                theme::drawTextEllipsized(dc, info.category, xCat, yy, xBank - 20 - xCat);
                // bank statement status
                wxString st;
                wxColour stc = c.textMuted;
                wchar_t ico = 0;
                wxColour icoc = c.positive;
                if (faint) { st = "After statement"; stc = c.textFaint; }
                else if (info.onStatement && it.checked) { st = "On statement"; ico = kIcoCheck; }
                else if (info.onStatement) { st = "Bank has it"; ico = kIcoWarn; icoc = c.warning; stc = c.warning; }
                else if (it.checked) { st = "Checked by you"; stc = c.textMuted; }
                else { st = "Not on statement"; ico = kIcoWarn; icoc = c.warning; stc = c.warning; }
                int bx = xBank;
                if (ico) {
                    dc.SetFont(theme::font(Font::Icon));
                    dc.SetTextForeground(icoc);
                    dc.DrawText(glyph(ico), bx, cy - dc.GetCharHeight() / 2 + 1);
                    bx += 20;
                }
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(stc);
                theme::drawTextEllipsized(dc, st, bx, yy, rWd - 64 - bx);
                // amounts
                dc.SetFont(theme::font(Font::Numeric));
                if (it.amount.cents < 0) {
                    dc.SetTextForeground(faint ? c.textFaint : c.text);
                    theme::drawTextRight(dc, theme::money(-it.amount), rWd, yy);
                } else {
                    dc.SetTextForeground(faint ? c.textFaint : c.positive);
                    theme::drawTextRight(dc, theme::money(it.amount), rDep, yy);
                }
                // running cleared balance (only meaningful on checked rows)
                size_t idx = visible_[r];
                if (it.checked) {
                    bool final = idx == lastChecked;
                    bool hits = final && running[idx] == s->statementBalance();
                    dc.SetFont(theme::font(final ? Font::NumericBold : Font::Numeric));
                    dc.SetTextForeground(hits ? c.positive : (final ? c.text : c.textMuted));
                    theme::drawTextRight(dc, theme::money(running[idx]), rBal, yy);
                } else {
                    dc.SetTextForeground(c.textFaint);
                    theme::drawTextRight(dc, wxString(L"\x2014"), rBal, yy);
                }
            }
        }
        // scroll indicator when the list overflows
        int content = static_cast<int>(visible_.size()) * kRowH;
        if (content > BodyHeight() && BodyHeight() > 0) {
            int th = std::max(24, BodyHeight() * BodyHeight() / content);
            int tyy = top + (BodyHeight() - th) * scroll_ / std::max(1, content - BodyHeight());
            theme::fillRoundRect(dc, wxRect(R - 7, tyy + 2, 4, th - 4), 2, c.borderStrong);
        }

        // ---- footer: keyboard hints + checked totals
        int fy = bottom;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(L + 1, fy, R, fy);
        int fty = fy + (kFooterH - 18) / 2;
        int kx = L + 18;
        auto key = [&](const wxString& k, const wxString& what) {
            dc.SetFont(theme::font(Font::SmallBold));
            auto ks = dc.GetTextExtent(k);
            wxRect kr(kx, fy + (kFooterH - 20) / 2, ks.x + 12, 20);
            theme::fillRoundRect(dc, kr, 4, c.surfaceAlt, c.border);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(k, kr.x + 6, kr.y + (20 - ks.y) / 2);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            auto ws = dc.GetTextExtent(what);
            dc.DrawText(what, kr.GetRight() + 7, kr.y + (20 - ws.y) / 2);
            kx = kr.GetRight() + 7 + ws.x + 18;
        };
        key("Space", "check / uncheck");
        key(wxString(L"\x2191 \x2193"), "move");
        key("Ctrl+Enter", "finish");
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        theme::drawTextRight(dc, "Checked totals", rWd - 92, fty + 2);
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, theme::money(-s->checkedWithdrawals()), rWd, fty);
        dc.SetTextForeground(c.positive);
        theme::drawTextRight(dc, theme::money(s->checkedDeposits()), rDep, fty);
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, theme::money(s->clearedBalance()), rBal, fty);

        DrawProof(dc, *s, wxRect(L + 1, fy + kFooterH, card.width - 2, kProofH - 1));
    }

    // The classic bank reconciliation, one line: statement balance, adjusted for items the bank has
    // not seen yet, must equal the register balance on the statement date. Every figure is computed
    // independently (the book balance comes straight from the ledger), so it is a real cross-check.
    void DrawProof(wxDC& dc, const tf::ReconcileSession& s, const wxRect& band) {
        auto& c = colors();
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(band.x, band.y, band.GetRight() + 1, band.y);
        // tinted band; the lower corners follow the card's rounding
        theme::fillRoundRect(dc, wxRect(band.x, band.y + 1, band.width, band.height), 7, c.surfaceAlt);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surfaceAlt));
        dc.DrawRectangle(band.x, band.y + 1, band.width, band.height - 10);

        tf::Money stmt = s.statementBalance(), outW = s.outstandingWithdrawals(), outD = s.outstandingDeposits();
        tf::Money adj = s.adjustedBankBalance(), book = s.bookBalance();
        bool agrees = adj == book;
        int nW = s.outstandingCount(false), nD = s.outstandingCount(true);

        int x = band.x + 18;
        // labels sit above their figures, like a printed bank reconciliation
        int ly = band.y + 6, vy = band.y + 23;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("BANK-TO-BOOK PROOF", x, ly);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        dc.DrawText("as of " + theme::date(s.statementDate()), x, vy + 2);
        x += 190;

        struct Term { wxString op, label, value; bool strong; };
        Term terms[] = {
            {"", "Statement balance", amt(stmt), false},
            {kMinus, wxString::Format("Outstanding withdrawals (%d)", nW), theme::money(-outW), false},
            {"+", wxString::Format("Deposits in transit (%d)", nD), theme::money(outD), false},
            {"=", "Adjusted bank balance", amt(adj), true},
        };
        for (auto& t : terms) {
            if (!t.op.empty()) {
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(t.op, x, vy);
                x += 22;
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            int lw = textW(dc, t.label);
            dc.DrawText(t.label, x, ly);
            dc.SetFont(theme::font(t.strong ? Font::NumericBold : Font::Numeric));
            dc.SetTextForeground(c.text);
            int vw = textW(dc, t.value);
            dc.DrawText(t.value, x, vy);
            x += std::max(lw, vw) + 26;
        }
        // verdict against the register
        int vx = x + 6;
        dc.SetFont(theme::font(Font::Icon));
        dc.SetTextForeground(agrees ? c.positive : c.warning);
        dc.DrawText(glyph(agrees ? kIcoDone : kIcoWarn), vx, vy + 1);
        vx += 22;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(agrees ? wxString("Agrees with register balance") : wxString("Register balance"), vx, ly);
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(agrees ? c.positive : c.warning);
        wxString bv = amt(book);
        dc.DrawText(bv, vx, vy);
        if (!agrees) {
            int bw = textW(dc, bv);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.warning);
            dc.DrawText("off by " + amt(adj - book), vx + bw + 10, vy + 2);
        }
    }

    ReconcileView* view_;
    std::vector<size_t> visible_;
    int filter_ = 0;  // 0 all, 1 unchecked, 2 checked
    int hover_ = -1, sel_ = -1, scroll_ = 0;
    wxRect btn_[BtnCount];
};

// ============================================================================ view

ReconcileView::ReconcileView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Reconcile");
    auto mkLabel = [this](const wxString& t) {
        auto* l = new wxStaticText(header_, wxID_ANY, t);
        l->SetFont(theme::font(Font::Small));
        l->SetForegroundColour(theme::colors().textMuted);
        return l;
    };
    date_ = new wxTextCtrl(header_, wxID_ANY, "", wxDefaultPosition, wxSize(104, 30), wxTE_PROCESS_ENTER | wxTE_CENTRE);
    balance_ = new wxTextCtrl(header_, wxID_ANY, "", wxDefaultPosition, wxSize(120, 30), wxTE_PROCESS_ENTER | wxTE_RIGHT);
    for (auto* t : {date_, balance_}) {
        t->SetFont(theme::font(Font::Body));
        t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { OnStatementEdited(); });
        t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { table_->SetFocus(); });
    }
    DateField::Attach(date_, ctx_, wxSize(0, 0));
    later_ = new FlatButton(header_, "Finish later", ButtonStyle::Secondary);
    later_->onClick = [this] { FinishLater(); };
    finish_ = new FlatButton(header_, "Finish reconcile", ButtonStyle::Primary);
    finish_->onClick = [this] { Finish(); };
    auto* r = header_->Right();
    r->Add(mkLabel("Statement date"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    r->Add(date_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 18);
    r->Add(mkLabel("Ending balance"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    r->Add(balance_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 24);
    r->Add(later_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    r->Add(finish_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    summary_ = new ReconcileSummary(this, this);
    s->Add(summary_, 0, wxEXPAND);
    table_ = new ReconcileTable(this, this);
    s->Add(table_, 1, wxEXPAND);
    SetSizer(s);
}

const ReconcileRowInfo& ReconcileView::Info(const tf::ReconcileItem& it) const {
    static const ReconcileRowInfo empty;
    auto f = info_.find(it.txnId);
    return f == info_.end() ? empty : f->second;
}

void ReconcileView::Navigate(const NavRequest& req) {
    if (req.accountId != tf::kNoId && (req.accountId != account_ || !session_)) {
        account_ = req.accountId;
        StartSession(false);
    }
}

void ReconcileView::Reload() {
    if (account_ != tf::kNoId) StartSession(true);
}

void ReconcileView::LoadRowInfo() {
    info_.clear();
    for (auto& row : ctx_.ledger->registerRows(account_)) {
        if (row.state == tf::ClearState::Reconciled) continue;
        ReconcileRowInfo ri;
        ri.memo = theme::u8(row.memo);
        ri.onStatement = row.hasFitid;
        if (row.counterId != tf::kNoId) {
            if (auto a = ctx_.ledger->account(row.counterId)) {
                if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) ri.category = "Transfer : " + theme::u8(a->name);
                else if (a->type == tf::AccountType::Equity) ri.category = theme::u8(a->fullName);
                else ri.category = theme::u8(a->fullName).AfterFirst(':');
            }
        } else if (row.splitCount > 2) {
            ri.category = wxString::Format("Split (%d)", row.splitCount - 1);
        }
        info_[row.txnId] = std::move(ri);
    }
}

void ReconcileView::StartSession(bool keepState) {
    auto a = ctx_.ledger->account(account_);
    if (!a) return;
    header_->SetTitle("Reconcile " + theme::u8(a->name));
    tf::Date d = ctx_.screenshotMode ? ctx_.today : tf::Date::today();
    tf::Money bal = ctx_.ledger->reconciledBalance(account_, true);
    auto last = ctx_.ledger->lastReconciliation(account_);
    lastDate_ = last ? last->first : tf::Date();
    if (!lastDate_.valid())  // books imported with reconciled history but no recorded session
        for (auto& row : ctx_.ledger->registerRows(account_))
            if (row.state == tf::ClearState::Reconciled && row.date > lastDate_) lastDate_ = row.date;
    fromBank_ = false;
    if (auto sug = tf::ReconcileSession::suggestedStatement(*ctx_.ledger, account_)) {
        if (!last || sug->first > last->first) {
            d = sug->first;
            bal = sug->second;
            fromBank_ = true;
        }
    }
    // Keep the user's statement and ticks across a reload (e.g. after adding an adjustment)
    // unless a new bank statement arrived or the account changed.
    bool keep = keepState && session_ && session_->accountId() == account_ && baseBal_ == bal && baseDate_ == d;
    baseDate_ = d;
    baseBal_ = bal;
    if (!keep) userStatement_ = false;
    std::unordered_map<tf::Id, bool> ticks;
    if (keep)
        for (auto& it : session_->items()) ticks[it.splitId] = it.checked;
    if (keep && userStatement_) {
        // user-edited statement values survive too
        if (auto pd = tf::Date::parse(theme::s8(date_->GetValue()))) d = *pd;
        if (auto pb = tf::Money::parse(theme::s8(balance_->GetValue()))) bal = *pb;
    }
    session_ = std::make_unique<tf::ReconcileSession>(*ctx_.ledger, account_, d, bal);
    if (keep)
        for (size_t i = 0; i < session_->items().size(); ++i) {
            auto f = ticks.find(session_->items()[i].splitId);
            if (f != ticks.end()) session_->setChecked(i, f->second);
        }
    LoadRowInfo();
    date_->ChangeValue(theme::date(d));
    balance_->ChangeValue(theme::money(bal));
    UpdateSubtitle();
    header_->Layout();
    UpdateSummary();
    if (!keep) table_->SelectFirstOpen();
    table_->SetFocus();  // keep the caret out of the statement fields (deterministic shots)
}

void ReconcileView::UpdateSubtitle() {
    if (!session_) return;
    const wxString dot(L"  \x2022  ");
    tf::Date end = session_->statementDate();
    tf::Date start = lastDate_.valid() ? lastDate_.addDays(1) : tf::Date();
    if (!start.valid())
        for (auto& it : session_->items()) { start = it.date; break; }
    wxString sub = "Statement period " + (start.valid() ? theme::date(start) + wxString(L" \x2013 ") : wxString()) + theme::date(end);
    if (userStatement_) sub += dot + "edited by you";
    header_->SetSubtitle(sub);
}

void ReconcileView::OnStatementEdited() {
    if (!session_) return;
    auto d = tf::Date::parse(theme::s8(date_->GetValue()));
    auto b = tf::Money::parse(theme::s8(balance_->GetValue()));
    if (d && b) {
        session_->setStatement(*d, *b);
        userStatement_ = true;
    }
    UpdateSubtitle();
    UpdateSummary();
}

void ReconcileView::UpdateSummary() {
    bool ok = session_ && session_->balanced();
    finish_->SetEnabledLook(ok);
    summary_->Refresh();
    table_->Update();
}

void ReconcileView::Toggle(size_t index) {
    if (!session_ || index >= session_->items().size()) return;
    session_->toggle(index);
    UpdateSummary();
}

void ReconcileView::SetAll(bool on) {
    if (!session_) return;
    for (size_t i = 0; i < session_->items().size(); ++i)
        session_->setChecked(i, on && !session_->items()[i].afterStatement);
    UpdateSummary();
}

void ReconcileView::AddAdjustment() {
    if (!session_ || session_->balanced()) return;
    tf::Money diff = session_->difference();
    tf::Id acct = account_;
    tf::Date d = session_->statementDate();
    ctx_.run(tf::makeSnapshot("Reconcile adjustment", [acct, d, diff](tf::Ledger& l) {
        tf::Id adj = l.ensureAccount("Expenses:Reconciliation Adjustments", tf::AccountType::Expense);
        tf::Transaction t;
        t.date = d;
        t.payee = "Reconciliation adjustment";
        t.memo = "Difference to match the bank statement";
        tf::Split mine, other;
        mine.accountId = acct;
        mine.amount = diff;
        mine.state = tf::ClearState::Cleared;  // loads checked into the session
        other.accountId = adj;
        other.amount = -diff;
        t.splits = {mine, other};
        l.addTransaction(t);
    }));
    EnsureFresh();
    if (ctx_.setStatus) ctx_.setStatus("Added a " + amt(diff) + " adjustment (Ctrl+Z to undo)");
}

void ReconcileView::Finish() {
    if (!session_ || !session_->balanced()) {
        if (ctx_.setStatus) ctx_.setStatus("Difference must be 0.00 to finish");
        wxBell();
        return;
    }
    auto* s = session_.get();
    int n = 0;
    for (auto& it : s->items()) n += it.checked;
    ctx_.run(tf::makeSnapshot("Reconcile", [s](tf::Ledger&) { s->finish(); }));
    userStatement_ = false;
    session_.reset();
    if (ctx_.setStatus) ctx_.setStatus(wxString::Format("Reconciled %d transactions (Ctrl+Z to undo)", n));
    ctx_.navigate(NavRequest{ViewId::Register, account_});
}

void ReconcileView::FinishLater() {
    if (!session_) return;
    auto* s = session_.get();
    ctx_.run(tf::makeSnapshot("Save reconcile progress", [s](tf::Ledger&) { s->postpone(); }));
    ctx_.navigate(NavRequest{ViewId::Register, account_});
}

bool ReconcileView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "unbalanced" && session_ && !session_->items().empty()) {
        session_->toggle(0);
        UpdateSummary();
        return true;
    }
    return false;
}
