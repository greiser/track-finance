#include "views/AttachmentsView.h"

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <map>

#include "Attach.h"
#include "Export.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kMargin = 20;
constexpr int kRowH = 44;
constexpr int kHeadH = 34;
constexpr int kSideW = 290;
constexpr int kPad = 12;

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
constexpr wchar_t kAttachGlyph = 0xE723, kLinkGlyph = 0xE71B, kGlobeGlyph = 0xE774, kWarnGlyph = 0xE7BA, kSearchGlyph = 0xE721, kUp = 0xE70E,
                  kDown = 0xE70D;

wxString dotSep() { return wxString(L"  \x00B7  "); }

// columns of the table
enum Col { CThumb, CName, CType, CDate, CPayee, CAmount, CSize, CCount };
constexpr int CAccount = CPayee;  // the account is the payee cell's second line (sorting by it: payee)
const wxString kColNames[CCount] = {"", "Name", "Type", "Date", "Payee / account", "Amount", "Size"};

struct ColLayout {
    int x[CCount] = {}, w[CCount] = {};
    void layout(int width) {
        w[CThumb] = 52;
        w[CType] = 106;
        w[CDate] = 102;
        w[CAmount] = 104;
        w[CSize] = 86;
        int fixed = w[CThumb] + w[CType] + w[CDate] + w[CAmount] + w[CSize];
        int flex = std::max(300, width - fixed);
        w[CName] = flex * 57 / 100;
        w[CPayee] = flex - w[CName];
        int x0 = 0;
        for (int i = 0; i < CCount; ++i) {
            x[i] = x0;
            x0 += w[i];
        }
    }
};
}  // namespace

// ---------------------------------------------------------------- header band

class AttachBand : public wxWindow {
public:
    explicit AttachBand(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 96)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, 96));
        Bind(wxEVT_PAINT, &AttachBand::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }
    void Set(const tf::AttachmentStats& s, std::map<tf::AttachKind, int> byKind) {
        s_ = s;
        byKind_ = std::move(byKind);
        Refresh();
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        int x0 = kMargin + 2;
        dc.SetFont(theme::font(Font::Title));
        dc.SetTextForeground(c.text);
        dc.DrawText("Attachments", x0, 16);
        dc.SetFont(theme::fontOf(20, wxFONTWEIGHT_SEMIBOLD));
        wxString n = wxString::Format("%d", s_.attachments);
        dc.DrawText(n, x0, 46);
        int nx = x0 + dc.GetTextExtent(n).x + 6;
        dc.SetFont(theme::font(Font::Subtitle));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(wxString::Format("on %d transaction%s", s_.transactions, s_.transactions == 1 ? "" : "s"), nx, 58);

        struct Stat {
            wxString label, value, caption;
            wxColour colour;
        };
        std::vector<Stat> stats;
        int64_t saved = s_.attachedBytes - s_.storedBytes;
        stats.push_back({"Stored in this book", theme::u8(tf::formatSize(s_.storedBytes)),
                         wxString::Format("%d file%s", s_.files, s_.files == 1 ? "" : "s") +
                             (saved > 0 ? dotSep() + theme::u8(tf::formatSize(saved)) + " saved by storing copies once" : wxString(dotSep() + "one file to back up")),
                         c.text});
        stats.push_back({"Links", wxString::Format("%d", s_.links),
                         s_.broken ? wxString::Format("%d broken (file moved or renamed)", s_.broken) : wxString("all reachable"),
                         s_.broken ? c.negative : c.text});
        wxString kinds;
        for (auto& [k, cnt] : byKind_) {
            if (!kinds.empty()) kinds += dotSep();
            static const char* one[] = {"receipt", "invoice", "statement", "warranty", "tax document", "other"};
            static const char* many[] = {"receipts", "invoices", "statements", "warranties", "tax documents", "other"};
            int ki = static_cast<int>(k);
            kinds += wxString::Format("%d %s", cnt, cnt == 1 ? one[ki] : many[ki]);
        }
        stats.push_back({"By type", wxString::Format("%d", static_cast<int>(byKind_.size())) + (byKind_.size() == 1 ? " type" : " types"), kinds, c.text});
        int sx = std::max(x0 + 250, 300);
        const int statW[] = {280, 220, 380};
        int x = sx;
        auto sz = GetClientSize();
        for (size_t i = 0; i < stats.size(); ++i) {
            int w = statW[i];
            if (x + 120 > sz.x) break;
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(x - 20, 22, x - 20, 82);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(stats[i].label, x, 20);
            dc.SetFont(theme::fontAt(Font::NumericBold, 13));
            dc.SetTextForeground(stats[i].colour);
            dc.DrawText(stats[i].value, x, 39);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(stats[i].colour == c.negative ? c.negative : c.textMuted);
            theme::drawTextEllipsized(dc, stats[i].caption, x, 66, std::min(w - 28, sz.x - kMargin - x));
            x += w;
        }
    }
    tf::AttachmentStats s_;
    std::map<tf::AttachKind, int> byKind_;
};

