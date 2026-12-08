#include "views/CsvMapPanel.h"

#include <wx/checkbox.h>
#include <wx/msgdlg.h>
#include <wx/dcbuffer.h>
#include <wx/listbox.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "Forms.h"
#include "Invest.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;
namespace csv = tf::csv;
using csv::Role;

namespace {
constexpr int kRowH = 28;
constexpr int kHeadH = 72;
constexpr int kFootH = 60;
constexpr int kMargin = 24;
constexpr int kCellPad = 10;

const wxString kArrow = wxString(L"\x2192");
const wxString kMinus = wxString(L"\x2212");
const wxString kDot = wxString(L"  \x00B7  ");
const wxString kCheck = wxString(L"\x2713");

wxString amountText(tf::Money m, bool plus = false) {
    wxString s = theme::money(m.abs());
    if (m.cents < 0) return kMinus + s;
    if (plus && m.cents > 0) return "+" + s;
    return s;
}

const wxFont& capsFont() {
    static wxFont f = [] {
        wxFont x = theme::font(Font::SmallBold);
        x.SetPointSize(8);
        return x;
    }();
    return f;
}

// A role as the column picker shows it.
wxString roleItem(Role r) {
    switch (r) {
        case Role::Ignore: return "Ignore";
        case Role::Date: return "Date";
        case Role::Payee: return "Payee";
        case Role::Amount: return "Amount";
        case Role::Debit: return "Debit (out)";
        case Role::Credit: return "Credit (in)";
        case Role::Memo: return "Memo";
        case Role::Category: return "Category";
        case Role::CheckNum: return "Check #";
        case Role::Balance: return "Balance (check)";
        case Role::DrCr: return "CR / DR";
        case Role::Action: return "Action";
        case Role::Symbol: return "Symbol";
        case Role::Security: return "Security name";
        case Role::Quantity: return "Shares";
        case Role::Price: return "Price";
        case Role::Commission: return "Commission";
        case Role::Fees: return "Fees";
    }
    return "?";
}
// The hint beside a role in the picker's menu.
wxString roleHint(Role r, bool investment) {
    if (r == Role::Amount) return investment ? wxString(L"cash in +, out \x2212") : wxString("one column, signed");
    if (r == Role::Action) return "buy, sell, dividend, ...";
    if (r == Role::Quantity) return "quantity";
    if (r == Role::Security) return "description";
    return {};
}

bool isMoneyRole(Role r) {
    return r == Role::Amount || r == Role::Debit || r == Role::Credit || r == Role::Balance || r == Role::Price || r == Role::Commission ||
           r == Role::Fees || r == Role::Quantity;
}

// What a brokerage row imports as: "Buy 10 AAPL", "Dividend VTI 29.40", "Transfer in 10,000.00".
wxString importsAs(const tf::csv::Row& r) {
    if (!r.inv) return {};
    wxString sym = theme::u8(r.symbol.empty() ? r.security : r.symbol);
    wxString shares = theme::u8(tf::formatQty(r.qty));
    wxString amt = theme::money(r.value);
    switch (*r.inv) {
        case tf::InvAction::Buy: return "Buy " + shares + " " + sym;
        case tf::InvAction::Sell: return "Sell " + shares + " " + sym;
        case tf::InvAction::Reinvest: return "Reinvest " + amt + " in " + sym;
        case tf::InvAction::Dividend:
            if (r.pairedWith >= 0) return wxString(L"\x2192 reinvested");
            return (r.incomeKind == "CGLONG" || r.incomeKind == "CGSHORT" ? "Capital gain " : "Dividend ") + sym + " " + amt;
        case tf::InvAction::Interest: return "Interest " + amt;
        case tf::InvAction::Fee: return "Fee " + amt;
        case tf::InvAction::TransferIn: return "Transfer in " + amt;
        case tf::InvAction::TransferOut: return "Transfer out " + amt;
        case tf::InvAction::AddShares: return "Shares in " + shares + " " + sym;
        case tf::InvAction::RemoveShares: return "Shares out " + shares + " " + sym;
        case tf::InvAction::Split: break;
    }
    return {};
}

wxString oneLine(const std::string& s) {
    wxString w = theme::u8(s);
    w.Replace("\r", " ");
    w.Replace("\n", " ");
    return w;
}
}  // namespace

// ---------------------------------------------------------------- card host

// White rounded card on the page background; content goes in its sizer with an inset.
class CsvCard : public wxPanel {
public:
    explicit CsvCard(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(c.appBg));
            dc.Clear();
            theme::fillRoundRect(dc, GetClientRect(), 8, c.surface, c.border);
        });
    }
};

// ---------------------------------------------------------------- role picker

