#include "views/NetWorthReport.h"

#include <wx/dcbuffer.h>
#include <wx/ffile.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>

#include <algorithm>
#include <cassert>
#include <unordered_map>
#include <cmath>
#include <map>
#include <memory>

#include "Invest.h"
#include "Theme.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {

constexpr int kOuter = 24;      // page gutter
constexpr int kCardPad = 20;    // inner card padding
constexpr int kKpiH = 108;
constexpr int kTableHead = 48;  // card title band
constexpr int kColHead = 28;
constexpr int kRowH = 24;

// Fonts beyond the shared set (same face as the theme), cached by size/weight.
const wxFont& sized(int pt, bool semibold) {
    static std::map<int, wxFont> cache;
    int key = pt * 2 + (semibold ? 1 : 0);
    auto it = cache.find(key);
    if (it == cache.end()) {
        wxFont f(wxFontInfo(pt).FaceName(theme::font(Font::Body).GetFaceName()).Weight(semibold ? wxFONTWEIGHT_SEMIBOLD : wxFONTWEIGHT_NORMAL));
        it = cache.emplace(key, f).first;
    }
    return it->second;
}

double niceStep(double range) {
    if (range <= 0) return 1;
    double raw = range / 5;
    double mag = std::pow(10, std::floor(std::log10(raw)));
    double n = raw / mag;
    double step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 2.5 ? 2.5 : n <= 5 ? 5 : 10;
    return step * mag;
}

wxString axisLabel(double v) {
    double a = std::fabs(v);
    wxString s = a >= 1000 ? wxString::Format("$%gk", std::round(a / 100) / 10) : wxString::Format("$%g", a);
    return v < 0 ? "-" + s : s;
}

wxString signedMoney(tf::Money m, bool symbol = true) {
    wxString s = theme::money(m.abs(), symbol);
    if (m.cents > 0) return "+" + s;
    if (m.cents < 0) return wxString(L"\x2212") + s;  // true minus sign
    return s;
}

wxString shortMonth(int key) { return theme::u8(tf::monthKeyLabel(key)).BeforeFirst(' '); }

wxString csvQuote(const wxString& s) {
    wxString q = s;
    // Neutralize spreadsheet formula injection: account names can come from imported bank files.
    if (!q.empty() && wxString("=+-@\t\r").find(q[0]) != wxString::npos) q = "'" + q;
    if (q.find_first_of(",\"\r\n") == wxString::npos) return q;
    q.Replace("\"", "\"\"");
    return "\"" + q + "\"";
}

struct Tx {  // tiny text helper bound to a graphics context
    wxGraphicsContext& gc;
    double W(const wxString& s) const {
        double w, h;
        gc.GetTextExtent(s, &w, &h);
        return w;
    }
    double H(const wxString& s = "Ag") const {
        double w, h;
        gc.GetTextExtent(s, &w, &h);
        return h;
    }
    void At(const wxString& s, double x, double y, const wxFont& f, const wxColour& c) {
        gc.SetFont(f, c);
        gc.DrawText(s, x, y);
    }
    void Right(const wxString& s, double right, double y, const wxFont& f, const wxColour& c) {
        gc.SetFont(f, c);
        gc.DrawText(s, right - W(s), y);
    }
    void Center(const wxString& s, double cx, double y, const wxFont& f, const wxColour& c) {
        gc.SetFont(f, c);
        gc.DrawText(s, cx - W(s) / 2, y);
    }
};

void card(wxGraphicsContext& gc, const wxRect& r) {
    auto& c = colors();
    gc.SetPen(wxPen(c.border));
    gc.SetBrush(wxBrush(c.surface));
    gc.DrawRoundedRectangle(r.x + 0.5, r.y + 0.5, r.width - 1, r.height - 1, theme::kRadius + 2);
}

void topRoundedBar(wxGraphicsContext& gc, double x, double y, double w, double h, double rad, const wxColour& col) {
    if (h <= 0.5) return;
    rad = std::min({rad, w / 2, h});
    auto p = gc.CreatePath();
    p.MoveToPoint(x, y + h);
    p.AddLineToPoint(x, y + rad);
    p.AddArcToPoint(x, y, x + rad, y, rad);
    p.AddLineToPoint(x + w - rad, y);
    p.AddArcToPoint(x + w, y, x + w, y + rad, rad);
    p.AddLineToPoint(x + w, y + h);
    p.CloseSubpath();
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(col));
    gc.FillPath(p);
}

}  // namespace

NetWorthReport::NetWorthReport(wxWindow* parent, AppContext& ctx)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), ctx_(ctx) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    range_ = new SegmentedControl(this, {"3M", "6M", "YTD", "1Y", "All"});
    range_->SetSelection(static_cast<int>(rangeKind_));
    range_->onChange = [this](int i) { SetRange(static_cast<Range>(i)); };
    range_->SetToolTip("Period: last 3 or 6 months, year to date, last 12 months, or all history");
    export_ = new FlatButton(this, "Export CSV", ButtonStyle::Secondary);
    export_->SetToolTip("Save the month-end balance table as a CSV file");
    export_->onClick = [this] { ExportCsv(); };

    Bind(wxEVT_PAINT, &NetWorthReport::OnPaint, this);
    Bind(wxEVT_SIZE, &NetWorthReport::OnSize, this);
    Bind(wxEVT_MOTION, &NetWorthReport::OnMotion, this);
    Bind(wxEVT_LEFT_DOWN, &NetWorthReport::OnLeftDown, this);
    Bind(wxEVT_LEAVE_WINDOW, &NetWorthReport::OnLeave, this);
    Bind(wxEVT_KEY_DOWN, &NetWorthReport::OnKey, this);
}

