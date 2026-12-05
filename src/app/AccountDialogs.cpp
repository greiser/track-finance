#include "AccountDialogs.h"

#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

#include "AccountOps.h"
#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace acctui {

namespace {

constexpr int kLabelW = 128;
constexpr int kCardW = 720;
const wxString kSep = wxString(L" \x203A ");

wxString pathLabel(const tf::Account& a) {
    wxString s = theme::u8(a.fullName);
    s.Replace(":", kSep);
    return s;
}

wchar_t presetGlyph(tf::AccountPreset p) {
    switch (p) {
        case tf::AccountPreset::Bank: return 0xE825;
        case tf::AccountPreset::Cash: return 0xEE94;
        case tf::AccountPreset::Investment: return 0xEAFC;
        case tf::AccountPreset::Property: return 0xE80F;
        case tf::AccountPreset::CreditCard: return 0xE8C7;
        case tf::AccountPreset::Loan: return 0xE9F9;
        case tf::AccountPreset::Expense: return 0xE8EC;
        case tf::AccountPreset::Income: return 0xE896;
    }
    return 0xE825;
}

// Tile label/hint shown in the picker (shorter than PresetInfo::label for the grid).
const char* tileLabel(tf::AccountPreset p) {
    switch (p) {
        case tf::AccountPreset::Bank: return "Bank account";
        case tf::AccountPreset::Cash: return "Cash";
        case tf::AccountPreset::Investment: return "Investment";
        case tf::AccountPreset::Property: return "Property";
        case tf::AccountPreset::CreditCard: return "Credit card";
        case tf::AccountPreset::Loan: return "Loan";
        case tf::AccountPreset::Expense: return "Category";
        case tf::AccountPreset::Income: return "Income";
    }
    return "";
}
const char* tileHint(tf::AccountPreset p) {
    switch (p) {
        case tf::AccountPreset::Bank: return "Checking, savings";
        case tf::AccountPreset::Cash: return "Wallet, petty cash";
        case tf::AccountPreset::Investment: return "Brokerage, 401(k)";
        case tf::AccountPreset::Property: return "House, car";
        case tf::AccountPreset::CreditCard: return "Card you pay off";
        case tf::AccountPreset::Loan: return "Mortgage, auto";
        case tf::AccountPreset::Expense: return "Groceries, rent";
        case tf::AccountPreset::Income: return "Salary, interest";
    }
    return "";
}

const wxFont& glyphFont(int pt) {
    static std::map<int, wxFont> cache;
    auto it = cache.find(pt);
    if (it == cache.end()) {
        wxFont base = theme::font(Font::Icon);
        it = cache.emplace(pt, wxFont(wxFontInfo(pt).FaceName(base.GetFaceName()))).first;
    }
    return it->second;
}

tf::Date parseDate(const wxString& s) {
    auto d = tf::Date::parse(theme::s8(s));
    if (!d || !d->valid() || d->month() < 1 || d->month() > 12 || d->day() < 1 || d->day() > tf::Date::daysInMonth(d->year(), d->month()))
        return tf::Date();
    return *d;
}

tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

// Runs an account operation as an undoable snapshot command. Returns false (after telling the
// user) when the core rejects it.
bool runOp(wxWindow* parent, AppContext& ctx, const std::string& label, std::function<void(tf::Ledger&)> op, wxString* error = nullptr) {
    try {
        ctx.run(tf::makeSnapshot(label, std::move(op)));
        return true;
    } catch (const std::exception& e) {
        ctx.ledger->reload();  // the failed op rolled back; resync the account cache
        if (error) *error = theme::u8(e.what());
        else wxMessageBox(theme::u8(e.what()), theme::u8(label), wxICON_INFORMATION | wxOK, parent);
        return false;
    }
}

// ---------------------------------------------------------------- type picker

class TypePicker : public wxWindow {
public:
    explicit TypePicker(wxWindow* parent)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        for (auto& p : tf::accountPresets()) presets_.push_back(p.preset);
        enabled_.assign(presets_.size(), true);
        Bind(wxEVT_PAINT, &TypePicker::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int h = HitTest(e.GetPosition());
            if (h != hover_) { hover_ = h; SetCursor(h >= 0 && enabled_[h] ? wxCursor(wxCURSOR_HAND) : wxNullCursor); Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = -1; Refresh(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int h = HitTest(e.GetPosition());
            if (h >= 0) Choose(h);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int n = static_cast<int>(presets_.size());
            auto step = [&](int d) {
                for (int i = sel_ + d; i >= 0 && i < n; i += d)
                    if (enabled_[i]) { Choose(i); return; }
            };
            switch (e.GetKeyCode()) {
                case WXK_RIGHT: step(1); return;
                case WXK_LEFT: step(-1); return;
                case WXK_DOWN: if (sel_ + kCols < n && enabled_[sel_ + kCols]) Choose(sel_ + kCols); else step(1); return;
                case WXK_UP: if (sel_ - kCols >= 0 && enabled_[sel_ - kCols]) Choose(sel_ - kCols); else step(-1); return;
                case WXK_HOME: sel_ = -1; step(1); return;
                case WXK_END: sel_ = n; step(-1); return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(presets_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Account type");
            auto p = presets_[id - 1];
            return wxString(tileLabel(p)) + " (" + tileHint(p) + ")";
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_GROUPING : wxROLE_SYSTEM_RADIOBUTTON; };
        acc->value = [this](int id) { return id == 0 && sel_ >= 0 ? wxString(tileLabel(presets_[sel_])) : wxString(); };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long s = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_CHECKED | wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            if (!enabled_[id - 1]) s |= wxACC_STATE_SYSTEM_UNAVAILABLE;
            return s;
        };
        acc->description = [this](int id) {
            if (id == 0) return wxString("Arrow keys choose the type");
            return theme::u8(tf::presetInfo(presets_[id - 1]).explain);
        };
        acc->rect = [this](int id) { return Tile(id - 1); };
        acc->action = [this](int id) { if (id > 0) { SetFocus(); Choose(id - 1); } };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
        SetMinSize(wxSize(400, Rows() * kTileH + (Rows() - 1) * kGap + 4));
    }

    tf::AccountPreset Value() const { return presets_[std::max(0, sel_)]; }
    void SetValue(tf::AccountPreset p) {
        for (size_t i = 0; i < presets_.size(); ++i)
            if (presets_[i] == p) sel_ = static_cast<int>(i);
        Refresh();
    }
    void SetAllowed(const std::function<bool(tf::AccountPreset)>& ok) {
        for (size_t i = 0; i < presets_.size(); ++i) enabled_[i] = ok(presets_[i]);
        Refresh();
    }
    std::function<void()> onChange;

private:
    static constexpr int kCols = 4, kTileH = 66, kGap = 8;
    int Rows() const { return (static_cast<int>(presets_.size()) + kCols - 1) / kCols; }
    wxRect Tile(int i) const {
        int w = GetClientSize().x - 4;
        int tw = (w - (kCols - 1) * kGap) / kCols;
        int r = i / kCols, col = i % kCols;
        return wxRect(2 + col * (tw + kGap), 2 + r * (kTileH + kGap), tw, kTileH);
    }
    int HitTest(const wxPoint& p) const {
        for (int i = 0; i < static_cast<int>(presets_.size()); ++i)
            if (Tile(i).Contains(p)) return i;
        return -1;
    }
    void Choose(int i) {
        if (i < 0 || i >= static_cast<int>(presets_.size()) || !enabled_[i]) return;
        bool changed = i != sel_;
        sel_ = i;
        Refresh();
        if (changed && onChange) onChange();
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        bool focused = HasFocus() && theme::focusRings();
        for (int i = 0; i < static_cast<int>(presets_.size()); ++i) {
            wxRect r = Tile(i);
            bool sel = i == sel_, en = enabled_[i], hov = i == hover_ && en;
            auto p = presets_[i];
            bool owe = tf::presetInfo(p).type == tf::AccountType::Liability;
            wxColour fill = sel ? c.accentSoft : !en ? c.surfaceAlt : hov ? c.surfaceAlt : c.surface;
            wxColour stroke = sel ? c.accent : c.border;
            if (sel && focused) {
                wxRect ring = r;
                ring.Inflate(2);
                theme::fillRoundRect(dc, ring, theme::kRadius + 4, theme::blend(c.accent, c.surface, 0.55));
            }
            theme::fillRoundRect(dc, r, theme::kRadius + 2, fill, stroke);
            if (sel) {
                wxRect in = r;
                in.Deflate(1);
                theme::fillRoundRect(dc, in, theme::kRadius + 1, fill, stroke);
            }
            // glyph
            dc.SetFont(glyphFont(13));
            wxColour gcol = !en ? c.textFaint : sel ? c.accent : owe ? theme::blend(c.negative, c.textMuted, 0.35) : c.textMuted;
            dc.SetTextForeground(gcol);
            dc.DrawText(wxString(presetGlyph(p)), r.x + 12, r.y + 10);
            if (sel) {
                // check mark in the corner
                dc.SetFont(glyphFont(8));
                dc.SetTextForeground(c.accent);
                wxString chk(static_cast<wchar_t>(0xE73E));
                auto cs = dc.GetTextExtent(chk);
                dc.DrawText(chk, r.GetRight() - 10 - cs.x, r.y + 10);
            }
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(!en ? c.textFaint : sel ? theme::blend(c.accent, c.text, 0.45) : c.text);
            theme::drawTextEllipsized(dc, tileLabel(p), r.x + 12, r.y + 30, r.width - 20);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(!en ? c.textFaint : c.textMuted);
            theme::drawTextEllipsized(dc, tileHint(p), r.x + 12, r.y + 46, r.width - 18);
        }
    }

    std::vector<tf::AccountPreset> presets_;
    std::vector<bool> enabled_;
    int sel_ = 0, hover_ = -1;
};

// ---------------------------------------------------------------- new / edit

enum class FollowUp { None, Close, Delete };

class AccountFormDialog : public ModalCard {
public:
    AccountFormDialog(wxWindow* parent, AppContext& ctx, tf::Id editId, tf::Id parentHint)
        : ModalCard(parent, editId ? "Edit account" : "New account", {}, kCardW), ctx_(ctx), id_(editId) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        const tf::Account* acct = id_ ? L.account(id_) : nullptr;
        if (acct) {
            usage_ = tf::accountUsage(L, id_);
            wxString sub = pathLabel(*acct);
            if (acct->type == tf::AccountType::Asset || acct->type == tf::AccountType::Liability)
                sub += wxString(L"  \x00B7  balance ") + theme::money(L.balance(id_, std::nullopt, false));
            sub += wxString(L"  \x00B7  ") + wxString::Format("%d transaction%s", usage_.ownSplits, usage_.ownSplits == 1 ? "" : "s");
            if (acct->hidden) sub += wxString(L"  \x00B7  closed");
            SetHeading("Edit account", sub);
        } else {
            SetHeading("New account", "Track a bank account, card, loan or asset, or add a budget category.");
        }

        auto* grid = new wxFlexGridSizer(2, 14, 16);
        grid->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s);
            l->SetMinSize(wxSize(kLabelW, -1));
            grid->Add(l, 0, wxTOP, 9);
            return l;
        };