// ---------------------------------------------------------------- table

class AttachTable : public wxScrolled<wxWindow> {
public:
    AttachTable(wxWindow* parent, AttachmentsView* view)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS | wxBORDER_NONE), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &AttachTable::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            lay_.layout(GetClientSize().x - 2);
            UpdateVirtual();
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            if (e.GetY() < kHeadH) {
                int col = ColAt(e.GetX());
                if (col > CThumb) view_->SortBy(col);
                return;
            }
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            if (e.GetY() >= kHeadH && RowAt(e.GetPosition()) >= 0) view_->OpenSelected();
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetPosition());
            if (r >= 0) Select(r);
            Menu(e.GetPosition());
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (view_->Ctx().screenshotMode) return;  // the real mouse must not change a screenshot
            int r = e.GetY() < kHeadH ? -1 : RowAt(e.GetPosition());
            SetCursor(wxCursor(e.GetY() < kHeadH && ColAt(e.GetX()) > CThumb ? wxCURSOR_HAND : wxCURSOR_ARROW));
            if (r != hover_) {
                hover_ = r;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            hover_ = -1;
            Refresh();
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(view_->Rows().size());
            int k = e.GetKeyCode();
            bool ctrl = e.GetModifiers() == wxMOD_CONTROL;
            switch (k) {
                case WXK_DOWN: if (sel_ + 1 < n) Select(sel_ + 1); return;
                case WXK_UP: if (sel_ > 0) Select(sel_ - 1); return;
                case WXK_HOME: if (n) Select(0); return;
                case WXK_END: if (n) Select(n - 1); return;
                case WXK_PAGEDOWN: if (n) Select(std::min(n - 1, sel_ + Visible())); return;
                case WXK_PAGEUP: if (n) Select(std::max(0, sel_ - Visible())); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                    if (ctrl) view_->GoToSelected();
                    else if (e.ShiftDown()) view_->OpenFileSelected();
                    else view_->OpenSelected();
                    return;
                case WXK_DELETE: view_->RemoveSelected(); return;
                case WXK_F2: view_->RenameSelected(); return;
                case WXK_WINDOWS_MENU: Menu(wxPoint(lay_.x[CName] + 40, kHeadH + (sel_ + 1 - GetViewStart().y) * kRowH)); return;
                default: break;
            }
            if (ctrl && k == 'S') { view_->SaveSelected(); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(view_->Rows().size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Attachments");
            auto& r = view_->Rows()[id - 1];
            return theme::u8(r.a.name) + ", " + tf::attachKindName(r.a.kind) + ", " + theme::date(r.date) + ", " + theme::u8(r.payee) + ", " +
                   theme::u8(r.accountName) + ", " + theme::moneySigned(r.amount) + (r.a.size ? ", " + theme::u8(tf::formatSize(r.a.size)) : wxString()) +
                   ", " + attachui::Where(r.a, r.broken);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1) {
                s |= wxACC_STATE_SYSTEM_SELECTABLE;
                if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            }
            return s;
        };
        acc->rect = [this](int id) { return wxRect(0, kHeadH + (id - 1 - GetViewStart().y) * kRowH, GetClientSize().x, kRowH); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->action = [this](int id) { if (id >= 1) Select(id - 1); };
        SetAccessible(acc);
    }
    void Reset(int sel) {
        sel_ = std::min(sel, static_cast<int>(view_->Rows().size()) - 1);
        if (sel_ < 0 && !view_->Rows().empty()) sel_ = 0;
        UpdateVirtual();
        Refresh();
    }
    int Sel() const { return sel_; }
    void Select(int r) {
        int n = static_cast<int>(view_->Rows().size());
        if (r < 0 || r >= n) return;
        sel_ = r;
        int first = GetViewStart().y, vis = Visible();
        if (r < first) Scroll(0, r);
        else if (r >= first + vis) Scroll(0, r - vis + 1);
        Refresh();
        view_->SelectionChanged();
    }

private:
    int Visible() const { return std::max(1, (GetClientSize().y - kHeadH) / kRowH); }
    void UpdateVirtual() { SetVirtualSize(-1, static_cast<int>(view_->Rows().size()) * kRowH + kHeadH + 40); }
    int RowAt(const wxPoint& p) const {
        if (p.y < kHeadH) return -1;
        int r = (p.y - kHeadH) / kRowH + GetViewStart().y;
        return r < static_cast<int>(view_->Rows().size()) ? r : -1;
    }
    int ColAt(int x) const {
        for (int i = 0; i < CCount; ++i)
            if (x >= lay_.x[i] && x < lay_.x[i] + lay_.w[i]) return i;
        return -1;
    }
    void Menu(const wxPoint& p) {
        auto* r = view_->Selected();
        if (!r) return;
        enum { kOpen = 1, kFile, kGo, kSave, kRename, kRemove };
        wxMenu m;
        m.Append(kOpen, L"Open the transaction's &attachments\x2026\tEnter");
        m.Append(kFile, r->a.isUrl() ? "Open in &browser\tShift+Enter" : "&Open the file\tShift+Enter");
        m.Append(kGo, "&Go to the transaction\tCtrl+Enter");
        m.AppendSeparator();
        m.Append(kSave, L"&Save as\x2026\tCtrl+S");
        m.Append(kRename, L"Re&name\x2026\tF2");
        m.Append(kRemove, "&Remove\tDel");
        switch (GetPopupMenuSelectionFromUser(m, p)) {
            case kOpen: view_->OpenSelected(); break;
            case kFile: view_->OpenFileSelected(); break;
            case kGo: view_->GoToSelected(); break;
            case kSave: view_->SaveSelected(); break;
            case kRename: view_->RenameSelected(); break;
            case kRemove: view_->RemoveSelected(); break;
            default: break;
        }
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
        auto& c = colors();
        auto sz = GetClientSize();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        const auto& rows = view_->Rows();
        int first = GetViewStart().y;
        dc.SetFont(theme::font(Font::Body));
        int th = dc.GetCharHeight();
        const wxColour hair = theme::blend(c.border, c.surface, 0.35);
        for (int i = first; i < static_cast<int>(rows.size()); ++i) {
            int y = kHeadH + (i - first) * kRowH;
            if (y > sz.y) break;
            auto& r = rows[i];
            bool sel = i == sel_;
            if (sel || i == hover_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(sel ? c.rowSelected : c.rowHover));
                dc.DrawRectangle(0, y, sz.x, kRowH);
                if (sel) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(0, y, 3, kRowH);
                }
            }
            dc.SetPen(wxPen(hair));
            dc.DrawLine(0, y + kRowH - 1, sz.x, y + kRowH - 1);
            int ty = y + (kRowH - th) / 2;
            // thumbnail
            wxRect tb(lay_.x[CThumb] + 14, y + 5, 30, kRowH - 10);
            wxImage t = attachui::Thumbnail(view_->Ctx(), r.a, wxSize(tb.width, tb.height));
            if (t.IsOk()) {
                int tx = tb.x + (tb.width - t.GetWidth()) / 2, tyy = tb.y + (tb.height - t.GetHeight()) / 2;
                dc.SetPen(wxPen(c.border));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRectangle(tx - 1, tyy - 1, t.GetWidth() + 2, t.GetHeight() + 2);
                dc.DrawBitmap(wxBitmap(t), tx, tyy);
            } else {
                attachui::DrawBadge(dc, tb, r.a);
            }
            // name, with a link / broken mark
            int nx = lay_.x[CName] + kPad;
            int nw = lay_.w[CName] - 2 * kPad;
            if (r.a.linked()) {
                drawGlyph(dc, r.broken ? kWarnGlyph : r.a.isUrl() ? kGlobeGlyph : kLinkGlyph, 8.5, r.broken ? c.negative : c.accent, nx + 6, y + kRowH / 2);
                nx += 18;
                nw -= 18;
            }
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(r.broken ? c.negative : c.text);
            wxString sub = attachui::TypeLabel(r.a) + (r.broken ? wxString(L" \x00B7 link broken") : tf::linkUnchecked(r.a) ? wxString(L" \x00B7 network location, not checked") : r.a.linked() && !r.a.isUrl() ? wxString(L" \x00B7 linked") : wxString());
            theme::drawTextEllipsized(dc, theme::u8(r.a.name), nx, y + 5, nw);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(r.broken ? c.negative : c.textMuted);
            theme::drawTextEllipsized(dc, sub, nx, y + 24, nw);
            // type chip
            {
                dc.SetFont(theme::font(Font::SmallBold));
                wxString k = tf::attachKindName(r.a.kind);
                auto ks = dc.GetTextExtent(k);
                wxColour kc = attachui::KindColour(r.a.kind);
                wxRect chip(lay_.x[CType] + kPad, y + (kRowH - ks.y - 4) / 2, ks.x + 16, ks.y + 4);
                theme::fillRoundRect(dc, chip, chip.height / 2, theme::blend(kc, c.surface, 0.86));
                dc.SetTextForeground(kc);
                dc.DrawText(k, chip.x + 8, chip.y + 2);
            }
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(theme::date(r.date), lay_.x[CDate] + kPad, ty);
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(r.payee), lay_.x[CPayee] + kPad, y + 5, lay_.w[CPayee] - 2 * kPad);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, theme::u8(r.accountName), lay_.x[CPayee] + kPad, y + 24, lay_.w[CPayee] - 2 * kPad);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(r.amount.cents < 0 ? c.text : c.positive);
            theme::drawTextRight(dc, theme::money(r.amount), lay_.x[CAmount] + lay_.w[CAmount] - kPad, ty);
            dc.SetTextForeground(c.textMuted);
            theme::drawTextRight(dc, r.a.size > 0 ? theme::u8(tf::formatSize(r.a.size)) : wxString(L"\x2014"), lay_.x[CSize] + lay_.w[CSize] - kPad, ty);
        }
        if (rows.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(view_->Ctx().ledger && tf::attachmentStats(*view_->Ctx().ledger).attachments == 0
                            ? "Nothing attached yet. Drop a receipt on a register row, or select a transaction and press Ctrl+Shift+A."
                            : "No attachments match the search.",
                        lay_.x[CName] + kPad, kHeadH + 16);
        }
        // header (drawn last: rows scroll under it)
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(0, 0, sz.x, kHeadH);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, kHeadH - 1, sz.x, kHeadH - 1);
        dc.SetFont(theme::font(Font::SmallBold));
        int hy = (kHeadH - dc.GetCharHeight()) / 2;
        for (int i = 0; i < CCount; ++i) {
            if (i == CThumb) continue;
            bool right = i == CAmount || i == CSize;
            bool sorted = view_->SortColumn() == i;
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(sorted ? c.text : c.textMuted);
            int tw = dc.GetTextExtent(kColNames[i]).x;
            int tx = right ? lay_.x[i] + lay_.w[i] - kPad - tw : lay_.x[i] + kPad;
            dc.DrawText(kColNames[i], tx, hy);
            if (sorted) drawGlyph(dc, view_->SortAscending() ? kUp : kDown, 6.5, c.textMuted, right ? tx - 9 : tx + tw + 9, kHeadH / 2);
        }
        if (HasFocus() && theme::focusRings()) {
            dc.SetPen(wxPen(c.accent));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRectangle(0, 0, sz.x, sz.y);
        }
    }
    AttachmentsView* view_;
    ColLayout lay_;
    int sel_ = -1, hover_ = -1;
};

