// Machine-local user preferences: things that belong to this user on this computer, never to a
// book. Books get shared (attached to bug reports, copied between machines), so anything read
// from a book is untrusted; folders and other filesystem paths the app uses on its own live here.
//
// Stored in %APPDATA%\TrackFinance\settings.ini (wxFileConfig), or in the file named by the
// TF_SETTINGS environment variable (tests and hands-on checks use a temp file).
#pragma once
#include <wx/string.h>

namespace prefs {

// Screenshots: built-in defaults only, nothing read or written (shots must not depend on the machine).
void UseDefaultsOnly();

wxString Get(const wxString& key, const wxString& def = {});
void Set(const wxString& key, const wxString& value);
bool GetBool(const wxString& key, bool def);
void SetBool(const wxString& key, bool value);

// A remembered folder ("export_dir", "attach_dir", "attach_save_dir"): only a local-drive
// folder that exists is returned (a network path is never stat'ed or offered), else "".
wxString Folder(const wxString& key);
// Remembers the folder of `fileOrDir` (a file path's folder, or the folder itself).
void RememberFolderOf(const wxString& key, const wxString& filePath);

}  // namespace prefs
