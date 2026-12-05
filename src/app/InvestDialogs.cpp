#include "InvestDialogs.h"

#include <wx/dcbuffer.h>
#include <wx/listbox.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

#include "Attach.h"
#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "InvImport.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace invui {

namespace {

constexpr int kCardW = 900;
constexpr int kLabelW = 104;
constexpr int kSummaryW = 334;
const wxString kSep = wxString(L" \x203A ");

wxString qtyText(int64_t q) { return theme::u8(tf::formatQty(q)); }
wxString priceText(int64_t p) { return theme::u8(tf::formatPrice(p)); }
tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }
// Where a date field starts: the date last saved in an investment form this session (entering a
// statement's worth of trades keeps one date), else today.
tf::Date startDate(const AppContext& ctx) { return ctx.lastInvDate.valid() ? ctx.lastInvDate : todayOf(ctx); }

wxString pathLabel(const std::string& full) {
    wxString s = theme::u8(full);
    s.Replace(":", kSep);
    return s;
}

tf::Date parseDate(const wxString& s) {
    auto d = tf::Date::parse(theme::s8(s));
    if (!d || !d->valid() || d->month() < 1 || d->month() > 12 || d->day() < 1 || d->day() > tf::Date::daysInMonth(d->year(), d->month()))
        return tf::Date();
    return *d;
}

// A note beside a field that never widens the form: it keeps `reserve` pixels whatever it says
// (plus what its row leaves over) and ends in "..." when its text is longer.
wxStaticText* fixedNote(wxWindow* parent, const wxColour& colour, const wxFont& font, int reserve) {
    auto* s = new wxStaticText(parent, wxID_ANY, wxString(), wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    s->SetFont(font);
    s->SetForegroundColour(colour);
    s->SetMinSize(wxSize(reserve, s->GetTextExtent("Ag").y));
    return s;
}
int textWidth(wxWindow* w, const wxFont& font, std::initializer_list<wxString> texts) {
    wxClientDC dc(w);
    dc.SetFont(font);
    int m = 0;
    for (auto& t : texts) m = std::max(m, dc.GetTextExtent(t).x);
    return m;
}

const wxString kTransferIn = "Cash in, from another account", kTransferOut = "Cash out, to another account";
const wxString kSharesIn = "Add shares you already own (no cash)", kSharesOut = "Remove shares (no cash)";
const wxString kAmountNoteAdd = wxString(L"what you paid in total (empty: shares \x00D7 price)");

// "the VTI dividend of 30.00 on 10/06/2026", or "2 dividends (VTI dividend 30.00 on 10/06/2026, ...)"
wxString orphanText(const std::vector<tf::OrphanedIncome>& v) {
    if (v.empty()) return {};
    auto kind = [](const tf::OrphanedIncome& o) { return o.action == tf::InvAction::Reinvest ? wxString("reinvested dividend") : wxString("dividend"); };
    if (v.size() == 1)
        return "the " + theme::u8(v[0].symbol) + " " + kind(v[0]) + " of " + theme::money(v[0].amount) + " on " + theme::date(v[0].date);
    wxString s;
    size_t shown = std::min<size_t>(v.size(), 4);
    for (size_t i = 0; i < shown; ++i)
        s += (i ? ", " : "") + theme::u8(v[i].symbol) + " " + kind(v[i]) + " " + theme::money(v[i].amount) + " on " + theme::date(v[i].date);
    if (v.size() > shown) s += wxString::Format(" and %zu more", v.size() - shown);
    return wxString::Format("%zu dividends (", v.size()) + s + ")";
}

// The symbols in `v`, "VTI" or "VTI and BND".
wxString orphanSymbols(const std::vector<tf::OrphanedIncome>& v) {
    std::vector<std::string> syms;
    for (auto& o : v)
        if (std::find(syms.begin(), syms.end(), o.symbol) == syms.end()) syms.push_back(o.symbol);
    wxString s;
    for (size_t i = 0; i < syms.size(); ++i) s += (i ? (i + 1 == syms.size() ? " and " : ", ") : "") + theme::u8(syms[i]);
    return s;
}

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

bool runOp(wxWindow* parent, AppContext& ctx, const std::string& label, std::function<void(tf::Ledger&)> op, wxString* error = nullptr) {
    try {
        ctx.run(tf::makeSnapshot(label, std::move(op)));
        return true;
    } catch (const std::exception& e) {
        ctx.ledger->reload();
        if (error) *error = theme::u8(e.what());
        else wxMessageBox(theme::u8(e.what()), theme::u8(label), wxICON_INFORMATION | wxOK, parent);
        return false;
    }
}

// ---------------------------------------------------------------- action strip

// The tabs at the top of the form. One tab can stand for two actions (Transfer in/out,
// Add/Remove shares); the form shows a direction picker for those.
enum class Tab { Buy, Sell, Dividend, Reinvest, Interest, Fee, Transfer, Shares, Split };
const std::vector<std::pair<Tab, const char*>>& tabs() {
    static const std::vector<std::pair<Tab, const char*>> t = {
        {Tab::Buy, "Buy"},           {Tab::Sell, "Sell"},     {Tab::Dividend, "Dividend"},
        {Tab::Reinvest, "Reinvest"}, {Tab::Interest, "Interest"}, {Tab::Fee, "Fee"},
        {Tab::Transfer, "Transfer"}, {Tab::Shares, "Add/remove shares"}, {Tab::Split, "Split"},
    };
    return t;
}
Tab tabOf(tf::InvAction a) {
    switch (a) {
        case tf::InvAction::Buy: return Tab::Buy;
        case tf::InvAction::Sell: return Tab::Sell;
        case tf::InvAction::Dividend: return Tab::Dividend;
        case tf::InvAction::Reinvest: return Tab::Reinvest;
        case tf::InvAction::Interest: return Tab::Interest;
        case tf::InvAction::Fee: return Tab::Fee;
        case tf::InvAction::TransferIn:
        case tf::InvAction::TransferOut: return Tab::Transfer;
        case tf::InvAction::AddShares:
        case tf::InvAction::RemoveShares: return Tab::Shares;
        case tf::InvAction::Split: return Tab::Split;
    }
    return Tab::Buy;
}

class ActionStrip : public wxWindow {
public:
    explicit ActionStrip(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ActionStrip::OnPaint, this);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int h = HitTest(e.GetX());
            if (h >= 0) Choose(h);
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetX());
            if (h != hover_) { hover_ = h; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(tabs().size());
            switch (e.GetKeyCode()) {
                case WXK_RIGHT: if (sel_ + 1 < n) Choose(sel_ + 1); return;
                case WXK_LEFT: if (sel_ > 0) Choose(sel_ - 1); return;
                case WXK_HOME: Choose(0); return;
                case WXK_END: Choose(n - 1); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [] { return static_cast<int>(tabs().size()); };
        acc->name = [](int id) { return id == 0 ? wxString("Action") : wxString(tabs()[id - 1].second); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_PAGETABLIST : wxROLE_SYSTEM_PAGETAB; };
        acc->value = [this](int id) { return id == 0 ? wxString(tabs()[sel_].second) : wxString(); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return s;
        };
        acc->description = [](int id) { return id == 0 ? wxString("Left and Right arrows change the action") : wxString(); };
        acc->rect = [this](int id) { return Seg(id - 1); };
        acc->action = [this](int id) { if (id > 0) { SetFocus(); Choose(id - 1); } };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
        Measure();
    }
    Tab Value() const { return tabs()[sel_].first; }
    void SetValue(Tab t) {
        for (size_t i = 0; i < tabs().size(); ++i)
            if (tabs()[i].first == t) sel_ = static_cast<int>(i);
        Refresh();
    }
    void LockTo(bool lock) { locked_ = lock; Refresh(); }
    std::function<void()> onChange;

private:
    void Measure() {
        wxClientDC dc(this);
        dc.SetFont(theme::font(Font::BodyBold));
        widths_.clear();
        int total = 4;
        for (auto& [t, l] : tabs()) {
            int w = dc.GetTextExtent(l).x + 26;
            widths_.push_back(w);
            total += w;
        }
        SetMinSize(wxSize(total, 36));
    }
    wxRect Seg(int i) const {
        int x = 2;
        for (int k = 0; k < i; ++k) x += widths_[k];
        return wxRect(x, 2, widths_[i], GetClientSize().y - 4);
    }
    int HitTest(int x) const {
        for (int i = 0; i < static_cast<int>(widths_.size()); ++i)
            if (Seg(i).Contains(wxPoint(x, 5))) return i;
        return -1;
    }
    void Choose(int i) {
        if (locked_ || i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect r = GetClientRect();
        r.width = std::min(r.width, Seg(static_cast<int>(widths_.size()) - 1).GetRight() + 3);
        theme::fillRoundRect(dc, r, theme::kRadius + 1, c.surfaceAlt, c.border);
        dc.SetFont(theme::font(Font::BodyBold));
        for (int i = 0; i < static_cast<int>(widths_.size()); ++i) {
            wxRect seg = Seg(i);
            bool sel = i == sel_;
            if (sel) {
                if (HasFocus() && theme::focusRings()) {
                    wxRect ring = seg;
                    ring.Inflate(1);
                    theme::fillRoundRect(dc, ring, theme::kRadius + 1, c.accent);
                }
                theme::fillRoundRect(dc, seg, theme::kRadius, c.surface, sel ? theme::blend(c.accent, c.surface, 0.35) : c.border);
            } else if (i == hover_ && !locked_) {
                theme::fillRoundRect(dc, seg, theme::kRadius, c.border);
            }
            wxString l = tabs()[i].second;
            dc.SetTextForeground(sel ? c.accent : locked_ ? c.textFaint : c.textMuted);
            auto sz = dc.GetTextExtent(l);
            dc.DrawText(l, seg.x + (seg.width - sz.x) / 2, seg.y + (seg.height - sz.y) / 2 - 1);
        }
    }
    std::vector<int> widths_;
    int sel_ = 0, hover_ = -1;
    bool locked_ = false;
};

// ---------------------------------------------------------------- summary panel

struct SumLine {
    wxString label, value, sub;
    enum Style { Normal, Bold, Gain, Loss, Rule, Muted } style = Normal;
};

class SummaryPanel : public wxWindow {
public:
    explicit SummaryPanel(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(kSummaryW, 300), wxBORDER_NONE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(kSummaryW, 300));
        Bind(wxEVT_PAINT, &SummaryPanel::OnPaint, this);
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Spoken(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }
    void Set(std::vector<SumLine> lines, std::vector<tf::InvPreview::Line> posts, wxString title) {
        lines_ = std::move(lines);
        posts_ = std::move(posts);
        title_ = std::move(title);
        // grow to fit everything (the card refits around it)
        int h = 14 + 26;
        for (auto& l : lines_) h += l.style == SumLine::Rule ? 12 : 22 + (l.sub.empty() ? 0 : 17);
        if (!posts_.empty()) h += 8 + 22 + 21 * static_cast<int>(posts_.size());
        h += 10;
        SetMinSize(wxSize(kSummaryW, std::max(300, h)));
        Refresh();
    }
    wxString Spoken() const {
        wxString s = title_ + ". ";
        for (auto& l : lines_)
            if (l.style != SumLine::Rule) s += l.label + " " + l.value + (l.sub.empty() ? wxString() : " (" + l.sub + ")") + ". ";
        return s;
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect r = GetClientRect();
        theme::fillRoundRect(dc, r, theme::kRadius + 2, c.surfaceAlt, c.border);
        const int px = 16;
        int y = 14;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(theme::upper(title_), px, y);
        y += 26;
        for (auto& l : lines_) {
            if (l.style == SumLine::Rule) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(px, y + 4, r.width - px, y + 4);
                y += 12;
                continue;
            }
            bool bold = l.style == SumLine::Bold || l.style == SumLine::Gain || l.style == SumLine::Loss;
            dc.SetFont(theme::font(bold ? Font::BodyBold : Font::Body));
            dc.SetTextForeground(l.style == SumLine::Muted ? c.textMuted : c.text);
            dc.DrawText(l.label, px, y);
            wxColour vc = l.style == SumLine::Gain ? c.positive : l.style == SumLine::Loss ? c.negative
                          : l.style == SumLine::Muted                     ? c.textMuted
                                                                          : c.text;
            dc.SetFont(theme::font(bold ? Font::NumericBold : Font::Numeric));
            dc.SetTextForeground(vc);
            theme::drawTextRight(dc, l.value, r.width - px, y);
            y += 22;
            if (!l.sub.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(l.style == SumLine::Gain ? theme::blend(c.positive, c.textMuted, 0.4)
                                     : l.style == SumLine::Loss ? theme::blend(c.negative, c.textMuted, 0.4)
                                                                : c.textMuted);
                theme::drawTextEllipsized(dc, l.sub, px, y - 3, r.width - 2 * px);
                y += 17;
            }
        }
        if (posts_.empty()) return;
        y += 8;
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("RECORDED AS", px, y);
        int dr = r.width - px - 78, cr = r.width - px;
        theme::drawTextRight(dc, "DEBIT", dr, y);
        theme::drawTextRight(dc, "CREDIT", cr, y);
        y += 22;
        for (auto& p : posts_) {
            dc.SetPen(wxPen(c.border));
            dc.DrawLine(px, y - 4, r.width - px, y - 4);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.text);
            // the root (Assets, Income...) is implied by the side; drop it to keep names short
            std::string full = p.account;
            if (auto colon = full.find(':'); colon != std::string::npos && (full.rfind("Assets:", 0) == 0)) full = full.substr(colon + 1);
            wxString acct = pathLabel(full);
            int nameW = dr - 74 - px;
            if (p.qty) {
                wxString q = (p.qty > 0 ? wxString("+") : wxString(L"\x2212")) + qtyText(p.qty < 0 ? -p.qty : p.qty) + " sh";
                dc.SetTextForeground(c.textMuted);
                int qw = dc.GetTextExtent(q).x;
                int nw = std::min(dc.GetTextExtent(acct).x, nameW - qw - 8);
                dc.DrawText(q, px + nw + 8, y);
                dc.SetTextForeground(c.text);
                nameW = nw;
            }
            theme::drawTextEllipsized(dc, acct, px, y, nameW);
            dc.SetFont(theme::fontAt(Font::Numeric, 9));
            if (p.amount.cents > 0) theme::drawTextRight(dc, theme::money(p.amount), dr, y);
            else if (p.amount.cents < 0) theme::drawTextRight(dc, theme::money(-p.amount), cr, y);
            else theme::drawTextRight(dc, "0.00", dr, y);
            y += 21;
        }
    }

    std::vector<SumLine> lines_;
    std::vector<tf::InvPreview::Line> posts_;
    wxString title_ = "Summary";
};

