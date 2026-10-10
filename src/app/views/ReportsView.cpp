#include "Export.h"
#include "Reports.h"
#include "views/ReportsView.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "Invest.h"
#include "Widgets.h"
#include "views/SpendingReport.h"
#include "views/NetWorthReport.h"

using theme::colors;
using theme::Font;

namespace {
constexpr double kPi = 3.14159265358979323846;

// "Nice" axis step for a max value (1/2/5 x 10^n), ~5 ticks.
double niceStep(double maxV) {
    if (maxV <= 0) return 1;
    double raw = maxV / 5;
    double mag = std::pow(10, std::floor(std::log10(raw)));
    double n = raw / mag;
    double step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 5 ? 5 : 10;
    return step * mag;
}

wxString axisLabel(double v) {
    double a = std::fabs(v);
    wxString s;
    if (a >= 1000) s = wxString::Format("$%gk", std::round(a / 100) / 10);
    else s = wxString::Format("$%g", a);
    return v < 0 ? "-" + s : s;
}

}  // namespace

class ChartCanvas : public wxWindow {
public:
    ChartCanvas(wxWindow* parent, AppContext& ctx) : wxWindow(parent, wxID_ANY), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ChartCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }

    void Load(ReportsView::Kind k) {
        kind_ = k;
        tf::Date last = ctx_.ledger->lastTransactionDate();
        tf::Date first = ctx_.ledger->firstTransactionDate();
        if (!last.valid()) last = first = ctx_.screenshotMode ? ctx_.today : tf::Date::today();
        toKey_ = last.monthKey();
        fromKey_ = std::max(first.monthKey(), tf::monthKeyAdd(toKey_, -11));
        // spending by top-level expense group
        spending_.clear();
        auto act = ctx_.ledger->activity(tf::Date(fromKey_ * 100 + 1), tf::Date(toKey_ * 100 + 31));
        std::map<tf::Id, tf::Money> byGroup;
        tf::Id expRoot = tf::kNoId;
        if (auto e = ctx_.ledger->findAccount("Expenses")) expRoot = e->id;
        for (auto& [id, m] : act) {
            auto a = ctx_.ledger->account(id);
            if (!a || a->type != tf::AccountType::Expense) continue;
            tf::Id g = id;
            while (true) {
                auto ga = ctx_.ledger->account(g);
                if (!ga || ga->parentId == expRoot || ga->parentId == tf::kNoId) break;
                g = ga->parentId;
            }
            byGroup[g] += m;
        }
        for (auto& [id, m] : byGroup) {
            if (m.cents <= 0) continue;
            spending_.push_back({theme::u8(ctx_.ledger->account(id)->name), m});
        }
        std::sort(spending_.begin(), spending_.end(), [](auto& a, auto& b) { return a.second > b.second; });
        months_ = ctx_.ledger->incomeExpenseByMonth(fromKey_, toKey_);
        netWorth_ = ctx_.ledger->netWorthByMonth(fromKey_, toKey_);
        for (auto& [k, m] : netWorth_) m += tf::unrealizedGain(*ctx_.ledger, tf::Date(k * 100 + 1).lastOfMonth());  // at market
        Refresh();
    }

    wxString PeriodLabel() const {
        return theme::u8(tf::monthKeyLabel(fromKey_)) + wxString(L" \x2013 ") + theme::u8(tf::monthKeyLabel(toKey_));
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        wxRect card(theme::kPadLarge, theme::kPad, sz.x - 2 * theme::kPadLarge, sz.y - theme::kPad - theme::kPadLarge);
        theme::fillRoundRect(dc, card, theme::kRadius + 2, c.surface, c.border);
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        wxRect inner = card.Deflate(28, 24);
        switch (kind_) {
            case ReportsView::Kind::Spending: DrawSpending(*gc, inner); break;
            case ReportsView::Kind::IncomeExpense: DrawIncomeExpense(*gc, inner); break;
            case ReportsView::Kind::NetWorth: DrawNetWorth(*gc, inner); break;
        }
    }

    void Title(wxGraphicsContext& gc, const wxRect& r, const wxString& title, const wxString& big, const wxString& sub) {
        auto& c = colors();
        gc.SetFont(theme::font(Font::SmallBold), c.textMuted);
        gc.DrawText(theme::upper(title), r.x, r.y);
        gc.SetFont(theme::font(Font::Big), c.text);
        gc.DrawText(big, r.x, r.y + 20);
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        gc.DrawText(sub, r.x, r.y + 56);
    }

    void DrawSpending(wxGraphicsContext& gc, const wxRect& r) {
        auto& c = colors();
        tf::Money total;
        for (auto& s : spending_) total += s.second;
        Title(gc, r, "Spending by category", theme::money(total, true), PeriodLabel() + wxString::Format(wxString::FromUTF8("  \xE2\x80\xA2" "  %d categories"), (int)spending_.size()));
        if (spending_.empty() || total.isZero()) return;
        // donut on the left
        double cx = r.x + 170, cy = r.y + 100 + (r.height - 100) / 2.0, R = std::min(150.0, (r.height - 120) / 2.0), Rin = R * 0.62;
        double a0 = -kPi / 2;
        for (size_t i = 0; i < spending_.size(); ++i) {
            double frac = spending_[i].second.toDouble() / total.toDouble();
            double a1 = a0 + frac * 2 * kPi;
            auto path = gc.CreatePath();
            path.AddArc(cx, cy, R, a0, a1, true);
            path.AddArc(cx, cy, Rin, a1, a0, false);
            path.CloseSubpath();
            gc.SetBrush(wxBrush(c.chart[std::min<size_t>(i, 7)]));
            gc.SetPen(wxPen(c.surface, 2));
            gc.DrawPath(path);
            a0 = a1;
        }
        gc.SetFont(theme::font(Font::SmallBold), c.textMuted);
        double tw, th;
        gc.GetTextExtent("TOTAL", &tw, &th);
        gc.DrawText("TOTAL", cx - tw / 2, cy - th - 2);
        gc.SetFont(theme::font(Font::BodyBold), c.text);
        auto tot = theme::money(total, true);
        gc.GetTextExtent(tot, &tw, &th);
        gc.DrawText(tot, cx - tw / 2, cy + 2);

        // ranked bars on the right
        int left = r.x + 380, right = r.GetRight();
        int labelW = 160, amountW = 150;
        int barX = left + labelW, barMax = right - amountW - barX;
        int rowH = std::min(34, std::max(22, (r.height - 100) / std::max<int>(1, (int)spending_.size())));
        int y = r.y + 100;
        double maxV = spending_.front().second.toDouble();
        for (size_t i = 0; i < spending_.size() && y + rowH <= r.GetBottom() + 4; ++i) {
            auto& [name, m] = spending_[i];
            gc.SetFont(theme::font(Font::Body), c.text);
            gc.DrawText(name, left, y + (rowH - 18) / 2.0);
            double w = std::max(2.0, barMax * m.toDouble() / maxV);
            gc.SetBrush(wxBrush(c.chart[std::min<size_t>(i, 7)]));
            gc.SetPen(*wxTRANSPARENT_PEN);
            gc.DrawRoundedRectangle(barX, y + rowH / 2.0 - 8, w, 16, 4);
            gc.SetFont(theme::font(Font::NumericBold), c.text);
            wxString amt = theme::money(m, true);
            double aw, ah;
            gc.GetTextExtent(amt, &aw, &ah);
            gc.DrawText(amt, right - 52 - aw, y + (rowH - ah) / 2);
            gc.SetFont(theme::font(Font::Small), c.textMuted);
            wxString pct = wxString::Format("%.0f%%", 100.0 * m.toDouble() / total.toDouble());
            gc.GetTextExtent(pct, &aw, &ah);
            gc.DrawText(pct, right - aw, y + (rowH - ah) / 2);
            y += rowH;
        }
    }

    // plot frame with y gridlines; returns (x0, y0, w, h) and scale
    struct Plot {
        double x, y, w, h, minV, maxV;
        double Y(double v) const { return y + h - (v - minV) / (maxV - minV) * h; }
    };
    Plot Axes(wxGraphicsContext& gc, const wxRect& r, double minV, double maxV) {
        auto& c = colors();
        double step = niceStep(std::max(std::fabs(maxV), std::fabs(minV)));
        double lo = std::floor(minV / step) * step, hi = std::ceil(maxV / step) * step;
        if (hi <= lo) hi = lo + step;
        Plot p{r.x + 64.0, r.y + 96.0, r.width - 64.0, r.height - 96.0 - 28.0, lo, hi};
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        for (double v = lo; v <= hi + step / 2; v += step) {
            double y = p.Y(v);
            gc.SetPen(wxPen(v == 0 ? c.borderStrong : theme::blend(c.border, c.surface, 0.3), 1));
            gc.StrokeLine(p.x, y, p.x + p.w, y);
            wxString s = axisLabel(v);
            double tw, th;
            gc.GetTextExtent(s, &tw, &th);
            gc.DrawText(s, p.x - 10 - tw, y - th / 2);
        }
        return p;
    }

    void MonthLabels(wxGraphicsContext& gc, const Plot& p, size_t n, double slot) {
        auto& c = colors();
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        for (size_t i = 0; i < n; ++i) {
            int key = tf::monthKeyAdd(fromKey_, static_cast<int>(i));
            wxString s = theme::u8(tf::monthKeyLabel(key)).BeforeFirst(' ');
            double tw, th;
            gc.GetTextExtent(s, &tw, &th);
            gc.DrawText(s, p.x + slot * (i + 0.5) - tw / 2, p.y + p.h + 8);
        }
    }

    void Legend(wxGraphicsContext& gc, double x, double y, const std::vector<std::pair<wxString, wxColour>>& items) {
        auto& c = colors();
        gc.SetFont(theme::font(Font::Small), c.textMuted);
        for (auto& [label, col] : items) {
            gc.SetBrush(wxBrush(col));
            gc.SetPen(*wxTRANSPARENT_PEN);
            gc.DrawRoundedRectangle(x, y + 3, 10, 10, 3);
            gc.DrawText(label, x + 16, y);
            double tw, th;
            gc.GetTextExtent(label, &tw, &th);
            x += tw + 36;
        }
    }

    void DrawIncomeExpense(wxGraphicsContext& gc, const wxRect& r) {
        auto& c = colors();
        tf::Money inc, exp;
        double maxV = 0;
        for (auto& m : months_) {
            inc += m.income;
            exp += m.expense;
            maxV = std::max({maxV, m.income.toDouble(), m.expense.toDouble()});
        }
        Title(gc, r, "Income vs expense", "Net " + theme::money(inc - exp, true),
              PeriodLabel() + "  " + wxString::FromUTF8("\xE2\x80\xA2") + "  income " + theme::money(inc, true) + "  " + wxString::FromUTF8("\xE2\x80\xA2") + "  expense " + theme::money(exp, true));
        Legend(gc, r.GetRight() - 220, r.y + 4, {{"Income", c.positive}, {"Expense", c.chart[0]}});
        if (months_.empty()) return;
        auto p = Axes(gc, r, 0, maxV);
        double slot = p.w / months_.size();
        double bw = std::min(28.0, slot * 0.32);
        for (size_t i = 0; i < months_.size(); ++i) {
            double cx = p.x + slot * (i + 0.5);
            auto bar = [&](double x, double v, const wxColour& col) {
                double top = p.Y(v), base = p.Y(0);
                gc.SetBrush(wxBrush(col));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRoundedRectangle(x, top, bw, std::max(1.0, base - top), 3);
            };
            bar(cx - bw - 2, months_[i].income.toDouble(), c.positive);
            bar(cx + 2, months_[i].expense.toDouble(), c.chart[0]);
        }
        MonthLabels(gc, p, months_.size(), slot);
    }

    void DrawNetWorth(wxGraphicsContext& gc, const wxRect& r) {
        auto& c = colors();
        if (netWorth_.empty()) return;
        tf::Money lastV = netWorth_.back().second, firstV = netWorth_.front().second;
        tf::Money change = lastV - firstV;
        Title(gc, r, "Net worth", theme::money(lastV, true),
              PeriodLabel() + wxString::FromUTF8("  \xE2\x80\xA2" "  ") + (change.cents >= 0 ? "+" : "") + theme::money(change, true) + " over the period");
        double minV = 1e18, maxV = -1e18;
        for (auto& [k, v] : netWorth_) {
            minV = std::min(minV, v.toDouble());
            maxV = std::max(maxV, v.toDouble());
        }
        minV = std::min(0.0, minV);
        auto p = Axes(gc, r, minV, maxV * 1.05);
        double slot = p.w / netWorth_.size();
        auto line = gc.CreatePath();
        auto area = gc.CreatePath();
        for (size_t i = 0; i < netWorth_.size(); ++i) {
            double x = p.x + slot * (i + 0.5), y = p.Y(netWorth_[i].second.toDouble());
            if (i == 0) {
                line.MoveToPoint(x, y);
                area.MoveToPoint(x, p.Y(std::max(0.0, p.minV)));
            } else {
                line.AddLineToPoint(x, y);
            }
            area.AddLineToPoint(x, y);
        }
        area.AddLineToPoint(p.x + slot * (netWorth_.size() - 0.5), p.Y(std::max(0.0, p.minV)));
        area.CloseSubpath();
        gc.SetBrush(gc.CreateLinearGradientBrush(0, p.y, 0, p.y + p.h, wxColour(c.chart[0].Red(), c.chart[0].Green(), c.chart[0].Blue(), 70),
                                                 wxColour(c.chart[0].Red(), c.chart[0].Green(), c.chart[0].Blue(), 5)));
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.FillPath(area);
        gc.SetPen(wxPen(c.chart[0], 3));
        gc.SetBrush(*wxTRANSPARENT_BRUSH);
        gc.StrokePath(line);
        for (size_t i = 0; i < netWorth_.size(); ++i) {
            double x = p.x + slot * (i + 0.5), y = p.Y(netWorth_[i].second.toDouble());
            gc.SetBrush(wxBrush(c.surface));
            gc.SetPen(wxPen(c.chart[0], 2));
            gc.DrawEllipse(x - 4, y - 4, 8, 8);
            if (i + 1 == netWorth_.size()) {
                gc.SetFont(theme::font(Font::SmallBold), c.text);
                auto s = theme::money(netWorth_[i].second, true);
                double tw, th;
                gc.GetTextExtent(s, &tw, &th);
                gc.DrawText(s, x - tw / 2, y - th - 10);
            }
        }
        MonthLabels(gc, p, netWorth_.size(), slot);
    }

    AppContext& ctx_;
    ReportsView::Kind kind_ = ReportsView::Kind::Spending;
    int fromKey_ = 0, toKey_ = 0;
    std::vector<std::pair<wxString, tf::Money>> spending_;
    std::vector<tf::MonthTotals> months_;
    std::vector<std::pair<int, tf::Money>> netWorth_;
};

