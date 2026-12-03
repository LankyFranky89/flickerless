// Flickerless: the flicker test. A full-screen window on the monitor the cursor is on, drawn
// with Direct3D 11 in flip mode (so G-SYNC follows it like a game) at a deliberately uneven
// frame rate over a dark grey screen, the conditions that make VRR panels flicker. The user
// switches the fix on and off with Space and sees the difference.
//
// It runs on its own thread with its own window, and tells the app's main window what to do
// through messages (kStarted, kEnded, kFix, kNextFloor); the app answers with the text shown
// in the test (flicker_test::SetStatus).
#pragma once
#include <windows.h>
#include <string>

namespace flicker_test {

// Message to the app's main window. wParam: one of the codes below.
const UINT WM_FLICKER_TEST = WM_APP + 5;
enum Code : WPARAM {
    kStarted = 1,   // lParam: the test window
    kEnded,         // the test window is gone
    kFix,           // lParam: 1 = the fix on for the test, 0 = off
    kNextFloor,     // the next choice of how far the rate may drop
};

// Starts the test, unless one is running. `app` gets the messages above.
void Start(HINSTANCE instance, HWND app);
bool Running();
void Stop();   // asks a running test to end

// What the app is doing for the test, shown in it. Safe to call from any thread.
void SetStatus(const std::wstring& fix, const std::wstring& floor, const std::wstring& driver);

}  // namespace flicker_test
