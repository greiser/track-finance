#include "ScheduleDialogs.h"

#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>

#include "AccountOps.h"
#include "CategoryOps.h"
#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace schedui {

namespace {

constexpr wchar_t kGlyphCheck = 0xE73E, kGlyphClose = 0xE711, kGlyphSync = 0xE895, kGlyphBell = 0xEA8F;
constexpr int kPctW = 48;  // a split line's share column ("33.3%")
const wxString kSep = wxString(L" \x203A ");
const wxString kDot = wxString(L" \x00B7 ");
const wxString kArrowR = wxString(L" \x2192 ");

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

// Gives a field the name screen readers and UI automation report (the default is the text of
// the label before it, which is not unique in a row of fields).
void nameIt(wxWindow* w, const wxString& name) {
    w->SetName(name);
    auto* acc = new SimpleAccessible(w);
    acc->name = [name](int) { return name; };
    w->SetAccessible(acc);
}

// Runs `op` as one undoable step inside a database transaction (a failure leaves nothing behind).
bool run(AppContext& ctx, const wxString& label, std::function<void(tf::Ledger&)> op, wxString* error = nullptr) {
    try {
        ctx.run(tf::makeSnapshot(theme::s8(label), [op = std::move(op)](tf::Ledger& l) {
            tf::DbTxn tx(l.db());
            op(l);
            tx.commit();
        }));
        return true;
    } catch (const std::exception& e) {
        ctx.ledger->reload();
        if (error) *error = theme::u8(e.what());
        else status(ctx, theme::u8(e.what()));
        return false;
    }
}

wxString weekdayShort(tf::Date d) {
    static const char* n[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return n[d.weekday()];
}

bool isBankLike(const tf::Account& a) {
    if (a.placeholder || a.hidden || a.parentId == tf::kNoId) return false;
    if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) return false;
    if (a.kind == tf::AccountKind::Security) return false;
    return true;
}

wxString categoryLabel(const tf::Account& a) {
    wxString full = theme::u8(a.fullName);
    if (a.type == tf::AccountType::Equity) return full;
    return full.AfterFirst(':');
}

// The category a typed label names: "Housing:Rent", or a leaf name when only one category has it.
tf::Id findCategory(const tf::Ledger& l, const wxString& text) {
    wxString t = text;
    t.Trim().Trim(false);
    if (t.empty()) return tf::kNoId;
    wxString lt = t.Lower();
    tf::Id leaf = tf::kNoId;
    int leaves = 0;
    for (auto& a : l.accounts()) {
        if (a.parentId == tf::kNoId || (a.type != tf::AccountType::Income && a.type != tf::AccountType::Expense)) continue;
        if (categoryLabel(a).Lower() == lt) return a.id;
        if (theme::u8(a.name).Lower() == lt) {
            leaf = a.id;
            ++leaves;
        }
    }
    return leaves == 1 ? leaf : tf::kNoId;
}

// Inside a snapshot op: the category, created (under the type's root) when it does not exist.
tf::Id resolveCategory(tf::Ledger& l, const wxString& text, tf::AccountType typeIfNew) {
    if (tf::Id id = findCategory(l, text)) return id;
    wxString t = text;
    t.Trim().Trim(false);
    t.Replace(kSep, ":");
    t.Replace(" > ", ":");
    if (t.empty()) throw std::runtime_error("Choose a category.");
    return tf::ensureCategoryPath(l, typeIfNew, theme::s8(t));
}

std::optional<tf::Money> parseAmount(const wxString& s) {
    wxString t = s;
    t.Trim().Trim(false);
    t.Replace("~", "");
    if (t.empty()) return std::nullopt;
    return tf::Money::parse(theme::s8(t));
}

// ---------------------------------------------------------------- next dates preview

struct PreviewRow {
    tf::Date date, nominal;
    tf::Money amount;
    wxString note;  // loan: "286.66 principal + 100.00 interest"
    bool past = false;
    bool linked = false;  // Make recurring: the transaction the schedule is made from
};

class NextDatesPanel : public wxWindow {
public:
    NextDatesPanel(wxWindow* parent, int width) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(width, 100)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &NextDatesPanel::OnPaint, this);
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(rows_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return title_;
            auto& r = rows_[id - 1];
            return theme::date(r.date) + ", " + (estimated_ ? wxString("about ") : wxString()) + theme::moneySigned(r.amount) + (r.note.empty() ? wxString() : ", " + r.note) +
                   (r.linked ? wxString(", this transaction (already entered)") : r.past ? wxString(", before today: due now") : wxString());
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        SetAccessible(acc);
    }
    void Set(const wxString& title, std::vector<PreviewRow> rows, bool estimated, const wxString& footnote, int visibleRows) {
        title_ = title;
        rows_ = std::move(rows);
        estimated_ = estimated;
        foot_ = footnote;
        bool loan = std::any_of(rows_.begin(), rows_.end(), [](const PreviewRow& r) { return !r.note.empty(); });
        rowH_ = loan ? 40 : 28;
        int h = 30 + visibleRows * rowH_ + (foot_.empty() ? 6 : 30);
        SetMinSize(wxSize(GetMinSize().x, h));
        Refresh();
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        auto sz = GetClientSize();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius + 2, c.surfaceAlt, c.border);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(title_, 14, 9);
        int y = 30;
        for (size_t i = 0; i < rows_.size(); ++i) {
            auto& r = rows_[i];
            if (y + rowH_ > sz.y - (foot_.empty() ? 0 : 24)) break;
            if (i > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(14, y, sz.x - 14, y);
            }
            int ty = y + 6;
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(r.past ? c.negative : c.textMuted);
            wxString wd = weekdayShort(r.date);
            dc.DrawText(wd, 14, ty);
            dc.SetTextForeground(r.past ? c.negative : c.text);
            dc.DrawText(theme::date(r.date), 50, ty);
            int x = 50 + dc.GetTextExtent(theme::date(r.date)).x + 8;
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            if (r.linked) dc.DrawText("this transaction (already entered)", x, ty + 2);
            else if (r.past) dc.DrawText("before today: due now", x, ty + 2);
            else if (r.date != r.nominal) dc.DrawText("moved from " + weekdayShort(r.nominal) + " " + theme::date(r.nominal).Left(5), x, ty + 2);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(r.amount.cents > 0 ? c.positive : c.text);
            wxString amt = (estimated_ ? wxString("~") : wxString()) + (r.amount.cents > 0 ? "+" : "") + theme::money(r.amount.abs());
            theme::drawTextRight(dc, amt, sz.x - 14, ty);
            if (!r.note.empty()) {
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, r.note, sz.x - 14, ty + 18);
            }
            y += rowH_;
        }
        if (!foot_.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, foot_, 14, sz.y - 22, sz.x - 28);
        }
    }
    wxString title_, foot_;
    std::vector<PreviewRow> rows_;
    bool estimated_ = false;
    int rowH_ = 28;
};

// The amount effect of the template on its account for the direction chips.
enum Dir { kPayment = 0, kDeposit = 1, kTransfer = 2 };

wxString dayItem(int d) { return theme::u8(tf::dayOrdinal(d)); }
std::vector<wxString> dayItems() {
    std::vector<wxString> v;
    for (int d = 1; d <= 31; ++d) v.push_back(dayItem(d));
    v.push_back("last day");
    return v;
}
int dayIndex(int day) { return day >= tf::kLastDay ? 31 : std::clamp(day, 1, 31) - 1; }
int dayFromIndex(int i) { return i >= 31 ? tf::kLastDay : i + 1; }

