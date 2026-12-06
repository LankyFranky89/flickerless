// Flickerless for Linux: switches VRR on a screen through KDE Plasma's kscreen-doctor.
//
// Linux has no refresh floor (no driver offers one), so the fix here is the strongest one:
// VRR off on the game's screen while it has focus. Each screen's own policy (never, always,
// automatic) is remembered and put back; the settings keep it too, so a crash is undone at
// the next start.
#pragma once
#include <QString>

#include <map>
#include <vector>

namespace vrr {

// KScreen's VRR policies, as kscreen-doctor's JSON gives them.
enum Policy { Never = 0, Always = 1, Automatic = 2 };

struct Screen {
    QString name;          // "DP-1"
    bool enabled = false;
    bool capable = false;  // the screen can do VRR at all
    int policy = Automatic;
    int hz = 0;            // current refresh rate, 0 if not known
};

bool Available();                       // kscreen-doctor is installed
std::vector<Screen> Screens();          // empty if kscreen-doctor failed
bool SetPolicy(const QString& screen, int policy);
const char* PolicyWord(int policy);     // "never", "always", "automatic"

}  // namespace vrr