void NetWorthReport::SetRange(Range r) {
    rangeKind_ = r;
    range_->SetSelection(static_cast<int>(r));
    Load();
    if (onPeriodChanged) onPeriodChanged();
}

void NetWorthReport::Load() {
    rows_.clear();
    cols_.clear();
    hoverMonth_ = hoverRow_ = -1;
    auto* L = ctx_.ledger;
    tf::Date first = L->firstTransactionDate(), last = L->lastTransactionDate();
    tf::Date today = ctx_.today.valid() ? ctx_.today : tf::Date::today();
    if (!first.valid()) {
        sel_ = -1;
        Refresh();
        return;
    }
    int firstKey = first.monthKey();
    // Never project into the future: stop at the current month even if later items are scheduled.
    int toKey = std::max(firstKey, std::min(last.monthKey(), today.monthKey()));
    int fromKey = firstKey;
    switch (rangeKind_) {
        case Range::M3: fromKey = tf::monthKeyAdd(toKey, -2); break;
        case Range::M6: fromKey = tf::monthKeyAdd(toKey, -5); break;
        case Range::YTD: fromKey = (toKey / 100) * 100 + 1; break;
        case Range::Y1: fromKey = tf::monthKeyAdd(toKey, -11); break;
        case Range::All: fromKey = firstKey; break;
    }
    fromKey = std::max(fromKey, firstKey);

    for (auto& a : L->accounts()) {
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        if (tf::isSecurityAccount(a)) continue;  // inside its investment account's row
        bool inv = tf::isInvestmentAccount(a);
        if (a.hidden || (!L->children(a.id).empty() && !inv) || (L->splitCount(a.id) == 0 && !inv)) continue;
        Row r;
        r.id = a.id;
        r.name = theme::u8(a.name);
        r.liability = a.type == tf::AccountType::Liability;
        auto dots = a.description.rfind("...");
        if (dots != std::string::npos && dots + 3 < a.description.size())
            r.hint = wxString(L"\x2022\x2022") + theme::u8(a.description.substr(dots + 3));
        rows_.push_back(r);
    }

    // Expense accounts filed under a top-level "Taxes" category are reported on their own line,
    // so withheld payroll tax is not mistaken for spending in the roll-forward.
    std::unordered_map<tf::Id, int> kind;  // 0 asset/liab, 1 income, 2 tax, 3 expense, 4 equity
    for (auto& a : L->accounts()) {
        int k = 0;
        if (a.type == tf::AccountType::Income) k = 1;
        else if (a.type == tf::AccountType::Equity) k = 4;
        else if (a.type == tf::AccountType::Expense) {
            k = 3;
            const tf::Account* top = &a;
            while (top->parentId != tf::kNoId) {
                auto* p = L->account(top->parentId);
                if (!p || p->parentId == tf::kNoId) break;  // stop below the Expenses root
                top = p;
            }
            if (wxString(theme::u8(top->name)).IsSameAs("Taxes", false)) k = 2;
        }
        kind[a.id] = k;
    }

    using Bal = std::unordered_map<tf::Id, tf::Money>;
    auto makeCol = [&](int key, tf::Date asOf, const Bal& own, const Bal* prev) {
        Col c;
        c.monthKey = key;
        c.asOf = asOf;
        auto mv = tf::marketValues(*L, asOf);
        for (auto& a : L->accounts()) {
            auto it = own.find(a.id);
            tf::Money v = it == own.end() ? tf::Money() : it->second;
            if (auto m = mv.find(a.id); m != mv.end()) c.unrealized += m->second - v;
            if (a.type == tf::AccountType::Asset) c.assets += v;
            else if (a.type == tf::AccountType::Liability) c.liabs -= v;
            if (!prev) continue;
            auto jt = prev->find(a.id);
            tf::Money d = v - (jt == prev->end() ? tf::Money() : jt->second);
            switch (kind[a.id]) {
                case 1: c.income -= d; break;
                case 2: c.taxes += d; break;
                case 3: c.expense += d; break;
                case 4: c.equity -= d; break;
                default: break;
            }
        }
        c.assets += c.unrealized;
        c.net = c.assets - c.liabs;
        for (auto& r : rows_) {
            auto it = own.find(r.id);
            tf::Money m = it == own.end() ? tf::Money() : it->second;
            for (auto* ch : L->children(r.id))  // an investment account: cash + holdings at market
                if (tf::isSecurityAccount(*ch)) {
                    if (auto x = mv.find(ch->id); x != mv.end()) m += x->second;
                    else if (auto y = own.find(ch->id); y != own.end()) m += y->second;
                }
            c.bal.push_back(r.liability ? -m : m);
        }
        return c;
    };
    // Opening point: balances brought forward into the period. When the period starts with the
    // book, that is the opening balances themselves (not the first day's closing balance).
    openIsBook_ = fromKey <= firstKey;
    tf::Date start = openIsBook_ ? first : tf::Date(fromKey * 100 + 1);
    Bal prev = L->balancesBroughtForward(start);
    tf::Date openAsOf = openIsBook_ ? first : start.addDays(-1);
    cols_.push_back(makeCol(0, openAsOf, prev, nullptr));
    hasTaxes_ = hasEquity_ = hasMarket_ = false;
    for (int k = fromKey; k <= toKey; k = tf::monthKeyAdd(k, 1)) {
        tf::Date end = tf::Date(k * 100 + 1).lastOfMonth();
        if (end > today && k == today.monthKey()) end = today;
        Bal own = L->allBalances(end);
        cols_.push_back(makeCol(k, end, own, &prev));
        auto& c = cols_.back();
        c.market = c.unrealized - cols_[cols_.size() - 2].unrealized;
        hasTaxes_ |= !c.taxes.isZero();
        hasEquity_ |= !c.equity.isZero();
        hasMarket_ |= !c.market.isZero();
        assert(c.net - cols_[cols_.size() - 2].net == c.income - c.taxes - c.expense + c.equity + c.market);
        prev = std::move(own);
    }
    sel_ = static_cast<int>(MonthCount()) - 1;
    Refresh();
}