// ---------------------------------------------------------------- side panel

class AttachSide : public wxPanel {
public:
    AttachSide(wxWindow* parent, AttachmentsView* view) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(kSideW, -1)), view_(view) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(kSideW, -1));
        Bind(wxEVT_PAINT, &AttachSide::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Place(); Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            if (thumbRect_.Contains(e.GetPosition())) view_->OpenSelected();
        });
        open_ = new FlatButton(this, L"View\x2026", ButtonStyle::Primary);
        open_->SetAccessibleName("View the transaction's attachments (Enter)");
        open_->onClick = [this] { view_->OpenSelected(); };
        file_ = new FlatButton(this, "Open file", ButtonStyle::Secondary);
        file_->SetAccessibleName("Open the file in its app (Shift+Enter)");
        file_->onClick = [this] { view_->OpenFileSelected(); };
        save_ = new FlatButton(this, L"Save as\x2026", ButtonStyle::Secondary);
        save_->SetAccessibleName("Save a copy as (Ctrl+S)");
        save_->onClick = [this] { view_->SaveSelected(); };
        go_ = new FlatButton(this, "Go to transaction", ButtonStyle::Ghost);
        go_->SetAccessibleName("Go to the transaction in its register (Ctrl+Enter)");
        go_->onClick = [this] { view_->GoToSelected(); };
        remove_ = new FlatButton(this, "Remove", ButtonStyle::Danger);
        remove_->SetAccessibleName("Remove the attachment (Delete); Ctrl+Z restores it");
        remove_->onClick = [this] { view_->RemoveSelected(); };
    }
    void Update() {
        auto* r = view_->Selected();
        for (auto* b : {open_, file_, save_, go_, remove_}) b->Show(r != nullptr);
        if (r) {
            file_->SetLabelText(r->a.isUrl() ? "Open in browser" : "Open file");
            save_->SetEnabledLook(!r->a.isUrl());
        }
        Place();
        Refresh();
    }