std::vector<wxString> weekdayItems() { return {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"}; }
std::vector<wxString> monthItems() {
    return {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
}

// ---------------------------------------------------------------- schedule editor

class ScheduleEditor : public ModalCard {
public:
    ScheduleEditor(wxWindow* parent, AppContext& ctx, const tf::Schedule& init, bool isNew, tf::Id linkTxn)
        : ModalCard(parent, isNew ? "New schedule" : "Edit schedule", "", 1120), ctx_(ctx), orig_(init), isNew_(isNew), linkTxn_(linkTxn) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        FormPanel* B = Body();
        today_ = Today(ctx_);
        if (linkTxn_) {
            if (auto t = L.transaction(linkTxn_)) linkDate_ = t->date;
        }
        if (!isNew_) {
            auto info = tf::scheduleInfo(L, init, today_);
            SetHeading("Edit schedule", ScheduleName(init) + kDot + theme::u8(tf::describeRule(init.rec)) + kDot +
                                            StatusText(info, today_));
        } else {
            SetHeading(linkTxn ? "Make recurring" : "New schedule",
                       linkTxn ? wxString("A schedule from this transaction; it counts as the first payment.")
                               : wxString("A bill, paycheck or transfer that repeats. Enter saves it."));
        }
        for (auto& a : L.accounts()) {
            if (isBankLike(a) || a.id == init.accountId) {
                acctIds_.push_back(a.id);
                acctNames_.push_back(theme::u8(a.name));
            }
            if (a.parentId != tf::kNoId && !a.hidden && !a.placeholder && (a.type == tf::AccountType::Income || a.type == tf::AccountType::Expense))
                catLabels_.Add(categoryLabel(a));
        }
        wxArrayString payees;
        for (auto& p : L.payees()) payees.Add(theme::u8(p));

        auto* cols = new wxBoxSizer(wxHORIZONTAL);
        // ------------------------------------------------ what
        auto* what = new wxFlexGridSizer(2, 4, 10);
        what->AddGrowableCol(1, 1);
        auto label = [&](wxFlexGridSizer* g, const wxString& s) {
            auto* l = B->AddLabel(s, true);
            l->SetMinSize(wxSize(84, -1));
            g->Add(l, 0, wxTOP, 9);
            return l;
        };
        auto section = [&](wxSizer* into, const wxString& s) {
            auto* h = B->AddNote(s, c.textMuted);
            h->SetFont(theme::font(Font::SmallBold));
            into->Add(h, 0, wxBOTTOM | wxLEFT, 6);
        };
        label(what, "&Payee");
        payee_ = B->AddText(theme::u8(init.payee), 0, "Who is paid, or who pays you");
        nameIt(payee_, "Payee");
        if (!ctx_.screenshotMode && !payees.empty()) payee_->AutoComplete(payees);
        what->Add(payee_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label(what, "Na&me");
        name_ = B->AddText(init.name == init.payee ? wxString() : theme::u8(init.name), 0, "Same as the payee");
        nameIt(name_, "Name");
        what->Add(name_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label(what, "&Type");
        type_ = new ChoiceChips(B, "Type", {"Payment", "Deposit", "Transfer"});
        what->Add(type_, 0, wxTOP | wxBOTTOM, 4);
        label(what, "&Amount");
        auto* amtRow = new wxBoxSizer(wxHORIZONTAL);
        amount_ = B->AddText({}, wxTE_RIGHT, "0.00");
        nameIt(amount_, "Amount");
        amount_->SetMinSize(wxSize(130, -1));
        amtRow->Add(amount_, 0, wxALL, FormPanel::kFieldPad);
        est_ = new ChoiceChips(B, "Amount is", {"Exactly", "About"});
        amtRow->Add(est_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
        what->Add(amtRow, 1, wxEXPAND);
        acctLabel_ = label(what, "A&ccount");
        account_ = new PickerBox(B, "Account");
        what->Add(account_, 1, wxEXPAND | wxTOP | wxBOTTOM, 2);
        catLabel_ = label(what, "Cate&gory");
        auto* catCol = new wxBoxSizer(wxVERTICAL);
        auto* catRow = new wxBoxSizer(wxHORIZONTAL);
        category_ = B->AddText({}, 0, "e.g. Housing:Rent, Salary");
        nameIt(category_, "Category");
        if (!ctx_.screenshotMode) category_->AutoComplete(catLabels_);
        catRow->Add(category_, 1, wxALL, FormPanel::kFieldPad);
        toAcct_ = new PickerBox(B, "To account");
        catRow->Add(toAcct_, 1, wxEXPAND | wxTOP | wxBOTTOM, 2);
        splitBtn_ = new FlatButton(B, L"Split\x2026", ButtonStyle::Ghost);
        splitBtn_->SetAccessibleName("Split into several categories");
        catRow->Add(splitBtn_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        catCol->Add(catRow, 0, wxEXPAND);
        linesBox_ = new wxBoxSizer(wxVERTICAL);
        catCol->Add(linesBox_, 0, wxEXPAND);
        auto* linesFoot = new wxBoxSizer(wxHORIZONTAL);
        addLine_ = new FlatButton(B, "+ Add line", ButtonStyle::Ghost);
        linesFoot->Add(addLine_, 0, wxALIGN_CENTER_VERTICAL);
        linesTotal_ = B->AddNote({}, c.textMuted);
        linesFoot->AddStretchSpacer(1);
        linesFoot->Add(linesTotal_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 40 + kPctW);
        catCol->Add(linesFoot, 0, wxEXPAND | wxTOP, 2);
        catNote_ = B->AddNote({}, c.textMuted);
        catCol->Add(catNote_, 0, wxLEFT | wxTOP, 4);
        what->Add(catCol, 1, wxEXPAND);
        label(what, "M&emo");
        memo_ = B->AddText(theme::u8(init.memo), 0, "Optional");
        nameIt(memo_, "Memo");
        what->Add(memo_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);

        auto* left = new wxBoxSizer(wxVERTICAL);
        section(left, "WHAT");
        left->Add(what, 0, wxEXPAND);
        left->SetMinSize(wxSize(470, -1));

        // ------------------------------------------------ when
        auto* when = new wxFlexGridSizer(2, 4, 10);
        when->AddGrowableCol(1, 1);
        label(when, "&Repeats");
        freq_ = new ChoiceChips(B, "Repeats", {"Once", "Daily", "Weekly", "Twice a month", "Monthly", "Yearly"});
        when->Add(freq_, 0, wxTOP | wxBOTTOM, 4);
        detailLabel_ = label(when, "Every");
        auto* det = new wxBoxSizer(wxHORIZONTAL);
        every_ = B->AddText("1", wxTE_RIGHT);
        nameIt(every_, "Every");
        every_->SetMinSize(wxSize(40, -1));
        det->Add(every_, 0, wxALL, FormPanel::kFieldPad);
        unit_ = B->AddLabel("months", true);
        det->Add(unit_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 6);
        onLabel_ = B->AddLabel("on the", true);
        det->Add(onLabel_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        by_ = new ChoiceChips(B, "Monthly by", {"Date", "Weekday"});
        det->Add(by_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        nth_ = new PickerBox(B, "Which week");
        nth_->SetItems({"first", "second", "third", "fourth", "last"}, 0);
        nth_->SetMinSize(wxSize(100, 36));
        det->Add(nth_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        month_ = new PickerBox(B, "Month");
        month_->SetItems(monthItems(), 0);
        month_->SetMinSize(wxSize(120, 36));
        det->Add(month_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        day1_ = new PickerBox(B, "Day");
        day1_->SetItems(dayItems(), 0);
        day1_->SetMinSize(wxSize(96, 36));
        det->Add(day1_, 0, wxALIGN_CENTER_VERTICAL);
        andLabel_ = B->AddLabel("and the", true);
        det->Add(andLabel_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        day2_ = new PickerBox(B, "Second day");
        day2_->SetItems(dayItems(), 31);
        day2_->SetMinSize(wxSize(96, 36));
        det->Add(day2_, 0, wxALIGN_CENTER_VERTICAL);
        weekday_ = new PickerBox(B, "Weekday");
        weekday_->SetItems(weekdayItems(), 1);
        weekday_->SetMinSize(wxSize(118, 36));
        det->Add(weekday_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 0);
        when->Add(det, 1, wxEXPAND);

        label(when, "&Starts");
        auto* startRow = new wxBoxSizer(wxHORIZONTAL);
        start_ = B->AddText({}, 0, "mm/dd/yyyy");
        nameIt(start_, "Starts");
        start_->SetMinSize(wxSize(112, -1));
        startRow->Add(start_, 0, wxALL, FormPanel::kFieldPad);
        auto* endsL = B->AddLabel("e&nds", true);
        startRow->Add(endsL, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 10);
        ends_ = new PickerBox(B, "Ends");
        ends_->SetItems({"never", "on a date", "after"}, 0);
        ends_->SetMinSize(wxSize(118, 36));
        startRow->Add(ends_, 0, wxALIGN_CENTER_VERTICAL);
        endDate_ = B->AddText({}, 0, "mm/dd/yyyy");
        nameIt(endDate_, "End date");
        endDate_->SetMinSize(wxSize(112, -1));
        startRow->Add(endDate_, 0, wxALL, FormPanel::kFieldPad);
        endCount_ = B->AddText({}, wxTE_RIGHT, "12");
        nameIt(endCount_, "Number of times");
        endCount_->SetMinSize(wxSize(44, -1));
        startRow->Add(endCount_, 0, wxALL, FormPanel::kFieldPad);
        timesL_ = B->AddLabel("times", true);
        startRow->Add(timesL_, 0, wxALIGN_CENTER_VERTICAL);
        when->Add(startRow, 1, wxEXPAND);

        label(when, "Wee&kends");
        adjust_ = new PickerBox(B, "Weekends and holidays");
        adjust_->SetItems({"Keep the date", "Move to the business day before", "Move to the next business day"}, 0);
        when->Add(adjust_, 1, wxEXPAND | wxTOP | wxBOTTOM, 2);

        label(when, "&When due");
        auto* modeRow = new wxBoxSizer(wxHORIZONTAL);
        mode_ = new ChoiceChips(B, "When due", {"Remind me", "Enter automatically"});
        modeRow->Add(mode_, 0, wxALIGN_CENTER_VERTICAL);
        days_ = B->AddText("3", wxTE_RIGHT);
        nameIt(days_, "Days ahead");
        days_->SetMinSize(wxSize(36, -1));
        modeRow->Add(days_, 0, wxALL | wxALIGN_CENTER_VERTICAL, FormPanel::kFieldPad);
        daysL_ = B->AddLabel("days ahead", true);
        modeRow->Add(daysL_, 0, wxALIGN_CENTER_VERTICAL);
        when->Add(modeRow, 1, wxEXPAND);

        auto* right = new wxBoxSizer(wxVERTICAL);
        section(right, "WHEN");
        right->Add(when, 0, wxEXPAND);
        right->AddSpacer(10);
        preview_ = new NextDatesPanel(B, 500);
        right->Add(preview_, 0, wxEXPAND | wxLEFT, 94);
        right->SetMinSize(wxSize(560, -1));

        cols->Add(left, 0, wxEXPAND);
        cols->AddSpacer(36);
        cols->Add(right, 1, wxEXPAND);
        Content()->Add(cols, 0, wxEXPAND);
        summary_ = B->AddNote({}, c.text);
        summary_->SetFont(theme::font(Font::Body));
        Content()->AddSpacer(12);
        Content()->Add(summary_, 0, wxEXPAND | wxLEFT, 2);
        error_ = B->AddNote({}, c.negative);
        Content()->Add(error_, 0, wxEXPAND | wxLEFT | wxTOP, 2);
        error_->Hide();

        // footer
        if (!isNew_) {
            auto* del = new FlatButton(B, "Delete", ButtonStyle::Danger);
            del->SetAccessibleName("Delete schedule");
            del->onClick = [this] { follow_ = 1; Cancel(); };
            auto* pause = new FlatButton(B, init.paused ? "Resume" : "Pause", ButtonStyle::Ghost);
            pause->onClick = [this] { follow_ = 2; Cancel(); };
            FooterLeft()->Add(del, 0);
            FooterLeft()->Add(pause, 0, wxLEFT, 4);
        }
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* save = new FlatButton(B, isNew_ ? "Create schedule" : "Save changes", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        save->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        LoadFrom(init);
        DateField::Attach(start_, ctx_);
        DateField::Attach(endDate_, ctx_);

        // events
        auto changed = [this](wxCommandEvent& e) { if (!loading_) Recompute(); e.Skip(); };
        for (auto* t : {amount_, every_, endDate_, endCount_, days_, category_}) t->Bind(wxEVT_TEXT, changed);
        start_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            if (!loading_) {
                FollowStart();
                Recompute();
            }
            e.Skip();
        });
        type_->onChange = [this](int) { SyncVisibility(); Recompute(); };
        est_->onChange = [this](int) { Recompute(); };
        freq_->onChange = [this](int) {
            FollowStart();
            SyncVisibility();
            Recompute();
        };
        by_->onChange = [this](int) { SyncVisibility(); Recompute(); };
        mode_->onChange = [this](int m) {
            if (!daysTouched_) days_->ChangeValue(m == 1 ? "0" : "3");
            SyncVisibility();
            Recompute();
        };
        days_->Bind(wxEVT_CHAR, [this](wxKeyEvent& e) { daysTouched_ = true; e.Skip(); });
        type_->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { typeTouched_ = true; e.Skip(); });
        type_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) { typeTouched_ = true; e.Skip(); });
        // (on leaving the field: while typing, autocomplete may briefly show another category)
        for (auto* t : {payee_, category_})
            t->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
                if (!loading_) InferType();
                e.Skip();
            });
        for (auto* p : {day1_, day2_, weekday_, nth_, month_}) p->onChange = [this](int) { dayTouched_ = true; Recompute(); };
        ends_->onChange = [this](int) { SyncVisibility(); Recompute(); };
        adjust_->onChange = [this](int) { Recompute(); };
        account_->onChange = [this](int) { RefreshToAccounts(); Recompute(); };
        toAcct_->onChange = [this](int) { Recompute(); };
        splitBtn_->onClick = [this] { StartSplit(); };
        addLine_->onClick = [this] { AddLine({}, {}, {}); Refit(); Recompute(); };
        initialFocus = payee_;
        SyncVisibility();
        Recompute();
    }

    tf::Id SavedId() const { return savedId_; }
    int Follow() const { return follow_; }
    wxTextCtrl* PayeeCtrl() const { return payee_; }
    wxTextCtrl* AmountCtrl() const { return amount_; }

private:
    struct Line {
        wxTextCtrl* cat;
        wxTextCtrl* amt;
        wxStaticText* pct;  // the line's share of the total
        IconButton* del;
        wxBoxSizer* row;
        std::string memo;
    };

    void LoadFrom(const tf::Schedule& s) {
        loading_ = true;
        auto& L = *ctx_.ledger;
        int ai = 0;
        for (size_t i = 0; i < acctIds_.size(); ++i)
            if (acctIds_[i] == s.accountId) ai = static_cast<int>(i);
        if (s.accountId == tf::kNoId) {
            // default: the first bank account
            for (size_t i = 0; i < acctIds_.size(); ++i)
                if (auto* a = L.account(acctIds_[i]); a && a->kind == tf::AccountKind::Bank) { ai = static_cast<int>(i); break; }
        }
        account_->SetItems(acctNames_, acctIds_.empty() ? -1 : ai);
        tf::Money amt = s.amount();
        tf::Id counter = s.counterId();
        auto* ca = L.account(counter);
        bool transfer = ca && (ca->type == tf::AccountType::Asset || ca->type == tf::AccountType::Liability);
        int dir = transfer ? kTransfer : (amt.cents > 0 ? kDeposit : kPayment);
        type_->SetSelection(dir);
        if (!amt.isZero()) amount_->ChangeValue(theme::money(amt.abs()));
        est_->SetSelection(s.estimated ? 1 : 0);
        RefreshToAccounts();
        if (transfer)
            for (size_t i = 0; i < toIds_.size(); ++i)
                if (toIds_[i] == counter) toAcct_->SetSelection(static_cast<int>(i));
        if (ca && !transfer) category_->ChangeValue(categoryLabel(*ca));
        if (s.splits.size() > 2) {
            int sign = dir == kDeposit ? 1 : -1;
            for (auto& sp : s.splits) {
                if (sp.accountId == s.accountId) continue;
                auto* a = L.account(sp.accountId);
                tf::Money v = sign > 0 ? -sp.amount : sp.amount;
                AddLine(a ? categoryLabel(*a) : wxString(), theme::moneySigned(v).Mid(v.cents > 0 ? 1 : 0), sp.memo);
            }
        }
        auto& r = s.rec;
        int fi = 4;
        switch (r.freq) {
            case tf::Freq::Once: fi = 0; break;
            case tf::Freq::Daily: fi = 1; break;
            case tf::Freq::Weekly: fi = 2; break;
            case tf::Freq::SemiMonthly: fi = 3; break;
            case tf::Freq::Monthly:
            case tf::Freq::MonthlyNth: fi = 4; break;
            case tf::Freq::Yearly: fi = 5; break;
        }
        freq_->SetSelection(fi);
        by_->SetSelection(r.freq == tf::Freq::MonthlyNth ? 1 : 0);
        every_->ChangeValue(wxString::Format("%d", std::max(1, r.interval)));
        day1_->SetSelection(dayIndex(r.day1));
        day2_->SetSelection(dayIndex(r.day2));
        weekday_->SetSelection(std::clamp(r.weekday, 0, 6));
        nth_->SetSelection(std::clamp(r.nth, 1, 5) - 1);
        month_->SetSelection(std::clamp(r.month, 1, 12) - 1);
        start_->ChangeValue(theme::date(r.start.valid() ? r.start : today_));
        ends_->SetSelection(static_cast<int>(r.endMode));
        if (r.endDate.valid()) endDate_->ChangeValue(theme::date(r.endDate));
        endCount_->ChangeValue(r.endCount > 0 ? wxString::Format("%d", r.endCount) : wxString());
        adjust_->SetSelection(static_cast<int>(r.adjust));
        mode_->SetSelection(s.mode == tf::ScheduleMode::Auto ? 1 : 0);
        days_->ChangeValue(wxString::Format("%d", s.remindDays));
        dayTouched_ = !isNew_ || s.rec.start.valid();
        loading_ = false;
    }

    void RefreshToAccounts() {
        tf::Id keep = toAcct_->Selection() >= 0 && toAcct_->Selection() < static_cast<int>(toIds_.size()) ? toIds_[toAcct_->Selection()] : tf::kNoId;
        toIds_.clear();
        std::vector<wxString> names;
        tf::Id self = CurrentAccount();
        int sel = -1;
        for (size_t i = 0; i < acctIds_.size(); ++i) {
            if (acctIds_[i] == self) continue;
            if (acctIds_[i] == keep) sel = static_cast<int>(toIds_.size());
            toIds_.push_back(acctIds_[i]);
            names.push_back(acctNames_[i]);
        }
        toAcct_->SetItems(names, sel);
    }

    tf::Id CurrentAccount() const {
        int i = account_->Selection();
        return i >= 0 && i < static_cast<int>(acctIds_.size()) ? acctIds_[i] : tf::kNoId;
    }

    // Start date typed: the day, weekday and month follow it until the user picks them.
    void FollowStart() {
        auto d = tf::Date::parse(theme::s8(start_->GetValue()));
        if (!d || dayTouched_) return;
        auto r = tf::recurrenceFrom(freq_->Selection() == 3 ? tf::Freq::SemiMonthly : tf::Freq::Monthly, *d);
        day1_->SetSelection(dayIndex(r.day1));
        if (freq_->Selection() == 3) day2_->SetSelection(dayIndex(r.day2));
        weekday_->SetSelection(r.weekday);
        nth_->SetSelection(r.nth - 1);
        month_->SetSelection(r.month - 1);
    }

    void AddLine(const wxString& cat, const wxString& amt, const std::string& memo) {
        FormPanel* B = Body();
        Line ln;
        ln.row = new wxBoxSizer(wxHORIZONTAL);
        ln.cat = B->AddText(cat, 0, "Category");
        nameIt(ln.cat, wxString::Format("Line %d category", static_cast<int>(lines_.size()) + 1));
        if (!ctx_.screenshotMode) ln.cat->AutoComplete(catLabels_);
        ln.amt = B->AddText(amt, wxTE_RIGHT, "0.00");
        nameIt(ln.amt, wxString::Format("Line %d amount", static_cast<int>(lines_.size()) + 1));
        ln.amt->SetMinSize(wxSize(96, -1));
        ln.pct = new wxStaticText(B, wxID_ANY, {}, wxDefaultPosition, wxSize(kPctW, -1), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
        ln.pct->SetForegroundColour(colors().textMuted);
        ln.del = new IconButton(B, kGlyphClose, "Remove line");
        ln.memo = memo;
        ln.row->Add(ln.cat, 1, wxALL, FormPanel::kFieldPad);
        ln.row->Add(ln.amt, 0, wxALL, FormPanel::kFieldPad);
        ln.row->InsertSpacer(1, 4);
        ln.row->Add(ln.pct, 0, wxALIGN_CENTER_VERTICAL);
        ln.row->Add(ln.del, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 2);
        linesBox_->Add(ln.row, 0, wxEXPAND | wxBOTTOM, 3);
        ln.amt->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { if (!loading_) Recompute(); e.Skip(); });
        ln.cat->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { if (!loading_) Recompute(); e.Skip(); });
        wxTextCtrl* key = ln.amt;
        // after the click returns: the line's own remove button is among the windows deleted
        ln.del->onClick = [this, key] { CallAfter([this, key] { RemoveLine(key); }); };
        lines_.push_back(ln);
        SyncVisibility();
    }

    void RemoveLine(wxTextCtrl* key) {
        for (size_t i = 0; i < lines_.size(); ++i)
            if (lines_[i].amt == key) {
                auto ln2 = lines_[i];
                lines_.erase(lines_.begin() + static_cast<long>(i));
                linesBox_->Detach(ln2.row);
                ln2.row->Clear(true);
                delete ln2.row;
                break;
            }
        SyncVisibility();
        Refit();
        Recompute();
    }

    void StartSplit() {
        if (!lines_.empty()) return;
        loading_ = true;
        AddLine(category_->GetValue(), amount_->GetValue(), {});
        AddLine({}, {}, {});
        loading_ = false;
        SyncVisibility();
        Refit();
        lines_.back().cat->SetFocus();
        Recompute();
    }

    bool Split() const { return !lines_.empty(); }

    // Until the user picks a type: a category of an income type, or words like "paycheck" or
    // "salary", make it a deposit; an expense category makes it a payment.
    void InferType() {
        if (typeTouched_ || !isNew_ || type_->Selection() == kTransfer) return;
        int want = -1;
        if (tf::Id id = findCategory(*ctx_.ledger, category_->GetValue())) {
            auto* a = ctx_.ledger->account(id);
            want = a && a->type == tf::AccountType::Income ? kDeposit : kPayment;
        } else {
            wxString t = (payee_->GetValue() + " " + category_->GetValue()).Lower();
            for (const char* w : {"paycheck", "payroll", "salary", "wage", "income", "deposit", "refund", "dividend", "interest income", "bonus"})
                if (t.Contains(w)) want = kDeposit;
        }
        if (want >= 0 && want != type_->Selection()) {
            type_->SetSelection(want);
            SyncVisibility();
        }
    }

    void SyncVisibility() {
        int f = freq_->Selection();
        bool transfer = type_->Selection() == kTransfer;
        bool split = Split() && !transfer;
        bool monthly = f == 4;
        bool nthMode = monthly && by_->Selection() == 1;
        category_->Show(!transfer && !split);
        toAcct_->Show(transfer);
        splitBtn_->Show(!transfer && !split);
        addLine_->Show(split);
        linesTotal_->Show(split);
        for (auto& ln : lines_) {
            ln.cat->Show(split);
            ln.amt->Show(split);
            ln.pct->Show(split);
            ln.del->Show(split);
        }
        catLabel_->SetLabel(transfer ? "&To account" : split ? "Cate&gories" : "Cate&gory");
        amount_->SetEditable(!split);
        bool hasDetail = f != 0;
        detailLabel_->Show(hasDetail);
        detailLabel_->SetLabel(f == 3 ? "On the" : "Every");
        bool showEvery = f == 1 || f == 2 || f == 4 || f == 5;
        every_->Show(showEvery);
        unit_->Show(showEvery);
        static const char* units[] = {"", "days", "weeks", "", "months", "years"};
        int n = 1;
        every_->GetValue().ToInt(&n);
        wxString u = units[f];
        if (n == 1 && !u.empty()) u = u.Left(u.length() - 1);
        unit_->SetLabel(u);
        onLabel_->Show(f == 2 || f == 4 || f == 5);
        onLabel_->SetLabel(f == 2 || f == 5 ? "on" : "on the");
        by_->Show(monthly);
        nth_->Show(nthMode);
        weekday_->Show(f == 2 || nthMode);
        month_->Show(f == 5);
        day1_->Show(f == 3 || (monthly && !nthMode) || f == 5);
        andLabel_->Show(f == 3);
        day2_->Show(f == 3);
        int e = ends_->Selection();
        ends_->Show(f != 0);
        endDate_->Show(f != 0 && e == 1);
        endCount_->Show(f != 0 && e == 2);
        timesL_->Show(f != 0 && e == 2);
        bool remind = mode_->Selection() == 0;
        daysL_->SetLabel(remind ? "days ahead" : "days early");
        Body()->Layout();
        Body()->Refresh();
        GrowToFit();  // a taller preview / note must not squeeze the footer buttons
    }

    // Reads the When section. Fills err on a problem.
    tf::Recurrence ReadRule(wxString& err) const {
        tf::Recurrence r;
        auto d = tf::Date::parse(theme::s8(start_->GetValue()));
        if (!d) err = "Enter the first date as mm/dd/yyyy.";
        r.start = d ? *d : tf::Date();
        int n = 1;
        if (!every_->GetValue().ToInt(&n) || n < 1 || n > 999) {
            if (every_->IsShown() && err.empty()) err = "\"Every\" must be a number from 1 to 999.";
            n = 1;
        }
        r.interval = n;
        switch (freq_->Selection()) {
            case 0: r.freq = tf::Freq::Once; break;
            case 1: r.freq = tf::Freq::Daily; break;
            case 2: r.freq = tf::Freq::Weekly; break;
            case 3: r.freq = tf::Freq::SemiMonthly; r.interval = 1; break;
            case 5: r.freq = tf::Freq::Yearly; break;
            default: r.freq = by_->Selection() == 1 ? tf::Freq::MonthlyNth : tf::Freq::Monthly; break;
        }
        r.day1 = dayFromIndex(day1_->Selection());
        r.day2 = dayFromIndex(day2_->Selection());
        r.weekday = weekday_->Selection();
        r.nth = nth_->Selection() + 1;
        r.month = month_->Selection() + 1;
        r.endMode = static_cast<tf::EndMode>(std::max(0, ends_->Selection()));
        if (r.freq == tf::Freq::Once) r.endMode = tf::EndMode::Never;
        if (r.endMode == tf::EndMode::OnDate) {
            auto e = tf::Date::parse(theme::s8(endDate_->GetValue()));
            if (!e && err.empty()) err = "Enter the end date as mm/dd/yyyy.";
            r.endDate = e ? *e : tf::Date();
        }
        if (r.endMode == tf::EndMode::AfterCount) {
            int c = 0;
            if ((!endCount_->GetValue().ToInt(&c) || c < 1) && err.empty()) err = "Enter how many times (1 or more).";
            r.endCount = std::max(0, c);
        }
        r.adjust = static_cast<tf::WeekendAdjust>(std::max(0, adjust_->Selection()));
        if (err.empty()) err = theme::u8(tf::validateRule(r));
        return r;
    }

    // The amount in the type's direction (positive); split: the lines' total.
    std::optional<tf::Money> ReadAmount() const {
        if (Split()) {
            tf::Money t;
            for (auto& ln : lines_) {
                if (ln.amt->GetValue().Strip(wxString::both).empty()) continue;
                auto v = parseAmount(ln.amt->GetValue());
                if (!v) return std::nullopt;
                t += *v;
            }
            return t;
        }
        auto v = parseAmount(amount_->GetValue());
        if (!v) return std::nullopt;
        return v->abs();
    }

    void Recompute() {
        if (loading_) return;
        auto& L = *ctx_.ledger;
        wxString err;
        tf::Recurrence r = ReadRule(err);
        auto amt = ReadAmount();
        int dir = type_->Selection();
        int sign = dir == kDeposit ? 1 : -1;
        if (Split() && amt) {
            amount_->ChangeValue(theme::money(*amt));
            linesTotal_->SetLabel("Total " + theme::money(*amt));
        }
        // each line's share of the total, once two lines have amounts
        int priced = 0;
        for (auto& ln : lines_)
            if (parseAmount(ln.amt->GetValue())) ++priced;
        for (auto& ln : lines_) {
            auto v = parseAmount(ln.amt->GetValue());
            ln.pct->SetLabel(amt && v && priced >= 2 ? theme::u8(tf::formatShare(*v, *amt)) : wxString());
        }
        // category note: what will be created
        wxString note;
        if (dir != kTransfer && !Split()) {
            wxString t = category_->GetValue().Strip(wxString::both);
            if (!t.empty() && !findCategory(L, t))
                note = wxString::Format(L"New %s category \x201C%s\x201D will be created.", dir == kDeposit ? "income" : "expense", t);
        }
        catNote_->SetLabel(note);
        catNote_->Show(!note.empty());
        // preview
        std::vector<PreviewRow> rows;
        int past = 0;
        wxString foot;
        if (err.empty() && r.start.valid()) {
            tf::OccRecords recs = isNew_ ? tf::OccRecords() : tf::occRecords(L, orig_.id);
            tf::Money a = amt ? tf::Money(sign * amt->cents) : tf::Money();
            std::vector<tf::Date> pastDates;
            // Make recurring: the source transaction stands for its occurrence (linked on save), so
            // that date is shown as already entered, never as due
            std::optional<tf::Occurrence> linked = linkTxn_ ? tf::occurrenceForTxnDate(r, linkDate_) : std::nullopt;
            tf::forEachOccurrence(r, [&](const tf::Occurrence& o) {
                if (recs.count(o.nominal.ymd) && recs[o.nominal.ymd].state != tf::OccState::Postponed) return true;
                if (linked && o.nominal == linked->nominal) {
                    PreviewRow pr{o.date, o.nominal, a, {}, false};
                    pr.linked = true;
                    rows.push_back(pr);
                    return rows.size() < 7;
                }
                if (o.date < today_) {
                    ++past;
                    pastDates.push_back(o.date);
                    if (past <= 2) rows.push_back({o.date, o.nominal, a, {}, true});
                    return past < 400;
                }
                rows.push_back({o.date, o.nominal, a, {}, false});
                return rows.size() < 7;
            });
            if (past > 2) {
                // keep the two latest past dates
                rows.erase(std::remove_if(rows.begin(), rows.end(), [](const PreviewRow& p) { return p.past; }), rows.end());
                std::vector<PreviewRow> lastPast;
                for (size_t i = pastDates.size() >= 2 ? pastDates.size() - 2 : 0; i < pastDates.size(); ++i)
                    lastPast.push_back({pastDates[i], pastDates[i], a, {}, true});
                rows.insert(rows.begin(), lastPast.begin(), lastPast.end());
                std::stable_sort(rows.begin(), rows.end(), [](const PreviewRow& x, const PreviewRow& y) { return x.date < y.date; });
            }
            if (rows.size() > 7) rows.resize(7);
            if (past > 0)
                foot = wxString::Format("%d date%s before today will be listed as due when you save.", past, past == 1 ? "" : "s");
            int total = tf::occurrenceCount(r);
            if (foot.empty() && total > 0) foot = wxString::Format("%d payment%s in all; the last on %s.", total, total == 1 ? "" : "s",
                                                                    theme::date(tf::firstOccurrences(r, total).back().date));
        }
        preview_->Set(rows.empty() && !err.empty() ? wxString("NEXT DATES") : wxString("NEXT DATES"), rows, est_->Selection() == 1, foot, 7);
        // summary sentence
        wxString sum;
        if (err.empty()) {
            wxString who = payee_->GetValue().Strip(wxString::both);
            wxString what = amt ? (est_->Selection() == 1 ? wxString("about ") : wxString()) + theme::money(*amt) : wxString("an amount");
            wxString acct = account_->Value();
            if (dir == kDeposit) sum = what + " into " + acct;
            else if (dir == kTransfer) sum = what + " from " + acct + " to " + (toAcct_->Value().empty() ? wxString("another account") : toAcct_->Value());
            else sum = what + " from " + acct;
            if (!who.empty()) sum = (dir == kDeposit ? "From " + who + ": " : who + ": ") + sum;
            sum += ", " + theme::u8(tf::describeRuleFull(r)).Lower().Left(1) + theme::u8(tf::describeRuleFull(r)).Mid(1);
            int days = 0;
            days_->GetValue().ToInt(&days);
            if (mode_->Selection() == 1) sum += days > 0 ? wxString::Format(". Entered automatically %d day%s early.", days, days == 1 ? "" : "s")
                                                         : wxString(". Entered automatically on the day.");
            else sum += days > 0 ? wxString::Format(". Reminds you %d day%s ahead.", days, days == 1 ? "" : "s") : wxString(". Reminds you on the day.");
        }
        summary_->SetLabel(sum);
        summary_->Wrap(1060);
        SyncVisibility();
        if (!err.empty() && shownError_) ShowError(err);
    }

    void ShowError(const wxString& e) {
        error_->SetLabel(e);
        error_->Show(!e.empty());
        shownError_ = !e.empty();
        Refit();
    }

    // Plain data for the snapshot op (no window pointers).
    struct Form {
        tf::Schedule s;     // everything except the splits
        int dir = kPayment;
        tf::Money amount;   // positive, in the type's direction
        wxString category;
        tf::Id toAccount = tf::kNoId;
        std::vector<std::tuple<wxString, tf::Money, std::string>> lines;  // category, amount (direction), memo
    };

    static tf::Schedule Materialize(tf::Ledger& l, const Form& f) {
        tf::Schedule s = f.s;
        int sign = f.dir == kDeposit ? 1 : -1;
        s.splits.clear();
        if (f.dir == kTransfer) {
            tf::setSimpleTemplate(s, s.accountId, f.toAccount, tf::Money(-f.amount.cents));
        } else if (!f.lines.empty()) {
            tf::Money total;
            std::vector<tf::ScheduleSplit> others;
            for (auto& [cat, v, memo] : f.lines) {
                tf::AccountType t = (sign > 0) == (v.cents >= 0) ? (sign > 0 ? tf::AccountType::Income : tf::AccountType::Expense)
                                                                 : tf::AccountType::Expense;
                tf::Id id = resolveCategory(l, cat, t);
                others.push_back({id, tf::Money(-sign * v.cents), memo});
                total += v;
            }
            s.splits.push_back({s.accountId, tf::Money(sign * total.cents), ""});
            for (auto& o : others) s.splits.push_back(o);
        } else {
            tf::Id id = resolveCategory(l, f.category, sign > 0 ? tf::AccountType::Income : tf::AccountType::Expense);
            tf::setSimpleTemplate(s, s.accountId, id, tf::Money(sign * f.amount.cents));
        }
        return s;
    }

    void Submit() {
        InferType();
        wxString err;
        Form f;
        f.s = orig_;
        f.s.rec = ReadRule(err);
        f.s.payee = theme::s8(payee_->GetValue().Strip(wxString::both));
        f.s.name = theme::s8(name_->GetValue().Strip(wxString::both));
        if (f.s.name.empty()) f.s.name = f.s.payee;
        f.s.memo = theme::s8(memo_->GetValue().Strip(wxString::both));
        f.s.accountId = CurrentAccount();
        f.s.estimated = est_->Selection() == 1;
        f.s.mode = mode_->Selection() == 1 ? tf::ScheduleMode::Auto : tf::ScheduleMode::Remind;
        int days = 0;
        if (!days_->GetValue().ToInt(&days) || days < 0 || days > 90) {
            if (err.empty()) err = "Days ahead must be a number from 0 to 90.";
        }
        f.s.remindDays = std::clamp(days, 0, 90);
        f.dir = type_->Selection();
        if (f.s.payee.empty() && f.s.name.empty() && err.empty()) err = "Enter the payee.";
        if (f.s.accountId == tf::kNoId && err.empty()) err = "Create a bank or card account first.";
        auto amt = ReadAmount();
        if ((!amt || amt->isZero()) && err.empty()) err = "Enter the amount.";
        if (amt) f.amount = *amt;
        if (f.dir == kTransfer) {
            int i = toAcct_->Selection();
            f.toAccount = i >= 0 && i < static_cast<int>(toIds_.size()) ? toIds_[i] : tf::kNoId;
            if (f.toAccount == tf::kNoId && err.empty()) err = "Choose the account the money goes to.";
        } else if (Split()) {
            for (auto& ln : lines_) {
                wxString cat = ln.cat->GetValue().Strip(wxString::both);
                wxString av = ln.amt->GetValue().Strip(wxString::both);
                if (cat.empty() && av.empty()) continue;
                auto v = parseAmount(av);
                if (cat.empty() && err.empty()) err = "Choose a category for every line.";
                if (!v && err.empty()) err = "Enter an amount for every line.";
                f.lines.push_back({cat, v ? *v : tf::Money(), ln.memo});
            }
            if (f.lines.empty() && err.empty()) err = "Add at least one line.";
        } else {
            f.category = category_->GetValue().Strip(wxString::both);
            if (f.category.empty() && err.empty()) err = "Choose a category (type a new name to create one).";
        }
        if (!err.empty()) {
            ShowError(err);
            return;
        }
        tf::Id made = tf::kNoId;
        bool isNew = isNew_;
        tf::Id link = linkTxn_;
        wxString label = isNew ? "New Schedule" : "Edit Schedule";
        wxString runErr;
        bool ok = run(ctx_, label, [f, isNew, link, &made](tf::Ledger& l) {
            tf::Schedule s = Materialize(l, f);
            if (isNew) {
                made = tf::insertSchedule(l, s);
                if (link) {
                    auto t = l.transaction(link);
                    if (t) {
                        if (auto o = tf::occurrenceForTxnDate(s.rec, t->date)) tf::linkOccurrence(l, made, o->nominal, link);
                    }
                }
            } else {
                tf::updateSchedule(l, s);
                made = s.id;
            }
        }, &runErr);
        if (!ok) {
            ShowError(runErr);
            return;
        }
        savedId_ = made;
        Accept();
    }

    AppContext& ctx_;
    tf::Schedule orig_;
    bool isNew_;
    tf::Id linkTxn_;
    tf::Date today_, linkDate_;
    tf::Id savedId_ = tf::kNoId;
    int follow_ = 0;  // 1 delete, 2 pause/resume
    bool loading_ = false, dayTouched_ = false, shownError_ = false, daysTouched_ = false, typeTouched_ = false;
    std::vector<tf::Id> acctIds_, toIds_;
    std::vector<wxString> acctNames_;
    wxArrayString catLabels_;
    std::vector<Line> lines_;

    wxTextCtrl *payee_, *name_, *amount_, *category_, *memo_, *every_, *start_, *endDate_, *endCount_, *days_;
    ChoiceChips *type_, *est_, *freq_, *by_, *mode_;
    PickerBox *account_, *toAcct_, *day1_, *day2_, *weekday_, *nth_, *month_, *ends_, *adjust_;
    wxStaticText *acctLabel_, *catLabel_, *detailLabel_, *unit_, *onLabel_, *andLabel_, *timesL_, *daysL_, *summary_, *error_, *catNote_,
        *linesTotal_;
    FlatButton *splitBtn_, *addLine_;
    wxBoxSizer* linesBox_;
    NextDatesPanel* preview_;
};

// ---------------------------------------------------------------- amortization table

class AmortList : public wxScrolled<wxWindow> {
public:
    AmortList(wxWindow* parent, std::vector<tf::AmortRow> rows, std::set<int> paid, bool escrow)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxSize(720, 420), wxVSCROLL | wxWANTS_CHARS),
          rows_(std::move(rows)), paid_(std::move(paid)), escrow_(escrow) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRow);
        SetVirtualSize(-1, kHead + static_cast<int>(rows_.size()) * kRow + 8);
        Bind(wxEVT_PAINT, &AmortList::OnPaint, this);
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int y = GetViewStart().y;
            switch (e.GetKeyCode()) {
                case WXK_DOWN: Scroll(0, y + 1); break;
                case WXK_UP: Scroll(0, std::max(0, y - 1)); break;
                case WXK_PAGEDOWN: Scroll(0, y + 12); break;
                case WXK_PAGEUP: Scroll(0, std::max(0, y - 12)); break;
                case WXK_HOME: Scroll(0, 0); break;
                case WXK_END: Scroll(0, static_cast<int>(rows_.size())); break;
                default: e.Skip(); return;
            }
            Refresh();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(rows_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Amortization table");
            auto& r = rows_[id - 1];
            return wxString::Format("Payment %d, ", r.n) + theme::date(r.date) + ", payment " + theme::money(r.payment) + ", principal " +
                   theme::money(r.principal) + ", interest " + theme::money(r.interest) + ", balance " + theme::money(r.balance);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        SetAccessible(acc);
    }

private:
    static constexpr int kRow = 26, kHead = 30;
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        auto sz = GetClientSize();
        int top = GetViewStart().y * kRow;
        std::vector<wxString> heads = {"#", "Date", "Payment", "Principal", "Interest"};
        if (escrow_) heads.push_back("Escrow");
        heads.push_back("Balance");
        int n = static_cast<int>(heads.size());
        std::vector<int> right(n);
        int x0 = 12;
        right[0] = x0 + 34;
        right[1] = right[0] + 110;
        int rest = (sz.x - 24 - (right[1] - x0)) / (n - 2);
        for (int i = 2; i < n; ++i) right[i] = right[i - 1] + rest;
        int first = top / kRow;
        int last = std::min(static_cast<int>(rows_.size()), first + sz.y / kRow + 2);
        for (int i = first; i < last; ++i) {
            auto& r = rows_[i];
            int y = kHead + i * kRow - top;
            if (i % 2 == 1) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.surfaceAlt));
                dc.DrawRectangle(0, y, sz.x, kRow);
            }
            int ty = y + (kRow - dc.GetCharHeight()) / 2;
            bool paid = paid_.count(i) > 0;
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(paid ? c.textMuted : c.text);
            theme::drawTextRight(dc, wxString::Format("%d", r.n), right[0], ty);
            dc.DrawText(theme::date(r.date), right[0] + 18, ty);
            if (paid) {
                dc.SetFont(theme::fontAt(Font::Icon, 7));
                dc.SetTextForeground(c.positive);
                dc.DrawText(wxString(kGlyphCheck), right[0] + 6 + 108 - 16, ty + 3);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.textMuted);
            }
            std::vector<tf::Money> v = {r.payment, r.principal, r.interest};
            if (escrow_) v.push_back(r.escrow);
            v.push_back(r.balance);
            for (size_t k = 0; k < v.size(); ++k) theme::drawTextRight(dc, theme::money(v[k]), right[2 + k] - 4, ty);
        }
        // sticky header
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c.surface));
        dc.DrawRectangle(0, 0, sz.x, kHead);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(0, kHead - 1, sz.x, kHead - 1);
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kHead - dc.GetCharHeight()) / 2;
        theme::drawTextRight(dc, heads[0], right[0], hy);
        dc.DrawText(heads[1], right[0] + 18, hy);
        for (int i = 2; i < n; ++i) theme::drawTextRight(dc, heads[i], right[i] - 4, hy);
    }
    std::vector<tf::AmortRow> rows_;
    std::set<int> paid_;
    bool escrow_;
};