wxString NetWorthReport::AsOfLabel(const Col& c, bool withYear) const {
    wxString m = shortMonth(c.asOf.monthKey());
    wxString s = wxString::Format("%s %d", m, c.asOf.day());
    if (withYear) s += wxString::Format(", %d", c.asOf.year());
    return s;
}

wxString NetWorthReport::ColLabel(size_t col) const {
    if (col == 0) return openIsBook_ ? wxString("Opening") : AsOfLabel(cols_[0], false);
    return shortMonth(cols_[col].monthKey);
}

wxString NetWorthReport::SinceLabel() const {
    return cols_.empty() ? wxString() : openIsBook_ ? wxString("since opening") : "since " + AsOfLabel(cols_.front(), false);
}

wxString NetWorthReport::PeriodLabel() const {
    if (cols_.size() < 2) return "No transactions yet";
    const Col &a = cols_.front(), &b = cols_.back();
    bool sameYear = a.asOf.year() == b.asOf.year();
    return AsOfLabel(a, !sameYear) + wxString(L" \x2013 ") + AsOfLabel(b, true);
}

void NetWorthReport::OnSize(wxSizeEvent& e) {
    auto sz = GetClientSize();
    auto rb = range_->GetBestSize();
    range_->SetSize(kOuter, 16, rb.x, rb.y);
    auto eb = export_->GetBestSize();
    export_->SetSize(sz.x - kOuter - eb.x, 16 + (rb.y - eb.y) / 2, eb.x, eb.y);
    Refresh();
    e.Skip();
}

int NetWorthReport::TableHeight() const {
    int nAssets = 0, nLiabs = 0;
    for (auto& r : rows_) (r.liability ? nLiabs : nAssets)++;
    // groups + accounts, net worth, then the roll-forward: income, [taxes], expenses, [equity], change
    int lines = 1 + nAssets + (nLiabs ? 1 + nLiabs : 0) + 1 + 3 + (hasTaxes_ ? 1 : 0) + (hasEquity_ ? 1 : 0) + (hasMarket_ ? 1 : 0);
    return kTableHead + kColHead + lines * kRowH + 14;
}

void NetWorthReport::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    auto& c = colors();
    dc.SetBackground(wxBrush(c.appBg));
    dc.Clear();
    // Direct2D gives proper semibold weights and crisper text than GDI+; fall back if unavailable.
    std::unique_ptr<wxGraphicsContext> gcp;
    if (auto* d2d = wxGraphicsRenderer::GetDirect2DRenderer()) gcp.reset(d2d->CreateContextFromUnknownDC(dc));
    if (!gcp) gcp.reset(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (!gcp) return;
    auto& gc = *gcp;
    gc.SetAntialiasMode(wxANTIALIAS_DEFAULT);
    gc.SetInterpolationQuality(wxINTERPOLATION_BEST);
    Tx t{gc};
    auto sz = GetClientSize();

    // toolbar caption next to the range control
    wxRect rr = range_->GetRect();
    gc.SetFont(theme::font(Font::Body), c.text);
    double th = t.H();
    t.At(PeriodLabel(), rr.GetRight() + 16, rr.y + (rr.height - th) / 2, theme::font(Font::BodyBold), c.text);
    double pw = t.W(PeriodLabel());
    gc.SetFont(theme::font(Font::Body), c.textMuted);
    t.At(wxString(L"\x00B7  month-end balances"), rr.GetRight() + 16 + pw + 8, rr.y + (rr.height - th) / 2, theme::font(Font::Body), c.textMuted);

    if (cols_.size() < 2) {
        wxRect empty(kOuter, 64, sz.x - 2 * kOuter, 200);
        card(gc, empty);
        t.Center("No transactions yet. Import a statement or add a transaction to see your net worth.", empty.x + empty.width / 2.0, empty.y + 90,
                 theme::font(Font::Body), c.textMuted);
        return;
    }

    wxRect kpi(kOuter, 64, sz.x - 2 * kOuter, kKpiH);
    int tableH = TableHeight();
    tableRect_ = wxRect(kOuter, sz.y - kOuter - tableH, sz.x - 2 * kOuter, tableH);
    int chartTop = kpi.GetBottom() + 1 + 16;
    chartRect_ = wxRect(kOuter, chartTop, sz.x - 2 * kOuter, std::max(200, tableRect_.y - 16 - chartTop));

    DrawKpis(gc, kpi);
    DrawChart(gc, chartRect_);
    DrawTable(gc, tableRect_);
    if (hoverMonth_ >= 0 && hoverMonth_ < (int)MonthCount()) DrawTooltip(gc, hoverMonth_);
}