private:
    void Place() {
        auto sz = GetClientSize();
        int bw = (sz.x - 2 * 18 - 8) / 2;
        int y = sz.y - 18 - 32;
        remove_->SetSize(18 + bw + 8, y, bw, 32);
        go_->SetSize(18, y, bw, 32);
        y -= 40;
        file_->SetSize(18, y, bw, 32);
        save_->SetSize(18 + bw + 8, y, bw, 32);
        y -= 40;
        open_->SetSize(18, y, sz.x - 36, 32);
        buttonsTop_ = y;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
        auto& c = colors();
        auto sz = GetClientSize();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius + 2, c.surface, c.border);
        auto* r = view_->Selected();
        if (!r) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("Select an attachment to preview it.", 18, 20);
            return;
        }
        int y = 18;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("PREVIEW", 18, y);
        y += 24;
        int boxH = std::max(120, buttonsTop_ - y - 150);
        wxRect box(18, y, sz.x - 36, boxH);
        theme::fillRoundRect(dc, box, theme::kRadius, theme::blend(c.appBg, c.border, 0.45));
        wxImage t = attachui::Thumbnail(view_->Ctx(), r->a, wxSize(box.width - 24, box.height - 24));
        if (t.IsOk()) {
            int tx = box.x + (box.width - t.GetWidth()) / 2, ty = box.y + (box.height - t.GetHeight()) / 2;
            dc.SetPen(wxPen(c.borderStrong));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRectangle(tx - 1, ty - 1, t.GetWidth() + 2, t.GetHeight() + 2);
            dc.DrawBitmap(wxBitmap(t), tx, ty);
            thumbRect_ = wxRect(tx, ty, t.GetWidth(), t.GetHeight());
        } else {
            attachui::DrawBadge(dc, wxRect(box.x + box.width / 2 - 40, box.y + box.height / 2 - 50, 80, 100), r->a);
            thumbRect_ = box;
        }
        y = box.GetBottom() + 14;
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(r->broken ? c.negative : c.text);
        theme::drawTextEllipsized(dc, theme::u8(r->a.name), 18, y, sz.x - 36);
        y += 22;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString l1 = attachui::TypeLabel(r->a) + (r->a.size ? dotSep() + theme::u8(tf::formatSize(r->a.size)) : wxString()) + dotSep() +
                      tf::attachKindName(r->a.kind);
        theme::drawTextEllipsized(dc, l1, 18, y, sz.x - 36);
        y += 18;
        dc.SetTextForeground(r->broken ? c.negative : c.textMuted);
        wxString where = r->a.linked() ? (r->broken ? "Missing: " : "Linked: ") + theme::u8(r->a.link) : wxString("Kept in this book");
        theme::drawTextEllipsized(dc, where, 18, y, sz.x - 36);
        y += 26;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(18, y, sz.x - 18, y);
        y += 10;
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        theme::drawTextEllipsized(dc, theme::u8(r->payee), 18, y, sz.x - 36 - 90);
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(r->amount.cents < 0 ? c.text : c.positive);
        theme::drawTextRight(dc, theme::moneySigned(r->amount), sz.x - 18, y);
        y += 20;
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        theme::drawTextEllipsized(dc, theme::date(r->date) + dotSep() + theme::u8(r->accountName) + (r->memo.empty() ? wxString() : dotSep() + theme::u8(r->memo)), 18,
                                  y, sz.x - 36);
    }
    AttachmentsView* view_;
    FlatButton *open_, *file_, *save_, *go_, *remove_;
    wxRect thumbRect_;
    int buttonsTop_ = 400;
};