// ---------------------------------------------------------------- transaction form

class InvTxnDialog : public ModalCard {
public:
    InvTxnDialog(wxWindow* parent, AppContext& ctx, tf::Id account, tf::InvAction action, tf::Id security, tf::Id editTxn)
        : ModalCard(parent, "Investment transaction", {}, kCardW), ctx_(ctx), acct_(account), edit_(editTxn) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        std::optional<tf::InvTxn> existing;
        if (edit_) existing = tf::invTxn(L, edit_, acct_);
        if (existing) {
            action = existing->action;
            security = existing->securityId;
        }

        strip_ = new ActionStrip(B);
        Content()->Add(strip_, 0, wxBOTTOM, 20);

        auto* cols = new wxBoxSizer(wxHORIZONTAL);
        auto* grid = new wxFlexGridSizer(2, 12, 14);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s);
            l->SetMinSize(wxSize(kLabelW, -1));
            grid->Add(l, 0, wxTOP, 9);
            return l;
        };
        auto field = [&](wxTextCtrl* t, int w) {
            t->SetMinSize(wxSize(w, -1));
            return t;
        };

        // direction (transfer in/out, add/remove shares)
        dirLabel_ = label("&Direction");
        dir_ = new PickerBox(B, "Direction");
        // as wide as its longest label (text padding + chevron), so none is cut off
        dir_->SetMinSize(wxSize(std::max(220, textWidth(dir_, theme::font(Font::Body), {kTransferIn, kTransferOut, kSharesIn, kSharesOut}) + 12 + 34 + 6), 36));
        grid->Add(dir_, 0);

        // security
        secLabel_ = label("&Security");
        auto* secCol = new wxBoxSizer(wxVERTICAL);
        auto* secRow = new wxBoxSizer(wxHORIZONTAL);
        symbol_ = field(B->AddText({}, 0, "Symbol, e.g. AAPL"), 132);
        secRow->Add(symbol_, 0, wxALL, FormPanel::kFieldPad);
        // the security's name, type and shares held: whatever room the row leaves (the form keeps
        // its width while a symbol is typed)
        secNote_ = fixedNote(B, c.textMuted, theme::font(Font::Body), 40);
        secRow->Add(secNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        secCol->Add(secRow, 0, wxEXPAND);
        newRow_ = new wxBoxSizer(wxHORIZONTAL);
        newName_ = B->AddText({}, 0, "Security name, e.g. Apple Inc.");
        newName_->SetName("New security name");
        newRow_->Add(newName_, 1, wxALL, FormPanel::kFieldPad);
        newType_ = new PickerBox(B, "New security type");
        newType_->SetMinSize(wxSize(132, 36));
        std::vector<wxString> types;
        for (int i = 0; i <= 4; ++i) types.push_back(theme::u8(tf::securityTypeName(static_cast<tf::SecurityType>(i))));
        newType_->SetItems(types, 0);
        newRow_->Add(newType_, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, 10);
        secCol->Add(newRow_, 0, wxEXPAND | wxTOP, 4);
        grid->Add(secCol, 1, wxEXPAND);

        // transfer account
        otherLabel_ = label("&From");
        other_ = new PickerBox(B, "Other account");
        other_->SetMinSize(wxSize(300, 36));
        grid->Add(other_, 0);

        // shares and price
        sharesLabel_ = label("Sh&ares");
        auto* spRow = new wxBoxSizer(wxHORIZONTAL);
        shares_ = field(B->AddText({}, wxTE_RIGHT, "0"), 112);
        spRow->Add(shares_, 0, wxALL, FormPanel::kFieldPad);
        priceLabel_ = B->AddLabel("&Price", false);
        spRow->Add(priceLabel_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 10);
        price_ = field(B->AddText({}, wxTE_RIGHT, "0.00"), 112);
        price_->SetName("Price per share");
        spRow->Add(price_, 0, wxALL, FormPanel::kFieldPad);
        priceNote_ = fixedNote(B, c.textMuted, theme::font(Font::Small), textWidth(B, theme::font(Font::Small), {"last 99,999.99 on 12/31/2026"}));
        spRow->Add(priceNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        grid->Add(spRow, 1, wxEXPAND);

        // amount (dividend, interest, fee, transfer, reinvest, add-shares basis)
        amountLabel_ = label("A&mount");
        auto* amRow = new wxBoxSizer(wxHORIZONTAL);
        amount_ = field(B->AddText({}, wxTE_RIGHT, "0.00"), 132);
        amRow->Add(amount_, 0, wxALL, FormPanel::kFieldPad);
        amountNote_ = fixedNote(B, c.textMuted, theme::font(Font::Small),
                                textWidth(B, theme::font(Font::Small), {kAmountNoteAdd, "reinvested in new shares", "paid into cash"}));
        amRow->Add(amountNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        grid->Add(amRow, 1, wxEXPAND);

        // commission
        commLabel_ = label("&Commission");
        auto* cmRow = new wxBoxSizer(wxHORIZONTAL);
        comm_ = field(B->AddText({}, wxTE_RIGHT, "0.00"), 112);
        cmRow->Add(comm_, 0, wxALL, FormPanel::kFieldPad);
        commNote_ = fixedNote(B, c.textMuted, theme::font(Font::Small),
                              textWidth(B, theme::font(Font::Small), {"added to the cost basis", "deducted from the proceeds"}));
        cmRow->Add(commNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        grid->Add(cmRow, 1, wxEXPAND);

        // split ratio
        ratioLabel_ = label("&Ratio");
        auto* rtRow = new wxBoxSizer(wxHORIZONTAL);
        num_ = field(B->AddText("2", wxTE_RIGHT), 56);
        num_->SetName("New shares");
        rtRow->Add(num_, 0, wxALL, FormPanel::kFieldPad);
        auto* forL = B->AddLabel("new shares for every", true);
        rtRow->Add(forL, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        den_ = field(B->AddText("1", wxTE_RIGHT), 56);
        den_->SetName("Old shares");
        rtRow->Add(den_, 0, wxALL, FormPanel::kFieldPad);
        auto* heldL = B->AddLabel("held", true);
        rtRow->Add(heldL, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        ratioExtras_ = {forL, heldL};
        grid->Add(rtRow, 1, wxEXPAND);

        // lot
        lotLabel_ = label("&Lot");
        lot_ = new PickerBox(B, "Lot to sell from");
        lot_->SetMinSize(wxSize(330, 36));
        grid->Add(lot_, 0);

        // date
        label("&Date");
        auto* dtRow = new wxBoxSizer(wxHORIZONTAL);
        date_ = field(B->AddText(theme::date(startDate(ctx_)), 0, "mm/dd/yyyy"), 112);
        dateField_ = DateField::Attach(date_, ctx_);
        dtRow->Add(date_, 0, wxALL, FormPanel::kFieldPad);
        grid->Add(dtRow, 1, wxEXPAND);

        // memo
        label("M&emo");
        memo_ = B->AddText({}, 0, "Optional");
        grid->Add(memo_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);

        auto* left = new wxBoxSizer(wxVERTICAL);
        left->Add(grid, 0, wxEXPAND);
        msg_ = B->AddNote({}, c.negative);
        msg_->SetFont(theme::font(Font::Body));
        msg_->Hide();
        left->AddSpacer(14);
        left->Add(msg_, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
        // every row is still shown: the widest of them fixes the column, so neither typing a symbol
        // nor switching the action changes the form's width (notes are fixed width, see fixedNote)
        leftW_ = std::max(kCardW - 56 - kSummaryW - 26, grid->CalcMin().x);
        left->SetMinSize(wxSize(leftW_, -1));
        cols->Add(left, 1, wxEXPAND);
        summary_ = new SummaryPanel(B);
        cols->Add(summary_, 0, wxEXPAND | wxLEFT, 26);
        Content()->Add(cols, 0, wxEXPAND);

        if (edit_) {
            auto* del = new FlatButton(B, "Delete transaction", ButtonStyle::Danger);
            del->onClick = [this] { deleteRequested_ = true; Cancel(); };
            FooterLeft()->Add(del, 0);
        }
        // a trade confirmation or statement: the transaction being edited opens its attachments; a
        // new one keeps the chosen files and attaches them when it is saved
        attach_ = new FlatButton(B, L"Attach 26", ButtonStyle::Ghost);
        attach_->SetAccessibleName("Attach a confirmation or statement");
        attach_->onClick = [this] {
            if (edit_) {
                attachui::ShowViewer(this, ctx_, edit_);
            } else {
                wxArrayString paths;
                if (attachui::ChooseFiles(this, ctx_, paths)) {
                    wxString err;
                    for (auto& r : attachui::RecordsFromPaths(ctx_, tf::kNoId, paths, &err)) pending_.push_back(std::move(r));
                }
            }
            SyncAttachLabel();
        };
        FooterLeft()->Add(attach_, 0, wxLEFT, edit_ ? 8 : 0);
        SyncAttachLabel();
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, "Buy", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        // transfer targets: open cash-like accounts outside this investment account
        for (auto& a : L.accounts()) {
            if (a.hidden || a.parentId == tf::kNoId || a.id == acct_ || tf::isSecurityAccount(a)) continue;
            if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability && a.type != tf::AccountType::Equity) continue;
            if (!L.children(a.id).empty() && !tf::isInvestmentAccount(a)) continue;
            otherIds_.push_back(a.id);
            otherLabels_.push_back(pathLabel(a.fullName));
        }
        int otherSel = -1;
        for (size_t i = 0; i < otherIds_.size(); ++i) {
            auto* a = L.account(otherIds_[i]);
            if (otherSel < 0 && a && a->kind == tf::AccountKind::Bank) otherSel = static_cast<int>(i);
        }
        other_->SetItems(otherLabels_, otherSel);

        // symbols for completion
        wxArrayString syms;
        for (auto& s : tf::securities(L)) syms.Add(theme::u8(s.symbol));
        if (!ctx_.screenshotMode) symbol_->AutoComplete(syms);

        // initial values
        strip_->SetValue(tabOf(action));
        SetDirectionItems(action);
        if (auto s = tf::security(L, security)) symbol_->ChangeValue(theme::u8(s->symbol));
        if (existing) Fill(*existing);
        if (edit_) strip_->LockTo(false);
        OnSymbolChanged(!existing);
        SyncVisibility();

        strip_->onChange = [this] {
            SetDirectionItems(CurrentAction());
            SyncVisibility();
            OnSymbolChanged(true);
            Revalidate();
        };
        dir_->onChange = [this](int) {
            SyncVisibility();
            Revalidate();
        };
        other_->onChange = [this](int) { Revalidate(); };
        lot_->onChange = [this](int) { Revalidate(); };
        newType_->onChange = [this](int) { Revalidate(); };
        symbol_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            OnSymbolChanged(true);
            Revalidate();
        });
        for (wxTextCtrl* t : {shares_, amount_, comm_, num_, den_, date_, memo_, newName_})
            t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        price_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            if (!filling_) priceTouched_ = true;
            Revalidate();
        });
        for (wxTextCtrl* t : {amount_, comm_}) {
            t->Bind(wxEVT_KILL_FOCUS, [t](wxFocusEvent& e) {
                if (auto m = tf::Money::parse(theme::s8(t->GetValue())); m && !t->GetValue().empty()) t->ChangeValue(theme::money(*m));
                e.Skip();
            });
        }
        price_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            if (auto p = tf::parsePrice(theme::s8(price_->GetValue())); p && !price_->GetValue().empty()) {
                filling_ = true;
                price_->ChangeValue(priceText(*p));
                filling_ = false;
            }
            e.Skip();
        });
        Revalidate();
        wxWindow* first = CurrentAction() == tf::InvAction::TransferIn || CurrentAction() == tf::InvAction::TransferOut ||
                                  CurrentAction() == tf::InvAction::Interest || CurrentAction() == tf::InvAction::Fee
                              ? static_cast<wxWindow*>(amount_)
                              : symbol_->GetValue().empty() || !tf::actionUsesSecurity(CurrentAction()) ? static_cast<wxWindow*>(symbol_)
                              : CurrentAction() == tf::InvAction::Dividend ? static_cast<wxWindow*>(amount_)
                              : CurrentAction() == tf::InvAction::Split ? static_cast<wxWindow*>(num_)
                                                                          : static_cast<wxWindow*>(shares_);
        if (edit_) first = date_;
        if (!first->IsShown()) first = date_;
        initialFocus = first;
        first->SetFocus();
    }

    bool DeleteRequested() const { return deleteRequested_; }
    tf::Id Saved() const { return saved_; }
    wxString Done() const { return done_; }

    // screenshot: fill fields directly
    void SetFields(const wxString& sym, const wxString& shares, const wxString& price, const wxString& comm, const wxString& date) {
        symbol_->SetValue(sym);
        shares_->ChangeValue(shares);
        filling_ = true;
        price_->ChangeValue(price);
        filling_ = false;
        priceTouched_ = true;
        comm_->ChangeValue(comm);
        date_->SetValue(date);
    }
    wxTextCtrl* DateCtrl() { return date_; }
    DateField* DateCalendar() { return dateField_; }
    wxTextCtrl* CommCtrl() { return comm_; }
    wxTextCtrl* PriceCtrl() { return price_; }