        // Name
        label("&Name");
        auto* nameCol = new wxBoxSizer(wxVERTICAL);
        name_ = B->AddText(acct ? theme::u8(acct->name) : wxString(), 0, "e.g. Joint Checking, Visa, Groceries");
        nameCol->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        nameErr_ = B->AddNote({}, c.negative);
        nameErr_->Hide();
        nameCol->Add(nameErr_, 0, wxLEFT | wxTOP, 2);
        grid->Add(nameCol, 1, wxEXPAND);

        // Type
        label("&Type");
        auto* typeCol = new wxBoxSizer(wxVERTICAL);
        types_ = new TypePicker(B);
        typeCol->Add(types_, 0, wxEXPAND);
        explain_ = B->AddNote({}, c.text);
        explain_->SetFont(theme::font(Font::Body));
        typeCol->AddSpacer(16);
        typeCol->Add(explain_, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
        typeCol->AddSpacer(8);
        B->AddCallout(explain_, c.surfaceAlt, c.border);
        grid->Add(typeCol, 1, wxEXPAND);

        // Parent
        label("&Parent");
        parent_ = new PickerBox(B, "Parent");
        grid->Add(parent_, 1, wxEXPAND);

        // Opening balance (new balance-sheet accounts only)
        balLabel_ = label("Opening &balance");
        auto* balRow = new wxBoxSizer(wxHORIZONTAL);
        amount_ = B->AddText({}, wxTE_RIGHT, "0.00");
        amount_->SetMinSize(wxSize(150, -1));
        balRow->Add(amount_, 0, wxALL, FormPanel::kFieldPad);
        asOf_ = B->AddLabel("&as of", true);
        balRow->Add(asOf_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        date_ = B->AddText(theme::date(todayOf(ctx_)), 0, "mm/dd/yyyy");
        date_->SetMinSize(wxSize(110, -1));
        DateField::Attach(date_, ctx_);
        balRow->Add(date_, 0, wxALL, FormPanel::kFieldPad);
        balRow->AddStretchSpacer(1);
        auto* balCol = new wxBoxSizer(wxVERTICAL);
        balCol->Add(balRow, 0, wxEXPAND);
        balErr_ = B->AddNote({}, c.negative);
        balErr_->Hide();
        balCol->Add(balErr_, 0, wxLEFT | wxTOP, 2);
        grid->Add(balCol, 1, wxEXPAND);

        // Account number (balance-sheet accounts). Masked (••3391) until the eye or a click in the
        // field reveals it; what imports use to recognise the account.
        numLabel_ = label("Account n&umber");
        {
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            numberValue_ = acct ? theme::u8(acct->number) : wxString();
            number_ = B->AddText({}, 0, "Optional");
            number_->SetMinSize(wxSize(240, -1));
            number_->SetMaxLength(64);
            row->Add(number_, 0, wxALL, FormPanel::kFieldPad);
            eye_ = new IconButton(B, kEyeGlyph, "Show the account number");
            row->Add(eye_, 0, wxALIGN_CENTER_VERTICAL);
            numNote_ = B->AddNote("Imports use it to find this account. Shown as " + wxString(L"\x2022\x2022") + "1234 everywhere else.",
                                  c.textMuted);
            row->Add(numNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
            auto* col = new wxBoxSizer(wxVERTICAL);
            col->Add(row, 0, wxEXPAND);
            numErr_ = B->AddNote({}, c.negative);
            numErr_->Hide();
            col->Add(numErr_, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
            SetNumberShown(numberValue_.empty());
            eye_->onClick = [this] { SetNumberShown(!numberShown_); if (numberShown_) { number_->SetFocus(); number_->SetInsertionPointEnd(); } };
            number_->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
                if (!numberShown_) {
                    SetNumberShown(true);
                    CallAfter([this] { number_->SetFocus(); number_->SetInsertionPointEnd(); });
                    return;
                }
                e.Skip();
            });
            number_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
                if (numberShown_) numberValue_ = number_->GetValue();
                Revalidate();
            });
        }

