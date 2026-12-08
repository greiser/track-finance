#include "views/ImportView.h"

#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textdlg.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "AccountOps.h"
#include "Commands.h"
#include "Invest.h"
#include "QifImport.h"
#include "Widgets.h"
#include "views/CsvMapPanel.h"

using theme::colors;
using theme::Font;
using Kind = ImportView::Row::Kind;
using Mark = ImportView::DoneRow::Mark;
using DoneFilter = ImportView::DoneFilter;

namespace {
constexpr int kRowH = 28;        // review table row
constexpr int kColHeadH = 34;    // column header
constexpr int kSectionH = 30;    // section band ("New 1 ...")
constexpr int kFooterH = 40;     // totals / footnote
constexpr int kSummaryH = 90;    // summary strip
constexpr int kGapY = 14;
constexpr int kToolH = 48;       // done: filter chips + legend

const wxString kDash = wxString(L"\x2013");
const wxString kArrow = wxString(L"\x2192");
const wxString kMinus = wxString(L"\x2212");
const wxString kDot = wxString(L"  \x00B7  ");

// "-1,234.56" -> U+2212 minus so negative amounts align and read as real numbers.
wxString amountText(tf::Money m, bool plus = false) {
    wxString s = theme::money(m.abs());
    if (m.cents < 0) return kMinus + s;
    if (plus && m.cents > 0) return "+" + s;
    return s;
}

const wxFont& metricFont() {
    static wxFont f = theme::font(Font::Title).Scaled(1.12f);
    return f;
}
const wxFont& capsFont() {
    static wxFont f = [] {
        wxFont x = theme::font(Font::SmallBold);
        x.SetPointSize(8);
        return x;
    }();
    return f;
}

// Hot zones recorded during paint, hit-tested on click / motion.
enum class Hot { Toggle, Section, Category, Account, Filter, More, InvToggle, InvSection, InvOther, InvSec, InvRemember };
struct HotZone {
    wxRect r;
    Hot what;
    int item;      // plan item index (Toggle/Category) or section kind (Section)
};

// U+2713 check mark drawn as two anti-aliased strokes inside a box.
void drawCheckbox(wxDC& dc, const wxRect& box, int state /*0 off, 1 on, 2 mixed*/, bool enabled = true) {
    auto& c = colors();
    if (state == 0) {
        theme::fillRoundRect(dc, box, 4, c.surface, enabled ? c.borderStrong : c.border);
        return;
    }
    wxColour fill = enabled ? c.accent : theme::blend(c.accent, c.surface, 0.55);
    theme::fillRoundRect(dc, box, 4, fill);
    dc.SetPen(wxPen(c.accentText, 2));
    if (state == 2) {
        dc.DrawLine(box.x + 4, box.y + box.height / 2, box.GetRight() - 3, box.y + box.height / 2);
        return;
    }
    wxPoint pts[3] = {{box.x + 4, box.y + box.height / 2}, {box.x + 7, box.y + box.height - 5}, {box.GetRight() - 3, box.y + 4}};
    dc.DrawLines(3, pts);
}

wxString sectionTitle(Kind k, bool csv) {
    switch (k) {
        case Kind::New: return "New";
        case Kind::Match: return "Matched to register";
        case Kind::Duplicate: return csv ? "Already in register" : "Already imported";
        case Kind::Outstanding: return "In register, not on statement";
        case Kind::Rewrite: return "Will change existing transactions";
        case Kind::AcctId: return "Account number";
    }
    return {};
}
}  // namespace

class ImportCanvas : public wxScrolled<wxWindow> {
public:
    ImportCanvas(wxWindow* parent, ImportView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &ImportCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { OnMotion(e); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (hoverRow_ != -1) { hoverRow_ = -1; Refresh(); }
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { OnClick(e); });
        // keyboard: Up/Down move through the account picker and the rows, Space includes or
        // excludes a row, Enter (or F4) opens the category of a new row or the account picker
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            auto order = FocusOrder();
            if (cursor_ < 0 || cursor_ >= static_cast<int>(order.size())) cursor_ = order.size() > 1 ? 1 : 0;
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) { OnKey(e); });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(FocusOrder().size()); };
        acc->name = [this](int id) {
            if (id == 0) return view_->GetStage() == ImportView::Stage::PreviewOfx ? wxString("Transactions to import") : wxString("Import");
            return Describe(FocusOrder()[id - 1]);
        };
        acc->role = [this](int id) {
            if (id == 0) return wxROLE_SYSTEM_LIST;
            int e = FocusOrder()[id - 1];
            if (e == kAccountItem) return wxROLE_SYSTEM_COMBOBOX;
            if (e <= kMoreBase) return wxROLE_SYSTEM_PUSHBUTTON;
            return view_->Rows()[e].toggleable ? wxROLE_SYSTEM_CHECKBUTTON : wxROLE_SYSTEM_LISTITEM;
        };
        acc->state = [this](int id) -> long {
            if (id == 0) return 0;
            long st = wxACC_STATE_SYSTEM_FOCUSABLE | wxACC_STATE_SYSTEM_SELECTABLE;
            int e = FocusOrder()[id - 1];
            if (e >= 0 && view_->Rows()[e].toggleable && view_->Rows()[e].include) st |= wxACC_STATE_SYSTEM_CHECKED;
            if (HasFocus() && cursor_ == id - 1) st |= wxACC_STATE_SYSTEM_FOCUSED | wxACC_STATE_SYSTEM_SELECTED;
            return st;
        };
        acc->value = [this](int id) {
            if (id == 0) return wxString();
            int e = FocusOrder()[id - 1];
            if (e == kAccountItem) return view_->Sum().accountName;
            if (e < 0) return wxString();
            return view_->Rows()[e].category;
        };
        acc->action = [this](int id) {
            if (id == 0) return;
            cursor_ = id - 1;
            Activate(false);
        };
        acc->actionName = [this](int id) {
            if (id == 0) return wxString();
            int e = FocusOrder()[id - 1];
            if (e == kAccountItem) return wxString("Choose account");
            if (e < 0) return wxString("Show");
            return view_->Rows()[e].toggleable ? wxString("Toggle") : wxString();
        };
        acc->focusedChild = [this] { return HasFocus() && cursor_ >= 0 ? cursor_ + 1 : 0; };
        acc->rect = [this](int id) {
            int e = FocusOrder()[id - 1];
            wxRect r = ItemRect(e);
            return wxRect(CalcScrolledPosition(r.GetPosition()), r.GetSize());
        };
        SetAccessible(acc);
    }
    void Update() {
        SetVirtualSize(-1, ContentHeight());
        Refresh();
    }
    bool AcceptsFocusFromKeyboard() const override { return view_->GetStage() == ImportView::Stage::PreviewOfx; }
    // A new review: show every row again unless it does not fit (decided at the next paint).
    void ResetLimits() {
        limit_.clear();
        limitDecided_ = false;
        cursor_ = -1;
        Scroll(0, 0);
    }