class AmortizationDialog : public ModalCard {
public:
    AmortizationDialog(wxWindow* parent, AppContext& ctx, const tf::LoanTerms& t, const tf::Recurrence& rec, std::set<int> paid,
                       const wxString& name)
        : ModalCard(parent, "Amortization: " + name, "", 760) {
        auto rows = tf::amortize(t, &rec);
        tf::Money interest, principal;
        for (auto& r : rows) {
            interest += r.interest;
            principal += r.principal;
        }
        wxString sub = wxString::Format("%d payments of %s", static_cast<int>(rows.size()), theme::money(rows.empty() ? tf::Money() : rows[0].payment));
        sub += kDot + theme::money(t.principal) + " at " + theme::u8(tf::formatRate(t.aprE4));
        sub += kDot + "total interest " + theme::money(interest);
        if (!paid.empty()) {
            int p = static_cast<int>(paid.size());
            tf::Money bal = t.principal;
            for (int i : paid)
                if (i < static_cast<int>(rows.size())) bal -= rows[i].principal;
            sub += kDot + wxString::Format("%d paid, %s left", p, theme::money(bal));
        }
        SetHeading("Amortization: " + name, sub);
        auto* list = new AmortList(Body(), rows, std::move(paid), !t.escrow.isZero());
        Content()->Add(list, 0, wxEXPAND);
        auto* close = new FlatButton(Body(), "Close", ButtonStyle::Primary);
        close->onClick = [this] { Accept(); };
        FooterRight()->Add(close, 0);
        onAccept = [this] { Accept(); };
        initialFocus = list;
        (void)ctx;
    }
};

