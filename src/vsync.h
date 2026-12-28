// Flickerless: the live refresh rate of each screen, for the in-game overlay.
//
// With G-SYNC the refresh rate follows the game's frames, and Windows only ever reports the
// mode (240 Hz). The real rate shows in the graphics kernel's vsync events (the
// Microsoft-Windows-DxgKrnl provider, event VSyncDPC), one per refresh of each screen. They
// are read with a real-time event trace session, which Windows allows administrators and
// members of the Performance Log Users group (SID S-1-5-32-559).
#pragma once

#include <cstdint>
#include <string>

namespace vsync {

enum class State {
    Off,            // not started
    Running,        // events are coming in (or will as soon as a screen refreshes)
    NoPermission,   // Windows refused the session: not an administrator or Performance Log User
    Failed,         // another reason; see the log
};

bool Start();     // starts the session and its reader thread; true if running
void Stop();      // stops both; also cleans up a session a crash left behind
State Current();

// Refreshes per second of that screen over the last quarter second, 0 if none were seen.
// target: the screen's VidPN target id, as TargetIdFor gives it.
double Hz(uint32_t target);

// The VidPN target id of the screen Windows calls `device` (\\.\DISPLAY1), from the
// display paths; false if it is not in use.
bool TargetIdFor(const std::wstring& device, uint32_t* target);

}  // namespace vsync
