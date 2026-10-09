// Drawing helpers shared by Reports home and the report screen: money / percent text in the
// reports' tabular style, cards, and the three chart forms (bars, donut, line) in the same style as
// the Reports charts (rounded bars in the theme's chart colours, a donut with surface gaps, a line
// over a soft gradient), plus sparklines for small tiles.
#pragma once
#include <vector>
#include <wx/colour.h>
#include <wx/gdicmn.h>
#include <wx/string.h>

#include "Money.h"

class wxGraphicsContext;
class wxFont;

namespace rdraw {

wxString money(tf::Money m);                 // "1,234.56" / "−1,234.56" (true minus)
wxString signedMoney(tf::Money m);           // "+1,234.56" / "−1,234.56" / "0.00"
wxString percent(double v, int decimals = 1);  // "12.5%"
wxString axisLabel(double v);                // "$12k"
double niceStep(double range);

// text helper bound to a graphics context
struct Tx {
    wxGraphicsContext& gc;
    double W(const wxString& s) const;
    double H(const wxString& s = "Ag") const;
    void At(const wxString& s, double x, double y, const wxFont& f, const wxColour& c) const;
    void Right(const wxString& s, double right, double y, const wxFont& f, const wxColour& c) const;
    void Center(const wxString& s, double cx, double y, const wxFont& f, const wxColour& c) const;
    // Left-aligned, cut with an ellipsis to fit `width`.
    void Fit(const wxString& s, double x, double y, double width, const wxFont& f, const wxColour& c) const;
};

void card(wxGraphicsContext& gc, const wxRect& r, const wxColour& fill = wxNullColour);
wxColour seriesColour(int i);

// Bars: one group per label, one bar per series. Fills `hits` with each bar's rect
// (series * labels + label). hover = index into hits or -1.
void bars(wxGraphicsContext& gc, const wxRect& r, const std::vector<wxString>& labels, const std::vector<std::vector<tf::Money>>& values,
          const std::vector<wxColour>& colours, int hover, std::vector<wxRect>* hits, bool valueLabels);
// Donut centred at (cx, cy). Fills `hits` with each slice's bounding box (coarse) and returns
// the slice under `pt` when pt is given.
void donut(wxGraphicsContext& gc, double cx, double cy, double radius, double thickness, const std::vector<tf::Money>& values, int hover);
int donutHit(double cx, double cy, double radius, double thickness, const std::vector<tf::Money>& values, const wxPoint& pt);
// Line with area and points; labels under the plot. hits: one rect per point.
void line(wxGraphicsContext& gc, const wxRect& r, const std::vector<wxString>& labels, const std::vector<tf::Money>& values, const wxColour& colour,
          int hover, std::vector<wxRect>* hits);
// Tiny chart for tiles: bars (two series) or a line.
void sparkBars(wxGraphicsContext& gc, const wxRect& r, const std::vector<tf::Money>& a, const std::vector<tf::Money>& b, const wxColour& ca, const wxColour& cb);
void sparkLine(wxGraphicsContext& gc, const wxRect& r, const std::vector<tf::Money>& v, const wxColour& c);

}  // namespace rdraw