// ---------------------------------------------------------------- view

AttachmentsView::AttachmentsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto& c = colors();
    auto* s = new wxBoxSizer(wxVERTICAL);
    band_ = new AttachBand(this);
    s->Add(band_, 0, wxEXPAND);

    auto* bar = new wxPanel(this);
    bar->SetBackgroundColour(c.appBg);
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    auto* box = new wxPanel(bar, wxID_ANY, wxDefaultPosition, wxSize(300, 34));
    box->SetBackgroundStyle(wxBG_STYLE_PAINT);
    box->SetMinSize(wxSize(300, 34));
    search_ = new wxTextCtrl(box, wxID_ANY, "", wxPoint(32, 8), wxSize(250, -1), wxBORDER_NONE);
    search_->SetHint("Search name, payee, account, amount");
    search_->SetName("Search attachments");
    search_->SetFont(theme::font(Font::Body));
    search_->SetBackgroundColour(c.surface);
    box->Bind(wxEVT_PAINT, [box, this](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(box);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = box->GetClientSize();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius, c.surface, FindFocus() == search_ ? c.accent : c.borderStrong);
        drawGlyph(dc, kSearchGlyph, 9.5, c.textMuted, 17, sz.y / 2);
    });
    box->Bind(wxEVT_SIZE, [box, this](wxSizeEvent& e) {
        auto sz = box->GetClientSize();
        int h = search_->GetBestSize().y;
        search_->SetSize(32, (sz.y - h) / 2, sz.x - 44, h);
        e.Skip();
    });
    search_->Bind(wxEVT_SET_FOCUS, [box](wxFocusEvent& e) { box->Refresh(); e.Skip(); });
    search_->Bind(wxEVT_KILL_FOCUS, [box](wxFocusEvent& e) { box->Refresh(); e.Skip(); });
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { Refilter(); e.Skip(); });
    search_->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE && !search_->IsEmpty()) search_->Clear();
        else if (e.GetKeyCode() == WXK_DOWN || e.GetKeyCode() == WXK_RETURN) table_->SetFocus();
        else e.Skip();
    });
    std::vector<wxString> kinds{"All"};
    for (int i = 0; i < tf::kAttachKindCount; ++i) kinds.push_back(tf::attachKindName(static_cast<tf::AttachKind>(i)));
    kind_ = new SegmentedControl(bar, kinds);
    kind_->onChange = [this](int) { Refilter(); };
    missing_ = new FlatButton(bar, L"Transactions without a receipt \x2192", ButtonStyle::Ghost);
    missing_->SetAccessibleName("Find transactions without an attachment");
    missing_->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Find, tf::kNoId, "not_attached"}); };
    bs->Add(box, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, kMargin);
    bs->Add(kind_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
    bs->AddStretchSpacer(1);
    bs->Add(missing_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, kMargin - 8);
    bar->SetSizer(bs);
    bar->SetMinSize(wxSize(-1, 46));
    s->Add(bar, 0, wxEXPAND | wxBOTTOM, 6);

    auto* body = new wxBoxSizer(wxHORIZONTAL);
    // the table sits in a rounded card
    auto* card = new wxPanel(this);
    card->SetBackgroundStyle(wxBG_STYLE_PAINT);
    card->Bind(wxEVT_PAINT, [card](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(card);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = card->GetClientSize();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius + 2, c.surface, c.border);
    });
    auto* cs = new wxBoxSizer(wxVERTICAL);
    table_ = new AttachTable(card, this);
    cs->Add(table_, 1, wxEXPAND | wxALL, 1);
    card->SetSizer(cs);
    body->Add(card, 1, wxEXPAND | wxLEFT, kMargin);
    side_ = new AttachSide(this, this);
    body->Add(side_, 0, wxEXPAND | wxLEFT | wxRIGHT, kMargin);
    s->Add(body, 1, wxEXPAND | wxBOTTOM, kMargin);
    SetSizer(s);
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'F' && e.GetModifiers() == wxMOD_CONTROL) {
            search_->SetFocus();
            search_->SelectAll();
            return;
        }
        e.Skip();
    });
}