private:
    static constexpr int kAccountItem = -2;
    // What the keyboard moves through: the account picker, then every row in display order.
    std::vector<int> FocusOrder() const {
        std::vector<int> out;
        if (view_->GetStage() != ImportView::Stage::PreviewOfx) return out;
        out.push_back(kAccountItem);
        for (auto& sec : Sections()) {
            int shown = Shown(sec.first, static_cast<int>(sec.second.size()));
            for (int n = 0; n < shown; ++n) out.push_back(sec.second[n]);
            if (shown < static_cast<int>(sec.second.size())) out.push_back(kMoreBase - static_cast<int>(sec.first));
        }
        return out;
    }
    static constexpr int kMoreBase = -100;  // kMoreBase - kind: the "Show N more" row of a section
    int Shown(Kind k, int total) const {
        auto it = limit_.find(static_cast<int>(k));
        return it == limit_.end() ? total : std::min(total, it->second);
    }
    wxRect ItemRect(int e) const {
        if (e <= kMoreBase) {
            for (auto& z : hot_)
                if (z.what == Hot::More && z.item == kMoreBase - e) return z.r;
            return wxRect();
        }
        if (e == kAccountItem) {
            for (auto& z : hot_)
                if (z.what == Hot::Account) return z.r;
            return wxRect();
        }
        for (auto& [r, i] : rowRects_)
            if (i == e) return r;
        return wxRect();
    }
    wxString Describe(int e) const {
        if (e <= kMoreBase) return "Show the rest of " + sectionTitle(static_cast<Kind>(kMoreBase - e), view_->IsCsv());
        if (e == kAccountItem) return "Into account: " + view_->Sum().accountName + ". " + view_->Sum().accountHow;
        auto& r = view_->Rows()[e];
        if (r.kind == Kind::AcctId)
            return sectionTitle(r.kind, false) + ": " + view_->Sum().acctIdNote + " " + r.payee + (r.include ? ", ticked" : ", unticked: just this time");
        wxString s = sectionTitle(r.kind, view_->IsCsv()) + ": " + theme::date(r.date) + ", " + r.payee + ", " + amountText(r.amount);
        if (!r.category.empty()) s += ", " + r.category;
        if (!r.match.empty()) s += ", " + r.match;
        if (r.toggleable) s += r.include ? ", included" : ", left out";
        return s;
    }
    void EnsureVisible(int e) {
        wxRect r = ItemRect(e);
        if (r.IsEmpty()) return;
        int ppuX, ppuY;
        GetScrollPixelsPerUnit(&ppuX, &ppuY);
        if (ppuY <= 0) return;
        wxPoint top = CalcUnscrolledPosition(wxPoint(0, 0));
        int h = GetClientSize().y;
        if (r.y < top.y) Scroll(-1, std::max(0, (r.y - kSectionH) / ppuY));
        else if (r.GetBottom() > top.y + h) Scroll(-1, (r.GetBottom() - h) / ppuY + 2);
    }
    // Enter / F4 / Space on the cursor item.
    void Activate(bool space) {
        auto order = FocusOrder();
        if (cursor_ < 0 || cursor_ >= static_cast<int>(order.size())) return;
        int e = order[cursor_];
        wxRect r = ItemRect(e);
        wxPoint below = ClientToScreen(CalcScrolledPosition(wxPoint(r.x, r.GetBottom() + 2)));
        if (e == kAccountItem) {
            if (!space) view_->PickAccount(below);
            return;
        }
        if (e <= kMoreBase) {
            limit_.erase(kMoreBase - e);
            Update();
            return;
        }
        auto& row = view_->Rows()[e];
        if (space || row.kind != Kind::New) {
            if (row.toggleable) view_->ToggleInclude(row.item);
            return;
        }
        for (auto& z : hot_)
            if (z.what == Hot::Category && z.item == row.item)
                below = ClientToScreen(CalcScrolledPosition(wxPoint(z.r.x, z.r.GetBottom() + 2)));
        view_->PickCategory(row.item, below);
    }
    void OnKey(wxKeyEvent& e) {
        int k = e.GetKeyCode();
        if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
        auto order = FocusOrder();
        int n = static_cast<int>(order.size());
        if (n == 0) { e.Skip(); return; }
        auto move = [&](int to) {
            cursor_ = std::clamp(to, 0, n - 1);
            Refresh();
            int target = order[cursor_];
            CallAfter([this, target] { EnsureVisible(target); });
        };
        if (k == WXK_DOWN) { move(cursor_ + 1); return; }
        if (k == WXK_UP) { move(cursor_ - 1); return; }
        if (k == WXK_HOME) { move(0); return; }
        if (k == WXK_END) { move(n - 1); return; }
        if (k == WXK_PAGEDOWN) { move(cursor_ + std::max(1, GetClientSize().y / kRowH - 2)); return; }
        if (k == WXK_PAGEUP) { move(cursor_ - std::max(1, GetClientSize().y / kRowH - 2)); return; }
        if (k == WXK_SPACE && !e.HasAnyModifiers()) { Activate(true); return; }
        if ((k == WXK_RETURN || k == WXK_NUMPAD_ENTER || k == WXK_F4) && !e.ControlDown()) { Activate(false); return; }
        e.Skip();
    }
    void PaintCursor(wxDC& dc) {
        if (!HasFocus() || !theme::focusRings()) return;
        auto order = FocusOrder();
        if (cursor_ < 0 || cursor_ >= static_cast<int>(order.size())) return;
        wxRect r = ItemRect(order[cursor_]);
        if (r.IsEmpty()) return;
        dc.SetPen(wxPen(colors().accent, 2));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(r.Deflate(1), 4);
    }

    // Rows in display order, grouped by section.
    std::vector<std::pair<Kind, std::vector<int>>> Sections() const {
        std::vector<std::pair<Kind, std::vector<int>>> out;
        auto& rows = view_->Rows();
        for (Kind k : {Kind::AcctId, Kind::New, Kind::Rewrite, Kind::Match, Kind::Duplicate, Kind::Outstanding}) {
            std::vector<int> idx;
            for (int i = 0; i < static_cast<int>(rows.size()); ++i)
                if (rows[i].kind == k) idx.push_back(i);
            if (!idx.empty()) out.push_back({k, idx});
        }
        return out;
    }
    bool DoneOfx() const { return view_->GetStage() == ImportView::Stage::Done && view_->Done().account != tf::kNoId; }
    static bool Passes(const ImportView::DoneRow& r, DoneFilter f) {
        switch (f) {
            case DoneFilter::All: return true;
            case DoneFilter::ThisImport: return r.mark == Mark::Added || r.mark == Mark::Matched;
            case DoneFilter::Added: return r.mark == Mark::Added;
            case DoneFilter::NotCleared: return r.mark == Mark::Outstanding || r.mark == Mark::Open;
        }
        return true;
    }
    // Visible done rows grouped by band (0 after statement, 1 statement, 2 before).
    std::vector<std::pair<int, std::vector<int>>> DoneBands() const {
        std::vector<std::pair<int, std::vector<int>>> out;
        auto& rows = view_->DoneRows();
        for (int b : {0, 1, 2}) {
            std::vector<int> idx;
            for (int i = 0; i < static_cast<int>(rows.size()); ++i)
                if (rows[i].band == b && Passes(rows[i], view_->GetDoneFilter())) idx.push_back(i);
            if (!idx.empty()) out.push_back({b, idx});
        }
        return out;
    }
    int ContentHeight() const {
        if (DoneOfx()) {
            int h = (theme::kPadLarge - 4) + kSummaryH + kGapY + kToolH + kColHeadH + 16;
            for (auto& b : DoneBands()) h += kSectionH + static_cast<int>(b.second.size()) * kRowH;
            return h;
        }
        if (view_->GetStage() == ImportView::Stage::PreviewInv) return InvContentHeight();
        if (view_->GetStage() != ImportView::Stage::PreviewOfx) return std::max(400, 180 + static_cast<int>(NoteLines().size()) * 20);
        auto secs = Sections();
        int h = (theme::kPadLarge - 4) + kSummaryH + kGapY + kColHeadH + kFooterH + 12;
        for (auto& s : secs) {
            int total = static_cast<int>(s.second.size()), shown = Shown(s.first, total);
            h += kSectionH + shown * kRowH + (shown < total ? kRowH : 0);
        }
        return h;
    }

    const HotZone* HitTest(wxPoint p) const {
        for (auto& z : hot_)
            if (z.r.Contains(p)) return &z;
        return nullptr;
    }
    void OnMotion(wxMouseEvent& e) {
        wxPoint p = CalcUnscrolledPosition(e.GetPosition());
        int row = -1;
        for (auto& [r, idx] : rowRects_)
            if (r.Contains(p)) { row = idx; break; }
        const HotZone* hz = HitTest(p);
        bool pick = hz && hz->what == Hot::Account;
        if (pick != hoverPick_) { hoverPick_ = pick; Refresh(); }
        bool hand = hz != nullptr || (view_->GetStage() == ImportView::Stage::Empty && dropRect_.Contains(p));
        SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        if (row != hoverRow_) { hoverRow_ = row; Refresh(); }
    }
    void OnClick(wxMouseEvent& e) {
        wxPoint p = CalcUnscrolledPosition(e.GetPosition());
        if (view_->GetStage() == ImportView::Stage::Empty && dropRect_.Contains(p)) { view_->ChooseFile(); return; }
        const HotZone* z = HitTest(p);
        if (!z) return;
        HotZone hit = *z;  // the action rebuilds hot_
        wxPoint below = ClientToScreen(CalcScrolledPosition(wxPoint(hit.r.x, hit.r.GetBottom() + 2)));
        switch (hit.what) {
            case Hot::Toggle: view_->ToggleInclude(hit.item); break;
            case Hot::Section: {
                Kind k = static_cast<Kind>(hit.item);
                bool master = hit.item == -1;
                bool allOn = true;
                for (auto& r : view_->Rows())
                    if ((master ? (r.kind == Kind::New || r.kind == Kind::Match) : r.kind == k) && r.toggleable && !r.include) allOn = false;
                view_->SetSectionIncluded(k, !allOn);
                break;
            }
            case Hot::Category: view_->PickCategory(hit.item, below); break;
            case Hot::Account: view_->PickAccount(below); break;
            case Hot::Filter: view_->SetDoneFilter(static_cast<DoneFilter>(hit.item)); break;
            case Hot::More:
                limit_.erase(hit.item);
                Update();
                break;
            case Hot::InvToggle: view_->ToggleInvInclude(hit.item); break;
            case Hot::InvSection: {
                auto a = static_cast<tf::InvImportAction>(hit.item);
                bool allOn = true;
                if (auto* p = view_->InvPlan())
                    for (auto& it : p->items)
                        if (it.action == a && !it.include) allOn = false;
                view_->SetInvSectionIncluded(a, !allOn);
                break;
            }
            case Hot::InvOther: view_->PickInvOther(hit.item, below); break;
            case Hot::InvSec: view_->EditInvSecurity(hit.item); break;
            case Hot::InvRemember: view_->ToggleInvRemember(hit.item); break;
        }
    }

    void Text(wxDC& dc, const wxString& s, int x, int y, const wxFont& f, const wxColour& col) {
        dc.SetFont(f);
        dc.SetTextForeground(col);
        dc.DrawText(s, x, y);
    }
    int TextW(wxDC& dc, const wxString& s, const wxFont& f) {
        dc.SetFont(f);
        return dc.GetTextExtent(s).x;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        hot_.clear();
        rowRects_.clear();
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = std::max(sz.x - theme::kPadLarge, 900);
        int top = theme::kPadLarge - 4;
        switch (view_->GetStage()) {
            case ImportView::Stage::Empty: PaintEmpty(dc, left, right, top); break;
            case ImportView::Stage::PreviewQif: PaintResult(dc, left, right, top); break;
            case ImportView::Stage::Done:
                if (DoneOfx()) PaintDone(dc, left, right, top);
                else PaintResult(dc, left, right, top);
                break;
            case ImportView::Stage::PreviewOfx:
                DecideLimits();
                PaintReview(dc, left, right, top);
                PaintCursor(dc);
                break;
            case ImportView::Stage::MapCsv: break;
            case ImportView::Stage::PreviewInv: PaintInvReview(dc, left, right, top); break;
        }
    }

    // A long review that does not fit: the matched section (bank items already in the register,
    // the least to check) shows the rows that fit and a "Show N more" row, so the new items, the
    // ones already imported and the bank's totals stay in view. Decided once per review.
    void DecideLimits() {
        if (limitDecided_) return;
        int avail = GetClientSize().y;
        if (avail < 200) return;
        limitDecided_ = true;
        int over = ContentHeight() - avail;
        if (over <= 0) return;
        for (auto& [kind, idx] : Sections()) {
            if (kind != Kind::Match) continue;
            int total = static_cast<int>(idx.size());
            int hide = (over + kRowH - 1) / kRowH + 1;  // + the "Show more" row itself
            if (total - hide >= 3) limit_[static_cast<int>(kind)] = total - hide;
        }
        SetVirtualSize(-1, ContentHeight());
    }

    void PaintEmpty(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        dropRect_ = wxRect(left, top, right - left, 260);
        theme::fillRoundRect(dc, dropRect_, 10, c.surface, c.borderStrong);
        dc.SetPen(wxPen(c.borderStrong, 1, wxPENSTYLE_SHORT_DASH));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(dropRect_.Deflate(10), 8);
        wxString t1 = "Drop a bank file here";
        dc.SetFont(theme::font(Font::Big));
        auto s1 = dc.GetTextExtent(t1);
        Text(dc, t1, dropRect_.x + (dropRect_.width - s1.x) / 2, dropRect_.y + 80, theme::font(Font::Big), c.text);
        wxString t2 = "OFX / QFX statements and CSV exports are matched against your register; QIF files import whole books. Or click to choose a file.";
        dc.SetFont(theme::font(Font::Body));
        auto s2 = dc.GetTextExtent(t2);
        Text(dc, t2, dropRect_.x + (dropRect_.width - s2.x) / 2, dropRect_.y + 124, theme::font(Font::Body), c.textMuted);
    }

    void PaintResult(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        wxRect card(left, top, right - left, 120);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);
        bool done = view_->GetStage() == ImportView::Stage::Done;
        theme::fillRoundRect(dc, wxRect(card.x + 24, card.y + 30, 60, 60), 30, done ? c.positiveSoft : c.accentSoft);
        wxString glyph = done ? wxString(L"\x2713") : wxString(L"\x2193");
        dc.SetFont(theme::font(Font::Big));
        auto gs = dc.GetTextExtent(glyph);
        Text(dc, glyph, card.x + 54 - gs.x / 2, card.y + 60 - gs.y / 2, theme::font(Font::Big), done ? c.positive : c.accent);
        Text(dc, done ? "Import complete" : "Ready to import QIF", card.x + 104, card.y + 32, theme::font(Font::Title), c.text);
        Text(dc, view_->ResultText(), card.x + 104, card.y + 64, theme::font(Font::Body), c.textMuted);
        // what the file holds that the import skips (or skipped), as the review of a statement says it
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.warning);
        int y = card.GetBottom() + 10;
        for (auto& note : NoteLines()) {
            theme::drawTextEllipsized(dc, note, left + 4, y, right - left - 8);
            y += 20;
        }
    }
    // the QIF notes, at most kNoteLines of them ("and 12 more")
    static constexpr int kNoteLines = 12;
    std::vector<wxString> NoteLines() const {
        std::vector<wxString> out;
        auto& notes = view_->QifNotes();
        for (size_t i = 0; i < notes.size() && i < static_cast<size_t>(kNoteLines); ++i) out.push_back(theme::u8(notes[i]));
        if (notes.size() > static_cast<size_t>(kNoteLines)) out.push_back(wxString::Format("and %d more", static_cast<int>(notes.size()) - kNoteLines));
        return out;
    }

    // ---- OFX review ----
    void PaintSummary(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        auto& s = view_->Sum();
        theme::fillRoundRect(dc, r, 8, c.surface, c.border);
        const int cells = 4;
        int cw = r.width / cells;
        auto label = [&](int i, const wxString& t) { Text(dc, theme::upper(t), r.x + i * cw + 20, r.y + 16, capsFont(), c.textMuted); };
        auto value = [&](int i, const wxString& t, const wxColour& col) { Text(dc, t, r.x + i * cw + 20, r.y + 29, metricFont(), col); };
        auto sub = [&](int i, const wxString& t, const wxColour& col) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(col);
            theme::drawTextEllipsized(dc, t, r.x + i * cw + 20, r.y + 64, cw - 36);
        };
        dc.SetPen(wxPen(c.border));
        for (int i = 1; i < cells; ++i) dc.DrawLine(r.x + i * cw, r.y + 16, r.x + i * cw, r.GetBottom() - 15);

        // 1. target account (picker)
        label(0, "Into account");
        wxString acct = s.accountName.empty() ? wxString("Choose account") : s.accountName;
        int aw = TextW(dc, acct, metricFont());
        wxRect pick(r.x + 12, r.y + 27, aw + 40, 34);
        if (hoverPick_) theme::fillRoundRect(dc, pick, 6, c.surfaceAlt);
        value(0, acct, s.accountRecognised ? c.text : c.warning);
        dc.SetPen(wxPen(c.textMuted, 1));
        int chx = r.x + 20 + aw + 10, chy = r.y + 45;
        wxPoint chev[3] = {{chx, chy - 2}, {chx + 4, chy + 2}, {chx + 8, chy - 2}};
        dc.DrawLines(3, chev);
        hot_.push_back({pick, Hot::Account, 0});
        sub(0, s.accountHow, s.accountRecognised ? c.textMuted : c.warning);

        // A card, line of credit or loan reads as what is owed: charges +, payments -.
        const bool owed = view_->OwedView();
        auto shown = [owed](tf::Money m) { return owed ? -m : m; };

        // 2. statement balance
        label(1, owed ? "Statement: owed" : "Statement balance");
        if (s.hasStmtBalance) {
            value(1, amountText(shown(s.stmtBalance)), c.text);
            sub(1, (view_->IsCsv() ? "Balance column on " : owed ? "The statement's balance owed on " : "Bank's ledger balance on ") +
                       theme::date(s.stmtDate),
                c.textMuted);
        } else {
            value(1, kDash, c.textFaint);
            sub(1, view_->IsCsv() ? "No balance column in this file" : "Not in file", c.textMuted);
        }

        // 3. cleared after import vs statement
        label(2, owed ? "Cleared owed after import" : "Cleared after import");
        tf::Money diff = shown(s.stmtBalance - s.clearedAfter);
        bool ok = s.hasStmtBalance && diff.isZero();
        value(2, amountText(shown(s.clearedAfter)), ok ? c.positive : c.text);
        if (!s.hasStmtBalance)
            sub(2, "was " + amountText(shown(s.clearedNow)), c.textMuted);
        else if (ok)
            sub(2, wxString(L"\x2713 ") + "Equals statement " + kDash + " reconcile will balance", c.positive);
        else
            sub(2, "Differs from statement by " + amountText(diff), c.warning);

        // 4. register balance
        label(3, owed ? "Owed after import" : "Register balance");
        value(3, amountText(shown(s.registerAfter)), c.text);
        tf::Money delta = shown(s.registerAfter - s.registerNow);
        wxString d = delta.isZero() ? wxString("unchanged") : amountText(delta, true);
        sub(3, "now " + amountText(shown(s.registerNow)) + "  " + kArrow + "  " + d + " from " +
                   wxString::Format("%d new", s.newIncluded),
            c.textMuted);
    }

    void PaintReview(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        auto& rows = view_->Rows();
        auto& s = view_->Sum();
        const bool owed = view_->OwedView();
        auto asShown = [owed](tf::Money m) { return owed ? -m : m; };
        PaintSummary(dc, wxRect(left, top, right - left, kSummaryH));

        auto secs = Sections();
        int ty = top + kSummaryH + kGapY;
        int bodyH = kColHeadH + kFooterH;
        for (auto& sec : secs) {
            int total = static_cast<int>(sec.second.size()), shown = Shown(sec.first, total);
            bodyH += kSectionH + shown * kRowH + (shown < total ? kRowH : 0);
        }
        wxRect card(left, ty, right - left, bodyH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);

        // columns
        int w = card.width;
        int xChk = card.x + 18;
        int xDate = card.x + 50;
        int xPayee = card.x + 148;
        int xBank = xPayee + w * 19 / 100;
        int xCat = xBank + w * 24 / 100;
        int xMatch = xCat + w * 20 / 100;
        int xAmt = card.GetRight() - 20;
        int wPayee = xBank - xPayee - 16, wBank = xCat - xBank - 16, wCat = xMatch - xCat - 16, wMatch = xAmt - 110 - xMatch;

        // header
        int hy = ty + (kColHeadH - 12) / 2;
        {
            int on = 0, total = 0;
            for (auto& r : rows)
                if (r.toggleable && (r.kind == Kind::New || r.kind == Kind::Match)) { ++total; on += r.include; }
            wxRect box(xChk, ty + (kColHeadH - 16) / 2, 16, 16);
            drawCheckbox(dc, box, on == 0 ? 0 : (on == total ? 1 : 2));
            // master toggle acts on New + Matched together
            hot_.push_back({box.Inflate(6), Hot::Section, -1});
        }
        auto head = [&](const wxString& t, int x) { Text(dc, t, x, hy, capsFont(), c.textMuted); };
        head("DATE", xDate);
        head("PAYEE", xPayee);
        head("BANK DESCRIPTION", xBank);
        head("CATEGORY", xCat);
        head("MATCH", xMatch);
        dc.SetFont(capsFont());
        dc.SetTextForeground(c.textMuted);
        theme::drawTextRight(dc, owed ? wxString(L"OWED + / \x2212") : wxString("AMOUNT"), xAmt, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, ty + kColHeadH - 1, card.GetRight(), ty + kColHeadH - 1);

        int y = ty + kColHeadH;
        for (auto& [kind, idx] : secs) {
            // section band
            wxRect band(card.x + 1, y, card.width - 2, kSectionH);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(band);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(card.x, y + kSectionH - 1, card.GetRight(), y + kSectionH - 1);
            int toggleable = 0, on = 0;
            tf::Money subtotal;
            for (int i : idx) {
                if (rows[i].toggleable) { ++toggleable; on += rows[i].include; }
                if (rows[i].include || rows[i].kind == Kind::Outstanding || rows[i].kind == Kind::Duplicate) subtotal += rows[i].amount;
            }
            int bcy = y + kSectionH / 2;
            if (toggleable) {
                wxRect box(xChk, bcy - 8, 16, 16);
                drawCheckbox(dc, box, on == 0 ? 0 : (on == toggleable ? 1 : 2));
                hot_.push_back({box.Inflate(6), Hot::Section, static_cast<int>(kind)});
            }
            wxString title = sectionTitle(kind, view_->IsCsv());
            const wxFont& tf = theme::font(Font::BodyBold);
            dc.SetFont(tf);
            int th = dc.GetTextExtent(title).y;
            Text(dc, title, xDate, bcy - th / 2, tf, c.text);
            int tx = xDate + TextW(dc, title, tf) + 8;
            // count badge
            wxString cnt = wxString::Format("%d", static_cast<int>(idx.size()));
            int cwid = TextW(dc, cnt, theme::font(Font::SmallBold)) + 14;
            bool attention = kind == Kind::Rewrite || kind == Kind::AcctId;
            wxColour badgeBg = kind == Kind::New ? c.accentSoft : attention ? c.warningSoft : c.border;
            wxColour badgeFg = kind == Kind::New ? c.accent : attention ? c.warning : c.textMuted;
            theme::fillRoundRect(dc, wxRect(tx, bcy - 9, cwid, 18), 9, badgeBg);
            dc.SetFont(theme::font(Font::SmallBold));
            int ch = dc.GetTextExtent(cnt).y;
            Text(dc, cnt, tx + 7, bcy - ch / 2, theme::font(Font::SmallBold), badgeFg);
            tx += cwid + 14;
            wxString note;
            switch (kind) {
                case Kind::New:
                    note = "Will be added to " + s.accountName + " as cleared. " +
                           (owed ? wxString("Charges add to what you owe; payments and refunds reduce it.") : wxString("Check the category."));
                    break;
                case Kind::Match: note = "Already in your register. Import stamps the bank ID and marks them cleared."; break;
                case Kind::Duplicate:
                    note = view_->IsCsv() ? "Imported before, or already reconciled in your register. Skipped."
                                          : "This file was imported before. Nothing to do.";
                    break;
                case Kind::Outstanding: note = "Not cleared by the bank yet; stays uncleared and outstanding at reconcile."; break;
                case Kind::Rewrite: note = s.rewriteNote; break;
                case Kind::AcctId: note = s.acctIdNote; break;
            }
            dc.SetFont(theme::font(Font::Small));
            int nh = dc.GetTextExtent(note).y;
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, note, tx, bcy - nh / 2, xMatch + wMatch - tx);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(c.text);
            int sh = dc.GetTextExtent("0").y;
            if (kind != Kind::AcctId) theme::drawTextRight(dc, amountText(asShown(subtotal)), xAmt, bcy - sh / 2);
            y += kSectionH;

            const size_t shown = static_cast<size_t>(Shown(kind, static_cast<int>(idx.size())));
            for (size_t n = 0; n < shown; ++n) {
                int i = idx[n];
                auto& r = rows[i];
                wxRect rr(card.x + 1, y, card.width - 2, kRowH);
                rowRects_.push_back({rr, i});
                if (hoverRow_ == i) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(c.rowHover));
                    dc.DrawRectangle(rr);
                }
                if (n > 0) {
                    dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                    dc.DrawLine(xDate, y, card.GetRight() - 1, y);
                }
                bool dim = r.toggleable && !r.include && r.kind != Kind::AcctId;
                wxColour txt = dim ? c.textFaint : c.text;
                wxColour mut = dim ? c.textFaint : c.textMuted;
                int cy = y + kRowH / 2;
                const wxFont& body = theme::font(Font::Body);
                dc.SetFont(body);
                int ry = cy - dc.GetTextExtent("Ag").y / 2;
                if (r.toggleable) {
                    wxRect box(xChk, cy - 8, 16, 16);
                    drawCheckbox(dc, box, r.include ? 1 : 0);
                    hot_.push_back({box.Inflate(6), Hot::Toggle, r.item});
                } else if (r.kind == Kind::Outstanding) {
                    dc.SetPen(wxPen(c.borderStrong, 1));
                    dc.SetBrush(*wxTRANSPARENT_BRUSH);
                    dc.DrawCircle(xChk + 8, cy, 5);
                }
                if (r.kind == Kind::AcctId) {
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(txt);
                    theme::drawTextEllipsized(dc, r.payee, xDate, ry, xMatch - xDate - 16);
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(mut);
                    theme::drawTextEllipsized(dc, r.match, xMatch, cy - dc.GetTextExtent("Ag").y / 2, xAmt - xMatch);
                    y += kRowH;
                    continue;
                }
                Text(dc, theme::date(r.date), xDate, ry, body, mut);
                dc.SetFont(r.kind == Kind::New ? theme::font(Font::BodyBold) : body);
                dc.SetTextForeground(txt);
                theme::drawTextEllipsized(dc, r.payee, xPayee, ry, wPayee);
                dc.SetFont(body);
                dc.SetTextForeground(mut);
                theme::drawTextEllipsized(dc, r.bank, xBank, ry, wBank);
                if (r.kind == Kind::New) {
                    // category picker pill
                    wxString cat = r.category.empty() ? wxString("Choose category") : r.category;
                    int cw = std::min(TextW(dc, cat, body) + 34, wCat);
                    wxRect pill(xCat - 8, cy - 12, cw, 24);
                    bool hov = hoverRow_ == i;
                    theme::fillRoundRect(dc, pill, 5, hov ? c.surface : c.surfaceAlt, hov ? c.borderStrong : c.border);
                    dc.SetFont(body);
                    dc.SetTextForeground(r.category.empty() || r.catWarn ? c.warning : txt);
                    theme::drawTextEllipsized(dc, cat, xCat, ry, cw - 30);
                    dc.SetPen(wxPen(c.textMuted, 1));
                    int chx = pill.GetRight() - 15;
                    wxPoint chev[3] = {{chx, cy - 2}, {chx + 4, cy + 2}, {chx + 8, cy - 2}};
                    dc.DrawLines(3, chev);
                    hot_.push_back({pill, Hot::Category, r.item});
                } else {
                    dc.SetTextForeground(mut);
                    theme::drawTextEllipsized(dc, r.category, xCat, ry, wCat);
                }
                if (r.catWarn && r.kind != Kind::New) dc.SetTextForeground(c.warning);
                else if (r.kind == Kind::New && r.match.StartsWith("Possible match")) dc.SetTextForeground(c.warning);
                else dc.SetTextForeground(r.kind == Kind::New ? (dim ? c.textFaint : c.accent) : (r.match == "Same day" ? c.textFaint : mut));
                dc.SetFont(theme::font(Font::Small));
                int sy = cy - dc.GetTextExtent("Ag").y / 2;
                theme::drawTextEllipsized(dc, r.match, xMatch, sy, wMatch);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(dim ? c.textFaint : (r.amount.cents > 0 ? c.positive : c.text));
                theme::drawTextRight(dc, amountText(asShown(r.amount)), xAmt, ry);
                y += kRowH;
            }
            if (shown < idx.size()) {
                // the rest of a long section, one click (or Enter) away
                int more = static_cast<int>(idx.size() - shown);
                tf::Money rest;
                for (size_t n = shown; n < idx.size(); ++n) rest += rows[idx[n]].amount;
                if (owed) rest = -rest;
                wxRect mr(card.x + 1, y, card.width - 2, kRowH);
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                dc.DrawLine(xDate, y, card.GetRight() - 1, y);
                int cy = y + kRowH / 2;
                dc.SetFont(theme::font(Font::BodyBold));
                int mth = dc.GetTextExtent("Ag").y;
                wxString label = wxString::Format(L"Show %d more \x2193", more);
                dc.SetTextForeground(c.accent);
                dc.DrawText(label, xDate, cy - mth / 2);
                int lw = dc.GetTextExtent(label).x;
                dc.SetFont(theme::font(Font::Small));
                int msh = dc.GetTextExtent("Ag").y;
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(L"matched the same way, " + amountText(rest) + " together", xDate + lw + 12, cy - msh / 2);
                hot_.push_back({mr, Hot::More, static_cast<int>(kind)});
                y += kRowH;
            }
        }

        // footer: the bank's own arithmetic (all statement items) and the tie-out of its opening
        // balance to what was last reconciled here.
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, y, card.GetRight(), y);
        int fcy = y + kFooterH / 2;
        dc.SetFont(theme::font(Font::Small));
        int fh = dc.GetTextExtent("Ag").y;
        dc.SetFont(theme::font(Font::Numeric));
        int nh = dc.GetTextExtent("0").y;
        int x = xAmt;
        auto piece = [&](const wxString& lab, const wxString& v, const wxColour& col, bool bold) {
            const wxFont& vf = theme::font(bold ? Font::NumericBold : Font::Numeric);
            int vw = TextW(dc, v, vf);
            Text(dc, v, x - vw, fcy - nh / 2, vf, col);
            x -= vw + 5;
            int lw = TextW(dc, lab, theme::font(Font::Small));
            Text(dc, lab, x - lw, fcy - fh / 2, theme::font(Font::Small), c.textMuted);
            x -= lw + 14;
        };
        const auto& bank = s.bank;
        if (owed && bank.closing) {
            // the card's arithmetic: owed at the start + charges - payments = owed at the end
            piece("= Owed at end", amountText(-*bank.closing), c.text, true);
            piece(kMinus + " Payments", theme::money(bank.deposits), c.positive, false);
            piece("+ Charges", theme::money(bank.withdrawals.abs()), c.text, false);
            piece("Card: owed at start", amountText(-*bank.opening), c.text, false);
        } else if (owed) {
            piece("Net owed", amountText(-bank.net(), true), c.text, true);
            piece(kMinus + " Payments", theme::money(bank.deposits), c.positive, false);
            piece("Card: charges", theme::money(bank.withdrawals.abs()), c.text, false);
        } else if (bank.closing) {
            piece("= Closing", theme::money(*bank.closing), c.text, true);
            piece(kMinus + " Out", theme::money(bank.withdrawals.abs()), c.text, false);
            piece("+ In", theme::money(bank.deposits), c.positive, false);
            piece("Bank: opening", theme::money(*bank.opening), c.text, false);
        } else {
            piece("Net", amountText(bank.net(), true), c.text, true);
            piece(kMinus + " Out", theme::money(bank.withdrawals.abs()), c.text, false);
            piece("Bank: in", theme::money(bank.deposits), c.positive, false);
        }
        wxString tie;
        wxColour tieCol = c.textMuted;
        if (bank.opening && s.hasRec) {
            tf::Money d = *bank.opening - s.recBalance;
            if (d.isZero()) {
                tie = wxString(L"\x2713 ") + "Opening equals your balance reconciled through " + theme::date(s.recDate);
                tieCol = c.positive;
            } else {
                tie = "Opening differs from your reconciled balance (" + theme::date(s.recDate) + ") by " + amountText(d);
                tieCol = c.warning;
            }
        } else {
            tie = view_->IsCsv() ? "Matched on amount, date within 5 days, payee and check number"
                                 : "Matched on amount, date within 5 days and check number";
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(tieCol);
        theme::drawTextEllipsized(dc, tie, xChk, fcy - fh / 2, x - xChk - 8);
    }

    // ---- investment statement review ----
    std::vector<std::pair<tf::InvImportAction, std::vector<int>>> InvSections() const {
        std::vector<std::pair<tf::InvImportAction, std::vector<int>>> out;
        auto* p = view_->InvPlan();
        if (!p) return out;
        for (auto a : {tf::InvImportAction::New, tf::InvImportAction::Match, tf::InvImportAction::Duplicate}) {
            std::vector<int> idx;
            for (int i = 0; i < static_cast<int>(p->items.size()); ++i)
                if (p->items[i].action == a) idx.push_back(i);
            std::stable_sort(idx.begin(), idx.end(), [&](int x, int y) { return p->items[x].src.date.ymd < p->items[y].src.date.ymd; });
            if (!idx.empty()) out.push_back({a, idx});
        }
        return out;
    }
    // a matched security whose statement id (CUSIP) the import remembers only if the user ticks it
    static bool AsksToRemember(const tf::InvPlan& p, int k) {
        auto& s = p.securities[static_cast<size_t>(k)];
        return s.securityId != tf::kNoId && s.uidMemory == tf::InvUidMemory::Ask && tf::invSecurityInUse(p, k);
    }
    int NewSecurityCount() const {
        auto* p = view_->InvPlan();
        int n = 0;
        if (p)
            for (int k = 0; k < static_cast<int>(p->securities.size()); ++k)
                n += p->securities[static_cast<size_t>(k)].securityId == tf::kNoId || AsksToRemember(*p, k);
        return n;
    }
    int InvContentHeight() const {
        int h = (theme::kPadLarge - 4) + kSummaryH + kGapY + kColHeadH + kFooterH + 12;
        for (auto& s : InvSections()) h += kSectionH + static_cast<int>(s.second.size()) * kRowH;
        int ns = NewSecurityCount();
        if (ns) h += kGapY + kSectionH + ns * kRowH + 8;
        if (auto* p = view_->InvPlan()) h += static_cast<int>(p->stmt.notes.size()) * 20;
        return h + 20;
    }

    void PaintInvSummary(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        auto& s = view_->InvSum();
        theme::fillRoundRect(dc, r, 8, c.surface, c.border);
        const int cells = 4;
        int cw = r.width / cells;
        auto label = [&](int i, const wxString& t) { Text(dc, theme::upper(t), r.x + i * cw + 20, r.y + 16, capsFont(), c.textMuted); };
        auto value = [&](int i, const wxString& t, const wxColour& col) { Text(dc, t, r.x + i * cw + 20, r.y + 29, metricFont(), col); };
        auto sub = [&](int i, const wxString& t, const wxColour& col) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(col);
            theme::drawTextEllipsized(dc, t, r.x + i * cw + 20, r.y + 64, cw - 36);
        };
        dc.SetPen(wxPen(c.border));
        for (int i = 1; i < cells; ++i) dc.DrawLine(r.x + i * cw, r.y + 16, r.x + i * cw, r.GetBottom() - 15);
        label(0, "Into account");
        wxString acct = s.accountName.empty() ? wxString("Choose account") : s.accountName;
        int aw = TextW(dc, acct, metricFont());
        wxRect pick(r.x + 12, r.y + 27, aw + 40, 34);
        if (hoverPick_) theme::fillRoundRect(dc, pick, 6, c.surfaceAlt);
        value(0, acct, s.accountRecognised ? c.text : c.warning);
        dc.SetPen(wxPen(c.textMuted, 1));
        int chx = r.x + 20 + aw + 10, chy = r.y + 45;
        wxPoint chev[3] = {{chx, chy - 2}, {chx + 4, chy + 2}, {chx + 8, chy - 2}};
        dc.DrawLines(3, chev);
        hot_.push_back({pick, Hot::Account, 0});
        sub(0, s.accountHow, s.accountRecognised ? c.textMuted : c.warning);

        label(1, "Statement cash");
        if (s.hasStmtCash) {
            value(1, amountText(s.stmtCash), c.text);
            sub(1, "Broker's cash balance on " + theme::date(s.stmtDate), c.textMuted);
        } else {
            value(1, kDash, c.textFaint);
            sub(1, "No cash balance in the file", c.textMuted);
        }

        label(2, "Cash after import");
        bool ok = s.hasStmtCash && (s.stmtCash - s.cashAfter).isZero();
        value(2, amountText(s.cashAfter), ok ? c.positive : c.text);
        if (ok) sub(2, wxString(L"\x2713 ") + "Equals the broker's cash", c.positive);
        else if (s.hasStmtCash) sub(2, "Broker says " + amountText(s.stmtCash) + "; now " + amountText(s.cashNow), c.textMuted);
        else sub(2, "now " + amountText(s.cashNow), c.textMuted);

        label(3, "Securities");
        value(3, s.conflictSecs ? wxString::Format("%d matched, %d new, %d to choose", s.matchedSecs, s.newSecs, s.conflictSecs)
                                : wxString::Format("%d matched, %d new", s.matchedSecs, s.newSecs),
              s.conflictSecs ? c.warning : c.text);
        sub(3, s.newSymbols.empty() ? wxString("Matched by ticker or CUSIP") : "Created on import: " + s.newSymbols,
            s.newSymbols.empty() ? c.textMuted : c.accent);
    }

    void PaintInvReview(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        auto* p = view_->InvPlan();
        if (!p) return;
        auto& L = *ctx_.ledger;
        PaintInvSummary(dc, wxRect(left, top, right - left, kSummaryH));
        auto secs = InvSections();
        int ty = top + kSummaryH + kGapY;
        int bodyH = kColHeadH + kFooterH;
        for (auto& sec : secs) bodyH += kSectionH + static_cast<int>(sec.second.size()) * kRowH;
        wxRect card(left, ty, right - left, bodyH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);

        int w = card.width;
        int xChk = card.x + 18, xDate = card.x + 50, xAction = card.x + 148;
        int xSec = xAction + 118;
        int xCash = card.GetRight() - 20;
        int xFees = xCash - 130, xPrice = xFees - 96, xShares = xPrice - 110;
        int xNote = xSec + std::max(190, w * 17 / 100);
        int wSec = xNote - xSec - 14, wNote = xShares - 96 - xNote;
        int hy = ty + (kColHeadH - 12) / 2;
        auto head = [&](const wxString& t, int x) { Text(dc, t, x, hy, capsFont(), c.textMuted); };
        head("DATE", xDate);
        head("ACTION", xAction);
        head("SECURITY", xSec);
        head("DETAILS", xNote);
        dc.SetFont(capsFont());
        dc.SetTextForeground(c.textMuted);
        theme::drawTextRight(dc, "SHARES", xShares, hy);
        theme::drawTextRight(dc, "PRICE", xPrice, hy);
        theme::drawTextRight(dc, "FEES", xFees, hy);
        theme::drawTextRight(dc, "CASH", xCash, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, ty + kColHeadH - 1, card.GetRight(), ty + kColHeadH - 1);

        int y = ty + kColHeadH;
        for (auto& [kind, idx] : secs) {
            wxRect band(card.x + 1, y, card.width - 2, kSectionH);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(band);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(card.x, y + kSectionH - 1, card.GetRight(), y + kSectionH - 1);
            int bcy = y + kSectionH / 2;
            bool toggle = kind != tf::InvImportAction::Duplicate;
            if (toggle) {
                int on = 0;
                for (int i : idx) on += p->items[i].include;
                wxRect box(xChk, bcy - 8, 16, 16);
                drawCheckbox(dc, box, on == 0 ? 0 : (on == static_cast<int>(idx.size()) ? 1 : 2));
                hot_.push_back({box.Inflate(6), Hot::InvSection, static_cast<int>(kind)});
            }
            wxString title = kind == tf::InvImportAction::New ? wxString("New") : kind == tf::InvImportAction::Match ? wxString("Matched to register")
                                                                                                                    : wxString("Already in the account");
            const wxFont& tfnt = theme::font(Font::BodyBold);
            dc.SetFont(tfnt);
            int th = dc.GetTextExtent(title).y;
            Text(dc, title, xDate, bcy - th / 2, tfnt, c.text);
            int tx = xDate + TextW(dc, title, tfnt) + 8;
            wxString cnt = wxString::Format("%d", static_cast<int>(idx.size()));
            int cwid = TextW(dc, cnt, theme::font(Font::SmallBold)) + 14;
            bool isNew = kind == tf::InvImportAction::New;
            theme::fillRoundRect(dc, wxRect(tx, bcy - 9, cwid, 18), 9, isNew ? c.accentSoft : c.border);
            dc.SetFont(theme::font(Font::SmallBold));
            Text(dc, cnt, tx + 7, bcy - dc.GetTextExtent(cnt).y / 2, theme::font(Font::SmallBold), isNew ? c.accent : c.textMuted);
            tx += cwid + 14;
            wxString note = isNew ? wxString("Recorded as investment transactions: holdings, lots, cost basis and gains follow, as if entered by hand.")
                            : kind == tf::InvImportAction::Match ? wxString("Already in the register without a bank id: import stamps it and marks it cleared.")
                                                                  : wxString("Imported before (same id, or the same date, action, security, shares and amount). Skipped.");
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, note, tx, bcy - dc.GetTextExtent("Ag").y / 2, xCash - 140 - tx);
            y += kSectionH;

            for (size_t n = 0; n < idx.size(); ++n, y += kRowH) {
                int i = idx[n];
                auto& it = p->items[i];
                auto& s = it.src;
                wxRect rr(card.x + 1, y, card.width - 2, kRowH);
                rowRects_.push_back({rr, i});
                if (hoverRow_ == i) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(c.rowHover));
                    dc.DrawRectangle(rr);
                }
                if (n > 0) {
                    dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                    dc.DrawLine(xDate, y, card.GetRight() - 1, y);
                }
                bool dim = (toggle && !it.include) || kind == tf::InvImportAction::Duplicate;
                wxColour txt = dim ? c.textFaint : c.text, mut = dim ? c.textFaint : c.textMuted;
                int cy = y + kRowH / 2;
                const wxFont& body = theme::font(Font::Body);
                dc.SetFont(body);
                int ry = cy - dc.GetTextExtent("Ag").y / 2;
                if (toggle) {
                    wxRect box(xChk, cy - 8, 16, 16);
                    drawCheckbox(dc, box, it.include ? 1 : 0);
                    hot_.push_back({box.Inflate(6), Hot::InvToggle, i});
                }
                Text(dc, theme::date(s.date), xDate, ry, body, mut);
                wxString action = tf::invActionName(s.action);
                if (s.action == tf::InvAction::Dividend && (s.incomeKind == "CGLONG" || s.incomeKind == "CGSHORT"))
                    action = s.incomeKind == "CGLONG" ? "Cap. gain (long)" : "Cap. gain (short)";
                dc.SetFont(isNew ? theme::font(Font::BodyBold) : body);
                dc.SetTextForeground(txt);
                theme::drawTextEllipsized(dc, action, xAction, ry, xSec - xAction - 10);
                // security: symbol, then its name; a new one is marked
                if (it.security >= 0) {
                    auto& ps = p->securities[it.security];
                    wxString sym = view_->InvSymbol(it.security);
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(sym.empty() ? c.negative : txt);
                    if (sym.empty()) sym = "?";
                    dc.DrawText(sym, xSec, ry);
                    int sx = xSec + dc.GetTextExtent(sym).x + 8;
                    if (ps.securityId == tf::kNoId) {
                        dc.SetFont(theme::font(Font::SmallBold));
                        const bool conflict = !ps.candidates.empty();
                        wxString chip = conflict ? "WHICH?" : "NEW";
                        wxSize cs = dc.GetTextExtent(chip);
                        wxRect pill(sx, cy - cs.y / 2 - 2, cs.x + 10, cs.y + 4);
                        theme::fillRoundRect(dc, pill, 4, dim ? c.surfaceAlt : conflict ? c.warningSoft : c.accentSoft);
                        dc.SetTextForeground(dim ? c.textFaint : conflict ? c.warning : c.accent);
                        dc.DrawText(chip, pill.x + 5, pill.y + 2);
                        sx = pill.GetRight() + 8;
                    }
                    wxString nm = ps.securityId != tf::kNoId ? (tf::security(L, ps.securityId) ? theme::u8(tf::security(L, ps.securityId)->name) : wxString())
                                                             : theme::u8(ps.name);
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(mut);
                    if (sx < xSec + wSec) theme::drawTextEllipsized(dc, nm, sx, cy - dc.GetTextExtent("Ag").y / 2, xSec + wSec - sx);
                }
                // details: where a transfer's money goes, what a dividend or reinvestment is, problems
                dc.SetFont(theme::font(Font::Small));
                int sy = cy - dc.GetTextExtent("Ag").y / 2;
                wxString detail;
                wxColour dcol = mut;
                bool transfer = s.action == tf::InvAction::TransferIn || s.action == tf::InvAction::TransferOut;
                if (kind == tf::InvImportAction::Duplicate) detail = theme::u8(it.matchedBy.empty() ? std::string("Already imported") : "Matched by " + it.matchedBy);
                else if (kind == tf::InvImportAction::Match) detail = "Transfer already in the register";
                else if (!it.error.empty() && it.include && !transfer) { detail = theme::u8(it.error); dcol = c.negative; }
                else if (s.action == tf::InvAction::Reinvest) detail = theme::money(s.amount) + " reinvested";
                else if (s.action == tf::InvAction::Dividend || s.action == tf::InvAction::Interest) detail = "Income " + theme::money(s.amount);
                else if (s.action == tf::InvAction::Sell)
                    detail = wxString("Gain from the lots it sells (") +
                             tf::lotMethodShort(view_->InvPlan() ? tf::accountLotMethod(*ctx_.ledger, view_->InvPlan()->accountId) : tf::LotMethod::FIFO) + ")";
                else if (s.action == tf::InvAction::AddShares) detail = "Shares in, cost basis " + theme::money(s.amount);
                else if (s.action == tf::InvAction::RemoveShares) detail = "Shares out";
                else if (s.action == tf::InvAction::Split) detail = wxString::Format("%lld for %lld", static_cast<long long>(s.splitNum), static_cast<long long>(s.splitDen));
                else if (!s.name.empty()) detail = theme::u8(s.name);
                if (transfer && kind == tf::InvImportAction::New) {
                    // the other account: a picker pill
                    auto* o = L.account(it.otherAccountId);
                    wxString lbl = (s.action == tf::InvAction::TransferIn ? "from " : "to ") + (o ? theme::u8(o->name) : wxString("choose account"));
                    dc.SetFont(body);
                    int pw = std::min(TextW(dc, lbl, body) + 34, wNote);
                    wxRect pill(xNote - 8, cy - 12, pw, 24);
                    bool hov = hoverRow_ == i;
                    theme::fillRoundRect(dc, pill, 5, hov ? c.surface : c.surfaceAlt, hov ? c.borderStrong : c.border);
                    dc.SetTextForeground(o ? txt : c.warning);
                    theme::drawTextEllipsized(dc, lbl, xNote, ry, pw - 30);
                    dc.SetPen(wxPen(c.textMuted, 1));
                    int pickX = pill.GetRight() - 15;
                    wxPoint ch2[3] = {{pickX, cy - 2}, {pickX + 4, cy + 2}, {pickX + 8, cy - 2}};
                    dc.DrawLines(3, ch2);
                    hot_.push_back({pill, Hot::InvOther, i});
                } else {
                    dc.SetTextForeground(dcol);
                    theme::drawTextEllipsized(dc, detail, xNote, sy, wNote);
                }
                // numbers
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(mut);
                if (tf::actionUsesShares(s.action) && s.qty) {
                    bool out = tf::isDisposal(s.action);
                    dc.SetTextForeground(txt);
                    theme::drawTextRight(dc, (out ? kMinus : wxString("+")) + theme::u8(tf::formatQty(s.qty)), xShares, ry);
                }
                dc.SetTextForeground(mut);
                if (s.price) theme::drawTextRight(dc, theme::u8(tf::formatPrice(s.price)), xPrice, ry);
                if (!s.commission.isZero()) theme::drawTextRight(dc, theme::money(s.commission), xFees, ry);
                tf::Money cash = view_->InvCashEffect(s);
                if (!cash.isZero()) {
                    dc.SetTextForeground(dim ? c.textFaint : (cash.cents > 0 ? c.positive : c.text));
                    theme::drawTextRight(dc, amountText(cash, true), xCash, ry);
                } else {
                    dc.SetTextForeground(c.textFaint);
                    theme::drawTextRight(dc, kDash, xCash, ry);
                }
            }
        }
        // footer: the cash the included new rows move
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, y, card.GetRight(), y);
        int fcy = y + kFooterH / 2;
        auto& s = view_->InvSum();
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(c.text);
        int nh = dc.GetTextExtent("0").y;
        wxString net = amountText(s.cashAfter - s.cashNow, true);
        theme::drawTextRight(dc, net, xCash, fcy - nh / 2);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        int fh = dc.GetTextExtent("Ag").y;
        theme::drawTextRight(dc, "Net change in cash", xCash - TextW(dc, net, theme::font(Font::NumericBold)) - 12, fcy - fh / 2);
        wxString foot = s.errors ? wxString::Format("%d row%s can't be imported as they are: see Details", s.errors, s.errors == 1 ? "" : "s")
                                 : wxString("Securities are matched by ticker or CUSIP; duplicates by the broker's id, or the same date, action, security, shares and amount");
        dc.SetTextForeground(s.errors ? c.negative : c.textMuted);
        theme::drawTextEllipsized(dc, foot, xChk, fcy - fh / 2, xCash - 380 - xChk);
        y += kFooterH;

        // securities the import creates: click to change the symbol or name
        int ns = NewSecurityCount();
        if (ns) {
            y += kGapY;
            wxRect sc(left, y, right - left, kSectionH + ns * kRowH + 8);
            theme::fillRoundRect(dc, sc, 8, c.surface, c.border);
            int scy = y + kSectionH / 2;
            int conflicts = 0, asks = 0;
            for (int k = 0; k < static_cast<int>(p->securities.size()); ++k) {
                auto& ps = p->securities[static_cast<size_t>(k)];
                conflicts += ps.securityId == tf::kNoId && !ps.candidates.empty();
                asks += AsksToRemember(*p, k);
            }
            wxString secHead = conflicts ? (conflicts == static_cast<int>(ns) ? wxString("Security conflicts") : wxString("Securities to check"))
                                         : asks == static_cast<int>(ns) ? wxString("Statement ids") : asks ? wxString("Securities to check")
                                                                                                         : wxString("New securities");
            Text(dc, secHead, xDate, scy - 9, theme::font(Font::BodyBold), conflicts ? c.warning : c.text);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(conflicts ? wxString("The file's identifiers don't agree with your book: choose which security it is. Nothing is renamed.")
                        : asks ? wxString("A statement id is remembered only when you tick it: later files with that id then go to that security.")
                               : wxString("Created when you import, with the symbol and name from the file. Click one to change them."),
                        xDate + TextW(dc, secHead, theme::font(Font::BodyBold)) + 14, scy - dc.GetTextExtent("Ag").y / 2);
            int yy = y + kSectionH;
            for (int k = 0; k < static_cast<int>(p->securities.size()); ++k) {
                auto& ps = p->securities[k];
                wxRect rr(sc.x + 1, yy, sc.width - 2, kRowH);
                int cy = yy + kRowH / 2;
                if (AsksToRemember(*p, k)) {
                    // remember the file's id for the security it was matched to? (off until ticked)
                    wxRect box(xChk, cy - 8, 16, 16);
                    drawCheckbox(dc, box, ps.rememberUid ? 1 : 0);
                    auto sec = tf::security(L, ps.securityId);
                    std::string sym = sec ? sec->symbol : std::string("?");
                    std::string idt = (ps.info.uniqueIdType.empty() ? std::string("CUSIP") : ps.info.uniqueIdType) + " " + ps.info.uniqueId;
                    dc.SetFont(theme::font(Font::Body));
                    dc.SetTextForeground(c.text);
                    int ry = cy - dc.GetTextExtent("Ag").y / 2;
                    std::string what = "Remember " + idt + " for " + sym;
                    std::string why;
                    if (ps.uidRememberedFor != tf::kNoId && ps.uidRememberedFor != ps.securityId) {
                        auto was = tf::security(L, ps.uidRememberedFor);
                        why = "  (now remembered for " + (was ? was->symbol : std::string("?")) + ")";
                    } else if (!ps.info.ticker.empty()) {
                        why = "  (the file calls it " + ps.info.ticker + ")";
                    } else {
                        why = "  (the file gives no ticker" + (ps.info.name.empty() ? std::string() : ", only the name " + ps.info.name) + ")";
                    }
                    theme::drawTextEllipsized(dc, theme::u8(what + why), xDate, ry, xCash - xDate);
                    hot_.push_back({rr, Hot::InvRemember, k});
                    yy += kRowH;
                    continue;
                }
                if (ps.securityId != tf::kNoId) continue;
                if (!ps.candidates.empty()) {
                    // a conflict: what the file says against what the book knows, and the choice
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(c.warning);
                    int ry = cy - dc.GetTextExtent("Ag").y / 2;
                    dc.DrawText("Conflict", xDate, ry);
                    dc.SetFont(theme::font(Font::Body));
                    dc.SetTextForeground(c.text);
                    theme::drawTextEllipsized(dc, theme::u8(ps.conflict), xAction + 40, ry, xCash - 120 - (xAction + 40));
                    dc.SetTextForeground(c.accent);
                    theme::drawTextRight(dc, L"Choose\x2026", xCash, ry);
                    hot_.push_back({rr, Hot::InvSec, k});
                    yy += kRowH;
                    continue;
                }
                dc.SetFont(theme::font(Font::BodyBold));
                wxString sym = ps.symbol.empty() ? wxString("Set a symbol") : theme::u8(ps.symbol);
                dc.SetTextForeground(ps.symbol.empty() ? c.negative : c.accent);
                int ry = cy - dc.GetTextExtent("Ag").y / 2;
                dc.DrawText(sym, xDate, ry);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                dc.DrawText(theme::u8(ps.name), xAction + 40, ry);
                dc.SetTextForeground(c.textMuted);
                wxString idt = theme::u8(tf::securityTypeName(ps.type));
                if (!ps.info.uniqueId.empty()) idt += "  " + kDot + "  " + theme::u8(ps.info.uniqueIdType.empty() ? std::string("ID") : ps.info.uniqueIdType) + " " + theme::u8(ps.info.uniqueId);
                dc.DrawText(idt, xNote, ry);
                dc.SetTextForeground(c.accent);
                theme::drawTextRight(dc, "Edit", xCash, ry);
                hot_.push_back({rr, Hot::InvSec, k});
                yy += kRowH;
            }
            y = sc.GetBottom() + 6;
        }
        // what the file holds that the import skips
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.warning);
        for (auto& note : p->stmt.notes) {
            y += 4;
            theme::drawTextEllipsized(dc, theme::u8(note), left + 4, y, right - left - 8);
            y += 16;
        }
    }

    // ---- Done: the register after the import ----
    struct Cell {
        wxString label, value, sub;
        wxColour valueCol, subCol;
    };
    void PaintStrip(wxDC& dc, const wxRect& r, const std::vector<Cell>& cells, const std::vector<wxString>& ops) {
        auto& c = colors();
        theme::fillRoundRect(dc, r, 8, c.surface, c.border);
        int n = static_cast<int>(cells.size());
        int cw = r.width / n;
        for (int i = 0; i < n; ++i) {
            int x = r.x + i * cw + 24;
            Text(dc, theme::upper(cells[i].label), x, r.y + 16, capsFont(), c.textMuted);
            Text(dc, cells[i].value, x, r.y + 29, metricFont(), cells[i].valueCol);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(cells[i].subCol);
            theme::drawTextEllipsized(dc, cells[i].sub, x, r.y + 64, cw - 40);
        }
        for (int i = 1; i < n; ++i) {
            int dx = r.x + i * cw;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(dx, r.y + 14, dx, r.GetBottom() - 13);
            if (i - 1 < static_cast<int>(ops.size()) && !ops[i - 1].empty()) {
                wxRect b(dx - 11, r.y + r.height / 2 - 11, 22, 22);
                theme::fillRoundRect(dc, b, 11, c.surface, c.borderStrong);
                dc.SetFont(theme::font(Font::BodyBold));
                auto e = dc.GetTextExtent(ops[i - 1]);
                Text(dc, ops[i - 1], b.x + (b.width - e.x) / 2, b.y + (b.height - e.y) / 2 - 1, theme::font(Font::BodyBold), c.textMuted);
            }
        }
    }

    void DrawMark(wxDC& dc, Mark m, int x, int cy, bool dim) {
        auto& c = colors();
        dc.SetFont(theme::font(Font::Small));
        int th = dc.GetTextExtent("Ag").y;
        auto label = [&](const wxString& t, const wxColour& col) { Text(dc, t, x + 22, cy - th / 2, theme::font(Font::Small), col); };
        auto checkDot = [&](const wxColour& fill) {
            theme::fillRoundRect(dc, wxRect(x, cy - 8, 16, 16), 8, fill);
            dc.SetPen(wxPen(c.accentText, 2));
            wxPoint pts[3] = {{x + 4, cy}, {x + 7, cy + 3}, {x + 12, cy - 3}};
            dc.DrawLines(3, pts);
        };
        switch (m) {
            case Mark::Added: {
                wxString t = "Added";
                int w = TextW(dc, t, theme::font(Font::SmallBold)) + 14;
                theme::fillRoundRect(dc, wxRect(x - 2, cy - 10, w, 20), 10, c.accent);
                dc.SetFont(theme::font(Font::SmallBold));
                Text(dc, t, x + 5, cy - th / 2, theme::font(Font::SmallBold), c.accentText);
                break;
            }
            case Mark::Matched: checkDot(c.positive); label("Cleared", c.positive); break;
            case Mark::Cleared: checkDot(theme::blend(c.positive, c.surface, 0.45)); label("Cleared", c.textMuted); break;
            case Mark::Outstanding:
                dc.SetPen(wxPen(c.warning, 2));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawCircle(x + 8, cy, 6);
                label("Not cleared", c.warning);
                break;
            case Mark::Open:
                dc.SetPen(wxPen(c.borderStrong, 2));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawCircle(x + 8, cy, 6);
                label("Uncleared", c.textMuted);
                break;
            case Mark::Reconciled: {
                // small padlock: shackle arc + body
                wxColour col = dim ? c.textFaint : c.textMuted;
                dc.SetPen(wxPen(col, 1));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRoundedRectangle(x + 4, cy - 8, 8, 9, 3);
                theme::fillRoundRect(dc, wxRect(x + 2, cy - 3, 12, 10), 2, col);
                label("Reconciled", c.textFaint);
                break;
            }
        }
    }

    void PaintDone(wxDC& dc, int left, int right, int top) {
        auto& c = colors();
        auto& d = view_->Done();
        auto& rows = view_->DoneRows();

        // 1. bank-reconciliation strip: opening -> cleared (= bank closing) + not cleared = register
        std::vector<Cell> cells(4);
        {
            Cell& k = cells[0];
            k.label = "Bank opening";
            k.value = d.bank.opening ? amountText(*d.bank.opening) : kDash;
            k.valueCol = c.text;
            if (d.bank.opening && d.hasRec && (*d.bank.opening - d.recBalance).isZero()) {
                k.sub = wxString(L"\x2713 ") + "Equals your reconciled balance, " + theme::date(d.recDate);
                k.subCol = c.positive;
            } else if (d.bank.opening && d.hasRec) {
                k.sub = "Reconciled balance is " + amountText(d.recBalance) + " (" + theme::date(d.recDate) + ")";
                k.subCol = c.warning;
            } else {
                k.sub = d.bank.opening ? wxString("Implied by the bank's closing balance") : wxString("Not in the file");
                k.subCol = c.textMuted;
            }
        }
        {
            Cell& k = cells[1];
            k.label = "Cleared balance";
            k.value = amountText(d.cleared);
            bool ok = d.bank.closing && (*d.bank.closing - d.cleared).isZero();
            k.valueCol = ok ? c.positive : c.text;
            if (ok) {
                k.sub = wxString(L"\x2713 ") + "Equals the bank's balance on " + theme::date(d.stmtDate);
                k.subCol = c.positive;
            } else if (d.bank.closing) {
                k.sub = "Bank says " + amountText(*d.bank.closing) + ", off by " + amountText(*d.bank.closing - d.cleared);
                k.subCol = c.warning;
            } else {
                k.sub = "Bank and reconciled items";
                k.subCol = c.textMuted;
            }
        }
        {
            Cell& k = cells[2];
            k.label = "Not yet cleared";
            k.value = amountText(d.notCleared);
            k.valueCol = d.notClearedCount ? c.warning : c.textFaint;
            k.sub = d.notClearedWhat;
            k.subCol = c.textMuted;
        }
        {
            Cell& k = cells[3];
            k.label = "Register balance";
            k.value = amountText(d.registerAfter);
            k.valueCol = c.text;
            tf::Money delta = d.registerAfter - d.registerBefore;
            k.sub = "Was " + amountText(d.registerBefore) + (delta.isZero() ? wxString(", unchanged") : ", " + amountText(delta, true) + " added");
            k.subCol = c.textMuted;
        }
        PaintStrip(dc, wxRect(left, top, right - left, kSummaryH), cells, {kArrow, "+", "="});

        // 2. register card
        auto bands = DoneBands();
        int ty = top + kSummaryH + kGapY;
        int bodyH = kToolH + kColHeadH + 8;
        for (auto& b : bands) bodyH += kSectionH + static_cast<int>(b.second.size()) * kRowH;
        wxRect card(left, ty, right - left, bodyH);
        theme::fillRoundRect(dc, card, 8, c.surface, c.border);

        // filter chips (working) + legend
        int counts[4] = {0, 0, 0, 0};
        for (auto& r : rows)
            for (int f = 0; f < 4; ++f) counts[f] += Passes(r, static_cast<DoneFilter>(f));
        const wxString names[4] = {"All", "This import", "Added", "Not yet cleared"};
        int cx = card.x + 16, ccy = ty + kToolH / 2;
        for (int f = 0; f < 4; ++f) {
            wxString num = wxString::Format("%d", counts[f]);
            int nw = TextW(dc, names[f], theme::font(Font::BodyBold));
            int cw2 = TextW(dc, num, theme::font(Font::Small));
            wxRect chip(cx, ccy - 14, nw + cw2 + 30, 28);
            bool sel = static_cast<int>(view_->GetDoneFilter()) == f;
            theme::fillRoundRect(dc, chip, 14, sel ? c.accentSoft : c.surface, sel ? c.accent : c.border);
            dc.SetFont(theme::font(Font::BodyBold));
            int th = dc.GetTextExtent("Ag").y;
            Text(dc, names[f], chip.x + 12, ccy - th / 2, theme::font(sel ? Font::BodyBold : Font::Body), sel ? c.accent : c.text);
            dc.SetFont(theme::font(Font::Small));
            int sh = dc.GetTextExtent("0").y;
            Text(dc, num, chip.x + 18 + nw, ccy - sh / 2, theme::font(Font::Small), sel ? c.accent : c.textMuted);
            hot_.push_back({chip, Hot::Filter, f});
            cx = chip.GetRight() + 8;
        }
        {
            // legend, right aligned; same glyphs as the BANK column
            const Mark ms[4] = {Mark::Added, Mark::Matched, Mark::Outstanding, Mark::Reconciled};
            const int ws[4] = {64, 82, 104, 96};
            int lx = card.GetRight() - 16;
            for (int i = 3; i >= 0; --i) {
                lx -= ws[i];
                DrawMark(dc, ms[i], lx, ccy, false);
                lx -= 12;
            }
            Text(dc, "Bank status:", lx - TextW(dc, "Bank status:", theme::font(Font::Small)) - 4,
                 ccy - dc.GetTextExtent("Ag").y / 2, theme::font(Font::Small), c.textMuted);
        }
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, ty + kToolH - 1, card.GetRight(), ty + kToolH - 1);

        // columns
        int xDate = card.x + 24;
        int xNum = xDate + 92;
        int xPayee = xNum + 48;
        int xCat = xPayee + (card.width * 14) / 100;
        int xMemo = xCat + (card.width * 20) / 100;
        int xBankL = card.GetRight() - 16 - 100;
        int xBal = xBankL - 22;
        int xDep = xBal - 106;
        int xPay = xDep - 100;
        int wPayee = xCat - xPayee - 14, wCat = xMemo - xCat - 14, wMemo = xPay - 92 - xMemo;
        int hy0 = ty + kToolH;
        int hy = hy0 + (kColHeadH - 12) / 2;
        auto head = [&](const wxString& t, int x) { Text(dc, t, x, hy, capsFont(), c.textMuted); };
        head("DATE", xDate);
        head("NUM", xNum);
        head("PAYEE", xPayee);
        head("CATEGORY", xCat);
        head("MEMO", xMemo);
        head("BANK", xBankL);
        dc.SetFont(capsFont());
        dc.SetTextForeground(c.textMuted);
        theme::drawTextRight(dc, "PAYMENT", xPay, hy);
        theme::drawTextRight(dc, "DEPOSIT", xDep, hy);
        theme::drawTextRight(dc, "BALANCE", xBal, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(card.x, hy0 + kColHeadH - 1, card.GetRight(), hy0 + kColHeadH - 1);

        wxRect vis(CalcUnscrolledPosition(wxPoint(0, 0)), GetClientSize());
        int y = hy0 + kColHeadH;
        for (auto& [band, idx] : bands) {
            wxRect bandR(card.x + 1, y, card.width - 2, kSectionH);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(c.surfaceAlt));
            dc.DrawRectangle(bandR);
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(card.x, y + kSectionH - 1, card.GetRight(), y + kSectionH - 1);
            int bcy = y + kSectionH / 2;
            wxString title, note;
            if (band == 1) {
                title = "Statement " + theme::date(d.start) + " " + kDash + " " + theme::date(d.end);
                int fromBank = 0, open = 0;
                for (int i : idx) {
                    fromBank += rows[i].mark == Mark::Added || rows[i].mark == Mark::Matched;
                    open += rows[i].mark == Mark::Outstanding;
                }
                note = wxString::Format("%d cleared by this file", fromBank) +
                       (open ? wxString::Format(", %d not on the statement", open) : wxString());
            } else if (band == 2) {
                title = "Before this statement";
                note = d.hasRec ? "Reconciled through " + theme::date(d.recDate) : wxString();
            } else {
                title = "After the statement";
                note = "Not covered by this file";
            }
            dc.SetFont(theme::font(Font::BodyBold));
            int th = dc.GetTextExtent(title).y;
            Text(dc, title, xDate, bcy - th / 2, theme::font(Font::BodyBold), c.text);
            int tx = xDate + TextW(dc, title, theme::font(Font::BodyBold)) + 14;
            dc.SetFont(theme::font(Font::Small));
            int nh2 = dc.GetTextExtent(note).y;
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, note, tx, bcy - nh2 / 2, xPay - 120 - tx);
            // band totals of the rows shown: payments / deposits, and the balance at the band's end
            tf::Money pay, dep;
            for (int i : idx) (rows[i].r.amount.cents < 0 ? pay : dep) += rows[i].r.amount;
            dc.SetFont(theme::font(Font::NumericBold));
            int sh = dc.GetTextExtent("0").y;
            dc.SetTextForeground(c.text);
            if (band != 2) {
                theme::drawTextRight(dc, theme::money(pay.abs()), xPay, bcy - sh / 2);
                theme::drawTextRight(dc, theme::money(dep), xDep, bcy - sh / 2);
            }
            if (view_->GetDoneFilter() == DoneFilter::All) theme::drawTextRight(dc, theme::money(rows[idx.front()].r.balance), xBal, bcy - sh / 2);
            y += kSectionH;

            for (size_t n = 0; n < idx.size(); ++n, y += kRowH) {
                int i = idx[n];
                if (y + kRowH < vis.y || y > vis.GetBottom()) continue;
                auto& dr = rows[i];
                auto& r = dr.r;
                wxRect rr(card.x + 1, y, card.width - 2, kRowH);
                rowRects_.push_back({rr, i});
                bool added = dr.mark == Mark::Added;
                bool old = dr.mark == Mark::Reconciled;
                if (added || hoverRow_ == i) {
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(hoverRow_ == i ? c.rowHover : theme::blend(c.accentSoft, c.surface, 0.35)));
                    dc.DrawRectangle(rr);
                }
                if (added) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(card.x + 1, y, 3, kRowH);
                }
                if (n > 0) {
                    dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                    dc.DrawLine(xDate, y, card.GetRight() - 1, y);
                }
                wxColour txt = old ? c.textMuted : c.text;
                wxColour mut = old ? c.textFaint : c.textMuted;
                int cy = y + kRowH / 2;
                const wxFont& body = theme::font(Font::Body);
                dc.SetFont(body);
                int ry = cy - dc.GetTextExtent("Ag").y / 2;
                Text(dc, theme::date(r.date), xDate, ry, body, mut);
                Text(dc, theme::u8(r.num), xNum, ry, body, mut);
                dc.SetFont(added ? theme::font(Font::BodyBold) : body);
                dc.SetTextForeground(txt);
                theme::drawTextEllipsized(dc, theme::u8(r.payee), xPayee, ry, wPayee);
                dc.SetFont(body);
                dc.SetTextForeground(old ? c.textFaint : c.textMuted);
                theme::drawTextEllipsized(dc, dr.category, xCat, ry, wCat);
                theme::drawTextEllipsized(dc, theme::u8(r.memo), xMemo, ry, wMemo);
                dc.SetFont(theme::font(added ? Font::NumericBold : Font::Numeric));
                if (r.amount.cents < 0) {
                    dc.SetTextForeground(txt);
                    theme::drawTextRight(dc, theme::money(r.amount.abs()), xPay, ry);
                } else {
                    dc.SetTextForeground(old ? c.textMuted : c.positive);
                    theme::drawTextRight(dc, theme::money(r.amount), xDep, ry);
                }
                {
                    dc.SetFont(theme::font(Font::Numeric));
                    dc.SetTextForeground(r.balance.cents < 0 ? c.negative : (old ? c.textMuted : c.text));
                    theme::drawTextRight(dc, amountText(r.balance), xBal, ry);
                }
                DrawMark(dc, dr.mark, xBankL, cy, old);
            }
        }
    }

    ImportView* view_;
    AppContext& ctx_;
    wxRect dropRect_;
    std::vector<HotZone> hot_;
    std::vector<std::pair<wxRect, int>> rowRects_;
    int hoverRow_ = -1;
    bool hoverPick_ = false;
    int cursor_ = -1;
    std::map<int, int> limit_;  // section kind -> rows shown
    bool limitDecided_ = false;
};