ReportsView::ReportsView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Reports");
    seg_ = new SegmentedControl(header_, {"Spending", "Income vs Expense", "Net Worth"});
    seg_->onChange = [this](int i) { SetKind(static_cast<Kind>(i)); };
    header_->Right()->Add(seg_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new ChartCanvas(this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    spending_ = new SpendingReport(this, ctx);
    spending_->onChanged = [this] {
        if (kind_ == Kind::Spending) header_->SetSubtitle(spending_->PeriodLabel());
    };
    s->Add(spending_, 1, wxEXPAND);
    netWorth_ = new NetWorthReport(this, ctx);
    netWorth_->onPeriodChanged = [this] {
        if (kind_ == Kind::NetWorth) header_->SetSubtitle(netWorth_->PeriodLabel());
    };
    netWorth_->Hide();
    s->Add(netWorth_, 1, wxEXPAND);
    SetSizer(s);
}

void ReportsView::SetKind(Kind k) {
    kind_ = k;
    seg_->SetSelection(static_cast<int>(k));
    bool spending = k == Kind::Spending;
    bool nw = k == Kind::NetWorth;
    canvas_->Show(!spending && !nw);
    spending_->Show(spending);
    netWorth_->Show(nw);
    Layout();
    if (spending) {
        spending_->Load();
        header_->SetSubtitle(spending_->PeriodLabel());
    } else if (nw) {
        netWorth_->Load();
        header_->SetSubtitle(netWorth_->PeriodLabel());
    } else {
        canvas_->Load(k);
        header_->SetSubtitle(canvas_->PeriodLabel());
    }
}

void ReportsView::Reload() { SetKind(kind_); }

bool ReportsView::ApplyState(const wxString& state) {
    if (state.empty() || state == "default" || state == "spending") SetKind(Kind::Spending);
    else if (state == "spending_month" || state == "spending_3m" || state == "spending_12m") {
        SetKind(Kind::Spending);
        spending_->SetPeriod(state == "spending_month" ? SpendingReport::Period::ThisMonth
                             : state == "spending_3m"  ? SpendingReport::Period::ThreeMonths
                                                       : SpendingReport::Period::TwelveMonths);
    }
    else if (state == "spending_all") {
        SetKind(Kind::Spending);
        spending_->SetAllExpenses(true);
    }
    else if (state == "income_expense") SetKind(Kind::IncomeExpense);
    else if (state == "networth") SetKind(Kind::NetWorth);
    else return false;
    return true;
}

bool ReportsView::BuildExportDoc(tf::TableDoc& out) const {
    tf::ReportKind k = kind_ == Kind::Spending ? tf::ReportKind::ExpenseDonut
                     : kind_ == Kind::IncomeExpense ? tf::ReportKind::IncomeExpenseChart : tf::ReportKind::NetWorthChart;
    tf::Date today = ctx_.screenshotMode && ctx_.today.valid() ? ctx_.today : tf::Date::today();
    out = tf::docFromReport(*ctx_.ledger, tf::buildReport(*ctx_.ledger, tf::defaultReportSpec(k), today));
    return true;
}
