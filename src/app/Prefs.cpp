#include "Prefs.h"

#include <wx/fileconf.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <cstdlib>
#include <memory>

#include "Attachments.h"
#include "Theme.h"

namespace prefs {

namespace {
bool g_defaultsOnly = false;
wxFileConfig& store() {
    static std::unique_ptr<wxFileConfig> cfg;
    if (!cfg) {
        wxString path;
        if (const char* env = std::getenv("TF_SETTINGS"); env && *env) {
            path = wxString::FromUTF8(env);
        } else {
            wxString dir = wxStandardPaths::Get().GetUserDataDir();
            if (!wxDirExists(dir)) wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
            path = wxFileName(dir, "settings.ini").GetFullPath();
        }
        cfg = std::make_unique<wxFileConfig>(wxEmptyString, wxEmptyString, path, wxEmptyString, wxCONFIG_USE_LOCAL_FILE);
    }
    return *cfg;
}
}  // namespace

void UseDefaultsOnly() { g_defaultsOnly = true; }

wxString Get(const wxString& key, const wxString& def) { return g_defaultsOnly ? def : store().Read(key, def); }

void Set(const wxString& key, const wxString& value) {
    if (g_defaultsOnly) return;
    store().Write(key, value);
    store().Flush();
}

bool GetBool(const wxString& key, bool def) { return Get(key, def ? "1" : "0") != "0"; }
void SetBool(const wxString& key, bool value) { Set(key, value ? "1" : "0"); }

wxString Folder(const wxString& key) {
    wxString d = Get(key);
    // defense in depth: never stat a network or device path, even from our own settings
    if (d.empty() || !tf::isLocalDrivePath(theme::s8(d))) return {};
    return wxDirExists(d) ? d : wxString();
}

void RememberFolderOf(const wxString& key, const wxString& filePath) {
    if (!tf::isLocalDrivePath(theme::s8(filePath))) return;  // a network folder is not remembered
    wxString d = wxDirExists(filePath) ? filePath : wxFileName(filePath).GetPath();
    if (d.empty()) return;
    Set(key, d);
}

}  // namespace prefs