// ---------------------------------------------------------------- loan helper

class LoanDialog : public ModalCard {
public:
    LoanDialog(wxWindow* parent, AppContext& ctx, const tf::Schedule* existing)
        : ModalCard(parent, existing ? "Edit loan payments" : "Loan payments", "", 1000), ctx_(ctx) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        FormPanel* B = Body();
        today_ = Today(ctx_);
        if (existing) orig_ = *existing;
        SetHeading(existing ? "Edit loan payments" : "Loan payments",
                   "Works out the payment and splits every one into principal and interest from the amortization table.");
        for (auto& a : L.accounts()) {
            if (!isBankLike(a)) continue;
            if (a.type == tf::AccountType::Asset) {
                fromIds_.push_back(a.id);
                fromNames_.push_back(theme::u8(a.name));
            } else {
                liabIds_.push_back(a.id);
                liabNames_.push_back(theme::u8(a.name));
            }
        }
        wxArrayString expenseCats;
        for (auto& a : L.accounts())
            if (a.parentId != tf::kNoId && !a.hidden && a.type == tf::AccountType::Expense) expenseCats.Add(categoryLabel(a));

        auto* cols = new wxBoxSizer(wxHORIZONTAL);
        auto* g = new wxFlexGridSizer(2, 4, 10);
        g->AddGrowableCol(1, 1);
        auto label = [&](const wxString& s) {
            auto* l = B->AddLabel(s, true);
            l->SetMinSize(wxSize(118, -1));
            g->Add(l, 0, wxTOP, 9);
            return l;
        };
        label("&Name");
        name_ = B->AddText(existing ? theme::u8(existing->name) : wxString("Car loan"), 0, "e.g. Car loan, Mortgage");
        nameIt(name_, "Name");
        g->Add(name_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label("&Lender");
        payee_ = B->AddText(existing ? theme::u8(existing->payee == existing->name ? std::string() : existing->payee) : wxString(), 0,
                            "Who you pay (optional)");
        nameIt(payee_, "Lender");
        g->Add(payee_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label("Loan &amount");
        principal_ = B->AddText(existing ? theme::money(existing->loan.principal) : wxString(), wxTE_RIGHT, "0.00");
        nameIt(principal_, "Loan amount");
        principal_->SetMinSize(wxSize(140, -1));
        auto* row1 = new wxBoxSizer(wxHORIZONTAL);
        row1->Add(principal_, 0, wxALL, FormPanel::kFieldPad);
        row1->Add(B->AddLabel("at", true), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        rate_ = B->AddText(existing ? theme::u8(tf::formatRate(existing->loan.aprE4)).BeforeLast('%') : wxString(), wxTE_RIGHT, "6.0");
        nameIt(rate_, "Interest rate (APR, percent)");
        rate_->SetMinSize(wxSize(64, -1));
        row1->Add(rate_, 0, wxALL, FormPanel::kFieldPad);
        row1->Add(B->AddLabel("% APR", true), 0, wxALIGN_CENTER_VERTICAL);
        g->Add(row1, 1, wxEXPAND);
        label("&Term");
        auto* row2 = new wxBoxSizer(wxHORIZONTAL);
        term_ = B->AddText(existing ? wxString::Format("%d", existing->loan.months) : wxString("60"), wxTE_RIGHT);
        nameIt(term_, "Term in months");
        term_->SetMinSize(wxSize(64, -1));
        row2->Add(term_, 0, wxALL, FormPanel::kFieldPad);
        row2->Add(B->AddLabel("monthly payments, or pay", true), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        payment_ = B->AddText({}, wxTE_RIGHT, "computed");
        nameIt(payment_, "Payment (leave empty to compute it)");
        payment_->SetMinSize(wxSize(110, -1));
        row2->Add(payment_, 0, wxALL, FormPanel::kFieldPad);
        g->Add(row2, 1, wxEXPAND);
        label("&First payment");
        first_ = B->AddText(existing ? theme::date(existing->rec.start) : theme::date(today_.addMonths(1)), 0, "mm/dd/yyyy");
        nameIt(first_, "First payment date");
        first_->SetMinSize(wxSize(112, -1));
        g->Add(first_, 0, wxALL, FormPanel::kFieldPad);
        label("Pay &from");
        from_ = new PickerBox(B, "Pay from");
        g->Add(from_, 1, wxEXPAND | wxTOP | wxBOTTOM, 2);
        label("Loan acc&ount");
        liab_ = new PickerBox(B, "Loan account");
        g->Add(liab_, 1, wxEXPAND | wxTOP | wxBOTTOM, 2);
        openNote_ = new wxCheckBox(B, wxID_ANY, "Record the amount owed as the new account's opening balance");
        openNote_->SetBackgroundColour(c.surface);
        openNote_->SetFont(theme::font(Font::Small));
        openNote_->SetValue(true);
        g->AddSpacer(1);
        g->Add(openNote_, 0, wxLEFT, 4);
        label("&Interest to");
        interest_ = B->AddText(existing && L.account(existing->loan.interestId) ? categoryLabel(*L.account(existing->loan.interestId))
                                                                               : wxString("Loan Interest"),
                               0, "Expense category");
        nameIt(interest_, "Interest category");
        if (!ctx_.screenshotMode) interest_->AutoComplete(expenseCats);
        g->Add(interest_, 1, wxEXPAND | wxALL, FormPanel::kFieldPad);
        label("&Escrow");
        auto* row3 = new wxBoxSizer(wxHORIZONTAL);
        escrow_ = B->AddText(existing && !existing->loan.escrow.isZero() ? theme::money(existing->loan.escrow) : wxString(), wxTE_RIGHT,
                             "0.00");
        nameIt(escrow_, "Escrow per payment (optional)");
        escrow_->SetMinSize(wxSize(100, -1));
        row3->Add(escrow_, 0, wxALL, FormPanel::kFieldPad);
        row3->Add(B->AddLabel("to", true), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
        escrowCat_ = B->AddText(existing && L.account(existing->loan.escrowId) ? categoryLabel(*L.account(existing->loan.escrowId))
                                                                               : wxString(),
                                0, "e.g. Housing:Property Tax");
        nameIt(escrowCat_, "Escrow category");
        if (!ctx_.screenshotMode) escrowCat_->AutoComplete(expenseCats);
        row3->Add(escrowCat_, 1, wxALL, FormPanel::kFieldPad);
        g->Add(row3, 1, wxEXPAND);
        label("&When due");
        mode_ = new ChoiceChips(B, "When due", {"Remind me", "Enter automatically"});
        mode_->SetSelection(existing && existing->mode == tf::ScheduleMode::Auto ? 1 : 0);
        g->Add(mode_, 0, wxTOP | wxBOTTOM, 4);
        auto* left = new wxBoxSizer(wxVERTICAL);
        left->Add(g, 0, wxEXPAND);
        left->SetMinSize(wxSize(560, -1));

        // right: the payment and the first lines of the table
        auto* right = new wxBoxSizer(wxVERTICAL);
        hero_ = new wxStaticText(B, wxID_ANY, "0.00");
        hero_->SetFont(theme::fontOf(22, wxFONTWEIGHT_SEMIBOLD));
        hero_->SetForegroundColour(c.text);
        auto* heroL = B->AddNote("MONTHLY PAYMENT", c.textMuted);
        heroL->SetFont(theme::font(Font::SmallBold));
        right->Add(heroL, 0, wxLEFT, 2);
        right->Add(hero_, 0, wxLEFT | wxTOP, 2);
        facts_ = B->AddNote({}, c.textMuted);
        facts_->SetFont(theme::font(Font::Body));
        right->Add(facts_, 0, wxLEFT | wxTOP | wxBOTTOM, 2);
        table_ = new NextDatesPanel(B, 340);
        right->AddSpacer(8);
        right->Add(table_, 0, wxEXPAND);
        auto* full = new FlatButton(B, L"Full amortization table\x2026", ButtonStyle::Ghost);
        full->onClick = [this] {
            Form f;
            wxString err = Read(f);
            if (!err.empty()) return;
            tf::Recurrence rec = tf::recurrenceFrom(tf::Freq::Monthly, f.first);
            AmortizationDialog d(this, ctx_, f.terms, rec, {}, name_->GetValue());
            d.RunModal();
        };
        right->Add(full, 0, wxTOP, 6);
        cols->Add(left, 0, wxEXPAND);
        cols->AddSpacer(28);
        cols->Add(right, 1, wxEXPAND);
        Content()->Add(cols, 0, wxEXPAND);
        error_ = B->AddNote({}, c.negative);
        Content()->Add(error_, 0, wxTOP, 8);
        error_->Hide();

        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        auto* save = new FlatButton(B, existing ? "Save changes" : "Create loan schedule", ButtonStyle::Primary);
        cancel->onClick = [this] { Cancel(); };
        save->onClick = [this] { Submit(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save, 0, wxLEFT, 8);
        onAccept = [this] { Submit(); };

        // pickers
        int fsel = 0;
        for (size_t i = 0; i < fromIds_.size(); ++i) {
            if (existing ? fromIds_[i] == existing->accountId : (L.account(fromIds_[i])->kind == tf::AccountKind::Bank)) { fsel = static_cast<int>(i); break; }
        }
        from_->SetItems(fromNames_, fromIds_.empty() ? -1 : fsel);
        RefreshLiab();
        if (existing)
            for (size_t i = 0; i < liabIds_.size(); ++i)
                if (liabIds_[i] == existing->loan.liabilityId) liab_->SetSelection(static_cast<int>(i));
        DateField::Attach(first_, ctx_);
        for (auto* t : {principal_, rate_, term_, payment_, first_, escrow_, name_}) t->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) {
            if (e.GetEventObject() == name_) RefreshLiab();
            Recompute();
            e.Skip();
        });
        liab_->onChange = [this](int) { PrefillApr(); Recompute(); };
        // the loan account's APR (from its details) fills the rate until the user types one
        rate_->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { rateFromAccount_ = false; e.Skip(); });
        if (!existing) PrefillApr();
        initialFocus = existing ? principal_ : name_;
        Recompute();
    }

    tf::Id SavedId() const { return savedId_; }
    wxTextCtrl* Principal() { return principal_; }
    wxTextCtrl* Rate() { return rate_; }
    wxTextCtrl* First() { return first_; }

private:
    struct Form {
        tf::LoanTerms terms;
        tf::Date first;
        tf::Id from = tf::kNoId;
        bool newLiab = false;
        wxString liabName, interestCat, escrowCat, name, payee;
        bool opening = true;
        tf::ScheduleMode mode = tf::ScheduleMode::Remind;
    };

    void PrefillApr() {
        int sel = liab_->Selection();
        if (sel < 0 || sel >= static_cast<int>(liabIds_.size())) return;
        auto* a = ctx_.ledger->account(liabIds_[sel]);
        if (!a || !a->aprMilli) return;
        if (!rate_->GetValue().Strip(wxString::both).empty() && !rateFromAccount_) return;
        std::string t = tf::formatApr(*a->aprMilli);
        t.pop_back();  // the field is followed by "% APR"
        rate_->ChangeValue(theme::u8(t));
        rateFromAccount_ = true;
    }

    void RefreshLiab() {
        int sel = liab_->Selection();
        std::vector<wxString> names = liabNames_;
        wxString nm = name_->GetValue().Strip(wxString::both);
        if (nm.empty()) nm = "Loan";
        names.push_back(wxString::Format(L"New account \x201C%s\x201D", nm));
        if (sel < 0 || sel >= static_cast<int>(names.size())) {
            sel = static_cast<int>(liabNames_.size());  // new account by default ...
            for (size_t i = 0; i < liabIds_.size(); ++i)  // ... unless a loan account exists
                if (ctx_.ledger->account(liabIds_[i])->kind == tf::AccountKind::Loan) { sel = static_cast<int>(i); break; }
        }
        liab_->SetItems(names, sel);
    }

    wxString Read(Form& f) const {
        f.name = name_->GetValue().Strip(wxString::both);
        f.payee = payee_->GetValue().Strip(wxString::both);
        auto p = parseAmount(principal_->GetValue());
        if (!p || p->cents <= 0) return "Enter the loan amount.";
        f.terms.principal = p->abs();
        auto r = tf::parseRate(theme::s8(rate_->GetValue()));
        if (!r) return "Enter the interest rate, e.g. 6 or 5.875.";
        f.terms.aprE4 = *r;
        int months = 0;
        wxString tm = term_->GetValue().Strip(wxString::both);
        if (!tm.empty() && (!tm.ToInt(&months) || months < 1 || months > 1200)) return "The term is a number of monthly payments (1 to 1200).";
        f.terms.months = months;
        wxString pay = payment_->GetValue().Strip(wxString::both);
        if (!pay.empty()) {
            auto pv = parseAmount(pay);
            if (!pv || pv->cents <= 0) return "Enter the payment, or leave it empty to compute it.";
            f.terms.payment = pv->abs();
            if (tm.empty()) f.terms.months = 0;
        } else if (months <= 0) {
            return "Enter the number of payments or the payment.";
        }
        wxString es = escrow_->GetValue().Strip(wxString::both);
        if (!es.empty()) {
            auto ev = parseAmount(es);
            if (!ev) return "Enter the escrow amount, or leave it empty.";
            f.terms.escrow = ev->abs();
            f.escrowCat = escrowCat_->GetValue().Strip(wxString::both);
            if (!f.terms.escrow.isZero() && f.escrowCat.empty()) return "Choose the category the escrow goes to.";
        }
        auto d = tf::Date::parse(theme::s8(first_->GetValue()));
        if (!d) return "Enter the first payment date as mm/dd/yyyy.";
        f.first = *d;
        int fi = from_->Selection();
        if (fi < 0 || fi >= static_cast<int>(fromIds_.size())) return "Choose the account the payments come from.";
        f.from = fromIds_[fi];
        int li = liab_->Selection();
        f.newLiab = li >= static_cast<int>(liabIds_.size()) || li < 0;
        if (!f.newLiab) f.terms.liabilityId = liabIds_[li];
        f.liabName = f.name.empty() ? wxString("Loan") : f.name;
        f.interestCat = interest_->GetValue().Strip(wxString::both);
        if (f.interestCat.empty()) return "Choose the category the interest goes to.";
        f.opening = openNote_->GetValue();
        f.mode = mode_->Selection() == 1 ? tf::ScheduleMode::Auto : tf::ScheduleMode::Remind;
        if (tf::amortize(f.terms).empty()) return "The payment does not cover the interest; the loan would never be paid off.";
        return {};
    }

    void Recompute() {
        Form f;
        wxString err = Read(f);
        openNote_->Show(f.newLiab && !orig_.loan.active());
        if (!err.empty()) {
            hero_->SetLabel(L"\x2014");
            facts_->SetLabel(err);
            table_->Set("AMORTIZATION", {}, false, {}, 6);
            Body()->Layout();
            return;
        }
        tf::Recurrence rec = tf::recurrenceFrom(tf::Freq::Monthly, f.first);
        auto rows = tf::amortize(f.terms, &rec);
        tf::Money interest;
        for (auto& r : rows) interest += r.interest;
        hero_->SetLabel(theme::money(rows[0].payment + rows[0].escrow));
        wxString facts = wxString::Format("%d payments", static_cast<int>(rows.size())) + kDot + "total interest " + theme::money(interest);
        facts += "\npaid off " + theme::date(rows.back().date);
        if (rows.back().payment != rows[0].payment) facts += " (last payment " + theme::money(rows.back().payment) + ")";
        if (!f.terms.escrow.isZero()) facts += "\nincludes " + theme::money(f.terms.escrow) + " escrow";
        facts_->SetLabel(facts);
        std::vector<PreviewRow> pr;
        for (size_t i = 0; i < rows.size() && pr.size() < 5; ++i)
            pr.push_back({rows[i].date, rows[i].date, tf::Money(-(rows[i].payment + rows[i].escrow).cents),
                          theme::money(rows[i].principal) + " principal + " + theme::money(rows[i].interest) + " interest", false});
        if (rows.size() > 5) {
            auto& r = rows.back();
            pr.push_back({r.date, r.date, tf::Money(-(r.payment + r.escrow).cents),
                          wxString::Format("payment %d: ", r.n) + theme::money(r.principal) + " + " + theme::money(r.interest), false});
        }
        table_->Set("FIRST PAYMENTS AND THE LAST", pr, false, {}, static_cast<int>(pr.size()));
        Body()->Layout();
        Refit();
    }

    void Submit() {
        Form f;
        wxString err = Read(f);
        if (!err.empty()) {
            error_->SetLabel(err);
            error_->Show();
            Refit();
            return;
        }
        tf::Id made = tf::kNoId;
        tf::Schedule orig = orig_;
        wxString runErr;
        bool ok = run(ctx_, orig.id ? "Edit Loan Schedule" : "New Loan Schedule", [f, orig, &made](tf::Ledger& l) {
            tf::LoanSpec spec;
            spec.name = theme::s8(f.name.empty() ? wxString("Loan payment") : f.name);
            spec.payee = theme::s8(f.payee.empty() ? f.name : f.payee);
            spec.fromAccount = f.from;
            spec.firstPayment = f.first;
            spec.terms = f.terms;
            spec.mode = f.mode;
            if (f.newLiab) {
                tf::NewAccountSpec a;
                a.name = theme::s8(f.liabName);
                a.type = tf::AccountType::Liability;
                a.kind = tf::AccountKind::Loan;
                a.onBudget = false;
                if (f.opening) {
                    a.openingBalance = f.terms.principal;
                    a.openingDate = f.first.addMonths(-1);
                }
                spec.terms.liabilityId = tf::createAccount(l, a);
            }
            spec.terms.interestId = resolveCategory(l, f.interestCat, tf::AccountType::Expense);
            if (!f.terms.escrow.isZero()) spec.terms.escrowId = resolveCategory(l, f.escrowCat, tf::AccountType::Expense);
            tf::Schedule s = tf::makeLoanSchedule(l, spec);
            if (orig.id) {
                s.id = orig.id;
                s.remindDays = orig.remindDays;
                s.paused = orig.paused;
                tf::updateSchedule(l, s);
                made = orig.id;
            } else {
                made = tf::insertSchedule(l, s);
            }
        }, &runErr);
        if (!ok) {
            error_->SetLabel(runErr);
            error_->Show();
            Refit();
            return;
        }
        savedId_ = made;
        Accept();
    }

    AppContext& ctx_;
    tf::Schedule orig_;
    tf::Date today_;
    tf::Id savedId_ = tf::kNoId;
    std::vector<tf::Id> fromIds_, liabIds_;
    std::vector<wxString> fromNames_, liabNames_;
    wxTextCtrl *name_, *payee_, *principal_, *rate_, *term_, *payment_, *first_, *interest_, *escrow_, *escrowCat_;
    PickerBox *from_, *liab_;
    bool rateFromAccount_ = false;
    wxCheckBox* openNote_;
    ChoiceChips* mode_;
    wxStaticText *hero_, *facts_, *error_;
    NextDatesPanel* table_;
};

// ---------------------------------------------------------------- due panel

class PillWin : public wxWindow {
public:
    PillWin(wxWindow* parent, tf::SchedStatus s, const wxString& text) : wxWindow(parent, wxID_ANY), s_(s), text_(text) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(118, 28));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            DrawStatusPill(dc, s_, text_, 0, GetClientSize().y / 2);
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return text_; };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(tf::SchedStatus s, const wxString& t) {
        s_ = s;
        text_ = t;
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }

private:
    tf::SchedStatus s_;
    wxString text_;
};

