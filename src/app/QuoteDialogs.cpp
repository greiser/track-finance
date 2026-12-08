#include "QuoteDialogs.h"
#include "Prefs.h"

#include <wx/app.h>
#include <wx/dialog.h>
#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/filename.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <iterator>
#include <thread>
#include <vector>

#include "Commands.h"
#include "DateField.h"
#include "Forms.h"
#include "Http.h"
#include "InvestDialogs.h"
#include "Invest.h"
#include "Quotes.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace quoteui {

namespace {

// ---------------------------------------------------------------- formatting

wxString priceText(int64_t p) { return theme::u8(tf::formatPrice(p)); }
wxString signedPrice(int64_t d) {
    if (d == 0) return "0.00";
    return (d > 0 ? wxString("+") : wxString(L"\x2212")) + priceText(d < 0 ? -d : d);
}
wxString signedMoney(tf::Money m) {
    if (m.cents == 0) return "0.00";
    return (m.cents > 0 ? wxString("+") : wxString(L"\x2212")) + theme::money(tf::Money(m.cents < 0 ? -m.cents : m.cents));
}
wxString pctText(double v) {
    if (!std::isfinite(v)) return wxString(L"\x2013");
    double a = std::fabs(v * 100.0);
    wxString s = wxString::Format("%.2f%%", a);
    if (s == "0.00%") return s;
    return (v > 0 ? wxString("+") : wxString(L"\x2212")) + s;
}
tf::Date todayOf(const AppContext& ctx) { return ctx.today.valid() ? ctx.today : tf::Date::today(); }

// Screenshots happen "at" 4:05 PM UTC on the fixed day and render in UTC, so they never depend
// on the clock or the machine's time zone.
int64_t shotEpoch(const AppContext& ctx) { return tf::unixDays(todayOf(ctx)) * 86400 + 16 * 3600 + 5 * 60; }
int64_t nowUnix(const AppContext& ctx) {
    if (ctx.screenshotMode) return shotEpoch(ctx);
    return static_cast<int64_t>(std::time(nullptr));
}
// Local date and "4:05 PM" of a unix time (UTC in screenshot mode).
std::pair<tf::Date, wxString> localTime(const AppContext& ctx, int64_t t) {
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    if (ctx.screenshotMode) gmtime_s(&tm, &tt);
    else localtime_s(&tm, &tt);
    tf::Date d = tf::Date::fromYMD(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    int h = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
    return {d, wxString::Format("%d:%02d %s", h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM")};
}
// "today 4:05 PM", "yesterday 9:12 AM", "09/28/2026 4:05 PM"
wxString whenText(const AppContext& ctx, int64_t t) {
    auto [d, clock] = localTime(ctx, t);
    tf::Date today = ctx.screenshotMode ? todayOf(ctx) : localTime(ctx, nowUnix(ctx)).first;
    if (d == today) return "today " + clock;
    if (d == today.addDays(-1)) return "yesterday " + clock;
    return theme::date(d) + " " + clock;
}

wxString sourceName(const std::string& key) { return theme::u8(tf::priceSourceName(key)); }
wxString providersText(const tf::QuotePrefs& p) {
    wxString s;
    for (size_t i = 0; i < p.order.size(); ++i) s += (i ? ", then " : "") + theme::u8(tf::quoteSourceName(p.order[i]));
    return s;
}

// Holdings at market value and net worth (assets + liabilities, holdings at market value).
tf::Money holdingsValue(const tf::Ledger& l) {
    tf::Money v;
    for (auto& [id, m] : tf::marketValues(l)) v += m;
    return v;
}
tf::Money netWorth(const tf::Ledger& l) {
    tf::Money v;
    for (auto& [id, m] : tf::valuedBalances(l)) {
        auto* a = l.account(id);
        if (a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) v += m;
    }
    return v;
}
// Shares of each security held across every investment account.
std::map<tf::Id, int64_t> sharesHeld(const tf::Ledger& l) {
    std::map<tf::Id, int64_t> out;
    for (auto& a : l.accounts())
        if (tf::isInvestmentAccount(a))
            for (auto& h : tf::portfolio(l, a.id).holdings) out[h.security.id] += h.qty;
    return out;
}

bool transportError(tf::QuoteError e) {
    return e == tf::QuoteError::Network || e == tf::QuoteError::Timeout || e == tf::QuoteError::RateLimited || e == tf::QuoteError::Server;
}

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}

// A modal dialog other than `except` is up: the book must not change under it.
bool otherModalOpen(wxWindow* except) {
    for (auto node = wxTopLevelWindows.GetFirst(); node; node = node->GetNext()) {
        auto* d = wxDynamicCast(node->GetData(), wxDialog);
        if (d && d != except && d->IsShown() && d->IsModal()) return true;
    }
    return false;
}

void paintIcon(wxDC& dc, int cx, int cy, int r, const wxColour& fill, wchar_t glyph, const wxColour& fg) {
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (gc) {
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(fill));
        gc->DrawEllipse(cx - r, cy - r, 2 * r, 2 * r);
        if (glyph == L'\x2713') {  // check mark, drawn
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(fg).Width(r * 0.22)));
            wxGraphicsPath p = gc->CreatePath();
            p.MoveToPoint(cx - r * 0.42, cy + r * 0.02);
            p.AddLineToPoint(cx - r * 0.1, cy + r * 0.34);
            p.AddLineToPoint(cx + r * 0.46, cy - r * 0.32);
            gc->StrokePath(p);
            return;
        }
    }
    if (glyph) {
        dc.SetFont(theme::fontOf(std::max(7, r - 1), wxFONTWEIGHT_BOLD));
        dc.SetTextForeground(fg);
        wxString g(glyph);
        auto sz = dc.GetTextExtent(g);
        dc.DrawText(g, cx - sz.x / 2, cy - sz.y / 2 - 1);
    }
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

// ---------------------------------------------------------------- the update run

// Everything the update card shows. The live card reads the runner's; a screenshot builds one.
struct RunState {
    std::vector<tf::QuoteJob> jobs;
    std::vector<tf::QuoteResult> results;    // fetched so far, in job order
    std::vector<tf::QuoteOutcome> outcomes;  // once applied
    bool running = false, applied = false, stopped = false, undone = false, bookChanged = false;
    int current = -1;                        // job being fetched
    int64_t startedAt = 0, finishedAt = 0;
    tf::Money valueBefore, valueAfter, netBefore, netAfter;
    wxString providers;
    std::map<tf::Id, int64_t> shares;
    wxString applyError;

    const tf::QuoteOutcome* Outcome(tf::Id sec) const {
        for (auto& o : outcomes)
            if (o.securityId == sec) return &o;
        return nullptr;
    }
    // answered by a provider (whatever it did to the book)
    int Checked() const {
        int n = 0;
        for (auto& o : outcomes)
            if (o.ok()) ++n;
        return n;
    }
    // the book now values the security at a new online price
    int Updated() const {
        int n = 0;
        for (auto& o : outcomes)
            if (o.changed() && !o.latestKept) ++n;
        return n;
    }
    // the quote's date already had a price typed by hand: it was kept
    int Kept() const {
        int n = 0;
        for (auto& o : outcomes)
            if (o.ok() && o.latestKept) ++n;
        return n;
    }
    // answered, and the book already had that price
    int Current() const { return Checked() - Updated() - Kept(); }
    int Failed() const {
        int n = 0;
        for (auto& o : outcomes)
            if (!o.ok() && o.error != tf::QuoteError::Cancelled) ++n;
        return n;
    }
    int HistoryAdded() const {
        int n = 0;
        for (auto& o : outcomes) n += o.added;
        return n;
    }
};

class Runner : public wxEvtHandler {
public:
    static Runner& Get() {
        static Runner* r = new Runner;  // lives until the process ends (the worker may outlive windows)
        return *r;
    }
    bool Busy() const { return st_.running; }
    const RunState& State() const { return st_; }
    AppContext* Ctx() const { return ctx_; }
    wxWindow* card = nullptr;            // the card showing this run (excluded from the modal check)
    std::function<void()> onChange;      // the card
    std::map<void*, std::function<void()>> listeners;

    void Start(AppContext& ctx, std::vector<tf::QuoteJob> jobs) {
        ctx_ = &ctx;
        bookSerial_ = ctx.bookSerial;
        st_ = RunState();
        st_.jobs = std::move(jobs);
        st_.running = true;
        st_.startedAt = nowUnix(ctx);
        st_.providers = providersText(tf::quotePrefs(*ctx.ledger));
        st_.shares = sharesHeld(*ctx.ledger);
        st_.valueBefore = holdingsValue(*ctx.ledger);
        st_.netBefore = netWorth(*ctx.ledger);
        sh_ = std::make_shared<Shared>();
        sh_->http = std::make_shared<HttpClient>();
        auto sh = sh_;
        auto jobsCopy = st_.jobs;
        // replaces whatever the last run said (an error from before "Try again"), card or not
        status(ctx, wxString::Format("Updating prices online: 1 of %d...", static_cast<int>(st_.jobs.size())));
        auto ep = tf::QuoteEndpoints::fromEnvironment();
        std::thread([sh, jobsCopy, ep] {
            tf::ProviderHealth health;
            for (size_t i = 0; i < jobsCopy.size(); ++i) {
                if (sh->cancel.load()) break;
                {
                    std::lock_guard<std::mutex> g(sh->mu);
                    sh->current = static_cast<int>(i);
                }
                // an exception here would end the app (a thread's): it is this security's failure instead
                tf::QuoteResult r;
                try {
                    r = tf::fetchQuote(jobsCopy[i], [sh](const std::string& url) { return sh->http->Get(url); }, ep, &health, &sh->cancel);
                } catch (const std::exception& e) {
                    r.job = jobsCopy[i];
                    r.error = tf::QuoteError::BadResponse;
                    r.message = "The answer for " + jobsCopy[i].ticker + " could not be read (" + std::string(e.what()).substr(0, 200) + ").";
                } catch (...) {
                    r.job = jobsCopy[i];
                    r.error = tf::QuoteError::BadResponse;
                    r.message = "The answer for " + jobsCopy[i].ticker + " could not be read.";
                }
                {
                    std::lock_guard<std::mutex> g(sh->mu);
                    sh->results.push_back(std::move(r));
                }
                // be polite: providers throttle bursts
                if (i + 1 < jobsCopy.size() && !sh->cancel.load()) std::this_thread::sleep_for(std::chrono::milliseconds(120));
            }
            std::lock_guard<std::mutex> g(sh->mu);
            sh->finished = true;
        }).detach();
        if (!timer_.IsRunning()) timer_.Start(120);
        Notify();
    }

    // Stops at once: what finished is applied, the rest is reported as not checked.
    void Stop() {
        if (!st_.running || !sh_) return;
        sh_->cancel = true;
        sh_->http->Abort();
        st_.stopped = true;
        {
            std::lock_guard<std::mutex> g(sh_->mu);
            st_.results = sh_->results;
        }
        sh_.reset();  // whatever the worker still produces is ignored
        Apply();
    }

    bool CanUndo() const {
        return st_.applied && !st_.undone && ctx_ && ctx_->bookSerial == bookSerial_ && ctx_->cmds->undoLabel() == kLabel && undoArmed_;
    }
    void Undo() {
        if (!CanUndo()) return;
        ctx_->cmds->undo();
        st_.undone = true;
        undoArmed_ = false;
        status(*ctx_, "Price update undone.  Ctrl+Y redoes it.");
        Notify();
    }

    static constexpr const char* kLabel = "Update Prices Online";

private:
    struct Shared {
        std::mutex mu;
        std::vector<tf::QuoteResult> results;
        int current = -1;
        bool finished = false;
        std::atomic<bool> cancel{false};
        std::shared_ptr<HttpClient> http;
    };