// A column's role: a compact drop-down that reads as a tag (accent when the column imports,
// grey when ignored). Same keys as PickerBox: Up/Down/Left/Right change, Space/F4/Alt+Down open,
// a letter jumps (D = Date, P = Payee, A = Amount, I = Ignore, ...).
class CsvRolePicker : public wxWindow {
public:
    CsvRolePicker(wxWindow* parent, CsvMapPanel* panel, int column, const wxString& header)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(120, 30), wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          panel_(panel), col_(column), header_(header) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetCursor(wxCursor(wxCURSOR_HAND));
        SetName(wxString::Format("column%d", column + 1));
        Bind(wxEVT_PAINT, &CsvRolePicker::OnPaint, this);
        Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { SetFocus(); OpenMenu(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            int n = static_cast<int>(Choices().size());
            int sel = Index();
            if ((k == WXK_DOWN && e.AltDown()) || k == WXK_F4 || k == WXK_SPACE) { OpenMenu(); return; }
            if (k == WXK_DOWN) { Set((sel + 1) % n); return; }
            if (k == WXK_UP) { Set((sel + n - 1) % n); return; }
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            e.Skip();
        });
        Bind(wxEVT_CHAR, [this](wxKeyEvent& e) {
            wxChar ch = e.GetUnicodeKey();
            if (ch == WXK_NONE || ch < 32 || e.ControlDown() || e.AltDown()) { e.Skip(); return; }
            wxString t = wxString(ch).Lower();
            int n = static_cast<int>(Choices().size());
            int sel = Index();
            for (int k = 1; k <= n; ++k) {
                int i = (sel + k) % n;
                if (roleItem(Choices()[i]).Lower().StartsWith(t)) { Set(i); return; }
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) {
            wxString plain = wxString::Format("Column %d", col_ + 1);
            return header_ == plain ? plain + " imports as" : wxString::Format("Column %d (%s) imports as", col_ + 1, header_);
        };
        acc->role = [](int) { return wxROLE_SYSTEM_COMBOBOX; };
        acc->value = [this](int) { return roleItem(Current()); };
        acc->action = [this](int) { SetFocus(); OpenMenu(); };
        acc->actionName = [](int) { return wxString("Open"); };
        SetAccessible(acc);
    }
    Role Current() const {
        auto& r = panel_->Mapping().roles;
        return col_ < static_cast<int>(r.size()) ? r[col_] : Role::Ignore;
    }

private:
    // the roles of the mapping's kind (a bank's, or a brokerage's), and the current one's place
    const std::vector<Role>& Choices() const { return tf::csv::rolesFor(panel_->Mapping().investment); }
    int Index() const {
        auto& c = Choices();
        auto at = std::find(c.begin(), c.end(), Current());
        return at == c.end() ? 0 : static_cast<int>(at - c.begin());
    }
    void Set(int i) { panel_->SetRole(col_, Choices()[static_cast<size_t>(i)]); }
    void OpenMenu() {
        wxMenu m;
        auto& items = Choices();
        const bool inv = panel_->Mapping().investment;
        for (size_t i = 0; i < items.size(); ++i) {
            wxString hint = roleHint(items[i], inv);
            auto* it = m.AppendCheckItem(static_cast<int>(i) + 1, roleItem(items[i]) + (hint.empty() ? wxString() : "\t" + hint));
            if (static_cast<int>(i) == Index()) it->Check(true);
            if (i == 0) m.AppendSeparator();
        }
        int id = GetPopupMenuSelectionFromUser(m, wxPoint(0, GetClientSize().y + 2));
        if (id != wxID_NONE && id >= 1) Set(id - 1);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        wxRect r = GetClientRect();
        Role role = Current();
        bool on = role != Role::Ignore;
        bool focused = HasFocus() && theme::focusRings();
        wxColour fill = on ? (hover_ ? theme::blend(c.accentSoft, c.accent, 0.12) : c.accentSoft) : (hover_ ? c.border : c.surfaceAlt);
        wxColour stroke = focused ? c.accent : on ? theme::blend(c.accentSoft, c.accent, 0.35) : c.border;
        theme::fillRoundRect(dc, r, theme::kRadius, fill, stroke);
        if (focused) {
            wxRect in = r;
            in.Deflate(1);
            theme::fillRoundRect(dc, in, theme::kRadius - 1, fill, stroke);
        }
        const wxFont& f = theme::font(on ? Font::BodyBold : Font::Body);
        dc.SetFont(f);
        dc.SetTextForeground(on ? c.accent : c.textMuted);
        int th = dc.GetTextExtent("Ag").y;
        theme::drawTextEllipsized(dc, roleItem(role), 10, (r.height - th) / 2, r.width - 32);
        dc.SetPen(wxPen(on ? c.accent : c.textMuted, 1));
        int chx = r.width - 18, chy = r.height / 2;
        wxPoint chev[3] = {{chx, chy - 2}, {chx + 4, chy + 2}, {chx + 8, chy - 2}};
        dc.DrawLines(3, chev);
    }
    CsvMapPanel* panel_;
    int col_;
    wxString header_;
    bool hover_ = false;
};

// ---------------------------------------------------------------- role header

class CsvRoleHeader : public wxPanel {
public:
    CsvRoleHeader(wxWindow* parent, CsvMapPanel* panel) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kHeadH), wxTAB_TRAVERSAL), panel_(panel) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(colors().surface);
        SetMinSize(wxSize(-1, kHeadH));
        Bind(wxEVT_PAINT, &CsvRoleHeader::OnPaint, this);
    }
    void Rebuild(const std::vector<std::string>& headers) {
        for (auto* p : pickers_) p->Destroy();
        pickers_.clear();
        headers_ = headers;
        for (int i = 0; i < static_cast<int>(headers.size()); ++i) pickers_.push_back(new CsvRolePicker(this, panel_, i, oneLine(headers[i])));
        Place();
    }
    void Place() {
        auto& cols = panel_->Columns();
        for (int i = 0; i < static_cast<int>(pickers_.size()) && i < static_cast<int>(cols.x.size()); ++i) {
            pickers_[i]->SetSize(cols.x[i] + 4, 34, std::max(40, cols.w[i] - 8), 30);
            pickers_[i]->Refresh();
        }
        Refresh();
    }
    wxWindow* First() { return pickers_.empty() ? nullptr : pickers_.front(); }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto& cols = panel_->Columns();
        auto& roles = panel_->Mapping().roles;
        dc.SetFont(capsFont());
        int th = dc.GetTextExtent("A").y;
        // line numbers / "imports as"
        dc.SetTextForeground(c.textFaint);
        dc.DrawText("LINE", 16, 14);
        for (int i = 0; i < static_cast<int>(headers_.size()) && i < static_cast<int>(cols.x.size()); ++i) {
            bool on = i < static_cast<int>(roles.size()) && roles[i] != Role::Ignore;
            wxString h = theme::upper(oneLine(headers_[i]));
            dc.SetFont(capsFont());
            dc.SetTextForeground(on ? c.text : c.textMuted);
            theme::drawTextEllipsized(dc, h, cols.x[i] + 6, 14, cols.w[i] - 12);
        }
        if (cols.resultW > 0) {
            dc.SetTextForeground(c.text);
            theme::drawTextRight(dc, "IMPORTS AS", cols.resultX + cols.resultW - kCellPad, 14);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString why = panel_->Mapping().investment ? wxString("what each row becomes")
                           : panel_->Mapping().flipSign   ? wxString("signs flipped")
                                                          : wxString("money in +, out " + kMinus);
            int ww = dc.GetTextExtent(why).x;
            dc.DrawText(why, cols.resultX + cols.resultW - kCellPad - ww, 14 + th + 10);
        }
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, kHeadH - 1, GetClientSize().x, kHeadH - 1);
    }
    CsvMapPanel* panel_;
    std::vector<std::string> headers_;
    std::vector<CsvRolePicker*> pickers_;
};

// ---------------------------------------------------------------- rows

class CsvRows : public wxScrolled<wxWindow> {
public:
    CsvRows(wxWindow* parent, CsvMapPanel* panel) : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxWANTS_CHARS), panel_(panel) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &CsvRows::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { OnMotion(e); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { if (hover_ != -1) { hover_ = -1; Refresh(); } });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if (k == WXK_TAB) { HandleAsNavigationKey(e); return; }
            int x, y;
            GetViewStart(&x, &y);
            if (k == WXK_DOWN) { Scroll(0, y + 1); return; }
            if (k == WXK_UP) { Scroll(0, std::max(0, y - 1)); return; }
            if (k == WXK_PAGEDOWN) { Scroll(0, y + GetClientSize().y / kRowH - 1); return; }
            if (k == WXK_PAGEUP) { Scroll(0, std::max(0, y - GetClientSize().y / kRowH + 1)); return; }
            if (k == WXK_HOME) { Scroll(0, 0); return; }
            if (k == WXK_END) { Scroll(0, static_cast<int>(lines_.size())); return; }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int id) {
            if (id == 0) return wxString("Preview of the rows as they will import");
            return LineText(id - 1);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->count = [this] { return static_cast<int>(lines_.size()); };
        acc->rect = [this](int id) { return wxRect(CalcScrolledPosition(wxPoint(0, (id - 1) * kRowH)), wxSize(GetClientSize().x, kRowH)); };
        SetAccessible(acc);
    }
    bool AcceptsFocusFromKeyboard() const override { return true; }
    void Update() {
        auto& p = panel_->Parsed();
        lines_.clear();
        for (int i = 0; i < static_cast<int>(p.skippedLeading.size()); ++i) lines_.push_back({0, i});
        if (p.headerLine) lines_.push_back({3, 0});
        for (int i = 0; i < static_cast<int>(p.rows.size()); ++i) lines_.push_back({1, i});
        for (int i = 0; i < static_cast<int>(p.skippedTrailing.size()); ++i) lines_.push_back({2, i});
        SetVirtualSize(-1, static_cast<int>(lines_.size()) * kRowH + 8);
        Refresh();
    }

