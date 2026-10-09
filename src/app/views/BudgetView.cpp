#include "views/BudgetView.h"

#include <algorithm>
#include <functional>
#include <set>

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include "CategoryDialogs.h"
#include "CategoryOps.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kTopH = theme::kHeaderHeight;  // header band
constexpr int kOuter = 20;                   // page padding
constexpr int kRailW = 292;                  // right rail width
constexpr int kRailGap = 16;
constexpr int kHeadH = 52;                   // table header (label + column total)
constexpr int kGroupH = 30;
constexpr int kLineH = 26;
constexpr int kColW = 112;                   // numeric column pitch
constexpr int kBarW = 112;

const wchar_t* kMonthShort[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
const wchar_t* kMonthLong[] = {L"January", L"February", L"March",     L"April",   L"May",      L"June",
                               L"July",    L"August",   L"September", L"October", L"November", L"December"};

wxString monthName(int key) { return kMonthLong[(key % 100) - 1]; }

// Budget entry: "250", "1,200.50", "100+40-15" (arithmetic), "+25" / "-25" (adjust the current value).
std::optional<tf::Money> evalEntry(const wxString& raw, tf::Money current) {
    wxString s = raw;
    s.Trim().Trim(false);
    if (s.empty()) return tf::Money();
    bool relative = s[0] == '+' || s[0] == '-';
    tf::Money total = relative ? current : tf::Money();
    size_t i = 0;
    int sign = 1;
    if (relative) { sign = s[0] == '-' ? -1 : 1; i = 1; }
    wxString term;
    auto flush = [&]() -> bool {
        term.Trim().Trim(false);
        if (term.empty()) return false;
        auto m = tf::Money::parse(theme::s8(term));
        if (!m) return false;
        total += sign > 0 ? *m : -*m;
        term.clear();
        return true;
    };
    for (; i < s.size(); ++i) {
        wxUniChar ch = s[i];
        if ((ch == '+' || ch == '-') && !term.Strip(wxString::both).empty()) {
            if (!flush()) return std::nullopt;
            sign = ch == '-' ? -1 : 1;
        } else {
            term += ch;
        }
    }
    if (!flush()) return std::nullopt;
    return total;
}

void fillTriangle(wxDC& dc, wxPoint a, wxPoint b, wxPoint c, const wxColour& col) {
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (!gc) return;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(col));
    auto p = gc->CreatePath();
    p.MoveToPoint(a.x, a.y);
    p.AddLineToPoint(b.x, b.y);
    p.AddLineToPoint(c.x, c.y);
    p.CloseSubpath();
    gc->FillPath(p);
}

}  // namespace

class BudgetCanvas : public wxWindow {
public:
    BudgetCanvas(wxWindow* parent, BudgetView* view, AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().appBg);
        editor_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                 wxTE_RIGHT | wxTE_PROCESS_ENTER | wxBORDER_NONE);
        editor_->SetFont(theme::font(Font::Numeric));
        editor_->SetBackgroundColour(colors().surface);
        editor_->SetToolTip("Type an amount, arithmetic such as 120+35, or +25 / -25 to adjust.\n"
                            "Enter or Tab: save and go to the next category. Esc: cancel.");
        editor_->Hide();
        editor_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { CommitEdit(+1); });
        editor_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { UpdatePreview(); });
        editor_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_ESCAPE: CancelEdit(); break;
                case WXK_TAB: CommitEdit(e.ShiftDown() ? -1 : +1); break;
                case WXK_UP: CommitEdit(-1); break;
                case WXK_DOWN: CommitEdit(+1); break;
                default: e.Skip();
            }
        });
        Bind(wxEVT_PAINT, &BudgetCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { ClampScroll(); PlaceEditor(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, &BudgetCanvas::OnMotion, this);
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (!dragThumb_) SetHover(-1);
        });
        Bind(wxEVT_LEFT_DOWN, &BudgetCanvas::OnLeftDown, this);
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) { ShowMenu(e.GetPosition()); });
        Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
            if (e.GetPosition() == wxDefaultPosition) ShowMenu(wxPoint(TableRect().x + 40, TableRect().y + kHeadH));
            else e.Skip();
        });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
            if (dragThumb_) { dragThumb_ = false; if (HasCapture()) ReleaseMouse(); }
        });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { dragThumb_ = false; });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            int lines = -e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * e.GetLinesPerAction();
            ScrollBy(lines * kLineH);
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_PAGEUP: view_->SetMonth(tf::monthKeyAdd(view_->Month(), -1)); break;
                case WXK_PAGEDOWN: view_->SetMonth(tf::monthKeyAdd(view_->Month(), 1)); break;
                case WXK_HOME: view_->SetMonth(view_->TodayMonth()); break;
                case WXK_UP: ScrollBy(-kLineH); break;
                case WXK_DOWN: ScrollBy(kLineH); break;
                case WXK_RETURN: BeginEditFirst(); break;
                case WXK_INSERT:
                case WXK_NUMPAD_INSERT: AddCategory(tf::kNoId); break;
                default: e.Skip();
            }
        });
    }

    void Rebuild() {
        rows_.clear();
        auto& d = view_->Data();
        for (auto& g : d.groups) {
            Row gr;
            gr.group = true;
            gr.id = g.groupId;
            gr.name = theme::u8(g.name);
            gr.count = 0;
            for (auto& l : g.lines)
                if (!(l.hidden && l.assigned.isZero() && l.activity.isZero() && l.available.isZero())) gr.count++;
            gr.assigned = g.assigned;
            gr.activity = g.activity;
            gr.available = g.available;
            for (auto& l : g.lines) gr.carry += l.carryIn;
            rows_.push_back(gr);
            if (collapsed_.count(g.groupId)) continue;
            for (auto& l : g.lines) {
                if (l.hidden && l.assigned.isZero() && l.activity.isZero() && l.available.isZero()) continue;
                auto a = ctx_.ledger->account(l.categoryId);
                Row r;
                r.id = l.categoryId;
                r.groupId = g.groupId;
                r.group = false;
                r.name = a ? theme::u8(a->name) : wxString("?");
                if (l.hidden) r.name += " (hidden)";
                r.carry = l.carryIn;
                r.assigned = l.assigned;
                r.activity = l.activity;
                r.available = l.available;
                rows_.push_back(r);
            }
        }
        if (editCat_ != tf::kNoId && IndexOf(editCat_) < 0) CancelEdit();
        ClampScroll();
        PlaceEditor();
        Refresh();
    }

    void BeginEditFirst() {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (!rows_[i].group) { BeginEdit(static_cast<int>(i)); return; }
    }

    void ResetScroll() { scroll_ = 0; }
    void TypeInEditor(const wxString& s) {
        if (editCat_ == tf::kNoId) return;
        editor_->SetValue(s);  // fires wxEVT_TEXT -> preview
        editor_->SetInsertionPointEnd();
    }

