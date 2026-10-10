// Shared state handed to every view. Views never talk to each other directly; they read the
// ledger, mutate it through `cmds` (undoable), and ask the shell to navigate.
#pragma once
#include <functional>
#include <wx/string.h>

#include "Commands.h"
#include "Ledger.h"

enum class ViewId { Accounts, Register, Budget, Reports, Import, Reconcile, Categories, Holdings, Find, Schedules, ReportsHome, Report, Attachments, Lots, Journal };

struct NavRequest {
    ViewId view = ViewId::Accounts;
    tf::Id accountId = tf::kNoId;   // Register / Reconcile / Holdings target (Lots: a holding account)
    wxString state;                 // view-specific state name (see ViewBase::ApplyState)
    tf::Id txnId = tf::kNoId;       // Register: select this transaction (jump from Find results)
    tf::Id searchId = tf::kNoId;    // Find: open this saved search
    tf::Id reportId = tf::kNoId;    // Report: open this saved report
    int reportKind = 0;             // Report: open this standard report (tf::ReportKind), when reportId is kNoId
};

struct AppContext {
    tf::Ledger* ledger = nullptr;
    tf::CommandStack* cmds = nullptr;
    // Changes every time another book is opened. Work started for one book (a quote run, a cached
    // preview) checks it, never the ledger's address: a new Ledger can reuse a freed one's.
    uint64_t bookSerial = 1;
    wxString dataDir;               // repo data/ folder when found (sample files), may be empty
    bool screenshotMode = false;    // deterministic rendering: no caret blink, no animations, fixed "today"
    tf::Date today;                 // fixed to 2026-09-30 in screenshot mode
    std::string shotSourcePath;     // screenshot mode: the book file copied into the in-memory ledger
    // The date last saved in an investment form this session (the next form starts on it, as the
    // register entry row keeps its date for the next entry). Invalid: start on today.
    tf::Date lastInvDate;
    std::function<void(const NavRequest&)> navigate;
    std::function<void(const wxString&)> setStatus;
    // Replaces the open ledger file (File > Open/New). Implemented by the app object.
    std::function<bool(const std::string& path)> openLedger;
    // Runs an undoable command and refreshes the UI.
    void run(std::unique_ptr<tf::Command> c) { cmds->run(std::move(c)); }
};