private:
    struct Line {
        int kind;  // 0 skipped before, 1 row, 2 skipped after, 3 the header row
        int index;
    };
    const tf::csv::Record& Skipped(const Line& l) const {
        auto& p = panel_->Parsed();
        if (l.kind == 3) {
            header_.line = p.headerLine;
            header_.fields = p.headers;
            return header_;
        }
        return l.kind == 0 ? p.skippedLeading[l.index] : p.skippedTrailing[l.index];
    }
    mutable tf::csv::Record header_;
    wxString LineText(int i) const {
        if (i < 0 || i >= static_cast<int>(lines_.size())) return {};
        auto& l = lines_[i];
        auto& p = panel_->Parsed();
        if (l.kind != 1) {
            wxString s = wxString::Format(l.kind == 3 ? "Line %d, column names: " : "Line %d, skipped: ", Skipped(l).line);
            for (auto& f : Skipped(l).fields) s += oneLine(f) + " ";
            return s.Strip(wxString::trailing);
        }
        auto& r = p.rows[l.index];
        wxString s = wxString::Format("Line %d: ", r.line);
        if (!r.ok()) {
            s += "not imported, ";
            for (auto& e : r.errors) s += (e.column >= 0 && e.column < static_cast<int>(p.headers.size()) ? oneLine(p.headers[e.column]) + ": " : wxString()) + theme::u8(e.message) + "; ";
            return s;
        }
        if (r.inv) {
            s += theme::date(r.date) + ", " + oneLine(r.action) + ": " + importsAs(r) + ", cash " + amountText(r.amount);
            if (!r.note.empty()) s += ", " + theme::u8(r.note);
            return s;
        }
        s += theme::date(r.date) + ", " + oneLine(r.payee) + ", " + amountText(r.amount);
        if (!r.memo.empty()) s += ", memo " + oneLine(r.memo);
        if (!r.category.empty()) s += ", category " + oneLine(r.category);
        if (!r.num.empty()) s += ", check " + oneLine(r.num);
        if (r.balanceChecked) s += r.balanceOk ? ", balance agrees" : ", balance disagrees";
        return s;
    }
    void OnMotion(wxMouseEvent& e) {
        wxPoint p = CalcUnscrolledPosition(e.GetPosition());
        int row = p.y / kRowH;
        if (row >= static_cast<int>(lines_.size())) row = -1;
        if (row != hover_) { hover_ = row; Refresh(); }
        // tooltip: the reason a cell is in red
        wxString tip;
        if (row >= 0 && lines_[row].kind == 1) {
            auto& pr = panel_->Parsed();
            auto& r = pr.rows[lines_[row].index];
            auto& cols = panel_->Columns();
            for (auto& er : r.errors) {
                if (er.column < 0) { tip = theme::u8(er.message); break; }
                if (er.column < static_cast<int>(cols.x.size()) && p.x >= cols.x[er.column] && p.x < cols.x[er.column] + cols.w[er.column]) {
                    tip = theme::u8(er.message);
                    break;
                }
            }
            if (tip.empty() && !r.note.empty()) {
                tip = theme::u8(r.note);
                tip = tip.Left(1).Upper() + tip.Mid(1);
            }
        }
        if (tip != tip_) {
            tip_ = tip;
            if (tip.empty()) UnsetToolTip();
            else SetToolTip(tip);
        }
    }

    struct Cell {
        wxString text, pre;  // pre: raw value shown faint before an arrow ("30.09.2026 -> ")
        wxColour col;
        bool right = false, bold = false;
    };
    Cell Display(const tf::csv::Row& r, int c, Role role) const {
        auto& colz = colors();
        auto& m = panel_->Mapping();
        Cell out;
        std::string raw = c < static_cast<int>(r.raw.size()) ? r.raw[c] : "";
        wxString rawW = oneLine(raw).Strip(wxString::both);
        out.text = rawW;
        out.col = colz.text;
        if (r.cellError(c)) {
            out.col = colz.negative;
            if (rawW.empty()) out.text = "(empty)";
            out.right = isMoneyRole(role);
            return out;
        }
        switch (role) {
            case Role::Ignore: out.col = colz.textFaint; break;
            case Role::Date:
                if (r.date.valid()) {
                    out.text = theme::date(r.date);
                    if (rawW != out.text) out.pre = rawW + "  " + kArrow + "  ";
                }
                break;
            case Role::Action:
                // the file's words, then what they mean
                if (r.inv) {
                    out.text = tf::invActionName(*r.inv);
                    out.pre = rawW + "  " + kArrow + "  ";
                    out.bold = true;
                }
                break;
            case Role::Quantity:
            case Role::Price:
            case Role::Commission:
            case Role::Fees: out.right = true; break;
            case Role::Amount:
                if (m.investment && r.inv) {
                    // the row's effect on the cash (a share transfer has none)
                    out.right = true;
                    out.text = r.amount.isZero() ? (rawW.empty() ? wxString() : rawW) : amountText(r.amount, true);
                    out.col = r.amount.cents > 0 ? colz.positive : r.amount.isZero() ? colz.textMuted : colz.text;
                    break;
                }
                [[fallthrough]];
            case Role::Debit:
            case Role::Credit: {
                out.right = true;
                if (rawW.empty()) break;
                auto a = tf::csv::parseAmount(raw, m.numbers);
                if (!a) break;
                tf::Money v = *a;
                if (role == Role::Debit) v = -a->abs();
                if (role == Role::Credit) v = a->abs();
                if (role == Role::Amount && r.raw.size() > 0) {
                    // the sign a CR/DR column gives it
                    v = r.amount;
                    if (m.flipSign) v = -v;
                }
                out.text = amountText(v, role == Role::Credit);
                out.col = v.cents > 0 ? colz.positive : colz.text;
                break;
            }
            case Role::Balance:
                out.right = true;
                if (auto b = r.balance) {
                    out.text = amountText(*b);
                    out.col = r.balanceChecked && !r.balanceOk ? colz.warning : colz.textMuted;
                }
                break;
            case Role::Payee:
            case Role::Symbol: out.bold = true; break;
            case Role::CheckNum: out.text = theme::u8(r.num); break;
            default: break;
        }
        return out;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto& p = panel_->Parsed();
        auto& cols = panel_->Columns();
        auto& roles = panel_->Mapping().roles;
        wxRect vis(CalcUnscrolledPosition(wxPoint(0, 0)), GetClientSize());
        int W = GetClientSize().x;
        // ignored columns: a soft grey band so they read as "not imported"
        wxColour ignoredBg = theme::blend(c.surfaceAlt, c.surface, 0.35);
        int contentH = std::max(static_cast<int>(lines_.size()) * kRowH, vis.GetBottom() + 1);
        for (int i = 0; i < static_cast<int>(cols.x.size()); ++i) {
            if (i < static_cast<int>(roles.size()) && roles[i] != Role::Ignore) continue;
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(ignoredBg));
            dc.DrawRectangle(cols.x[i], 0, cols.w[i], contentH);
        }
        if (cols.resultW > 0) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(cols.resultX, 0, cols.resultX, contentH);
        }
        const wxFont& body = theme::font(Font::Body);
        dc.SetFont(body);
        const int th = dc.GetTextExtent("Ag").y;
        for (int li = 0; li < static_cast<int>(lines_.size()); ++li) {
            int y = li * kRowH;
            if (y + kRowH < vis.y || y > vis.GetBottom()) continue;
            auto& l = lines_[li];
            int cy = y + kRowH / 2, ty = cy - th / 2;
            if (hover_ == li) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowHover));
                dc.DrawRectangle(0, y, W, kRowH);
            }
            if (li > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                dc.DrawLine(cols.gutter - 8, y, W, y);
            }
            if (l.kind != 1) {
                // skipped junk line: struck through, faint
                auto& rec = Skipped(l);
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textFaint);
                dc.DrawText(wxString::Format("%d", rec.line), 16, ty + 1);
                wxString t;
                for (auto& f : rec.fields)
                    if (!f.empty()) t += (t.empty() ? wxString() : wxString("   ")) + oneLine(f);
                wxString tag = l.kind == 3 ? "column names" : l.kind == 0 ? "skipped: before the table" : "skipped: after the table";
                int tw = dc.GetTextExtent(tag).x;
                int x0 = cols.gutter + 6;
                theme::fillRoundRect(dc, wxRect(x0, cy - 9, tw + 14, 18), 9, c.surfaceAlt, c.border);
                dc.DrawText(tag, x0 + 7, cy - dc.GetTextExtent(tag).y / 2);
                int tx = x0 + tw + 26;
                dc.SetFont(body);
                int avail = W - tx - 16;
                theme::drawTextEllipsized(dc, t, tx, ty, avail);
                int sw = std::min(dc.GetTextExtent(t).x, avail);
                if (l.kind != 3) {
                    dc.SetPen(wxPen(c.textFaint, 1));
                    dc.DrawLine(tx, cy, tx + sw, cy);
                }
                continue;
            }
            auto& r = p.rows[l.index];
            bool bad = !r.ok();
            if (bad) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.negative));
                dc.DrawRectangle(0, y, 3, kRowH);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(bad ? c.negative : c.textFaint);
            dc.DrawText(wxString::Format("%d", r.line), 16, ty + 1);
            for (int ci = 0; ci < static_cast<int>(cols.x.size()); ++ci) {
                Role role = ci < static_cast<int>(roles.size()) ? roles[ci] : Role::Ignore;
                Cell cell = Display(r, ci, role);
                int x = cols.x[ci] + kCellPad, w = cols.w[ci] - 2 * kCellPad;
                if (r.cellError(ci)) {
                    theme::fillRoundRect(dc, wxRect(cols.x[ci] + 3, y + 3, cols.w[ci] - 6, kRowH - 6), 4, c.negativeSoft);
                }
                dc.SetFont(cell.bold && !bad ? theme::font(Font::BodyBold) : (isMoneyRole(role) ? theme::font(Font::Numeric) : body));
                if (cell.right) {
                    dc.SetTextForeground(bad && !r.cellError(ci) ? c.textFaint : cell.col);
                    theme::drawTextRight(dc, cell.text, x + w, ty);
                    // balance check mark at the left of the cell
                    if (role == Role::Balance && r.balanceChecked) {
                        dc.SetFont(theme::font(Font::Small));
                        dc.SetTextForeground(r.balanceOk ? c.positive : c.warning);
                        dc.DrawText(r.balanceOk ? kCheck : wxString(L"\x2260"), x, ty + 1);
                    }
                    continue;
                }
                int px = x;
                if (!cell.pre.empty()) {
                    dc.SetFont(body);
                    dc.SetTextForeground(c.textFaint);
                    dc.SetFont(isMoneyRole(role) ? theme::font(Font::Numeric) : body);
                    int need = dc.GetTextExtent(cell.text).x;
                    dc.SetFont(body);
                    int pw = std::min(dc.GetTextExtent(cell.pre).x, std::max(w / 3, w - need));
                    theme::drawTextEllipsized(dc, cell.pre, px, ty, pw);
                    px += pw;
                }
                dc.SetTextForeground(bad && !r.cellError(ci) ? c.textFaint : cell.col);
                theme::drawTextEllipsized(dc, cell.text, px, ty, x + w - px);
            }
            if (cols.resultW > 0 && panel_->Mapping().investment) {
                // brokerage rows: what the row becomes ("Buy 10 AAPL"), or that it is left out
                dc.SetFont(theme::font(bad ? Font::Body : Font::BodyBold));
                dc.SetTextForeground(bad ? c.negative : r.pairedWith >= 0 && r.inv == tf::InvAction::Dividend ? c.textMuted : c.text);
                wxString t = bad ? wxString("Left out") : importsAs(r);
                theme::drawTextEllipsized(dc, t, cols.resultX + kCellPad, ty, cols.resultW - 2 * kCellPad);
            } else if (cols.resultW > 0) {
                dc.SetFont(theme::font(Font::NumericBold));
                dc.SetTextForeground(bad ? c.textFaint : r.amount.cents > 0 ? c.positive : c.text);
                theme::drawTextRight(dc, bad ? wxString(L"\x2014") : amountText(r.amount, true), cols.resultX + cols.resultW - kCellPad, ty);
            }
        }
        if (lines_.empty()) {
            dc.SetFont(body);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("No rows. Check the delimiter and the lines to skip.", cols.gutter, 16);
        }
    }

    CsvMapPanel* panel_;
    std::vector<Line> lines_;
    int hover_ = -1;
    wxString tip_;
};