private:
    struct Row {
        bool group = false;
        tf::Id id = tf::kNoId;
        wxString name;
        int count = 0;
        tf::Id groupId = tf::kNoId;
        tf::Money carry, assigned, activity, available;
    };

    enum class Hit { None, Prev, Next, Month, Today, Group, Cell, Row, Cover, CoverAll, CopyLast, Average, Thumb, AddCat };
    struct HitBox {
        wxRect r;
        Hit kind;
        int64_t arg;  // month key, account id, row index
    };

    // ---------------------------------------------------------------- geometry

    wxRect TableRect() const {
        auto sz = GetClientSize();
        int railW = RailVisible() ? kRailW + kRailGap : 0;
        return wxRect(kOuter, kTopH + kOuter, std::max(560, sz.x - 2 * kOuter - railW), std::max(120, sz.y - kTopH - 2 * kOuter));
    }
    bool RailVisible() const { return GetClientSize().x >= 1000; }
    wxRect RailRect() const {
        auto t = TableRect();
        return wxRect(t.GetRight() + 1 + kRailGap, t.y, kRailW, t.height);
    }
    wxRect BodyRect() const {
        auto t = TableRect();
        return wxRect(t.x + 1, t.y + kHeadH, t.width - 2, t.height - kHeadH - 1);
    }
    struct Cols {
        int name, bar, carry, assigned, activity, available;  // right edges for numbers, left for name/bar
    };
    Cols Columns() const {
        auto t = TableRect();
        Cols c;
        c.available = t.GetRight() - 22;
        c.activity = c.available - kColW;
        c.assigned = c.activity - kColW;
        c.carry = c.assigned - kColW;
        c.bar = c.carry - kColW + 8 - kBarW;
        c.name = t.x + 20;
        return c;
    }
    int RowH(const Row& r) const { return r.group ? kGroupH : kLineH; }
    int ContentH() const {
        int h = 0;
        for (auto& r : rows_) h += RowH(r);
        return h;
    }
    int RowTop(int idx) const {  // unscrolled, relative to body top
        int y = 0;
        for (int i = 0; i < idx; ++i) y += RowH(rows_[i]);
        return y;
    }
    int MaxScroll() const { return std::max(0, ContentH() - BodyRect().height); }
    void ClampScroll() { scroll_ = std::clamp(scroll_, 0, MaxScroll()); }
    void ScrollBy(int dy) {
        int before = scroll_;
        scroll_ += dy;
        ClampScroll();
        if (scroll_ != before) { PlaceEditor(); Refresh(); }
    }
    void EnsureVisible(int idx) {
        auto b = BodyRect();
        int top = RowTop(idx), h = RowH(rows_[idx]);
        if (top < scroll_) scroll_ = top - (idx > 0 && rows_[idx - 1].group ? kGroupH : 0);
        else if (top + h > scroll_ + b.height) scroll_ = top + h - b.height + 8;
        ClampScroll();
    }
    int IndexOf(tf::Id cat) const {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (!rows_[i].group && rows_[i].id == cat) return static_cast<int>(i);
        return -1;
    }
    wxRect CellRect(int idx) const {  // budgeted input box, in client coordinates
        auto b = BodyRect();
        auto c = Columns();
        int y = b.y + RowTop(idx) - scroll_;
        return wxRect(c.assigned - 96, y + 3, 106, kLineH - 6);
    }

    // ---------------------------------------------------------------- editing

    // Live preview of the amount being typed: every total that depends on it shows the new value.
    void UpdatePreview() {
        tf::Money before = delta_;
        bool badBefore = badEntry_;
        delta_ = tf::Money();
        badEntry_ = false;
        int idx = editCat_ == tf::kNoId ? -1 : IndexOf(editCat_);
        if (idx >= 0) {
            auto m = evalEntry(editor_->GetValue(), rows_[idx].assigned);
            if (m) delta_ = *m - rows_[idx].assigned;
            else badEntry_ = true;
        }
        if (delta_ != before || badEntry_ != badBefore) Refresh();
    }
    tf::Money DeltaFor(const Row& r) const {
        if (editCat_ == tf::kNoId || delta_.isZero()) return tf::Money();
        if (r.group) return r.id == editGroup_ ? delta_ : tf::Money();
        return r.id == editCat_ ? delta_ : tf::Money();
    }

    void BeginEdit(int idx) {
        editCat_ = rows_[idx].id;
        editGroup_ = rows_[idx].groupId;
        delta_ = tf::Money();
        badEntry_ = false;
        EnsureVisible(idx);
        editor_->ChangeValue(rows_[idx].assigned.isZero() ? wxString() : wxString::FromUTF8(rows_[idx].assigned.toPlain()));
        PlaceEditor();
        editor_->Show();
        editor_->SetFocus();
        editor_->SelectAll();
        Refresh();
    }
    void CancelEdit() {
        editCat_ = tf::kNoId;
        delta_ = tf::Money();
        badEntry_ = false;
        editor_->Hide();
        SetFocus();
        Refresh();
    }
    void PlaceEditor() {
        if (editCat_ == tf::kNoId) return;
        int idx = IndexOf(editCat_);
        if (idx < 0) return;
        auto r = CellRect(idx);
        auto b = BodyRect();
        if (r.y < b.y || r.GetBottom() > b.GetBottom()) { editor_->Move(-1000, -1000); return; }
        int eh = editor_->GetBestSize().y;
        editor_->SetSize(r.x + 6, r.y + (r.height - eh) / 2, r.width - 16, eh);
    }
    void CommitEdit(int move) {
        if (editCat_ == tf::kNoId) return;
        tf::Id cat = editCat_;
        int idx = IndexOf(cat);
        if (idx < 0) { CancelEdit(); return; }
        auto m = evalEntry(editor_->GetValue(), rows_[idx].assigned);
        if (!m) {
            ctx_.setStatus("Could not read \"" + editor_->GetValue() + "\" as an amount");
            editor_->SelectAll();
            return;
        }
        view_->CommitAssigned(cat, *m);  // reloads -> Rebuild
        idx = IndexOf(cat);
        int n = static_cast<int>(rows_.size());
        int j = idx + move;
        while (j >= 0 && j < n && rows_[j].group) j += move;
        if (idx >= 0 && j >= 0 && j < n) BeginEdit(j);
        else CancelEdit();
    }

    // ---------------------------------------------------------------- mouse

    int HitIndex(const wxPoint& p) const {
        for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i)
            if (hits_[i].r.Contains(p)) return i;
        return -1;
    }
    void SetHover(int h) {
        Hit k = h >= 0 ? hits_[h].kind : Hit::None;
        int64_t a = h >= 0 ? hits_[h].arg : 0;
        if (k == hoverKind_ && a == hoverArg_) return;
        hoverKind_ = k;
        hoverArg_ = a;
        bool hand = k != Hit::None && k != Hit::Row && k != Hit::Thumb;
        SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        UpdateTooltip(h);
        Refresh();
    }
    void UpdateTooltip(int h) {
        wxString tip;
        if (h >= 0) {
            auto& hb = hits_[h];
            if (hb.kind == Hit::Row || hb.kind == Hit::Cell) {
                auto& r = rows_[static_cast<size_t>(hb.arg)];
                tip = r.name + "\n" + "Carried in " + theme::money(r.carry) + "\n" + "+ Budgeted " + theme::money(r.assigned) + "\n" +
                      (r.activity.cents <= 0 ? wxString(L"\x2212 Spent ") + theme::money(-r.activity)
                                             : wxString("+ Refunds ") + theme::money(r.activity)) +
                      "\n= Available " + theme::money(r.available);
                if (r.available.cents < 0) tip += "\n\nOverspending is covered from next month's To Budget.";
            } else if (hb.kind == Hit::Cover) {
                tip = "Budget the overspent amount from To Budget";
            } else if (hb.kind == Hit::CopyLast) {
                tip = "Set every category's budget to last month's amount (undo with Ctrl+Z)";
            } else if (hb.kind == Hit::Average) {
                tip = "Set every category's budget to its average spending over the last 3 months (undo with Ctrl+Z)";
            } else if (hb.kind == Hit::Group) {
                tip = "Collapse or expand. Right-click for category actions";
            } else if (hb.kind == Hit::AddCat) {
                tip = hb.arg ? wxString("Add a category to this group") : wxString("Add a spending category (Insert)");
            }
        }
        if (tip != tip_) {
            tip_ = tip;
            if (tip.empty()) UnsetToolTip();
            else SetToolTip(tip);
        }
    }
    void OnMotion(wxMouseEvent& e) {
        if (dragThumb_) {
            auto b = BodyRect();
            int track = b.height - thumbH_;
            if (track > 0) {
                scroll_ = dragScroll0_ + (e.GetY() - dragY0_) * MaxScroll() / track;
                ClampScroll();
                PlaceEditor();
                Refresh();
            }
            return;
        }
        SetHover(HitIndex(e.GetPosition()));
    }
    void OnLeftDown(wxMouseEvent& e) {
        int h = HitIndex(e.GetPosition());
        if (h < 0) { if (editCat_ != tf::kNoId) CommitEdit(0); else SetFocus(); return; }
        HitBox hb = hits_[h];
        switch (hb.kind) {
            case Hit::Prev: view_->SetMonth(tf::monthKeyAdd(view_->Month(), -1)); break;
            case Hit::Next: view_->SetMonth(tf::monthKeyAdd(view_->Month(), 1)); break;
            case Hit::Month: view_->SetMonth(static_cast<int>(hb.arg)); break;
            case Hit::Today: view_->SetMonth(view_->TodayMonth()); break;
            case Hit::Group:
                if (collapsed_.count(hb.arg)) collapsed_.erase(hb.arg);
                else collapsed_.insert(hb.arg);
                Rebuild();
                break;
            case Hit::Cell:
            case Hit::Row: {
                int idx = static_cast<int>(hb.arg);
                if (idx >= 0 && idx < static_cast<int>(rows_.size()) && !rows_[idx].group) {
                    if (editCat_ != tf::kNoId && editCat_ != rows_[idx].id) {
                        tf::Id target = rows_[idx].id;
                        CommitEdit(0);
                        int j = IndexOf(target);
                        if (j >= 0) BeginEdit(j);
                    } else {
                        BeginEdit(idx);
                    }
                }
                break;
            }
            case Hit::Cover: view_->CoverOverspending(hb.arg); break;
            case Hit::CoverAll: view_->CoverAll(); break;
            case Hit::CopyLast: view_->FillFromLastMonth(); break;
            case Hit::Average: view_->FillFromAverage(); break;
            case Hit::AddCat: AddCategory(hb.arg); break;
            case Hit::Thumb:
                dragThumb_ = true;
                dragY0_ = e.GetY();
                dragScroll0_ = scroll_;
                CaptureMouse();
                break;
            case Hit::None: break;
        }
    }
    // New category from the budget: inside `group` (a parent account; kNoId = top level). The new
    // category is listed right away with its budget cell open, so the amount can be typed next.
    void AddCategory(tf::Id group) {
        if (editCat_ != tf::kNoId) CommitEdit(0);
        tf::Id made = catui::NewCategory(this, ctx_, tf::AccountType::Expense, group);
        if (made == tf::kNoId) return;
        if (auto* a = ctx_.ledger->account(made)) collapsed_.erase(a->parentId);
        view_->EnsureFresh();
        Rebuild();
        int idx = IndexOf(made);
        if (idx >= 0) BeginEdit(idx);
    }
    void ShowMenu(const wxPoint& pt) {
        int h = HitIndex(pt);
        tf::Id cat = tf::kNoId, group = tf::kNoId;
        if (h >= 0) {
            auto& hb = hits_[h];
            if ((hb.kind == Hit::Row || hb.kind == Hit::Cell) && hb.arg >= 0 && hb.arg < static_cast<int64_t>(rows_.size())) {
                cat = rows_[static_cast<size_t>(hb.arg)].id;
                group = rows_[static_cast<size_t>(hb.arg)].groupId;
            } else if (hb.kind == Hit::Group || (hb.kind == Hit::AddCat && hb.arg)) {
                group = hb.arg;
            }
        }
        auto& L = *ctx_.ledger;
        enum { kNewIn = 1, kNewTop, kManage, kCat = 100 };
        wxMenu m;
        auto* g = L.account(group);
        bool realGroup = g && g->parentId != tf::kNoId;
        if (realGroup) m.Append(kNewIn, wxString::Format("&New category in %s...", theme::u8(g->name)));
        m.Append(kNewTop, "New &top-level category...\tIns");
        tf::Id target = cat != tf::kNoId ? cat : (realGroup ? group : tf::kNoId);
        if (target != tf::kNoId) {
            auto* a = L.account(target);
            wxString nm = theme::u8(a->name);
            m.AppendSeparator();
            m.Append(kCat + 2, wxString::Format("&Rename %s...", nm));
            m.Append(kCat + 3, wxString::Format("&Move %s...", nm));
            if (L.children(target).empty()) m.Append(kCat + 4, wxString::Format("Mer&ge %s into...", nm));
            m.Append(kCat + 5, a->hidden ? wxString::Format("S&how %s", nm) : wxString::Format("&Hide %s", nm));
            m.Append(kCat + 6, wxString::Format("&Delete %s...", nm));
        }
        m.AppendSeparator();
        m.Append(kManage, "Manage &categories...\tCtrl+Shift+C");
        int choice = GetPopupMenuSelectionFromUser(m, pt);
        if (choice == kNewIn) AddCategory(group);
        else if (choice == kNewTop) AddCategory(tf::kNoId);
        else if (choice == kManage) { if (ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Categories, target}); }
        else catui::HandleCategoryItem(choice, this, ctx_, target, kCat);
    }

    bool IsHover(Hit k, int64_t arg) const { return hoverKind_ == k && hoverArg_ == arg; }
    void AddHit(const wxRect& r, Hit k, int64_t arg = 0) { hits_.push_back({r, k, arg}); }

    // ---------------------------------------------------------------- painting helpers

    static int TextH(wxDC& dc) { return dc.GetCharHeight(); }
    void Card(wxDC& dc, const wxRect& r) {
        auto& c = colors();
        theme::fillRoundRect(dc, r, theme::kRadius + 2, c.surface, c.border);
    }
    void Label(wxDC& dc, const wxString& s, int x, int y, const wxColour& col) {
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(col);
        dc.DrawText(s, x, y);
    }
    void LabelRight(wxDC& dc, const wxString& s, int right, int y, const wxColour& col) {
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(col);
        theme::drawTextRight(dc, s, right, y);
    }
    // Money with a true minus sign (U+2212), tabular digits.
    static wxString Amount(tf::Money m) {
        wxString s = theme::money(m.abs());
        return m.cents < 0 ? wxString(L"\x2212") + s : s;
    }
    static wxString AmountSym(tf::Money m) {
        wxString s = theme::money(m.abs(), true);
        return m.cents < 0 ? wxString(L"\x2212") + s : s;
    }
    void LinkButton(wxDC& dc, const wxString& s, int right, int cy, Hit k, int64_t arg, bool bold = true) {
        auto& c = colors();
        dc.SetFont(theme::font(bold ? Font::SmallBold : Font::Small));
        auto sz = dc.GetTextExtent(s);
        wxRect r(right - sz.x - 16, cy - 11, sz.x + 16, 22);
        bool hov = IsHover(k, arg);
        if (hov) theme::fillRoundRect(dc, r, 4, c.accentSoft);
        dc.SetTextForeground(c.accent);
        dc.DrawText(s, r.x + 8, cy - sz.y / 2);
        AddHit(r, k, arg);
    }

    // ---------------------------------------------------------------- paint

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        hits_.clear();
        PaintHeader(dc);
        PaintTable(dc);
        if (RailVisible()) PaintRail(dc);
    }

    void PaintHeader(wxDC& dc) {
        auto& c = colors();
        auto& d = view_->Data();
        int W = GetClientSize().x;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.headerBg));
        dc.DrawRectangle(0, 0, W, kTopH);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, kTopH - 1, W, kTopH - 1);

        int month = view_->Month();
        int x = 24;
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        wxString title = monthName(month) + " " + wxString::Format("%d", month / 100);
        dc.DrawText(title, x, 10);
        // subtitle: category count + overspent status
        int cats = 0, over = 0;
        for (auto& g : d.groups)
            for (auto& l : g.lines) {
                ++cats;
                if (l.available.cents < 0) ++over;
            }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString sub = wxString::Format(L"Budget  \x00B7  %d categories in %d groups", cats, static_cast<int>(d.groups.size()));
        dc.DrawText(sub, x + 1, 38);
        int sx = x + 1 + dc.GetTextExtent(sub).x;
        if (over > 0) {
            wxString o = wxString::Format(L"  \x00B7  %d overspent", over);
            dc.SetTextForeground(c.negative);
            dc.DrawText(o, sx, 38);
        } else {
            dc.SetTextForeground(c.positive);
            dc.DrawText(wxString(L"  \x00B7  nothing overspent"), sx, 38);
        }

        // month strip, right aligned: [This month]  <  2026  Jan ... Dec  >
        const int pillW = 40, pillH = 28, cy = kTopH / 2;
        int right = W - 24;
        int nextX = right - 28;
        int stripRight = nextX - 4;
        int stripX = stripRight - 12 * pillW;
        dc.SetFont(theme::font(Font::SmallBold));
        wxString yr = wxString::Format("%d", month / 100);
        int yrW = dc.GetTextExtent(yr).x;
        int yearX = stripX - 10 - yrW;
        int prevX = yearX - 10 - 28;

        auto chevron = [&](int bx, bool left, Hit k) {
            wxRect r(bx, cy - 14, 28, 28);
            bool hov = IsHover(k, 0);
            theme::fillRoundRect(dc, r, theme::kRadius, hov ? c.surfaceAlt : c.surface, c.borderStrong);
            int mx = r.x + 14, my = cy;
            if (left) fillTriangle(dc, wxPoint(mx + 2, my - 5), wxPoint(mx + 2, my + 5), wxPoint(mx - 3, my), c.text);
            else fillTriangle(dc, wxPoint(mx - 2, my - 5), wxPoint(mx - 2, my + 5), wxPoint(mx + 3, my), c.text);
            AddHit(r, k);
        };
        chevron(prevX, true, Hit::Prev);
        chevron(nextX, false, Hit::Next);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(yr, yearX, cy - TextH(dc) / 2);

        int year = month / 100;
        int todayKey = view_->TodayMonth();
        int first = view_->FirstMonth();
        // subtle track behind the strip
        theme::fillRoundRect(dc, wxRect(stripX - 3, cy - pillH / 2 - 3, 12 * pillW + 6, pillH + 6), theme::kRadius + 2, c.surfaceAlt, c.border);
        for (int m = 1; m <= 12; ++m) {
            int key = year * 100 + m;
            wxRect r(stripX + (m - 1) * pillW, cy - pillH / 2, pillW, pillH);
            bool sel = key == month;
            bool hov = IsHover(Hit::Month, key);
            if (sel) theme::fillRoundRect(dc, r, theme::kRadius, c.accent);
            else if (hov) theme::fillRoundRect(dc, r, theme::kRadius, c.border);
            dc.SetFont(theme::font(sel ? Font::SmallBold : Font::Small));
            wxColour fg = sel ? c.accentText : (first != 0 && key < first) ? c.textFaint : (key > todayKey ? c.textMuted : c.text);
            dc.SetTextForeground(fg);
            wxString s = kMonthShort[m - 1];
            auto sz = dc.GetTextExtent(s);
            dc.DrawText(s, r.x + (r.width - sz.x) / 2, r.y + (r.height - sz.y) / 2 - (key == todayKey ? 2 : 0));
            if (key == todayKey) {
                wxColour dot = sel ? c.accentText : c.accent;
                theme::fillRoundRect(dc, wxRect(r.x + r.width / 2 - 2, r.GetBottom() - 6, 4, 4), 2, dot);
            }
            AddHit(r, Hit::Month, key);
        }
        if (month != todayKey) {
            dc.SetFont(theme::font(Font::SmallBold));
            wxString s = "This month";
            int w = dc.GetTextExtent(s).x + 20;
            wxRect r(prevX - 10 - w, cy - 14, w, 28);
            bool hov = IsHover(Hit::Today, 0);
            theme::fillRoundRect(dc, r, theme::kRadius, hov ? c.accentSoft : c.surface, c.borderStrong);
            dc.SetTextForeground(c.accent);
            dc.DrawText(s, r.x + 10, cy - TextH(dc) / 2);
            AddHit(r, Hit::Today);
        }
    }

    void Bar(wxDC& dc, int x, int cy, int w, tf::Money funded, tf::Money spent, bool group) {
        auto& c = colors();
        int h = group ? 6 : 5;
        wxRect track(x, cy - h / 2, w, h);
        theme::fillRoundRect(dc, track, h / 2, theme::blend(c.border, c.surface, 0.25));
        if (spent.cents <= 0 && funded.cents <= 0) return;
        if (funded.cents <= 0) {  // spent with nothing funded: all over
            theme::fillRoundRect(dc, track, h / 2, c.negative);
            return;
        }
        double f = static_cast<double>(std::max<int64_t>(0, spent.cents)) / static_cast<double>(funded.cents);
        wxColour col = f > 1.0005 ? c.negative : theme::blend(c.accent, c.surface, group ? 0.15 : 0.35);
        int fw = static_cast<int>(std::min(1.0, f) * w + 0.5);
        if (fw > 0) theme::fillRoundRect(dc, wxRect(x, track.y, std::max(fw, h), h), h / 2, col);
    }

    void PaintTable(wxDC& dc) {
        auto& c = colors();
        auto& d = view_->Data();
        auto t = TableRect();
        auto b = BodyRect();
        auto cols = Columns();
        Card(dc, t);

        // ---- sticky header with column totals
        int ly = t.y + 9, vy = t.y + 26;
        Label(dc, "CATEGORY", cols.name, ly, c.textMuted);
        {
            // "+ Add category": always visible, next to the column label
            dc.SetFont(theme::font(Font::SmallBold));
            int lx = cols.name + dc.GetTextExtent("CATEGORY").x + 14;
            wxString add = "+ Add category";
            auto as = dc.GetTextExtent(add);
            wxRect ar(lx - 6, ly - 3, as.x + 12, as.y + 6);
            bool hov = IsHover(Hit::AddCat, 0);
            if (hov) theme::fillRoundRect(dc, ar, 4, c.accentSoft);
            dc.SetTextForeground(c.accent);
            dc.DrawText(add, lx, ly);
            AddHit(ar, Hit::AddCat, 0);
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textFaint);
        dc.DrawText(collapsed_.empty() ? wxString("Click a budgeted amount to edit") : wxString::Format("%d groups collapsed", static_cast<int>(collapsed_.size())),
                    cols.name, vy + 1);
        Label(dc, "USED", cols.bar, ly, c.textMuted);
        tf::Money carryTot;
        for (auto& g : d.groups)
            for (auto& l : g.lines) carryTot += l.carryIn;
        tf::Money dt = editCat_ != tf::kNoId ? delta_ : tf::Money();
        struct H { const char* label; int right; tf::Money v; bool changed; };
        H heads[] = {{"CARRIED IN", cols.carry, carryTot, false}, {"BUDGETED", cols.assigned, d.assigned + dt, !dt.isZero()},
                     {"SPENT", cols.activity, -d.activity, false}, {"AVAILABLE", cols.available, d.available + dt, !dt.isZero()}};
        for (auto& h : heads) {
            LabelRight(dc, h.label, h.right, ly, c.textMuted);
            dc.SetFont(theme::font(Font::NumericBold));
            dc.SetTextForeground(h.changed ? c.accent : (h.v.cents < 0 ? c.negative : c.text));
            theme::drawTextRight(dc, Amount(h.v), h.right, vy);
        }
        // funded vs spent bar for the whole month
        Bar(dc, cols.bar, vy + 9, kBarW, carryTot + d.assigned + dt, -d.activity, true);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(t.x + 1, b.y - 1, t.GetRight(), b.y - 1);

        // ---- body (clipped, scrolled)
        dc.SetClippingRegion(b);
        int y = b.y - scroll_;
        for (size_t i = 0; i < rows_.size(); ++i) {
            auto& r = rows_[i];
            int h = RowH(r);
            if (y + h < b.y) { y += h; continue; }
            if (y > b.GetBottom()) break;
            wxRect rr(b.x, y, b.width, h);
            int idx = static_cast<int>(i);
            bool editing = !r.group && r.id == editCat_;
            bool hov = (!r.group && (IsHover(Hit::Row, idx) || IsHover(Hit::Cell, idx))) || (r.group && IsHover(Hit::Group, r.id));
            dc.SetPen(*wxTRANSPARENT_PEN);
            if (r.group) {
                dc.SetBrush(wxBrush(hov ? theme::blend(c.surfaceAlt, c.border, 0.35) : c.surfaceAlt));
                dc.DrawRectangle(rr);
            } else if (editing) {
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(rr);
            } else if (hov) {
                dc.SetBrush(wxBrush(c.rowHover));
                dc.DrawRectangle(rr);
            }
            if (i > 0) {
                dc.SetPen(wxPen(r.group ? c.border : theme::blend(c.border, c.surface, 0.45)));
                int lx = r.group ? b.x : cols.name + 18;
                dc.DrawLine(lx, y, b.GetRight(), y);
            }
            if (r.group) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(b.x, y + h - 1, b.GetRight(), y + h - 1);
            }
            int cy = y + h / 2;
            if (r.group) {
                bool open = !collapsed_.count(r.id);
                int ax = cols.name + 4;
                wxColour ac = c.textMuted;
                if (open) fillTriangle(dc, wxPoint(ax - 4, cy - 2), wxPoint(ax + 4, cy - 2), wxPoint(ax, cy + 3), ac);
                else fillTriangle(dc, wxPoint(ax - 2, cy - 4), wxPoint(ax - 2, cy + 4), wxPoint(ax + 3, cy), ac);
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.text);
                dc.DrawText(r.name, cols.name + 18, cy - TextH(dc) / 2);
                int nw = dc.GetTextExtent(r.name).x;
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(wxString::Format("%d", r.count), cols.name + 18 + nw + 7, cy - TextH(dc) / 2 + 1);
                tf::Money gd = DeltaFor(r);
                Bar(dc, cols.bar, cy, kBarW, r.carry + r.assigned + gd, -r.activity, true);
                dc.SetFont(theme::font(Font::NumericBold));
                int ty = cy - TextH(dc) / 2;
                dc.SetTextForeground(r.carry.isZero() ? c.textFaint : c.textMuted);
                theme::drawTextRight(dc, Amount(r.carry), cols.carry, ty);
                dc.SetTextForeground(gd.isZero() ? c.text : c.accent);
                theme::drawTextRight(dc, Amount(r.assigned + gd), cols.assigned, ty);
                dc.SetTextForeground(c.text);
                theme::drawTextRight(dc, Amount(-r.activity), cols.activity, ty);
                tf::Money gav = r.available + gd;
                dc.SetTextForeground(!gd.isZero() ? c.accent : (gav.cents < 0 ? c.negative : c.text));
                theme::drawTextRight(dc, Amount(gav), cols.available, ty);
                AddHit(wxRect(rr.x, std::max(rr.y, b.y), rr.width, h), Hit::Group, r.id);
                if (IsHover(Hit::Group, r.id) || IsHover(Hit::AddCat, r.id)) {
                    dc.SetFont(theme::font(Font::Small));
                    int px = cols.name + 18 + nw + 7 + dc.GetTextExtent(wxString::Format("%d", r.count)).x + 12;
                    wxRect pr(px, cy - 10, 20, 20);
                    bool on = IsHover(Hit::AddCat, r.id);
                    theme::fillRoundRect(dc, pr, 10, on ? c.accent : c.surface, on ? c.accent : c.borderStrong);
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(on ? c.accentText : c.accent);
                    auto ps = dc.GetTextExtent("+");
                    dc.DrawText("+", pr.x + (pr.width - ps.x) / 2, pr.y + (pr.height - ps.y) / 2 - 1);
                    if (pr.y >= b.y) AddHit(pr, Hit::AddCat, r.id);
                }
            } else {
                AddHit(wxRect(rr.x, std::max(rr.y, b.y), rr.width, std::min(rr.GetBottom(), b.GetBottom()) - std::max(rr.y, b.y) + 1), Hit::Row, idx);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                theme::drawTextEllipsized(dc, r.name, cols.name + 18, cy - TextH(dc) / 2, cols.bar - cols.name - 34);
                tf::Money ld = DeltaFor(r);
                Bar(dc, cols.bar, cy, kBarW, r.carry + r.assigned + ld, -r.activity, false);
                dc.SetFont(theme::font(Font::Numeric));
                int ty = cy - TextH(dc) / 2;
                dc.SetTextForeground(r.carry.isZero() ? c.textFaint : c.textMuted);
                theme::drawTextRight(dc, Amount(r.carry), cols.carry, ty);
                // budgeted: an input affordance
                wxRect cell = CellRect(idx);
                if (editing) {
                    theme::fillRoundRect(dc, wxRect(cell.x - 2, cell.y - 2, cell.width + 4, cell.height + 4), 6,
                                         theme::blend(badEntry_ ? c.negative : c.accent, c.surface, 0.8));
                    theme::fillRoundRect(dc, cell, 4, c.surface, badEntry_ ? c.negative : c.accent);
                } else {
                    if (IsHover(Hit::Cell, idx) || IsHover(Hit::Row, idx))
                        theme::fillRoundRect(dc, cell, 4, c.surface, IsHover(Hit::Cell, idx) ? c.accent : c.borderStrong);
                    dc.SetFont(theme::font(Font::Numeric));
                    dc.SetTextForeground(r.assigned.isZero() ? c.textFaint : c.text);
                    theme::drawTextRight(dc, Amount(r.assigned), cols.assigned, ty);
                }
                AddHit(cell, Hit::Cell, idx);
                dc.SetFont(theme::font(Font::Numeric));
                tf::Money spent = -r.activity;
                dc.SetTextForeground(spent.isZero() ? c.textFaint : (spent.cents < 0 ? c.positive : c.text));
                theme::drawTextRight(dc, Amount(spent), cols.activity, ty);
                // available: overspent gets a red pill; positive is green text; zero is faint.
                // While typing a new budget, the previewed balance shows in the accent colour.
                tf::Money avail = r.available + ld;
                wxString av = Amount(avail);
                if (!ld.isZero()) {
                    dc.SetFont(theme::font(Font::NumericBold));
                    auto sz = dc.GetTextExtent(av);
                    wxRect pill(cols.available - sz.x - 9, cy - 10, sz.x + 18, 20);
                    theme::fillRoundRect(dc, pill, 10, c.accentSoft);
                    dc.SetTextForeground(avail.cents < 0 ? c.negative : c.accent);
                    dc.DrawText(av, pill.x + 9, cy - sz.y / 2);
                } else if (avail.cents < 0) {
                    dc.SetFont(theme::font(Font::NumericBold));
                    auto sz = dc.GetTextExtent(av);
                    wxRect pill(cols.available - sz.x - 9, cy - 10, sz.x + 18, 20);
                    theme::fillRoundRect(dc, pill, 10, c.negativeSoft);
                    dc.SetTextForeground(c.negative);
                    dc.DrawText(av, pill.x + 9, cy - sz.y / 2);
                } else {
                    dc.SetFont(theme::font(r.available.isZero() ? Font::Numeric : Font::NumericBold));
                    dc.SetTextForeground(r.available.isZero() ? c.textFaint : c.positive);
                    theme::drawTextRight(dc, av, cols.available, ty);
                }
            }
            y += h;
        }
        dc.DestroyClippingRegion();

        // ---- scrollbar thumb
        int ch = ContentH();
        if (ch > b.height) {
            thumbH_ = std::max(36, b.height * b.height / ch);
            int ty = b.y + (b.height - thumbH_) * scroll_ / std::max(1, MaxScroll());
            wxRect thumb(t.GetRight() - 9, ty + 2, 5, thumbH_ - 4);
            bool hov = dragThumb_ || IsHover(Hit::Thumb, 0);
            theme::fillRoundRect(dc, thumb, 2, hov ? c.textFaint : c.borderStrong);
            AddHit(wxRect(thumb.x - 4, thumb.y, thumb.width + 8, thumb.height), Hit::Thumb);
        } else {
            thumbH_ = 0;
        }
    }

    // One label/value line in a rail card. `sub` is a faint qualifier after the label.
    void RailLine(wxDC& dc, int x, int w, int y, const wxString& label, const wxString& sub, const wxString& value,
                  const wxColour& valueCol, bool bold = false) {
        auto& c = colors();
        const int pad = 18;
        dc.SetFont(theme::font(bold ? Font::BodyBold : Font::Body));
        dc.SetTextForeground(bold ? c.text : c.textMuted);
        dc.DrawText(label, x + pad, y);
        if (!sub.empty()) {
            int lw = dc.GetTextExtent(label).x;
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(sub, x + pad + lw + 6, y + 1);
        }
        dc.SetFont(theme::font(bold ? Font::NumericBold : Font::Numeric));
        dc.SetTextForeground(valueCol);
        theme::drawTextRight(dc, value, x + w - pad, y);
    }
    static wxString Signed(tf::Money m) { return m.cents > 0 ? "+" + Amount(m) : Amount(m); }
    wxString GroupOf(tf::Id id) const {
        auto a = ctx_.ledger->account(id);
        if (!a) return wxString();
        auto p = ctx_.ledger->account(a->parentId);
        return (p && p->parentId != tf::kNoId) ? theme::u8(p->name) : wxString();
    }
    wxString NameOf(tf::Id id) const {
        auto a = ctx_.ledger->account(id);
        return a ? theme::u8(a->name) : wxString("?");
    }

    void PaintRail(wxDC& dc) {
        auto& c = colors();
        auto& d = view_->Data();
        auto rail = RailRect();
        int x = rail.x, w = rail.width;
        const int pad = 18, gap = 12, lh = 20;
        int month = view_->Month();
        int prevKey = tf::monthKeyAdd(month, -1);
        wxString mName = monthName(month), pName = monthName(prevKey);
        wxString mShort = kMonthShort[(month % 100) - 1];
        tf::Money dt = editCat_ != tf::kNoId ? delta_ : tf::Money();
        int bottom = rail.GetBottom();
        auto divider = [&](int yy) {
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.2)));
            dc.DrawLine(x + pad, yy, x + w - pad, yy);
        };

        // ---- To Budget (hero) with its derivation; previews the amount being typed
        tf::Money tb = d.toBudget - dt;
        int y = rail.y;
        int cardH = 108 + 4 * 22 + 6;
        Card(dc, wxRect(x, y, w, cardH));
        bool over = tb.cents < 0;
        Label(dc, over ? "OVERBUDGETED" : "TO BUDGET", x + pad, y + 16, over ? c.negative : c.textMuted);
        if (!dt.isZero()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, "was " + Amount(d.toBudget), x + w - pad, y + 16);
        }
        dc.SetFont(theme::fontOf(24, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(over ? c.negative : (tb.isZero() ? c.text : c.positive));
        dc.DrawText(AmountSym(tb), x + pad - 1, y + 32);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(!dt.isZero() ? c.accent : c.textMuted);
        wxString sub = !dt.isZero()  ? wxString(L"After this change  \x00B7  Enter saves, Esc cancels")
                       : over        ? wxString("Budgeted more than you have. Lower some budgets.")
                       : tb.isZero() ? wxString("Every dollar has a job.")
                                     : wxString("Cash not yet assigned to a category");
        dc.DrawText(sub, x + pad, y + 76);
        divider(y + 100);
        bool plainPay = d.startingBalances.isZero() && d.offBudget.isZero() && !d.grossIncome.isZero();
        struct L { wxString label; tf::Money v; bool changed; };
        L lines[] = {{"Left over from " + pName, d.carriedIn, false},
                     {(plainPay ? "Take-home pay in " : "Funds added in ") + mName, d.income, false},
                     {"Overspent in " + pName, -d.overspentPrev, false},
                     {"Budgeted in " + mName, -(d.assigned + dt), !dt.isZero()}};
        int ly = y + 110;
        for (auto& l : lines) {
            RailLine(dc, x, w, ly, l.label, wxString(), Signed(l.v), l.changed ? c.accent : (l.v.isZero() ? c.textFaint : c.text));
            ly += 22;
        }
        y += cardH + gap;

        // ---- overspent categories, with one-click Cover from To Budget
        std::vector<std::pair<tf::Id, tf::Money>> overs;
        for (auto& g : d.groups)
            for (auto& l : g.lines)
                if (l.available.cents < 0) overs.push_back({l.categoryId, l.available});
        std::sort(overs.begin(), overs.end(), [](auto& a, auto& b) { return a.second < b.second; });
        if (!overs.empty()) {
            int shown = std::min<int>(static_cast<int>(overs.size()), 3);
            bool more = static_cast<int>(overs.size()) > shown;
            cardH = 46 + shown * 28 + (more ? 22 : 0) + 6;
            Card(dc, wxRect(x, y, w, cardH));
            tf::Money tot;
            for (auto& o : overs) tot += o.second;
            Label(dc, wxString::Format(L"OVERSPENT  \x00B7  %d", static_cast<int>(overs.size())), x + pad, y + 16, c.negative);
            LinkButton(dc, "Cover all " + Amount(-tot), x + w - pad + 8, y + 22, Hit::CoverAll, 0);
            int ry = y + 44;
            for (int i = 0; i < shown; ++i) {
                auto& o = overs[i];
                int cy = ry + 14;
                if (i > 0) divider(ry);
                wxString name = NameOf(o.first), grp = GroupOf(o.first);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.text);
                dc.DrawText(name, x + pad, cy - TextH(dc) / 2);
                if (!grp.empty()) {
                    int nx = x + pad + dc.GetTextExtent(name).x;
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(c.textFaint);
                    dc.DrawText(grp, nx + 6, cy - TextH(dc) / 2 + 1);
                }
                LinkButton(dc, "Cover", x + w - pad + 8, cy, Hit::Cover, o.first);
                dc.SetFont(theme::font(Font::NumericBold));
                dc.SetTextForeground(c.negative);
                theme::drawTextRight(dc, Amount(o.second), x + w - pad - 52, cy - TextH(dc) / 2);
                ry += 28;
            }
            if (more) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString::Format("+ %d more in the table", static_cast<int>(overs.size()) - shown), x + pad, ry + 4);
            }
            y += cardH + gap;
        }

        // ---- the month's income: gross pay -> withholding -> what reached the budget accounts
        {
            int n = static_cast<int>(d.incomeBy.size() + d.withheldBy.size()) + (d.startingBalances.isZero() ? 0 : 1) +
                    (d.offBudget.isZero() ? 0 : 1);
            int withHead = d.withheldBy.empty() ? 0 : 22;
            cardH = n == 0 ? 72 : 40 + n * lh + withHead + 10 + 28;
            if (y + cardH <= bottom) {
                Card(dc, wxRect(x, y, w, cardH));
                Label(dc, mName.Upper() + " INCOME", x + pad, y + 16, c.textMuted);
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                if (!d.withheldBy.empty()) theme::drawTextRight(dc, wxString(L"gross \x2192 take-home"), x + w - pad, y + 16);
                int ry = y + 40;
                if (n == 0) {
                    dc.SetFont(theme::font(Font::Body));
                    dc.SetTextForeground(c.textMuted);
                    dc.DrawText("No income this month.", x + pad, ry);
                } else {
                    for (auto& i : d.incomeBy) {
                        RailLine(dc, x, w, ry, NameOf(i.categoryId), wxString(), Signed(i.amount), c.text);
                        ry += lh;
                    }
                    if (!d.startingBalances.isZero()) {
                        RailLine(dc, x, w, ry, "Opening balances", wxString(), Signed(d.startingBalances), c.text);
                        ry += lh;
                    }
                    if (!d.offBudget.isZero()) {
                        RailLine(dc, x, w, ry, "Off-budget transfers", wxString(), Signed(d.offBudget), c.text);
                        ry += lh;
                    }
                    if (!d.withheldBy.empty()) {
                        ry += 5;
                        dc.SetFont(theme::font(Font::SmallBold));
                        dc.SetTextForeground(c.textFaint);
                        dc.DrawText("WITHHELD FROM PAY", x + pad, ry);
                        ry += withHead - 5;
                        for (auto& wl : d.withheldBy) {
                            RailLine(dc, x, w, ry, NameOf(wl.categoryId), GroupOf(wl.categoryId), Signed(-wl.amount), c.textMuted);
                            ry += lh;
                        }
                    }
                    ry += 5;
                    divider(ry);
                    ry += 7;
                    RailLine(dc, x, w, ry, plainPay ? "Take-home pay" : "Added to budget", wxString(), Signed(d.income),
                             d.income.cents < 0 ? c.negative : c.positive, true);
                }
                y += cardH + gap;
            }
        }

        // ---- cash check: the budget accounts hold exactly what the categories and To Budget say
        {
            auto& cash = view_->CashAccounts();
            tf::Money sum;
            for (auto& a : cash) sum += a.balance;
            bool ok = sum == d.budgetCash && d.budgetCash == d.toBudget + d.available;
            int n = static_cast<int>(cash.size());
            cardH = 40 + n * lh + 9 + 3 * lh + 10;
            if (y + cardH <= bottom) {
                Card(dc, wxRect(x, y, w, cardH));
                Label(dc, "CASH CHECK", x + pad, y + 16, c.textMuted);
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(ok ? c.positive : c.negative);
                theme::drawTextRight(dc, ok ? wxString(L"\x2713  balances") : "off by " + Amount(sum - d.toBudget - d.available),
                                     x + w - pad, y + 16);
                int ry = y + 40;
                for (auto& a : cash) {
                    RailLine(dc, x, w, ry, a.name, wxString(), Amount(a.balance), a.balance.cents < 0 ? c.negative : c.text);
                    ry += lh;
                }
                ry += 3;
                divider(ry);
                ry += 6;
                tf::Date end = tf::Date(month * 100 + 1).lastOfMonth();
                RailLine(dc, x, w, ry, "Budget accounts", wxString::Format("%s %d", mShort, end.day()), Amount(sum), c.text, true);
                ry += lh;
                tf::Money inCats = d.available + dt, toB = d.toBudget - dt;  // follow the live preview
                RailLine(dc, x, w, ry, wxString(L"\x2212 In categories"), wxString(), Amount(inCats), dt.isZero() ? c.textMuted : c.accent);
                ry += lh;
                RailLine(dc, x, w, ry, "= To Budget", wxString(), Amount(toB),
                         !dt.isZero() ? c.accent : (toB.cents < 0 ? c.negative : c.positive), true);
                y += cardH + gap;
            }
        }

        // ---- quick budget
        cardH = 38 + 2 * 36;
        if (y + cardH <= bottom) {
            Card(dc, wxRect(x, y, w, cardH));
            Label(dc, "QUICK BUDGET", x + pad, y + 16, c.textMuted);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, "sets every category", x + w - pad, y + 16);
            struct Q { wxString label; tf::Money total; Hit k; bool enabled; };
            Q qs[] = {{"Copy " + pName + " budget", view_->PrevAssignedTotal(), Hit::CopyLast, !view_->PrevAssigned().empty()},
                      {"Average spent, last 3 months", view_->AvgSpent3Total(), Hit::Average, !view_->AvgSpent3().empty()}};
            int qy = y + 38;
            for (auto& q : qs) {
                wxRect r(x + pad - 8, qy, w - 2 * pad + 16, 30);
                bool hov = q.enabled && IsHover(q.k, 0);
                theme::fillRoundRect(dc, r, theme::kRadius, hov ? c.accentSoft : c.surface, hov ? c.accentSoft : c.border);
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(q.enabled ? c.accent : c.textFaint);
                dc.DrawText(q.label, r.x + 10, r.y + (r.height - TextH(dc)) / 2);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(q.enabled ? c.textMuted : c.textFaint);
                theme::drawTextRight(dc, Amount(q.total), r.GetRight() - 10, r.y + (r.height - TextH(dc)) / 2);
                if (q.enabled) AddHit(r, q.k);
                qy += 36;
            }
            y += cardH + gap;
        }
        // keyboard hints, pinned to the bottom of the rail when there is room
        int hy = bottom - 34;
        if (hy > y) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(L"Enter / Tab  next category  \x00B7  Esc  cancel", x + 4, hy);
            dc.DrawText(L"PgUp / PgDn  change month  \x00B7  Ctrl+Z  undo", x + 4, hy + 18);
        }
    }

    BudgetView* view_;
    AppContext& ctx_;
    std::vector<Row> rows_;
    std::set<int64_t> collapsed_;
    std::vector<HitBox> hits_;
    wxTextCtrl* editor_;
    tf::Id editCat_ = tf::kNoId;
    tf::Id editGroup_ = tf::kNoId;
    tf::Money delta_;     // typed budget - current budget of editCat_ (live preview)
    bool badEntry_ = false;
    Hit hoverKind_ = Hit::None;
    int64_t hoverArg_ = 0;
    wxString tip_;
    int scroll_ = 0;
    int thumbH_ = 0;
    bool dragThumb_ = false;
    int dragY0_ = 0, dragScroll0_ = 0;
};

