// Flickerless: the in-game overlay, a small badge in the top left corner of the game's screen.
//
// A layered, topmost, click-through window that never takes focus: it shows over games in
// windowed and borderless full screen mode without touching the game itself (nothing is
// injected, so anti-cheat has nothing to object to). Over a game in exclusive full screen
// mode Windows shows the game only.
#pragma once

#include <string>

namespace overlay {

// Shows the badge on the screen Windows calls `device` (\\.\DISPLAY1), or moves it there,
// with `text` ("187 Hz"); `note` is a smaller line under it, "" for none. The dot before the
// text has the tray icon's colours: green while flicker is reduced, orange when it cannot be.
enum class Dot { None, Green, Orange };
void Show(const std::wstring& device, const std::wstring& text, const std::wstring& note, Dot dot);
void Hide();
bool Visible();
void Shutdown();

}  // namespace overlay