// ---------------------------------------------------------------- footer

class CsvFooter : public wxPanel {
public:
    CsvFooter(wxWindow* parent, CsvMapPanel* panel) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kFootH)), panel_(panel) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, kFootH));
        Bind(wxEVT_PAINT, &CsvFooter::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Status() + ". " + Totals(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    wxString Status() const {
        auto& p = panel_->Parsed();
        if (!p.missing.empty()) return theme::u8(p.missing);
        wxString s;
        if (p.errorRows) {
            s = wxString::Format(p.errorRows == 1 ? "1 row can't be read and will be left out" : "%d rows can't be read and will be left out", p.errorRows);
            for (auto& r : p.rows)
                if (!r.ok()) {
                    auto& e = r.errors.front();
                    s += wxString::Format(L" \x2014 line %d", r.line) +
                         (e.column >= 0 && e.column < static_cast<int>(p.headers.size()) ? ", " + oneLine(p.headers[e.column]) : wxString()) + ": " +
                         theme::u8(e.message);
                    break;
                }
        } else {
            s = wxString::Format(p.okRows == 1 ? "1 row reads cleanly" : "All %d rows read cleanly", p.okRows);
        }
        if (panel_->Detected().dateAmbiguous) s += kDot + "every day is 12 or less: check the date format";
        return s;
    }
    wxString BalanceText(bool& ok) const {
        auto& p = panel_->Parsed();
        ok = false;
        if (panel_->Mapping().investment) {
            // say plainly what a brokerage mapping does with the rows
            if (!tf::csv::tradesMapped(panel_->Mapping()))
                return "No Action column: each row's amount goes to the account's cash only. Choose the Action column to import trades.";
            ok = true;
            return "Buys and sales become holdings with their cost; dividends, interest, fees and transfers go to the account's cash";
        }
        if (!p.hasBalance) return "No balance column to check against";
        if (!p.balanceChecked) return "Balance column: nothing to compare yet";
        if (p.balanceMismatches == 0) {
            ok = true;
            wxString s = wxString::Format("Balance column agrees on all %d rows", p.balanceChecked);
            if (p.closingBalance) s += ", closing " + amountText(*p.closingBalance) + " on " + theme::date(p.closingDate);
            if (panel_->Detected().flipFromBalance && panel_->Mapping().flipSign) s += " (signs flipped to match it)";
            return s;
        }
        return wxString::Format("Balance column disagrees on %d of %d rows: check the amount columns or Flip signs", p.balanceMismatches,
                                p.balanceChecked);
    }
    wxString Totals() const {
        auto& p = panel_->Parsed();
        return theme::date(p.first) + " to " + theme::date(p.last) + ", money in " + theme::money(p.deposits) + ", money out " +
               theme::money(p.withdrawals.abs()) + ", net " + amountText(p.deposits + p.withdrawals, true);
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto& p = panel_->Parsed();
        int W = GetClientSize().x;
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, 0, W, 0);
        // right: the totals of the rows that will import
        struct Piece {
            wxString label, value;
            wxColour col;
        };
        std::vector<Piece> pieces;
        if (p.okRows && tf::csv::tradesMapped(panel_->Mapping())) {
            tf::Money net = p.deposits + p.withdrawals;
            pieces.push_back({"DATES", theme::date(p.first) + L" \x2013 " + theme::date(p.last), c.text});
            pieces.push_back({"BUYS", wxString::Format("%d", p.buys), c.text});
            pieces.push_back({"SALES", wxString::Format("%d", p.sells), c.text});
            pieces.push_back({"INCOME", theme::money(p.income), c.positive});
            pieces.push_back({"NET CASH", amountText(net, true), c.text});
        } else if (p.okRows) {
            pieces.push_back({"DATES", theme::date(p.first) + L" \x2013 " + theme::date(p.last), c.text});
            pieces.push_back({"MONEY IN", theme::money(p.deposits), c.positive});
            pieces.push_back({"MONEY OUT", theme::money(p.withdrawals.abs()), c.text});
            tf::Money net = p.deposits + p.withdrawals;
            pieces.push_back({"NET", amountText(net, true), net.cents >= 0 ? c.text : c.text});
        }
        int x = W - 20;
        int right0 = W;
        for (int i = static_cast<int>(pieces.size()) - 1; i >= 0; --i) {
            dc.SetFont(theme::font(i == static_cast<int>(pieces.size()) - 1 ? Font::NumericBold : Font::Numeric));
            int vw = dc.GetTextExtent(pieces[i].value).x;
            dc.SetFont(capsFont());
            int lw = dc.GetTextExtent(pieces[i].label).x;
            int w = std::max(vw, lw);
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(pieces[i].label, x - lw, 12);
            dc.SetFont(theme::font(i == static_cast<int>(pieces.size()) - 1 ? Font::NumericBold : Font::Numeric));
            dc.SetTextForeground(pieces[i].col);
            dc.DrawText(pieces[i].value, x - vw, 29);
            x -= w + 28;
            right0 = x;
        }
        // left: status and the balance check
        bool bad = !p.missing.empty() || p.errorRows > 0;
        int lx = 20;
        int avail = right0 - lx - 8;
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(bad ? c.negative : c.positive);
        wxString icon = bad ? wxString(L"\x26A0") : kCheck;
        dc.DrawText(icon, lx, 11);
        int iw = dc.GetTextExtent(icon).x + 8;
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(bad ? c.negative : c.text);
        theme::drawTextEllipsized(dc, Status(), lx + iw, 11, avail - iw);
        bool ok = false;
        wxString bal = BalanceText(ok);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(ok ? c.positive : (p.hasBalance && p.balanceMismatches ? c.warning : c.textMuted));
        theme::drawTextEllipsized(dc, (ok ? kCheck + " " : wxString()) + bal, lx + iw, 34, avail - iw);
    }
    CsvMapPanel* panel_;
};