class ImportDropTarget : public wxFileDropTarget {
public:
    explicit ImportDropTarget(ImportView* v) : view_(v) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        return !files.empty() && view_->LoadFile(files[0]);
    }

private:
    ImportView* view_;
};

ImportView::ImportView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Import");
    choose_ = new FlatButton(header_, "Choose file...", ButtonStyle::Secondary);
    choose_->onClick = [this] { ChooseFile(); };
    import_ = new FlatButton(header_, "Import", ButtonStyle::Primary);
    import_->onClick = [this] { DoImport(); };
    undo_ = new FlatButton(header_, "Undo import", ButtonStyle::Secondary);
    undo_->onClick = [this] { UndoImport(); };
    reconcile_ = new FlatButton(header_, "Reconcile now", ButtonStyle::Primary);
    reconcile_->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, lastAccount_}); };
    profiles_ = new FlatButton(header_, L"Profiles\x2026", ButtonStyle::Ghost);
    profiles_->SetAccessibleName("Manage CSV import profiles");
    profiles_->onClick = [this] {
        csvui::ManageProfiles(this, ctx_);
        UpdateChrome();
    };
    editMap_ = new FlatButton(header_, "Edit mapping", ButtonStyle::Secondary);
    editMap_->SetAccessibleName("Edit the column mapping (Ctrl+M)");
    editMap_->onClick = [this] { EditMapping(); };
    flip_ = new FlatButton(header_, "Flip signs", ButtonStyle::Secondary);
    flip_->SetAccessibleName("Flip the signs of every amount (charges and payments the other way round)");
    flip_->onClick = [this] { FlipSigns(); };
    cancel_ = new FlatButton(header_, "Cancel", ButtonStyle::Secondary);
    cancel_->SetAccessibleName("Cancel the import (Esc): nothing is changed");
    cancel_->onClick = [this] { CancelImport(); };
    header_->Right()->Add(profiles_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(editMap_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(flip_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(choose_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(undo_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(cancel_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(import_, 0, wxALIGN_CENTER_VERTICAL);
    header_->Right()->Add(reconcile_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new ImportCanvas(this, this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    map_ = new CsvMapPanel(this, ctx);
    map_->Hide();
    map_->onChanged = [this] { UpdateChrome(); };
    s->Add(map_, 1, wxEXPAND);
    SetSizer(s);
    SetDropTarget(new ImportDropTarget(this));
    // Ctrl+Enter imports from anywhere in the view; on the CSV mapping, Enter goes on to the review.
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        bool enter = e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER;
        if (e.GetKeyCode() == WXK_ESCAPE && !e.HasAnyModifiers() && Cancellable()) {
            CancelImport();
            return;
        }
        if (enter && e.ControlDown() && (stage_ == Stage::PreviewOfx || stage_ == Stage::PreviewQif || stage_ == Stage::PreviewInv)) {
            DoImport();
            return;
        }
        if (enter && stage_ == Stage::MapCsv && !e.AltDown() && !e.ShiftDown()) {
            ReviewCsv();
            return;
        }
        if (e.ControlDown() && !e.AltDown() && !e.ShiftDown() && e.GetKeyCode() == 'M' && csv_ && (stage_ == Stage::PreviewOfx || stage_ == Stage::PreviewInv)) {
            EditMapping();
            return;
        }
        e.Skip();
    });
    UpdateChrome();
}

void ImportView::Reload() {
    if (stage_ == Stage::MapCsv) map_->RefreshAccounts();
    if (stage_ == Stage::PreviewOfx && plan_) Replan(plan_->accountId);
    if (stage_ == Stage::PreviewInv && invPlan_) {
        if (ctx_.ledger->account(invPlan_->accountId)) ReplanInv(invPlan_->accountId);
        else Reset();
    }
    if (stage_ == Stage::Done && done_.account != tf::kNoId) {
        // undone from the Edit menu: the bank ids are gone, so show the review again
        bool any = false;
        for (auto* v : {&done_.addedFitids, &done_.matchedFitids})
            for (auto& f : *v) any = any || ctx_.ledger->findSplitByFitid(done_.account, f).has_value();
        if (!any && !(done_.addedFitids.empty() && done_.matchedFitids.empty())) {
            LoadFile(path_);
            return;
        }
        BuildDone();
    }
    UpdateChrome();
}

int ImportView::IncludedCount() const {
    if (!plan_) return 0;
    int n = 0;
    for (auto& it : plan_->items) n += it.include && it.action != tf::OfxAction::Duplicate;
    return n;
}

wxString ImportView::CategoryLabel(tf::Id accountId) const {
    auto a = ctx_.ledger->account(accountId);
    if (!a) return {};
    wxString full = theme::u8(a->fullName);
    wxString rest = full.Contains(":") ? full.AfterFirst(':') : full;
    rest.Replace(":", wxString(L" \x203A "));
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return "Transfer " + kArrow + " " + rest;
    if (a->type == tf::AccountType::Income) return "Income " + wxString(L"\x203A ") + rest;
    return rest;
}

wxString ImportView::PlannedCategoryLabel(const tf::OfxPlanItem& it, bool* warn) const {
    *warn = false;
    if (it.counterAccountId != tf::kNoId) return CategoryLabel(it.counterAccountId);
    // what applyOfxImport() files the row under
    std::string path = !it.newCategoryPath.empty() ? it.newCategoryPath : std::string("Expenses:Uncategorized");
    *warn = it.newCategoryPath.empty();
    if (auto* a = ctx_.ledger->findAccount(path)) return CategoryLabel(a->id);
    wxString full = theme::u8(path);
    wxString rest = full.AfterFirst(':');
    rest.Replace(":", wxString(L" \x203A "));
    if (full.StartsWith("Income:")) rest = "Income " + wxString(L"\x203A ") + rest;
    return rest + "  (new)";
}

void ImportView::BuildModel() {
    rows_.clear();
    sum_ = Summary{};
    if (!plan_) return;
    auto& L = *ctx_.ledger;
    auto& db = L.db();
    const tf::Id acct = plan_->accountId;
    const auto& st = plan_->stmt;

    // ---- account + why it was chosen
    if (auto ca = L.account(acct); ca && csv_) {
        sum_.accountName = theme::u8(ca->name);
        sum_.accountRecognised = true;
        if (csvFromProfile_ && acct == csvProfileAccount_)
            sum_.accountHow = "Remembered for this file format";
        else if (acct == accountHint_)
            sum_.accountHow = "The account you were in";
        else if (wxFileName(path_).GetName().Lower().Contains(sum_.accountName.Lower()))
            sum_.accountHow = "Named in the file name";
        else if (csvAccountChosen_ && acct == csvAccount_)
            sum_.accountHow = "Chosen for this file";
        else if (csvFromProfile_)
            sum_.accountHow = "Chosen for this file";
        else {
            sum_.accountHow = "No other bank format goes here yet " + kDash + " check the account";
            sum_.accountRecognised = false;
        }
    } else if (auto a = L.account(acct); a && qifStmt_) {
        sum_.accountName = theme::u8(a->name);
        sum_.accountRecognised = acct == accountHint_;
        sum_.accountHow = acct == accountHint_ ? wxString("QIF statement") + kDot + "the account you were in"
                                               : wxString("QIF files carry no account number ") + kDash + " check the account";
    } else if (auto a = L.account(acct)) {
        sum_.accountName = theme::u8(a->name);
        wxString last4 = st.acctId.size() >= 4 ? theme::u8(st.acctId.substr(st.acctId.size() - 4)) : wxString();
        if (!st.acctId.empty() && a->ofxAcctId == st.acctId) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "remembered from last import";
            sum_.accountRecognised = true;
        } else if (!st.acctId.empty() && tf::accountNumberMatches(a->number, st.acctId)) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "matched by account number";
            sum_.accountRecognised = true;
        } else if (!last4.empty() && a->description.find(theme::s8(last4)) != std::string::npos) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "matched by account number";
            sum_.accountRecognised = true;
        } else if (acctAmbiguous_ > 1) {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + wxString::Format(" fits %d accounts ", acctAmbiguous_) + kDash +
                              " choose the right one";
        } else {
            sum_.accountHow = wxString(L"\x2022\x2022") + last4 + " not recognised " + kDash + " check the account";
        }
    }
    if (auto a = L.account(acct); a && tf::isInvestmentAccount(*a))
        sum_.accountHow = csv_ ? wxString("Cash only: no Action column is mapped (Edit mapping for trades)")
                               : wxString("Investment account: rows go to its cash only (trades need an OFX, QIF or brokerage CSV file)");

    for (auto& n : st.notes) sum_.notes += (sum_.notes.empty() ? wxString() : wxString(" ")) + theme::u8(n);
    if (const auto& chk = plan_->acctIdCheck; chk.state == tf::AcctIdMemory::Conflict) {
        // the file's account number disagrees with what the book remembers: asked, never replaced silently
        auto tail = [](const std::string& id) { return wxString(L"\x2022\x2022") + theme::u8(id.size() > 4 ? id.substr(id.size() - 4) : id); };
        wxString here = sum_.accountName;
        wxString what = "This file says its account is " + tail(chk.fileId) + "; ";
        if (!chk.remembered.empty()) what += here + " is remembered as " + tail(chk.remembered) + ".";
        else if (auto* o = L.account(chk.otherAccount)) what += tail(chk.fileId) + " is remembered for " + theme::u8(o->name) + ".";
        sum_.acctIdNote = what + " Use " + here + " anyway?";
        Row r;
        r.kind = Kind::AcctId;
        r.item = Row::kAcctIdItem;
        r.toggleable = true;
        r.include = plan_->rememberAcctId;
        r.payee = "Remember " + tail(chk.fileId) + " for " + here + " from now on";
        r.match = plan_->rememberAcctId ? wxString("Ticked: remembered when you import") : wxString("Unticked: just this time");
        rows_.push_back(r);
    }

    sum_.bank = tf::statementTotals(st);
    sum_.hasRec = LastReconciled(acct, sum_.recDate, sum_.recBalance);
    if (csv_ && sum_.hasRec && st.start.valid() && sum_.recDate >= st.start) {
        // a CSV export often reaches back into reconciled months: its opening is the balance
        // reconciled before its first day, not through the last reconciliation
        auto q = db.prepare(
            "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=? AND s.state='y' AND t.date<?");
        q.bindAll(acct, st.start.ymd);
        q.step();
        sum_.recBalance = tf::Money(q.i64(0));
        sum_.recDate = st.start.addDays(-1);
    }
    sum_.stmtDate = st.ledgerBalanceDate.valid() ? st.ledgerBalanceDate : st.end;
    if (st.ledgerBalance) {
        sum_.hasStmtBalance = true;
        sum_.stmtBalance = *st.ledgerBalance;
    }
    const int through = sum_.stmtDate.valid() ? sum_.stmtDate.ymd : 99991231;

    // cleared balance as the reconcile session will compute it: reconciled (any date) + cleared through the statement date
    {
        auto q = db.prepare(
            "SELECT COALESCE(SUM(CASE WHEN s.state='y' OR (s.state='c' AND t.date<=?) THEN s.amount ELSE 0 END),0) "
            "FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=?");
        q.bindAll(through, acct);
        q.step();
        sum_.clearedNow = tf::Money(q.i64(0));
    }
    sum_.clearedAfter = sum_.clearedNow;
    sum_.registerNow = L.balance(acct, std::nullopt, false);
    sum_.registerAfter = sum_.registerNow;

    std::set<tf::Id> matchedSplits;
    for (int i = 0; i < static_cast<int>(plan_->items.size()); ++i) {
        auto& it = plan_->items[i];
        Row r;
        r.item = i;
        r.date = it.src.user.valid() ? it.src.user : it.src.posted;
        r.amount = it.src.amount;
        r.include = it.include;
        r.bank = theme::u8(it.src.name);
        switch (it.action) {
            case tf::OfxAction::New: {
                r.kind = Kind::New;
                r.toggleable = true;
                r.payee = theme::u8(it.payee.empty() ? tf::cleanBankPayee(it.src.name) : it.payee);
                r.category = PlannedCategoryLabel(it, &r.catWarn);
                r.match = it.src.checkNum.empty() ? wxString("No register match") : "No match for #" + theme::u8(it.src.checkNum);
                if (it.possibleTxnId != tf::kNoId) {
                    auto* from = L.account(it.possibleFrom);
                    r.match = "Possible match in " + (from ? theme::u8(from->name) : wxString("another account")) + " (" +
                              theme::u8(it.possibleWhy) + "): not changed";
                }
                if (it.include) {
                    ++sum_.newIncluded;
                    sum_.registerAfter += it.src.amount;
                    if (r.date.ymd <= through) sum_.clearedAfter += it.src.amount;
                }
                break;
            }
            case tf::OfxAction::Match:
            case tf::OfxAction::Duplicate: {
                bool dup = it.action == tf::OfxAction::Duplicate;
                r.kind = dup ? Kind::Duplicate : Kind::Match;
                r.toggleable = !dup;
                if (!dup) matchedSplits.insert(it.matchedSplitId);
                // the register side of the match
                auto q = db.prepare("SELECT s.txn_id,s.state,t.date FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.id=?");
                q.bind(1, it.matchedSplitId);
                tf::Id tid = it.matchedTxnId;
                char state = 'n';
                tf::Date regDate;
                if (q.step()) {
                    tid = q.i64(0);
                    std::string sv = q.str(1);
                    state = sv.empty() ? 'n' : sv[0];
                    regDate = tf::Date(q.i32(2));
                }
                if (auto t = L.transaction(tid)) {
                    r.payee = theme::u8(t->payee);
                    std::vector<tf::Id> others;
                    for (auto& sp : t->splits)
                        if (sp.accountId != acct) others.push_back(sp.accountId);
                    r.category = TxnCategoryLabel(*t, acct);
                    wxString how;
                    int dist = 1 << 20;
                    for (tf::Date d : {it.src.posted, it.src.user})
                        if (d.valid() && regDate.valid()) dist = std::min(dist, std::abs(d.toDays() - regDate.toDays()));
                    if (!t->num.empty() && t->num == it.src.checkNum) how = "Check #" + theme::u8(t->num);
                    else if (dist == 0) how = "Same day";
                    else if (dist < (1 << 20)) how = wxString::Format("%d day%s apart", dist, dist == 1 ? "" : "s");
                    if (dup && csv_) {
                        auto fq = db.prepare("SELECT fitid FROM splits WHERE id=?");
                        fq.bind(1, it.matchedSplitId);
                        std::string fid = fq.step() ? fq.str(0) : std::string();
                        if (fid == it.src.fitid) how = "Imported before";
                        else if (state == 'y') how = "Reconciled" + (how.empty() ? wxString() : ", " + how.Lower());
                        else how = "From the bank already" + (how.empty() ? wxString() : ", " + how.Lower());
                    } else if (dup) how = "Already imported";
                    else if (state == 'c') how += ", already cleared";
                    r.match = how;
                    if (it.transfer) {
                        // a payment already in another account: importing changes its category to the
                        // transfer into this account (nothing else), so it is listed as a change
                        auto* from = L.account(it.transferFrom);
                        wxString fromName = from ? theme::u8(from->name) : wxString("another account");
                        r.kind = Kind::Rewrite;
                        r.category = CategoryLabel(it.transferCategory) + " " + kArrow + " transfer to " + sum_.accountName;
                        r.match = "In " + fromName + (how.empty() ? wxString() : ", " + how.Lower());
                        r.catWarn = !it.transferUncategorized;
                    }
                }
                if (!dup && it.include && state == 'n' && regDate.ymd <= through) sum_.clearedAfter += it.src.amount;
                if (it.transfer) {
                    ++sum_.rewrites;
                    if (it.include) {
                        ++sum_.rewriteIncluded;
                        sum_.registerAfter += it.src.amount;  // its line moves into this account
                    }
                } else if (!dup && it.include) {
                    ++sum_.matchIncluded;
                }
                break;
            }
        }
        if (it.include && it.action != tf::OfxAction::Duplicate) {
            if (it.src.amount.cents > 0) sum_.deposits += it.src.amount;
            else sum_.withdrawals += it.src.amount;
        }
        rows_.push_back(r);
    }
    std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) { return a.date.ymd < b.date.ymd; });
    if (sum_.rewrites) {
        std::set<tf::Id> froms, cats;
        for (auto& it : plan_->items)
            if (it.action == tf::OfxAction::Match && it.transfer) {
                froms.insert(it.transferFrom);
                cats.insert(it.transferCategory);
            }
        wxString n = wxString::Format("%d existing transaction%s", sum_.rewrites, sum_.rewrites == 1 ? "" : "s");
        auto* from = froms.size() == 1 ? L.account(*froms.begin()) : nullptr;
        wxString where = from ? " in " + theme::u8(from->name) : wxString(" in other accounts");
        wxString what = cats.size() == 1 ? CategoryLabel(*cats.begin()) + " " + kArrow + " transfer to " + sum_.accountName
                                         : "category " + kArrow + " transfer to " + sum_.accountName;
        sum_.rewriteNote = "Will change " + n + where + ": " + what + ". Only the category changes; ticked only when Uncategorized.";
    }

    // register items through the statement date that the bank did not report (outstanding)
    if (st.start.valid()) {
        auto q = db.prepare(
            "SELECT s.id,t.id,t.date,t.num,s.amount FROM splits s JOIN transactions t ON t.id=s.txn_id "
            "WHERE s.account_id=? AND s.state='n' AND t.date<=? ORDER BY t.date,t.id");
        q.bindAll(acct, through);
        while (q.step()) {
            tf::Id sid = q.i64(0);
            if (matchedSplits.count(sid)) continue;
            Row r;
            r.kind = Kind::Outstanding;
            r.date = tf::Date(q.i32(2));
            r.amount = tf::Money(q.i64(4));
            if (auto t = L.transaction(q.i64(1))) {
                r.payee = theme::u8(t->payee);
                std::vector<tf::Id> others;
                for (auto& sp : t->splits)
                    if (sp.accountId != acct) others.push_back(sp.accountId);
                r.category = TxnCategoryLabel(*t, acct);
            }
            std::string num = q.str(3);
            r.bank = kDash;
            tf::Date ref = st.end.valid() ? st.end : sum_.stmtDate;
            int age = ref.valid() ? ref.toDays() - r.date.toDays() : 0;
            r.match = (num.empty() ? wxString() : "#" + theme::u8(num) + ", ") + wxString::Format("%d days old", age);
            ++sum_.outstanding;
            sum_.outstandingSum += r.amount;
            rows_.push_back(r);
        }
    }
}

