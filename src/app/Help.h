// Help menu: the user guide (F1) and the About card.
//   The guide is the HTML in "User Guide\index.html" next to the exe (the release layout); a build in a checkout finds
//   docs\user-guide\index.html above the exe instead. It opens in the default browser.
//   About shows the version, copyright, the MIT license and the third-party components.
#pragma once
#include <wx/string.h>
#include <wx/window.h>

namespace helpui {

// Full path of the guide's index.html, or empty when it is not found.
wxString UserGuidePath();
void OpenUserGuide(wxWindow* parent);
void ShowAbout(wxWindow* parent);
// The About card over the main window, shown modelessly (the "about" screenshot).
wxWindow* ShowAboutForShot(wxWindow* frame);

// The app's license (the same text as LICENSE in the repository).
extern const char* const kLicenseText;

}  // namespace helpui