        // APR (liabilities) with the date it took effect (optional)
        aprLabel_ = label("APR (&interest)");
        {
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            apr_ = B->AddText(acct && acct->aprMilli ? AprText(*acct->aprMilli) : wxString(), wxTE_RIGHT, "e.g. 24.99");
            apr_->SetMinSize(wxSize(110, -1));
            row->Add(apr_, 0, wxALL, FormPanel::kFieldPad);
            aprPct_ = B->AddLabel("%", true);
            row->Add(aprPct_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 4);
            row->AddSpacer(10);
            aprSince_ = B->AddLabel("since", true);
            row->Add(aprSince_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
            aprDate_ = B->AddText(acct && acct->aprDate.valid() ? theme::date(acct->aprDate) : wxString(), 0, "mm/dd/yyyy (optional)");
            aprDate_->SetMinSize(wxSize(150, -1));
            DateField::Attach(aprDate_, ctx_);
            row->Add(aprDate_, 0, wxALL, FormPanel::kFieldPad);
            row->AddStretchSpacer(1);
            auto* col = new wxBoxSizer(wxVERTICAL);
            col->Add(row, 0, wxEXPAND);
            aprErr_ = B->AddNote({}, c.negative);
            aprErr_->Hide();
            col->Add(aprErr_, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
            apr_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
            aprDate_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        }

        // Credit limit (cards and lines of credit)
        limitLabel_ = label("Credit &limit");
        {
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            limit_ = B->AddText(acct && acct->creditLimit ? theme::money(*acct->creditLimit) : wxString(), wxTE_RIGHT, "e.g. 8,000.00");
            limit_->SetMinSize(wxSize(150, -1));
            row->Add(limit_, 0, wxALL, FormPanel::kFieldPad);
            limitNote_ = B->AddNote({}, c.textMuted);
            row->Add(limitNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
            auto* col = new wxBoxSizer(wxVERTICAL);
            col->Add(row, 0, wxEXPAND);
            limitErr_ = B->AddNote({}, c.negative);
            limitErr_->Hide();
            col->Add(limitErr_, 0, wxLEFT | wxTOP, 2);
            grid->Add(col, 1, wxEXPAND);
            limit_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
            limit_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
                if (auto m = tf::Money::parse(theme::s8(limit_->GetValue())); m && !limit_->GetValue().empty()) limit_->ChangeValue(theme::money(*m));
                e.Skip();
            });
        }

        // Budget
        budgetLabel_ = label("Budget");
        auto* budCol = new wxBoxSizer(wxVERTICAL);
        onBudget_ = new wxCheckBox(B, wxID_ANY, "&On budget: spend from this account in the monthly budget");
        onBudget_->SetBackgroundColour(c.surface);
        onBudget_->SetFont(theme::font(Font::Body));
        budCol->Add(onBudget_, 0, wxTOP, 9);
        budgetNote_ = B->AddNote("Off-budget accounts (investments, loans, property) count toward net worth only. You can change this later.",
                                 c.textMuted);
        budCol->Add(budgetNote_, 0, wxTOP | wxLEFT, 4);
        budgetNote_->Wrap(kCardW - 56 - kLabelW - 16 - 24);
        grid->Add(budCol, 1, wxEXPAND);

        // Notes (edit)
        if (acct) {
            label("No&tes");
            notes_ = B->AddText(theme::u8(acct->description), wxTE_MULTILINE | wxTE_NO_VSCROLL, "Account number, branch, anything worth remembering");
            notes_->SetMinSize(wxSize(-1, 52));
            grid->Add(notes_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        }
        Content()->Add(grid, 0, wxEXPAND);

        summary_ = B->AddNote({}, c.textMuted);
        Content()->AddSpacer(14);
        Content()->Add(summary_, 0, wxEXPAND);

        // Footer
        if (acct) {
            auto* closeBtn = new FlatButton(B, acct->hidden ? "Reopen account" : "Close account...", ButtonStyle::Ghost);
            auto* delBtn = new FlatButton(B, "Delete...", ButtonStyle::Danger);
            closeBtn->onClick = [this, hidden = acct->hidden] {
                follow_ = hidden ? FollowUp::None : FollowUp::Close;
                reopen_ = hidden;
                Cancel();
            };
            delBtn->onClick = [this] { follow_ = FollowUp::Delete; Cancel(); };
            FooterLeft()->Add(closeBtn, 0);
            FooterLeft()->Add(delBtn, 0, wxLEFT, 4);
        }
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, acct ? "Save changes" : "Create account", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        // initial state
        tf::AccountPreset preset = tf::AccountPreset::Bank;
        if (acct) {
            preset = tf::presetFor(*acct);
        } else if (auto* h = L.account(parentHint)) {
            switch (h->type) {
                case tf::AccountType::Expense: preset = tf::AccountPreset::Expense; break;
                case tf::AccountType::Income: preset = tf::AccountPreset::Income; break;
                case tf::AccountType::Liability: preset = tf::AccountPreset::CreditCard; break;
                default: preset = tf::AccountPreset::Bank; break;
            }
            parentHint_ = parentHint;
        }
        types_->SetValue(preset);
        if (acct) {
            bool canType = tf::canChangeType(L, id_);
            tf::AccountType t0 = acct->type;
            bool root = acct->parentId == tf::kNoId;
            types_->SetAllowed([&](tf::AccountPreset p) {
                if (root) return p == preset;
                return canType || tf::presetInfo(p).type == t0;
            });
            onBudget_->SetValue(acct->onBudget);
            if (root) { name_->Disable(); parent_->Disable(); }
        } else {
            onBudget_->SetValue(tf::presetInfo(preset).onBudget);
        }
        OnTypeChanged(true);

        types_->onChange = [this] {
            if (!id_) onBudget_->SetValue(tf::presetInfo(types_->Value()).onBudget);
            OnTypeChanged(true);
        };
        parent_->onChange = [this](int) { Revalidate(); };
        name_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        amount_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        date_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Revalidate(); });
        onBudget_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Revalidate(); });
        amount_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            // normalize "2500" -> "2,500.00"
            if (auto m = tf::Money::parse(theme::s8(amount_->GetValue())); m && !amount_->GetValue().empty())
                amount_->ChangeValue(theme::money(*m));
            e.Skip();
        });
        name_->SetFocus();
        name_->SelectAll();
        initialFocus = name_;  // re-applied after the dialog is shown (showing drops the selection)
    }

    FollowUp Follow() const { return follow_; }
    bool WantsReopen() const { return reopen_; }
    tf::Id CreatedId() const { return created_; }
    wxTextCtrl* NameCtrl() { return name_; }
    wxTextCtrl* AmountCtrl() { return amount_; }
    void SetPreset(tf::AccountPreset p) {
        types_->SetValue(p);
        if (types_->onChange) types_->onChange();
    }
    wxTextCtrl* DateCtrl() { return date_; }