// ---------------------------------------------------------------- panel

CsvMapPanel::CsvMapPanel(wxWindow* parent, AppContext& ctx) : wxPanel(parent, wxID_ANY), ctx_(ctx) {
    SetBackgroundColour(colors().appBg);
    auto* s = new wxBoxSizer(wxVERTICAL);
    settingsCard_ = new CsvCard(this);
    s->Add(settingsCard_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, kMargin - 4);
    BuildSettings();
    gridCard_ = new CsvCard(this);
    auto* gs = new wxBoxSizer(wxVERTICAL);
    roles_ = new CsvRoleHeader(gridCard_, this);
    rows_ = new CsvRows(gridCard_, this);
    footer_ = new CsvFooter(gridCard_, this);
    gs->Add(roles_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 1);
    gs->Add(rows_, 1, wxEXPAND | wxLEFT | wxRIGHT, 1);
    gs->Add(footer_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 1);
    gridCard_->SetSizer(gs);
    s->Add(gridCard_, 1, wxEXPAND | wxALL, kMargin - 4);
    SetSizer(s);
    gridCard_->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this] { Relayout(); });
    });
}

void CsvMapPanel::BuildSettings() {
    auto& c = colors();
    form_ = new FormPanel(settingsCard_);
    auto* cs = new wxBoxSizer(wxVERTICAL);
    cs->Add(form_, 1, wxEXPAND | wxALL, 6);
    settingsCard_->SetSizer(cs);
    auto* F = form_;
    auto* outer = new wxBoxSizer(wxVERTICAL);
    auto label = [&](wxSizer* row, const wxString& t, int left) {
        auto* l = F->AddLabel(t, true);
        row->Add(l, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 0);
        if (left) row->InsertSpacer(row->GetItemCount() - 1, left);
        row->AddSpacer(10);
        return l;
    };

    // row 1: where it goes and how it reads
    auto* r1 = new wxBoxSizer(wxHORIZONTAL);
    label(r1, "Into &account", 14);
    account_ = new PickerBox(F, "Into account");
    account_->SetMinSize(wxSize(210, 36));
    r1->Add(account_, 0, wxALIGN_CENTER_VERTICAL);
    label(r1, "&Profile", 26);
    profile_ = F->AddText({}, 0, "Name this bank format");
    profile_->SetName("Profile name");
    profile_->SetMinSize(wxSize(190, -1));
    profile_->SetToolTip("Remembered under this name for files with the same columns: the next one imports with no mapping.");
    r1->Add(profile_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    label(r1, "&Dates", 18);
    dates_ = new PickerBox(F, "Date format");
    dates_->SetMinSize(wxSize(250, 36));
    r1->Add(dates_, 0, wxALIGN_CENTER_VERTICAL);
    label(r1, "&Numbers", 26);
    numbers_ = new PickerBox(F, "Number style");
    numbers_->SetItems({"1,234.56", "1.234,56"}, 0);
    numbers_->SetMinSize(wxSize(118, 36));
    r1->Add(numbers_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 14);
    outer->Add(r1, 0, wxTOP | wxBOTTOM, 6);

    // row 2: how the text is laid out
    auto* r2 = new wxBoxSizer(wxHORIZONTAL);
    label(r2, "D&elimiter", 14);
    delim_ = new PickerBox(F, "Delimiter");
    delim_->SetItems({"Comma  ,", "Semicolon  ;", "Tab", "Pipe  |"}, 0);
    delim_->SetMinSize(wxSize(132, 36));
    r2->Add(delim_, 0, wxALIGN_CENTER_VERTICAL);
    label(r2, "En&coding", 26);
    encoding_ = new PickerBox(F, "Encoding");
    encoding_->SetItems({"UTF-8", "UTF-8 (BOM)", "UTF-16 LE", "UTF-16 BE", "Windows-1252"}, 0);
    encoding_->SetMinSize(wxSize(150, 36));
    r2->Add(encoding_, 0, wxALIGN_CENTER_VERTICAL);
    label(r2, "S&kip lines: top", 26);
    skipTop_ = F->AddText("0", wxTE_RIGHT);
    skipTop_->SetName("Lines to skip at the top");
    skipTop_->SetMinSize(wxSize(34, -1));
    r2->Add(skipTop_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    label(r2, "bottom", 6);
    skipEnd_ = F->AddText("0", wxTE_RIGHT);
    skipEnd_->SetName("Lines to skip at the bottom");
    skipEnd_->SetMinSize(wxSize(34, -1));
    r2->Add(skipEnd_, 0, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
    header_ = new wxCheckBox(F, wxID_ANY, "First row is the &header");
    header_->SetBackgroundColour(c.surface);
    header_->SetFont(theme::font(Font::Body));
    r2->Add(header_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 22);
    flip_ = new wxCheckBox(F, wxID_ANY, "&Flip signs");
    flip_->SetToolTip("For files that show money out as positive (many card company exports).");
    flip_->SetBackgroundColour(c.surface);
    flip_->SetFont(theme::font(Font::Body));
    r2->Add(flip_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 22);
    outer->Add(r2, 0, wxBOTTOM, 6);
    F->SetSizer(outer);

    // ---- wiring
    account_->onChange = [this](int) {
        // an investment account takes the brokerage roles, any other account the bank ones
        auto* a = ctx_.ledger->account(Account());
        bool inv = a && tf::isInvestmentAccount(*a);
        if (a && inv != map_.investment) SwitchKind(inv);
        else if (onChanged) onChanged();
    };
    profile_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { if (!suppress_ && onChanged) onChanged(); e.Skip(); });
    dates_->onChange = [this](int i) {
        map_.dateOrder = static_cast<tf::csv::DateOrder>(i);
        Reparse();
    };
    numbers_->onChange = [this](int i) {
        map_.numbers = static_cast<tf::csv::NumberStyle>(i);
        Reparse();
    };
    delim_->onChange = [this](int) { Redetect(); };
    encoding_->onChange = [this](int) { Redetect(); };
    auto skipChanged = [this](wxCommandEvent& e) {
        e.Skip();
        if (suppress_) return;
        long a = 0, b = 0;
        if (!skipTop_->GetValue().ToLong(&a) || !skipEnd_->GetValue().ToLong(&b) || a < 0 || b < 0) return;
        CallAfter([this] { Redetect(); });
    };
    skipTop_->Bind(wxEVT_TEXT, skipChanged);
    skipEnd_->Bind(wxEVT_TEXT, skipChanged);
    header_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Redetect(); });
    flip_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        map_.flipSign = flip_->GetValue();
        Reparse();
    });
}