class DuePanel : public ModalCard {
public:
    DuePanel(wxWindow* parent, AppContext& ctx, bool onOpen) : ModalCard(parent, "Bills & income due", "", 1100), ctx_(ctx) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        today_ = Today(ctx_);
        auto entries = tf::dueEntries(L, today_);
        int pending = 0, entered = 0;
        for (auto& e : entries) (e.entered ? entered : pending)++;
        wxString sub;
        if (pending == 0 && entered == 0) sub = "Nothing is due. Upcoming bills are on the Bills & income screen.";
        else {
            sub = pending ? wxString::Format("%d waiting for you", pending) : wxString("Nothing else is waiting");
            if (entered) sub += kDot + wxString::Format("%d entered automatically%s", entered, onOpen ? " since you last looked" : "");
            sub += kDot + "today is " + theme::date(today_);
        }
        SetHeading(onOpen ? "Since you last opened this book" : "Bills & income due", sub);
        FormPanel* B = Body();
        scroll_ = new wxScrolledWindow(B, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxTAB_TRAVERSAL);
        scroll_->SetBackgroundColour(c.surface);
        inner_ = new FormPanel(scroll_);
        auto* innerSizer = new wxBoxSizer(wxVERTICAL);
        auto* ss = new wxBoxSizer(wxVERTICAL);
        ss->Add(inner_, 1, wxEXPAND);
        scroll_->SetSizer(ss);
        scroll_->SetScrollRate(0, 12);

