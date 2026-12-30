// Flickerless: updates from the GitHub releases of LankyFranky89/flickerless.
//
// Check(): asks GitHub (on a thread) for the latest release; the answer comes back to the
// app's window as WM_UPDATE_CHECKED. Install(): downloads that release's Flickerless.exe (on
// a thread), checks it, puts it in place of the running exe (keeping the old one as
// Flickerless.old.exe until the new one runs) and starts it; WM_UPDATE_INSTALLED says how it
// went. Nothing is ever installed without the user choosing to.
//
// For the end-to-end tests: FLICKERLESS_TEST_RELEASE (a file with GitHub's answer) and
// FLICKERLESS_TEST_DOWNLOAD (the exe to "download") replace the network.
#pragma once
#include <windows.h>
#include <string>

#include "update_core.h"

namespace update {

enum class CheckResult { NoAnswer, NoRelease, Found };   // GitHub not reached; it has no release to install; it has one
const UINT WM_UPDATE_CHECKED = WM_APP + 6;     // wParam: CheckResult; lParam: Release* (null unless Found); the receiver deletes it
const UINT WM_UPDATE_INSTALLED = WM_APP + 7;   // wParam: 1 if the new version was started; lParam: std::wstring* message

void Check(HWND notify);
void Install(HWND notify, const Release& release);

// At start-up: when started by an update, waits for the old copy to exit and removes it.
// `commandLine` is the process's command line.
void FinishUpdate(const wchar_t* commandLine);

}  // namespace update