private:
    bool HasBalance() const { return tf::presetInfo(types_->Value()).hasBalance; }

    void OnTypeChanged(bool resetParent) {
        auto& L = *ctx_.ledger;
        const auto& info = tf::presetInfo(types_->Value());
        // parent choices for this type
        tf::Id keep = tf::kNoId;
        if (!resetParent && parent_->Selection() >= 0 && parent_->Selection() < static_cast<int>(parentIds_.size()))
            keep = parentIds_[parent_->Selection()];
        if (id_ && keep == tf::kNoId) {
            auto* a = L.account(id_);
            if (a && a->type == info.type) keep = a->parentId;
        }
        if (keep == tf::kNoId && parentHint_ != tf::kNoId) {
            auto* h = L.account(parentHint_);
            if (h && h->type == info.type) keep = parentHint_;
        }
        parentIds_.clear();
        std::vector<wxString> labels;
        int sel = 0;
        auto choices = tf::parentChoices(L, info.type, id_);
        for (auto* a : choices) {
            if (a->id == id_) continue;
            wxString lbl = a->parentId == tf::kNoId ? theme::u8(a->name) + "  (top level)" : pathLabel(*a);
            if (a->id == keep) sel = static_cast<int>(parentIds_.size());
            parentIds_.push_back(a->id);
            labels.push_back(lbl);
        }
        parent_->SetItems(labels, sel);

        bool showBal = !id_ && info.hasBalance;
        bool owe = info.type == tf::AccountType::Liability;
        balLabel_->SetLabel(owe ? "Amount &owed"
                            : info.preset == tf::AccountPreset::Investment ? "Opening &cash"
                            : info.preset == tf::AccountPreset::Property   ? "Current &value"
                                                                           : "Opening &balance");
        for (wxWindow* w : std::initializer_list<wxWindow*>{balLabel_, amount_, asOf_, date_}) w->Show(showBal);
        if (!showBal) balErr_->Hide();
        budgetLabel_->Show(info.hasBalance);
        onBudget_->Show(info.hasBalance);
        budgetNote_->Show(info.hasBalance);
        const tf::AccountKind kind = EffectiveKind();
        for (wxWindow* w : std::initializer_list<wxWindow*>{numLabel_, number_, eye_, numNote_}) w->Show(info.hasBalance);
        if (!info.hasBalance) numErr_->Hide();
        const bool showApr = tf::accountHasApr(info.type, kind);
        for (wxWindow* w : std::initializer_list<wxWindow*>{aprLabel_, apr_, aprPct_, aprSince_, aprDate_}) w->Show(showApr);
        if (!showApr) aprErr_->Hide();
        const bool showLimit = tf::accountHasCreditLimit(info.type, kind);
        for (wxWindow* w : std::initializer_list<wxWindow*>{limitLabel_, limit_, limitNote_}) w->Show(showLimit);
        if (!showLimit) limitErr_->Hide();

        wxString ex = theme::u8(info.explain);
        if (info.preset == tf::AccountPreset::Expense) ex += " Choose a parent to group it, e.g. Food " + kSep + " Groceries.";
        if (info.preset == tf::AccountPreset::Income) ex += " Choose a parent to group related income.";
        if (showBal && owe) ex += " Enter the amount owed as a positive number.";
        if (id_ && !tf::canChangeType(*ctx_.ledger, id_) && ctx_.ledger->account(id_)->parentId != tf::kNoId)
            ex += wxString::Format(L" Other types are locked because %d transaction%s posted here.", usage_.ownSplits,
                                   usage_.ownSplits == 1 ? " is" : "s are");
        explain_->SetLabel(ex);
        explain_->Wrap(kCardW - 56 - kLabelW - 16 - 2 * (FormPanel::kFieldPad + 4));
        Revalidate();
        Body()->Layout();
        if (IsShown()) { Refit(); Body()->Refresh(); }
    }

    tf::Id ParentId() const {
        int s = parent_->Selection();
        return s >= 0 && s < static_cast<int>(parentIds_.size()) ? parentIds_[s] : tf::kNoId;
    }

    // The kind the account gets: an edited account keeps its stored kind while its tile is unchanged.
    tf::AccountKind EffectiveKind() const {
        const auto& info = tf::presetInfo(types_->Value());
        if (id_)
            if (auto* a = ctx_.ledger->account(id_); a && tf::presetFor(*a) == info.preset) return a->kind;
        return info.kind;
    }

    static wxString AprText(int milli) {
        std::string s = tf::formatApr(milli);
        s.pop_back();  // the field has its own "%"
        return theme::u8(s);
    }

    void SetNumberShown(bool shown) {
        numberShown_ = shown;
        if (shown) {
            number_->SetEditable(true);
            number_->ChangeValue(numberValue_);
        } else {
            number_->ChangeValue(theme::u8(tf::maskAccountNumber(tf::normalizeAccountNumber(theme::s8(numberValue_)))));
            number_->SetEditable(false);
        }
        eye_->SetGlyph(shown ? kHideGlyph : kEyeGlyph, shown ? "Hide the account number" : "Show the account number");
    }

    // The APR / limit fields as typed: nullopt when blank. False (with the reason) when not valid.
    bool ReadApr(std::optional<int>& apr, tf::Date& since, wxString& why) const {
        apr.reset();
        since = tf::Date();
        wxString a = apr_->GetValue().Strip(wxString::both);
        wxString d = aprDate_->GetValue().Strip(wxString::both);
        if (!a.empty()) {
            std::string w;
            apr = tf::parseApr(theme::s8(a), &w);
            if (!apr) { why = theme::u8(w); return false; }
        }
        if (!d.empty()) {
            since = parseDate(d);
            if (!since.valid()) { why = "Enter the date the APR took effect as mm/dd/yyyy, or leave it blank."; return false; }
            if (!apr) { why = "Enter the APR that took effect on that date."; return false; }
        }
        return true;
    }
    bool ReadLimit(std::optional<tf::Money>& limit, wxString& why) const {
        limit.reset();
        wxString t = limit_->GetValue().Strip(wxString::both);
        if (t.empty()) return true;
        auto m = tf::Money::parse(theme::s8(t));
        if (!m) { why = "Enter the credit limit like 8,000.00."; return false; }
        if (m->isNegative()) { why = "The credit limit can't be negative."; return false; }
        limit = *m;
        return true;
    }
    // What the shown fields hold (a hidden field is "not set").
    void ReadDetails(const tf::PresetInfo& info, std::string& number, std::optional<int>& apr, tf::Date& since,
                     std::optional<tf::Money>& limit) const {
        wxString why;
        number = theme::s8(numberValue_);
        apr.reset();
        since = tf::Date();
        limit.reset();
        const tf::AccountKind kind = EffectiveKind();
        if (tf::accountHasApr(info.type, kind)) ReadApr(apr, since, why);
        if (tf::accountHasCreditLimit(info.type, kind)) ReadLimit(limit, why);
    }

public:
    wxTextCtrl* AprCtrl() { return apr_; }