    Runner() {
        timer_.SetOwner(this);
        Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Poll(); });
    }

    void Poll() {
        if (!st_.running || !sh_) {
            timer_.Stop();
            return;
        }
        bool finished;
        {
            std::lock_guard<std::mutex> g(sh_->mu);
            bool changed = sh_->results.size() != st_.results.size() || sh_->current != st_.current;
            st_.results = sh_->results;
            st_.current = sh_->current;
            finished = sh_->finished;
            if (!changed && !finished) return;
        }
        if (finished) Apply();
        else Notify();
    }

    void Apply() {
        if (!ctx_) return;
        if (ctx_->bookSerial != bookSerial_) {
            // another book was opened meanwhile: these prices are not for it
            st_.running = false;
            st_.bookChanged = true;
            timer_.Stop();
            Notify();
            return;
        }
        if (otherModalOpen(card)) {
            // a form is open: wait until it closes before the book changes under it
            if (!timer_.IsRunning()) timer_.Start(250);
            pendingApply_ = true;
            return;
        }
        pendingApply_ = false;
        std::vector<tf::QuoteResult> apply;
        for (auto& r : st_.results)
            if (r.error != tf::QuoteError::Cancelled) apply.push_back(r);
        int64_t now = nowUnix(*ctx_);
        std::vector<tf::QuoteOutcome> outs;
        wxString err;
        if (tf::quoteResultsChangeBook(apply))
            runOp(card, *ctx_, kLabel, [&](tf::Ledger& l) { outs = tf::applyQuotes(l, apply, now); }, &err);
        else if (!apply.empty())
            outs = tf::applyQuotes(*ctx_->ledger, apply, now);  // writes nothing: no undo step
        st_.applyError = err;
        // securities the run never reached (stopped)
        for (auto& j : st_.jobs) {
            bool have = false;
            for (auto& o : outs)
                if (o.securityId == j.securityId) have = true;
            if (have) continue;
            tf::QuoteOutcome o;
            o.securityId = j.securityId;
            o.symbol = j.ticker;
            if (auto s = tf::security(*ctx_->ledger, j.securityId)) o.name = s->name;
            o.error = tf::QuoteError::Cancelled;
            o.message = "Not checked: the update was stopped.";
            outs.push_back(o);
        }
        // in job order
        std::vector<tf::QuoteOutcome> ordered;
        for (auto& j : st_.jobs)
            for (auto& o : outs)
                if (o.securityId == j.securityId) ordered.push_back(o);
        st_.outcomes = ordered;
        st_.running = false;
        st_.applied = err.empty();
        st_.finishedAt = now;
        st_.valueAfter = holdingsValue(*ctx_->ledger);
        st_.netAfter = netWorth(*ctx_->ledger);
        undoArmed_ = tf::quoteResultsChangeBook(apply) && err.empty();
        timer_.Stop();
        // the status bar says what happened (also when the card was hidden)
        int ok = st_.Updated(), checked = st_.Checked(), bad = st_.Failed();
        wxString s;
        if (!err.empty()) s = "Prices not saved: " + err;
        else if (checked == 0 && bad > 0) {
            const tf::QuoteOutcome* first = nullptr;
            for (auto& o : st_.outcomes)
                if (!o.ok() && o.error != tf::QuoteError::Cancelled) { first = &o; break; }
            s = "Prices not updated: " + theme::u8(first ? first->message : std::string());
        } else {
            s = wxString::Format("Prices updated %s: %d of %d", localTime(*ctx_, now).second, ok, static_cast<int>(st_.jobs.size()));
            if (int kept = st_.Kept()) s += wxString::Format(kept == 1 ? ", %d typed price kept" : ", %d typed prices kept", kept);
            if (int cur = st_.Current()) s += wxString::Format(", %d already current", cur);
            if (bad) {
                wxString names;
                int shown = 0;
                for (auto& o : st_.outcomes)
                    if (!o.ok() && o.error != tf::QuoteError::Cancelled && shown++ < 3)
                        names += (names.empty() ? "" : ", ") + theme::u8(o.symbol) + ": " + theme::u8(tf::quoteErrorTitle(o.error)).Lower();
                s += wxString::Format(", %d need%s attention (%s)", bad, bad == 1 ? "s" : "", names);
            }
            tf::Money dv = st_.valueAfter - st_.valueBefore;
            if (dv.cents) s += ".  Holdings " + signedMoney(dv);
            // only a run that wrote something can be undone
            s += undoArmed_ ? wxString(".  Ctrl+Z undoes it.") : wxString(".  Nothing was changed.");
        }
        if (st_.stopped) s = undoArmed_ || !err.empty() ? "Stopped. " + s : wxString("Price update stopped: nothing was changed.");
        status(*ctx_, s);
        Notify();
        // the dimmed app behind the card is a picture taken when it opened: retake it so the
        // holdings note and status bar show the finished update, not "Updating... 1 of 6"
        CallAfter([this] {
            if (auto* mc = dynamic_cast<ModalCard*>(card)) mc->RefreshBackdrop();
        });
    }

    void Notify() {
        if (st_.running && ctx_ && !card) {
            int n = static_cast<int>(st_.jobs.size());
            status(*ctx_, wxString::Format("Updating prices online: %d of %d...  F9 shows the progress.", std::min(n, static_cast<int>(st_.results.size()) + 1), n));
        }
        if (onChange) onChange();
        auto ls = listeners;
        for (auto& [k, fn] : ls)
            if (fn) fn();
    }

    RunState st_;
    std::shared_ptr<Shared> sh_;
    AppContext* ctx_ = nullptr;
    uint64_t bookSerial_ = 0;  // the book the run is for (not the ledger's address: it can be reused)
    wxTimer timer_;
    bool pendingApply_ = false;
    bool undoArmed_ = false;
};

// ---------------------------------------------------------------- update card

constexpr int kResRowH = 56;
constexpr int kResHeadH = 32;

// The band at the top of the update card: progress while running, the outcome afterwards.
class StatusBand : public wxWindow {
public:
    StatusBand(wxWindow* parent, const AppContext& ctx) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 76)), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, 76));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return Spoken(); };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(const RunState* s) {
        s_ = s;
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }
    wxString Headline() const {
        if (!s_) return {};
        const auto& s = *s_;
        int n = static_cast<int>(s.jobs.size());
        if (s.running) {
            int done = static_cast<int>(s.results.size());
            int cur = std::min(done, n - 1);
            wxString who = cur >= 0 ? theme::u8(s.jobs[cur].ticker) : wxString();
            return wxString::Format("Checking %s", who) + wxString::Format(L"  \x00B7  %d of %d", std::min(done + 1, n), n);
        }
        if (s.bookChanged) return "Another book was opened: these prices were not saved";
        if (!s.applyError.empty()) return "Prices not saved";
        if (s.undone) return "Update undone: prices are as they were";
        int ok = s.Updated(), bad = s.Failed();
        if (s.Checked() == 0 && bad > 0) return "Prices not updated";
        if (s.stopped) return ok ? wxString::Format("Stopped: %d of %d prices updated", ok, n) : wxString("Stopped: nothing was changed");
        if (ok == 0) return bad ? wxString("No prices changed") : wxString("Every price was already up to date");
        return wxString::Format(ok == 1 && n == 1 ? "%d of %d price updated" : "%d of %d prices updated", ok, n);
    }
    wxString Detail() const {
        if (!s_) return {};
        const auto& s = *s_;
        if (s.running) return "Esc hides this card; the update keeps going and the status bar shows when it is done.";
        if (!s.applyError.empty()) return s.applyError;
        if (s.undone) return "Ctrl+Y (Edit > Redo) brings the new prices back.";
        int ok = s.Checked(), bad = s.Failed();
        if (ok == 0 && bad > 0) {
            for (auto& o : s.outcomes)
                if (!o.ok() && o.error != tf::QuoteError::Cancelled) return theme::u8(o.message);
        }
        wxString d;
        if (bad) d += wxString::Format(bad == 1 ? "%d needs attention" : "%d need attention", bad);
        int skipped = 0;
        for (auto& o : s.outcomes)
            if (o.error == tf::QuoteError::Cancelled) ++skipped;
        if (skipped) d += (d.empty() ? wxString() : wxString(L"  \x00B7  ")) + wxString::Format("%d not checked", skipped);
        auto add = [&d](const wxString& t) { d += (d.empty() ? wxString() : wxString(L"  \x00B7  ")) + t; };
        if (int kept = s.Kept()) add(wxString::Format(kept == 1 ? "%d typed price kept" : "%d typed prices kept", kept));
        if (int cur = s.Current(); cur && s.Updated()) add(wxString::Format("%d already current", cur));
        int hist = s.HistoryAdded();
        if (hist) d += (d.empty() ? wxString() : wxString(L"  \x00B7  ")) + wxString::Format(hist == 1 ? "%d daily price added" : "%d daily prices added", hist);
        if (ok && !bad && !skipped && s.Updated()) d += (d.empty() ? wxString() : wxString(L"  \x00B7  ")) + "every price is current";
        return d;
    }
    wxString Spoken() const {
        wxString t = Headline() + ". " + Detail();
        if (s_ && s_->applied && !s_->undone)
            t += ". Holdings value " + theme::money(s_->valueBefore) + " to " + theme::money(s_->valueAfter) + ", net worth " +
                 theme::money(s_->netAfter);
        return t;
    }

private:
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        if (!s_) return;
        const auto& s = *s_;
        wxRect r = GetClientRect();
        bool allBad = !s.running && s.Checked() == 0 && s.Failed() > 0;
        bool someBad = !s.running && s.Failed() > 0;
        wxColour tint = s.running ? c.accent : (allBad || !s.applyError.empty() || s.bookChanged) ? c.negative : someBad ? c.warning : c.positive;
        theme::fillRoundRect(dc, r, theme::kRadius + 2, theme::blend(tint, c.surface, 0.93), theme::blend(tint, c.surface, 0.72));
        int x = 18;
        if (s.running) {
            paintIcon(dc, x + 14, r.height / 2, 14, theme::blend(c.accent, c.surface, 0.80), L'\x21BB', c.accent);
        } else if (allBad || !s.applyError.empty() || s.bookChanged) {
            paintIcon(dc, x + 14, r.height / 2, 14, c.negative, L'!', c.accentText);
        } else if (s.undone) {
            paintIcon(dc, x + 14, r.height / 2, 14, c.textMuted, L'\x21B6', c.accentText);
        } else {
            paintIcon(dc, x + 14, r.height / 2, 14, someBad ? c.warning : c.positive, L'\x2713', c.accentText);
        }
        x += 44;
        // right: what it did to the holdings and net worth
        int right = r.width - 20;
        if (!s.running && s.applied && !s.undone && s.Checked() > 0) {
            auto kpi = [&](const wxString& label, tf::Money before, tf::Money after, int rightEdge) {
                tf::Money d = after - before;
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, label, rightEdge, 14);
                dc.SetFont(theme::fontAt(Font::NumericBold, 12));
                wxString delta = signedMoney(d);
                auto dw = dc.GetTextExtent(delta).x;
                dc.SetTextForeground(d.cents < 0 ? c.negative : d.cents > 0 ? c.positive : c.textMuted);
                theme::drawTextRight(dc, delta, rightEdge, 34);
                dc.SetFont(theme::font(Font::Numeric));
                dc.SetTextForeground(c.textMuted);
                wxString ba = theme::money(before) + wxString(L"  \x2192  ") + theme::money(after);
                theme::drawTextRight(dc, ba, rightEdge - dw - 12, 36);
                return std::max(dc.GetTextExtent(ba).x + dw + 12, 120);
            };
            int w1 = kpi("NET WORTH", s.netBefore, s.netAfter, right);
            int w2 = kpi("HOLDINGS VALUE", s.valueBefore, s.valueAfter, right - w1 - 36);
            dc.SetPen(wxPen(theme::blend(tint, c.surface, 0.6)));
            dc.DrawLine(right - w1 - 18, 14, right - w1 - 18, r.height - 14);
            right = right - w1 - 36 - w2 - 28;
        }
        dc.SetFont(theme::fontOf(13, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(c.text);
        theme::drawTextEllipsized(dc, Headline(), x, 13, right - x);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(allBad || !s.applyError.empty() ? c.negative : c.textMuted);
        if (s.running) {
            // progress bar under the headline
            int n = std::max<int>(1, static_cast<int>(s.jobs.size()));
            int done = static_cast<int>(s.results.size());
            wxRect bar(x, 42, std::min(420, right - x), 6);
            theme::fillRoundRect(dc, bar, 3, theme::blend(c.accent, c.surface, 0.8));
            int fw = bar.width * done / n;
            if (fw > 0) theme::fillRoundRect(dc, wxRect(bar.x, bar.y, std::max(6, fw), 6), 3, c.accent);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, Detail(), x, 53, right - x);
        } else {
            theme::drawTextEllipsized(dc, Detail(), x, 41, right - x);
        }
    }
    const AppContext& ctx_;
    const RunState* s_ = nullptr;
};

// One row per security: the new price, day change, as-of, source and history, value change; or
// the error and what to do about it.
class ResultsList : public wxWindow {
public:
    ResultsList(wxWindow* parent, const AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetName("Update results");
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Clamp(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { if (sel_ < 0 && Count()) sel_ = 0; Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetY());
            if (r >= 0) Select(r);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int r = RowAt(e.GetY());
            if (r >= 0 && onActivate) { Select(r); onActivate(r); }
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * kResRowH;
            Clamp();
            Refresh();
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case WXK_DOWN: Select(std::min(Count() - 1, sel_ + 1)); return;
                case WXK_UP: Select(std::max(0, sel_ - 1)); return;
                case WXK_HOME: Select(0); return;
                case WXK_END: Select(Count() - 1); return;
                case WXK_SPACE:
                    if (sel_ >= 0 && onActivate) onActivate(sel_);
                    return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return Count(); };
        acc->name = [this](int id) { return id == 0 ? wxString("Update results") : Spoken(id - 1); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long st = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) st |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return st;
        };
        acc->rect = [this](int id) { return wxRect(0, kResHeadH + (id - 1) * kResRowH - scroll_, GetClientSize().x, kResRowH); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->description = [](int id) {
            return id == 0 ? wxString("Up and Down choose a security. Space opens its price history, or its quote settings when it failed. Enter closes the card.")
                           : wxString();
        };
        acc->action = [this](int id) { if (id > 0 && onActivate) { Select(id - 1); onActivate(id - 1); } };
        acc->actionName = [](int) { return wxString("Open"); };
        SetAccessible(acc);
    }
    std::function<void(int)> onActivate;
    std::function<void(int)> onSelect;
    void Set(const RunState* s) {
        s_ = s;
        if (sel_ >= Count()) sel_ = Count() - 1;
        Clamp();
        Refresh();
    }
    int Count() const { return s_ ? static_cast<int>(s_->jobs.size()) : 0; }
    int Selection() const { return sel_; }
    void Select(int r) {
        if (r < 0 || r >= Count()) return;
        sel_ = r;
        int y = r * kResRowH, h = GetClientSize().y - kResHeadH;
        if (y < scroll_) scroll_ = y;
        else if (y + kResRowH > scroll_ + h) scroll_ = y + kResRowH - h;
        Clamp();
        Refresh();
        if (onSelect) onSelect(r);
    }
    tf::Id SecurityAt(int r) const { return r >= 0 && r < Count() ? s_->jobs[r].securityId : tf::kNoId; }
    bool FailedAt(int r) const {
        if (r < 0 || r >= Count()) return false;
        auto* o = s_->Outcome(s_->jobs[r].securityId);
        return o && !o->ok();
    }
    int FitHeight() const { return kResHeadH + Count() * kResRowH + 2; }