void NetWorthReport::DrawKpis(wxGraphicsContext& gc, const wxRect& r) {
    auto& c = colors();
    Tx t{gc};
    card(gc, r);
    const Col& open = cols_.front();
    const Col& cur = Month(sel_);
    wxString since = SinceLabel();

    double x = r.x;
    double widths[4] = {r.width * 0.31, r.width * 0.22, r.width * 0.22, 0};
    widths[3] = r.width - widths[0] - widths[1] - widths[2];
    // shared baseline for the values
    gc.SetFont(sized(22, true), c.text);
    double bw, bh, bd, bl;
    gc.GetTextExtent("$0", &bw, &bh, &bd, &bl);
    double baseline = r.y + 36 + (bh - bd);
    double subY = r.y + 82;

    auto label = [&](double cx, const wxString& main, const wxString& extra) {
        t.At(main, cx, r.y + 16, theme::font(Font::SmallBold), c.textMuted);
        if (!extra.empty()) {
            gc.SetFont(theme::font(Font::SmallBold), c.textMuted);
            double w = t.W(main);
            t.At(extra, cx + w + 6, r.y + 16, theme::font(Font::Small), c.textFaint);
        }
    };
    auto value = [&](double cx, const wxString& s, const wxFont& f, const wxColour& col) {
        gc.SetFont(f, col);
        double w, h, d, l;
        gc.GetTextExtent(s, &w, &h, &d, &l);
        gc.DrawText(s, cx, baseline - (h - d));
        return w;
    };
    auto chip = [&](double cx, double cy, const wxString& s, const wxColour& fg, const wxColour& bg) {
        gc.SetFont(theme::font(Font::SmallBold), fg);
        double w = t.W(s), h = t.H(s);
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.SetBrush(wxBrush(bg));
        gc.DrawRoundedRectangle(cx, cy - 1, w + 14, h + 2, 4);
        gc.DrawText(s, cx + 7, cy);
        return w + 14;
    };
    auto divider = [&](double dx) {
        gc.SetPen(wxPen(c.border));
        gc.StrokeLine(dx, r.y + 16, dx, r.GetBottom() - 16);
    };

    // 1. net worth (hero)
    double cx = x + kCardPad + 4;
    label(cx, "NET WORTH", wxString(L"as of ") + AsOfLabel(cur, true));
    value(cx, theme::money(cur.net, true), sized(22, true), c.text);
    tf::Money chg = cur.net - open.net;
    wxString arrow = chg.cents >= 0 ? wxString(L"\x25B2 ") : wxString(L"\x25BC ");
    wxString pct;
    if (open.net.cents != 0)
        pct = wxString::Format("  %+.1f%%", 100.0 * chg.toDouble() / std::fabs(open.net.toDouble()));
    double cw = chip(cx, subY, arrow + signedMoney(chg) + pct, chg.cents >= 0 ? c.positive : c.negative,
                     chg.cents >= 0 ? c.positiveSoft : c.negativeSoft);
    t.At(since, cx + cw + 8, subY, theme::font(Font::Small), c.textMuted);
    x += widths[0];

    // 2. assets, 3. liabilities
    auto group = [&](bool liab) {
        divider(x);
        double gx = x + kCardPad + 4;
        int n = 0;
        for (auto& rw : rows_) n += rw.liability == liab;
        label(gx, liab ? "LIABILITIES" : "ASSETS", wxString::Format("%d account%s", n, n == 1 ? "" : "s"));
        tf::Money v = liab ? cur.liabs : cur.assets;
        tf::Money d = v - (liab ? open.liabs : open.assets);
        value(gx, theme::money(v, true), sized(16, true), c.text);
        bool good = liab ? d.cents <= 0 : d.cents >= 0;
        wxString ds = signedMoney(d);
        t.At(ds, gx, subY, theme::font(Font::SmallBold), d.isZero() ? c.textMuted : good ? c.positive : c.negative);
        gc.SetFont(theme::font(Font::SmallBold), c.text);
        t.At(since, gx + t.W(ds) + 6, subY, theme::font(Font::Small), c.textMuted);
    };
    group(false);
    x += widths[1];
    group(true);
    x += widths[2];

    // 4. average monthly change over the whole period, with best and worst month
    divider(x);
    double gx = x + kCardPad + 4;
    size_t n = MonthCount();
    tf::Money total = Month(n - 1).net - open.net;
    tf::Money avg(total.cents / static_cast<int64_t>(n));
    int best = 0, worst = 0;
    std::vector<tf::Money> d(n);
    for (size_t i = 0; i < n; ++i) {
        d[i] = Month(i).net - (i == 0 ? open.net : Month(i - 1).net);
        if (d[i] > d[best]) best = static_cast<int>(i);
        if (d[i] < d[worst]) worst = static_cast<int>(i);
    }
    label(gx, "AVG. MONTHLY CHANGE", wxString::Format("%d months", (int)n));
    value(gx, signedMoney(avg), sized(16, true), avg.cents >= 0 ? c.positive : c.negative);
    double sx = gx;
    auto stat = [&](const wxString& lab, int i) {
        t.At(lab, sx, subY, theme::font(Font::Small), c.textMuted);
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        sx += t.W(lab) + 4;
        wxString v = shortMonth(Month(i).monthKey) + " " + signedMoney(d[i], false);
        t.At(v, sx, subY, theme::font(Font::SmallBold), d[i].cents >= 0 ? c.positive : c.negative);
        gc.SetFont(theme::font(Font::SmallBold), c.text);
        sx += t.W(v) + 14;
    };
    stat("Best", best);
    stat("Worst", worst);
}