void AttachmentsView::Reload() {
    tf::Id keep = Selected() ? Selected()->a.id : tf::kNoId;
    all_ = tf::listAllAttachments(*ctx_.ledger);
    auto st = tf::attachmentStats(*ctx_.ledger);
    std::map<tf::AttachKind, int> byKind;
    for (auto& r : all_) byKind[r.a.kind]++;
    band_->Set(st, byKind);
    Refilter();
    if (keep != tf::kNoId)
        for (size_t i = 0; i < shown_.size(); ++i)
            if (shown_[i].a.id == keep) table_->Reset(static_cast<int>(i));
    side_->Update();
}

void AttachmentsView::Refilter() {
    tf::Id keep = Selected() ? Selected()->a.id : tf::kNoId;
    wxString q = search_->GetValue().Lower().Strip(wxString::both);
    int k = kind_->Selection() - 1;
    shown_.clear();
    for (auto& r : all_) {
        if (k >= 0 && static_cast<int>(r.a.kind) != k) continue;
        if (!q.empty()) {
            wxString hay = (theme::u8(r.a.name) + " " + theme::u8(r.a.origName) + " " + theme::u8(r.payee) + " " + theme::u8(r.accountName) + " " +
                            theme::u8(r.memo) + " " + theme::money(r.amount.abs()) + " " + theme::date(r.date) + " " + tf::attachKindName(r.a.kind) + " " +
                            theme::u8(r.a.link))
                               .Lower();
            bool all = true;
            for (auto& w : wxSplit(q, ' '))
                if (!w.empty() && !hay.Contains(w)) all = false;
            if (!all) continue;
        }
        shown_.push_back(r);
    }
    ApplySort();
    int sel = 0;
    for (size_t i = 0; i < shown_.size(); ++i)
        if (shown_[i].a.id == keep) sel = static_cast<int>(i);
    table_->Reset(sel);
    side_->Update();
}

