// Deterministic screenshot harness (--shot). Opens a view in a named state at an exact client
// size, lets layout/paint settle, captures the frame's client area (PrintWindow), writes PNG.
#pragma once
#include <string>
#include <wx/image.h>

#include "AppContext.h"

class MainFrame;
class wxWindow;

namespace shot {

// Maps a --shot view name to a navigation request (and any pre-step). False if unknown.
bool resolve(const std::string& view, const std::string& stateOverride, AppContext& ctx, NavRequest& out);
// Captures the client area of a top-level window. Returns an invalid image on failure.
wxImage captureClient(wxWindow* topLevel);
// Captures a whole top-level window (all of its window rect).
wxImage captureWindow(wxWindow* topLevel);
// Schedules navigate -> settle (~500 ms) -> capture -> save -> close. exitCode receives 0/1.
void run(MainFrame* frame, AppContext& ctx, const std::string& view, const std::string& state, const std::string& out, int* exitCode);

}  // namespace shot