void CsvMapPanel::Load(const std::string& bytes, const tf::csv::Detection& det, const tf::csv::Mapping& mapping, tf::Id account,
                       const wxString& profileName, bool fromProfile) {
    bytes_ = bytes;
    det_ = det;
    map_ = mapping;
    fromProfile_ = fromProfile;
    suppress_ = true;
    profile_->ChangeValue(profileName);
    suppress_ = false;
    RefreshAccounts();
    for (size_t i = 0; i < accountIds_.size(); ++i)
        if (accountIds_[i] == account) account_->SetSelection(static_cast<int>(i));
    parsed_ = tf::csv::parse(bytes_, map_);
    roles_->Rebuild(parsed_.headers);
    WriteSettings();
    Reparse();
}

void CsvMapPanel::RefreshAccounts() {
    tf::Id keep = Account();
    accountIds_.clear();
    std::vector<wxString> names;
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden || a.kind == tf::AccountKind::Security) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        accountIds_.push_back(a.id);
        names.push_back(theme::u8(a.name));
    }
    int sel = -1;
    for (size_t i = 0; i < accountIds_.size(); ++i)
        if (accountIds_[i] == keep) sel = static_cast<int>(i);
    account_->SetItems(names, sel);
}

tf::Id CsvMapPanel::Account() const {
    int s = account_ ? account_->Selection() : -1;
    return s >= 0 && s < static_cast<int>(accountIds_.size()) ? accountIds_[s] : tf::kNoId;
}

wxString CsvMapPanel::ProfileName() const { return profile_->GetValue().Strip(wxString::both); }

void CsvMapPanel::FocusFirst() {
    if (Account() == tf::kNoId) account_->SetFocus();
    else if (wxWindow* f = roles_->First()) f->SetFocus();
    else account_->SetFocus();
}

bool CsvMapPanel::ShowResult() const {
    if (map_.investment) return tf::csv::tradesMapped(map_);
    for (Role r : map_.roles)
        if (r == Role::Debit || r == Role::Credit || r == Role::DrCr) return true;
    return map_.flipSign;
}

wxString CsvMapPanel::DatePatternText() const {
    for (int c = 0; c < static_cast<int>(map_.roles.size()); ++c) {
        if (map_.roles[c] != Role::Date) continue;
        std::vector<std::string> vals;
        for (auto& r : parsed_.rows)
            if (c < static_cast<int>(r.raw.size())) vals.push_back(r.raw[c]);
        return theme::u8(tf::csv::datePattern(vals, map_.dateOrder));
    }
    return {};
}

void CsvMapPanel::FillDatePicker() {
    std::vector<std::string> vals;
    for (int c = 0; c < static_cast<int>(map_.roles.size()); ++c)
        if (map_.roles[c] == Role::Date)
            for (auto& r : parsed_.rows)
                if (c < static_cast<int>(r.raw.size())) vals.push_back(r.raw[c]);
    std::vector<wxString> items;
    for (auto o : {tf::csv::DateOrder::MDY, tf::csv::DateOrder::DMY, tf::csv::DateOrder::YMD}) {
        int bad = 0, total = 0;
        for (auto& v : vals) {
            if (wxString(v).Strip(wxString::both).empty()) continue;
            ++total;
            bad += !tf::csv::parseDate(v, o).has_value();
        }
        std::string pat = tf::csv::datePattern(vals, o);
        static const char* fallback[3] = {"MM/DD/YYYY", "DD/MM/YYYY", "YYYY-MM-DD"};
        wxString label = theme::u8(pat.empty() ? fallback[static_cast<int>(o)] : pat) + kDot + tf::csv::dateOrderLabel(o);
        if (bad && total) label += wxString::Format(bad == total ? "  (no match)" : "  (%d bad)", bad);
        items.push_back(label);
    }
    dates_->SetItems(items, static_cast<int>(map_.dateOrder));
}

void CsvMapPanel::WriteSettings() {
    suppress_ = true;
    numbers_->SetSelection(static_cast<int>(map_.numbers));
    int d = map_.delimiter == ';' ? 1 : map_.delimiter == '\t' ? 2 : map_.delimiter == '|' ? 3 : 0;
    delim_->SetSelection(d);
    encoding_->SetSelection(static_cast<int>(map_.encoding));
    skipTop_->ChangeValue(wxString::Format("%d", map_.skipLeading));
    skipEnd_->ChangeValue(wxString::Format("%d", map_.skipTrailing));
    header_->SetValue(map_.header);
    flip_->SetValue(map_.flipSign);
    suppress_ = false;
}

