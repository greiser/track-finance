// Net worth report: KPI strip, assets/liabilities/net-worth chart with hover + month selection,
// and a month-end balance table per account. Owned by the Reports view (Net Worth tab).
#pragma once
#include <functional>
#include <vector>
#include <wx/window.h>

#include "AppContext.h"

class SegmentedControl;
class FlatButton;
class wxGraphicsContext;

class NetWorthReport : public wxWindow {
public:
    enum class Range { M3 = 0, M6 = 1, YTD = 2, Y1 = 3, All = 4 };

    NetWorthReport(wxWindow* parent, AppContext& ctx);
    void Load();                      // rebuild from the ledger (keeps range, resets selection to latest)
    void SetRange(Range r);
    wxString PeriodLabel() const;     // "Jan 1 - Sep 30, 2026"
    std::function<void()> onPeriodChanged;

private:
    struct Row {                      // one leaf asset/liability account
        tf::Id id = tf::kNoId;
        wxString name, hint;          // hint: "...4417" from the description
        bool liability = false;
    };
    struct Col {                      // balances at one point in time (display sign: owed is positive)
        int monthKey = 0;
        tf::Date asOf;
        std::vector<tf::Money> bal;   // per Row
        tf::Money assets, liabs, net;
        // Movement since the previous column (zero for the opening column). Display signs:
        // income earned, taxes and expenses paid, equity contributed are positive.
        // net - prev.net == income - taxes - expense + equity + market, always (double entry,
        // plus the change in unrealized gains: holdings count at market value).
        tf::Money income, taxes, expense, equity, market;
        tf::Money unrealized;         // market value - cost basis of all holdings at asOf
    };
    struct Plot {
        double x, y, w, h, lo, hi, slot;
        double Y(double v) const { return y + h - (v - lo) / (hi - lo) * h; }
        double X(size_t i) const { return x + slot * (i + 0.5); }
    };

    void OnPaint(wxPaintEvent&);
    void OnSize(wxSizeEvent&);
    void OnMotion(wxMouseEvent&);
    void OnLeftDown(wxMouseEvent&);
    void OnLeave(wxMouseEvent&);
    void OnKey(wxKeyEvent&);
    void ExportCsv();

    void DrawKpis(wxGraphicsContext& gc, const wxRect& r);
    void DrawChart(wxGraphicsContext& gc, const wxRect& r);
    void DrawTooltip(wxGraphicsContext& gc, size_t month);
    void DrawTable(wxGraphicsContext& gc, const wxRect& r);
    int TableHeight() const;

    const Col& Month(size_t i) const { return cols_[i + 1]; }  // cols_[0] is the opening balance
    size_t MonthCount() const { return cols_.empty() ? 0 : cols_.size() - 1; }
    wxString ColLabel(size_t col) const;   // "Jan 1" for opening, "Jan" for months
    wxString AsOfLabel(const Col& c, bool withYear) const;
    wxString SinceLabel() const;           // "since opening" / "since Jun 30"
    bool hasTaxes_ = false, hasEquity_ = false, hasMarket_ = false;
    bool openIsBook_ = false;              // opening column = the book's opening balances

    AppContext& ctx_;
    SegmentedControl* range_;
    FlatButton* export_;
    Range rangeKind_ = Range::YTD;
    std::vector<Row> rows_;
    std::vector<Col> cols_;
    int sel_ = -1;          // selected month index (0..MonthCount-1)
    int hoverMonth_ = -1;   // month under the mouse in the chart
    int hoverRow_ = -1;     // account row under the mouse in the table
    int hoverChip_ = -1;
    bool showAssets_ = true, showLiabs_ = true;

    // hit-test geometry, refreshed on every paint
    Plot plot_{};
    wxRect chartRect_, tableRect_;
    std::vector<wxRect> chipRects_;                 // 0 = assets, 1 = liabilities
    std::vector<std::pair<wxRect, int>> rowRects_;  // table rect -> rows_ index
    std::vector<std::pair<wxRect, int>> colRects_;  // table header rect -> month index
};