        // group by kind
        auto group = [&](const wxString& title, const std::function<bool(const tf::DueEntry&)>& pick) {
            std::vector<tf::DueEntry> g;
            for (auto& e : entries)
                if (pick(e)) g.push_back(e);
            if (g.empty()) return;
            tf::Money total;
            for (auto& e : g) total += e.amount;
            auto* h = inner_->AddNote(title + wxString::Format("  %d", static_cast<int>(g.size())), c.textMuted);
            h->SetFont(theme::font(Font::SmallBold));
            innerSizer->Add(h, 0, wxLEFT | wxTOP, 4);
            innerSizer->AddSpacer(4);
            for (auto& e : g) AddRow(innerSizer, e);
            innerSizer->AddSpacer(10);
        };
        group("OVERDUE", [](const tf::DueEntry& e) { return !e.entered && e.daysLate > 0; });
        group("DUE TODAY", [](const tf::DueEntry& e) { return !e.entered && e.daysLate == 0; });
        group("COMING UP", [](const tf::DueEntry& e) { return !e.entered && e.daysLate < 0; });
        group("ENTERED AUTOMATICALLY", [](const tf::DueEntry& e) { return e.entered; });
        if (entries.empty()) {
            auto* n = inner_->AddNote("You are all caught up.", c.textMuted);
            n->SetFont(theme::font(Font::Body));
            innerSizer->Add(n, 0, wxALL, 12);
        }
        inner_->SetSizer(innerSizer);
        innerSizer->SetMinSize(wxSize(1040, -1));
        wxSize best = innerSizer->GetMinSize();
        scroll_->SetMinSize(wxSize(1044, std::min(best.y + 4, 560)));
        scroll_->FitInside();
        Content()->Add(scroll_, 0, wxEXPAND);

        projected_ = B->AddNote({}, c.textMuted);
        projected_->SetFont(theme::font(Font::Body));
        FooterLeft()->Add(projected_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
        auto* later = new FlatButton(B, "Close", ButtonStyle::Secondary);
        later->onClick = [this] { Accept(); };
        all_ = new FlatButton(B, "Enter all", ButtonStyle::Primary);
        all_->onClick = [this] { EnterAll(); };
        FooterRight()->Add(later, 0);
        FooterRight()->Add(all_, 0, wxLEFT, 8);
        onAccept = [this] {
            if (Row* r = RowOfFocus(); r && !r->done) EnterRow(*r);
            else EnterAll();
        };
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == 'Z' && e.GetModifiers() == wxMOD_CONTROL && !dynamic_cast<wxTextCtrl*>(FindFocus())) {
                UndoLast();
                return;
            }
            e.Skip();
        });
        UpdateFooter();
        for (auto& r : rows_)
            if (!r.done) { initialFocus = r.enter; break; }
        if (!initialFocus) initialFocus = later;
    }

    wxString Summary() const { return summary_; }