wxString ImportView::TxnCategoryLabel(const tf::Transaction& t, tf::Id account) const {
    std::vector<const tf::Split*> others;
    for (auto& sp : t.splits)
        if (sp.accountId != account) others.push_back(&sp);
    if (others.empty()) return {};
    if (others.size() == 1) return CategoryLabel(others[0]->accountId);
    const tf::Split* big = others[0];
    for (auto* sp : others)
        if (sp->amount.abs().cents > big->amount.abs().cents) big = sp;
    bool restOpposite = true;
    for (auto* sp : others)
        if (sp != big && (sp->amount.cents > 0) == (big->amount.cents > 0)) restOpposite = false;
    auto* a = ctx_.ledger->account(big->accountId);
    wxString leaf = a ? theme::u8(a->name) : wxString("?");
    int rest = static_cast<int>(others.size()) - 1;
    // payroll: gross pay to Income, withholdings and premiums against it
    if (a && a->type == tf::AccountType::Income && restOpposite)
        return leaf + " " + theme::money(big->amount.abs()) + wxString::Format(" gross, %d deductions", rest);
    return "Split: " + leaf + wxString::Format(" + %d more", rest);
}

bool ImportView::LastReconciled(tf::Id account, tf::Date& date, tf::Money& bal) const {
    if (account == tf::kNoId) return false;
    auto& L = *ctx_.ledger;
    if (auto lr = L.lastReconciliation(account)) {
        date = lr->first;
        bal = L.reconciledBalance(account);
        return true;
    }
    auto q = L.db().prepare("SELECT COALESCE(MAX(t.date),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=? AND s.state='y'");
    q.bind(1, account);
    if (!q.step() || q.i32(0) == 0) return false;
    date = tf::Date(q.i32(0));
    bal = L.reconciledBalance(account);
    return true;
}