    wxString Spoken(int r) const {
        const auto& j = s_->jobs[r];
        wxString sym = theme::u8(j.ticker);
        const tf::QuoteOutcome* o = s_->Outcome(j.securityId);
        if (!o) {
            if (r < static_cast<int>(s_->results.size())) return sym + ", fetched, saving";
            return sym + (r == s_->current ? ", checking" : ", waiting");
        }
        if (!o->ok()) return sym + ", " + theme::u8(o->name) + ", " + theme::u8(tf::quoteErrorTitle(o->error)) + ": " + theme::u8(o->message);
        if (o->latestKept) {
            wxString t = sym + ", " + theme::u8(o->name) + ", your typed price " + priceText(o->bookPrice) + " kept for " + theme::date(o->date) +
                         ", online " + priceText(o->price) + " from " + theme::u8(tf::quoteSourceName(o->source)) + " not used";
            if (o->added) t += wxString::Format(", %d price%s added", o->added, o->added == 1 ? "" : "s");
            auto it = s_->shares.find(j.securityId);
            if (it != s_->shares.end() && it->second)
                t += ", holding value " + signedMoney(HoldingChange(*o, it->second)) + ", " + theme::money(tf::valueOf(it->second, o->bookPrice));
            return t;
        }
        wxString t = sym + ", " + theme::u8(o->name) + ", " + priceText(o->price);
        if (o->prevClose) t += ", day change " + signedPrice(o->price - o->prevClose) + " (" + pctText(Ratio(o->price - o->prevClose, o->prevClose)) + ")";
        t += ", as of " + theme::date(o->date) + (o->timeLabel.empty() ? wxString() : " " + theme::u8(o->timeLabel));
        t += ", from " + theme::u8(tf::quoteSourceName(o->source));
        if (o->added) t += wxString::Format(", %d price%s added", o->added, o->added == 1 ? "" : "s");
        auto it = s_->shares.find(j.securityId);
        if (!o->changed()) t += ", already up to date";
        if (it != s_->shares.end() && it->second)
            t += ", holding value " + signedMoney(HoldingChange(*o, it->second)) + ", " + theme::money(tf::valueOf(it->second, o->bookPrice));
        return t;
    }

private:
    // What the update did to the holding: the price the book uses now against the one before.
    static tf::Money HoldingChange(const tf::QuoteOutcome& o, int64_t shares) {
        if (!o.prevPrice || !o.bookPrice) return {};
        return tf::valueOf(shares, o.bookPrice) - tf::valueOf(shares, o.prevPrice);
    }
    static double Ratio(int64_t a, int64_t b) { return b == 0 ? NAN : static_cast<double>(a) / static_cast<double>(b); }
    struct Cols {
        int icon, sec, price, change, asof, source, value;
    };
    Cols Geo() const {
        int w = GetClientSize().x;
        Cols c{};
        c.icon = 26;
        c.sec = 48;
        c.value = w - 20;
        c.source = c.value - 300;
        c.asof = c.source - 150;
        c.change = c.asof - 28;
        c.price = c.change - 112;
        return c;
    }
    int RowAt(int y) const {
        if (y < kResHeadH) return -1;
        int r = (y - kResHeadH + scroll_) / kResRowH;
        return r >= 0 && r < Count() ? r : -1;
    }
    void Clamp() {
        int maxS = std::max(0, kResHeadH + Count() * kResRowH + 2 - GetClientSize().y);
        scroll_ = std::clamp(scroll_, 0, maxS);
    }
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect card = GetClientRect();
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        if (!s_) return;
        auto L = Geo();
        dc.SetClippingRegion(wxRect(1, kResHeadH, card.width - 2, card.height - kResHeadH - 1));
        for (int r = 0; r < Count(); ++r) {
            int y = kResHeadH + r * kResRowH - scroll_;
            if (y + kResRowH < kResHeadH || y > card.height) continue;
            wxRect rr(1, y, card.width - 2, kResRowH);
            if (r == sel_ && (HasFocus() || ctx_.screenshotMode)) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(rr);
                if (HasFocus() && theme::focusRings()) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(rr.x, rr.y, 3, rr.height);
                }
            }
            if (r > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(16, y, card.width - 1, y);
            }
            PaintRow(dc, r, rr, L);
        }
        dc.DestroyClippingRegion();
        // header
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kResHeadH - dc.GetTextExtent("A").y) / 2 + 1;
        dc.DrawText("SECURITY", L.sec, hy);
        theme::drawTextRight(dc, "NEW PRICE", L.price, hy);
        theme::drawTextRight(dc, "DAY CHANGE", L.change, hy);
        dc.DrawText("AS OF", L.asof, hy);
        dc.DrawText("SOURCE & HISTORY", L.source, hy);
        theme::drawTextRight(dc, "YOUR HOLDING", L.value, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, kResHeadH - 1, card.width - 1, kResHeadH - 1);
    }
    void PaintRow(wxDC& dc, int r, const wxRect& rr, const Cols& L) {
        auto& c = colors();
        const auto& j = s_->jobs[r];
        const tf::QuoteOutcome* o = s_->Outcome(j.securityId);
        tf::QuoteOutcome fetched;
        bool pending = false;
        if (!o)
            for (auto& res : s_->results)
                if (res.job.securityId == j.securityId) {
                    // fetched, saved when the run ends: show what came back
                    fetched.securityId = j.securityId;
                    fetched.symbol = j.ticker;
                    fetched.name = res.name;
                    fetched.error = res.error;
                    fetched.message = res.message;
                    fetched.source = res.source;
                    fetched.date = res.date;
                    fetched.price = res.price;
                    fetched.prevClose = res.prevClose;
                    fetched.timeLabel = res.timeLabel;
                    for (auto& b : res.history)
                        if (b.date <= res.date && res.job.since.valid() && b.date >= res.job.since) ++fetched.added;
                    o = &fetched;
                    pending = true;
                }
        const int top = rr.y + 9, low = rr.y + 30, mid = rr.y + (rr.height - 18) / 2;
        int cy = rr.y + rr.height / 2;
        // symbol + name
        wxString name;
        if (auto sec = tf::security(*ctx_.ledger, j.securityId)) name = theme::u8(sec->name);
        if (name.empty() && o) name = theme::u8(o->name);
        if (name.empty())
            if (auto s = tf::security(*ctx_.ledger, j.securityId)) name = theme::u8(s->name);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        wxString sym = theme::u8(j.ticker);
        dc.DrawText(sym, L.sec, top - 1);
        int symW = dc.GetTextExtent(sym).x;
        if (j.symbol != j.ticker && !j.symbol.empty()) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            dc.DrawText(wxString(L"as ") + theme::u8(j.symbol), L.sec + symW + 8, top + 1);
        }
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        if (!o) {
            bool now = r == static_cast<int>(s_->results.size());
            paintIcon(dc, L.icon, cy, 9, now ? theme::blend(c.accent, c.surface, 0.75) : c.surfaceAlt, 0, c.textMuted);
            dc.SetPen(wxPen(now ? c.accent : c.borderStrong));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawCircle(L.icon, cy, 9);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, name, L.sec, low, L.price - 130 - L.sec);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(now ? c.accent : c.textFaint);
            dc.DrawText(now ? wxString(L"Checking\x2026") : wxString("Waiting"), L.asof, mid);
            return;
        }
        if (!o->ok()) {
            bool skipped = o->error == tf::QuoteError::Cancelled;
            wxColour ic = skipped ? c.textFaint : c.negative;
            paintIcon(dc, L.icon, cy, 9, ic, skipped ? L'\x2013' : L'!', c.accentText);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextEllipsized(dc, name, L.sec, low, 196);
            int x = L.sec + 210;
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(skipped ? c.textMuted : c.negative);
            wxString title = theme::u8(tf::quoteErrorTitle(o->error));
            dc.DrawText(title, x, top - 1);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            bool transport = transportError(o->error);
            wxString hint = skipped || transport ? wxString() : wxString(L"Space: fix in quote settings");
            // a provider that could not be reached says nothing about the security: one line is enough
            wxString msg = transport ? wxString("Its price was not changed. Try again when the connection is back.") : theme::u8(o->message);
            theme::drawTextEllipsized(dc, msg, x, low, L.value - x);
            if (!hint.empty()) {
                dc.SetTextForeground(c.accent);
                theme::drawTextRight(dc, hint, L.value, top + 1);
            }
            return;
        }
        // a price typed by hand for the quote's date stays: the row shows the price the book uses
        const bool kept = !pending && o->latestKept;
        const bool current = !pending && !kept && !o->changed();
        paintIcon(dc, L.icon, cy, 9, kept || current ? c.textMuted : c.positive, L'\x2713', c.accentText);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        theme::drawTextEllipsized(dc, name, L.sec, low, L.price - 130 - L.sec);
        // price, and what it was
        dc.SetFont(theme::font(Font::NumericBold));
        dc.SetTextForeground(c.text);
        theme::drawTextRight(dc, priceText(kept ? o->bookPrice : o->price), L.price, top - 1);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        if (kept)
            theme::drawTextRight(dc, "your price, kept", L.price, low);
        else if (o->prevPrice)
            theme::drawTextRight(dc, "was " + priceText(o->prevPrice) + (o->prevSource.empty() ? wxString(" manual") : wxString()), L.price, low);
        // day change (the market's, from the provider's quote)
        if (o->prevClose) {
            int64_t d = o->price - o->prevClose;
            wxColour col = d < 0 ? c.negative : d > 0 ? c.positive : c.textMuted;
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(col);
            theme::drawTextRight(dc, signedPrice(d), L.change, top - 1);
            dc.SetFont(theme::font(Font::Small));
            if (kept) {
                dc.SetTextForeground(c.textMuted);
                theme::drawTextRight(dc, "online " + priceText(o->price), L.change, low);
            } else {
                theme::drawTextRight(dc, pctText(Ratio(d, o->prevClose)), L.change, low);
            }
        } else {
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, wxString(L"\x2013"), L.change, mid);
        }
        // as of
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        dc.DrawText(theme::date(o->date), L.asof, top - 1);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(o->timeLabel.empty() ? wxString("close") : theme::u8(o->timeLabel), L.asof, low);
        // source and history
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.text);
        dc.DrawText(theme::u8(tf::quoteSourceName(o->source)), L.source, top - 1);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        wxString hist;
        auto more = [&hist](const wxString& t) { hist += (hist.empty() ? wxString() : wxString(L"  \x00B7  ")) + t; };
        if (pending) hist = o->added ? wxString::Format("%d to add", o->added) : wxString("latest only");
        else {
            if (kept) more("online price not used");
            if (o->added > 1) more(wxString::Format("+%d daily prices", o->added));
            else if (o->added == 1) more("+1 price");
            else if (o->updated) more(wxString::Format("%d corrected", o->updated));
            else if (!kept) more("already up to date");
            int otherKept = o->keptManual - (kept ? 1 : 0);
            if (otherKept > 0) more(wxString::Format("%d typed kept", otherKept));
        }
        theme::drawTextEllipsized(dc, hist, L.source, low, L.value - 110 - L.source);
        // your holding
        auto it = s_->shares.find(j.securityId);
        if (pending) {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, wxString(L"saved when all are in"), L.value, mid + 2);
        } else if (it != s_->shares.end() && it->second) {
            // what the book values the holding at now (the holdings screen shows the same)
            tf::Money dv = HoldingChange(*o, it->second);
            dc.SetFont(theme::font(Font::Numeric));
            dc.SetTextForeground(dv.cents < 0 ? c.negative : dv.cents > 0 ? c.positive : c.textMuted);
            theme::drawTextRight(dc, signedMoney(dv), L.value, top - 1);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            theme::drawTextRight(dc, theme::money(tf::valueOf(it->second, o->bookPrice ? o->bookPrice : o->price)) + " value", L.value, low);
        } else {
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textFaint);
            theme::drawTextRight(dc, "not held", L.value, mid + 2);
        }
    }

    const AppContext& ctx_;
    const RunState* s_ = nullptr;
    int sel_ = -1, scroll_ = 0;
};