private:
    struct Row {
        tf::DueEntry e;
        PillWin* pill = nullptr;
        wxTextCtrl* date = nullptr;
        wxTextCtrl* amount = nullptr;
        FlatButton *enter = nullptr, *skip = nullptr, *later = nullptr;
        wxStaticText* state = nullptr;
        wxStaticText* sub = nullptr;
        bool done = false;
        int sign = -1;
    };

    void AddRow(wxBoxSizer* into, const tf::DueEntry& e) {
        auto& L = *ctx_.ledger;
        auto& c = colors();
        auto s = tf::getSchedule(L, e.scheduleId);
        Row r;
        r.e = e;
        r.sign = e.amount.cents > 0 ? 1 : -1;
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        tf::SchedStatus st = e.entered ? tf::SchedStatus::Paid : e.daysLate > 0 ? tf::SchedStatus::Overdue : tf::SchedStatus::Due;
        wxString pillText = e.entered ? wxString("Entered")
                            : e.daysLate > 1 ? wxString::Format("%d days late", e.daysLate)
                            : e.daysLate == 1 ? wxString("1 day late")
                            : e.daysLate == 0 ? wxString("Due today")
                            : e.daysLate == -1 ? wxString("Due tomorrow")
                                               : wxString::Format("In %d days", -e.daysLate);
        r.pill = new PillWin(inner_, st, pillText);
        row->Add(r.pill, 0, wxALIGN_CENTER_VERTICAL);
        auto* names = new wxBoxSizer(wxVERTICAL);
        auto* nm = new wxStaticText(inner_, wxID_ANY, theme::u8(e.name));
        nm->SetFont(theme::font(Font::BodyBold));
        nm->SetForegroundColour(c.text);
        names->Add(nm, 0);
        wxString subText;
        if (s) {
            auto* a = L.account(s->accountId);
            subText = (a ? theme::u8(a->name) : wxString()) + (r.sign > 0 ? wxString(L" \x2190 ") : kArrowR) + CounterLabel(L, *s);
            if (s->loan.active() && !e.entered) {
                try {
                    auto t = tf::buildOccurrenceTxn(L, *s, e.occ, e.date);
                    subText = (a ? theme::u8(a->name) : wxString()) + kArrowR + theme::money(t.amountFor(s->loan.liabilityId)) + " principal + " +
                              theme::money(t.amountFor(s->loan.interestId)) + " interest";
                } catch (...) {
                }
            }
        }
        r.sub = new wxStaticText(inner_, wxID_ANY, subText);
        r.sub->SetFont(theme::font(Font::Small));
        r.sub->SetForegroundColour(c.textMuted);
        names->Add(r.sub, 0, wxTOP, 1);
        names->SetMinSize(wxSize(330, -1));
        row->Add(names, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 10);
        if (e.entered) {
            auto* d = new wxStaticText(inner_, wxID_ANY, theme::date(e.date));
            d->SetFont(theme::font(Font::Body));
            d->SetForegroundColour(c.textMuted);
            d->SetMinSize(wxSize(128, -1));
            row->Add(d, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 16);
            auto* amt = new wxStaticText(inner_, wxID_ANY, (e.amount.cents > 0 ? "+" : "") + theme::money(e.amount.abs()), wxDefaultPosition,
                                         wxSize(110, -1), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
            amt->SetFont(theme::font(Font::Numeric));
            amt->SetForegroundColour(e.amount.cents > 0 ? c.positive : c.text);
            row->Add(amt, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
            r.state = new wxStaticText(inner_, wxID_ANY, "Entered in the register automatically");
            r.state->SetFont(theme::font(Font::Body));
            r.state->SetForegroundColour(c.positive);
            row->Add(r.state, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 26);
            r.done = true;
        } else {
            wxString who = theme::u8(e.name) + " " + theme::date(e.date);
            auto* dl = inner_->AddLabel("Date", true);
            dl->SetFont(theme::font(Font::Small));
            dl->SetMinSize(wxSize(30, -1));
            row->Add(dl, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
            r.date = inner_->AddText(theme::date(e.date), 0, "mm/dd/yyyy");
            nameIt(r.date, "Date for " + who);
            r.date->SetMinSize(wxSize(104, -1));
            row->Add(r.date, 0, wxALL | wxALIGN_CENTER_VERTICAL, FormPanel::kFieldPad);
            auto* al = inner_->AddLabel(e.estimated ? wxString("About") : wxString("Amount"), true);
            al->SetFont(theme::font(Font::Small));
            al->SetMinSize(wxSize(46, -1));
            row->Add(al, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
            r.amount = inner_->AddText(theme::money(e.amount.abs()), wxTE_RIGHT, "0.00");
            nameIt(r.amount, "Amount for " + who);
            r.amount->SetMinSize(wxSize(92, -1));
            r.amount->SetForegroundColour(e.amount.cents > 0 ? c.positive : c.text);
            row->Add(r.amount, 0, wxALL | wxALIGN_CENTER_VERTICAL, FormPanel::kFieldPad);
            r.enter = new FlatButton(inner_, "Enter", ButtonStyle::Primary);
            r.enter->SetAccessibleName("Enter " + who);
            r.skip = new FlatButton(inner_, "Skip", ButtonStyle::Secondary);
            r.skip->SetAccessibleName("Skip " + who);
            r.later = new FlatButton(inner_, "Postpone", ButtonStyle::Ghost);
            r.later->SetAccessibleName("Postpone " + who);
            r.later->SetToolTip("Move it to the date in the box, or a week later");
            row->Add(r.enter, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
            row->Add(r.skip, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
            row->Add(r.later, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 2);
            r.state = new wxStaticText(inner_, wxID_ANY, "");
            r.state->SetFont(theme::font(Font::Body));
            r.state->Hide();
            row->Add(r.state, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
        }
        into->Add(row, 0, wxEXPAND | wxTOP | wxBOTTOM, 3);
        size_t idx = rows_.size();
        rows_.push_back(r);
        auto& rr = rows_.back();
        if (rr.date) DateField::Attach(rr.date, ctx_);
        if (rr.enter) {
            rr.enter->onClick = [this, idx] { EnterRow(rows_[idx]); };
            rr.skip->onClick = [this, idx] { SkipRow(rows_[idx]); };
            rr.later->onClick = [this, idx] { PostponeRow(rows_[idx]); };
            rr.amount->Bind(wxEVT_TEXT, [this](wxCommandEvent& ev) { UpdateFooter(); ev.Skip(); });
        }
    }

    Row* RowOfFocus() {
        wxWindow* f = FindFocus();
        for (auto& r : rows_)
            if (f && (f == r.date || f == r.amount || f == r.enter || f == r.skip || f == r.later)) return &r;
        return nullptr;
    }

    bool ReadRow(Row& r, tf::Date& date, std::optional<tf::Money>& amount) {
        auto d = tf::Date::parse(theme::s8(r.date->GetValue()));
        if (!d) {
            Note(r, "Enter the date as mm/dd/yyyy.", true);
            return false;
        }
        auto v = parseAmount(r.amount->GetValue());
        if (!v || v->isZero()) {
            Note(r, "Enter the amount.", true);
            return false;
        }
        date = *d;
        tf::Money signedV(r.sign * v->abs().cents);
        if (signedV != r.e.amount) amount = signedV;
        return true;
    }

    void Note(Row& r, const wxString& text, bool error) {
        r.state->SetLabel(text);
        r.state->SetForegroundColour(error ? colors().negative : colors().positive);
        r.state->Show();
        inner_->Layout();
    }

    void MarkDone(Row& r, const wxString& text, tf::SchedStatus st, const wxString& pill) {
        r.done = true;
        for (wxWindow* w : std::initializer_list<wxWindow*>{r.enter, r.skip, r.later}) w->Hide();
        r.date->Enable(false);
        r.amount->Enable(false);
        r.pill->Set(st, pill);
        Note(r, text, false);
        r.state->SetForegroundColour(st == tf::SchedStatus::Ended ? colors().textMuted : colors().positive);
        history_.push_back(&r - rows_.data());
        UpdateFooter();
        // keyboard: on to the next row still waiting
        for (auto& o : rows_)
            if (!o.done && o.enter) { o.enter->SetFocus(); return; }
        if (all_) all_->SetFocus();
    }

    void EnterRow(Row& r) {
        if (r.done) return;
        tf::Date date;
        std::optional<tf::Money> amount;
        if (!ReadRow(r, date, amount)) return;
        wxString err;
        tf::Id sid = r.e.scheduleId;
        tf::Date nominal = r.e.occ.nominal, today = today_;
        if (!run(ctx_, "Enter " + theme::u8(r.e.name), [=](tf::Ledger& l) { tf::enterOccurrence(l, sid, nominal, date, amount, false, today); }, &err)) {
            Note(r, err, true);
            return;
        }
        ++enteredCount_;
        r.amount->ChangeValue(theme::money((amount ? *amount : r.e.amount).abs()));
        MarkDone(r, "Entered " + theme::date(date) + (amount ? " for " + theme::money(amount->abs()) : wxString()), tf::SchedStatus::Paid,
                 "Entered");
    }

    void SkipRow(Row& r) {
        if (r.done) return;
        wxString err;
        tf::Id sid = r.e.scheduleId;
        tf::Date nominal = r.e.occ.nominal, today = today_;
        if (!run(ctx_, "Skip " + theme::u8(r.e.name), [=](tf::Ledger& l) { tf::skipOccurrence(l, sid, nominal, today); }, &err)) {
            Note(r, err, true);
            return;
        }
        ++skippedCount_;
        MarkDone(r, "Skipped; nothing entered", tf::SchedStatus::Ended, "Skipped");
    }

    void PostponeRow(Row& r) {
        if (r.done) return;
        auto d = tf::Date::parse(theme::s8(r.date->GetValue()));
        tf::Date to = d && *d > r.e.date ? *d : r.e.date.addDays(7);
        if (to <= today_) to = today_.addDays(7);
        wxString err;
        tf::Id sid = r.e.scheduleId;
        tf::Date nominal = r.e.occ.nominal;
        if (!run(ctx_, "Postpone " + theme::u8(r.e.name), [=](tf::Ledger& l) { tf::postponeOccurrence(l, sid, nominal, to); }, &err)) {
            Note(r, err, true);
            return;
        }
        r.date->ChangeValue(theme::date(to));
        MarkDone(r, "Moved to " + theme::date(to), tf::SchedStatus::Upcoming, "Postponed");
    }

    void EnterAll() {
        std::vector<Row*> todo;
        for (auto& r : rows_)
            if (!r.done) todo.push_back(&r);
        if (todo.empty()) {
            Accept();
            return;
        }
        struct Item {
            tf::Id sid;
            tf::Date nominal, date;
            std::optional<tf::Money> amount;
        };
        std::vector<Item> items;
        for (Row* r : todo) {
            tf::Date date;
            std::optional<tf::Money> amount;
            if (!ReadRow(*r, date, amount)) return;
            items.push_back({r->e.scheduleId, r->e.occ.nominal, date, amount});
        }
        wxString err;
        tf::Date today = today_;
        wxString label = wxString::Format("Enter %d Scheduled Transactions", static_cast<int>(items.size()));
        if (!run(ctx_, label, [items, today](tf::Ledger& l) {
                for (auto& i : items) tf::enterOccurrence(l, i.sid, i.nominal, i.date, i.amount, false, today);
            }, &err)) {
            Note(*todo.front(), err, true);
            return;
        }
        enteredCount_ += static_cast<int>(items.size());
        for (Row* r : todo) {
            r->done = true;
            for (wxWindow* w : std::initializer_list<wxWindow*>{r->enter, r->skip, r->later}) w->Hide();
            r->date->Enable(false);
            r->amount->Enable(false);
            r->pill->Set(tf::SchedStatus::Paid, "Entered");
            Note(*r, "Entered " + r->date->GetValue(), false);
        }
        history_.clear();
        UpdateFooter();
        all_->SetFocus();
    }

    // Ctrl+Z inside the panel: undo the last row action and put the row back.
    void UndoLast() {
        if (history_.empty() || !ctx_.cmds->canUndo()) return;
        ctx_.cmds->undo();
        Row& r = rows_[static_cast<size_t>(history_.back())];
        history_.pop_back();
        r.done = false;
        for (wxWindow* w : std::initializer_list<wxWindow*>{r.enter, r.skip, r.later}) w->Show();
        r.date->Enable(true);
        r.amount->Enable(true);
        r.date->ChangeValue(theme::date(r.e.date));
        r.pill->Set(r.e.daysLate > 0 ? tf::SchedStatus::Overdue : tf::SchedStatus::Due,
                    r.e.daysLate > 0 ? wxString::Format("%d day%s late", r.e.daysLate, r.e.daysLate == 1 ? "" : "s") : wxString("Due"));
        r.state->Hide();
        inner_->Layout();
        UpdateFooter();
        r.enter->SetFocus();
    }

    void UpdateFooter() {
        int left = 0;
        std::map<tf::Id, tf::Money> effect;
        auto& L = *ctx_.ledger;
        for (auto& r : rows_) {
            if (r.done) continue;
            ++left;
            auto s = tf::getSchedule(L, r.e.scheduleId);
            if (!s) continue;
            auto v = parseAmount(r.amount->GetValue());
            tf::Money amt = v ? tf::Money(r.sign * v->abs().cents) : r.e.amount;
            try {
                auto t = tf::buildOccurrenceTxn(L, *s, r.e.occ, r.e.date, amt);
                for (auto& sp : t.splits)
                    if (auto* a = L.account(sp.accountId); a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability))
                        effect[sp.accountId] += sp.amount;
            } catch (...) {
            }
        }
        all_->SetLabelText(left ? wxString::Format("Enter all %d", left) : wxString("Done"));
        all_->SetAccessibleName(left ? wxString::Format("Enter all %d", left) : wxString("Done"));
        wxString p;
        int shown = 0;
        for (auto& [id, m] : effect) {
            auto* a = L.account(id);
            if (!a || m.isZero() || shown >= 2) continue;
            p += (p.empty() ? wxString("After these: ") : kDot) + theme::u8(a->name) + " " + theme::money(L.balance(id) + m);
            ++shown;
        }
        projected_->SetLabel(p);
        FooterRight()->Layout();
        Body()->Layout();
        summary_.clear();
        if (enteredCount_) summary_ = wxString::Format("Entered %d scheduled transaction%s", enteredCount_, enteredCount_ == 1 ? "" : "s");
        if (skippedCount_) summary_ += (summary_.empty() ? wxString("Skipped ") : wxString(", skipped ")) + wxString::Format("%d", skippedCount_);
        if (!summary_.empty()) summary_ += ".  Ctrl+Z undoes.";
    }

    AppContext& ctx_;
    tf::Date today_;
    wxScrolledWindow* scroll_;
    FormPanel* inner_;
    std::vector<Row> rows_;
    std::vector<long> history_;
    FlatButton* all_ = nullptr;
    wxStaticText* projected_ = nullptr;
    int enteredCount_ = 0, skippedCount_ = 0;
    wxString summary_;

public:
    // screenshot: the paycheck row's amount being edited
    void DemoEdit() {
        for (auto& r : rows_)
            if (!r.done && r.amount && r.e.estimated) {
                r.amount->ChangeValue("135.00");
                inner_->forcedFocus = r.amount;
                r.amount->SetFocus();
                r.amount->SetInsertionPointEnd();
                UpdateFooter();
                return;
            }
    }
};

}  // namespace

// ---------------------------------------------------------------- public helpers

tf::Date Today(const AppContext& ctx) { return ctx.screenshotMode && ctx.today.valid() ? ctx.today : tf::Date::today(); }

wxString StatusText(const tf::ScheduleInfo& info, tf::Date today) {
    int d = info.daysUntil;
    switch (info.status) {
        case tf::SchedStatus::Overdue: return -d == 1 ? wxString("1 day late") : wxString::Format("%d days late", -d);
        case tf::SchedStatus::Due: return d == 0 ? wxString("Due today") : d == 1 ? wxString("Due tomorrow") : wxString::Format("Due in %d days", d);
        case tf::SchedStatus::Paid:
            return "Paid " + (info.lastEntered == today ? wxString("today") : theme::date(info.lastEntered).Left(5));
        case tf::SchedStatus::Upcoming: return d == 1 ? wxString("Tomorrow") : wxString::Format("In %d days", d);
        case tf::SchedStatus::Scheduled: return "Scheduled";
        case tf::SchedStatus::Ended: return "Ended";
        case tf::SchedStatus::Paused: return "Paused";
    }
    return {};
}

void StatusColours(tf::SchedStatus s, wxColour& text, wxColour& fill) {
    auto& c = colors();
    switch (s) {
        case tf::SchedStatus::Overdue: text = c.negative; fill = c.negativeSoft; break;
        case tf::SchedStatus::Due: text = c.warning; fill = c.warningSoft; break;
        case tf::SchedStatus::Paid: text = c.positive; fill = c.positiveSoft; break;
        case tf::SchedStatus::Upcoming: text = c.accent; fill = c.accentSoft; break;
        default: text = c.textMuted; fill = theme::blend(c.surfaceAlt, c.border, 0.5); break;
    }
}

int DrawStatusPill(wxDC& dc, tf::SchedStatus s, const wxString& text, int x, int cy) {
    wxColour fg, bg;
    StatusColours(s, fg, bg);
    dc.SetFont(theme::font(Font::SmallBold));
    auto ts = dc.GetTextExtent(text);
    int h = 22, w = ts.x + 26;
    wxRect r(x, cy - h / 2, w, h);
    theme::fillRoundRect(dc, r, h / 2, bg);
    theme::fillRoundRect(dc, wxRect(x + 9, cy - 3, 6, 6), 3, fg);
    dc.SetTextForeground(fg);
    dc.DrawText(text, x + 19, cy - ts.y / 2);
    return w;
}

wxString ScheduleName(const tf::Schedule& s) { return theme::u8(s.name.empty() ? s.payee : s.name); }

wxString CounterLabel(const tf::Ledger& l, const tf::Schedule& s) {
    if (s.loan.active()) {
        auto* a = l.account(s.loan.liabilityId);
        return "Loan: " + (a ? theme::u8(a->name) : wxString("principal")) + " + interest";
    }
    tf::Id c = s.counterId();
    if (c == tf::kNoId) return wxString::Format("Split, %d lines", static_cast<int>(s.splits.size()) - 1);
    auto* a = l.account(c);
    if (!a) return {};
    if (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability) return theme::u8(a->name);
    wxString lbl = categoryLabel(*a);
    lbl.Replace(":", kSep);
    return lbl;
}

tf::Id NewSchedule(wxWindow* parent, AppContext& ctx, std::optional<tf::Schedule> prefill, tf::Id linkTxn) {
    tf::Schedule s;
    if (prefill) s = *prefill;
    else {
        s.rec = tf::recurrenceFrom(tf::Freq::Monthly, Today(ctx));
        s.rec.start = tf::Date();  // the form fills today and lets the day follow what is typed
    }
    ScheduleEditor dlg(parent, ctx, s, true, linkTxn);
    if (dlg.RunModal() != wxID_OK) return tf::kNoId;
    auto made = tf::getSchedule(*ctx.ledger, dlg.SavedId());
    if (made) {
        auto info = tf::scheduleInfo(*ctx.ledger, *made, Today(ctx));
        wxString next = info.next ? " Next: " + theme::date(info.next->date) + "." : wxString();
        status(ctx, wxString::Format(L"Created \x201C%s\x201D: %s.%s  Ctrl+Z undoes.", ScheduleName(*made),
                                     theme::u8(tf::describeRule(made->rec)), next));
    }
    return dlg.SavedId();
}

bool EditSchedule(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return false;
    if (s->loan.active()) {
        LoanDialog dlg(parent, ctx, &*s);
        bool ok = dlg.RunModal() == wxID_OK;
        if (ok) status(ctx, wxString::Format(L"Saved \x201C%s\x201D.  Ctrl+Z undoes.", ScheduleName(*s)));
        return ok;
    }
    int follow = 0;
    {
        ScheduleEditor dlg(parent, ctx, *s, false, tf::kNoId);
        if (dlg.RunModal() == wxID_OK) {
            status(ctx, wxString::Format(L"Saved \x201C%s\x201D.  Ctrl+Z undoes.", ScheduleName(*s)));
            return true;
        }
        follow = dlg.Follow();
    }
    if (follow == 1) DeleteSchedule(ctx, id);
    else if (follow == 2) TogglePause(ctx, id);
    return follow != 0;
}

tf::Id NewLoan(wxWindow* parent, AppContext& ctx) {
    LoanDialog dlg(parent, ctx, nullptr);
    if (dlg.RunModal() != wxID_OK) return tf::kNoId;
    if (auto s = tf::getSchedule(*ctx.ledger, dlg.SavedId()))
        status(ctx, wxString::Format(L"Created \x201C%s\x201D: %s a month from %s.  Ctrl+Z undoes.", ScheduleName(*s),
                                     theme::money(-s->amount()), theme::date(s->rec.start)));
    return dlg.SavedId();
}

void ShowAmortization(wxWindow* parent, AppContext& ctx, tf::Id id) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s || !s->loan.active()) return;
    std::set<int> paid;
    for (auto& [ymd, r] : tf::occRecords(*ctx.ledger, id))
        if (r.state == tf::OccState::Entered)
            if (auto o = tf::occurrenceByNominal(s->rec, r.nominal)) paid.insert(o->index);
    AmortizationDialog dlg(parent, ctx, s->loan, s->rec, paid, ScheduleName(*s));
    dlg.RunModal();
}

void MakeRecurring(wxWindow* parent, AppContext& ctx, tf::Id txnId, tf::Id accountId) {
    auto t = ctx.ledger->transaction(txnId);
    if (!t) return;
    tf::Schedule s = tf::scheduleFromTransaction(*ctx.ledger, *t, accountId);
    NewSchedule(parent, ctx, s, txnId);
}

void DeleteSchedule(AppContext& ctx, tf::Id id) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return;
    wxString nm = ScheduleName(*s);
    if (!ConfirmDelete(nullptr, wxString(L"\x201C") + nm + L"\x201D", "The transactions it already entered stay.")) return;
    if (run(ctx, "Delete Schedule", [id](tf::Ledger& l) { tf::deleteSchedule(l, id); }))
        status(ctx, wxString::Format(L"Deleted \x201C%s\x201D (the transactions it entered stay).  Ctrl+Z brings it back.", nm));
}

void TogglePause(AppContext& ctx, tf::Id id) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return;
    bool to = !s->paused;
    wxString nm = ScheduleName(*s);
    if (run(ctx, to ? "Pause Schedule" : "Resume Schedule", [id, to](tf::Ledger& l) { tf::setSchedulePaused(l, id, to); }))
        status(ctx, wxString::Format(to ? L"Paused \x201C%s\x201D: nothing is due or entered until you resume it.  Ctrl+Z undoes."
                                        : L"Resumed \x201C%s\x201D.  Ctrl+Z undoes.",
                                     nm));
}