void ImportView::BuildDone() {
    doneRows_.clear();
    auto& L = *ctx_.ledger;
    const tf::Id acct = done_.account;
    if (acct == tf::kNoId) return;
    if (auto a = L.account(acct)) done_.accountName = theme::u8(a->name);
    auto txnOf = [&](const std::string& fitid) -> tf::Id {
        auto sid = L.findSplitByFitid(acct, fitid);
        if (!sid) return tf::kNoId;
        auto q = L.db().prepare("SELECT txn_id FROM splits WHERE id=?");
        q.bind(1, *sid);
        return q.step() ? q.i64(0) : tf::kNoId;
    };
    std::set<tf::Id> added, matched;
    for (auto& f : done_.addedFitids)
        if (tf::Id t = txnOf(f); t != tf::kNoId) added.insert(t);
    for (auto& f : done_.matchedFitids)
        if (tf::Id t = txnOf(f); t != tf::kNoId) matched.insert(t);
    done_.hasRec = LastReconciled(acct, done_.recDate, done_.recBalance);
    if (csv_ && done_.hasRec && done_.start.valid() && done_.recDate >= done_.start) {
        // the file reaches back into reconciled months: tie its opening to the balance before it
        auto q = L.db().prepare(
            "SELECT COALESCE(SUM(s.amount),0) FROM splits s JOIN transactions t ON t.id=s.txn_id WHERE s.account_id=? AND s.state='y' AND t.date<?");
        q.bindAll(acct, done_.start.ymd);
        q.step();
        done_.recBalance = tf::Money(q.i64(0));
        done_.recDate = done_.start.addDays(-1);
    }
    const int through = done_.stmtDate.valid() ? done_.stmtDate.ymd : 99991231;
    done_.cleared = tf::Money();
    done_.notCleared = tf::Money();
    done_.notClearedCount = 0;
    done_.notClearedWhat.clear();
    auto rows = L.registerRows(acct);
    for (auto& r : rows) {
        DoneRow d;
        d.r = r;
        d.band = (done_.end.valid() && r.date.ymd > done_.end.ymd) ? 0 : (done_.start.valid() && r.date.ymd >= done_.start.ymd) ? 1 : 2;
        bool clearedThrough = r.state == tf::ClearState::Reconciled || (r.state == tf::ClearState::Cleared && r.date.ymd <= through);
        if (added.count(r.txnId)) d.mark = DoneRow::Mark::Added;
        else if (matched.count(r.txnId)) d.mark = DoneRow::Mark::Matched;
        else if (r.state == tf::ClearState::Reconciled) d.mark = DoneRow::Mark::Reconciled;
        else if (r.state == tf::ClearState::Cleared) d.mark = DoneRow::Mark::Cleared;
        else d.mark = r.date.ymd <= through ? DoneRow::Mark::Outstanding : DoneRow::Mark::Open;
        if (clearedThrough) {
            done_.cleared += r.amount;
        } else {
            done_.notCleared += r.amount;
            if (++done_.notClearedCount == 1)
                done_.notClearedWhat = (r.num.empty() ? wxString() : "#" + theme::u8(r.num) + " ") + theme::u8(r.payee) + ", " +
                                       theme::date(r.date);
        }
        if (r.counterId != tf::kNoId) d.category = CategoryLabel(r.counterId);
        else if (auto t = L.transaction(r.txnId)) d.category = TxnCategoryLabel(*t, acct);
        doneRows_.push_back(std::move(d));
    }
    if (done_.notClearedCount > 1) done_.notClearedWhat = wxString::Format("%d register items not yet cleared", done_.notClearedCount);
    else if (done_.notClearedCount == 0) done_.notClearedWhat = "Every register item has cleared";
    std::reverse(doneRows_.begin(), doneRows_.end());  // newest first
    done_.registerAfter = L.balance(acct, std::nullopt, false);
}