class UpdateCard : public ModalCard {
public:
    // live: shows the runner's state; otherwise `fixed` (screenshots)
    UpdateCard(wxWindow* parent, AppContext& ctx, const RunState* fixed)
        : ModalCard(parent, "Update prices online", {}, 1040), ctx_(ctx), fixed_(fixed) {
        auto* B = Body();
        band_ = new StatusBand(B, ctx_);
        Content()->Add(band_, 0, wxEXPAND | wxBOTTOM, 14);
        list_ = new ResultsList(B, ctx_);
        Content()->Add(list_, 0, wxEXPAND);
        list_->onActivate = [this](int r) { Activate(r); };
        list_->onSelect = [this](int) { UpdateButtons(); };

        settings_ = new FlatButton(B, L"Quote settings\x2026", ButtonStyle::Ghost);
        settings_->SetAccessibleName("Online quote settings");
        settings_->onClick = [this] { OpenSettings(list_->SecurityAt(list_->Selection())); };
        history_ = new FlatButton(B, L"Price history\x2026", ButtonStyle::Ghost);
        history_->SetAccessibleName("Price history of the selected security");
        history_->onClick = [this] {
            tf::Id sec = list_->SecurityAt(list_->Selection());
            if (sec != tf::kNoId) OpenHistory(sec);
        };
        FooterLeft()->Add(settings_, 0);
        FooterLeft()->Add(history_, 0, wxLEFT, 4);
        stop_ = new FlatButton(B, "Stop", ButtonStyle::Secondary);
        stop_->SetAccessibleName("Stop the update (what finished is kept)");
        stop_->onClick = [] { Runner::Get().Stop(); };
        hide_ = new FlatButton(B, "Hide", ButtonStyle::Primary);
        hide_->SetAccessibleName("Hide; the update keeps going (Esc)");
        hide_->onClick = [this] { Cancel(); };
        retry_ = new FlatButton(B, "Try again", ButtonStyle::Secondary);
        retry_->SetAccessibleName("Try the securities that could not be reached again");
        retry_->onClick = [this] { Retry(); };
        undo_ = new FlatButton(B, "Undo update", ButtonStyle::Secondary);
        undo_->SetAccessibleName("Undo this price update");
        undo_->onClick = [] { Runner::Get().Undo(); };
        done_ = new FlatButton(B, "Done", ButtonStyle::Primary);
        done_->onClick = [this] { Accept(); };
        FooterRight()->Add(stop_, 0);
        FooterRight()->Add(hide_, 0, wxLEFT, 8);
        FooterRight()->Add(retry_, 0, wxRIGHT, 8);
        FooterRight()->Add(undo_, 0);
        FooterRight()->Add(done_, 0, wxLEFT, 8);
        // Enter closes the card once the update is done; Space or a double-click opens a row
        onAccept = [this] {
            if (!State().running) Accept();
        };
        initialFocus = list_;
        if (!fixed_) {
            auto& run = Runner::Get();
            run.card = this;
            run.onChange = [this] { Sync(); };
        }
        Sync(true);
    }
    ~UpdateCard() override {
        if (!fixed_) {
            auto& run = Runner::Get();
            if (run.card == this) run.card = nullptr;
            run.onChange = nullptr;
        }
    }
    ResultsList* List() { return list_; }

private:
    const RunState& State() const { return fixed_ ? *fixed_ : Runner::Get().State(); }
    void Sync(bool first = false) {
        const RunState& s = State();
        int n = static_cast<int>(s.jobs.size());
        wxString when = s.finishedAt && !s.running ? "finished " + whenText(ctx_, s.finishedAt)
                                                   : wxString("free sources, no account or key needed");
        SetHeading("Update prices online", wxString::Format(n == 1 ? "%d security" : "%d securities", n) + wxString(L"  \x00B7  ") +
                                                (s.providers.empty() ? wxString("Yahoo Finance, then Nasdaq") : s.providers) +
                                                wxString(L"  \x00B7  ") + when);
        band_->Set(&s);
        int prevCount = list_->Count();
        list_->Set(&s);
        int h = std::min(list_->FitHeight(), kResHeadH + 9 * kResRowH + 2);
        list_->SetMinSize(wxSize(-1, h));
        UpdateButtons();
        if (!s.running && list_->Selection() < 0 && list_->Count()) {
            // start on the first problem, else the first row
            int pick = 0;
            for (int i = 0; i < list_->Count(); ++i)
                if (list_->FailedAt(i)) { pick = i; break; }
            list_->Select(pick);
        }
        if (first || prevCount != list_->Count()) {
            Body()->Layout();
            if (IsShown()) Refit();
        }
        Body()->Refresh();
    }
    void UpdateButtons() {
        const RunState& s = State();
        bool run = s.running;
        stop_->Show(run);
        hide_->Show(run);
        undo_->Show(!run && (fixed_ ? s.applied && s.Updated() > 0 : Runner::Get().CanUndo()));
        bool anyTransport = false;
        for (auto& o : s.outcomes)
            if (transportError(o.error)) anyTransport = true;
        retry_->Show(!run && anyTransport && !fixed_);
        done_->Show(!run);
        tf::Id sec = list_->SecurityAt(list_->Selection());
        history_->SetEnabledLook(sec != tf::kNoId);
        Body()->Layout();
    }
    void Retry() {
        const RunState& s = State();
        std::vector<tf::QuoteJob> again;
        for (auto& j : s.jobs)
            if (auto* o = s.Outcome(j.securityId); o && transportError(o->error)) again.push_back(j);
        if (again.empty() || fixed_) return;
        Runner::Get().Start(ctx_, std::move(again));
        list_->SetFocus();
    }
    void Activate(int r) {
        tf::Id sec = list_->SecurityAt(r);
        if (sec == tf::kNoId) return;
        if (list_->FailedAt(r)) OpenSettings(sec);
        else OpenHistory(sec);
    }
    void OpenSettings(tf::Id sec) {
        if (fixed_) return;
        QuoteSettings(this, ctx_, sec);
        list_->SetFocus();
    }
    void OpenHistory(tf::Id sec) {
        if (fixed_) return;
        PriceHistory(this, ctx_, sec);
        list_->SetFocus();
    }

    AppContext& ctx_;
    const RunState* fixed_;
    StatusBand* band_;
    ResultsList* list_;
    FlatButton *settings_, *history_, *stop_, *hide_, *retry_, *undo_, *done_;
};

// ---------------------------------------------------------------- price history

enum class PtKind { Online, Manual, Buy, Sell, Reinvest };
struct ChartPt {
    tf::Date date;
    int64_t price = 0;
    PtKind kind = PtKind::Online;
    std::string source;
};

PtKind kindOf(const tf::PricePoint& p) {
    if (p.manual) return p.typed() ? PtKind::Manual : PtKind::Online;
    switch (static_cast<tf::InvAction>(p.action)) {
        case tf::InvAction::Sell: return PtKind::Sell;
        case tf::InvAction::Reinvest: return PtKind::Reinvest;
        default: return PtKind::Buy;
    }
}

// Nice axis steps: 1, 2, 2.5, 5 x 10^n.
double niceStep(double range, int ticks) {
    if (range <= 0) return 1;
    double raw = range / std::max(1, ticks);
    double mag = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (raw <= m * mag) return m * mag;
    return 10 * mag;
}

class PriceChart : public wxWindow {
public:
    PriceChart(wxWindow* parent, const AppContext& ctx) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        if (!ctx_.screenshotMode) {
            Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { hoverX_ = e.GetX(); Refresh(); });
            Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hoverX_ = -1; Refresh(); });
        }
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return spoken_; };
        acc->role = [](int) { return wxROLE_SYSTEM_CHART; };
        SetAccessible(acc);
    }
    bool AcceptsFocus() const override { return false; }
    void Set(std::vector<ChartPt> pts, tf::Date from, tf::Date to, wxString title) {
        pts_ = std::move(pts);
        from_ = from;
        to_ = to;
        title_ = std::move(title);
        spoken_ = title_;
        if (!pts_.empty()) {
            auto [lo, hi] = std::minmax_element(pts_.begin(), pts_.end(), [](auto& a, auto& b) { return a.price < b.price; });
            spoken_ += wxString::Format(": %zu prices from ", pts_.size()) + theme::date(pts_.front().date) + " (" + priceText(pts_.front().price) +
                       ") to " + theme::date(pts_.back().date) + " (" + priceText(pts_.back().price) + "), low " + priceText(lo->price) +
                       ", high " + priceText(hi->price);
        }
        Refresh();
    }

private:
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect card = GetClientRect();
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        // legend
        dc.SetFont(theme::font(Font::Small));
        int lx = card.width - 16;
        struct Leg {
            wxString text;
            PtKind kind;
        };
        std::vector<Leg> legs = {{"Sell", PtKind::Sell}, {"Buy / reinvest", PtKind::Buy}, {"Typed by hand", PtKind::Manual}, {"Daily close", PtKind::Online}};
        for (auto& l : legs) {
            auto w = dc.GetTextExtent(l.text).x;
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(l.text, lx - w, 12);
            lx -= w + 16;
            Marker(dc, lx, 12 + dc.GetTextExtent("A").y / 2, l.kind, true);
            lx -= 22;
        }
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        dc.DrawText(title_, 18, 10);
        wxRect plot(70, 42, card.width - 70 - 64, card.height - 42 - 34);
        std::vector<ChartPt> line;
        for (auto& p : pts_)
            if (p.date >= from_ && p.date <= to_) line.push_back(p);
        if (line.empty()) {
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            wxString s = "No prices in this range yet. Update online (F9) or type one below.";
            auto sz = dc.GetTextExtent(s);
            dc.DrawText(s, plot.x + (plot.width - sz.x) / 2, plot.y + plot.height / 2 - sz.y / 2);
            return;
        }
        int64_t lo = line[0].price, hi = lo;
        for (auto& p : line) {
            lo = std::min(lo, p.price);
            hi = std::max(hi, p.price);
        }
        // y axis fits the data (never forced to zero, so small moves stay visible)
        double flo = lo / 10000.0, fhi = hi / 10000.0;
        double pad = std::max((fhi - flo) * 0.08, fhi * 0.01);
        double step = niceStep(fhi - flo + 2 * pad, 5);
        double y0 = std::floor((flo - pad) / step) * step, y1 = std::ceil((fhi + pad) / step) * step;
        if (y1 <= y0) y1 = y0 + step;
        int d0 = from_.toDays(), d1 = std::max(to_.toDays(), d0 + 1);
        auto px = [&](tf::Date d) { return plot.x + static_cast<double>(d.toDays() - d0) * plot.width / (d1 - d0); };
        auto py = [&](int64_t p) { return plot.y + plot.height - (p / 10000.0 - y0) * plot.height / (y1 - y0); };
        // grid and y labels
        dc.SetFont(theme::font(Font::Small));
        for (double v = y0; v <= y1 + step / 2; v += step) {
            int y = static_cast<int>(std::lround(plot.y + plot.height - (v - y0) * plot.height / (y1 - y0)));
            dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.35), 1, v == y0 ? wxPENSTYLE_SOLID : wxPENSTYLE_SHORT_DASH));
            dc.DrawLine(plot.x, y, plot.GetRight(), y);
            dc.SetTextForeground(c.textMuted);
            wxString lab = step < 1 ? wxString::Format("%.2f", v) : wxString::Format("%.0f", v);
            theme::drawTextRight(dc, lab, plot.x - 10, y - dc.GetTextExtent(lab).y / 2);
        }
        // x labels: months (or days for a short range)
        int spanDays = d1 - d0;
        tf::Date m = from_.firstOfMonth();
        if (m < from_) m = m.addMonths(1);
        int every = spanDays > 400 ? 3 : spanDays > 200 ? 2 : 1;
        int idx = 0;
        if (spanDays <= 45) {
            for (tf::Date d = from_; d <= to_; d = d.addDays(7)) {
                int x = static_cast<int>(px(d));
                wxString lab = wxString::Format("%d/%d", d.month(), d.day());
                auto w = dc.GetTextExtent(lab).x;
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(lab, x - w / 2, plot.GetBottom() + 8);
            }
        } else {
            for (; m <= to_; m = m.addMonths(1), ++idx) {
                if (idx % every) continue;
                int x = static_cast<int>(px(m));
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.55)));
                dc.DrawLine(x, plot.GetBottom(), x, plot.GetBottom() + 4);
                wxString lab = theme::u8(tf::monthKeyLabel(m.monthKey()));
                if (m.month() != 1 && spanDays < 500) lab = lab.BeforeFirst(' ');
                auto w = dc.GetTextExtent(lab).x;
                if (x - w / 2 < plot.x - 20 || x + w / 2 > plot.GetRight() + 40) continue;
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(lab, x - w / 2, plot.GetBottom() + 8);
            }
        }
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        // the line: daily closes and every price (trades on days without a stored price)
        std::vector<ChartPt> path;
        for (auto& p : line) {
            if ((p.kind == PtKind::Buy || p.kind == PtKind::Sell || p.kind == PtKind::Reinvest)) {
                bool stored = false;
                for (auto& q : line)
                    if (q.date == p.date && (q.kind == PtKind::Online || q.kind == PtKind::Manual)) stored = true;
                if (stored) continue;
            }
            if (!path.empty() && path.back().date == p.date) continue;
            path.push_back(p);
        }
        wxGraphicsPath area = gc->CreatePath(), stroke = gc->CreatePath();
        area.MoveToPoint(px(path.front().date), plot.GetBottom());
        for (size_t i = 0; i < path.size(); ++i) {
            double x = px(path[i].date), y = py(path[i].price);
            area.AddLineToPoint(x, y);
            if (i == 0) stroke.MoveToPoint(x, y);
            else stroke.AddLineToPoint(x, y);
        }
        area.AddLineToPoint(px(path.back().date), plot.GetBottom());
        area.CloseSubpath();
        bool up = path.back().price >= path.front().price;
        wxColour lc = up ? c.accent : c.negative;
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(gc->CreateLinearGradientBrush(0, plot.y, 0, plot.GetBottom(), wxColour(lc.Red(), lc.Green(), lc.Blue(), 52),
                                                    wxColour(lc.Red(), lc.Green(), lc.Blue(), 4)));
        gc->FillPath(area);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(lc).Width(1.8)));
        gc->StrokePath(stroke);
        // start price reference line
        {
            double y = py(path.front().price);
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(theme::blend(lc, c.surface, 0.55)).Width(1).Style(wxPENSTYLE_SHORT_DASH)));
            gc->StrokeLine(plot.x, y, plot.GetRight(), y);
        }
        gc.reset();
        // markers: prices typed by hand and trades
        for (auto& p : line)
            if (p.kind != PtKind::Online) Marker(dc, static_cast<int>(px(p.date)), static_cast<int>(py(p.price)), p.kind, false);
        // the latest price as a bubble at the right edge
        {
            auto& last = path.back();
            int x = static_cast<int>(px(last.date)), y = static_cast<int>(py(last.price));
            std::unique_ptr<wxGraphicsContext> g2(wxGraphicsContext::CreateFromUnknownDC(dc));
            if (g2) {
                g2->SetAntialiasMode(wxANTIALIAS_DEFAULT);
                g2->SetPen(g2->CreatePen(wxGraphicsPenInfo(c.surface).Width(2)));
                g2->SetBrush(wxBrush(lc));
                g2->DrawEllipse(x - 4.5, y - 4.5, 9, 9);
            }
            dc.SetFont(theme::font(Font::SmallBold));
            wxString t = priceText(last.price);
            auto sz = dc.GetTextExtent(t);
            wxRect bub(plot.GetRight() + 8, y - sz.y / 2 - 3, sz.x + 12, sz.y + 6);
            theme::fillRoundRect(dc, bub, 4, lc);
            dc.SetTextForeground(c.accentText);
            dc.DrawText(t, bub.x + 6, bub.y + 3);
        }
        // hover read-out
        if (hoverX_ >= plot.x && hoverX_ <= plot.GetRight()) {
            const ChartPt* best = nullptr;
            double bd = 1e9;
            for (auto& p : path) {
                double d = std::fabs(px(p.date) - hoverX_);
                if (d < bd) { bd = d; best = &p; }
            }
            if (best) {
                int x = static_cast<int>(px(best->date)), y = static_cast<int>(py(best->price));
                dc.SetPen(wxPen(c.borderStrong, 1, wxPENSTYLE_SHORT_DASH));
                dc.DrawLine(x, plot.y, x, plot.GetBottom());
                dc.SetFont(theme::font(Font::Small));
                wxString t = theme::date(best->date) + "   " + priceText(best->price) + "   " + sourceName(best->source);
                auto sz = dc.GetTextExtent(t);
                int bx = std::min(x + 10, plot.GetRight() - sz.x - 12);
                wxRect tip(bx, std::max(plot.y, y - sz.y - 18), sz.x + 12, sz.y + 8);
                theme::fillRoundRect(dc, tip, 4, c.text);
                dc.SetTextForeground(c.surface);
                dc.DrawText(t, tip.x + 6, tip.y + 4);
            }
        }
    }
    void Marker(wxDC& dc, int x, int y, PtKind k, bool legend) {
        auto& c = colors();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        switch (k) {
            case PtKind::Online:
                if (legend) {
                    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.accent).Width(2)));
                    gc->StrokeLine(x - 7, y, x + 7, y);
                }
                break;
            case PtKind::Manual:
                gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.warning).Width(2)));
                gc->SetBrush(wxBrush(c.surface));
                gc->DrawEllipse(x - 4.5, y - 4.5, 9, 9);
                break;
            case PtKind::Buy:
            case PtKind::Reinvest:
            case PtKind::Sell: {
                bool sell = k == PtKind::Sell;
                wxColour col = sell ? c.negative : c.positive;
                gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c.surface).Width(1.5)));
                gc->SetBrush(wxBrush(col));
                wxGraphicsPath p = gc->CreatePath();
                if (sell) {
                    p.MoveToPoint(x - 5.5, y - 4);
                    p.AddLineToPoint(x + 5.5, y - 4);
                    p.AddLineToPoint(x, y + 5);
                } else {
                    p.MoveToPoint(x - 5.5, y + 4);
                    p.AddLineToPoint(x + 5.5, y + 4);
                    p.AddLineToPoint(x, y - 5);
                }
                p.CloseSubpath();
                gc->FillPath(p);
                gc->StrokePath(p);
                break;
            }
        }
    }

    const AppContext& ctx_;
    std::vector<ChartPt> pts_;
    tf::Date from_, to_;
    wxString title_, spoken_;
    int hoverX_ = -1;
};