// ==================================================================== BudgetView

BudgetView::BudgetView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    canvas_ = new BudgetCanvas(this, this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
}

int BudgetView::TodayMonth() const { return (ctx_.screenshotMode ? ctx_.today : tf::Date::today()).monthKey(); }

void BudgetView::SetMonth(int monthKey) {
    if (monthKey != month_) canvas_->ResetScroll();
    month_ = monthKey;
    Reload();
}

void BudgetView::Reload() {
    if (month_ == 0) month_ = TodayMonth();
    tf::BudgetEngine eng(*ctx_.ledger);
    firstMonth_ = eng.firstMonth();
    data_ = eng.month(month_);

    // quick-budget sources
    int prev = tf::monthKeyAdd(month_, -1);
    prevAssigned_.clear();
    avgSpent3_.clear();
    prevAssignedTotal_ = tf::Money();
    avgSpent3Total_ = tf::Money();
    if (firstMonth_ != 0 && prev >= firstMonth_) {
        auto pm = eng.month(prev);
        std::unordered_map<tf::Id, tf::Money> spent;
        int n = 0;
        for (int k = 1; k <= 3; ++k) {
            int key = tf::monthKeyAdd(month_, -k);
            if (key < firstMonth_) break;
            auto m = k == 1 ? pm : eng.month(key);
            ++n;
            for (auto& g : m.groups)
                for (auto& l : g.lines) spent[l.categoryId] += -l.activity;
        }
        for (auto& g : pm.groups)
            for (auto& l : g.lines) {
                prevAssigned_[l.categoryId] = l.assigned;
                prevAssignedTotal_ += l.assigned;
            }
        for (auto& [id, v] : spent) {
            tf::Money avg(std::max<int64_t>(0, (v.cents + n / 2) / std::max(1, n)));
            avg = tf::Money((avg.cents + 50) / 100 * 100);  // whole dollars
            avgSpent3_[id] = avg;
            avgSpent3Total_ += avg;
        }
    }
    // on-budget accounts at month end, for the cash check
    cash_.clear();
    tf::Date monthEnd = tf::Date(month_ * 100 + 1).lastOfMonth();
    for (auto& a : ctx_.ledger->accounts()) {
        if ((a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) || !a.onBudget) continue;
        if (!ctx_.ledger->children(a.id).empty()) continue;
        tf::Money bal = ctx_.ledger->balance(a.id, monthEnd, false);
        bool real = a.kind == tf::AccountKind::Bank || a.kind == tf::AccountKind::CreditCard || a.kind == tf::AccountKind::Cash;
        if (bal.isZero() && !real) continue;
        cash_.push_back({theme::u8(a.name), bal});
    }
    canvas_->Rebuild();
}