void ImportView::SetDoneFilter(DoneFilter f) {
    doneFilter_ = f;
    canvas_->Update();
}

void ImportView::UndoImport() {
    if (stage_ != Stage::Done || !ctx_.cmds->canUndo() || ctx_.cmds->undoLabel().rfind("Import ", 0) != 0) return;
    ctx_.cmds->undo();
    if (stage_ == Stage::Done) LoadFile(path_);  // back to the review of the same file
}

void ImportView::ChooseFile() {
    wxFileDialog dlg(this, "Import", ctx_.dataDir, "",
                     "Bank files (*.ofx;*.qfx;*.qif;*.csv;*.txt)|*.ofx;*.qfx;*.qif;*.csv;*.txt|OFX / QFX statements (*.ofx;*.qfx)|*.ofx;*.qfx|"
                     "CSV exports (*.csv;*.txt)|*.csv;*.txt|QIF (*.qif)|*.qif|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) LoadFile(dlg.GetPath());
}

// Forgets the file under review (nothing in the book is touched).
void ImportView::Reset() {
    plan_.reset();
    invPlan_.reset();
    stmts_.clear();
    csv_ = false;
    qifStmt_ = false;
    qifFlipped_ = false;
    acctAmbiguous_ = 0;
    csvBytes_.clear();
    qifNotes_.clear();
    stage_ = Stage::Empty;
}

void ImportView::CancelImport() {
    if (!Cancellable()) return;
    Reset();
    UpdateChrome();
    bool back = hasReturn_;
    hasReturn_ = false;
    if (back && ctx_.navigate) ctx_.navigate(returnTo_);
    if (ctx_.setStatus) ctx_.setStatus(L"Import cancelled \x2014 nothing was changed");
}

bool ImportView::OwedView() const {
    if (stage_ != Stage::PreviewOfx || !plan_) return false;
    auto* a = ctx_.ledger->account(plan_->accountId);
    return a && a->type == tf::AccountType::Liability;
}

void ImportView::FlipSigns() {
    if (stage_ != Stage::PreviewOfx || !plan_ || stmts_.empty() || !(csv_ || qifStmt_)) return;
    tf::Id acct = plan_->accountId;
    if (csv_) {
        csvMap_.flipSign = !csvMap_.flipSign;
        try {
            stmts_ = {tf::csv::toStatement(tf::csv::parse(csvBytes_, csvMap_))};
        } catch (const std::exception& e) {  // read before with the same layout: not expected
            csvMap_.flipSign = !csvMap_.flipSign;
            wxMessageBox(theme::u8(e.what()), "This file can't be imported", wxICON_INFORMATION | wxOK, this);
            return;
        }
    } else {
        for (auto& t : stmts_.front().txns) t.amount = -t.amount;
        if (stmts_.front().ledgerBalance) stmts_.front().ledgerBalance = -*stmts_.front().ledgerBalance;
        qifFlipped_ = !qifFlipped_;
    }
    plan_ = std::make_unique<tf::OfxPlan>(tf::csv::planCsvImport(*ctx_.ledger, acct, stmts_.front()));
    TidyPayees();
    canvas_->ResetLimits();
    UpdateChrome();
    if (ctx_.setStatus)
        ctx_.setStatus(OwedView() ? wxString("Signs flipped: charges now add to what you owe and payments reduce it. Flip again to undo.")
                                  : wxString("Signs flipped. Flip again to undo."));
}

bool ImportView::LoadFile(const wxString& path) {
    path_ = path;
    Reset();
    wxString ext = wxFileName(path).GetExt().Lower();
    try {
        // what the file is: by extension, else by its first bytes (a .txt can hold any of them)
        std::string bytes;
        if (ext != "qif" && ext != "ofx" && ext != "qfx") {
            bytes = tf::readImportFile(theme::s8(path));
            std::string head = bytes.substr(0, 4096);
            std::string up = head;
            for (auto& ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            if (up.find("OFXHEADER") != std::string::npos || up.find("<OFX>") != std::string::npos) ext = "ofx";
            else if (up.rfind("!TYPE", 0) == 0 || up.rfind("!ACCOUNT", 0) == 0 || up.rfind("!OPTION", 0) == 0) ext = "qif";
            else ext = "csv";
        }
        if (ext == "csv") {
            bool ok = LoadCsv(bytes);
            UpdateChrome();
            if (ok && stage_ == Stage::MapCsv) map_->FocusFirst();
            else if (ok) canvas_->SetFocus();
            return ok;
        }
        if (bytes.empty()) bytes = tf::readImportFile(theme::s8(path));
        if (ext == "qif") {
            if (tf::qifIsInvestment(bytes)) return LoadInvestments({tf::parseQifInvestments(bytes)});
            if (auto st = tf::qifAsStatement(bytes)) {
                // one register's statement: reviewed and matched into an account the user picks
                qifStmt_ = true;
                stmts_ = {*st};
                tf::Id acct = tf::kNoId;
                auto* hint = ctx_.ledger->account(accountHint_);
                if (hint && tf::statementRefusal(*ctx_.ledger, hint->id, *st).empty() && hint->kind != tf::AccountKind::Investment &&
                    (!st->creditCard || hint->type == tf::AccountType::Liability))
                    acct = hint->id;
                for (auto& a : ctx_.ledger->accounts())
                    if (acct == tf::kNoId && !a.hidden && a.kind == (st->creditCard ? tf::AccountKind::CreditCard : tf::AccountKind::Bank)) acct = a.id;
                if (acct == tf::kNoId) {
                    wxMessageBox(st->creditCard ? "Create a credit card account first (New account > Credit card)." : "Create an account first.",
                                 "Import", wxICON_INFORMATION, this);
                    Reset();
                    UpdateChrome();
                    return false;
                }
                plan_ = std::make_unique<tf::OfxPlan>(tf::csv::planCsvImport(*ctx_.ledger, acct, stmts_.front()));
                TidyPayees();
                stage_ = Stage::PreviewOfx;
                canvas_->ResetLimits();
                UpdateChrome();
                canvas_->SetFocus();
                return true;
            }
            // a whole book: read through the import limits first (a refusal is said here, before
            // anything is offered), and what it would skip is shown with the review
            tf::QifBookScan scan = tf::scanQifBook(bytes);
            qifNotes_ = scan.notes;
            stage_ = Stage::PreviewQif;
            result_ = wxFileName(path).GetFullName() + wxString::Format(": %d transaction%s", static_cast<int>(scan.transactions),
                                                                         scan.transactions == 1 ? "" : "s") +
                      "; accounts, categories and transfers will be created; this can be undone.";
            canvas_->ResetLimits();
        } else {
            auto kinds = tf::ofxKinds(bytes);
            if (kinds.investment && !kinds.bank && !kinds.creditCard) return LoadInvestments(tf::parseOfxInvestments(bytes));
            stmts_ = tf::parseOfxText(bytes);
            if (stmts_.empty()) throw std::runtime_error("No statement found in this file.");
            auto& st = stmts_.front();
            // the account the file's number names, only when exactly one fits (else the review asks)
            auto guess = tf::guessAccountForStatement(*ctx_.ledger, st.acctId);
            acctAmbiguous_ = guess.ambiguous;
            auto mapped = guess.id;
            tf::Id acct = mapped && tf::statementRefusal(*ctx_.ledger, *mapped, st).empty() ? *mapped : tf::kNoId;
            if (acct == tf::kNoId) {
                for (auto& a : ctx_.ledger->accounts())
                    if (!a.hidden && a.kind == (st.creditCard ? tf::AccountKind::CreditCard : tf::AccountKind::Bank)) { acct = a.id; break; }
            }
            if (acct == tf::kNoId) {
                wxMessageBox("Create an account first (or import a QIF).", "Import", wxICON_INFORMATION, this);
                stage_ = Stage::Empty;
                UpdateChrome();
                return false;
            }
            plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, acct, st));
            TidyPayees();
            stage_ = Stage::PreviewOfx;
            canvas_->ResetLimits();
        }
    } catch (const std::exception& e) {
        wxMessageBox(theme::u8(e.what()), "Import failed", wxICON_ERROR, this);
        stage_ = Stage::Empty;
    }
    UpdateChrome();
    return stage_ != Stage::Empty;
}

// A new format's profile name follows the account the rows go to, until the user names it.
void ImportView::SuggestProfileName() {
    if (csvFromProfile_ || csvProfileName_ != csvAutoName_) return;
    wxString stem = wxFileName(path_).GetName();
    csvAutoName_ = theme::u8(tf::csv::suggestProfileName(csvDet_.formatName, theme::s8(stem), ctx_.ledger->account(csvAccount_)));
    csvProfileName_ = csvAutoName_;
}

void ImportView::Replan(tf::Id account) {
    if (stmts_.empty() || !plan_) return;
    if (qifStmt_) {
        plan_ = std::make_unique<tf::OfxPlan>(tf::csv::planCsvImport(*ctx_.ledger, account, stmts_.front()));
        TidyPayees();
        return;
    }
    if (csv_) {
        if (account != csvAccount_) csvAccountChosen_ = true;
        csvAccount_ = account;
        SuggestProfileName();
        plan_ = std::make_unique<tf::OfxPlan>(tf::csv::planCsvImport(*ctx_.ledger, account, stmts_.front()));
    } else {
        plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, account, stmts_.front()));
    }
    TidyPayees();
}

// Where a CSV in a format never seen before most likely goes: an account named in the file name
// ("savings_sept.csv"), else the account the user was looking at unless another bank format already
// goes there, else a bank account no format goes to yet, else the account in view, else the first.
tf::Id ImportView::DefaultAccount(bool brokerage) const {
    auto& L = *ctx_.ledger;
    auto usable = [&](const tf::Account* a) {
        return a && !a->placeholder && !a->hidden && a->kind != tf::AccountKind::Security &&
               (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability);
    };
    if (brokerage) {
        // a brokerage export: the investment account the user was in (or whose holding), else the first
        if (L.account(accountHint_) && tf::invImportRefusal(L, accountHint_).empty()) {
            tf::Id inv = tf::investmentAccountOf(L, accountHint_);
            if (usable(L.account(inv))) return inv;
        }
        for (auto& a : L.accounts())
            if (usable(&a) && tf::isInvestmentAccount(a)) return a.id;
    }
    std::set<tf::Id> claimed;
    for (auto& p : tf::csv::profiles(L)) claimed.insert(p.accountId);
    wxString stem = wxFileName(path_).GetName().Lower();
    tf::Id byName = tf::kNoId;
    size_t longest = 0;
    for (auto& a : L.accounts()) {
        wxString n = theme::u8(a.name).Lower();
        if (usable(&a) && n.length() >= 4 && stem.Contains(n) && n.length() > longest) { byName = a.id; longest = n.length(); }
    }
    if (byName != tf::kNoId) return byName;
    if (usable(L.account(accountHint_)) && !claimed.count(accountHint_)) return accountHint_;
    for (auto& a : L.accounts())
        if (usable(&a) && a.kind == tf::AccountKind::Bank && !claimed.count(a.id)) return a.id;
    if (usable(L.account(accountHint_))) return accountHint_;
    for (auto& a : L.accounts())
        if (usable(&a) && a.kind == tf::AccountKind::Bank) return a.id;
    for (auto& a : L.accounts())
        if (usable(&a)) return a.id;
    return tf::kNoId;
}

// A CSV export: detect its layout, use the stored profile for its columns if there is one, and go
// straight to the review when nothing needs a person's eye; otherwise show the mapping.
bool ImportView::LoadCsv(const std::string& bytes) {
    csv_ = true;
    csvBytes_ = bytes;
    csvDet_ = tf::csv::detect(bytes);
    csvAccountChosen_ = false;
    // a profile for the file read either way: a bank layout once imported into an investment
    // account's cash is remembered under its brokerage reading
    auto prof = tf::csv::profileBySignature(*ctx_.ledger, csvDet_.signature);
    if (!prof) {
        tf::csv::TextOverrides o;
        o.investment = !csvDet_.mapping.investment;
        auto other = tf::csv::detect(bytes, o);
        if (auto p = tf::csv::profileBySignature(*ctx_.ledger, other.signature)) {
            csvDet_ = other;
            prof = p;
        }
    }
    csvAccount_ = DefaultAccount(csvDet_.brokerage);
    if (prof)
        if (auto* a = ctx_.ledger->account(prof->accountId); a && !a->hidden) csvAccount_ = prof->accountId;
    if (csvAccount_ == tf::kNoId) {
        wxMessageBox("Create an account first (or import a QIF).", "Import", wxICON_INFORMATION, this);
        csv_ = false;
        stage_ = Stage::Empty;
        return false;
    }
    UseCsvKindOf(csvAccount_);
    return ShowCsv(true);
}

// The kind of mapping follows the account the rows go to: an investment account takes the
// brokerage roles, any other the bank ones. Reads the file again that way when it was read the
// other way, with the profile stored for that reading (if any).
void ImportView::UseCsvKindOf(tf::Id account) {
    auto* acct = ctx_.ledger->account(account);
    const bool inv = acct && tf::isInvestmentAccount(*acct);
    if (inv != csvDet_.mapping.investment) {
        tf::csv::TextOverrides o;
        o.investment = inv;
        csvDet_ = tf::csv::detect(csvBytes_, o);
    }
    csvMap_ = csvDet_.mapping;
    csvFromProfile_ = false;
    csvProfileAccount_ = tf::kNoId;
    wxString stem = wxFileName(path_).GetName();
    csvProfileName_ = csvDet_.formatName.empty() ? stem : theme::u8(csvDet_.formatName);
    csvFormat_ = csvDet_.formatName.empty() ? wxString(inv ? "New brokerage CSV format" : "New CSV format") : theme::u8(csvDet_.formatName) + " CSV";
    if (auto prof = tf::csv::profileBySignature(*ctx_.ledger, csvDet_.signature)) {
        csvMap_ = tf::csv::overlayProfile(csvDet_.mapping, prof->mapping);
        csvFromProfile_ = true;
        csvProfileName_ = theme::u8(prof->name);
        csvFormat_ = theme::u8(prof->name);
        if (auto* a = ctx_.ledger->account(prof->accountId); a && !a->hidden) csvProfileAccount_ = prof->accountId;
    }
    csvAutoName_.clear();
    if (!csvFromProfile_) {
        csvAutoName_ = csvProfileName_;
        SuggestProfileName();
    }
}

// Straight to the review when nothing needs a person's eye (a stored profile, or a bank format
// recognised with confidence and read cleanly), else the column mapping. A brokerage format is
// shown the first time: what its action words become is worth a look.
bool ImportView::ShowCsv(bool direct) {
    tf::csv::Parsed parsed;
    try {
        parsed = tf::csv::parse(csvBytes_, csvMap_);
    } catch (const std::exception& e) {  // a limit of ImportLimits.h, read this way
        wxMessageBox(theme::u8(e.what()), "This file can't be imported", wxICON_INFORMATION | wxOK, this);
        return false;
    }
    bool ready = parsed.okRows > 0 && parsed.missing.empty() && parsed.errorRows == 0;
    if (direct && ready && (csvFromProfile_ || (csvDet_.confident && !csvMap_.investment))) return ReviewParsedCsv(parsed);
    plan_.reset();
    invPlan_.reset();
    stmts_.clear();
    stage_ = Stage::MapCsv;
    map_->Load(csvBytes_, csvDet_, csvMap_, csvAccount_, csvProfileName_, csvFromProfile_);
    return true;
}

// The review of the CSV's rows as mapped: a brokerage mapping with an Action column is an
// investment statement (trades, income, transfers), anything else bank items.
bool ImportView::ReviewParsedCsv(const tf::csv::Parsed& parsed) {
    try {
        return ReviewParsedCsvOrThrow(parsed);
    } catch (const std::exception& e) {  // a limit of ImportLimits.h (more securities than any statement)
        plan_.reset();
        invPlan_.reset();
        stmts_.clear();
        wxMessageBox(theme::u8(e.what()), "This file can't be imported", wxICON_INFORMATION | wxOK, this);
        return false;
    }
}

bool ImportView::ReviewParsedCsvOrThrow(const tf::csv::Parsed& parsed) {
    auto& L = *ctx_.ledger;
    plan_.reset();
    invPlan_.reset();
    stmts_.clear();
    if (tf::csv::tradesMapped(csvMap_)) {
        if (auto why = tf::invImportRefusal(L, csvAccount_); !why.empty()) {
            wxMessageBox(theme::u8(why), "This file can't go into that account", wxICON_INFORMATION | wxOK, this);
            return false;
        }
        invPlan_ = std::make_unique<tf::InvPlan>(tf::planInvImport(L, csvAccount_, tf::csv::toInvStatement(parsed)));
        tf::revalidateInvPlan(L, *invPlan_);
        stage_ = Stage::PreviewInv;
    } else {
        stmts_ = {tf::csv::toStatement(parsed)};
        plan_ = std::make_unique<tf::OfxPlan>(tf::csv::planCsvImport(L, csvAccount_, stmts_.front()));
        TidyPayees();
        stage_ = Stage::PreviewOfx;
    }
    canvas_->ResetLimits();
    return true;
}

