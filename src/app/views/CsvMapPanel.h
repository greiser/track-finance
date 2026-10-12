// CSV column mapping screen, hosted by ImportView (stage MapCsv).
//
//   settings card  Into account, profile name, date format, number style; delimiter, encoding,
//                  junk lines to skip at the top and bottom, header row, flip signs
//   column table   one role picker over each column of the file (Date, Payee, Amount, Debit,
//                  Credit, Memo, Category, Check #, Balance (check), CR/DR, Ignore; into an
//                  investment account the brokerage roles: Date, Action, Symbol, Security name,
//                  Shares, Price, Commission, Fees, Amount, Memo, Ignore), then every
//                  row as it will import: dates as parsed ("30.09.2026 -> 09/30/2026"), amounts
//                  signed and coloured, ignored columns greyed, skipped lines struck through, and
//                  each bad cell in red with the reason; an "Imports as" column when debit and
//                  credit columns or a flip decide the sign
//   footer         rows read / with errors, the date range, money in / out / net, and the
//                  running balance check ("agrees on all 20 rows, closing 14,753.35"); for a
//                  brokerage file the buys, sales, income and net cash, and what the import does
//                  with the rows ("Imports as": "Buy 10 AAPL", "Dividend VTI 29.40", "Left out")
// Every change re-parses the file at once. Everything is keyboard reachable (Tab through the
// settings and the column pickers; Up/Down or the first letter changes a picker, Space opens it);
// Enter goes on to the review.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include <wx/panel.h>

#include "AppContext.h"
#include "CsvImport.h"

class FormPanel;
class PickerBox;
class wxTextCtrl;
class wxCheckBox;
class wxStaticText;
class CsvRoleHeader;
class CsvRows;
class CsvFooter;
class CsvCard;

namespace csvui {
// Rename / delete the stored CSV mapping profiles (File > CSV Import Profiles..., or the mapping
// screen's Profiles... button). Each change is undoable.
void ManageProfiles(wxWindow* parent, AppContext& ctx);
}  // namespace csvui

// Column geometry shared by the role header and the rows.
struct CsvColumns {
    std::vector<int> x, w;      // per file column
    int gutter = 52;            // line numbers
    int resultX = 0, resultW = 0;  // "Imports as" (0 width: not shown)
    int width = 0;
};

class CsvMapPanel : public wxPanel {
public:
    CsvMapPanel(wxWindow* parent, AppContext& ctx);

    // A file to map: its bytes, the detection, the mapping to start from (detected, or a stored
    // profile laid over it), the account and the profile name to show.
    void Load(const std::string& bytes, const tf::csv::Detection& det, const tf::csv::Mapping& mapping, tf::Id account,
              const wxString& profileName, bool fromProfile);
    void RefreshAccounts();
    void FocusFirst();

    const tf::csv::Mapping& Mapping() const { return map_; }
    const tf::csv::Parsed& Parsed() const { return parsed_; }
    const tf::csv::Detection& Detected() const { return det_; }
    tf::Id Account() const;
    wxString ProfileName() const;
    bool FromProfile() const { return fromProfile_; }
    // "MM/DD/YYYY" for the current date column and order ("" without a date column)
    wxString DatePatternText() const;
    // ready to review: at least one row reads and nothing required is missing
    bool Ready() const { return parsed_.okRows > 0 && parsed_.missing.empty(); }

    std::function<void()> onChanged;  // mapping or account changed (header, primary button)

    // ---- for the internal widgets
    const CsvColumns& Columns() const { return cols_; }
    bool ShowResult() const;
    void SetRole(int column, tf::csv::Role r);
    AppContext& Ctx() { return ctx_; }

private:
    void BuildSettings();
    void WriteSettings();   // map_ -> controls
    void Reparse();         // map_ -> parsed_, then refresh everything
    void Redetect();        // text settings changed: detect again under them
    void SwitchKind(bool investment);  // the account changed between investment and not: the other roles
    void Relayout();        // column geometry
    void FillDatePicker();

    AppContext& ctx_;
    std::string bytes_;
    tf::csv::Detection det_;
    tf::csv::Mapping map_;
    tf::csv::Parsed parsed_;
    bool fromProfile_ = false;
    bool suppress_ = false;
    std::vector<tf::Id> accountIds_;
    CsvColumns cols_;

    CsvCard* settingsCard_ = nullptr;
    FormPanel* form_ = nullptr;
    PickerBox* account_ = nullptr;
    wxTextCtrl* profile_ = nullptr;
    PickerBox* dates_ = nullptr;
    PickerBox* numbers_ = nullptr;
    PickerBox* delim_ = nullptr;
    PickerBox* encoding_ = nullptr;
    wxTextCtrl* skipTop_ = nullptr;
    wxTextCtrl* skipEnd_ = nullptr;
    wxCheckBox* header_ = nullptr;
    wxCheckBox* flip_ = nullptr;
    CsvCard* gridCard_ = nullptr;
    CsvRoleHeader* roles_ = nullptr;
    CsvRows* rows_ = nullptr;
    CsvFooter* footer_ = nullptr;
};