private:
    tf::InvAction CurrentAction() const {
        switch (strip_->Value()) {
            case Tab::Buy: return tf::InvAction::Buy;
            case Tab::Sell: return tf::InvAction::Sell;
            case Tab::Dividend: return tf::InvAction::Dividend;
            case Tab::Reinvest: return tf::InvAction::Reinvest;
            case Tab::Interest: return tf::InvAction::Interest;
            case Tab::Fee: return tf::InvAction::Fee;
            case Tab::Transfer: return dir_->Selection() == 1 ? tf::InvAction::TransferOut : tf::InvAction::TransferIn;
            case Tab::Shares: return dir_->Selection() == 1 ? tf::InvAction::RemoveShares : tf::InvAction::AddShares;
            case Tab::Split: return tf::InvAction::Split;
        }
        return tf::InvAction::Buy;
    }

    void SetDirectionItems(tf::InvAction a) {
        Tab t = tabOf(a);
        if (t == Tab::Transfer) dir_->SetItems({kTransferIn, kTransferOut}, a == tf::InvAction::TransferOut ? 1 : 0);
        else if (t == Tab::Shares) dir_->SetItems({kSharesIn, kSharesOut}, a == tf::InvAction::RemoveShares ? 1 : 0);
        else dir_->SetItems({}, -1);
    }

    void Fill(const tf::InvTxn& t) {
        filling_ = true;
        if (t.qty) shares_->ChangeValue(qtyText(t.qty));
        if (t.price) price_->ChangeValue(priceText(t.price));
        priceTouched_ = t.price != 0;
        if (!t.commission.isZero()) comm_->ChangeValue(theme::money(t.commission));
        if (!t.amount.isZero()) amount_->ChangeValue(theme::money(t.amount));
        if (t.splitNum) num_->ChangeValue(wxString::Format("%lld", static_cast<long long>(t.splitNum)));
        if (t.splitDen) den_->ChangeValue(wxString::Format("%lld", static_cast<long long>(t.splitDen)));
        date_->ChangeValue(theme::date(t.date));
        memo_->ChangeValue(theme::u8(t.memo));
        for (size_t i = 0; i < otherIds_.size(); ++i)
            if (otherIds_[i] == t.otherAccountId) other_->SetSelection(static_cast<int>(i));
        lotWanted_ = t.lotTxnId;
        filling_ = false;
    }

    void SyncVisibility() {
        tf::InvAction a = CurrentAction();
        Tab tab = strip_->Value();
        bool dir = tab == Tab::Transfer || tab == Tab::Shares;
        bool sec = tf::actionUsesSecurity(a);
        bool shares = tf::actionUsesShares(a);
        bool price = a == tf::InvAction::Buy || a == tf::InvAction::Sell || a == tf::InvAction::Reinvest || a == tf::InvAction::AddShares;
        bool amount = a == tf::InvAction::Dividend || a == tf::InvAction::Reinvest || a == tf::InvAction::Interest ||
                      a == tf::InvAction::Fee || a == tf::InvAction::TransferIn || a == tf::InvAction::TransferOut ||
                      a == tf::InvAction::AddShares;
        bool comm = a == tf::InvAction::Buy || a == tf::InvAction::Sell;
        bool transfer = a == tf::InvAction::TransferIn || a == tf::InvAction::TransferOut;
        bool split = a == tf::InvAction::Split;
        bool lot = tf::isDisposal(a);
        dirLabel_->Show(dir);
        dir_->Show(dir);
        secLabel_->Show(sec);
        symbol_->Show(sec);
        secNote_->Show(sec);
        otherLabel_->Show(transfer);
        other_->Show(transfer);
        otherLabel_->SetLabel(a == tf::InvAction::TransferOut ? "&To" : "&From");
        sharesLabel_->Show(shares);
        shares_->Show(shares);
        priceLabel_->Show(price);
        price_->Show(price);
        priceNote_->Show(price);
        amountLabel_->Show(amount);
        amount_->Show(amount);
        amountNote_->Show(amount);
        amountLabel_->SetLabel(a == tf::InvAction::AddShares ? "Cost &basis" : a == tf::InvAction::Reinvest ? "Divide&nd" : "A&mount");
        amountNote_->SetLabel(a == tf::InvAction::AddShares ? kAmountNoteAdd
                              : a == tf::InvAction::Reinvest ? wxString("reinvested in new shares")
                              : a == tf::InvAction::Dividend ? wxString("paid into cash")
                                                             : wxString());
        if (a == tf::InvAction::Reinvest) sharesLabel_->SetLabel("Sh&ares bought");
        else sharesLabel_->SetLabel("Sh&ares");
        commLabel_->Show(comm);
        comm_->Show(comm);
        commNote_->Show(comm);
        commNote_->SetLabel(a == tf::InvAction::Buy ? "added to the cost basis" : "deducted from the proceeds");
        ratioLabel_->Show(split);
        num_->Show(split);
        den_->Show(split);
        for (auto* w : ratioExtras_) w->Show(split);
        lotLabel_->Show(lot);
        lot_->Show(lot);
        if (!sec) { newRow_->ShowItems(false); }
        const wchar_t* verb = nullptr;
        switch (a) {
            case tf::InvAction::Buy: verb = L"Buy"; break;
            case tf::InvAction::Sell: verb = L"Sell"; break;
            case tf::InvAction::Dividend: verb = L"Record dividend"; break;
            case tf::InvAction::Reinvest: verb = L"Reinvest"; break;
            case tf::InvAction::Interest: verb = L"Record interest"; break;
            case tf::InvAction::Fee: verb = L"Record fee"; break;
            case tf::InvAction::TransferIn:
            case tf::InvAction::TransferOut: verb = L"Transfer"; break;
            case tf::InvAction::AddShares: verb = L"Add shares"; break;
            case tf::InvAction::RemoveShares: verb = L"Remove shares"; break;
            case tf::InvAction::Split: verb = L"Record split"; break;
        }
        verb_ = edit_ ? wxString("Save changes") : wxString(verb);
        auto* acct = ctx_.ledger->account(acct_);
        wxString heading = edit_ ? "Edit " + wxString(tf::invActionName(a)).Lower() : wxString(tf::invActionName(a));
        if (a == tf::InvAction::Dividend && !edit_) heading = "Dividend";
        SetHeading(heading, acct ? theme::u8(acct->name) + wxString(L"  \x00B7  cash ") + theme::money(ctx_.ledger->balance(acct_, std::nullopt, false))
                                 : wxString());
        Body()->Layout();
        if (IsShown()) { Refit(); Body()->Refresh(); }
    }

    void OnSymbolChanged(bool prefill) {
        auto& L = *ctx_.ledger;
        wxString sym = symbol_->GetValue().Strip(wxString::both).Upper();
        tf::InvAction a = CurrentAction();
        auto sec = sym.empty() ? std::nullopt : tf::findSecurity(L, theme::s8(sym));
        secId_ = sec ? sec->id : tf::kNoId;
        bool isNew = !sym.empty() && !sec && tf::actionUsesSecurity(a);
        bool canCreate = a == tf::InvAction::Buy || a == tf::InvAction::AddShares;
        newRow_->ShowItems(isNew && canCreate);
        wxString note;
        if (sec) {
            int64_t held = 0;
            if (auto h = tf::findHoldingAccount(L, acct_, sec->id)) {
                auto st = L.db().prepare("SELECT COALESCE(SUM(quantity),0) FROM splits WHERE account_id=?");
                st.bind(1, *h);
                st.step();
                held = st.i64(0);
            }
            note = FitSecurityNote(theme::u8(sec->name), theme::u8(tf::securityTypeName(sec->type)),
                                   held ? qtyText(held) + " held" : wxString("none held"));
            auto lp = tf::latestPrice(L, sec->id);
            if (prefill && lp && !priceTouched_ && (a == tf::InvAction::Buy || a == tf::InvAction::Sell || a == tf::InvAction::Reinvest)) {
                filling_ = true;
                price_->ChangeValue(priceText(lp->price));
                filling_ = false;
            }
            if (lp) priceNote_->SetLabel("last " + priceText(lp->price) + " on " + theme::date(lp->date));
            else priceNote_->SetLabel("");
        } else if (isNew && canCreate) {
            auto known = tf::lookupTicker(theme::s8(sym));
            note = known ? wxString("New security, name and type filled in") : wxString("New security: enter its name");
            if (lastLookup_ != sym) {
                lastLookup_ = sym;
                newName_->ChangeValue(known ? theme::u8(known->name) : wxString());
                newType_->SetSelection(known ? static_cast<int>(known->type) : 0);
            }
            priceNote_->SetLabel("");
        } else if (isNew) {
            note = "Not held in this account";
            priceNote_->SetLabel("");
        } else {
            priceNote_->SetLabel("");
        }
        secNote_->SetLabel(note);
        Body()->Layout();
        if (IsShown()) Refit();
    }

    // "Name, Type, 10 held" (dot-separated) in the room beside the symbol (the form does not
    // widen): the type goes first, then the name is shortened; the shares held always show.
    wxString FitSecurityNote(const wxString& name, const wxString& type, const wxString& held) const {
        const wxString dot(L"  \x00B7  ");
        int room = secNote_->GetSize().x;
        if (room < 60) room = leftW_ - (kLabelW + 12) - (symbol_->GetMinSize().x + 2 * FormPanel::kFieldPad) - 8;
        wxClientDC dc(secNote_);
        dc.SetFont(secNote_->GetFont());
        wxString full = name + dot + type + dot + held;
        if (dc.GetTextExtent(full).x <= room) return full;
        wxString tail = dot + held;
        if (dc.GetTextExtent(name + tail).x <= room) return name + tail;
        return wxControl::Ellipsize(name, dc, wxELLIPSIZE_END, std::max(20, room - dc.GetTextExtent(tail).x)) + tail;
    }

    struct Gathered {
        tf::InvTxn t;
        bool isNewSecurity = false;
        tf::Security newSec;
        wxString parseError;   // a field holds something that is not a number/date
        wxWindow* errField = nullptr;
        bool incomplete = false;  // required field still empty
    };

    Gathered Gather() const {
        Gathered g;
        auto& t = g.t;
        t.txnId = edit_;
        t.accountId = acct_;
        t.action = CurrentAction();
        t.date = parseDate(date_->GetValue());
        t.memo = theme::s8(memo_->GetValue().Strip(wxString::both));
        auto fail = [&](wxWindow* w, const wxString& why) {
            if (g.parseError.empty()) { g.parseError = why; g.errField = w; }
        };
        if (!date_->GetValue().Strip(wxString::both).empty() && !t.date.valid()) fail(date_, "Enter the date as mm/dd/yyyy.");
        if (date_->GetValue().Strip(wxString::both).empty()) g.incomplete = true;
        if (tf::actionUsesSecurity(t.action)) {
            wxString sym = symbol_->GetValue().Strip(wxString::both);
            if (sym.empty()) g.incomplete = true;
            t.securityId = secId_;
            if (secId_ == tf::kNoId && !sym.empty()) {
                g.isNewSecurity = true;
                g.newSec.symbol = theme::s8(sym.Upper());
                g.newSec.name = theme::s8(newName_->GetValue().Strip(wxString::both));
                g.newSec.type = static_cast<tf::SecurityType>(std::max(0, newType_->Selection()));
                t.newSymbol = g.newSec.symbol;
            }
        }
        auto qty = [&](wxTextCtrl* f, int64_t& out, bool required) {
            wxString v = f->GetValue().Strip(wxString::both);
            if (v.empty()) { if (required) g.incomplete = true; return; }
            auto q = tf::parseQty(theme::s8(v));
            if (!q || *q < 0) fail(f, "Enter a number like 10 or 2.5.");
            else out = *q;
        };
        auto money = [&](wxTextCtrl* f, tf::Money& out, bool required) {
            wxString v = f->GetValue().Strip(wxString::both);
            if (v.empty()) { if (required) g.incomplete = true; return; }
            auto m = tf::Money::parse(theme::s8(v));
            if (!m || m->isNegative()) fail(f, "Enter an amount like 1,250.00.");
            else out = *m;
        };
        switch (t.action) {
            case tf::InvAction::Buy:
            case tf::InvAction::Sell:
                qty(shares_, t.qty, true);
                qty(price_, t.price, true);
                money(comm_, t.commission, false);
                break;
            case tf::InvAction::Reinvest:
                money(amount_, t.amount, true);
                qty(price_, t.price, false);
                qty(shares_, t.qty, false);
                if (t.qty == 0 && t.price == 0) g.incomplete = true;
                break;
            case tf::InvAction::AddShares:
                qty(shares_, t.qty, true);
                qty(price_, t.price, false);
                money(amount_, t.amount, false);
                break;
            case tf::InvAction::RemoveShares: qty(shares_, t.qty, true); break;
            case tf::InvAction::Split: {
                long long n = 0, d = 0;
                if (!num_->GetValue().ToLongLong(&n) || n <= 0) fail(num_, "Enter whole numbers, e.g. 2 for 1.");
                if (!den_->GetValue().ToLongLong(&d) || d <= 0) fail(den_, "Enter whole numbers, e.g. 2 for 1.");
                t.splitNum = n;
                t.splitDen = d;
                break;
            }
            default: money(amount_, t.amount, true); break;
        }
        if (t.action == tf::InvAction::TransferIn || t.action == tf::InvAction::TransferOut) {
            int s = other_->Selection();
            if (s >= 0 && s < static_cast<int>(otherIds_.size())) t.otherAccountId = otherIds_[s];
            else g.incomplete = true;
        }
        if (tf::isDisposal(t.action)) {
            int s = lot_->Selection();
            if (s > 0 && s - 1 < static_cast<int>(lotIds_.size())) t.lotTxnId = lotIds_[s - 1];
        }
        return g;
    }

    void RefreshLots(const tf::InvPreview& p) {
        // lots on that date, from a FIFO preview (so the list does not depend on the chosen lot)
        std::vector<tf::Id> ids;
        for (auto& l : p.lotsAvailable) ids.push_back(l.txnId);
        if (ids == lotIds_ && lot_->Count() == ids.size() + 1 && lotFirstPicked_ == p.lotsPicked && lotFirstMethod_ == static_cast<int>(p.lotMethod)) return;
        lotFirstPicked_ = p.lotsPicked;
        lotFirstMethod_ = static_cast<int>(p.lotMethod);
        tf::Id keep = lot_->Selection() > 0 && lot_->Selection() - 1 < static_cast<int>(lotIds_.size()) ? lotIds_[lot_->Selection() - 1] : lotWanted_;
        lotIds_ = ids;
        // the first item is how the sale chooses when no lot is picked: the account's method (or, for
        // an edit, the sale's own; hand-picked lots are kept while the shares still match)
        wxString first;
        if (p.lotsPicked) first = wxString(L"Lots chosen on the Lots screen (kept)");
        else switch (p.lotMethod) {
            case tf::LotMethod::LIFO: first = L"Last in, first out (newest shares first)"; break;
            case tf::LotMethod::HighestCost: first = L"Highest cost first (smallest gain)"; break;
            case tf::LotMethod::LowestCost: first = L"Lowest cost first (largest gain)"; break;
            default: first = L"First in, first out (oldest shares first)"; break;
        }
        std::vector<wxString> items{first};
        int sel = 0;
        for (size_t i = 0; i < p.lotsAvailable.size(); ++i) {
            auto& l = p.lotsAvailable[i];
            items.push_back(wxString::Format(L"%s  \x00B7  %s sh  \x00B7  cost %s (%s/sh)", theme::date(l.date), qtyText(l.qty),
                                             theme::money(l.cost), priceText(tf::priceOf(l.cost, l.qty))));
            if (l.txnId == keep) sel = static_cast<int>(i) + 1;
        }
        lot_->SetItems(items, sel);
    }

    // Live: preview, summary, messages, primary label. True when it can be saved.
    bool Revalidate(bool showAll = false) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        if (showAll) showAll_ = true;
        Gathered g = Gather();
        tf::InvPreview p;
        bool ok = false;
        wxString msg;
        bool warn = false;
        if (!g.parseError.empty()) {
            msg = g.parseError;
        } else {
            p = tf::previewInvTxn(L, g.t);
            if (tf::isDisposal(g.t.action)) {
                tf::InvTxn fifo = g.t;
                fifo.lotTxnId = tf::kNoId;
                RefreshLots(fifo.lotTxnId == g.t.lotTxnId ? p : tf::previewInvTxn(L, fifo));
            }
            if (!p.ok()) msg = theme::u8(p.error);
            else if (g.isNewSecurity && g.t.action != tf::InvAction::Buy && g.t.action != tf::InvAction::AddShares) msg = "No security with that symbol is held here.";
            else if (g.isNewSecurity) {
                auto why = tf::validateSecurity(L, g.newSec);
                if (!why.empty()) msg = theme::u8(why);
            }
            if (msg.empty()) {
                ok = true;
                if (!p.warning.empty()) { msg = theme::u8(p.warning); warn = true; }
                // an edit that takes away the shares behind a later dividend: allowed (the books
                // balance), but said first
                if (edit_) {
                    auto orphans = tf::incomeOrphanedBy(L, g.t);
                    if (!orphans.empty()) {
                        wxString o = "This leaves " + orphanText(orphans) + " with no " + orphanSymbols(orphans) +
                                     " shares held on " + (orphans.size() == 1 ? "its date" : "their dates") + ".";
                        msg = msg.empty() ? o : msg + "\n" + o;
                        warn = true;
                    }
                }
            }
        }
        for (wxTextCtrl* t : {shares_, price_, amount_, comm_, num_, den_, date_}) Body()->SetError(t, false);
        bool hide = !ok && g.incomplete && !showAll_ && g.parseError.empty();
        if (g.errField) Body()->SetError(g.errField, true);
        msg_->SetLabel(hide ? wxString() : (warn ? wxString(L"\x26A0  ") : wxString()) + msg);
        msg_->SetForegroundColour(warn ? theme::blend(c.warning, c.text, 0.3) : c.negative);
        msg_->Wrap(leftW_ - 2 * (FormPanel::kFieldPad + 4));
        msg_->Show(!hide && !msg.empty());
        BuildSummary(g, p, ok || (p.ok() && g.parseError.empty()));
        primary_->SetLabelText(warn ? verb_ + " anyway" : verb_);
        primary_->SetAccessibleName(warn ? verb_ + " anyway: " + msg : verb_);
        primary_->SetEnabledLook(ok);
        FooterRight()->Layout();
        preview_ = p;
        gathered_ = g;
        Body()->Layout();
        if (IsShown()) Refit();
        Body()->Refresh();
        return ok;
    }

    void BuildSummary(const Gathered& g, const tf::InvPreview& p, bool valid) {
        auto& L = *ctx_.ledger;
        const auto& t = g.t;
        std::vector<SumLine> s;
        wxString sym = g.isNewSecurity ? theme::u8(g.newSec.symbol) : wxString();
        if (auto sec = tf::security(L, t.securityId)) sym = theme::u8(sec->symbol);
        auto cashLine = [&] {
            s.push_back({"Cash", theme::money(p.cashBefore) + wxString(L"  \x2192  ") + theme::money(p.cashAfter), {},
                         p.cashAfter.isNegative() ? SumLine::Loss : SumLine::Normal});
        };
        auto sharesLine = [&] {
            s.push_back({sym + " shares", qtyText(p.sharesBefore) + wxString(L"  \x2192  ") + qtyText(p.sharesAfter)});
        };
        // A sale splits a lot's cost by shares, rounded to the cent, so the basis sold and the basis
        // left can differ by a cent (752.48 sold, 752.47 left of 1,504.95): show what stays, which
        // is what the holdings table will say.
        auto basisLine = [&] {
            tf::Money held;
            for (auto& l : p.lotsAvailable) held += l.cost;
            s.push_back({sym + " cost basis", theme::money(held) + wxString(L"  \x2192  ") + theme::money(held - p.basis)});
        };
        if (!valid) {
            s.push_back({"Fill in the form to see what will be recorded.", "", "", SumLine::Muted});
            summary_->Set(s, {}, "Summary");
            return;
        }
        switch (t.action) {
            case tf::InvAction::Buy:
                s.push_back({qtyText(t.qty) + wxString(L" \x00D7 ") + priceText(t.price), theme::money(p.gross)});
                s.push_back({"Commission", theme::money(t.commission)});
                s.push_back({"Total cost", theme::money(p.basis), "paid from cash", SumLine::Bold});
                s.push_back({"", "", "", SumLine::Rule});
                cashLine();
                sharesLine();
                s.push_back({"Cost basis", theme::money(p.basis), priceText(tf::priceOf(p.basis, t.qty)) + " a share, commission included"});
                break;
            case tf::InvAction::Sell: {
                s.push_back({"Proceeds " + qtyText(t.qty) + wxString(L" \x00D7 ") + priceText(t.price), theme::money(p.gross)});
                s.push_back({"Commission", t.commission.isZero() ? wxString("0.00") : wxString(L"\x2212") + theme::money(t.commission)});
                s.push_back({"Net proceeds", theme::money(p.gross - t.commission), "into cash", SumLine::Bold});
                wxString lots;
                for (auto& l : p.lotsUsed) {
                    if (!lots.empty()) lots += ", ";
                    lots += qtyText(l.qty) + " sh bought " + theme::date(l.date);
                }
                s.push_back({t.lotTxnId ? wxString("Cost basis, chosen lot")
                             : p.lotsPicked ? wxString("Cost basis, chosen lots")
                                            : "Cost basis, " + theme::u8(tf::lotMethodShort(p.lotMethod)),
                             wxString(L"\x2212") + theme::money(p.basis), lots});
                double pct = p.basis.cents ? 100.0 * static_cast<double>(p.gain.cents) / static_cast<double>(p.basis.cents) : 0.0;
                s.push_back({p.gain.cents < 0 ? "Realized loss" : "Realized gain", theme::moneySigned(p.gain),
                             wxString::Format("%+.1f%% on cost", pct) + wxString(L"  \x00B7  to Income") + kSep + "Capital Gains",
                             p.gain.cents < 0 ? SumLine::Loss : SumLine::Gain});
                s.push_back({"", "", "", SumLine::Rule});
                cashLine();
                sharesLine();
                basisLine();
                break;
            }
            case tf::InvAction::Dividend:
            case tf::InvAction::Interest:
                s.push_back({t.action == tf::InvAction::Dividend ? (sym.empty() ? wxString("Dividend") : sym + " dividend") : wxString("Interest"),
                             theme::money(t.amount), wxString("to Income") + kSep + (t.action == tf::InvAction::Dividend ? "Dividends" : "Interest"),
                             SumLine::Gain});
                s.push_back({"", "", "", SumLine::Rule});
                cashLine();
                break;
            case tf::InvAction::Fee:
                s.push_back({"Fee", theme::money(t.amount), wxString("to Expenses") + kSep + "Investment Fees", SumLine::Bold});
                s.push_back({"", "", "", SumLine::Rule});
                cashLine();
                break;
            case tf::InvAction::TransferIn:
            case tf::InvAction::TransferOut: {
                auto* o = L.account(t.otherAccountId);
                s.push_back({t.action == tf::InvAction::TransferIn ? "Transfer in" : "Transfer out", theme::money(t.amount),
                             o ? (t.action == tf::InvAction::TransferIn ? "from " : "to ") + pathLabel(o->fullName) : wxString(), SumLine::Bold});
                s.push_back({"", "", "", SumLine::Rule});
                cashLine();
                break;
            }
            case tf::InvAction::Reinvest: {
                int64_t q = p.sharesAfter - p.sharesBefore;
                s.push_back({"Dividend reinvested", theme::money(t.amount), wxString("from Income") + kSep + "Dividends", SumLine::Gain});
                s.push_back({"Shares bought", qtyText(q), q ? "at " + priceText(tf::priceOf(t.amount, q)) + " a share" : wxString()});
                s.push_back({"", "", "", SumLine::Rule});
                sharesLine();
                s.push_back({"Cost basis added", theme::money(p.basis), "no cash moves"});
                break;
            }
            case tf::InvAction::AddShares:
                s.push_back({"Shares added", qtyText(t.qty)});
                s.push_back({"Cost basis", theme::money(p.basis),
                             t.qty ? priceText(tf::priceOf(p.basis, t.qty)) + wxString(L" a share  \x00B7  no cash moves") : wxString(),
                             SumLine::Bold});
                s.push_back({"", "", "", SumLine::Rule});
                sharesLine();
                break;
            case tf::InvAction::RemoveShares:
                s.push_back({"Shares removed", qtyText(t.qty)});
                s.push_back({"Cost basis, FIFO", theme::money(p.basis), "no cash moves", SumLine::Bold});
                s.push_back({"", "", "", SumLine::Rule});
                sharesLine();
                basisLine();
                break;
            case tf::InvAction::Split:
                s.push_back({wxString::Format("%lld-for-%lld split", static_cast<long long>(t.splitNum), static_cast<long long>(t.splitDen)), ""});
                sharesLine();
                s.push_back({"Cost basis", "unchanged", "each lot's shares scale; its total cost stays"});
                break;
        }
        summary_->Set(s, p.lines, "Summary");
    }

    void Submit() {
        if (!Revalidate(true)) {
            if (gathered_.errField) { gathered_.errField->SetFocus(); }
            return;
        }
        Gathered g = gathered_;
        tf::InvPreview p = preview_;
        wxString err;
        bool edit = edit_ != tf::kNoId;
        wxString sym = g.isNewSecurity ? theme::u8(g.newSec.symbol) : wxString();
        if (auto sec = tf::security(*ctx_.ledger, g.t.securityId)) sym = theme::u8(sec->symbol);
        std::string label = edit ? "Edit Investment Transaction" : std::string(tf::invActionName(g.t.action)) + (sym.empty() ? "" : " " + theme::s8(sym));
        auto savedId = std::make_shared<tf::Id>(edit_);
        bool ok = runOp(this, ctx_, label, [g, edit, savedId](tf::Ledger& l) {
            tf::InvTxn t = g.t;
            t.newSymbol.clear();
            if (g.isNewSecurity) t.securityId = tf::createSecurity(l, g.newSec);
            if (edit) tf::editInvTxn(l, t, true);
            else *savedId = tf::recordInvTxn(l, t, true);
        }, &err);
        if (!ok) {
            msg_->SetLabel(err);
            msg_->SetForegroundColour(colors().negative);
            msg_->Show();
            Body()->Layout();
            Refit();
            return;
        }
        saved_ = *savedId;
        if (!edit && saved_ != tf::kNoId && !pending_.empty()) attachui::Commit(ctx_, saved_, std::move(pending_));
        pending_.clear();
        const auto& t = g.t;
        switch (t.action) {
            case tf::InvAction::Buy:
                done_ = wxString::Format("Bought %s %s for %s.", qtyText(t.qty), sym, theme::money(p.basis));
                break;
            case tf::InvAction::Sell:
                done_ = wxString::Format("Sold %s %s for %s: realized %s %s.", qtyText(t.qty), sym, theme::money(p.gross - t.commission),
                                         p.gain.cents < 0 ? "loss" : "gain", theme::money(p.gain.abs()));
                break;
            default: done_ = theme::u8(p.description) + " recorded."; break;
        }
        if (edit) done_ = "Saved " + theme::u8(p.description) + ".";
        ctx_.lastInvDate = t.date;
        status(ctx_, done_ + "  Ctrl+Z undoes this.");
        Accept();
    }

    AppContext& ctx_;
    tf::Id acct_, edit_;
    tf::Id secId_ = tf::kNoId;
    ActionStrip* strip_ = nullptr;
    wxStaticText *dirLabel_, *secLabel_, *secNote_, *otherLabel_, *sharesLabel_, *priceLabel_, *priceNote_, *amountLabel_,
        *amountNote_, *commLabel_, *commNote_, *ratioLabel_, *lotLabel_, *msg_;
    PickerBox *dir_, *other_, *lot_, *newType_;
    wxTextCtrl *symbol_, *newName_, *shares_, *price_, *amount_, *comm_, *num_, *den_, *date_, *memo_;
    DateField* dateField_ = nullptr;
    wxBoxSizer* newRow_;
    std::vector<wxWindow*> ratioExtras_;
    SummaryPanel* summary_;
    FlatButton* primary_;
    std::vector<tf::Id> otherIds_;
    std::vector<wxString> otherLabels_;
    std::vector<tf::Id> lotIds_;
    bool lotFirstPicked_ = false;
    int lotFirstMethod_ = -1;
    tf::Id lotWanted_ = tf::kNoId;
    tf::Id saved_ = tf::kNoId;
    FlatButton* attach_ = nullptr;
    std::vector<tf::AttachmentRecord> pending_;
    void SyncAttachLabel() {
        int n = edit_ ? static_cast<int>(tf::attachmentsFor(*ctx_.ledger, edit_).size()) : static_cast<int>(pending_.size());
        attach_->SetLabelText(n ? wxString::Format(L"Attachments (%d)\x2026", n) : wxString(L"Attach\x2026"));
        FooterLeft()->Layout();
    }
    int leftW_ = 0;
    wxString verb_ = "Buy", lastLookup_, done_;
    bool priceTouched_ = false, filling_ = false, showAll_ = false, deleteRequested_ = false;
    tf::InvPreview preview_;
    Gathered gathered_;
};