// Range tabs (1M 3M 6M YTD 1Y All): keyboard focusable, Left/Right change.
class RangeTabs : public wxWindow {
public:
    RangeTabs(wxWindow* parent, std::vector<wxString> items, int sel)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS), items_(std::move(items)), sel_(sel) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetName("Chart range");
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int x = 2;
            for (size_t i = 0; i < items_.size(); ++i) {
                if (e.GetX() >= x && e.GetX() < x + kW) { Change(static_cast<int>(i)); break; }
                x += kW;
            }
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            if (k == WXK_LEFT) Change(std::max(0, sel_ - 1));
            else if (k == WXK_RIGHT) Change(std::min(static_cast<int>(items_.size()) - 1, sel_ + 1));
            else if (k == WXK_HOME) Change(0);
            else if (k == WXK_END) Change(static_cast<int>(items_.size()) - 1);
            else if (k == WXK_TAB) HandleAsNavigationKey(e);
            else e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) { return id == 0 ? wxString("Chart range") : RangeName(id - 1); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_PAGETABLIST : wxROLE_SYSTEM_PAGETAB; };
        acc->state = [this](int id) { return id > 0 && id - 1 == sel_ ? static_cast<long>(wxACC_STATE_SYSTEM_SELECTED) : 0L; };
        acc->rect = [this](int id) { return wxRect(2 + (id - 1) * kW, 2, kW, GetClientSize().y - 4); };
        acc->action = [this](int id) { if (id > 0) Change(id - 1); };
        acc->actionName = [](int) { return wxString("Select"); };
        acc->focusedChild = [this] { return sel_ + 1; };
        SetAccessible(acc);
        SetMinSize(wxSize(4 + kW * static_cast<int>(items_.size()), 32));
    }
    std::function<void(int)> onChange;
    int Selection() const { return sel_; }
    static wxString RangeName(int i) {
        static const wchar_t* n[] = {L"1 month", L"3 months", L"6 months", L"Year to date", L"1 year", L"All"};
        return i >= 0 && i < 6 ? wxString(n[i]) : wxString();
    }

private:
    static constexpr int kW = 50;
    void Change(int i) {
        if (i == sel_) return;
        sel_ = i;
        Refresh();
        if (onChange) onChange(i);
    }
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect r = GetClientRect();
        theme::fillRoundRect(dc, r, theme::kRadius + 1, c.surfaceAlt, HasFocus() && theme::focusRings() ? c.accent : c.border);
        dc.SetFont(theme::font(Font::BodyBold));
        int x = 2;
        for (size_t i = 0; i < items_.size(); ++i) {
            wxRect seg(x, 2, kW, r.height - 4);
            bool sel = static_cast<int>(i) == sel_;
            if (sel) theme::fillRoundRect(dc, seg, theme::kRadius, c.surface, c.border);
            dc.SetTextForeground(sel ? c.text : c.textMuted);
            auto sz = dc.GetTextExtent(items_[i]);
            dc.DrawText(items_[i], seg.x + (seg.width - sz.x) / 2, seg.y + (seg.height - sz.y) / 2);
            x += kW;
        }
    }
    std::vector<wxString> items_;
    int sel_;
};

struct PriceRow {
    tf::Date date;
    int64_t price = 0;
    PtKind kind = PtKind::Online;
    std::string source;
    tf::Id txn = tf::kNoId;
    int64_t change = 0;  // vs the previous (older) row
    int64_t prev = 0;
};

// Every price of the security, newest first: date, price, change, source.
class PriceList : public wxWindow {
public:
    PriceList(wxWindow* parent, const AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetName("Prices");
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Clamp(); Refresh(); e.Skip(); });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { if (sel_ < 0 && !rows_.empty()) Select(0); Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int r = RowAt(e.GetY());
            if (r >= 0) Select(r);
        });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            scroll_ -= e.GetWheelRotation() / std::max(1, e.GetWheelDelta()) * kRowH * 3;
            Clamp();
            Refresh();
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            int page = std::max(1, (GetClientSize().y - kHeadH) / kRowH - 1);
            int n = static_cast<int>(rows_.size());
            switch (e.GetKeyCode()) {
                case WXK_DOWN: Select(std::min(n - 1, sel_ + 1)); return;
                case WXK_UP: Select(std::max(0, sel_ - 1)); return;
                case WXK_PAGEDOWN: Select(std::min(n - 1, sel_ + page)); return;
                case WXK_PAGEUP: Select(std::max(0, sel_ - page)); return;
                case WXK_HOME: Select(0); return;
                case WXK_END: Select(n - 1); return;
                case WXK_DELETE:
                case WXK_NUMPAD_DELETE:
                    if (onDelete) onDelete();
                    return;
                case WXK_INSERT:
                    if (onInsert) onInsert();
                    return;
                case WXK_TAB: HandleAsNavigationKey(e); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(rows_.size()); };
        acc->name = [this](int id) { return id == 0 ? wxString("Prices") : Spoken(id - 1); };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            if (id == 0) return 0L;
            long st = wxACC_STATE_SYSTEM_SELECTABLE | wxACC_STATE_SYSTEM_FOCUSABLE;
            if (id - 1 == sel_) st |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            return st;
        };
        acc->rect = [this](int id) { return wxRect(0, kHeadH + (id - 1) * kRowH - scroll_, GetClientSize().x, kRowH); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->description = [](int id) {
            return id == 0 ? wxString("Newest first. Up and Down choose a price to change; Delete removes it; Insert adds one.") : wxString();
        };
        SetAccessible(acc);
    }
    std::function<void(int)> onSelect;
    std::function<void()> onDelete, onInsert;
    void Set(std::vector<PriceRow> rows) {
        rows_ = std::move(rows);
        if (sel_ >= static_cast<int>(rows_.size())) sel_ = static_cast<int>(rows_.size()) - 1;
        Clamp();
        Refresh();
    }
    const PriceRow* Row(int r) const { return r >= 0 && r < static_cast<int>(rows_.size()) ? &rows_[r] : nullptr; }
    int Selection() const { return sel_; }
    int RowOf(tf::Date d) const {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].date == d && (rows_[i].kind == PtKind::Online || rows_[i].kind == PtKind::Manual)) return static_cast<int>(i);
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].date <= d) return static_cast<int>(i);
        return rows_.empty() ? -1 : 0;
    }
    void Select(int r) {
        if (r < 0 || r >= static_cast<int>(rows_.size())) return;
        sel_ = r;
        int y = r * kRowH, h = GetClientSize().y - kHeadH - 2;
        if (y < scroll_) scroll_ = y;
        else if (y + kRowH > scroll_ + h) scroll_ = y + kRowH - h;
        Clamp();
        Refresh();
        if (onSelect) onSelect(r);
    }
    wxString Spoken(int r) const {
        const auto& p = rows_[r];
        wxString s = theme::date(p.date) + ", " + priceText(p.price);
        if (p.prev) s += ", " + signedPrice(p.change);
        return s + ", " + KindText(p);
    }
    static wxString KindText(const PriceRow& p) {
        switch (p.kind) {
            case PtKind::Online: return sourceName(p.source);
            case PtKind::Manual: return "Manual";
            case PtKind::Buy: return "Buy price";
            case PtKind::Sell: return "Sell price";
            case PtKind::Reinvest: return "Reinvest price";
        }
        return {};
    }

private:
    static constexpr int kRowH = 30, kHeadH = 32;
    int RowAt(int y) const {
        if (y < kHeadH) return -1;
        int r = (y - kHeadH + scroll_) / kRowH;
        return r >= 0 && r < static_cast<int>(rows_.size()) ? r : -1;
    }
    void Clamp() {
        int maxS = std::max(0, kHeadH + static_cast<int>(rows_.size()) * kRowH + 2 - GetClientSize().y);
        scroll_ = std::clamp(scroll_, 0, maxS);
    }
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        wxRect card = GetClientRect();
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        int w = card.width;
        int xDate = 18, xPrice = 210, xChange = 330, xPct = 410, xSrc = 440;
        dc.SetClippingRegion(wxRect(1, kHeadH, w - 2, card.height - kHeadH - 1));
        for (int r = 0; r < static_cast<int>(rows_.size()); ++r) {
            int y = kHeadH + r * kRowH - scroll_;
            if (y + kRowH < kHeadH || y > card.height) continue;
            const auto& p = rows_[r];
            wxRect rr(1, y, w - 2, kRowH);
            if (r == sel_) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c.rowSelected));
                dc.DrawRectangle(rr);
                if (HasFocus() && theme::focusRings()) {
                    dc.SetBrush(wxBrush(c.accent));
                    dc.DrawRectangle(rr.x, rr.y, 3, rr.height);
                }
            }
            if (r > 0) {
                dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.4)));
                dc.DrawLine(16, y, w - 1, y);
            }
            dc.SetFont(theme::font(Font::Body));
            int ty = y + (kRowH - dc.GetTextExtent("Ag").y) / 2;
            dc.SetTextForeground(c.text);
            dc.DrawText(theme::date(p.date), xDate, ty);
            dc.SetFont(theme::font(Font::Numeric));
            theme::drawTextRight(dc, priceText(p.price), xPrice, ty);
            if (p.prev) {
                wxColour col = p.change < 0 ? c.negative : p.change > 0 ? c.positive : c.textMuted;
                dc.SetTextForeground(col);
                theme::drawTextRight(dc, signedPrice(p.change), xChange, ty);
                dc.SetFont(theme::font(Font::Small));
                theme::drawTextRight(dc, pctText(static_cast<double>(p.change) / static_cast<double>(p.prev)), xPct, ty + 1);
            }
            // source chip
            wxString k = KindText(p);
            wxColour chipC = p.kind == PtKind::Manual ? c.warning : p.kind == PtKind::Online ? c.accent : p.kind == PtKind::Sell ? c.negative : c.positive;
            dc.SetFont(theme::font(Font::SmallBold));
            auto ks = dc.GetTextExtent(k);
            wxRect chip(xSrc + 20, y + (kRowH - ks.y - 6) / 2, ks.x + 16, ks.y + 6);
            theme::fillRoundRect(dc, chip, chip.height / 2, theme::blend(chipC, c.surface, 0.87));
            dc.SetTextForeground(theme::blend(chipC, c.text, 0.3));
            dc.DrawText(k, chip.x + 8, chip.y + 3);
        }
        dc.DestroyClippingRegion();
        dc.SetFont(theme::font(Font::SmallBold));
        dc.SetTextForeground(c.textMuted);
        int hy = (kHeadH - dc.GetTextExtent("A").y) / 2 + 1;
        dc.DrawText("DATE", xDate, hy);
        theme::drawTextRight(dc, "PRICE", xPrice, hy);
        theme::drawTextRight(dc, "CHANGE", xChange, hy);
        dc.DrawText("SOURCE", xSrc + 20, hy);
        dc.SetPen(wxPen(c.border));
        dc.DrawLine(1, kHeadH - 1, w - 1, kHeadH - 1);
        int total = kHeadH + static_cast<int>(rows_.size()) * kRowH;
        if (total > card.height) {
            int track = card.height - kHeadH - 8;
            int thumb = std::max(24, track * (card.height - kHeadH) / (total - kHeadH));
            int maxScroll = total - card.height + 2;
            int ty = kHeadH + 4 + (track - thumb) * scroll_ / std::max(1, maxScroll);
            theme::fillRoundRect(dc, wxRect(w - 7, ty, 4, thumb), 2, c.borderStrong);
        }
    }
    const AppContext& ctx_;
    std::vector<PriceRow> rows_;
    int sel_ = -1, scroll_ = 0;
};

