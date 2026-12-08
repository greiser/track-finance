#include "Help.h"

#include <sqlite3.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#include <wx/version.h>

#include "Forms.h"
#include "Theme.h"

#ifndef TF_VERSION
#define TF_VERSION "0.0.0"
#endif

namespace helpui {

const char* const kLicenseText =
    "MIT License\n"
    "\n"
    "Copyright (c) 2026 Greg Reiser\n"
    "\n"
    "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
    "of this software and associated documentation files (the \"Software\"), to deal\n"
    "in the Software without restriction, including without limitation the rights\n"
    "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
    "copies of the Software, and to permit persons to whom the Software is\n"
    "furnished to do so, subject to the following conditions:\n"
    "\n"
    "The above copyright notice and this permission notice shall be included in all\n"
    "copies or substantial portions of the Software.\n"
    "\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n"
    "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
    "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
    "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
    "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
    "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
    "SOFTWARE.\n";

namespace {

wxString ExeDir() { return wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath(); }

// A file shipped next to the exe, or (a build in a checkout) the same file found by walking up from it.
wxString FindShipped(const wxString& besideExe, const wxString& inCheckout) {
    wxString dir = ExeDir();
    wxFileName f(dir + wxFILE_SEP_PATH + besideExe);
    if (f.FileExists()) return f.GetFullPath();
    wxFileName d = wxFileName::DirName(dir);
    for (int i = 0; i < 4 && d.GetDirCount() > 0; ++i) {
        d.RemoveLastDir();
        wxFileName c(d.GetPath() + wxFILE_SEP_PATH + inCheckout);
        if (c.FileExists()) return c.GetFullPath();
    }
    return {};
}

wxString NoticesPath() { return FindShipped("THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES.txt"); }

class AboutCard : public ModalCard {
public:
    explicit AboutCard(wxWindow* parent)
        : ModalCard(parent, "Track Finance", wxString("Version ") + TF_VERSION, 560) {
        auto* B = Body();
        auto* C = Content();
        auto line = [&](const wxString& text, bool muted = false) {
            auto* t = B->AddLabel(text, muted);
            C->Add(t, 0, wxEXPAND | wxBOTTOM, 6);
            return t;
        };
        line("Personal finance for Windows: accounts, bank imports, budgets, bills, investments and reports, kept in "
             "one book file on your computer.")
            ->Wrap(FromDIP(500));
        line(wxString(L"Copyright \x00A9 2026 Greg Reiser. Released under the MIT License:"));
        license_ = B->AddText(wxString::FromUTF8(kLicenseText), wxTE_MULTILINE | wxTE_READONLY);
        license_->SetFont(theme::font(theme::Font::Small));
        license_->SetMinSize(FromDIP(wxSize(500, 150)));
        license_->SetName("License");
        C->Add(license_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        line(wxString::Format("Built with wxWidgets %s and SQLite %s, with NanoSVG, libpng, libjpeg-turbo, libtiff, "
                              "libwebp, zlib, PCRE2 and liblzma, each under its own license.",
                              wxVERSION_NUM_DOT_STRING, sqlite3_libversion()),
             true)
            ->Wrap(FromDIP(500));

        wxString notices = NoticesPath();
        if (!notices.empty()) {
            auto* third = new FlatButton(B, "Third-party notices", ButtonStyle::Ghost);
            third->onClick = [notices] { wxLaunchDefaultApplication(notices); };
            FooterLeft()->Add(third, 0);
        }
        auto* guide = new FlatButton(B, "User guide", ButtonStyle::Secondary);
        guide->onClick = [this] { OpenUserGuide(this); };
        auto* close = new FlatButton(B, "Close", ButtonStyle::Primary);
        close->onClick = [this] { Accept(); };
        FooterRight()->Add(guide, 0);
        FooterRight()->Add(close, 0, wxLEFT, 8);
        onAccept = [this] { Accept(); };
        initialFocus = close;
        Finish();
    }

private:
    wxTextCtrl* license_ = nullptr;
};

}  // namespace

wxString UserGuidePath() { return FindShipped("User Guide\\index.html", "docs\\user-guide\\index.html"); }

void OpenUserGuide(wxWindow* parent) {
    wxString path = UserGuidePath();
    if (path.empty()) {
        wxMessageBox("The user guide was not found. It is the \"User Guide\" folder that comes with Track Finance, "
                     "next to track-finance.exe.",
                     "User guide", wxOK | wxICON_INFORMATION, parent);
        return;
    }
    if (!wxLaunchDefaultBrowser(wxFileName::FileNameToURL(wxFileName(path))))
        wxMessageBox("The user guide could not be opened in your web browser. Open this file instead:\n\n" + path,
                     "User guide", wxOK | wxICON_INFORMATION, parent);
}

void ShowAbout(wxWindow* parent) {
    AboutCard card(parent);
    card.RunModal();
}

wxWindow* ShowAboutForShot(wxWindow* frame) {
    auto* card = new AboutCard(frame);
    card->ShowStatic();
    return card;
}

}  // namespace helpui