// The review's account picker chose an account of the other kind (a brokerage file into a bank
// account, a bank file into an investment account): the file is mapped again for it.
void ImportView::SwitchCsvAccount(tf::Id account) {
    csvAccount_ = account;
    csvAccountChosen_ = true;
    UseCsvKindOf(account);
    ShowCsv(true);
    UpdateChrome();
    if (stage_ == Stage::MapCsv) map_->FocusFirst();
    else canvas_->SetFocus();
}

// The CSV mapping profile the import saves inside its own undoable step (nothing is written before
// the import: a cancelled review leaves no profile behind).
std::optional<tf::csv::Profile> ImportView::CsvProfileToSave(tf::Id account) const {
    if (!csv_) return std::nullopt;
    tf::csv::Profile p;
    p.name = theme::s8(csvProfileName_);
    p.signature = csvDet_.signature;
    p.mapping = csvMap_;
    p.accountId = account;
    if (auto old = tf::csv::profileBySignature(*ctx_.ledger, p.signature); old && old->name == p.name) p.name.clear();
    else if (old && !tf::csv::checkProfileName(*ctx_.ledger, p.name, old->id).empty()) p.name.clear();
    return p;
}

void ImportView::EditMapping() {
    if (!csv_) return;
    if (plan_) csvAccount_ = plan_->accountId;
    if (invPlan_) csvAccount_ = invPlan_->accountId;
    plan_.reset();
    invPlan_.reset();
    stmts_.clear();
    stage_ = Stage::MapCsv;
    map_->Load(csvBytes_, csvDet_, csvMap_, csvAccount_, csvProfileName_, csvFromProfile_);
    UpdateChrome();
    map_->FocusFirst();
}

void ImportView::ReviewCsv() {
    if (stage_ != Stage::MapCsv) return;
    if (!map_->Ready()) {
        wxBell();
        return;
    }
    tf::Id acct = map_->Account();
    if (acct == tf::kNoId) {
        map_->FocusFirst();
        return;
    }
    csvMap_ = map_->Mapping();
    // the mapping screen read the file the other way (its account changed kind): its signature
    if (csvMap_.investment != csvDet_.mapping.investment) {
        csvDet_ = map_->Detected();
        csvFromProfile_ = false;
    }
    if (acct != csvAccount_) csvAccountChosen_ = true;
    csvAccount_ = acct;
    wxString name = map_->ProfileName();
    if (!name.empty() && name != csvProfileName_) {
        csvFormat_ = name;
        csvProfileName_ = name;  // typed by the user: kept
    } else {
        SuggestProfileName();
    }
    if (!ReviewParsedCsv(map_->Parsed())) {
        stage_ = Stage::MapCsv;
        return;
    }
    UpdateChrome();
    canvas_->SetFocus();
}

// Proposed payees are title-cased bank text ("Atm Fee Rebate"); restore common banking acronyms
// so what is shown (and imported) reads "ATM Fee Rebate".
void ImportView::TidyPayees() {
    if (!plan_) return;
    static const char* kAcronyms[] = {"ATM", "ACH", "POS", "PPD", "IRS", "USA", "LLC", "ATT", "CVS", "UPS", "DMV", "HOA"};
    for (auto& it : plan_->items) {
        if (it.action != tf::OfxAction::New || it.payee.empty()) continue;
        std::string out, word;
        auto flush = [&] {
            for (auto* a : kAcronyms) {
                if (word.size() != std::strlen(a)) continue;
                bool eq = true;
                for (size_t k = 0; k < word.size(); ++k) eq &= std::toupper(static_cast<unsigned char>(word[k])) == a[k];
                if (eq) { word = a; break; }
            }
            out += word;
            word.clear();
        };
        for (char ch : it.payee) {
            if (std::isalnum(static_cast<unsigned char>(ch))) word += ch;
            else { flush(); out += ch; }
        }
        flush();
        it.payee = out;
    }
}

void ImportView::ToggleRememberAcctId() {
    if (!plan_ || plan_->acctIdCheck.state != tf::AcctIdMemory::Conflict) return;
    plan_->rememberAcctId = !plan_->rememberAcctId;
    UpdateChrome();
}

void ImportView::ToggleInclude(int item) {
    if (item == Row::kAcctIdItem) return ToggleRememberAcctId();
    if (!plan_ || item < 0 || item >= static_cast<int>(plan_->items.size())) return;
    auto& it = plan_->items[item];
    if (it.action == tf::OfxAction::Duplicate) return;
    it.include = !it.include;
    UpdateChrome();
}

void ImportView::SetSectionIncluded(Row::Kind kind, bool on) {
    if (!plan_) return;
    if (kind == Kind::AcctId) {
        if (plan_->acctIdCheck.state == tf::AcctIdMemory::Conflict) plan_->rememberAcctId = on;
        UpdateChrome();
        return;
    }
    for (auto& it : plan_->items) {
        if (it.action == tf::OfxAction::Duplicate) continue;
        bool isNew = it.action == tf::OfxAction::New;
        bool rewrite = it.action == tf::OfxAction::Match && it.transfer;
        // the master box (-1) acts on new and matched rows; a rewrite is ticked only by itself or its section
        if (static_cast<int>(kind) == -1 ? !rewrite
                                         : (kind == Kind::New && isNew) || (kind == Kind::Match && !isNew && !rewrite) ||
                                               (kind == Kind::Rewrite && rewrite))
            it.include = on;
    }
    UpdateChrome();
}

void ImportView::PickCategory(int item, const wxPoint& screenPos) {
    if (!plan_ || item < 0 || item >= static_cast<int>(plan_->items.size())) return;
    auto& it = plan_->items[item];
    wxMenu menu;
    std::vector<tf::Id> ids;
    for (tf::AccountType type : {tf::AccountType::Expense, tf::AccountType::Income}) {
        if (!ids.empty()) menu.AppendSeparator();
        for (auto& a : ctx_.ledger->accounts()) {
            if (a.type != type || a.placeholder || a.hidden || a.parentId == tf::kNoId) continue;
            int id = 1000 + static_cast<int>(ids.size());
            menu.AppendCheckItem(id, CategoryLabel(a.id));
            if (a.id == it.counterAccountId) menu.Check(id, true);
            ids.push_back(a.id);
        }
    }
    int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screenPos));
    if (chosen >= 1000 && chosen < 1000 + static_cast<int>(ids.size())) {
        it.counterAccountId = ids[chosen - 1000];
        it.newCategoryPath.clear();  // the user's choice replaces the file's category
        it.include = true;
        UpdateChrome();
    }
}

void ImportView::PickAccount(const wxPoint& screenPos) {
    if (!plan_ && !invPlan_) return;
    const tf::Id current = invPlan_ ? invPlan_->accountId : plan_->accountId;
    wxMenu menu;
    std::vector<tf::Id> ids;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || tf::isSecurityAccount(a)) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        int id = 1000 + static_cast<int>(ids.size());
        menu.AppendCheckItem(id, theme::u8(a.name));
        if (a.id == current) menu.Check(id, true);
        ids.push_back(a.id);
    }
    int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screenPos));
    if (chosen < 1000 || chosen >= 1000 + static_cast<int>(ids.size())) return;
    tf::Id to = ids[chosen - 1000];
    if (csv_) {
        auto* a = ctx_.ledger->account(to);
        if (a && tf::isInvestmentAccount(*a) != csvMap_.investment) {
            SwitchCsvAccount(to);
            return;
        }
        if (stage_ == Stage::PreviewInv) {
            csvAccountChosen_ = csvAccountChosen_ || to != csvAccount_;
            csvAccount_ = to;
            SuggestProfileName();
        }
    }
    // a file whose kind can't go into that account is refused, in words, and nothing changes
    std::string why = stage_ == Stage::PreviewInv ? tf::invImportRefusal(*ctx_.ledger, to)
                                                  : tf::statementRefusal(*ctx_.ledger, to, stmts_.front());
    if (!why.empty()) {
        wxMessageBox(theme::u8(why), "This file can't go into that account", wxICON_INFORMATION | wxOK, this);
        return;
    }
    if (stage_ == Stage::PreviewInv) ReplanInv(to);
    else Replan(to);
    UpdateChrome();
}

void ImportView::DoImport() {
    if (stage_ == Stage::MapCsv) {
        ReviewCsv();
        return;
    }
    if (stage_ == Stage::PreviewOfx && plan_ && IncludedCount() == 0) {
        // every row is already in the register (or left out): nothing to add or clear
        wxBell();
        if (ctx_.setStatus)
            ctx_.setStatus(plan_->count(tf::OfxAction::Duplicate) == static_cast<int>(plan_->items.size())
                               ? wxString::Format("Nothing to import: all %d rows are already in the register.", static_cast<int>(plan_->items.size()))
                               : wxString("Nothing to import: every row is left out."));
        return;
    }
    if (stage_ == Stage::PreviewInv) {
        DoImportInv();
        return;
    }
    if (stage_ == Stage::PreviewOfx && plan_) {
        if (auto why = tf::statementRefusal(*ctx_.ledger, plan_->accountId, stmts_.front()); !why.empty()) {
            wxMessageBox(theme::u8(why), "Import", wxICON_INFORMATION | wxOK, this);
            return;
        }
        // The CSV mapping profile is saved by the import itself, inside its one undoable step:
        // nothing is written before the import (a cancelled review leaves no profile behind).
        std::optional<tf::csv::Profile> prof = CsvProfileToSave(plan_->accountId);
        tf::OfxPlan plan = *plan_;
        tf::OfxApplyResult res;
        tf::Id pid = tf::kNoId;
        const tf::Money before = ctx_.ledger->balance(plan.accountId, std::nullopt, false);
        try {
            ctx_.run(tf::makeSnapshot("Import " + theme::s8(wxFileName(path_).GetFullName()), [&](tf::Ledger& l) {
                tf::DbTxn tx(l.db());
                if (prof) pid = tf::csv::saveProfile(l, *prof);
                res = tf::applyOfxImport(l, plan);
                tx.commit();
            }));
        } catch (const std::exception& e) {
            ctx_.ledger->reload();
            wxMessageBox(theme::u8(e.what()) + "\n\nNothing was imported.", "Import", wxICON_INFORMATION | wxOK, this);
            Replan(plan.accountId);
            UpdateChrome();
            return;
        }
        if (prof)
            if (auto saved = tf::csv::profileById(*ctx_.ledger, pid)) {
                csvProfileName_ = theme::u8(saved->name);
                csvFormat_ = csvProfileName_;
                csvFromProfile_ = true;
                csvProfileAccount_ = saved->accountId;
            }
        lastAccount_ = plan.accountId;
        done_ = DoneInfo{};
        done_.account = plan.accountId;
        done_.file = wxFileName(path_).GetFullName();
        done_.added = res.added;
        done_.matched = res.matched;
        done_.duplicates = res.duplicates;
        done_.start = plan.stmt.start;
        done_.end = plan.stmt.end;
        done_.stmtDate = plan.stmt.ledgerBalanceDate.valid() ? plan.stmt.ledgerBalanceDate : plan.stmt.end;
        done_.bank = tf::statementTotals(plan.stmt);
        done_.registerBefore = before;
        for (auto& it : plan.items) {
            if (!it.include || it.src.fitid.empty()) continue;
            if (it.action == tf::OfxAction::New) done_.addedFitids.push_back(it.src.fitid);
            else if (it.action == tf::OfxAction::Match) done_.matchedFitids.push_back(it.src.fitid);
        }
        doneFilter_ = DoneFilter::All;
        if (csv_ && ctx_.setStatus)
            ctx_.setStatus(L"Imported. The column mapping is saved as \x201C" + csvProfileName_ +
                           L"\x201D: the next file with these columns needs no mapping. Ctrl+Z undoes the import.");
        auto a = ctx_.ledger->account(lastAccount_);
        result_ = wxString::Format("%d added, %d matched to existing, %d duplicates skipped into ", res.added, res.matched, res.duplicates) +
                  (a ? theme::u8(a->name) : wxString()) + ".";
        if (res.rewritten && ctx_.setStatus)
            ctx_.setStatus(wxString::Format("Imported. %d existing transaction%s became the transfer to ", res.rewritten, res.rewritten == 1 ? "" : "s") +
                           (a ? theme::u8(a->name) : wxString()) + ". Ctrl+Z undoes all of it.");
        stage_ = Stage::Done;
        BuildDone();
        plan_.reset();
        hasReturn_ = false;  // imported: Cancel no longer applies
    } else if (stage_ == Stage::PreviewQif) {
        tf::QifImportResult res;
        std::string p = theme::s8(path_);
        try {
            ctx_.run(tf::makeSnapshot("Import QIF", [&](tf::Ledger& l) { res = tf::importQifFile(l, p); }));
        } catch (const std::exception& e) {
            // refused (or the file changed since the review): nothing was written
            ctx_.ledger->reload();
            wxMessageBox(theme::u8(e.what()) + "\n\nNothing was imported.", "Import", wxICON_INFORMATION | wxOK, this);
            UpdateChrome();
            return;
        }
        result_ = wxString::Format("%d transactions created (%d transfers paired), %d accounts, %d categories.", res.transactionsCreated,
                                   res.transfersPaired, res.accountsCreated, res.categoriesCreated);
        qifNotes_ = res.warnings;
        hasReturn_ = false;  // imported: Cancel no longer applies
        canvas_->ResetLimits();
        lastAccount_ = tf::kNoId;
        done_ = DoneInfo{};
        doneRows_.clear();
        stage_ = Stage::Done;
    }
    UpdateChrome();
}

void ImportView::UpdateChrome() {
    bool ofx = stage_ == Stage::PreviewOfx;
    bool mapping = stage_ == Stage::MapCsv;
    BuildModel();
    BuildInvModel();
    const bool inv = stage_ == Stage::PreviewInv;
    cancel_->Show(Cancellable());
    // shown for a card or loan, and whenever the signs are flipped (a profile's flip into a bank
    // account must be undoable where it is seen)
    flip_->Show(ofx && (csv_ || qifStmt_) && (OwedView() || (csv_ ? csvMap_.flipSign : qifFlipped_)));
    if (map_->IsShown() != mapping) {
        map_->Show(mapping);
        canvas_->Show(!mapping);
        Layout();
    }
    import_->Show(ofx || stage_ == Stage::PreviewQif || mapping || inv);
    editMap_->Show((ofx || inv) && csv_);
    profiles_->Show(mapping);
    bool ofxDone = stage_ == Stage::Done && done_.account != tf::kNoId;
    reconcile_->Show(ofxDone);
    undo_->Show(ofxDone);
    undo_->SetEnabledLook(ofxDone && ctx_.cmds->canUndo() && ctx_.cmds->undoLabel().rfind("Import ", 0) == 0);
    choose_->Show(!ofxDone);
    choose_->SetLabelText(stage_ == Stage::Empty ? "Choose file..." : "Choose another file...");
    if (inv && invPlan_) {
        const auto& s = invSum_;
        import_->SetLabelText(s.nIncluded ? wxString::Format("Import %d transaction%s", s.nIncluded, s.nIncluded == 1 ? "" : "s")
                                          : wxString("Import"));
        import_->SetAccessibleName("Import the investment transactions (Ctrl+Enter)");
        import_->SetEnabledLook(s.nIncluded > 0 && s.errors == 0);
        header_->SetTitle("Review " + wxFileName(path_).GetFullName());
        const auto& st = invPlan_->stmt;
        wxString sub = csv_ ? csvFormat_ + (csvFromProfile_ ? wxString(", mapped by its profile") : wxString(", brokerage columns"))
                            : wxString("Investment statement");
        sub += kDot + wxString::Format("%d transactions", static_cast<int>(st.items.size()));
        if (st.start.valid() && st.end.valid()) sub += kDot + theme::date(st.start) + " " + kDash + " " + theme::date(st.end);
        sub += kDot + wxString::Format("%d new, %d already in the account", invPlan_->count(tf::InvImportAction::New),
                                       invPlan_->count(tf::InvImportAction::Duplicate) + invPlan_->count(tf::InvImportAction::Match));
        header_->SetSubtitle(sub);
    } else if (ofx && plan_) {
        int n = IncludedCount();
        // say exactly what happens: new items are added, matched ones are only marked cleared
        int add = sum_.newIncluded, clr = sum_.matchIncluded, chg = sum_.rewriteIncluded;
        wxString lab;
        if (add) lab += wxString::Format("add %d", add);
        if (clr) lab += (lab.empty() ? wxString() : wxString(", ")) + wxString::Format("clear %d", clr);
        if (chg) lab += (lab.empty() ? wxString() : wxString(", ")) + wxString::Format("change %d", chg);
        lab = lab.empty() ? wxString("Import") : "Import: " + lab;
        import_->SetLabelText(lab);
        import_->SetEnabledLook(n > 0);
        auto& st = plan_->stmt;
        header_->SetTitle("Review " + wxFileName(path_).GetFullName());
        wxString sub;
        if (csv_) {
            sub = csvFormat_ + (csvFromProfile_ ? wxString(", mapped by its profile") : wxString(", columns recognised")) + kDot +
                  wxString::Format("%d rows", static_cast<int>(st.txns.size())) + kDot + theme::date(st.start) + " " + kDash + " " +
                  theme::date(st.end) + kDot +
                  wxString::Format("%d new, %d matched, %d already in register", plan_->count(tf::OfxAction::New),
                                   plan_->count(tf::OfxAction::Match) - plan_->countRewrites(), plan_->count(tf::OfxAction::Duplicate));
        } else {
            sub = wxString::Format("%d bank transactions", static_cast<int>(st.txns.size())) + kDot + theme::date(st.start) + " " + kDash + " " +
                  theme::date(st.end) + kDot + wxString::Format("%d new, %d matched, %d already imported", plan_->count(tf::OfxAction::New),
                                                                  plan_->count(tf::OfxAction::Match) - plan_->countRewrites(),
                                                                  plan_->count(tf::OfxAction::Duplicate));
        }
        if (int rw = plan_->countRewrites()) sub += kDot + wxString::Format("%d existing transaction%s to change", rw, rw == 1 ? "" : "s");
        if (csv_ ? csvMap_.flipSign : qifFlipped_) sub += kDot + "signs flipped";
        if (!sum_.notes.empty()) sub += kDot + sum_.notes;
        header_->SetSubtitle(sub);
    } else if (mapping) {
        auto& p = map_->Parsed();
        int n = p.okRows;
        import_->SetLabelText(wxString::Format(n == 1 ? "Review 1 transaction" : "Review %d transactions", n));
        import_->SetAccessibleName("Review the transactions (Enter)");
        import_->SetEnabledLook(map_->Ready() && map_->Account() != tf::kNoId);
        // which roles the columns take: a brokerage's (into an investment account) or a bank's
        header_->SetTitle((map_->Mapping().investment ? "Map brokerage columns: " : "Map columns: ") + wxFileName(path_).GetFullName());
        const auto& m = map_->Mapping();
        wxString delim = m.delimiter == ';' ? "semicolon" : m.delimiter == '\t' ? "tab" : m.delimiter == '|' ? "pipe" : "comma";
        const auto& det = map_->Detected();
        wxString what = map_->FromProfile() ? L"Profile \x201C" + csvFormat_ + L"\x201D"
                        : !det.formatName.empty() ? "Looks like " + theme::u8(det.formatName)
                                                  : wxString("New format");
        // a brokerage export headed for a bank account: say where its trades would go
        if (det.brokerage && !m.investment) what += kDot + "a brokerage export: its trades need an investment account";
        else if (m.investment && !tf::csv::tradesMapped(m)) what += kDot + "cash only (no Action column)";
        wxString sub = what + kDot + wxString::Format("%d rows", static_cast<int>(p.rows.size())) + kDot + delim + "-separated, " +
                       tf::csv::encodingLabel(m.encoding);
        if (m.header) sub += wxString::Format(", header on line %d", m.skipLeading + 1);
        if (m.skipLeading + m.skipTrailing > 0) sub += wxString::Format(", %d junk lines skipped", m.skipLeading + m.skipTrailing);
        wxString pat = map_->DatePatternText();
        if (!pat.empty()) sub += kDot + "dates " + pat;
        header_->SetSubtitle(sub);
    } else if (stage_ == Stage::PreviewQif) {
        import_->SetLabelText("Import");
        import_->SetEnabledLook(true);
        header_->SetTitle("Import " + wxFileName(path_).GetFullName());
        header_->SetSubtitle("Quicken Interchange Format");
    } else if (ofxDone) {
        header_->SetTitle(done_.accountName);
        header_->SetSubtitle("Imported " + done_.file + kDot + wxString::Format("%d added", done_.added) + kDot +
                             wxString::Format("%d matched and marked cleared", done_.matched) + kDot +
                             wxString::Format("%d duplicates skipped", done_.duplicates) + kDot + "Undo or Ctrl+Z reverts all of it");
    } else if (stage_ == Stage::Done) {
        header_->SetTitle("Import complete");
        header_->SetSubtitle(wxFileName(path_).GetFullName());
    } else {
        header_->SetTitle("Import");
        header_->SetSubtitle("OFX, QFX, CSV or QIF");
    }
    header_->Layout();
    canvas_->Update();
}