// The figures above the chart: latest, day change, range change, 52-week range, average cost.
class StatsStrip : public wxWindow {
public:
    explicit StatsStrip(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 62)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, 62));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) {
            wxString s;
            for (auto& st : stats_) s += st.label + " " + st.value + " " + st.caption + ". ";
            return s;
        };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    bool AcceptsFocus() const override { return false; }
    struct Stat {
        wxString label, value, caption;
        wxColour valueColour, captionColour;
    };
    void Set(std::vector<Stat> s) {
        stats_ = std::move(s);
        Refresh();
    }

private:
    void Paint() {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        int x = 0;
        for (size_t i = 0; i < stats_.size(); ++i) {
            auto& s = stats_[i];
            dc.SetFont(theme::font(Font::Small));
            int w = std::max(dc.GetTextExtent(s.label).x, dc.GetTextExtent(s.caption).x);
            dc.SetFont(i == 0 ? theme::fontOf(17, wxFONTWEIGHT_SEMIBOLD) : theme::fontAt(Font::NumericBold, 13));
            w = std::max(w, dc.GetTextExtent(s.value).x);
            if (i > 0) {
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(x - 20, 4, x - 20, 58);
            }
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText(s.label, x, 0);
            dc.SetFont(i == 0 ? theme::fontOf(17, wxFONTWEIGHT_SEMIBOLD) : theme::fontAt(Font::NumericBold, 13));
            dc.SetTextForeground(s.valueColour.IsOk() ? s.valueColour : c.text);
            dc.DrawText(s.value, x, i == 0 ? 15 : 19);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(s.captionColour.IsOk() ? s.captionColour : c.textMuted);
            dc.DrawText(s.caption, x, 44);
            x += w + 40;
        }
    }
    std::vector<Stat> stats_;
};