// ---------------------------------------------------------------- confirmation

// "Delete this buy?" with the dividends it would leave without shares; Enter confirms.
class ConfirmCard : public ModalCard {
public:
    ConfirmCard(wxWindow* parent, const wxString& title, const wxString& subtitle, const wxString& text, const wxString& verb)
        : ModalCard(parent, title, subtitle, 600) {
        auto* B = Body();
        auto* t = B->AddLabel(text);
        t->Wrap(600 - 56);
        Content()->Add(t, 0, wxEXPAND | wxBOTTOM, 4);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* ok = new FlatButton(B, verb, ButtonStyle::Danger);
        cancel->onClick = [this] { Cancel(); };
        ok->onClick = [this] { Accept(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Accept(); };
        initialFocus = ok;
    }
};

// ---------------------------------------------------------------- prices

class PricesDialog : public ModalCard {
public:
    PricesDialog(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id focusSec)
        : ModalCard(parent, "Update prices", {}, 720), ctx_(ctx) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        auto port = tf::portfolio(L, account);
        auto* a = L.account(account);
        SetHeading("Update prices", (a ? theme::u8(a->name) + wxString(L"  \x00B7  ") : wxString()) +
                                        "Type the prices that changed; empty ones stay as they are.");
        auto* top = new wxBoxSizer(wxHORIZONTAL);
        top->Add(B->AddLabel("Prices as of &date"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
        date_ = B->AddText(theme::date(startDate(ctx_)), 0, "mm/dd/yyyy");
        date_->SetMinSize(wxSize(112, -1));
        DateField::Attach(date_, ctx_);
        top->Add(date_, 0, wxALL, FormPanel::kFieldPad);
        Content()->Add(top, 0, wxBOTTOM, 10);
        auto* grid = new wxFlexGridSizer(4, 6, 18);
        grid->AddGrowableCol(1, 1);
        for (const char* h : {"SYMBOL", "NAME", "LAST PRICE", "NEW PRICE"}) {
            auto* l = B->AddNote(h, c.textMuted);
            l->SetFont(theme::font(Font::SmallBold));
            grid->Add(l, 0, std::string(h) == "LAST PRICE" || std::string(h) == "NEW PRICE" ? wxALIGN_RIGHT : 0);
        }
        wxTextCtrl* focus = nullptr;
        for (auto& h : port.holdings) {
            auto* sym = B->AddLabel(theme::u8(h.security.symbol));
            sym->SetFont(theme::font(Font::BodyBold));
            grid->Add(sym, 0, wxALIGN_CENTER_VERTICAL);
            auto* nm = B->AddLabel(theme::u8(h.security.name), true);
            grid->Add(nm, 0, wxALIGN_CENTER_VERTICAL);
            auto* last = B->AddLabel(h.priced ? priceText(h.price) + "  on " + theme::date(h.priceDate) : wxString("none"), true);
            grid->Add(last, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            auto* t = B->AddText({}, wxTE_RIGHT, priceText(h.price));
            t->SetName("New price for " + theme::u8(h.security.symbol));
            t->SetMinSize(wxSize(112, -1));
            grid->Add(t, 0, wxALL | wxALIGN_RIGHT, FormPanel::kFieldPad);
            fields_.push_back({h.security.id, h.security.symbol, t});
            if (!focus || h.security.id == focusSec) focus = t;
        }
        if (port.holdings.empty()) Content()->Add(B->AddNote("Nothing is held in this account yet.", c.textMuted), 0, wxBOTTOM, 8);
        Content()->Add(grid, 0, wxEXPAND);
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        Content()->AddSpacer(8);
        Content()->Add(err_, 0, wxEXPAND);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* save = new FlatButton(B, "Save prices", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        save->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };
        initialFocus = focus ? static_cast<wxWindow*>(focus) : date_;
    }

private:
    struct F {
        tf::Id sec;
        std::string sym;
        wxTextCtrl* t;
    };
    void Submit() {
        tf::Date d = parseDate(date_->GetValue());
        if (!d.valid()) return Fail("Enter the date as mm/dd/yyyy.", date_);
        std::vector<std::pair<tf::Id, int64_t>> set;
        wxString names;
        for (auto& f : fields_) {
            wxString v = f.t->GetValue().Strip(wxString::both);
            if (v.empty()) continue;
            auto p = tf::parsePrice(theme::s8(v));
            if (!p || *p <= 0) return Fail("Enter a price above zero for " + theme::u8(f.sym) + ".", f.t);
            set.push_back({f.sec, *p});
            names += (names.empty() ? "" : ", ") + theme::u8(f.sym) + " " + priceText(*p);
        }
        if (set.empty()) { Cancel(); return; }
        wxString err;
        if (!runOp(this, ctx_, set.size() == 1 ? "Update Price" : "Update Prices", [set, d](tf::Ledger& l) {
                for (auto& [s, p] : set) tf::setPrice(l, s, d, p);
            }, &err))
            return Fail(err, nullptr);
        ctx_.lastInvDate = d;
        status(ctx_, "Prices on " + theme::date(d) + ": " + names + ".  Ctrl+Z undoes this.");
        Accept();
    }
    void Fail(const wxString& why, wxWindow* w) {
        err_->SetLabel(why);
        err_->Show();
        if (w) { w->SetFocus(); Body()->SetError(w, true); }
        Body()->Layout();
        Refit();
    }
    AppContext& ctx_;
    wxTextCtrl* date_;
    std::vector<F> fields_;
    wxStaticText* err_;
};

// ---------------------------------------------------------------- security editor

class SecurityDialog : public ModalCard {
public:
    SecurityDialog(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id secId)
        : ModalCard(parent, "Security", {}, 760), ctx_(ctx), sec_(secId) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        auto s = tf::security(L, secId);
        if (!s) return;
        auto port = tf::portfolio(L, account);
        const tf::HoldingInfo* h = nullptr;
        for (auto& x : port.holdings)
            if (x.security.id == secId) h = &x;
        wxString sub = theme::u8(tf::securityTypeName(s->type));
        if (h) sub += wxString(L"  \x00B7  ") + qtyText(h->qty) + wxString(L" shares  \x00B7  value ") + theme::money(h->value) + wxString(L"  \x00B7  cost ") +
                      theme::money(h->cost);
        SetHeading(theme::u8(s->symbol) + wxString(L"  \x00B7  ") + theme::u8(s->name), sub);

        auto* grid = new wxFlexGridSizer(2, 12, 14);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& t) {
            auto* l = B->AddLabel(t);
            l->SetMinSize(wxSize(96, -1));
            grid->Add(l, 0, wxTOP, 9);
        };
        label("S&ymbol");
        symbol_ = B->AddText(theme::u8(s->symbol));
        symbol_->SetMinSize(wxSize(132, -1));
        grid->Add(symbol_, 0, wxALL, FormPanel::kFieldPad);
        label("&Name");
        name_ = B->AddText(theme::u8(s->name));
        grid->Add(name_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label("&Type");
        type_ = new PickerBox(B, "Type");
        std::vector<wxString> types;
        for (int i = 0; i <= 4; ++i) types.push_back(theme::u8(tf::securityTypeName(static_cast<tf::SecurityType>(i))));
        type_->SetItems(types, static_cast<int>(s->type));
        type_->SetMinSize(wxSize(160, 36));
        grid->Add(type_, 0);
        // statement ids (CUSIPs) remembered from imports: later statements with this id come here;
        // Forget (applied on Save, undoable) when one was remembered for the wrong security
        for (auto& rid : tf::rememberedSecurityIds(L, secId)) {
            label("Statement id");
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            auto* t = B->AddLabel(theme::u8(rid.id + "  (" + rid.type + ")"));
            t->SetName("Statement id (" + theme::u8(rid.type) + ")");
            row->Add(t, 0, wxALIGN_CENTER_VERTICAL);
            auto* forget = new FlatButton(B, "Forget", ButtonStyle::Secondary);
            forget->SetName("Forget statement id " + theme::u8(rid.id));
            row->Add(forget, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
            auto* note = B->AddNote("Forgotten when you save: the next statement with this id asks which security it is.", c.textMuted);
            note->Hide();
            row->Add(note, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
            grid->Add(row, 0, wxTOP | wxBOTTOM, 4);
            size_t idx = ids_.size();
            ids_.push_back(rid);
            forget_.push_back(false);
            forget->onClick = [this, idx, forget, note] {
                forget_[idx] = !forget_[idx];
                forget->SetLabelText(forget_[idx] ? "Keep" : "Forget");
                note->Show(forget_[idx]);
                Body()->Layout();
                Refit();
            };
        }
        Content()->Add(grid, 0, wxEXPAND);

        // price history
        Content()->AddSpacer(18);
        auto* ph = B->AddNote("PRICE HISTORY (newest first; manual prices can be removed)", c.textMuted);
        ph->SetFont(theme::font(Font::SmallBold));
        Content()->Add(ph, 0, wxBOTTOM, 6);
        prices_ = new wxListBox(B, wxID_ANY, wxDefaultPosition, wxSize(-1, 150), 0, nullptr, wxLB_SINGLE | wxBORDER_SIMPLE);
        prices_->SetName("Price history");
        prices_->SetFont(theme::font(Font::Body));
        Content()->Add(prices_, 0, wxEXPAND);
        auto* addRow = new wxBoxSizer(wxHORIZONTAL);
        addRow->Add(B->AddLabel("Add a price: &date"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        pdate_ = B->AddText(theme::date(startDate(ctx_)), 0, "mm/dd/yyyy");
        pdate_->SetMinSize(wxSize(104, -1));
        DateField::Attach(pdate_, ctx_);
        addRow->Add(pdate_, 0, wxALL, FormPanel::kFieldPad);
        addRow->Add(B->AddLabel("&price"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        pval_ = B->AddText({}, wxTE_RIGHT, "0.00");
        pval_->SetMinSize(wxSize(104, -1));
        addRow->Add(pval_, 0, wxALL, FormPanel::kFieldPad);
        auto* add = new FlatButton(B, "Add price", ButtonStyle::Secondary);
        add->onClick = [this] { AddPrice(); };
        addRow->Add(add, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
        auto* rem = new FlatButton(B, "Remove selected", ButtonStyle::Danger);
        rem->onClick = [this] { RemovePrice(); };
        addRow->Add(rem, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
        Content()->Add(addRow, 0, wxTOP, 8);
        prices_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_DELETE) RemovePrice();
            else e.Skip();
        });

        // lots
        if (h && !h->lots.empty()) {
            Content()->AddSpacer(16);
            auto* lh = B->AddNote("LOTS HELD (sold first in, first out unless a lot is chosen)", c.textMuted);
            lh->SetFont(theme::font(Font::SmallBold));
            Content()->Add(lh, 0, wxBOTTOM, 4);
            for (auto& l : h->lots) {
                auto* t = B->AddLabel(wxString::Format(L"%s   %s shares   cost %s   (%s a share)", theme::date(l.date), qtyText(l.qty),
                                                       theme::money(l.cost), priceText(tf::priceOf(l.cost, l.qty))),
                                      true);
                Content()->Add(t, 0, wxTOP, 3);
            }
        }
        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        Content()->AddSpacer(8);
        Content()->Add(err_, 0, wxEXPAND);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* save = new FlatButton(B, "Save", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        save->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save, 0, wxLEFT, 8);
        onAccept = [this] {
            if (FindFocus() == pval_ || FindFocus() == pdate_) AddPrice();
            else Submit();
        };
        history_ = tf::priceHistory(L, secId);
        Fill();
        initialFocus = name_;
    }

private:
    void Fill() {
        prices_->Clear();
        for (auto& p : history_) {
            wxString src = p.manual ? wxString("manual") : wxString("from a trade");
            prices_->Append(theme::date(p.date) + "      " + priceText(p.price) + "      " + src);
        }
    }
    void AddPrice() {
        tf::Date d = parseDate(pdate_->GetValue());
        auto p = tf::parsePrice(theme::s8(pval_->GetValue()));
        if (!d.valid()) return Fail("Enter the price date as mm/dd/yyyy.");
        if (!p || *p <= 0) return Fail("Enter a price above zero.");
        history_.erase(std::remove_if(history_.begin(), history_.end(), [&](auto& x) { return x.manual && x.date == d; }), history_.end());
        history_.push_back({d, *p, true, tf::kNoId});
        std::stable_sort(history_.begin(), history_.end(), [](auto& a, auto& b) { return a.date != b.date ? a.date > b.date : a.manual > b.manual; });
        added_[d.ymd] = *p;
        lastAdded_ = d;
        removed_.erase(d.ymd);
        pval_->Clear();
        Fill();
        err_->Hide();
        Body()->Layout();
    }
    void RemovePrice() {
        int i = prices_->GetSelection();
        if (i < 0 || i >= static_cast<int>(history_.size())) return;
        if (!history_[i].manual) return Fail("That price comes from a trade; edit the trade to change it.");
        removed_.insert(history_[i].date.ymd);
        added_.erase(history_[i].date.ymd);
        history_.erase(history_.begin() + i);
        Fill();
        if (!history_.empty()) prices_->SetSelection(std::min(i, static_cast<int>(history_.size()) - 1));
    }
    void Submit() {
        tf::Security s;
        s.id = sec_;
        s.symbol = theme::s8(symbol_->GetValue());
        s.name = theme::s8(name_->GetValue());
        s.type = static_cast<tf::SecurityType>(std::max(0, type_->Selection()));
        if (auto old = tf::security(*ctx_.ledger, sec_)) s.notes = old->notes;
        if (auto why = tf::validateSecurity(*ctx_.ledger, s, sec_); !why.empty()) return Fail(theme::u8(why));
        auto added = added_;
        auto removed = removed_;
        tf::Id id = sec_;
        std::vector<tf::RememberedSecurityId> forget;
        for (size_t i = 0; i < ids_.size(); ++i)
            if (forget_[i]) forget.push_back(ids_[i]);
        wxString err;
        if (!runOp(this, ctx_, "Edit Security", [s, added, removed, id, forget](tf::Ledger& l) {
                tf::updateSecurity(l, s);
                for (int d : removed) tf::deletePrice(l, id, tf::Date(d));
                for (auto& [d, p] : added) tf::setPrice(l, id, tf::Date(d), p);
                for (auto& f : forget) tf::forgetSecurityId(l, id, f);
            }, &err))
            return Fail(err);
        if (lastAdded_.valid() && added_.count(lastAdded_.ymd)) ctx_.lastInvDate = lastAdded_;
        status(ctx_, "Saved " + theme::u8(s.symbol) + ".  Ctrl+Z undoes this.");
        Accept();
    }
    void Fail(const wxString& why) {
        err_->SetLabel(why);
        err_->Show();
        Body()->Layout();
        Refit();
    }
    AppContext& ctx_;
    tf::Id sec_;
    wxTextCtrl *symbol_ = nullptr, *name_ = nullptr, *pdate_ = nullptr, *pval_ = nullptr;
    PickerBox* type_ = nullptr;
    wxListBox* prices_ = nullptr;
    wxStaticText* err_ = nullptr;
    std::vector<tf::PricePoint> history_;
    std::map<int, int64_t> added_;
    std::set<int> removed_;
    tf::Date lastAdded_;
    std::vector<tf::RememberedSecurityId> ids_;  // remembered statement ids
    std::vector<bool> forget_;                   // ...forgotten on Save
};

}  // namespace

bool NewTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::InvAction action, tf::Id securityId, tf::Id* saved) {
    if (saved) *saved = tf::kNoId;
    auto* a = ctx.ledger->account(account);
    if (!a || !tf::isInvestmentAccount(*a)) return false;
    if (a->hidden) {
        wxMessageBox(theme::u8(a->name) + " is closed. Reopen it from Accounts to record transactions.", "Closed account",
                     wxICON_INFORMATION | wxOK, parent);
        return false;
    }
    InvTxnDialog dlg(parent, ctx, account, action, securityId, tf::kNoId);
    bool ok = dlg.RunModal() == wxID_OK;
    if (ok && saved) *saved = dlg.Saved();
    return ok;
}

bool EditTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id txnId) {
    if (!tf::invTxn(*ctx.ledger, txnId, account)) return false;
    bool del = false;
    {
        InvTxnDialog dlg(parent, ctx, account, tf::InvAction::Buy, tf::kNoId, txnId);
        if (dlg.RunModal() == wxID_OK) return true;
        del = dlg.DeleteRequested();
    }
    if (del) return DeleteTransaction(parent, ctx, account, txnId);
    return false;
}

bool DeleteTransaction(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id txnId) {
    auto x = tf::invTxn(*ctx.ledger, txnId, account);
    if (!x) return false;
    auto rows = tf::investmentRegister(*ctx.ledger, account);
    wxString what;
    for (auto& r : rows)
        if (r.txnId == txnId) what = theme::u8(r.description) + " on " + theme::date(r.date);
    // Taking away the shares behind a later dividend is allowed (the books still balance) but is
    // usually a mistake: name them and ask. A deletion that is refused anyway skips the question.
    if (tf::deleteInvTxnRefusal(*ctx.ledger, txnId).empty()) {
        auto orphans = tf::incomeOrphanedByDelete(*ctx.ledger, txnId);
        if (orphans.empty() && !ConfirmDelete(parent, what.empty() ? wxString("this transaction") : what)) return false;
        if (!orphans.empty()) {
            wxString syms = orphanSymbols(orphans);
            wxString text = "Deleting it leaves " + orphanText(orphans) + " with no " + syms + " shares held on " +
                            (orphans.size() == 1 ? "that date" : "those dates") +
                            ". The books still balance; " + wxString(orphans.size() == 1 ? "the dividend just has" : "they just have") +
                            " no shares behind " + (orphans.size() == 1 ? "it" : "them") +
                            ".\n\nDelete it anyway? Ctrl+Z brings it back.";
            ConfirmCard card(parent, "Delete " + what + "?", wxString(orphans.size() == 1 ? "A later dividend depends on it" : "Later dividends depend on it"),
                             text, "Delete anyway");
            if (card.RunModal() != wxID_OK) return false;
        }
    }
    if (!runOp(parent, ctx, "Delete Investment Transaction", [txnId](tf::Ledger& l) { tf::deleteInvTxn(l, txnId); })) return false;
    status(ctx, "Deleted " + what + ".  Ctrl+Z brings it back.");
    return true;
}

bool UpdatePrices(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id focusSecurity) {
    PricesDialog dlg(parent, ctx, account, focusSecurity);
    return dlg.RunModal() == wxID_OK;
}

bool EditSecurity(wxWindow* parent, AppContext& ctx, tf::Id account, tf::Id securityId) {
    if (!tf::security(*ctx.ledger, securityId)) return false;
    SecurityDialog dlg(parent, ctx, account, securityId);
    return dlg.RunModal() == wxID_OK;
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    auto* b = L.findAccount("Assets:Brokerage");
    if (!b) return nullptr;
    if (which == "holding_buy" || which == "holding_buy_calendar") {
        auto* d = new InvTxnDialog(frame, ctx, b->id, tf::InvAction::Buy, tf::kNoId, tf::kNoId);
        d->SetFields("AAPL", "10", "150.00", "4.95", "10/01/2026");
        d->ShowStatic();
        d->Body()->forcedFocus = d->DateCtrl();
        d->DateCtrl()->SetFocus();
        d->DateCtrl()->SetInsertionPointEnd();
        if (which == "holding_buy_calendar") d->CallAfter([d] { d->DateCalendar()->OpenPopup(); });
        return d;
    }
    if (which == "holding_sell") {
        auto aapl = tf::findSecurity(L, "AAPL");
        auto* d = new InvTxnDialog(frame, ctx, b->id, tf::InvAction::Sell, aapl ? aapl->id : tf::kNoId, tf::kNoId);
        d->SetFields("AAPL", "5", "180.00", "", "10/07/2026");
        d->ShowStatic();
        d->Body()->forcedFocus = d->DateCtrl();
        d->DateCtrl()->SetFocus();
        d->DateCtrl()->SetInsertionPointEnd();
        return d;
    }
    return nullptr;
}

}  // namespace invui