bool ImportView::ApplyState(const wxString& state) {
    if (state == "empty") {
        stage_ = Stage::Empty;
        plan_.reset();
        UpdateChrome();
        return true;
    }
    if (state.StartsWith("csv_map=") || state.StartsWith("csv_review=")) {
        // any file: --state csv_map=<path> (checks the mapping screen on a given export)
        wxString file = state.AfterFirst('=');
        if (!LoadFile(file)) return false;
        if (state.StartsWith("csv_map")) EditMapping();
        else if (stage_ == Stage::MapCsv) ReviewCsv();
        if (ctx_.screenshotMode) SetFocus();
        return true;
    }
    if (state == "csv_done") {
        if (auto* chk = ctx_.ledger->findAccount("Assets:Checking")) accountHint_ = chk->id;
        if (!LoadFile(wxFileName(ctx_.dataDir, "chase_checking_sep.csv").GetFullPath())) return false;
        if (stage_ == Stage::MapCsv) ReviewCsv();
        DoImport();
        return true;
    }
    if (state == "csv_map" || state == "csv_review") {
        // the sample Chase checking export, started from the Checking register
        if (auto* chk = ctx_.ledger->findAccount("Assets:Checking")) accountHint_ = chk->id;
        if (!LoadFile(wxFileName(ctx_.dataDir, "chase_checking_sep.csv").GetFullPath())) return false;
        if (state == "csv_map") EditMapping();
        else if (stage_ == Stage::MapCsv) ReviewCsv();
        if (ctx_.screenshotMode) SetFocus();  // no focus ring on a field in the picture
        return true;
    }
    if (state == "import_cancel") {
        // the card statement (data/visa_sep.ofx) under review, found by the card's number, Cancel in the header
        return LoadFile(wxFileName(ctx_.dataDir, "visa_sep.ofx").GetFullPath());
    }
    if (state == "import_brokerage_csv" || state == "import_brokerage_csv_review") {
        // data/brokerage_sep.csv (a Fidelity-style export of the same month) into the fixture's
        // Brokerage: the brokerage column mapping, then its review
        if (auto* b = ctx_.ledger->findAccount("Assets:Brokerage")) accountHint_ = b->id;
        if (!LoadFile(wxFileName(ctx_.dataDir, "brokerage_sep.csv").GetFullPath())) return false;
        if (state == "import_brokerage_csv_review" && stage_ == Stage::MapCsv) ReviewCsv();
        if (ctx_.screenshotMode) SetFocus();
        return true;
    }
    if (state == "import_brokerage") {
        // data/brokerage_sep.ofx reviewed against the fixture's Brokerage: buys, a sale, dividends, a reinvestment
        if (auto* b = ctx_.ledger->findAccount("Assets:Brokerage")) accountHint_ = b->id;
        return LoadFile(wxFileName(ctx_.dataDir, "brokerage_sep.ofx").GetFullPath());
    }
    wxString sample = wxFileName(ctx_.dataDir, "checking_sep.ofx").GetFullPath();
    if (state.empty() || state == "default" || state == "preview") return LoadFile(sample);
    if (state == "done") return LoadFile(sample) && (DoImport(), true);
    return false;
}

// ---------------------------------------------------------------- investment statements

// An investment statement (OFX INVSTMTRS or QIF !Type:Invst): the account whose number the file
// names, else the only (first) investment account; reviewed before anything is written.
bool ImportView::LoadInvestments(std::vector<tf::InvStatement> sts) {
    if (sts.empty()) throw std::runtime_error("No investment statement found in this file.");
    auto& L = *ctx_.ledger;
    const tf::InvStatement& st = sts.front();
    tf::Id acct = tf::kNoId;
    if (!st.acctId.empty()) {
        tf::OfxStatement probe;
        probe.acctId = st.acctId;
        if (auto m = tf::findAccountForStatement(L, probe); m && tf::invImportRefusal(L, *m).empty()) acct = tf::investmentAccountOf(L, *m);
        // a QIF names its account by name
        if (acct == tf::kNoId)
            for (auto& a : L.accounts())
                if (!a.hidden && tf::isInvestmentAccount(a) && theme::u8(a.name).CmpNoCase(theme::u8(st.acctId)) == 0)
                    acct = a.id;
    }
    if (acct == tf::kNoId) {
        if (auto* h = L.account(accountHint_); h && tf::invImportRefusal(L, h->id).empty()) acct = tf::investmentAccountOf(L, h->id);
    }
    if (acct == tf::kNoId)
        for (auto& a : L.accounts())
            if (!a.hidden && tf::isInvestmentAccount(a)) { acct = a.id; break; }
    if (acct == tf::kNoId) {
        wxMessageBox("This is an investment statement: its trades and share balances need an investment account. "
                     "Create one first (New account > Investment), then import the file again.",
                     "Import", wxICON_INFORMATION | wxOK, this);
        Reset();
        UpdateChrome();
        return false;
    }
    invPlan_ = std::make_unique<tf::InvPlan>(tf::planInvImport(L, acct, st));
    tf::revalidateInvPlan(L, *invPlan_);
    stage_ = Stage::PreviewInv;
    canvas_->ResetLimits();
    UpdateChrome();
    canvas_->SetFocus();
    return true;
}

void ImportView::ReplanInv(tf::Id account) {
    if (!invPlan_) return;
    // keep what the user set: symbols of new securities, transfer accounts, left-out rows
    tf::InvPlan old = *invPlan_;
    invPlan_ = std::make_unique<tf::InvPlan>(tf::planInvImport(*ctx_.ledger, account, old.stmt));
    for (int i = 0; i < static_cast<int>(invPlan_->securities.size()); ++i)
        for (auto& o : old.securities)
            if (o.key == invPlan_->securities[i].key && o.chosenNew && !invPlan_->securities[i].candidates.empty())
                tf::chooseInvSecurity(*ctx_.ledger, *invPlan_, i, tf::kNoId);
    for (auto& s : invPlan_->securities)
        for (auto& o : old.securities)
            if (o.key == s.key && s.securityId == tf::kNoId && o.securityId == tf::kNoId && s.candidates.empty()) {
                s.symbol = o.symbol;
                s.name = o.name;
                s.type = o.type;
            }
    for (int i = 0; i < static_cast<int>(invPlan_->securities.size()); ++i)
        for (auto& o : old.securities)
            if (o.key == invPlan_->securities[i].key && o.matchedBy == "your choice" && invPlan_->securities[i].securityId == tf::kNoId)
                tf::chooseInvSecurity(*ctx_.ledger, *invPlan_, i, o.securityId);
    // the user's "remember" ticks, where the same choice is still asked
    for (auto& s : invPlan_->securities)
        for (auto& o : old.securities)
            if (o.key == s.key && o.rememberUid && s.uidMemory == tf::InvUidMemory::Ask && s.securityId == o.securityId) s.rememberUid = true;
    for (size_t i = 0; i < invPlan_->items.size() && i < old.items.size(); ++i) {
        auto& n = invPlan_->items[i];
        auto& o = old.items[i];
        if (n.action == tf::InvImportAction::New && o.action == tf::InvImportAction::New) {
            n.include = o.include;
            if (o.otherAccountId != tf::kNoId && o.otherAccountId != account) n.otherAccountId = o.otherAccountId;
        }
    }
    tf::revalidateInvPlan(*ctx_.ledger, *invPlan_);
}

wxString ImportView::InvSymbol(int sec) const {
    if (!invPlan_ || sec < 0 || sec >= static_cast<int>(invPlan_->securities.size())) return {};
    auto& s = invPlan_->securities[sec];
    if (s.securityId != tf::kNoId)
        if (auto x = tf::security(*ctx_.ledger, s.securityId)) return theme::u8(x->symbol);
    return theme::u8(s.symbol);
}

// What the item does to the account's cash once recorded (as Invest.h posts it).
tf::Money ImportView::InvCashEffect(const tf::InvStmtItem& it) const {
    switch (it.action) {
        case tf::InvAction::Buy: return -(tf::valueOf(it.qty, it.price) + it.commission);
        case tf::InvAction::Sell: return tf::valueOf(it.qty, it.price) - it.commission;
        case tf::InvAction::Dividend:
        case tf::InvAction::Interest:
        case tf::InvAction::TransferIn: return it.amount;
        case tf::InvAction::Fee:
        case tf::InvAction::TransferOut: return -it.amount;
        default: return tf::Money();
    }
}

void ImportView::BuildInvModel() {
    invSum_ = InvSummary{};
    if (!invPlan_) return;
    auto& L = *ctx_.ledger;
    auto& p = *invPlan_;
    auto* a = L.account(p.accountId);
    if (!a) return;
    invSum_.accountName = theme::u8(a->name);
    const auto& st = p.stmt;
    wxString last4 = st.acctId.size() >= 4 ? theme::u8(st.acctId.substr(st.acctId.size() - 4)) : theme::u8(st.acctId);
    if (csv_) {
        // a CSV names no account: the profile's, the one the user was in or chose, else a guess
        invSum_.accountRecognised = true;
        if (csvFromProfile_ && p.accountId == csvProfileAccount_) invSum_.accountHow = "Remembered for this file format";
        else if (p.accountId == accountHint_) invSum_.accountHow = "The account you were in";
        else if (csvAccountChosen_) invSum_.accountHow = "Chosen for this file";
        else {
            int n = 0;
            for (auto& x : L.accounts()) n += !x.hidden && tf::isInvestmentAccount(x);
            invSum_.accountHow = n == 1 ? wxString("Your only investment account ") + kDash + " check it is the right one"
                                        : wxString("CSV files carry no account number ") + kDash + " check the account";
            invSum_.accountRecognised = false;
        }
    } else if (!st.acctId.empty() && (a->ofxAcctId == st.acctId || tf::accountNumberMatches(a->number, st.acctId))) {
        invSum_.accountHow = wxString(L"\x2022\x2022") + last4 + kDot + "matched by account number";
        invSum_.accountRecognised = true;
    } else if (!st.acctId.empty() && theme::u8(a->name).CmpNoCase(theme::u8(st.acctId)) == 0) {
        invSum_.accountHow = "Named in the file";
        invSum_.accountRecognised = true;
    } else {
        int n = 0;
        for (auto& x : L.accounts()) n += !x.hidden && tf::isInvestmentAccount(x);
        invSum_.accountHow = n == 1 ? wxString("Your only investment account ") + kDash + " check it is the right one"
                                    : wxString("Account not recognised ") + kDash + " check the account";
    }
    invSum_.cashNow = L.balance(p.accountId, std::nullopt, false);
    invSum_.cashAfter = invSum_.cashNow;
    invSum_.stmtDate = st.asOf.valid() ? st.asOf : st.end;
    if (st.availCash) {
        invSum_.hasStmtCash = true;
        invSum_.stmtCash = *st.availCash;
    }
    for (auto& it : p.items) {
        if (it.action != tf::InvImportAction::New) continue;
        ++invSum_.nNew;
        if (!it.include) continue;
        ++invSum_.nIncluded;
        invSum_.cashAfter += InvCashEffect(it.src);
        if (!it.error.empty()) ++invSum_.errors;
    }
    std::set<int> used;
    for (auto& it : p.items)
        if (it.include && it.security >= 0) used.insert(it.security);
    for (int i = 0; i < static_cast<int>(p.securities.size()); ++i) {
        auto& s = p.securities[i];
        if (s.securityId != tf::kNoId) ++invSum_.matchedSecs;
        else if (!s.candidates.empty()) ++invSum_.conflictSecs;  // never created: the user picks one
        else {
            ++invSum_.newSecs;
            if (used.count(i)) invSum_.newSymbols += (invSum_.newSymbols.empty() ? wxString() : wxString(", ")) + InvSymbol(i);
        }
    }
}

void ImportView::ToggleInvRemember(int sec) {
    if (!invPlan_ || sec < 0 || sec >= static_cast<int>(invPlan_->securities.size())) return;
    auto& s = invPlan_->securities[static_cast<size_t>(sec)];
    if (s.uidMemory != tf::InvUidMemory::Ask) return;
    s.rememberUid = !s.rememberUid;
    UpdateChrome();
}

void ImportView::ToggleInvInclude(int item) {
    if (!invPlan_ || item < 0 || item >= static_cast<int>(invPlan_->items.size())) return;
    auto& it = invPlan_->items[item];
    if (it.action == tf::InvImportAction::Duplicate) return;
    it.include = !it.include;
    tf::revalidateInvPlan(*ctx_.ledger, *invPlan_);
    UpdateChrome();
}

void ImportView::SetInvSectionIncluded(tf::InvImportAction a, bool on) {
    if (!invPlan_) return;
    for (auto& it : invPlan_->items)
        if (it.action == a && a != tf::InvImportAction::Duplicate) it.include = on;
    tf::revalidateInvPlan(*ctx_.ledger, *invPlan_);
    UpdateChrome();
}

// Where a transfer's money comes from / goes to.
void ImportView::PickInvOther(int item, const wxPoint& screenPos) {
    if (!invPlan_ || item < 0 || item >= static_cast<int>(invPlan_->items.size())) return;
    auto& it = invPlan_->items[item];
    wxMenu menu;
    std::vector<tf::Id> ids;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || tf::isSecurityAccount(a) || a.id == invPlan_->accountId) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        int id = 1000 + static_cast<int>(ids.size());
        menu.AppendCheckItem(id, theme::u8(a.name));
        if (a.id == it.otherAccountId) menu.Check(id, true);
        ids.push_back(a.id);
    }
    int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screenPos));
    if (chosen >= 1000 && chosen < 1000 + static_cast<int>(ids.size())) {
        it.otherAccountId = ids[chosen - 1000];
        it.include = true;
        tf::revalidateInvPlan(*ctx_.ledger, *invPlan_);
        UpdateChrome();
    }
}

// A security the import will create: its symbol and name (nothing is written until Import).
void ImportView::EditInvSecurity(int sec) {
    if (!invPlan_ || sec < 0 || sec >= static_cast<int>(invPlan_->securities.size())) return;
    auto& s = invPlan_->securities[sec];
    if (s.securityId != tf::kNoId) return;
    auto& L = *ctx_.ledger;
    if (!s.candidates.empty()) {
        // a conflict: the user says which security the file means (nothing is renamed or re-pointed)
        wxMenu menu;
        std::vector<tf::Id> ids = s.candidates;
        for (size_t i = 0; i < ids.size(); ++i)
            if (auto x = tf::security(L, ids[i])) menu.Append(1000 + static_cast<int>(i), theme::u8(x->symbol + "  " + x->name));
        // or none of them: a new security as the file describes it (when no security has its ticker)
        const std::string fileSym = s.info.ticker;
        const bool newOk = !fileSym.empty() && !tf::findSecurity(L, fileSym);
        if (newOk) {
            menu.AppendSeparator();
            menu.Append(999, theme::u8("A new security, " + fileSym + (s.info.name.empty() ? std::string() : "  " + s.info.name)));
        }
        int chosen = GetPopupMenuSelectionFromUser(menu, ScreenToClient(wxGetMousePosition()));
        if (chosen == 999 && newOk) {
            if (auto why = tf::chooseInvSecurity(L, *invPlan_, sec, tf::kNoId); !why.empty())
                wxMessageBox(theme::u8(why), "Import", wxICON_INFORMATION | wxOK, this);
            UpdateChrome();
            return;
        }
        if (chosen < 1000 || chosen >= 1000 + static_cast<int>(ids.size())) return;
        if (auto why = tf::chooseInvSecurity(L, *invPlan_, sec, ids[chosen - 1000]); !why.empty())
            wxMessageBox(theme::u8(why), "Import", wxICON_INFORMATION | wxOK, this);
        UpdateChrome();
        return;
    }
    wxString sym = wxGetTextFromUser("Symbol (ticker) of the new security " + theme::u8(s.name.empty() ? s.key : s.name) + ":",
                                     "New security", theme::u8(s.symbol), this);
    if (sym.empty()) return;  // cancelled
    if (auto existing = tf::findSecurity(L, theme::s8(sym.Upper().Strip(wxString::both)))) {
        // already in the book: the user may say the file's security is that one
        if (wxMessageBox(theme::u8(existing->symbol) + " is already in your book (" + theme::u8(existing->name) +
                             "). Is this file's security that one?",
                         "Import", wxYES_NO | wxICON_QUESTION, this) == wxYES) {
            tf::chooseInvSecurity(L, *invPlan_, sec, existing->id);
            UpdateChrome();
        }
        return;
    }
    wxString nm = wxGetTextFromUser("Its name:", "New security", theme::u8(s.name), this);
    s.symbol = theme::s8(sym.Upper().Strip(wxString::both));
    if (!nm.empty()) s.name = theme::s8(nm.Strip(wxString::both));
    tf::revalidateInvPlan(*ctx_.ledger, *invPlan_);
    UpdateChrome();
}

void ImportView::DoImportInv() {
    if (!invPlan_) return;
    auto& L = *ctx_.ledger;
    if (auto why = tf::invImportRefusal(L, invPlan_->accountId); !why.empty()) {
        wxMessageBox(theme::u8(why), "This file can't go into that account", wxICON_INFORMATION | wxOK, this);
        return;
    }
    if (invSum_.nIncluded == 0) {
        wxBell();
        if (ctx_.setStatus) ctx_.setStatus("Nothing to import: every transaction is already in the account or left out.");
        return;
    }
    tf::InvPlan plan = *invPlan_;
    tf::InvApplyResult res;
    // a brokerage CSV: its mapping profile is saved by the import itself, in its one undoable step
    std::optional<tf::csv::Profile> prof = CsvProfileToSave(plan.accountId);
    try {
        ctx_.run(tf::makeSnapshot("Import " + theme::s8(wxFileName(path_).GetFullName()), [&](tf::Ledger& l) {
            tf::DbTxn tx(l.db());
            if (prof) tf::csv::saveProfile(l, *prof);
            res = tf::applyInvImport(l, plan);
            tx.commit();
        }));
    } catch (const std::exception& e) {
        L.reload();
        wxMessageBox(theme::u8(e.what()) + "\n\nNothing was imported.", "Import", wxICON_INFORMATION | wxOK, this);
        return;
    }
    tf::Id acct = plan.accountId;
    wxString profName;
    if (prof)
        if (auto saved = tf::csv::profileBySignature(L, prof->signature)) profName = theme::u8(saved->name);
    hasReturn_ = false;
    Reset();
    UpdateChrome();
    if (ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Holdings, acct});
    if (ctx_.setStatus) {
        wxString s = wxString::Format("Imported %d investment transaction%s", res.added, res.added == 1 ? "" : "s");
        if (res.matched) s += wxString::Format(", %d matched", res.matched);
        if (res.securitiesCreated) s += wxString::Format(", %d new securit%s", res.securitiesCreated, res.securitiesCreated == 1 ? "y" : "ies");
        if (!profName.empty()) s += L". The column mapping is saved as \x201C" + profName + L"\x201D";
        ctx_.setStatus(s + ". Ctrl+Z undoes all of it.");
    }
}