void AttachmentsView::ApplySort() {
    auto key = [this](const tf::AttachmentListRow& a, const tf::AttachmentListRow& b) -> int {
        auto cmpS = [](const std::string& x, const std::string& y) {
            wxString a1 = theme::u8(x).Lower(), b1 = theme::u8(y).Lower();
            return a1 < b1 ? -1 : a1 > b1 ? 1 : 0;
        };
        switch (sortCol_) {
            case CName: return cmpS(a.a.name, b.a.name);
            case CType: return static_cast<int>(a.a.kind) - static_cast<int>(b.a.kind);
            case CPayee: return cmpS(a.payee, b.payee);
            case CAmount: return a.amount.cents < b.amount.cents ? -1 : a.amount.cents > b.amount.cents ? 1 : 0;
            case CSize: return a.a.size < b.a.size ? -1 : a.a.size > b.a.size ? 1 : 0;
            default: return a.date.ymd < b.date.ymd ? -1 : a.date.ymd > b.date.ymd ? 1 : 0;
        }
    };
    std::stable_sort(shown_.begin(), shown_.end(), [&](const tf::AttachmentListRow& a, const tf::AttachmentListRow& b) {
        int k = key(a, b);
        if (k == 0) {
            if (a.date != b.date) return a.date > b.date;
            if (a.a.txnId != b.a.txnId) return a.a.txnId > b.a.txnId;
            return a.a.position < b.a.position;
        }
        return sortAsc_ ? k < 0 : k > 0;
    });
}