void NetWorthReport::DrawChart(wxGraphicsContext& gc, const wxRect& r) {
    auto& c = colors();
    Tx t{gc};
    card(gc, r);
    size_t n = MonthCount();

    // header: title + legend chips (assets / liabilities toggle)
    t.At("Net worth over time", r.x + kCardPad, r.y + 16, theme::font(Font::BodyBold), c.text);
    gc.SetFont(theme::font(Font::BodyBold), c.text);
    double tw = t.W("Net worth over time");
    t.At("Bar = assets, red cap = liabilities owed, line = net worth at each month end", r.x + kCardPad + tw + 12, r.y + 17, theme::font(Font::Small), c.textMuted);

    const wxColour assetCol = theme::blend(c.accent, c.surface, 0.80);
    const wxColour assetSel = theme::blend(c.accent, c.surface, 0.66);
    const wxColour liabCol = theme::blend(c.negative, c.surface, 0.42);
    chipRects_.assign(2, wxRect());
    {
        double right = r.GetRight() - kCardPad;
        gc.SetFont(theme::font(Font::Small), c.text);
        struct Item { wxString label; int chip; };
        Item items[3] = {{"Liabilities", 1}, {"Assets", 0}, {"Net worth", -1}};
        double y = r.y + 14;
        for (auto& it : items) {
            double w = t.W(it.label) + 30;
            double x0 = right - w;
            bool on = it.chip < 0 || (it.chip == 0 ? showAssets_ : showLiabs_);
            if (it.chip >= 0) {
                chipRects_[it.chip] = wxRect((int)x0, (int)y - 2, (int)w, 24);
                if (hoverChip_ == it.chip) {
                    gc.SetPen(wxPen(c.borderStrong));
                    gc.SetBrush(wxBrush(c.surfaceAlt));
                    gc.DrawRoundedRectangle(x0 + 0.5, y - 2 + 0.5, w - 1, 23, 4);
                }
            }
            double sx = x0 + 9, sy = y + 10;
            if (it.chip < 0) {
                gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c.accent).Width(2.5)));
                gc.StrokeLine(sx - 1, sy, sx + 11, sy);
                gc.SetBrush(wxBrush(c.surface));
                gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c.accent).Width(2)));
                gc.DrawEllipse(sx + 2, sy - 3, 6, 6);
            } else {
                wxColour sw = it.chip == 0 ? assetSel : liabCol;
                gc.SetPen(on ? *wxTRANSPARENT_PEN : wxPen(c.borderStrong));
                gc.SetBrush(on ? wxBrush(sw) : *wxTRANSPARENT_BRUSH);
                gc.DrawRoundedRectangle(sx, sy - 5, 10, 10, 2);
            }
            t.At(it.label, x0 + 25, y + 1, theme::font(Font::Small), on ? c.text : c.textFaint);
            right = x0 - 6;
        }
    }

    // scale
    double maxV = 0, minV = 0;
    for (size_t i = 0; i < n; ++i) {
        auto& m = Month(i);
        maxV = std::max(maxV, m.net.toDouble());
        if (showAssets_) maxV = std::max(maxV, m.assets.toDouble());
        else if (showLiabs_) maxV = std::max(maxV, m.liabs.toDouble());
        minV = std::min(minV, m.net.toDouble());
    }
    double step = niceStep((maxV - minV) * 1.06);
    double lo = std::floor(minV / step) * step, hi = std::ceil(maxV * 1.06 / step) * step;
    if (hi <= lo) hi = lo + step;
    Plot p{r.x + kCardPad + 52.0, r.y + 60.0, 0, 0, lo, hi, 0};
    p.w = r.GetRight() - kCardPad - p.x;
    p.h = r.GetBottom() - 34.0 - p.y;
    p.slot = p.w / std::max<size_t>(1, n);
    plot_ = p;

    double bw = std::min(46.0, p.slot * 0.42);
    // selection + hover bands
    auto band = [&](int i, const wxColour& col) {
        if (i < 0 || i >= (int)n) return;
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.SetBrush(wxBrush(col));
        gc.DrawRoundedRectangle(p.x + p.slot * i + 3, p.y - 8, p.slot - 6, p.h + 8 + 28, 6);
    };
    if (hoverMonth_ != sel_) band(hoverMonth_, c.surfaceAlt);
    band(sel_, theme::blend(c.accentSoft, c.surface, 0.35));

    // gridlines + y labels
    for (double v = lo; v <= hi + step / 2; v += step) {
        double y = std::round(p.Y(v)) + 0.5;
        gc.SetPen(wxPen(std::fabs(v) < step / 2 ? c.borderStrong : theme::blend(c.border, c.surface, 0.35), 1));
        gc.StrokeLine(p.x, y, p.x + p.w, y);
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        double h = t.H();
        t.Right(axisLabel(v), p.x - 10, y - h / 2, theme::font(Font::Small), c.textMuted);
    }

    // bars: assets (light), with the liability slice carved off the top so the boundary is net worth
    for (size_t i = 0; i < n; ++i) {
        auto& m = Month(i);
        double x = p.X(i) - bw / 2, base = p.Y(std::max(0.0, lo));
        bool selected = (int)i == sel_;
        if (showAssets_) {
            double top = p.Y(m.assets.toDouble());
            topRoundedBar(gc, x, top, bw, base - top, 3, selected ? assetSel : assetCol);
            if (showLiabs_ && m.liabs.cents > 0) {
                double nt = p.Y(m.net.toDouble());
                topRoundedBar(gc, x, top, bw, std::max(1.5, nt - top), 3, liabCol);
            }
        } else if (showLiabs_) {
            double top = p.Y(m.liabs.toDouble());
            topRoundedBar(gc, x, top, bw, base - top, 3, liabCol);
        }
    }

    // net worth line
    auto line = gc.CreatePath();
    for (size_t i = 0; i < n; ++i) {
        double x = p.X(i), y = p.Y(Month(i).net.toDouble());
        if (i == 0) line.MoveToPoint(x, y);
        else line.AddLineToPoint(x, y);
    }
    gc.SetBrush(*wxTRANSPARENT_BRUSH);
    gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c.accent).Width(2.5).Join(wxJOIN_ROUND).Cap(wxCAP_ROUND)));
    gc.StrokePath(line);
    for (size_t i = 0; i < n; ++i) {
        double x = p.X(i), y = p.Y(Month(i).net.toDouble());
        if ((int)i == sel_ || (int)i == hoverMonth_) {
            gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c.surface).Width(2.5)));
            gc.SetBrush(wxBrush(c.accent));
            gc.DrawEllipse(x - 6, y - 6, 12, 12);
        } else {
            gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c.accent).Width(2)));
            gc.SetBrush(wxBrush(c.surface));
            gc.DrawEllipse(x - 3.5, y - 3.5, 7, 7);
        }
    }

    // callout on the selected month
    if (sel_ >= 0 && sel_ < (int)n && hoverMonth_ < 0) {
        auto& m = Month(sel_);
        double x = p.X(sel_);
        double top = p.Y(m.net.toDouble());
        if (showAssets_) top = std::min(top, p.Y(m.assets.toDouble()));
        wxString s = theme::money(m.net, true);
        gc.SetFont(theme::font(Font::SmallBold), c.accentText);
        double w = t.W(s) + 16, h = t.H(s) + 6;
        double bx = std::clamp(x - w / 2, p.x, p.x + p.w - w), by = std::max(p.y - 6, top - 10 - h);
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.SetBrush(wxBrush(c.accent));
        gc.DrawRoundedRectangle(bx, by, w, h, 4);
        gc.DrawText(s, bx + 8, by + 3);
    }

    // x labels
    for (size_t i = 0; i < n; ++i) {
        bool s = (int)i == sel_;
        wxString lab = shortMonth(Month(i).monthKey);
        if (Month(i).monthKey % 100 == 1 || i == 0) lab += wxString::Format(" %d", Month(i).monthKey / 100);
        t.Center(lab, p.X(i), p.y + p.h + 9, theme::font(s ? Font::SmallBold : Font::Small), s ? c.text : c.textMuted);
    }
}