private:

    // Live validation. Returns true when the form can be submitted.
    bool Revalidate(bool showAll = false) {
        auto& L = *ctx_.ledger;
        const auto& info = tf::presetInfo(types_->Value());
        bool ok = true;
        std::string nm = theme::s8(name_->GetValue());
        std::string why = tf::validateAccountName(L, ParentId(), nm, id_);
        bool emptyName = name_->GetValue().Strip(wxString::both).empty();
        bool showName = !why.empty() && (!emptyName || showAll);
        if (!why.empty()) ok = false;
        nameErr_->SetLabel(theme::u8(why));
        nameErr_->Show(showName);
        Body()->SetError(name_, showName);

        wxString balWhy;
        tf::Money bal;
        tf::Date when;
        if (!id_ && info.hasBalance) {
            wxString a = amount_->GetValue().Strip(wxString::both);
            if (!a.empty()) {
                auto m = tf::Money::parse(theme::s8(a));
                if (!m) balWhy = "Enter an amount like 2,500.00.";
                else bal = *m;
            }
            when = parseDate(date_->GetValue());
            if (balWhy.empty() && !bal.isZero() && !when.valid()) balWhy = "Enter the date as mm/dd/yyyy.";
        }
        if (!balWhy.empty()) ok = false;
        balErr_->SetLabel(balWhy);
        balErr_->Show(!balWhy.empty());
        Body()->SetError(amount_, !balWhy.empty() && balWhy.StartsWith("Enter an amount"));
        Body()->SetError(date_, !balWhy.empty() && balWhy.StartsWith("Enter the date"));

        // account number, APR, credit limit
        const tf::AccountKind kind = EffectiveKind();
        wxString numWhy = info.hasBalance ? theme::u8(tf::validateAccountNumber(theme::s8(numberValue_))) : wxString();
        if (!numWhy.empty()) ok = false;
        numErr_->SetLabel(numWhy);
        numErr_->Show(!numWhy.empty());
        Body()->SetError(number_, !numWhy.empty());
        wxString aprWhy;
        std::optional<int> apr;
        tf::Date since;
        if (tf::accountHasApr(info.type, kind) && !ReadApr(apr, since, aprWhy)) ok = false;
        aprErr_->SetLabel(aprWhy);
        aprErr_->Show(!aprWhy.empty());
        Body()->SetError(apr_, !aprWhy.empty() && !aprWhy.Contains("date"));
        Body()->SetError(aprDate_, !aprWhy.empty() && aprWhy.Contains("date"));
        wxString limWhy;
        std::optional<tf::Money> lim;
        if (tf::accountHasCreditLimit(info.type, kind)) {
            if (!ReadLimit(lim, limWhy)) ok = false;
            wxString note = wxString(L"Available credit = limit \x2212 amount owed.");
            if (lim && id_) {
                tf::Account a = *L.account(id_);
                a.creditLimit = lim;
                auto cs = tf::creditStatus(a, L.balance(id_, std::nullopt, false));
                note = "Owes " + theme::money(cs.owed) + " now: " + theme::money(cs.available) + " available, " +
                       theme::u8(tf::formatUtilization(cs.utilizationBp)) + " used.";
            }
            limitNote_->SetLabel(note);
        }
        limitErr_->SetLabel(limWhy);
        limitErr_->Show(!limWhy.empty());
        Body()->SetError(limit_, !limWhy.empty());

        // what will happen, in words
        wxString s;
        wxString nmw = name_->GetValue().Strip(wxString::both);
        const tf::Account* p = L.account(ParentId());
        wxString where = p ? pathLabel(*p) : wxString();
        if (id_) {
            const tf::Account* a = L.account(id_);
            if (a && !nmw.empty() && nmw != theme::u8(a->name)) s = wxString::Format(L"Renames \x201C%s\x201D to \x201C%s\x201D. ", theme::u8(a->name), nmw);
            if (a && p && p->id != a->parentId) s += "Moves it into " + where + ". ";
            s += "History, balances and reports are kept.";
        } else if (!nmw.empty()) {
            s = wxString::Format(L"Creates %s%s%s", where, kSep, nmw);
            if (info.hasBalance && !bal.isZero() && when.valid()) {
                bool owe = info.type == tf::AccountType::Liability;
                bool value = info.preset == tf::AccountPreset::Property;
                s += wxString::Format(L" with %s %s on %s, offset to Equity%sOpening Balances.",
                                      owe ? "a debt of" : value ? "a value of" : (bal.isNegative() ? "an overdraft of" : "an opening balance of"),
                                      theme::money(bal.abs()), theme::date(when), kSep);
            } else {
                s += info.hasBalance ? " with a zero balance." : ".";
            }
        }
        summary_->SetLabel(s);
        summary_->Wrap(kCardW - 56);
        primary_->SetEnabledLook(ok);
        Body()->Layout();
        Body()->Refresh();
        return ok;
    }

    void Submit() {
        if (!Revalidate(true)) {
            if (nameErr_->IsShown()) { name_->SetFocus(); name_->SelectAll(); }
            else if (balErr_->IsShown()) (Body()->FindFocus() == date_ ? date_ : amount_)->SetFocus();
            else if (numErr_->IsShown()) { SetNumberShown(true); number_->SetFocus(); }
            else if (aprErr_->IsShown()) (aprErr_->GetLabel().Contains("date") ? aprDate_ : apr_)->SetFocus();
            else if (limitErr_->IsShown()) limit_->SetFocus();
            if (IsShown()) Refit();
            return;
        }
        const auto& info = tf::presetInfo(types_->Value());
        wxString err;
        if (!id_) {
            tf::NewAccountSpec s;
            s.name = theme::s8(name_->GetValue());
            s.parentId = ParentId();
            s.type = info.type;
            s.kind = info.kind;
            s.onBudget = onBudget_->GetValue();
            if (info.hasBalance) {
                if (auto m = tf::Money::parse(theme::s8(amount_->GetValue()))) s.openingBalance = *m;
                s.openingDate = parseDate(date_->GetValue());
                ReadDetails(info, s.number, s.aprMilli, s.aprDate, s.creditLimit);
            }
            tf::Id made = tf::kNoId;
            if (!runOp(this, ctx_, "New Account", [s, &made](tf::Ledger& l) { made = tf::createAccount(l, s); }, &err)) {
                ShowError(err);
                return;
            }
            created_ = made;
        } else {
            tf::AccountEdit e = tf::currentEdit(*ctx_.ledger, id_);
            std::string oldName = e.name;
            e.name = theme::s8(name_->GetValue());
            e.parentId = ParentId();
            e.type = info.type;
            // keep the stored kind when the tile maps to the same type (e.g. Generic asset stays Generic)
            e.kind = (tf::presetFor(*ctx_.ledger->account(id_)) == info.preset) ? e.kind : info.kind;
            e.onBudget = onBudget_->GetValue();
            if (notes_) e.description = theme::s8(notes_->GetValue());
            if (info.hasBalance) ReadDetails(info, e.number, e.aprMilli, e.aprDate, e.creditLimit);
            std::string label = "Edit Account";
            tf::AccountEdit before = tf::currentEdit(*ctx_.ledger, id_);
            before.name = oldName;
            if (e.name != oldName && e.parentId == before.parentId && e.type == before.type && e.kind == before.kind &&
                e.onBudget == before.onBudget && e.description == before.description &&
                tf::normalizeAccountNumber(e.number) == before.number && e.aprMilli == before.aprMilli && e.aprDate == before.aprDate &&
                e.creditLimit == before.creditLimit)
                label = "Rename Account";
            tf::Id id = id_;
            if (!runOp(this, ctx_, label, [id, e](tf::Ledger& l) { tf::editAccount(l, id, e); }, &err)) {
                ShowError(err);
                return;
            }
        }
        Accept();
    }

    void ShowError(const wxString& err) {
        nameErr_->SetLabel(err);
        nameErr_->Wrap(kCardW - 56 - kLabelW - 16);
        nameErr_->Show();
        Body()->Layout();
        Refit();
    }

    AppContext& ctx_;
    tf::Id id_;
    tf::Id parentHint_ = tf::kNoId;
    tf::Id created_ = tf::kNoId;
    tf::AccountUsage usage_;
    FollowUp follow_ = FollowUp::None;
    bool reopen_ = false;
    std::vector<tf::Id> parentIds_;
    wxTextCtrl* name_ = nullptr;
    wxStaticText* nameErr_ = nullptr;
    TypePicker* types_ = nullptr;
    wxStaticText* explain_ = nullptr;
    PickerBox* parent_ = nullptr;
    wxStaticText* balLabel_ = nullptr;
    wxTextCtrl* amount_ = nullptr;
    wxStaticText* asOf_ = nullptr;
    wxTextCtrl* date_ = nullptr;
    wxStaticText* balErr_ = nullptr;
    wxStaticText* budgetLabel_ = nullptr;
    wxCheckBox* onBudget_ = nullptr;
    wxStaticText* budgetNote_ = nullptr;
    wxTextCtrl* notes_ = nullptr;
    wxStaticText* summary_ = nullptr;
    FlatButton* primary_ = nullptr;
    // account number (masked until revealed), APR, credit limit
    static constexpr wchar_t kEyeGlyph = 0xE7B3, kHideGlyph = 0xED1A;
    wxStaticText* numLabel_ = nullptr;
    wxTextCtrl* number_ = nullptr;
    IconButton* eye_ = nullptr;
    wxStaticText* numNote_ = nullptr;
    wxStaticText* numErr_ = nullptr;
    wxString numberValue_;
    bool numberShown_ = true;
    wxStaticText* aprLabel_ = nullptr;
    wxTextCtrl* apr_ = nullptr;
    wxStaticText* aprPct_ = nullptr;
    wxStaticText* aprSince_ = nullptr;
    wxTextCtrl* aprDate_ = nullptr;
    wxStaticText* aprErr_ = nullptr;
    wxStaticText* limitLabel_ = nullptr;
    wxTextCtrl* limit_ = nullptr;
    wxStaticText* limitNote_ = nullptr;
    wxStaticText* limitErr_ = nullptr;
};