void CsvMapPanel::SetRole(int column, Role r) {
    if (column < 0) return;
    if (column >= static_cast<int>(map_.roles.size())) map_.roles.resize(column + 1, Role::Ignore);
    // one column per role; a signed Amount and Debit/Credit columns exclude each other
    for (int i = 0; i < static_cast<int>(map_.roles.size()); ++i) {
        if (i == column || r == Role::Ignore) continue;
        Role o = map_.roles[i];
        bool clash = o == r || (r == Role::Amount && (o == Role::Debit || o == Role::Credit)) ||
                     ((r == Role::Debit || r == Role::Credit) && o == Role::Amount);
        if (clash) map_.roles[i] = Role::Ignore;
    }
    map_.roles[column] = r;
    Reparse();
}

void CsvMapPanel::Redetect() {
    if (suppress_) return;
    tf::csv::TextOverrides o;
    o.encoding = static_cast<tf::csv::Encoding>(std::max(0, encoding_->Selection()));
    const char ds[4] = {',', ';', '\t', '|'};
    o.delimiter = ds[std::clamp(delim_->Selection(), 0, 3)];
    long a = 0, b = 0;
    if (skipTop_->GetValue().ToLong(&a) && a >= 0) o.skipLeading = static_cast<int>(a);
    if (skipEnd_->GetValue().ToLong(&b) && b >= 0) o.skipTrailing = static_cast<int>(b);
    o.header = header_->GetValue();
    o.investment = map_.investment;
    // a changed delimiter or encoding changes the columns: work the roles out again
    bool layoutChanged = *o.delimiter != map_.delimiter || *o.encoding != map_.encoding || *o.header != map_.header ||
                         static_cast<int>(a) != map_.skipLeading;
    // read this way, the file can break an import limit (a UTF-8 file read as UTF-16 is one line
    // longer than any): the setting is put back, with the reason
    tf::csv::Detection det;
    tf::csv::Mapping m;
    tf::csv::Parsed parsed;
    try {
        det = tf::csv::detect(bytes_, o);
        m = det.mapping;
        if (!layoutChanged) {
            m.roles = map_.roles;
            m.roles.resize(det.mapping.roles.size(), Role::Ignore);
            m.dateOrder = map_.dateOrder;
            m.numbers = map_.numbers;
        }
        m.flipSign = map_.flipSign;
        parsed = tf::csv::parse(bytes_, m);
    } catch (const std::exception& e) {
        WriteSettings();
        wxMessageBox(theme::u8(e.what()) + "\n\nThe previous setting is kept.", "The file can't be read this way", wxICON_INFORMATION | wxOK, this);
        return;
    }
    det_.dateAmbiguous = det.dateAmbiguous;
    map_ = m;
    parsed_ = std::move(parsed);
    roles_->Rebuild(parsed_.headers);
    WriteSettings();
    Reparse();
}

void CsvMapPanel::SwitchKind(bool investment) {
    // the same text settings, the roles of the other kind worked out afresh
    tf::csv::TextOverrides o;
    o.encoding = map_.encoding;
    o.delimiter = map_.delimiter;
    o.skipLeading = map_.skipLeading;
    o.skipTrailing = map_.skipTrailing;
    o.header = map_.header;
    o.investment = investment;
    det_ = tf::csv::detect(bytes_, o);
    map_ = det_.mapping;
    parsed_ = tf::csv::parse(bytes_, map_);
    roles_->Rebuild(parsed_.headers);
    WriteSettings();
    Reparse();
}

void CsvMapPanel::Reparse() {
    try {
        parsed_ = tf::csv::parse(bytes_, map_);
    } catch (const std::exception& e) {  // the layout read before; a limit here is not expected
        wxMessageBox(theme::u8(e.what()), "The file can't be read this way", wxICON_INFORMATION | wxOK, this);
        return;
    }
    if (static_cast<int>(map_.roles.size()) < parsed_.columns) map_.roles.resize(parsed_.columns, Role::Ignore);
    FillDatePicker();
    Relayout();
    rows_->Update();
    footer_->Refresh();
    if (onChanged) onChanged();
}

void CsvMapPanel::Relayout() {
    int W = rows_->GetClientSize().x;
    if (W <= 0) W = std::max(600, GetClientSize().x - 2 * kMargin);
    const int n = parsed_.columns;
    cols_ = CsvColumns();
    cols_.width = W;
    cols_.x.assign(n, 0);
    cols_.w.assign(n, 0);
    bool result = ShowResult();
    cols_.resultW = !result ? 0 : map_.investment ? 230 : 132;
    int avail = W - cols_.gutter - cols_.resultW - 12;
    // natural width of each column: its header and the widest of the first rows as displayed
    wxClientDC dc(this);
    std::vector<int> nat(n, 90);
    for (int c = 0; c < n; ++c) {
        Role role = c < static_cast<int>(map_.roles.size()) ? map_.roles[c] : Role::Ignore;
        dc.SetFont(capsFont());
        int w = dc.GetTextExtent(theme::upper(oneLine(parsed_.headers[c]))).x + 2 * kCellPad + 6;
        dc.SetFont(theme::font(role == Role::Ignore ? Font::Body : Font::BodyBold));
        w = std::max({w, 112, dc.GetTextExtent(roleItem(role)).x + 52});  // the role picker fits its label
        dc.SetFont(theme::font(role == Role::Payee ? Font::BodyBold : Font::Body));
        int k = 0;
        for (auto& r : parsed_.rows) {
            if (++k > 60) break;
            wxString t = c < static_cast<int>(r.raw.size()) ? oneLine(r.raw[c]) : wxString();
            if (role == Role::Date && r.date.valid() && t.Strip(wxString::both) != theme::date(r.date))
                t = t + "  " + kArrow + "  " + theme::date(r.date);
            if (role == Role::Action && r.inv) t = t + "  " + kArrow + "  " + tf::invActionName(*r.inv);
            w = std::max(w, dc.GetTextExtent(t).x + 2 * kCellPad + (role == Role::Balance ? 18 : 0));
        }
        int cap = role == Role::Ignore ? 150 : (role == Role::Payee || role == Role::Memo || role == Role::Action) ? 380 : 260;
        nat[c] = std::min(w, cap);
    }
    int sum = 0;
    for (int v : nat) sum += v;
    if (sum > avail && sum > 0) {
        // shrink: ignored columns first (to a narrow strip), then the others in proportion, so a
        // wide brokerage export still fits beside the "Imports as" column
        auto ignored = [&](int c) { return c >= static_cast<int>(map_.roles.size()) || map_.roles[c] == Role::Ignore; };
        int over = sum - avail;
        for (bool pass : {true, false}) {
            const int floor = pass ? 56 : 64;
            int give = 0;
            for (int c = 0; c < n; ++c)
                if (ignored(c) == pass) give += std::max(0, nat[c] - floor);
            if (over <= 0 || give <= 0) continue;
            double g = std::min(1.0, static_cast<double>(over) / give);
            for (int c = 0; c < n; ++c) {
                if (ignored(c) != pass) continue;
                int cut = std::min(std::max(0, nat[c] - floor), static_cast<int>(std::ceil(std::max(0, nat[c] - floor) * g)));
                nat[c] -= cut;
                over -= cut;
            }
        }
    } else if (n > 0) {
        // spare room goes to the payee (and memo) columns
        int extra = avail - sum;
        std::vector<int> grow;
        for (int c = 0; c < n; ++c)
            if (c < static_cast<int>(map_.roles.size()) &&
                (map_.roles[c] == Role::Payee || map_.roles[c] == Role::Memo || map_.roles[c] == Role::Action || map_.roles[c] == Role::Security))
                grow.push_back(c);
        if (grow.empty())
            for (int c = 0; c < n; ++c) grow.push_back(c);
        for (int c : grow) nat[c] += extra / static_cast<int>(grow.size());
    }
    int x = cols_.gutter;
    for (int c = 0; c < n; ++c) {
        cols_.x[c] = x;
        cols_.w[c] = nat[c];
        x += nat[c];
    }
    cols_.resultX = W - cols_.resultW - 4;
    roles_->Place();
    rows_->Refresh();
}