void NetWorthReport::DrawTooltip(wxGraphicsContext& gc, size_t i) {
    auto& c = colors();
    Tx t{gc};
    auto& m = Month(i);
    const Col& prev = i == 0 ? cols_.front() : Month(i - 1);
    tf::Money d = m.net - prev.net;
    struct Line { wxString k, v; wxColour col; bool bold; };
    Line lines[4] = {{"Net worth", theme::money(m.net, true), c.text, true},
                     {"Assets", theme::money(m.assets, true), c.text, false},
                     {"Liabilities", theme::money(m.liabs, true), c.text, false},
                     {"vs. " + (i == 0 ? (openIsBook_ ? wxString("opening") : AsOfLabel(prev, false)) : shortMonth(prev.monthKey)), signedMoney(d), theme::amountColour(d), true}};
    double w = 220, h = 14 + 20 + 4 * 21 + 8;
    double bw = std::min(46.0, plot_.slot * 0.42);
    double x = plot_.X(i) + bw / 2 + 12;
    if (x + w > plot_.x + plot_.w) x = plot_.X(i) - bw / 2 - 12 - w;
    double y = plot_.y + 4;
    gc.SetPen(*wxTRANSPARENT_PEN);
    for (int k = 3; k >= 1; --k) {
        gc.SetBrush(wxBrush(wxColour(16, 24, 40, 10)));
        gc.DrawRoundedRectangle(x - k + 1, y - k + 3, w + 2 * k - 2, h + 2 * k - 2, 8 + k);
    }
    gc.SetPen(wxPen(c.border));
    gc.SetBrush(wxBrush(c.surface));
    gc.DrawRoundedRectangle(x, y, w, h, 7);
    t.At(AsOfLabel(m, true), x + 14, y + 12, theme::font(Font::SmallBold), c.text);
    double ly = y + 14 + 22;
    for (int k = 0; k < 4; ++k) {
        if (k == 3) {
            gc.SetPen(wxPen(c.border));
            gc.StrokeLine(x + 14, ly - 3, x + w - 14, ly - 3);
        }
        if (k == 1 || k == 2) {
            gc.SetPen(*wxTRANSPARENT_PEN);
            gc.SetBrush(wxBrush(k == 1 ? theme::blend(c.accent, c.surface, 0.66) : theme::blend(c.negative, c.surface, 0.42)));
            gc.DrawRoundedRectangle(x + 14, ly + 5, 8, 8, 2);
        }
        double lx = x + 14 + ((k == 1 || k == 2) ? 14 : 0);
        t.At(lines[k].k, lx, ly + 1, theme::font(Font::Small), c.textMuted);
        t.Right(lines[k].v, x + w - 14, ly + 1, theme::font(lines[k].bold ? Font::SmallBold : Font::Small), lines[k].col);
        ly += 21;
    }
}