void AttachmentsView::SortBy(int col) {
    if (sortCol_ == col) sortAsc_ = !sortAsc_;
    else {
        sortCol_ = col;
        sortAsc_ = !(col == CDate || col == CSize || col == CAmount);
    }
    tf::Id keep = Selected() ? Selected()->a.id : tf::kNoId;
    ApplySort();
    int sel = 0;
    for (size_t i = 0; i < shown_.size(); ++i)
        if (shown_[i].a.id == keep) sel = static_cast<int>(i);
    table_->Reset(sel);
    side_->Update();
}

void AttachmentsView::SelectionChanged() { side_->Update(); }

const tf::AttachmentListRow* AttachmentsView::Selected() const {
    int i = table_ ? table_->Sel() : -1;
    return i >= 0 && i < static_cast<int>(shown_.size()) ? &shown_[i] : nullptr;
}

tf::Id AttachmentsView::SelectedTransaction() const { return Selected() ? Selected()->a.txnId : tf::kNoId; }

void AttachmentsView::OpenSelected() {
    if (auto* r = Selected()) {
        auto a = r->a;
        attachui::ShowViewer(this, ctx_, a.txnId, a.id);
    }
}

void AttachmentsView::OpenFileSelected() {
    if (auto* r = Selected()) attachui::Open(this, ctx_, r->a);
}

void AttachmentsView::GoToSelected() {
    if (auto* r = Selected()) {
        NavRequest q{ViewId::Register, r->accountId};
        q.txnId = r->a.txnId;
        ctx_.navigate(q);
    }
}

void AttachmentsView::RemoveSelected() {
    if (auto* r = Selected()) {
        auto a = r->a;
        attachui::Remove(ctx_, a);
    }
}

void AttachmentsView::RenameSelected() {
    if (auto* r = Selected()) {
        auto a = r->a;
        attachui::Rename(this, ctx_, a);
    }
}

void AttachmentsView::SaveSelected() {
    if (auto* r = Selected()) {
        auto a = r->a;
        attachui::SaveAs(this, ctx_, a);
    }
}

bool AttachmentsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default") {
        table_->SetFocus();
        if (!shown_.empty()) table_->Select(0);
        return true;
    }
    return false;
}

bool AttachmentsView::BuildExportDoc(tf::TableDoc& out) const {
    out = tf::TableDoc{};
    out.book = tf::bookDisplayName(*ctx_.ledger);
    out.title = "Attachments";
    out.fileStem = "Attachments";
    out.subtitle = std::to_string(shown_.size()) + " attachments";
    auto col = [&](const char* t, bool num = false, bool wide = false) {
        tf::DocColumn c;
        c.title = t;
        c.numeric = num;
        c.align = num ? tf::DocAlign::Right : tf::DocAlign::Left;
        c.wide = wide;
        out.columns.push_back(c);
    };
    col("Name", false, true);
    col("Type");
    col("Date");
    col("Payee", false, true);
    col("Account");
    col("Amount", true);
    col("Size", true);
    col("Kept");
    for (auto& r : shown_) {
        tf::DocRow row;
        auto cell = [&](const std::string& t, const std::string& raw = {}) { row.cells.push_back(tf::DocCell{t, raw, 0}); };
        cell(r.a.name);
        cell(tf::attachKindName(r.a.kind));
        cell(r.date.us(), r.date.iso());
        cell(r.payee);
        cell(r.accountName);
        cell(r.amount.format(), r.amount.toPlain());
        cell(r.a.size ? tf::formatSize(r.a.size) : "", std::to_string(r.a.size));
        cell(r.a.linked() ? (r.broken ? "link broken: " + r.a.link : "linked: " + r.a.link) : "in this book");
        out.rows.push_back(std::move(row));
    }
    return true;
}
