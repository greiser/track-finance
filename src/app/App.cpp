// Entry point. Headless CLI modes run before wxWidgets starts; GUI modes create the app.
#include <wx/msw/wrapwin.h>
#include <shellapi.h>

#include <wx/app.h>
#include <wx/filename.h>
#include <wx/image.h>
#include <wx/filedlg.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/stdpaths.h>

#include <cstdio>
#include <filesystem>
#include <memory>

#include "Attach.h"
#include "BookSchema.h"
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
    // An error nothing else caught (a damaged book, a file beyond an import limit) used to end the
    // app, losing unsaved work: it is said instead, and the app keeps running. At most one message
    // every few seconds, since an error raised while drawing comes back with every repaint.
    bool OnExceptionInMainLoop() override {
        wxString what = "An unexpected error occurred.";
        try {
            throw;
        } catch (const std::exception& e) {
            what = theme::u8(e.what());
        } catch (...) {
        }
        static wxLongLong last = 0;
        wxLongLong now = wxGetLocalTimeMillis();
        if (now - last > 5000) {
            last = now;
            CallAfter([what] {
                wxMessageBox(what + "\n\nTrack Finance kept running. If this keeps happening, please report what you did just before.",
                             "Something went wrong", wxICON_ERROR | wxOK);
            });
        }
        return true;
    }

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
                ledger_ = openBook(g_opts.db.empty() ? defaultBookPath() : g_opts.db);
                if (!ledger_) {
                    exitCode_ = 1;
                    return false;
                }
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
                auto l = openBook(path);
                if (!l) return false;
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
            frame_->NavigateTo(NavRequest{ViewId::Accounts});  // like File > Open: the book opens on All Accounts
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
    // Opens a book file. One whose database holds objects Track Finance did not create is not
    // opened (BookSchema.h); the user may open a cleaned copy instead: a new book with only that
    // book's plain data. nullptr when nothing was opened (the reason was shown).
    std::unique_ptr<tf::Ledger> openBook(const std::string& path) {
        if (!canWriteBook(path)) return openWritableCopy(path);
        try {
            return std::make_unique<tf::Ledger>(path);
        } catch (const tf::UntrustedBookError& e) {
            wxMessageDialog dlg(nullptr,
                                theme::u8(e.what()) +
                                    "\n\nTrack Finance can make a cleaned copy instead: a new book with this book's accounts, transactions, "
                                    "budgets and attachments, and none of its database objects. The original file is not changed.",
                                "Book not opened", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
            dlg.SetYesNoLabels(L"Open a &cleaned copy\x2026", "Cancel");
            if (dlg.ShowModal() != wxID_YES) return nullptr;
            wxFileName src(theme::u8(path));
            wxFileDialog save(nullptr, "Save the cleaned copy as", src.GetPath(), src.GetName() + " (cleaned).tfdb",
                              "Track Finance books (*.tfdb)|*.tfdb", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (save.ShowModal() != wxID_OK) return nullptr;
            std::string dst = theme::s8(save.GetPath());
            // the same file however it is spelled (case, a relative path, a link): it would be
            // deleted below before it is read
            std::error_code ec;
            bool same = std::filesystem::equivalent(std::filesystem::path(save.GetPath().ToStdWstring()),
                                                    std::filesystem::path(theme::u8(path).ToStdWstring()), ec);
            if (same || dst == path) {
                wxMessageBox("Choose a different file for the cleaned copy.", "Book not opened", wxICON_ERROR);
                return nullptr;
            }
            try {
                if (wxFileExists(save.GetPath())) {
                    wxLogNull quiet;
                    wxRemoveFile(save.GetPath());  // the overwrite prompt confirmed it
                }
                tf::writeCleanCopy(path, dst);
                return std::make_unique<tf::Ledger>(dst);
            } catch (const std::exception& e2) {
                wxMessageBox(theme::u8(e2.what()), "Could not make a cleaned copy", wxICON_ERROR);
                return nullptr;
            }
        } catch (const std::exception& e) {
            wxMessageBox(theme::u8(e.what()), "Cannot open book", wxICON_ERROR);
            return nullptr;
        }
    }

    // A book is edited in place, and SQLite keeps its journal files next to it, so both the file
    // and its folder must be writable. A new book (no file yet) only needs the folder.
    static bool canWriteBook(const std::string& path) {
        wxFileName fn(theme::u8(path));
        fn.MakeAbsolute();
        std::wstring file = fn.GetFullPath().ToStdWstring();
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) {
            HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;  // open elsewhere: let SQLite say so
            CloseHandle(h);
        }
        wchar_t probe[MAX_PATH];
        if (!GetTempFileNameW(fn.GetPath().wc_str(), L"tf", 0, probe)) return false;  // creates the file
        DeleteFileW(probe);
        return true;
    }

    // A book in a folder that cannot be written (e.g. the samples under Program Files): offer to
    // save a copy somewhere writable and open that. The original file is not changed.
    std::unique_ptr<tf::Ledger> openWritableCopy(const std::string& path) {
        wxFileName src(theme::u8(path));
        if (!src.FileExists()) {
            wxMessageBox("Track Finance cannot create a book in " + src.GetPath() + ". Choose a folder you can save files in.",
                         "Cannot open book", wxICON_ERROR);
            return nullptr;
        }
        wxMessageDialog dlg(nullptr,
                            src.GetFullName() + " is in a folder Track Finance cannot save to:\n" + src.GetPath() +
                                "\n\nTrack Finance can save a copy of it somewhere you can edit it, such as your Documents folder, "
                                "and open the copy. The original file is not changed.",
                            "Book is read-only", wxYES_NO | wxYES_DEFAULT | wxICON_INFORMATION);
        dlg.SetYesNoLabels(L"&Save a copy\x2026", "Cancel");
        if (dlg.ShowModal() != wxID_YES) return nullptr;
        wxFileDialog save(nullptr, "Save a copy of the book as", wxStandardPaths::Get().GetDocumentsDir(), src.GetFullName(),
                          "Track Finance books (*.tfdb)|*.tfdb", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (save.ShowModal() != wxID_OK) return nullptr;
        std::string dst = theme::s8(save.GetPath());
        if (!canWriteBook(dst)) {
            wxMessageBox("Track Finance cannot save to " + wxFileName(save.GetPath()).GetPath() + ". Choose a different folder.",
                         "Book not opened", wxICON_ERROR);
            return nullptr;
        }
        bool copied;
        {
            wxLogNull quiet;  // one message below, not wx's as well
            copied = wxCopyFile(src.GetFullPath(), save.GetPath(), true);  // the overwrite prompt confirmed it
        }
        if (!copied) {
            wxMessageBox("Could not copy the book to " + save.GetPath() + ".", "Book not opened", wxICON_ERROR);
            return nullptr;
        }
        std::wstring copy = save.GetPath().ToStdWstring();  // a read-only original makes a read-only copy
        if (DWORD a = GetFileAttributesW(copy.c_str()); a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY))
            SetFileAttributesW(copy.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
        return openBook(dst);
    }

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