void NetWorthReport::DrawTable(wxGraphicsContext& gc, const wxRect& r) {
    auto& c = colors();
    Tx t{gc};
    card(gc, r);
    rowRects_.clear();
    colRects_.clear();
    t.At("Month-end balances", r.x + kCardPad, r.y + 16, theme::font(Font::BodyBold), c.text);
    t.Right("Liabilities shown as amount owed  " + wxString(L"\x00B7") + "  click an account to open its register", r.GetRight() - kCardPad, r.y + 17,
            theme::font(Font::Small), c.textFaint);

    size_t ncols = cols_.size() + 1;  // opening + months + change
    double labelW = 200;
    double nx = r.x + kCardPad + labelW, right = r.GetRight() - kCardPad;
    double colW = (right - nx) / (ncols - 1 + 1.3);  // the change column is a little wider
    double hy = r.y + kTableHead;
    int nLines = (TableHeight() - kTableHead - kColHead - 10) / kRowH;
    double bodyBottom = hy + kColHead + nLines * kRowH;

    // selected month column band
    if (sel_ >= 0) {
        double bx = nx + colW * (sel_ + 1);
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.SetBrush(wxBrush(theme::blend(c.accentSoft, c.surface, 0.35)));
        gc.DrawRoundedRectangle(bx + 2, hy, colW - 2, bodyBottom - hy + 4, 5);
    }
    // header
    auto cellRight = [&](size_t col) { return col == ncols - 1 ? right - 2 : nx + colW * (col + 1) - 10; };
    t.At("Account", r.x + kCardPad, hy + 6, theme::font(Font::SmallBold), c.textMuted);
    for (size_t col = 0; col < ncols; ++col) {
        bool isChange = col == ncols - 1;
        bool selected = (int)col == sel_ + 1;
        wxString lab = isChange ? wxString("Change") : ColLabel(col);
        t.Right(lab, cellRight(col), hy + 6, theme::font(Font::SmallBold), selected ? c.accent : c.textMuted);
        if (col >= 1 && !isChange) colRects_.push_back({wxRect((int)(nx + colW * col), (int)hy, (int)colW, kColHead), (int)col - 1});
    }
    gc.SetPen(wxPen(c.border));
    gc.StrokeLine(r.x + kCardPad, hy + kColHead - 0.5, right, hy + kColHead - 0.5);
    // separator before the change column
    double sepX = nx + colW * (ncols - 1) + 2;
    gc.StrokeLine(sepX, hy + 4, sepX, bodyBottom);

    double y = hy + kColHead;
    auto vText = [&](size_t col, const wxString& s, const wxFont& f, const wxColour& col_) {
        gc.SetFont(f, col_);
        double h = t.H(s);
        t.Right(s, cellRight(col), y + (kRowH - h) / 2, f, col_);
    };
    auto rowValues = [&](auto get, const wxFont& f, bool liabSense, bool faintZero) {
        for (size_t col = 0; col + 1 < ncols; ++col) {
            tf::Money v = get(cols_[col]);
            vText(col, theme::money(v), f, faintZero && v.isZero() ? c.textFaint : c.text);
        }
        tf::Money d = get(cols_.back()) - get(cols_.front());
        bool good = liabSense ? d.cents <= 0 : d.cents >= 0;
        vText(ncols - 1, signedMoney(d, false), f, d.isZero() ? c.textFaint : good ? c.positive : c.negative);
    };
    auto label = [&](const wxString& s, double indent, const wxFont& f, const wxColour& col) {
        gc.SetFont(f, col);
        double h = t.H(s);
        t.At(s, r.x + kCardPad + indent, y + (kRowH - h) / 2, f, col);
        return t.W(s);
    };

    auto groupBlock = [&](bool liab) {
        bool any = false;
        for (auto& rw : rows_) any |= rw.liability == liab;
        if (!any) return;
        label(liab ? "Liabilities" : "Assets", 0, theme::font(Font::BodyBold), c.text);
        rowValues([&](const Col& cl) { return liab ? cl.liabs : cl.assets; }, theme::font(Font::NumericBold), liab, false);
        y += kRowH;
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].liability != liab) continue;
            wxRect rowRect((int)r.x + 8, (int)y, r.width - 16, kRowH);
            rowRects_.push_back({rowRect, (int)i});
            if (hoverRow_ == (int)i) {
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.SetBrush(wxBrush(theme::blend(c.rowHover, c.surface, 0.0)));
                gc.DrawRoundedRectangle(rowRect.x, rowRect.y + 1, rowRect.width, rowRect.height - 2, 4);
            }
            double w = label(rows_[i].name, 16, theme::font(Font::Body), hoverRow_ == (int)i ? c.accent : c.text);
            if (!rows_[i].hint.empty()) label(rows_[i].hint, 16 + w + 8, theme::font(Font::Small), c.textFaint);
            rowValues([&](const Col& cl) { return cl.bal[i]; }, theme::font(Font::Numeric), liab, true);
            y += kRowH;
        }
    };
    groupBlock(false);
    groupBlock(true);

    // net worth
    gc.SetPen(wxPen(c.borderStrong));
    gc.StrokeLine(r.x + kCardPad, y + 0.5, right, y + 0.5);
    label("Net worth", 0, theme::font(Font::BodyBold), c.text);
    rowValues([](const Col& cl) { return cl.net; }, theme::font(Font::NumericBold), false, false);
    y += kRowH;
    // roll-forward: how each month's change in net worth arose (ties to the net worth row)
    y += 4;
    auto flowRow = [&](const wxString& name, auto get, int sign, bool total) {
        if (total) {
            gc.SetPen(wxPen(c.border));
            gc.StrokeLine(r.x + kCardPad, y + 0.5, right, y + 0.5);
        }
        label(name, total ? 0 : 16, theme::font(total ? Font::SmallBold : Font::Small), total ? c.text : c.textMuted);
        vText(0, wxString(L"\x2014"), theme::font(Font::Small), c.textFaint);
        tf::Money sum;
        for (size_t col = 1; col + 1 < ncols; ++col) {
            tf::Money v = get(cols_[col]);
            sum += v;
            tf::Money shown(v.cents * sign);
            wxColour colr = total ? (v.isZero() ? c.textFaint : theme::amountColour(v)) : v.isZero() ? c.textFaint : c.textMuted;
            vText(col, signedMoney(shown, false), theme::font(total ? Font::SmallBold : Font::Small), colr);
        }
        tf::Money shown(sum.cents * sign);
        wxColour colr = total ? theme::amountColour(sum) : c.textMuted;
        vText(ncols - 1, signedMoney(shown, false), theme::font(Font::SmallBold), colr);
        y += kRowH;
    };
    flowRow(hasTaxes_ ? "Income (gross pay, interest, other)" : "Income", [](const Col& cl) { return cl.income; }, 1, false);
    if (hasTaxes_) flowRow("Taxes withheld and paid", [](const Col& cl) { return cl.taxes; }, -1, false);
    flowRow(hasTaxes_ ? "Expenses (excluding taxes)" : "Expenses", [](const Col& cl) { return cl.expense; }, -1, false);
    if (hasEquity_) flowRow("Opening balances and equity", [](const Col& cl) { return cl.equity; }, 1, false);
    if (hasMarket_) flowRow("Investment gains, unrealized", [](const Col& cl) { return cl.market; }, 1, false);
    flowRow("Change in net worth", [](const Col& cl) { return cl.income - cl.taxes - cl.expense + cl.equity + cl.market; }, 1, true);
}