bool EnterOccurrence(AppContext& ctx, tf::Id id, tf::Date nominal, tf::Date date, std::optional<tf::Money> amount) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return false;
    auto o = tf::occurrenceByNominal(s->rec, nominal);
    if (!o) return false;
    if (!date.valid()) {
        date = o->date;
        for (auto& [ymd, r] : tf::occRecords(*ctx.ledger, id))
            if (r.nominal == nominal && r.state == tf::OccState::Postponed) date = r.newDate;
    }
    tf::Date today = Today(ctx);
    wxString nm = ScheduleName(*s);
    if (!run(ctx, "Enter " + nm, [=](tf::Ledger& l) { tf::enterOccurrence(l, id, nominal, date, amount, false, today); })) return false;
    status(ctx, wxString::Format(L"Entered \x201C%s\x201D dated %s.  Ctrl+Z undoes.", nm, theme::date(date)));
    return true;
}

bool SkipOccurrence(AppContext& ctx, tf::Id id, tf::Date nominal) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return false;
    wxString nm = ScheduleName(*s);
    tf::Date today = Today(ctx);
    if (!run(ctx, "Skip " + nm, [=](tf::Ledger& l) { tf::skipOccurrence(l, id, nominal, today); })) return false;
    auto after = tf::getSchedule(*ctx.ledger, id);
    auto next = after ? tf::nextPending(*ctx.ledger, *after) : std::nullopt;
    status(ctx, wxString::Format(L"Skipped \x201C%s\x201D for %s.", nm, theme::date(nominal)) +
                    (next ? " Next: " + theme::date(next->date) + "." : wxString(" It has no more dates.")) + "  Ctrl+Z undoes.");
    return true;
}

bool EnterNext(AppContext& ctx, tf::Id id, bool datedToday) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return false;
    auto n = tf::nextPending(*ctx.ledger, *s);
    if (!n) {
        status(ctx, "This schedule has no more dates.");
        return false;
    }
    return EnterOccurrence(ctx, id, n->occ.nominal, datedToday ? Today(ctx) : n->date);
}

bool SkipNext(AppContext& ctx, tf::Id id) {
    auto s = tf::getSchedule(*ctx.ledger, id);
    if (!s) return false;
    auto n = tf::nextPending(*ctx.ledger, *s);
    if (!n) return false;
    return SkipOccurrence(ctx, id, n->occ.nominal);
}

void ShowDue(wxWindow* parent, AppContext& ctx, bool onOpen) {
    wxString summary;
    {
        DuePanel dlg(parent, ctx, onOpen);
        dlg.RunModal();
        summary = dlg.Summary();
    }
    tf::markAutoEntriesSeen(*ctx.ledger);
    if (ctx.cmds->onChange) ctx.cmds->onChange();
    if (!summary.empty()) status(ctx, summary);
}

void RunOnOpen(wxWindow* frame, AppContext& ctx, const std::function<bool()>& userBusy) {
    if (ctx.screenshotMode) return;
    auto& L = *ctx.ledger;
    tf::Date today = Today(ctx);
    bool autoDue = false;
    for (auto& s : tf::listSchedules(L))
        if (!s.paused && s.mode == tf::ScheduleMode::Auto && !tf::pendingOccurrences(L, s, today.addDays(std::max(0, s.remindDays))).empty())
            autoDue = true;
    int n = 0;
    if (autoDue) run(ctx, "Enter Scheduled Transactions", [&n, today](tf::Ledger& l) { n = tf::runAutoEntries(l, today); });
    auto entries = tf::dueEntries(L, today);
    static const char* kShownKey = "due_panel_shown";
    tf::Date lastShown(std::atoi(L.meta(kShownKey, "0").c_str()));
    if (tf::dueOpensByItself(lastShown, today, !entries.empty(), false)) {
        wxString summary;
        bool shown = false;
        {
            DuePanel dlg(frame, ctx, true);
            // asked as late as possible (building the panel takes a moment): keys typed meanwhile
            // must not land in the panel
            if (!tf::dueOpensByItself(lastShown, today, true, userBusy && userBusy())) {
                // fall through to the status bar
            } else {
                L.setMeta(kShownKey, std::to_string(today.ymd));
                shown = true;
                dlg.RunModal();
                summary = dlg.Summary();
            }
        }
        if (shown) {
            tf::markAutoEntriesSeen(L);
            if (ctx.cmds->onChange) ctx.cmds->onChange();
            if (!summary.empty()) status(ctx, summary);
            return;
        }
    }
    int waiting = tf::dueCount(L, today);
    wxString msg;
    if (n) msg = wxString::Format("Entered %d scheduled transaction%s automatically (Ctrl+Z undoes).", n, n == 1 ? "" : "s");
    if (waiting)
        msg += (msg.empty() ? wxString() : wxString("  ")) +
               wxString::Format("%d bill%s or deposit%s due: Ctrl+Shift+R reviews %s.", waiting, waiting == 1 ? "" : "s",
                                waiting == 1 ? "" : "s", waiting == 1 ? "it" : "them");
    if (!msg.empty()) status(ctx, msg);
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    if (which == "schedule_due") {
        // as on the morning after payday: the 09/30 paycheck was entered automatically
        for (auto& s : tf::listSchedules(L))
            if (s.name == "Paycheck") {
                auto st = L.db().prepare("UPDATE schedule_occ SET auto=1, seen=0 WHERE schedule_id=? AND nominal=20260930");
                st.bind(1, s.id);
                st.run();
            }
    }
    if (which == "schedule_edit") {
        for (auto& s : tf::listSchedules(L))
            if (s.name == "Paycheck") {
                auto* d = new ScheduleEditor(frame, ctx, s, false, tf::kNoId);
                d->ShowStatic();
                return d;
            }
        return nullptr;
    }
    if (which == "schedule_due") {
        auto* d = new DuePanel(frame, ctx, false);
        d->ShowStatic();
        d->DemoEdit();
        return d;
    }
    return nullptr;
}

void AddShotLoan(tf::Ledger& l) {
    for (auto& s : tf::listSchedules(l))
        if (s.loan.active()) return;
    auto* chk = l.findAccount("Assets:Checking");
    if (!chk) return;
    const tf::Id chkId = chk->id;
    tf::NewAccountSpec a;
    a.name = "Car Loan";
    a.type = tf::AccountType::Liability;
    a.kind = tf::AccountKind::Loan;
    a.onBudget = false;
    a.description = "Ally Auto, 60 months at 6%";
    a.openingBalance = tf::Money(2000000);
    a.openingDate = tf::Date(20260828);
    tf::Id liab = tf::createAccount(l, a);
    tf::LoanSpec spec;
    spec.name = "Car loan";
    spec.payee = "Ally Auto";
    spec.fromAccount = chkId;
    spec.firstPayment = tf::Date(20260928);
    spec.terms.principal = tf::Money(2000000);
    spec.terms.aprE4 = 60000;
    spec.terms.months = 60;
    spec.terms.liabilityId = liab;
    spec.terms.interestId = tf::ensureCategoryPath(l, tf::AccountType::Expense, "Auto:Loan Interest");
    tf::insertSchedule(l, tf::makeLoanSchedule(l, spec));
}

}  // namespace schedui