// ---------------------------------------------------------------- profiles dialog

namespace {

class ProfilesDialog : public ModalCard {
public:
    ProfilesDialog(wxWindow* parent, AppContext& ctx)
        : ModalCard(parent, "CSV import profiles",
                    "A profile remembers how a bank's CSV export is laid out and which account it goes to. A file with the same columns "
                    "uses it automatically.",
                    620),
          ctx_(ctx) {
        auto& c = colors();
        auto* B = Body();
        auto* v = Content();
        v->Add(B->AddLabel("&Profiles"), 0, wxBOTTOM, 4);
        list_ = new wxListBox(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 220), 0, nullptr, wxLB_SINGLE | wxBORDER_SIMPLE);
        list_->SetFont(theme::font(Font::Body));
        list_->SetName("Profiles");
        v->Add(list_, 0, wxEXPAND);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(B->AddLabel("&Name", true), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
        name_ = B->AddText({}, wxTE_PROCESS_ENTER, "Profile name");
        name_->SetName("Profile name");
        row->Add(name_, 1, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        rename_ = new FlatButton(B, "Rename", ButtonStyle::Secondary);
        rename_->SetAccessibleName("Rename the selected profile");
        rename_->onClick = [this] { Rename(); };
        row->Add(rename_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        delete_ = new FlatButton(B, "Delete", ButtonStyle::Danger);
        delete_->SetAccessibleName("Delete the selected profile");
        delete_->onClick = [this] { Delete(); };
        row->Add(delete_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        v->Add(row, 0, wxEXPAND | wxTOP, 10);
        detail_ = B->AddNote({}, c.textMuted);
        v->Add(detail_, 0, wxEXPAND | wxTOP, 6);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->Add(err_, 0, wxEXPAND | wxTOP, 4);
        auto* close = new FlatButton(B, "Close", ButtonStyle::Primary);
        close->onClick = [this] { Accept(); };
        FooterRight()->Add(close, 0);
        list_->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { Selected(); });
        list_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_DELETE) { Delete(); return; }
            if (e.GetKeyCode() == WXK_F2) { name_->SetFocus(); name_->SelectAll(); return; }
            e.Skip();
        });
        name_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Rename(); });
        onAccept = [this] {
            if (wxWindow::FindFocus() == name_) Rename();
            else Accept();
        };
        Fill(tf::kNoId);
        initialFocus = list_;
        Finish();
    }

private:
    void Fill(tf::Id select) {
        profiles_ = tf::csv::profiles(*ctx_.ledger);
        list_->Clear();
        int sel = profiles_.empty() ? -1 : 0;
        for (size_t i = 0; i < profiles_.size(); ++i) {
            auto& p = profiles_[i];
            wxString acct;
            if (auto* a = ctx_.ledger->account(p.accountId)) acct = theme::u8(a->name);
            list_->Append(theme::u8(p.name) + (acct.empty() ? wxString() : L"   \x2192 " + acct) +
                          wxString::Format(p.useCount == 1 ? "   (used once)" : "   (used %d times)", p.useCount));
            if (p.id == select) sel = static_cast<int>(i);
        }
        if (sel >= 0) list_->SetSelection(sel);
        Selected();
    }
    const tf::csv::Profile* Current() const {
        int s = list_->GetSelection();
        return s >= 0 && s < static_cast<int>(profiles_.size()) ? &profiles_[s] : nullptr;
    }
    void Selected() {
        err_->Hide();
        auto* p = Current();
        name_->ChangeValue(p ? theme::u8(p->name) : wxString());
        name_->Enable(p != nullptr);
        rename_->SetEnabledLook(p != nullptr);
        delete_->SetEnabledLook(p != nullptr);
        wxString d;
        if (p) {
            wxString cols;
            for (Role r : p->mapping.roles)
                if (r != Role::Ignore) cols += (cols.empty() ? wxString() : wxString(", ")) + tf::csv::roleShort(r);
            d = wxString::Format("%d columns: ", static_cast<int>(p->mapping.roles.size())) + cols + kDot +
                tf::csv::dateOrderLabel(p->mapping.dateOrder) + kDot + tf::csv::numberStyleLabel(p->mapping.numbers) +
                (p->mapping.flipSign ? kDot + "signs flipped" : wxString()) + (p->mapping.investment ? kDot + "brokerage" : wxString());
        } else {
            d = "No profiles yet. One is saved with every CSV import.";
        }
        detail_->SetLabel(d);
        detail_->Wrap(620 - 56);
        Refit();
    }
    void Rename() {
        auto* p = Current();
        if (!p) return;
        std::string name = theme::s8(name_->GetValue().Strip(wxString::both));
        if (name == p->name) return;
        auto problem = tf::csv::checkProfileName(*ctx_.ledger, name, p->id);
        if (!problem.empty()) {
            err_->SetLabel(theme::u8(problem));
            err_->Show();
            Refit();
            return;
        }
        tf::Id id = p->id;
        ctx_.run(tf::makeSnapshot("Rename CSV profile", [id, name](tf::Ledger& l) { tf::csv::renameProfile(l, id, name); }));
        if (ctx_.setStatus) ctx_.setStatus(L"Profile renamed. Ctrl+Z undoes it.");
        Fill(id);
    }
    void Delete() {
        auto* p = Current();
        if (!p) return;
        tf::Id id = p->id;
        wxString name = theme::u8(p->name);
        ctx_.run(tf::makeSnapshot("Delete CSV profile", [id](tf::Ledger& l) { tf::csv::deleteProfile(l, id); }));
        if (ctx_.setStatus) ctx_.setStatus(L"Deleted the profile \x201C" + name + L"\x201D. Ctrl+Z restores it.");
        Fill(tf::kNoId);
        list_->SetFocus();
    }
    AppContext& ctx_;
    std::vector<tf::csv::Profile> profiles_;
    wxListBox* list_;
    wxTextCtrl* name_;
    FlatButton* rename_;
    FlatButton* delete_;
    wxStaticText* detail_;
    wxStaticText* err_;
};

}  // namespace

namespace csvui {
void ManageProfiles(wxWindow* parent, AppContext& ctx) {
    ProfilesDialog dlg(parent, ctx);
    dlg.RunModal();
}
}  // namespace csvui