void NetWorthReport::OnMotion(wxMouseEvent& e) {
    wxPoint pt = e.GetPosition();
    int month = -1, row = -1, chip = -1;
    bool hand = false;
    if (MonthCount() > 0 && pt.x >= plot_.x && pt.x < plot_.x + plot_.w && pt.y >= plot_.y - 12 && pt.y <= plot_.y + plot_.h + 28) {
        month = std::clamp(static_cast<int>((pt.x - plot_.x) / plot_.slot), 0, (int)MonthCount() - 1);
        hand = true;
    }
    for (auto& [rc, i] : rowRects_)
        if (rc.Contains(pt)) row = i, hand = true;
    for (auto& [rc, i] : colRects_)
        if (rc.Contains(pt)) hand = true;
    for (size_t i = 0; i < chipRects_.size(); ++i)
        if (chipRects_[i].Contains(pt)) chip = (int)i, hand = true;
    SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
    if (month != hoverMonth_ || row != hoverRow_ || chip != hoverChip_) {
        hoverMonth_ = month;
        hoverRow_ = row;
        hoverChip_ = chip;
        Refresh();
    }
}

void NetWorthReport::OnLeave(wxMouseEvent&) {
    if (hoverMonth_ >= 0 || hoverRow_ >= 0 || hoverChip_ >= 0) {
        hoverMonth_ = hoverRow_ = hoverChip_ = -1;
        Refresh();
    }
}

void NetWorthReport::OnLeftDown(wxMouseEvent& e) {
    SetFocus();
    wxPoint pt = e.GetPosition();
    for (size_t i = 0; i < chipRects_.size(); ++i) {
        if (!chipRects_[i].Contains(pt)) continue;
        (i == 0 ? showAssets_ : showLiabs_) = !(i == 0 ? showAssets_ : showLiabs_);
        Refresh();
        return;
    }
    if (hoverMonth_ >= 0) {
        sel_ = hoverMonth_;
        Refresh();
        return;
    }
    for (auto& [rc, i] : colRects_) {
        if (!rc.Contains(pt)) continue;
        sel_ = i;
        Refresh();
        return;
    }
    for (auto& [rc, i] : rowRects_) {
        if (!rc.Contains(pt)) continue;
        if (ctx_.navigate) ctx_.navigate(NavRequest{ViewId::Register, rows_[i].id, {}});
        return;
    }
}

void NetWorthReport::OnKey(wxKeyEvent& e) {
    int n = static_cast<int>(MonthCount());
    if (n == 0) return e.Skip();
    switch (e.GetKeyCode()) {
        case WXK_LEFT: sel_ = std::max(0, sel_ - 1); break;
        case WXK_RIGHT: sel_ = std::min(n - 1, sel_ + 1); break;
        case WXK_HOME: sel_ = 0; break;
        case WXK_END: sel_ = n - 1; break;
        default: e.Skip(); return;
    }
    Refresh();
}

void NetWorthReport::ExportCsv() {
    if (cols_.size() < 2) return;
    wxFileDialog dlg(this, "Export net worth", "", "net-worth.csv", "CSV files (*.csv)|*.csv", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    wxString out = "Account";
    for (size_t i = 0; i < cols_.size(); ++i)
        out += "," + theme::u8(cols_[i].asOf.iso()) + (i == 0 ? (openIsBook_ ? " opening" : " brought forward") : "");
    out += ",Change\n";
    auto line = [&](const wxString& name, auto get) {
        out += csvQuote(name);
        for (auto& cl : cols_) out += "," + theme::u8(get(cl).toPlain());
        out += "," + theme::u8((get(cols_.back()) - get(cols_.front())).toPlain()) + "\n";
    };
    for (int liab = 0; liab < 2; ++liab) {
        bool any = false;
        for (auto& rw : rows_) any |= rw.liability == (liab == 1);
        if (!any) continue;
        line(liab ? "Liabilities" : "Assets", [&](const Col& cl) { return liab ? cl.liabs : cl.assets; });
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].liability == (liab == 1)) line(rows_[i].name, [&](const Col& cl) { return cl.bal[i]; });
    }
    line("Net worth", [](const Col& cl) { return cl.net; });
    // roll-forward rows: movement during each month (blank for the opening column), period total
    auto flow = [&](const wxString& name, auto get) {
        out += csvQuote(name) + ",";
        tf::Money sum;
        for (size_t i = 1; i < cols_.size(); ++i) {
            sum += get(cols_[i]);
            out += "," + theme::u8(get(cols_[i]).toPlain());
        }
        out += "," + theme::u8(sum.toPlain()) + "\n";
    };
    flow("Income", [](const Col& cl) { return cl.income; });
    if (hasTaxes_) flow("Taxes", [](const Col& cl) { return tf::Money(-cl.taxes.cents); });
    flow(hasTaxes_ ? "Expenses excluding taxes" : "Expenses", [](const Col& cl) { return tf::Money(-cl.expense.cents); });
    if (hasEquity_) flow("Opening balances and equity", [](const Col& cl) { return cl.equity; });
    if (hasMarket_) flow("Investment gains, unrealized", [](const Col& cl) { return cl.market; });
    flow("Change in net worth", [](const Col& cl) { return cl.income - cl.taxes - cl.expense + cl.equity + cl.market; });
    wxFFile f(dlg.GetPath(), "wb");
    auto utf8 = out.utf8_str();
    bool ok = f.IsOpened() && f.Write(utf8.data(), utf8.length()) == utf8.length();
    if (ctx_.setStatus) ctx_.setStatus(ok ? "Exported net worth to " + dlg.GetPath() : "Could not write " + dlg.GetPath());
}