bool BudgetView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") return true;
    if (state == "edit") {
        // Fuel's budget is being raised from 200 to 225: shows the editor and the live preview.
        canvas_->BeginEditFirst();
        canvas_->TypeInEditor("225");
        return true;
    }
    long v;
    if (state.ToLong(&v) && v > 190001 && v < 300012) {
        SetMonth(static_cast<int>(v));
        return true;
    }
    return false;
}

void BudgetView::CommitAssigned(tf::Id categoryId, tf::Money amount) {
    tf::Money before = ctx_.ledger->budgetAssigned(categoryId, month_);
    if (before == amount) return;
    ctx_.run(tf::makeSetBudget(categoryId, month_, before, amount));
}

void BudgetView::CoverOverspending(tf::Id categoryId) {
    auto l = data_.line(categoryId);
    if (!l || l->available.cents >= 0) return;
    CommitAssigned(categoryId, l->assigned - l->available);
}

void BudgetView::SetMany(const std::string& label, const std::vector<std::pair<tf::Id, tf::Money>>& values) {
    std::vector<std::pair<tf::Id, tf::Money>> changes;
    for (auto& [id, v] : values)
        if (ctx_.ledger->budgetAssigned(id, month_) != v) changes.push_back({id, v});
    if (changes.empty()) {
        ctx_.setStatus("Nothing to change");
        return;
    }
    if (changes.size() == 1) {
        CommitAssigned(changes[0].first, changes[0].second);
        return;
    }
    int month = month_;
    ctx_.run(tf::makeSnapshot(label, [changes, month](tf::Ledger& l) {
        for (auto& [id, v] : changes) l.setBudgetAssigned(id, month, v);
    }));
    ctx_.setStatus(wxString::Format("%s: %d categories updated (Ctrl+Z to undo)", theme::u8(label), static_cast<int>(changes.size())));
}

void BudgetView::CoverAll() {
    std::vector<std::pair<tf::Id, tf::Money>> v;
    for (auto& g : data_.groups)
        for (auto& l : g.lines)
            if (l.available.cents < 0) v.push_back({l.categoryId, l.assigned - l.available});
    SetMany("Cover overspending", v);
}

void BudgetView::FillFromLastMonth() {
    std::vector<std::pair<tf::Id, tf::Money>> v;
    for (auto& g : data_.groups)
        for (auto& l : g.lines) {
            auto it = prevAssigned_.find(l.categoryId);
            v.push_back({l.categoryId, it == prevAssigned_.end() ? tf::Money() : it->second});
        }
    SetMany("Copy last month's budget", v);
}

void BudgetView::FillFromAverage() {
    std::vector<std::pair<tf::Id, tf::Money>> v;
    for (auto& g : data_.groups)
        for (auto& l : g.lines) {
            auto it = avgSpent3_.find(l.categoryId);
            v.push_back({l.categoryId, it == avgSpent3_.end() ? tf::Money() : it->second});
        }
    SetMany("Budget 3-month average", v);
}