class PriceHistoryCard : public ModalCard {
public:
    PriceHistoryCard(wxWindow* parent, AppContext& ctx, tf::Id sec, tf::Id account)
        : ModalCard(parent, "Price history", {}, 1180), ctx_(ctx), sec_(sec), account_(account) {
        auto& c = colors();
        auto* B = Body();
        stats_ = new StatsStrip(B);
        Content()->Add(stats_, 0, wxEXPAND | wxBOTTOM, 14);
        auto* bar = new wxBoxSizer(wxHORIZONTAL);
        range_ = new RangeTabs(B, {"1M", "3M", "6M", "YTD", "1Y", "All"}, 4);
        range_->onChange = [this](int) { FillChart(); };
        bar->Add(range_, 0, wxALIGN_CENTER_VERTICAL);
        rangeNote_ = new wxStaticText(B, wxID_ANY, wxEmptyString);
        rangeNote_->SetFont(theme::font(Font::Small));
        rangeNote_->SetForegroundColour(c.textMuted);
        bar->Add(rangeNote_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 14);
        auto* fill = new FlatButton(B, "Fill a year of history", ButtonStyle::Ghost);
        fill->SetAccessibleName("Download a year of daily prices for this security");
        fill->onClick = [this] { Fetch(true); };
        auto* upd = new FlatButton(B, wxString(L"\x21BB  Update online"), ButtonStyle::Secondary);
        upd->SetAccessibleName("Update this security's price online");
        upd->onClick = [this] { Fetch(false); };
        bar->Add(fill, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        bar->Add(upd, 0, wxALIGN_CENTER_VERTICAL);
        Content()->Add(bar, 0, wxEXPAND | wxBOTTOM, 10);
        chart_ = new PriceChart(B, ctx_);
        chart_->SetMinSize(wxSize(-1, 286));
        Content()->Add(chart_, 0, wxEXPAND | wxBOTTOM, 14);

        auto* low = new wxBoxSizer(wxHORIZONTAL);
        list_ = new PriceList(B, ctx_);
        list_->SetMinSize(wxSize(640, 216));
        low->Add(list_, 0);
        auto* side = new wxBoxSizer(wxVERTICAL);
        auto* h = B->AddNote("ADD OR CHANGE A PRICE", c.textMuted);
        h->SetFont(theme::font(Font::SmallBold));
        side->Add(h, 0, wxBOTTOM, 6);
        auto* grid = new wxFlexGridSizer(2, 4, 10);
        grid->Add(B->AddLabel("&Date"), 0, wxALIGN_CENTER_VERTICAL);
        date_ = B->AddText(theme::date(todayOf(ctx_)), 0, "mm/dd/yyyy");
        date_->SetName("Price date");
        date_->SetMinSize(wxSize(130, -1));
        grid->Add(date_, 0, wxALL, FormPanel::kFieldPad);
        grid->Add(B->AddLabel("P&rice"), 0, wxALIGN_CENTER_VERTICAL);
        price_ = B->AddText({}, wxTE_RIGHT, "0.00");
        price_->SetName("Price");
        price_->SetMinSize(wxSize(130, -1));
        grid->Add(price_, 0, wxALL, FormPanel::kFieldPad);
        side->Add(grid, 0);
        auto* btns = new wxBoxSizer(wxHORIZONTAL);
        save_ = new FlatButton(B, "Save price", ButtonStyle::Primary);
        save_->onClick = [this] { SavePrice(); };
        del_ = new FlatButton(B, "Delete", ButtonStyle::Danger);
        del_->SetAccessibleName("Delete the selected price (Delete)");
        del_->onClick = [this] { DeletePrice(); };
        btns->Add(save_, 0);
        btns->Add(del_, 0, wxLEFT, 8);
        side->Add(btns, 0, wxTOP, 8);
        note_ = new wxStaticText(B, wxID_ANY, wxEmptyString);
        note_->SetFont(theme::font(Font::Small));
        note_->SetForegroundColour(c.textMuted);
        side->Add(note_, 0, wxTOP | wxEXPAND, 12);
        err_ = B->AddNote({}, c.negative);
        side->Add(err_, 0, wxTOP | wxEXPAND, 6);
        low->Add(side, 1, wxLEFT | wxEXPAND, 26);
        Content()->Add(low, 0, wxEXPAND);
        DateField::Attach(date_, ctx_);

        auto* settings = new FlatButton(B, L"Quote settings\x2026", ButtonStyle::Ghost);
        settings->onClick = [this] {
            QuoteSettings(this, ctx_, sec_);
            Load();
        };
        auto* edit = new FlatButton(B, L"Edit security\x2026", ButtonStyle::Ghost);
        edit->SetAccessibleName("Edit the security's symbol, name and type");
        edit->onClick = [this] {
            invui::EditSecurity(this, ctx_, account_, sec_);
            Load();
        };
        FooterLeft()->Add(settings, 0);
        FooterLeft()->Add(edit, 0, wxLEFT, 4);
        auto* close = new FlatButton(B, "Close", ButtonStyle::Primary);
        close->onClick = [this] { Accept(); };
        FooterRight()->Add(close, 0);

        list_->onSelect = [this](int r) { Pick(r); };
        list_->onDelete = [this] { DeletePrice(); };
        list_->onInsert = [this] {
            date_->SetValue(theme::date(todayOf(ctx_)));
            price_->Clear();
            date_->SetFocus();
            date_->SelectAll();
        };
        onAccept = [this] {
            wxWindow* f = FindFocus();
            if (f == date_ || f == price_) SavePrice();
            else Accept();
        };
        initialFocus = list_;
        Load();
    }
    PriceList* List() { return list_; }
    void SetFields(const wxString& d, const wxString& p) {
        date_->SetValue(d);
        price_->SetValue(p);
    }

private:
    void Load() {
        auto& L = *ctx_.ledger;
        auto s = tf::security(L, sec_);
        if (!s) return;
        auto hist = tf::priceHistory(L, sec_);  // newest first
        tf::Date today = todayOf(ctx_);
        // chart points and list rows
        pts_.clear();
        std::vector<PriceRow> rows;
        for (auto& p : hist) {
            pts_.push_back({p.date, p.price, kindOf(p), p.source});
            PriceRow r;
            r.date = p.date;
            r.price = p.price;
            r.kind = kindOf(p);
            r.source = p.source;
            r.txn = p.txnId;
            rows.push_back(r);
        }
        std::reverse(pts_.begin(), pts_.end());
        for (size_t i = 0; i + 1 < rows.size(); ++i) {
            // change against the previous trading day's price (the next older row on another date)
            for (size_t k = i + 1; k < rows.size(); ++k)
                if (rows[k].date < rows[i].date) {
                    rows[i].prev = rows[k].price;
                    rows[i].change = rows[i].price - rows[k].price;
                    break;
                }
        }
        int sel = list_->Selection();
        list_->Set(rows);
        int online = 0, typed = 0, trades = 0;
        for (auto& p : hist) (p.online() ? online : p.typed() ? typed : trades)++;
        // heading
        auto q = tf::quoteSettings(L, sec_);
        auto prefs = tf::quotePrefs(L);
        int64_t qty = 0;
        tf::Money cost;
        for (auto& a : L.accounts())
            if (tf::isInvestmentAccount(a) && (account_ == tf::kNoId || a.id == account_))
                for (auto& h : tf::portfolio(L, a.id).holdings)
                    if (h.security.id == sec_) {
                        qty += h.qty;
                        cost += h.cost;
                    }
        wxString sub = theme::u8(tf::securityTypeName(s->type));
        auto latest = tf::latestPrice(L, sec_);
        if (qty) sub += wxString(L"  \x00B7  ") + theme::u8(tf::formatQty(qty)) + " shares" +
                        (latest ? wxString(" worth ") + theme::money(tf::valueOf(qty, latest->price)) : wxString());
        if (q.enabled) {
            wxString via = q.source == tf::QuoteSource::Auto ? providersText(prefs) : "only " + theme::u8(tf::quoteSourceName(q.source));
            sub += wxString(L"  \x00B7  online quotes on (") + via + ")";
            if (!q.symbol.empty() && q.symbol != s->symbol) sub += " as " + theme::u8(q.symbol);
        } else {
            sub += wxString(L"  \x00B7  online quotes off: prices are typed by hand");
        }
        SetHeading(theme::u8(s->symbol) + wxString(L"  \x00B7  ") + theme::u8(s->name), sub);
        // stats
        std::vector<StatsStrip::Stat> st;
        auto& c = colors();
        if (latest) {
            wxString cap = theme::date(latest->date);
            if (latest->online()) {
                if (auto qs = tf::quoteStatus(L, sec_); qs && qs->ok && qs->date == latest->date && !qs->timeLabel.empty())
                    cap += " " + theme::u8(qs->timeLabel);
                cap += wxString(L"  \x00B7  ") + sourceName(latest->source);
            } else {
                cap += latest->typed() ? wxString(L"  \x00B7  typed by hand") : wxString(L"  \x00B7  trade price");
            }
            st.push_back({"Latest price", priceText(latest->price), cap, wxNullColour, wxNullColour});
            // day change: against the previous date's price
            int64_t prev = 0;
            for (auto& r : rows)
                if (r.date < latest->date) { prev = r.price; break; }
            if (prev) {
                int64_t d = latest->price - prev;
                wxColour col = d < 0 ? c.negative : d > 0 ? c.positive : c.text;
                st.push_back({"Change since previous price", signedPrice(d), pctText(static_cast<double>(d) / prev), col, col});
            }
            // a year back
            tf::Date yearAgo = latest->date.addDays(-365);
            int64_t base = 0;
            tf::Date baseDate;
            for (auto& p : pts_)
                if (p.date >= yearAgo) { base = p.price; baseDate = p.date; break; }
            if (base && baseDate < latest->date) {
                int64_t d = latest->price - base;
                wxColour col = d < 0 ? c.negative : d > 0 ? c.positive : c.text;
                st.push_back({"Change over 1 year", signedPrice(d), pctText(static_cast<double>(d) / base) + "  since " + theme::date(baseDate), col, col});
            }
            int64_t lo = 0, hi = 0;
            tf::Date loD, hiD;
            for (auto& p : pts_)
                if (p.date >= yearAgo) {
                    if (!lo || p.price < lo) { lo = p.price; loD = p.date; }
                    if (p.price > hi) { hi = p.price; hiD = p.date; }
                }
            if (lo && hi)
                st.push_back({"52-week range", priceText(lo) + wxString(L" \x2013 ") + priceText(hi),
                              "low " + theme::date(loD) + ", high " + theme::date(hiD), wxNullColour, wxNullColour});
            if (qty && !cost.isZero()) {
                int64_t avg = tf::priceOf(cost, qty);
                tf::Money gain = tf::valueOf(qty, latest->price) - cost;
                wxColour col = gain.cents < 0 ? c.negative : gain.cents > 0 ? c.positive : c.textMuted;
                st.push_back({"Your average cost", priceText(tf::mulDivRound(avg, 1, 100) * 100), signedMoney(gain) + " unrealized", wxNullColour, col});
            }
        } else {
            st.push_back({"Latest price", wxString(L"\x2013"), "no price yet", wxNullColour, wxNullColour});
        }
        stats_->Set(st);
        note_->SetLabel(wxString::Format("%d prices: %d online, %d typed by hand, %d from trades.", static_cast<int>(hist.size()), online, typed, trades) +
                        "\nPrices you type are never replaced by online updates.");
        note_->Wrap(380);
        FillChart();
        if (sel < 0 && !rows.empty()) sel = 0;
        if (sel >= 0) list_->Select(std::min(sel, static_cast<int>(rows.size()) - 1));
        (void)today;
        Body()->Layout();
    }
    void FillChart() {
        tf::Date to = pts_.empty() ? todayOf(ctx_) : std::max(pts_.back().date, todayOf(ctx_));
        tf::Date from;
        switch (range_->Selection()) {
            case 0: from = to.addMonths(-1); break;
            case 1: from = to.addMonths(-3); break;
            case 2: from = to.addMonths(-6); break;
            case 3: from = tf::Date::fromYMD(to.year(), 1, 1); break;
            case 4: from = to.addMonths(-12); break;
            default: from = pts_.empty() ? to.addMonths(-12) : pts_.front().date; break;
        }
        if (!pts_.empty() && range_->Selection() == 5) to = pts_.back().date;
        int n = 0;
        tf::Date first, last;
        int64_t a = 0, b = 0;
        for (auto& p : pts_)
            if (p.date >= from && p.date <= to) {
                if (!n) { first = p.date; a = p.price; }
                last = p.date;
                b = p.price;
                ++n;
            }
        wxString title = "Price, " + RangeTabs::RangeName(range_->Selection()).Lower();
        chart_->Set(pts_, from, to, title);
        if (n >= 2) {
            int64_t d = b - a;
            rangeNote_->SetLabel(wxString::Format("%d prices  ", n) + theme::date(first) + wxString(L" \x2013 ") + theme::date(last) +
                                 wxString(L"  \x00B7  ") + signedPrice(d) + " (" + pctText(static_cast<double>(d) / a) + ")");
        } else {
            rangeNote_->SetLabel(n == 1 ? wxString("1 price in this range") : wxString("No prices in this range"));
        }
    }
    void Pick(int r) {
        const PriceRow* p = list_->Row(r);
        if (!p) return;
        date_->SetValue(theme::date(p->date));
        price_->SetValue(priceText(p->price));
        bool stored = p->kind == PtKind::Online || p->kind == PtKind::Manual;
        del_->SetEnabledLook(stored);
        err_->SetLabel(stored ? wxString() : wxString("A trade's price: edit the trade to change it, or save a price for that day."));
        err_->SetForegroundColour(colors().textMuted);
        Body()->Layout();
    }
    void SavePrice() {
        auto d = tf::Date::parse(theme::s8(date_->GetValue()));
        auto p = tf::parsePrice(theme::s8(price_->GetValue()));
        err_->SetForegroundColour(colors().negative);
        if (!d || !d->valid()) return Fail("Enter the date as mm/dd/yyyy.", date_);
        if (!p || *p <= 0) return Fail("Enter a price above zero.", price_);
        tf::Id sec = sec_;
        tf::Date day = *d;
        int64_t price = *p;
        wxString e;
        if (!runOp(this, ctx_, "Set Price", [sec, day, price](tf::Ledger& l) { tf::setPrice(l, sec, day, price); }, &e)) return Fail(e, nullptr);
        status(ctx_, "Price " + priceText(price) + " on " + theme::date(day) + " saved (manual).  Ctrl+Z undoes it.");
        err_->SetLabel({});
        Load();
        list_->Select(list_->RowOf(day));
        list_->SetFocus();
    }
    void DeletePrice() {
        const PriceRow* p = list_->Row(list_->Selection());
        if (!p) return;
        if (p->kind != PtKind::Online && p->kind != PtKind::Manual) {
            err_->SetForegroundColour(colors().negative);
            return Fail("That price comes from a trade; edit the trade to change it.", nullptr);
        }
        tf::Id sec = sec_;
        tf::Date day = p->date;
        int row = list_->Selection();
        if (!runOp(this, ctx_, "Delete Price", [sec, day](tf::Ledger& l) { tf::deletePrice(l, sec, day); })) return;
        status(ctx_, "Price on " + theme::date(day) + " deleted.  Ctrl+Z brings it back.");
        Load();
        list_->Select(std::min(row, std::max(0, static_cast<int>(tf::priceHistory(*ctx_.ledger, sec_).size()) - 1)));
        list_->SetFocus();
    }
    void Fetch(bool fullYear) {
        UpdateOnline(this, ctx_, sec_, fullYear);
        Load();
        list_->SetFocus();
    }
    void Fail(const wxString& why, wxWindow* w) {
        err_->SetLabel(why);
        err_->Wrap(380);
        if (w) {
            w->SetFocus();
            if (auto* t = wxDynamicCast(w, wxTextCtrl)) t->SelectAll();
        }
        Body()->Layout();
    }

    AppContext& ctx_;
    tf::Id sec_, account_;
    std::vector<ChartPt> pts_;
    StatsStrip* stats_;
    RangeTabs* range_;
    wxStaticText* rangeNote_;
    PriceChart* chart_;
    PriceList* list_;
    wxTextCtrl *date_, *price_;
    FlatButton *save_, *del_;
    wxStaticText *note_, *err_;
};

// ---------------------------------------------------------------- quote settings

class QuoteSettingsCard : public ModalCard {
public:
    QuoteSettingsCard(wxWindow* parent, AppContext& ctx, tf::Id focus)
        : ModalCard(parent, "Online quotes", "Which securities get prices online, under which symbol and from where. Free sources: no account or key.", 1080),
          ctx_(ctx) {
        auto& c = colors();
        auto& L = *ctx_.ledger;
        auto* B = Body();
        prefs_ = tf::quotePrefs(L);
        // book-wide settings
        auto* top = new wxFlexGridSizer(2, 6, 14);
        top->Add(B->AddLabel("&Providers"), 0, wxALIGN_CENTER_VERTICAL);
        order_ = new PickerBox(B, "Quote providers, in the order they are tried");
        order_->SetItems({"Yahoo Finance, then Nasdaq", "Nasdaq, then Yahoo Finance"},
                         !prefs_.order.empty() && prefs_.order.front() == tf::QuoteSource::Nasdaq ? 1 : 0);
        order_->SetMinSize(wxSize(260, 36));
        auto* orow = new wxBoxSizer(wxHORIZONTAL);
        orow->Add(order_, 0, wxALIGN_CENTER_VERTICAL);
        auto* onote = new wxStaticText(B, wxID_ANY, "the second is tried when the first has no quote or can't be reached");
        onote->SetFont(theme::font(Font::Small));
        onote->SetForegroundColour(c.textMuted);
        orow->Add(onote, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 12);
        top->Add(orow, 0);
        top->AddSpacer(1);
        auto* checks = new wxBoxSizer(wxHORIZONTAL);
        auto_ = new wxCheckBox(B, wxID_ANY, "Update prices when this book &opens");
        auto_->SetValue(prefs_.autoOnOpen);
        back_ = new wxCheckBox(B, wxID_ANY, "Add &daily history since each security's last price (up to a year)");
        back_->SetValue(prefs_.backfill);
        checks->Add(auto_, 0, wxALIGN_CENTER_VERTICAL);
        checks->Add(back_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 28);
        top->Add(checks, 0, wxTOP | wxBOTTOM, 4);
        Content()->Add(top, 0, wxBOTTOM, 14);

        // per security
        auto* hdr = new wxBoxSizer(wxHORIZONTAL);
        auto head = [&](const wxString& t, int w, int flag = 0) {
            auto* l = B->AddNote(t, c.textMuted);
            l->SetFont(theme::font(Font::SmallBold));
            l->SetMinSize(wxSize(w, -1));
            hdr->Add(l, 0, flag);
        };
        head("ON", kOnW);
        head("SECURITY", kSecW);
        head("TYPE", kTypeW);
        head("QUOTE SYMBOL", kSymW + 2 * FormPanel::kFieldPad + 40);
        head("PROVIDER", kSrcW + 12);
        head("LAST RESULT", 200);
        Content()->Add(hdr, 0, wxBOTTOM, 4);
        auto secs = tf::securities(L);
        auto* rows = new wxFlexGridSizer(6, 4, 0);
        for (auto& s : secs) {
            Row r;
            r.id = s.id;
            r.symbol = s.symbol;
            auto q = tf::quoteSettings(L, s.id);
            r.on = new wxCheckBox(B, wxID_ANY, wxEmptyString);
            r.on->SetValue(q.enabled);
            r.on->SetName("Online quotes for " + theme::u8(s.symbol));
            r.on->SetMinSize(wxSize(kOnW, -1));
            rows->Add(r.on, 0, wxALIGN_CENTER_VERTICAL);
            auto* sec = new wxBoxSizer(wxVERTICAL);
            auto* sym = B->AddLabel(theme::u8(s.symbol));
            sym->SetFont(theme::font(Font::BodyBold));
            auto* nm = new wxStaticText(B, wxID_ANY, theme::u8(s.name), wxDefaultPosition, wxSize(kSecW - 12, -1), wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
            nm->SetFont(theme::font(Font::Small));
            nm->SetForegroundColour(c.textMuted);
            sec->Add(sym, 0);
            sec->Add(nm, 0);
            sec->SetMinSize(wxSize(kSecW, -1));
            rows->Add(sec, 0, wxALIGN_CENTER_VERTICAL);
            auto* ty = B->AddLabel(theme::u8(tf::securityTypeName(s.type)), true);
            ty->SetMinSize(wxSize(kTypeW, -1));
            rows->Add(ty, 0, wxALIGN_CENTER_VERTICAL);
            r.sym = B->AddText(theme::u8(q.symbol));
            r.sym->SetName("Quote symbol for " + theme::u8(s.symbol) + " (empty: the ticker)");
            r.sym->SetMinSize(wxSize(kSymW + 40, -1));
            rows->Add(r.sym, 0, wxALL | wxALIGN_CENTER_VERTICAL, FormPanel::kFieldPad);
            r.src = new PickerBox(B, "Quote provider for " + theme::u8(s.symbol));
            r.src->SetItems({"Automatic", "Only Yahoo Finance", "Only Nasdaq"}, static_cast<int>(q.source));
            r.src->SetMinSize(wxSize(kSrcW, 36));
            rows->Add(r.src, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
            auto* res = new wxStaticText(B, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(kResW, -1), wxST_NO_AUTORESIZE);
            res->SetFont(theme::font(Font::Small));
            if (auto st = tf::quoteStatus(L, s.id)) {
                if (st->ok) {
                    res->SetLabel(wxString(L"\x2713 ") + priceText(st->price) + " on " + theme::date(st->date) + "\n" +
                                  sourceName(st->source) + wxString(L"  \x00B7  ") + whenText(ctx_, st->fetchedAt));
                    res->SetForegroundColour(theme::blend(c.positive, c.text, 0.25));
                } else {
                    res->SetLabel(wxString(L"\x26A0 ") + theme::u8(tf::quoteErrorTitle(st->error)) + "\n" + whenText(ctx_, st->fetchedAt));
                    res->SetForegroundColour(c.negative);
                    res->SetToolTip(theme::u8(st->message));
                }
            } else {
                res->SetLabel(q.enabled ? wxString("not updated yet") : wxString("prices typed by hand"));
                res->SetForegroundColour(c.textFaint);
            }
            rows->Add(res, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 16);
            rows_.push_back(r);
            if (s.id == focus) focus_ = r.sym;
        }
        if (secs.empty()) Content()->Add(B->AddNote("No securities yet. Buying one (Ctrl+B) adds it here.", c.textMuted), 0, wxBOTTOM, 8);
        Content()->Add(rows, 0);
        auto* help = B->AddNote(
            "Quote symbol: only when it differs from the ticker (empty = the ticker). Other exchanges take Yahoo's suffix: VOD.L London, RY.TO Toronto, SAP.DE Xetra, "
            "7203.T Tokyo, BHP.AX Sydney (Nasdaq covers US listings only). Class shares: BRK-B. Mutual funds: the 5-letter fund ticker (VFIAX). "
            "A 401(k) fund without a public ticker: turn it off and type its prices.",
            c.textMuted);
        help->Wrap(1080 - 56 - 40);
        Content()->AddSpacer(26);
        Content()->Add(help, 0, wxEXPAND);
        B->AddCallout(help, theme::blend(c.accent, c.surface, 0.95), theme::blend(c.accent, c.surface, 0.8));
        err_ = B->AddNote({}, c.negative);
        Content()->AddSpacer(6);
        Content()->Add(err_, 0, wxEXPAND);

        auto* now = new FlatButton(B, wxString(L"\x21BB  Save and update now"), ButtonStyle::Ghost);
        now->SetAccessibleName("Save and update prices online now");
        now->onClick = [this] {
            if (Save()) {
                updateAfter_ = true;
                Accept();
            }
        };
        FooterLeft()->Add(now, 0);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        auto* save = new FlatButton(B, "Save", ButtonStyle::Primary);
        save->onClick = [this] {
            if (Save()) Accept();
        };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(save, 0, wxLEFT, 8);
        onAccept = [this] {
            if (Save()) Accept();
        };
        initialFocus = focus_ ? static_cast<wxWindow*>(focus_) : rows_.empty() ? static_cast<wxWindow*>(order_) : rows_.front().on;
    }
    bool UpdateAfter() const { return updateAfter_; }
    wxTextCtrl* FocusField() const { return focus_; }

private:
    static constexpr int kOnW = 40, kSecW = 300, kTypeW = 100, kSymW = 120, kSrcW = 190, kResW = 200;
    struct Row {
        tf::Id id;
        std::string symbol;
        wxCheckBox* on;
        wxTextCtrl* sym;
        PickerBox* src;
    };
    bool Save() {
        tf::QuotePrefs p = prefs_;
        p.order = order_->Selection() == 1 ? std::vector<tf::QuoteSource>{tf::QuoteSource::Nasdaq, tf::QuoteSource::Yahoo}
                                           : std::vector<tf::QuoteSource>{tf::QuoteSource::Yahoo, tf::QuoteSource::Nasdaq};
        p.autoOnOpen = auto_->GetValue();
        p.backfill = back_->GetValue();
        struct Item {
            tf::Id id;
            tf::QuoteSettings q;
        };
        std::vector<Item> items;
        for (auto& r : rows_) {
            tf::QuoteSettings q;
            q.enabled = r.on->GetValue();
            q.symbol = theme::s8(r.sym->GetValue().Strip(wxString::both));
            if (q.symbol == r.symbol) q.symbol.clear();
            q.source = static_cast<tf::QuoteSource>(std::max(0, r.src->Selection()));
            items.push_back({r.id, q});
        }
        // nothing changed: no undo step
        // ticked here, on this computer: the book's setting is honoured here from now on (a book
        // received with it on asks first; UpdateOnOpen)
        prefs::Set(AutoOpenKey(ctx_), p.autoOnOpen ? "1" : "0");
        bool changed = p.order != prefs_.order || p.autoOnOpen != prefs_.autoOnOpen || p.backfill != prefs_.backfill;
        for (auto& it : items) {
            auto old = tf::quoteSettings(*ctx_.ledger, it.id);
            std::string sym = it.q.symbol;
            for (auto& ch : sym) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            if (old.enabled != it.q.enabled || old.symbol != sym || old.source != it.q.source) changed = true;
        }
        if (!changed) return true;
        wxString e;
        if (!runOp(this, ctx_, "Quote Settings", [p, items](tf::Ledger& l) {
                tf::setQuotePrefs(l, p);
                for (auto& it : items) tf::setQuoteSettings(l, it.id, it.q);
            }, &e)) {
            err_->SetLabel(e);
            Body()->Layout();
            Refit();
            return false;
        }
        status(ctx_, "Quote settings saved.  Ctrl+Z undoes this.");
        return true;
    }
    AppContext& ctx_;
    tf::QuotePrefs prefs_;
    PickerBox* order_;
    wxCheckBox *auto_, *back_;
    std::vector<Row> rows_;
    wxTextCtrl* focus_ = nullptr;
    wxStaticText* err_;
    bool updateAfter_ = false;
};

std::map<void*, std::function<void()>>& listenerMap() { return Runner::Get().listeners; }

}  // namespace

// ---------------------------------------------------------------- public

void UpdateOnline(wxWindow* parent, AppContext& ctx, tf::Id only, bool fullYear) {
    auto& run = Runner::Get();
    if (run.Busy() && run.Ctx() == &ctx) {
        UpdateCard card(parent, ctx, nullptr);
        card.RunModal();
        return;
    }
    auto jobs = tf::quoteJobs(*ctx.ledger, todayOf(ctx), only);
    if (fullYear)
        for (auto& j : jobs) j.since = todayOf(ctx).addDays(-366);
    if (jobs.empty()) {
        if (wxMessageBox(tf::securities(*ctx.ledger).empty() ? "There are no securities yet. Buy one first (Investments > Buy)."
                                                              : "No security has online quotes turned on. Open the quote settings?",
                         "Update prices online", tf::securities(*ctx.ledger).empty() ? wxOK | wxICON_INFORMATION : wxYES_NO | wxICON_QUESTION,
                         parent) == wxYES)
            QuoteSettings(parent, ctx);
        return;
    }
    if (ctx.screenshotMode) return;  // never touches the network
    run.Start(ctx, std::move(jobs));
    UpdateCard card(parent, ctx, nullptr);
    card.RunModal();
}

// This computer's answer for this book (its full path, any case), for UpdateOnOpen.
wxString AutoOpenKey(const AppContext& ctx) {
    wxFileName fn(theme::u8(ctx.ledger->path()));
    fn.MakeAbsolute();
    const auto h = std::hash<std::wstring>{}(fn.GetFullPath().Lower().ToStdWstring());
    return wxString::Format("quotes_on_open_%016llx", static_cast<unsigned long long>(h));
}

void UpdateOnOpen(wxWindow* frame, AppContext& ctx) {
    if (ctx.screenshotMode || Runner::Get().Busy()) return;
    if (!tf::quotePrefs(*ctx.ledger).autoOnOpen) return;
    // The setting is stored in the book, and books are shared: one received with it on would
    // contact the quote providers (the computer's address, the time, the book's tickers) with no
    // click. It is honoured only once this computer agreed for this book: ticked in Quote
    // Settings here, or a Yes to this question, asked once.
    const wxString key = AutoOpenKey(ctx);
    const wxString agreed = prefs::Get(key);
    if (agreed == "0") return;
    if (agreed != "1") {
        wxMessageDialog dlg(frame,
                            "This book is set to update prices online when it opens. That sends its ticker symbols to Yahoo Finance and "
                            "Nasdaq.\n\nUpdate prices when this book opens on this computer?",
                            "Update prices online", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
        dlg.SetYesNoLabels("&Update prices", "Not on this computer");
        const bool yes = dlg.ShowModal() == wxID_YES;
        prefs::Set(key, yes ? "1" : "0");
        if (!yes) return;
    }
    auto jobs = tf::quoteJobs(*ctx.ledger, todayOf(ctx));
    if (jobs.empty()) return;
    Runner::Get().Start(ctx, std::move(jobs));
}

void PriceHistory(wxWindow* parent, AppContext& ctx, tf::Id securityId, tf::Id account) {
    if (!tf::security(*ctx.ledger, securityId)) return;
    PriceHistoryCard card(parent, ctx, securityId, account);
    card.RunModal();
}

void QuoteSettings(wxWindow* parent, AppContext& ctx, tf::Id focusSecurity) {
    bool update = false;
    {
        QuoteSettingsCard card(parent, ctx, focusSecurity);
        update = card.RunModal() == wxID_OK && card.UpdateAfter();
    }
    if (update) UpdateOnline(parent, ctx);
}

wxString RunningText() {
    auto& run = Runner::Get();
    if (!run.Busy()) return {};
    const auto& s = run.State();
    int n = static_cast<int>(s.jobs.size());
    return wxString::Format(L"Updating prices online\x2026 %d of %d", std::min(n, static_cast<int>(s.results.size()) + 1), n);
}

wxString UpdatedStamp(const AppContext& ctx) {
    int64_t t = tf::lastQuoteUpdate(*ctx.ledger);
    if (!t) return {};
    return "updated online " + whenText(ctx, t);
}

void SetProgressListener(void* owner, std::function<void()> fn) { listenerMap()[owner] = std::move(fn); }
void RemoveProgressListener(void* owner) { listenerMap().erase(owner); }

// ---------------------------------------------------------------- screenshots

namespace {
// The fixed result the shots show: the fixture's securities on 09/30/2026 after the close, one
// via Nasdaq (Yahoo "had no quote"), and an added 401(k) fund whose code is no public symbol.
std::vector<tf::QuoteResult> shotResults(tf::Ledger& L, const AppContext& ctx) {
    std::vector<tf::QuoteResult> out;
    tf::Date today = todayOf(ctx);
    auto jobs = tf::quoteJobs(L, today);
    struct Fake {
        const char* sym;
        const char* price;
        const char* prevClose;
        tf::QuoteSource src;
    };
    const Fake fakes[] = {{"VTI", "303.42", "301.15", tf::QuoteSource::Yahoo},
                          {"MSFT", "511.26", "507.40", tf::QuoteSource::Yahoo},
                          {"BND", "73.55", "73.62", tf::QuoteSource::Yahoo},
                          {"NVDA", "186.05", "181.70", tf::QuoteSource::Yahoo},
                          {"VXUS", "58.07", "57.80", tf::QuoteSource::Nasdaq}};
    for (auto& j : jobs) {
        const Fake* f = nullptr;
        for (auto& x : fakes)
            if (j.ticker == x.sym) f = &x;
        tf::QuoteResult r;
        r.job = j;
        if (!f) {
            // what the providers really answer for a symbol they don't know (no network involved)
            tf::HttpGet unknown = [](const std::string& url) {
                tf::HttpResult h;
                if (url.find("/v8/finance/chart/") != std::string::npos) {
                    h.status = 404;
                    h.body = R"({"chart":{"result":null,"error":{"code":"Not Found","description":"No data found, symbol may be delisted"}}})";
                } else {
                    h.status = 200;
                    h.body = R"({"data":null,"message":null,"status":{"rCode":400,"bCodeMessage":[{"code":1001,"errorMessage":"Symbol not exists."}],"developerMessage":null}})";
                }
                return h;
            };
            out.push_back(tf::fetchQuote(j, unknown, tf::QuoteEndpoints()));
            continue;
        }
        r.source = f->src;
        r.date = today;
        r.price = *tf::parsePrice(f->price);
        r.prevClose = *tf::parsePrice(f->prevClose);
        r.timeLabel = f->src == tf::QuoteSource::Yahoo ? "4:00 PM EDT" : "4:00 PM ET";
        r.history = {{today.addDays(-1), r.prevClose}, {today, r.price}};
        if (f->src == tf::QuoteSource::Nasdaq) r.notes = {"Yahoo Finance: unknown symbol", "used Nasdaq"};
        out.push_back(r);
    }
    return out;
}

RunState& shotState() {
    static RunState s;
    return s;
}
}  // namespace

void AddShotQuotes(tf::Ledger& L, const AppContext& ctx) {
    if (!tf::findSecurity(L, "ACMESV")) {
        tf::Security s;
        s.symbol = "ACMESV";
        s.name = "Acme 401(k) Stable Value Fund";
        s.type = tf::SecurityType::MutualFund;
        tf::createSecurity(L, s);
    }
    auto& st = shotState();
    st = RunState();
    st.jobs = tf::quoteJobs(L, todayOf(ctx));
    st.providers = providersText(tf::quotePrefs(L));
    st.shares = sharesHeld(L);
    st.valueBefore = holdingsValue(L);
    st.netBefore = netWorth(L);
    st.startedAt = shotEpoch(ctx) - 4;
    auto results = shotResults(L, ctx);
    st.results = results;
    st.outcomes = tf::applyQuotes(L, results, shotEpoch(ctx));
    st.valueAfter = holdingsValue(L);
    st.netAfter = netWorth(L);
    st.applied = true;
    st.finishedAt = shotEpoch(ctx);
}

void AddShotHistory(tf::Ledger& L) {
    auto vti = tf::findSecurity(L, "VTI");
    if (!vti) return;
    // Anchors: the fixture's own prices (trades and month-end prices) plus a spring dip, joined
    // by a deterministic wiggle that vanishes at each anchor. Weekends and US market holidays skipped.
    struct A {
        int ymd;
        double p;
    };
    const A anchors[] = {{20251001, 259.80}, {20251120, 254.10}, {20251231, 266.90}, {20260106, 268.40}, {20260225, 276.50},
                         {20260408, 252.30}, {20260529, 279.80}, {20260630, 289.10}, {20260803, 292.60}, {20260831, 297.15},
                         {20260929, 301.15}};
    const int holidays[] = {20251127, 20251225, 20260101, 20260119, 20260216, 20260403, 20260525, 20260619, 20260703, 20260907};
    std::set<int> stored;
    for (auto& p : tf::priceHistory(L, vti->id))
        if (p.manual) stored.insert(p.date.ymd);
    uint32_t seed = 20261009;
    auto rnd = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return ((seed >> 8) & 0xFFFF) / 65535.0 - 0.5;
    };
    std::vector<tf::QuoteBar> bars;
    for (tf::Date d(20251001); d <= tf::Date(20260928); d = d.addDays(1)) {
        int wd = d.weekday();
        double noise = rnd();
        if (wd == 0 || wd == 6) continue;
        if (std::find(std::begin(holidays), std::end(holidays), d.ymd) != std::end(holidays)) continue;
        if (stored.count(d.ymd)) continue;
        // piecewise-linear base between anchors
        const A* a = &anchors[0];
        const A* b = &anchors[0];
        for (size_t i = 0; i + 1 < std::size(anchors); ++i)
            if (d.ymd >= anchors[i].ymd && d.ymd <= anchors[i + 1].ymd) {
                a = &anchors[i];
                b = &anchors[i + 1];
                break;
            }
        int da = tf::Date(a->ymd).toDays(), db = tf::Date(b->ymd).toDays(), dd = d.toDays();
        double t = db == da ? 0 : static_cast<double>(dd - da) / (db - da);
        double base = a->p + (b->p - a->p) * t;
        double dist = std::min(dd - da, db - dd);
        double w = std::min(1.0, dist / 5.0);
        double wiggle = 2.6 * std::sin(dd / 6.3) + 1.7 * std::sin(dd / 17.0 + 1.3) + 1.2 * noise * 2;
        double price = base + wiggle * w;
        bars.push_back({d, tf::priceFromDouble(std::round(price * 100) / 100)});
    }
    auto ins = L.db().prepare("INSERT OR IGNORE INTO prices(security_id,date,price,source,fetched) VALUES(?,?,?,'yahoo',?)");
    for (auto& b : bars) {
        ins.bindAll(vti->id, b.date.ymd, b.price, static_cast<int64_t>(tf::unixDays(b.date) * 86400 + 20 * 3600));
        ins.run();
    }
    L.touch();
}

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    auto& L = *ctx.ledger;
    if (which == "quotes_update") {
        auto* d = new UpdateCard(frame, ctx, &shotState());
        d->ShowStatic();
        // start on the problem row, as the live card does
        return d;
    }
    if (which == "price_history") {
        auto vti = tf::findSecurity(L, "VTI");
        if (!vti) return nullptr;
        auto* b = L.findAccount("Assets:Brokerage");
        auto* d = new PriceHistoryCard(frame, ctx, vti->id, b ? b->id : tf::kNoId);
        d->ShowStatic();
        d->List()->Select(0);
        return d;
    }
    if (which == "quote_settings") {
        auto acme = tf::findSecurity(L, "ACMESV");
        auto* d = new QuoteSettingsCard(frame, ctx, acme ? acme->id : tf::kNoId);
        d->ShowStatic();
        if (auto* f = d->FocusField()) {
            d->Body()->forcedFocus = f;
            f->SetFocus();
        }
        return d;
    }
    return nullptr;
}

}  // namespace quoteui
