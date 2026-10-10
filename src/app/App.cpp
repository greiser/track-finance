// Entry point. Headless CLI modes run before wxWidgets starts; GUI modes create the app.
#include <wx/msw/wrapwin.h>
#include <shellapi.h>

#include <wx/app.h>
#include <wx/filename.h>
#include <wx/image.h>
#include <wx/msgdlg.h>
#include <wx/stdpaths.h>

#include <cstdio>
#include <memory>

#include "Attach.h"
#include "Cli.h"
#include "Prefs.h"
#include "MainFrame.h"
#include "Screenshot.h"
#include "Theme.h"

namespace {
CliOptions g_opts;

std::string defaultBookPath() {
    wxString dir = wxStandardPaths::Get().GetUserDataDir();
    if (!wxDirExists(dir)) wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    return theme::s8(wxFileName(dir, "default.tfdb").GetFullPath());
}
}  // namespace

class TrackFinanceApp : public wxApp {
public:
    bool OnInit() override {
        wxInitAllImageHandlers();
        SetAppName("TrackFinance");
        SetVendorName("TrackFinance");
        ctx_.dataDir = theme::u8(findDataDir(g_opts.dataDir));
        bool shot = !g_opts.shotView.empty();
        ctx_.screenshotMode = shot;
        if (shot) prefs::UseDefaultsOnly();
        theme::setFocusRings(!shot);
        ctx_.today = shot ? tf::Date(20260930) : tf::Date::today();
        try {
            if (shot) {
                // Load the book into memory: shots never modify the file and are reproducible.
                ledger_ = std::make_unique<tf::Ledger>(":memory:");
                ctx_.shotSourcePath = g_opts.db;
                tf::Db src(g_opts.db);
                ledger_->db().restoreFrom(src);
                ledger_->upgradeAndReload();  // an older book gains the current schema in memory
            } else {
                ledger_ = std::make_unique<tf::Ledger>(g_opts.db.empty() ? defaultBookPath() : g_opts.db);
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "cannot open book: %s\n", e.what());
            if (!shot) wxMessageBox(theme::u8(e.what()), "Cannot open book", wxICON_ERROR);
            exitCode_ = 1;
            return false;
        }
        cmds_ = std::make_unique<tf::CommandStack>(*ledger_);
        ctx_.ledger = ledger_.get();
        ctx_.cmds = cmds_.get();
        ctx_.openLedger = [this](const std::string& path) {
            try {
                auto l = std::make_unique<tf::Ledger>(path);
                auto c = std::make_unique<tf::CommandStack>(*l);
                c->onChange = cmds_->onChange;
                ledger_.swap(l);
                cmds_.swap(c);
                ctx_.ledger = ledger_.get();
                ctx_.cmds = cmds_.get();
                ctx_.lastInvDate = tf::Date();
                ++ctx_.bookSerial;
                return true;
            } catch (const std::exception& e) {
                wxMessageBox(theme::u8(e.what()), "Cannot open book", wxICON_ERROR);
                return false;
            }
        };

        frame_ = new MainFrame(ctx_, wxSize(g_opts.width, g_opts.height));
        if (shot) {
            frame_->SetPosition(wxPoint(0, 0));
            frame_->Show();
            HWND h = static_cast<HWND>(frame_->GetHWND());
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            // The Win32 client area (what we capture) includes the status bar; wx's client size
            // excludes it. Size so the captured area is exactly width x height.
            frame_->SetClientSize(g_opts.width, g_opts.height);
            RECT rc;
            GetClientRect(h, &rc);
            int extra = (rc.bottom - rc.top) - g_opts.height;
            if (extra != 0) frame_->SetClientSize(g_opts.width, g_opts.height - extra);
            shot::run(frame_, ctx_, g_opts.shotView, g_opts.state, g_opts.out, &exitCode_);
        } else {
            frame_->Centre();
            frame_->Show();
            frame_->NavigateTo(NavRequest{ledger_->transactionCount() ? ViewId::Budget : ViewId::Import});
            frame_->RunSchedulesOnOpen();
        }
        return true;
    }

    int OnRun() override {
        bool shot = !g_opts.shotView.empty();
        if (!shot) attachui::CleanTempCopies();  // copies left by an earlier run
        int rc = wxApp::OnRun();
        if (!shot) attachui::CleanTempCopies();
        return exitCode_ != 0 ? exitCode_ : rc;
    }

    int ExitCode() const { return exitCode_; }

private:
    AppContext ctx_;
    std::unique_ptr<tf::Ledger> ledger_;
    std::unique_ptr<tf::CommandStack> cmds_;
    MainFrame* frame_ = nullptr;
    int exitCode_ = 0;
};

wxIMPLEMENT_APP_NO_MAIN(TrackFinanceApp);

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nShow) {
    int argc = 0;
    wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), n, nullptr, nullptr);
        args.push_back(std::move(s));
    }
    LocalFree(wargv);

    std::string err;
    bool cliMode = args.size() > 1;
    if (cliMode) attachParentConsole();
    if (!parseCli(args, g_opts, err)) {
        std::fprintf(stderr, "%s\n%s", err.c_str(), usageText().c_str());
        return 2;
    }
    if (g_opts.help) {
        std::printf("%s", usageText().c_str());
        return 0;
    }
    int rc = runHeadless(g_opts);
    if (rc >= 0) return rc;
    // wxEntry with no args: we've already parsed them.
    return wxEntry(hInst, nullptr, nullptr, nShow);
}
