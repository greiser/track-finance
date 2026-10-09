#include "views/ReportDraw.h"

#include <wx/brush.h>
#include <wx/brush.h>
#include <wx/graphics.h>
#include <wx/pen.h>
#include <wx/pen.h>

#include <algorithm>
#include <cmath>

#include "Theme.h"

using theme::colors;
using theme::Font;

namespace rdraw {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

wxString money(tf::Money m) {
    wxString s = theme::money(m.abs());
    return m.cents < 0 ? wxString(L"\x2212") + s : s;
}

wxString signedMoney(tf::Money m) {
    if (m.cents > 0) return "+" + theme::money(m);
    return money(m);
}

wxString percent(double v, int decimals) {
    wxString s = wxString::Format("%.*f%%", decimals, std::fabs(v));
    if (v < 0 && std::fabs(v) >= 0.5 * std::pow(10.0, -decimals)) s = wxString(L"\x2212") + s;
    return s;
}

wxString axisLabel(double v) {
    double a = std::fabs(v);
    wxString s = a >= 1000 ? wxString::Format("$%gk", std::round(a / 100) / 10) : wxString::Format("$%g", a);
    return v < 0 ? wxString(L"\x2212") + s : s;
}

double niceStep(double range) {
    if (range <= 0) return 1;
    double raw = range / 4;
    double mag = std::pow(10, std::floor(std::log10(raw)));
    double n = raw / mag;
    double step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 2.5 ? 2.5 : n <= 5 ? 5 : 10;
    return step * mag;
}

double Tx::W(const wxString& s) const {
    double w, h;
    gc.GetTextExtent(s, &w, &h);
    return w;
}
double Tx::H(const wxString& s) const {
    double w, h;
    gc.GetTextExtent(s, &w, &h);
    return h;
}
void Tx::At(const wxString& s, double x, double y, const wxFont& f, const wxColour& c) const {
    gc.SetFont(f, c);
    gc.DrawText(s, x, y);
}
void Tx::Right(const wxString& s, double right, double y, const wxFont& f, const wxColour& c) const {
    gc.SetFont(f, c);
    gc.DrawText(s, right - W(s), y);
}
void Tx::Center(const wxString& s, double cx, double y, const wxFont& f, const wxColour& c) const {
    gc.SetFont(f, c);
    gc.DrawText(s, cx - W(s) / 2, y);
}
void Tx::Fit(const wxString& s, double x, double y, double width, const wxFont& f, const wxColour& c) const {
    gc.SetFont(f, c);
    if (W(s) <= width) {
        gc.DrawText(s, x, y);
        return;
    }
    wxString t = s;
    const wxString ell = wxString(L"\x2026");
    while (!t.empty() && W(t + ell) > width) t.RemoveLast();
    gc.DrawText(t + ell, x, y);
}

void card(wxGraphicsContext& gc, const wxRect& r, const wxColour& fill) {
    auto& c = colors();
    gc.SetPen(wxPen(c.border));
    gc.SetBrush(wxBrush(fill.IsOk() ? fill : c.surface));
    gc.DrawRoundedRectangle(r.x + 0.5, r.y + 0.5, r.width - 1, r.height - 1, theme::kRadius + 2);
}

wxColour seriesColour(int i) { return colors().chart[((i % 8) + 8) % 8]; }

namespace {
void topRounded(wxGraphicsContext& gc, double x, double y, double w, double h, double rad, const wxColour& col) {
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

void bars(wxGraphicsContext& gc, const wxRect& r, const std::vector<wxString>& labels, const std::vector<std::vector<tf::Money>>& values,
          const std::vector<wxColour>& colours, int hover, std::vector<wxRect>* hits, bool valueLabels) {
    auto& c = colors();
    Tx tx{gc};
    if (hits) hits->clear();
    size_t n = labels.size(), ns = values.size();
    if (n == 0 || ns == 0) return;
    double maxV = 0, minV = 0;
    for (auto& s : values)
        for (auto& m : s) {
            maxV = std::max(maxV, m.toDouble());
            minV = std::min(minV, m.toDouble());
        }
    if (maxV <= 0 && minV >= 0) maxV = 1;
    double step = niceStep(maxV - minV);
    double hi = std::ceil(maxV / step) * step, lo = std::floor(minV / step) * step;
    if (hi <= lo) hi = lo + step;
    gc.SetFont(theme::font(Font::Small), c.textMuted);
    double axisW = std::max(tx.W(axisLabel(hi)), tx.W(axisLabel(lo))) + 10;
    double x0 = r.x + axisW, w = r.width - axisW, top = r.y + (valueLabels ? 16 : 4), h = r.height - 22 - (top - r.y);
    auto Y = [&](double v) { return top + h - (v - lo) / (hi - lo) * h; };
    for (double v = lo; v <= hi + step / 2; v += step) {
        double y = std::round(Y(v)) + 0.5;
        gc.SetPen(wxPen(std::fabs(v) < step / 2 ? c.borderStrong : theme::blend(c.border, c.surface, 0.4), 1));
        gc.StrokeLine(x0, y, x0 + w, y);
        tx.Right(axisLabel(v), x0 - 8, y - tx.H() / 2, theme::font(Font::Small), c.textMuted);
    }
    double slot = w / n;
    double gap = std::max(2.0, slot * 0.08);
    double bw = std::min(ns == 1 ? 44.0 : 26.0, (slot * (ns == 1 ? 0.56 : 0.72) - gap * (ns - 1)) / ns);
    if (hits) hits->resize(n * ns);
    for (size_t i = 0; i < n; ++i) {
        double groupW = bw * ns + gap * (ns - 1);
        double gx = x0 + slot * i + (slot - groupW) / 2;
        for (size_t s = 0; s < ns; ++s) {
            double v = i < values[s].size() ? values[s][i].toDouble() : 0;
            double bx = gx + s * (bw + gap);
            double y1 = Y(std::max(0.0, v)), y2 = Y(std::min(0.0, v));
            wxColour col = s < colours.size() ? colours[s] : seriesColour(static_cast<int>(s));
            int idx = static_cast<int>(s * n + i);
            if (hover >= 0 && hover != idx) col = theme::blend(col, c.surface, 0.45);
            if (v >= 0) topRounded(gc, bx, y1, bw, y2 - y1, 4, col);
            else {
                gc.SetBrush(wxBrush(col));
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRectangle(bx, y1, bw, y2 - y1);
            }
            if (hits) (*hits)[idx] = wxRect(static_cast<int>(bx), static_cast<int>(top), static_cast<int>(std::ceil(bw)), static_cast<int>(h));
            if (valueLabels && (hover < 0 || hover == idx) && ns == 1) {
                wxString s1 = theme::money(tf::Money(static_cast<int64_t>(std::llround(v * 100))));
                s1 = s1.BeforeLast('.');
                tx.Center(s1, bx + bw / 2, y1 - 15, theme::font(Font::Small), c.textMuted);
            }
        }
        wxString lab = labels[i];
        double lw = tx.W(lab);
        if (lw > slot - 2 && lab.find(' ') != wxString::npos) lab = lab.BeforeFirst(' ');
        tx.Center(lab, x0 + slot * (i + 0.5), top + h + 6, theme::font(Font::Small), c.textMuted);
    }
}

void donut(wxGraphicsContext& gc, double cx, double cy, double R, double thick, const std::vector<tf::Money>& values, int hover) {
    auto& c = colors();
    double total = 0;
    for (auto& m : values) total += std::max(0.0, m.toDouble());
    if (total <= 0) return;
    double a0 = -kPi / 2;
    for (size_t i = 0; i < values.size(); ++i) {
        double frac = std::max(0.0, values[i].toDouble()) / total;
        double a1 = a0 + frac * 2 * kPi;
        double rr = R + (static_cast<int>(i) == hover ? 5 : 0);
        auto path = gc.CreatePath();
        path.AddArc(cx, cy, rr, a0, a1, true);
        path.AddArc(cx, cy, R - thick, a1, a0, false);
        path.CloseSubpath();
        wxColour col = seriesColour(static_cast<int>(i));
        if (i + 1 == values.size() && values.size() > 7) col = c.chart[7];
        gc.SetBrush(wxBrush(col));
        gc.SetPen(wxPen(c.surface, 2));
        gc.DrawPath(path);
        a0 = a1;
    }
}

int donutHit(double cx, double cy, double R, double thick, const std::vector<tf::Money>& values, const wxPoint& pt) {
    double dx = pt.x - cx, dy = pt.y - cy;
    double d = std::sqrt(dx * dx + dy * dy);
    if (d < R - thick || d > R + 6) return -1;
    double ang = std::atan2(dy, dx) + kPi / 2;
    if (ang < 0) ang += 2 * kPi;
    double total = 0;
    for (auto& m : values) total += std::max(0.0, m.toDouble());
    if (total <= 0) return -1;
    double acc = 0;
    for (size_t i = 0; i < values.size(); ++i) {
        acc += std::max(0.0, values[i].toDouble()) / total * 2 * kPi;
        if (ang <= acc) return static_cast<int>(i);
    }
    return -1;
}

void line(wxGraphicsContext& gc, const wxRect& r, const std::vector<wxString>& labels, const std::vector<tf::Money>& values, const wxColour& col,
          int hover, std::vector<wxRect>* hits) {
    auto& c = colors();
    Tx tx{gc};
    if (hits) hits->clear();
    size_t n = values.size();
    if (n == 0) return;
    double minV = 0, maxV = 0;
    for (auto& m : values) {
        minV = std::min(minV, m.toDouble());
        maxV = std::max(maxV, m.toDouble());
    }
    double step = niceStep(maxV - minV);
    double hi = std::ceil(maxV * 1.05 / step) * step, lo = std::floor(minV / step) * step;
    if (hi <= lo) hi = lo + step;
    gc.SetFont(theme::font(Font::Small), c.textMuted);
    double axisW = std::max(tx.W(axisLabel(hi)), tx.W(axisLabel(lo))) + 10;
    double x0 = r.x + axisW, w = r.width - axisW, top = r.y + 18, h = r.height - 22 - 18;
    auto Y = [&](double v) { return top + h - (v - lo) / (hi - lo) * h; };
    for (double v = lo; v <= hi + step / 2; v += step) {
        double y = std::round(Y(v)) + 0.5;
        gc.SetPen(wxPen(std::fabs(v) < step / 2 ? c.borderStrong : theme::blend(c.border, c.surface, 0.4), 1));
        gc.StrokeLine(x0, y, x0 + w, y);
        tx.Right(axisLabel(v), x0 - 8, y - tx.H() / 2, theme::font(Font::Small), c.textMuted);
    }
    double slot = w / n;
    auto X = [&](size_t i) { return x0 + slot * (i + 0.5); };
    auto ln = gc.CreatePath(), area = gc.CreatePath();
    for (size_t i = 0; i < n; ++i) {
        double x = X(i), y = Y(values[i].toDouble());
        if (i == 0) {
            ln.MoveToPoint(x, y);
            area.MoveToPoint(x, Y(std::max(0.0, lo)));
        } else {
            ln.AddLineToPoint(x, y);
        }
        area.AddLineToPoint(x, y);
    }
    area.AddLineToPoint(X(n - 1), Y(std::max(0.0, lo)));
    area.CloseSubpath();
    gc.SetBrush(gc.CreateLinearGradientBrush(0, top, 0, top + h, wxColour(col.Red(), col.Green(), col.Blue(), 70), wxColour(col.Red(), col.Green(), col.Blue(), 5)));
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.FillPath(area);
    gc.SetPen(wxPen(col, 3));
    gc.SetBrush(*wxTRANSPARENT_BRUSH);
    gc.StrokePath(ln);
    if (hits) hits->resize(n);
    for (size_t i = 0; i < n; ++i) {
        double x = X(i), y = Y(values[i].toDouble());
        bool hv = static_cast<int>(i) == hover;
        gc.SetBrush(wxBrush(hv ? col : c.surface));
        gc.SetPen(wxPen(col, 2));
        gc.DrawEllipse(x - (hv ? 5 : 4), y - (hv ? 5 : 4), hv ? 10 : 8, hv ? 10 : 8);
        if (hits) (*hits)[i] = wxRect(static_cast<int>(x - slot / 2), static_cast<int>(top), static_cast<int>(slot), static_cast<int>(h));
        if (i + 1 == n || hv) {
            wxString s = theme::money(values[i], true);
            tx.Center(s, std::min(x, x0 + w - tx.W(s) / 2), y - 22, theme::font(Font::SmallBold), c.text);
        }
        if (i < labels.size()) tx.Center(labels[i], x, top + h + 6, theme::font(Font::Small), c.textMuted);
    }
}

void sparkBars(wxGraphicsContext& gc, const wxRect& r, const std::vector<tf::Money>& a, const std::vector<tf::Money>& b, const wxColour& ca,
               const wxColour& cb) {
    size_t n = std::max(a.size(), b.size());
    if (n == 0) return;
    double maxV = 1;
    for (auto& m : a) maxV = std::max(maxV, m.toDouble());
    for (auto& m : b) maxV = std::max(maxV, m.toDouble());
    double slot = static_cast<double>(r.width) / n;
    bool two = !b.empty();
    double bw = std::max(2.0, slot * (two ? 0.32 : 0.6));
    for (size_t i = 0; i < n; ++i) {
        double x = r.x + slot * i + (slot - (two ? 2 * bw + 1 : bw)) / 2;
        if (i < a.size()) {
            double h = std::max(1.0, r.height * std::max(0.0, a[i].toDouble()) / maxV);
            topRounded(gc, x, r.GetBottom() - h, bw, h, 2, ca);
        }
        if (two && i < b.size()) {
            double h = std::max(1.0, r.height * std::max(0.0, b[i].toDouble()) / maxV);
            topRounded(gc, x + bw + 1, r.GetBottom() - h, bw, h, 2, cb);
        }
    }
}

void sparkLine(wxGraphicsContext& gc, const wxRect& r, const std::vector<tf::Money>& v, const wxColour& col) {
    if (v.size() < 2) return;
    double lo = v[0].toDouble(), hi = lo;
    for (auto& m : v) {
        lo = std::min(lo, m.toDouble());
        hi = std::max(hi, m.toDouble());
    }
    if (hi - lo < 1) hi = lo + 1;
    auto X = [&](size_t i) { return r.x + static_cast<double>(r.width) * i / (v.size() - 1); };
    auto Y = [&](double x) { return r.y + 2 + (r.height - 4) * (1 - (x - lo) / (hi - lo)); };
    auto ln = gc.CreatePath(), area = gc.CreatePath();
    for (size_t i = 0; i < v.size(); ++i) {
        if (i == 0) {
            ln.MoveToPoint(X(i), Y(v[i].toDouble()));
            area.MoveToPoint(X(i), r.GetBottom());
        } else {
            ln.AddLineToPoint(X(i), Y(v[i].toDouble()));
        }
        area.AddLineToPoint(X(i), Y(v[i].toDouble()));
    }
    area.AddLineToPoint(X(v.size() - 1), r.GetBottom());
    area.CloseSubpath();
    gc.SetBrush(gc.CreateLinearGradientBrush(0, r.y, 0, r.GetBottom(), wxColour(col.Red(), col.Green(), col.Blue(), 60), wxColour(col.Red(), col.Green(), col.Blue(), 0)));
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.FillPath(area);
    gc.SetPen(wxPen(col, 2));
    gc.SetBrush(*wxTRANSPARENT_BRUSH);
    gc.StrokePath(ln);
    double x = X(v.size() - 1), y = Y(v.back().toDouble());
    gc.SetBrush(wxBrush(col));
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.DrawEllipse(x - 3, y - 3, 6, 6);
}

}  // namespace rdraw