// ---------------------------------------------------------------- close / delete

class CloseAccountDialog : public ModalCard {
public:
    CloseAccountDialog(wxWindow* parent, AppContext& ctx, tf::Id id, bool deleteRequested)
        : ModalCard(parent, "Close account", {}, 640), ctx_(ctx), id_(id), del_(deleteRequested) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto* B = Body();
        const tf::Account& a = *L.account(id_);
        wxString nm = theme::u8(a.name);
        usage_ = tf::accountUsage(L, id_);
        needsTransfer_ = tf::closeNeedsTransfer(L, id_);
        canClose_ = tf::closeBlocker(L, id_).empty();
        raw_ = L.balance(id_, std::nullopt, false);
        bool bs = a.type == tf::AccountType::Asset || a.type == tf::AccountType::Liability;
        tf::Money shownBal = a.type == tf::AccountType::Liability ? -raw_ : raw_;

        wxString facts = pathLabel(a);
        facts += wxString(L"  \x00B7  ") + wxString::Format("%d transaction%s", usage_.ownSplits, usage_.ownSplits == 1 ? "" : "s");
        if (usage_.first.valid()) facts += wxString(L", ") + theme::date(usage_.first) + wxString(L" \x2013 ") + theme::date(usage_.last);
        if (bs) facts += wxString(L"  \x00B7  ") + (a.type != tf::AccountType::Liability ? "balance " + theme::money(shownBal)
                                                     : shownBal.cents >= 0 ? "owed " + theme::money(shownBal)
                                                                           : "credit " + theme::money(-shownBal));
        SetHeading(del_ ? wxString::Format(L"Delete \x201C%s\x201D?", nm) : wxString::Format(L"Close \x201C%s\x201D?", nm), facts);

        auto* v = Content();
        if (del_) {
            wxString msg = wxString::Format(
                L"%s has %d transaction%s, so it can\x2019t be deleted without erasing that history. "
                L"Close it instead \x2014 or move its transactions to another account, then delete it.",
                nm, usage_.ownSplits, usage_.ownSplits == 1 ? "" : "s");
            auto* warn = B->AddNote(msg, theme::blend(c.warning, c.text, 0.35));
            warn->SetFont(theme::font(Font::Body));
            warn->Wrap(640 - 56 - 2 * (FormPanel::kFieldPad + 4));
            B->AddCallout(warn, c.warningSoft, theme::blend(c.warning, c.surface, 0.7));
            v->AddSpacer(FormPanel::kFieldPad);
            v->Add(warn, 0, wxEXPAND | wxLEFT | wxRIGHT, FormPanel::kFieldPad + 4);
            v->AddSpacer(FormPanel::kFieldPad + 18);
        }

        // option 1: close
        if (del_) {
            optClose_ = new wxRadioButton(B, wxID_ANY, "&Close it and keep its history (recommended)", wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
            optClose_->SetFont(theme::font(Font::BodyBold));
            optClose_->SetBackgroundColour(c.surface);
            v->Add(optClose_, 0);
            v->AddSpacer(4);
        }
        auto* closeNote = B->AddNote(
            L"Hidden from the sidebar, registers and pickers. Reports keep every transaction, and you can reopen it any time from Accounts.",
            c.textMuted);
        closeNote->SetFont(theme::font(del_ ? Font::Small : Font::Body));
        closeNote->Wrap(640 - 56 - (del_ ? 22 : 0));
        v->Add(closeNote, 0, wxLEFT, del_ ? 22 : 0);
        if (needsTransfer_) {
            v->AddSpacer(12);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            wxString what = a.type == tf::AccountType::Liability
                                ? (shownBal.cents >= 0 ? wxString::Format("debt of %s", theme::money(shownBal))
                                                       : wxString::Format("credit of %s", theme::money(-shownBal)))
                                : wxString::Format("balance of %s", theme::money(shownBal));
            auto* l1 = B->AddLabel("&Move its " + what + " to");
            row->Add(l1, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
            target_ = new PickerBox(B, "Move balance to");
            target_->SetMinSize(wxSize(190, 36));
            row->Add(target_, 1, wxALIGN_CENTER_VERTICAL);
            auto* l2 = B->AddLabel("o&n", true);
            row->Add(l2, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 10);
            date_ = B->AddText(theme::date(todayOf(ctx_)), 0, "mm/dd/yyyy");
            date_->SetMinSize(wxSize(96, -1));
            DateField::Attach(date_, ctx_);
            row->Add(date_, 0, wxALL, FormPanel::kFieldPad);
            v->Add(row, 0, wxEXPAND | wxLEFT, del_ ? 22 : 0);
        }

        // option 2: move transactions, then delete
        if (del_) {
            v->AddSpacer(18);
            optMove_ = new wxRadioButton(B, wxID_ANY, wxString::Format("Move all %d transactions, then &delete %s", usage_.ownSplits, nm));
            optMove_->SetFont(theme::font(Font::BodyBold));
            optMove_->SetBackgroundColour(c.surface);
            v->Add(optMove_, 0);
            v->AddSpacer(4);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            auto* l1 = B->AddLabel("Move &to", true);
            row->Add(l1, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
            moveTo_ = new PickerBox(B, "Move transactions to");
            moveTo_->SetMinSize(wxSize(220, 36));
            row->Add(moveTo_, 0, wxALIGN_CENTER_VERTICAL);
            auto* n2 = B->AddNote(L"Balances and reports follow the transactions.", c.textMuted);
            row->Add(n2, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
            v->Add(row, 0, wxLEFT, 22);
        }

        // targets
        auto targets = tf::transferTargets(L, id_);
        tf::Id best = tf::suggestTransferTarget(L, id_);
        std::vector<wxString> labels;
        int sel = -1;  // no safe default (e.g. only a credit card is open): make the user choose
        for (auto* t : targets) {
            if (t->id == best) sel = static_cast<int>(targetIds_.size());
            targetIds_.push_back(t->id);
            labels.push_back(pathLabel(*t));
        }
        if (moveTo_) moveTo_->SetItems(labels, sel);
        if (target_) {
            std::vector<wxString> closeLabels;
            int closeSel = -1;
            for (auto* t : tf::closeTargets(L, id_)) {
                if (t->id == best) closeSel = static_cast<int>(closeIds_.size());
                closeIds_.push_back(t->id);
                closeLabels.push_back(pathLabel(*t));
            }
            target_->SetItems(closeLabels, closeSel);
        }

        err_ = B->AddNote({}, c.negative);
        err_->Hide();
        v->AddSpacer(8);
        v->Add(err_, 0, wxEXPAND);

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        primary_ = new FlatButton(B, "Close account", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        primary_->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(primary_, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        if (del_) {
            bool closable = canClose_ && !a.hidden;
            optClose_->Enable(closable);
            (closable ? optClose_ : optMove_)->SetValue(true);
            auto sync = [this](wxCommandEvent&) { Sync(); };
            optClose_->Bind(wxEVT_RADIOBUTTON, sync);
            optMove_->Bind(wxEVT_RADIOBUTTON, sync);
            if (moveTo_) moveTo_->onChange = [this](int) { if (optMove_) { optMove_->SetValue(true); Sync(); } };
        }
        Sync();
        primary_->SetFocus();
    }

private:
    bool MoveMode() const { return optMove_ && optMove_->GetValue(); }
    void Sync() {
        primary_->SetLabelText(MoveMode() ? "Move and delete" : "Close account");
        primary_->SetAccessibleName(MoveMode() ? "Move transactions and delete account" : "Close account");
        bool enable = MoveMode() ? !targetIds_.empty() : (canClose_ && (!needsTransfer_ || !closeIds_.empty()));
        primary_->SetEnabledLook(enable);
        if (target_) target_->Enable(!MoveMode());
        if (date_) date_->Enable(!MoveMode());
        if (moveTo_) moveTo_->Enable(true);
        FooterRight()->Layout();
        Body()->Layout();
        Body()->Refresh();
    }

    void Submit() {
        if (!primary_->IsEnabledLook()) {
            if (MoveMode() ? targetIds_.empty() : closeIds_.empty()) Fail("There is no other open account to receive it. Create one first.");
            else Fail(theme::u8(tf::closeBlocker(*ctx_.ledger, id_)));
            return;
        }
        auto& L = *ctx_.ledger;
        wxString nm = theme::u8(L.account(id_)->name);
        wxString err;
        tf::Id id = id_;
        if (MoveMode()) {
            if (moveTo_->Selection() < 0) { moveTo_->SetFocus(); Fail("Choose the account that receives the transactions."); return; }
            tf::Id to = targetIds_[moveTo_->Selection()];
            wxString toName = theme::u8(L.account(to)->name);
            if (!runOp(this, ctx_, "Delete Account", [id, to](tf::Ledger& l) {
                    tf::moveTransactions(l, id, to);
                    tf::deleteAccount(l, id);
                }, &err)) { Fail(err); return; }
            status(ctx_, wxString::Format(L"Moved %d transactions to %s and deleted %s.  Ctrl+Z undoes this.", usage_.ownSplits, toName, nm));
            movedTo_ = to;
        } else {
            tf::Id to = tf::kNoId;
            tf::Date when;
            if (needsTransfer_) {
                if (target_->Selection() < 0) { target_->SetFocus(); Fail("Choose the account that receives the balance."); return; }
                to = closeIds_[target_->Selection()];
                when = parseDate(date_->GetValue());
                if (!when.valid()) { Body()->SetError(date_, true); Fail("Enter the transfer date as mm/dd/yyyy."); return; }
            }
            if (!runOp(this, ctx_, "Close Account", [id, to, when](tf::Ledger& l) { tf::closeAccount(l, id, to, when); }, &err)) { Fail(err); return; }
            wxString s = wxString::Format(L"Closed %s.", nm);
            if (to != tf::kNoId) s += wxString::Format(L" Its balance moved to %s.", theme::u8(L.account(to)->name));
            status(ctx_, s + L"  Reopen it from Accounts; Ctrl+Z undoes this.");
        }
        Accept();
    }
    void Fail(const wxString& why) {
        err_->SetLabel(why);
        err_->Wrap(640 - 56);
        err_->Show();
        Body()->Layout();
        Refit();
    }

public:
    tf::Id MovedTo() const { return movedTo_; }

private:
    AppContext& ctx_;
    tf::Id id_;
    bool del_;
    tf::AccountUsage usage_;
    bool needsTransfer_ = false, canClose_ = true;
    tf::Money raw_;
    std::vector<tf::Id> targetIds_;
    std::vector<tf::Id> closeIds_;
    wxRadioButton* optClose_ = nullptr;
    wxRadioButton* optMove_ = nullptr;
    PickerBox* target_ = nullptr;
    PickerBox* moveTo_ = nullptr;
    wxTextCtrl* date_ = nullptr;
    wxStaticText* err_ = nullptr;
    FlatButton* primary_ = nullptr;
    tf::Id movedTo_ = tf::kNoId;
};

void afterCreate(AppContext& ctx, tf::Id id) {
    auto* a = ctx.ledger->account(id);
    if (!a) return;
    bool bs = a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability;
    if (ctx.navigate) ctx.navigate(NavRequest{bs ? ViewId::Register : ViewId::Accounts, id});
    status(ctx, wxString::Format(L"Created %s.  Ctrl+Z undoes this.", pathLabel(*a)));
}

}  // namespace

void NewAccount(wxWindow* parent, AppContext& ctx, tf::Id parentHint) {
    AccountFormDialog dlg(parent, ctx, tf::kNoId, parentHint);
    if (dlg.RunModal() == wxID_OK) afterCreate(ctx, dlg.CreatedId());
}

void EditAccount(wxWindow* parent, AppContext& ctx, tf::Id id) {
    if (!ctx.ledger->account(id)) return;
    FollowUp follow;
    bool reopen;
    {
        AccountFormDialog dlg(parent, ctx, id, tf::kNoId);
        int rc = dlg.RunModal();
        follow = dlg.Follow();
        reopen = dlg.WantsReopen();
        if (rc == wxID_OK) {
            status(ctx, wxString::Format(L"Saved %s.  Ctrl+Z undoes this.", pathLabel(*ctx.ledger->account(id))));
            return;
        }
    }
    if (reopen) ReopenAccount(parent, ctx, id);
    else if (follow == FollowUp::Close) CloseAccount(parent, ctx, id);
    else if (follow == FollowUp::Delete) DeleteAccount(parent, ctx, id);
}

void CloseAccount(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto* a = ctx.ledger->account(id);
    if (!a) return;
    if (auto why = tf::closeBlocker(*ctx.ledger, id); !why.empty()) {
        wxMessageBox(theme::u8(why), "Close account", wxICON_INFORMATION | wxOK, parent);
        return;
    }
    CloseAccountDialog dlg(parent, ctx, id, false);
    dlg.RunModal();
}

void ReopenAccount(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto* a = ctx.ledger->account(id);
    if (!a) return;
    wxString nm = theme::u8(a->name);
    if (runOp(parent, ctx, "Reopen Account", [id](tf::Ledger& l) { tf::reopenAccount(l, id); }))
        status(ctx, wxString::Format(L"Reopened %s.  Ctrl+Z undoes this.", nm));
}

void DeleteAccount(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto* a = ctx.ledger->account(id);
    if (!a) return;
    auto& L = *ctx.ledger;
    wxString nm = theme::u8(a->name);
    std::string why = tf::deleteBlocker(L, id);
    if (why.empty()) {
        // Nothing posts here: one question, then delete (undoable).
        if (!ConfirmDelete(parent, nm, "It has no transactions.")) return;
        if (runOp(parent, ctx, "Delete Account", [id](tf::Ledger& l) { tf::deleteAccount(l, id); }))
            status(ctx, wxString::Format(L"Deleted %s.  Ctrl+Z brings it back.", nm));
        return;
    }
    auto u = tf::accountUsage(L, id);
    // built-in, has sub-accounts, or only schedules use it (nothing to move): say why
    if (u.isRoot || u.children > 0 || u.ownSplits == 0) {
        wxMessageBox(theme::u8(why), "Delete account", wxICON_INFORMATION | wxOK, parent);
        return;
    }
    CloseAccountDialog dlg(parent, ctx, id, true);
    dlg.RunModal();
}

wxString DetailsTooltip(const tf::Account& a, tf::Money rawBalance) {
    wxString t;
    auto line = [&](const wxString& s) { t += (t.empty() ? wxString() : wxString("\n")) + s; };
    if (!a.number.empty()) line("Account " + theme::u8(tf::maskAccountNumber(a.number)));
    auto cs = tf::creditStatus(a, rawBalance);
    if (cs.hasLimit) {
        line((cs.owed.cents >= 0 ? "Owes " + theme::money(cs.owed) : "Credit balance " + theme::money(-cs.owed)) + " of a " +
             theme::money(cs.limit) + " limit");
        int filled = std::clamp((cs.utilizationBp + 500) / 1000, 0, 10);
        wxString bar;
        for (int i = 0; i < 10; ++i) bar += wxString(i < filled ? L"\x25B0" : L"\x25B1");
        wxString used = theme::u8(tf::formatUtilization(cs.utilizationBp)) + " used";
        if (cs.overLimit) used = "over the limit by " + theme::money(-cs.available);
        line((cs.overLimit ? wxString("Available 0.00") : "Available " + theme::money(cs.available)) + "   " + bar + " " + used);
    }
    if (cs.hasApr) {
        wxString apr = "APR " + theme::u8(tf::formatApr(cs.aprMilli));
        if (a.aprDate.valid()) apr += " since " + theme::date(a.aprDate);
        if (cs.monthlyInterest.cents > 0) apr += ": about " + theme::money(cs.monthlyInterest) + " interest a month (estimate)";
        line(apr);
    }
    return t;
}

void AppendAccountItems(wxMenu& m, AppContext& ctx, tf::Id id, int base) {
    auto* a = ctx.ledger->account(id);
    bool group = a && !ctx.ledger->children(id).empty();
    m.Append(base, group || (a && a->parentId == tf::kNoId) ? wxString::Format("&New account in %s...\tCtrl+Shift+N", theme::u8(a->name))
                                                            : wxString("&New account...\tCtrl+Shift+N"));
    if (!a) return;
    m.Append(base + 1, "&Edit account...\tF2");
    if (a->hidden) m.Append(base + 3, "Re&open account");
    else m.Append(base + 2, "C&lose account...")->Enable(a->parentId != tf::kNoId);
    m.Append(base + 4, "&Delete account...\tDel")->Enable(a->parentId != tf::kNoId);
}

bool HandleAccountItem(int choice, wxWindow* parent, AppContext& ctx, tf::Id id, int base) {
    if (choice < base || choice > base + 4) return false;
    switch (choice - base) {
        case 0: {
            auto* a = ctx.ledger->account(id);
            bool group = a && (!ctx.ledger->children(id).empty() || a->parentId == tf::kNoId);
            NewAccount(parent, ctx, group ? id : tf::kNoId);
            break;
        }
        case 1: EditAccount(parent, ctx, id); break;
        case 2: CloseAccount(parent, ctx, id); break;
        case 3: ReopenAccount(parent, ctx, id); break;
        case 4: DeleteAccount(parent, ctx, id); break;
    }
    return true;
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    if (which == "account_new" || which == "account_new_property") {
        // account_new_property: a house, whose amount is its current value
        const bool house = which == "account_new_property";
        auto* d = new AccountFormDialog(frame, ctx, tf::kNoId, tf::kNoId);
        if (house) d->SetPreset(tf::AccountPreset::Property);
        d->NameCtrl()->ChangeValue(house ? "House" : "Joint Checking");
        d->AmountCtrl()->ChangeValue(house ? "425,000.00" : "2,500.00");
        d->DateCtrl()->SetValue("10/01/2026");  // fires the live summary
        d->ShowStatic();
        d->Body()->forcedFocus = d->DateCtrl();
        d->DateCtrl()->SetFocus();
        d->DateCtrl()->SetInsertionPointEnd();
        return d;
    }
    if (which == "account_edit_credit") {
        // the fixture's card: number masked, APR 24.99% and an 8,000.00 limit, the APR field focused
        const tf::Account* card = L.findAccount("Liabilities:Credit Card");
        if (!card) return nullptr;
        auto* d = new AccountFormDialog(frame, ctx, card->id, tf::kNoId);
        d->ShowStatic();
        d->Body()->forcedFocus = d->AprCtrl();
        d->AprCtrl()->SetFocus();
        d->AprCtrl()->SetInsertionPointEnd();
        return d;
    }
    const tf::Account* sav = L.findAccount("Assets:Savings");
    if (!sav) return nullptr;
    if (which == "account_edit") {
        auto* d = new AccountFormDialog(frame, ctx, sav->id, tf::kNoId);
        d->NameCtrl()->SetValue("High-Yield Savings");
        d->ShowStatic();
        d->Body()->forcedFocus = d->NameCtrl();
        d->NameCtrl()->SetFocus();
        d->NameCtrl()->SetInsertionPointEnd();
        return d;
    }
    if (which == "account_close") {
        auto* d = new CloseAccountDialog(frame, ctx, sav->id, true);
        d->ShowStatic();
        return d;
    }
    return nullptr;
}

}  // namespace acctui
