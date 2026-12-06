<p align="center">
  <img src="res/icon-preview.png" width="128" alt="Flickerless icon">
</p>

<h1 align="center">Flickerless</h1>

A small Windows app that stops the brightness flicker G-SYNC monitors show while a game or
program draws at a low or uneven frame rate. It lists the games installed on your PC, and
you switch the fix on for the ones that flicker.

One small exe, no installer, no dependencies. It sleeps until the focused window changes
and injects nothing into other programs, so anti-cheat and overlays are not affected.

Based on [VRR De-Flickerer](https://github.com/snaketech-tu/vrr-deflicker) by SnakeTech
(Apache License 2.0). See [What Flickerless changes](#what-flickerless-changes).

## Quick start

1. Build `Flickerless.exe` (see [Building](#building)) and run it. It opens its window and
   then lives in the system tray, next to the clock. The exe is not signed, so Windows
   SmartScreen may warn about an unknown publisher: choose *More info*, then *Run anyway*.
2. The **Games** page lists every game it found. All start **off**. Switch on the ones that
   flicker.
3. While a switched-on game has focus, the display's refresh rate is kept from dropping low
   enough to flicker. G-SYNC stays on and the screen does not go black.

Click the tray icon to open the window again; right-click it for the menu.

## The window

| Page | What is there |
| --- | --- |
| **Games** | Every game found in Steam (all libraries), Epic Games, GOG, the EA app, Ubisoft Connect, the Xbox app, and the games you added. Each has an on/off switch, and while on, a drop-down for how far the refresh rate may drop (see below). Under the name is the exe the fix follows; when a game has more than one, click it to pick another. *Search games* filters the list, *Look again* scans again, *Add game* adds a game no launcher knows about: pick its exe. |
| **Programs** | Everything else on the fix list: browsers, chat programs, anything added with the hotkey. *Add program* puts one on the list by its exe; it is kept steady while it has focus. |
| **Settings** | The fix itself on or off, start with Windows, the hotkey, the games you added, notifications, the flicker test, updates, and the log. |

The window follows Windows' light or dark theme and accent colour. Games show their own icon.

**Renaming a game:** double-click its name, or right-click the game and choose *Rename*.
Enter keeps the new name, Esc cancels; *Use the found name* in the same menu gives the old
one back. Games you added are named by their exe's product name where it has one
(Wow.exe: World of Warcraft), else by their folder. Right-click one and choose *Remove from
the list* to take it off again (or remove it in Settings).

**Switching a game on while it runs** needs no restart of anything: switch it on in the
window (or press the hotkey in the game), and the fix is there as soon as the game has focus.

**Notifications:** a short one when the fix starts for a game ("Fix on for ELDEN RING: never
below 82 Hz") and when it stops; not again for the same game within a minute, so alt-tabbing
stays quiet. Switch them off in Settings.

## Updates

Once a day (and in Settings with *Check now*) Flickerless asks GitHub for the latest release
of this repository. When there is a newer one it shows one notification, and Settings and the
tray menu offer *Update to vX*. Nothing is installed until you choose that. Then it downloads
the release's `Flickerless.exe` over HTTPS, checks it against the SHA-256 checksum GitHub
publishes for it and that it is a 64-bit Windows program, puts it in place of the running exe,
and starts it. If any step fails, the old version stays. Switch the daily look off in
Settings.

To publish an update: raise `kVersion` in `src/update_core.h` and the version in
`res/app.rc` and `res/app.manifest`, build, and make a GitHub release tagged `vX.Y.Z` with
`Flickerless.exe` attached (and the zip, for people downloading by hand).

**How the exe is picked** (for games from a launcher; a game you add uses the exe you
picked): the game's own folder is searched (5 levels deep) for exe files.
Installers, crash reporters, anti-cheat, redistributables and helper programs are left out.
The rest are ranked: an Unreal Engine `*-Shipping.exe` first (the exe in such a game's main
folder only starts it), then the exe the launcher names, then the one whose name matches the
game's, then the biggest. Nothing is read but file names, sizes and the launchers' own lists.

**Hotkey:** **Ctrl+Alt+Shift+V** adds the program or game in front to the list, or takes it
off. Change it with for example `hotkey=Ctrl+Alt+F10` in `settings.ini` and restart the app;
`hotkey=none` switches it off.

## Flicker test

To check that everything works on your PC: **Settings > Flicker test > Start the test**, or
*Flicker test...* in the tray menu. It fills the screen with dark grey and draws at a
deliberately uneven frame rate with Direct3D in flip mode, so G-SYNC follows it the way it
follows a game.

| Key | |
| --- | --- |
| **Space** | The fix on or off for the test (starts on). |
| **1** to **4** | Pattern: jumping between 20 and 60 fps, loading-screen bursts, steady 30 fps, a slow 40 to 70 fps sweep. |
| **F** | How far the rate may drop: steady, or the floors for games. |
| **Up / Down** | Background brightness. Flicker is easiest to see on dark grey. |
| **H** | Hide the text. **Esc** ends the test. |

The panel shows the frame rate, what Flickerless is doing (*refresh floor on: steady 165 Hz*
and so on) and what the driver says about the display. **What to expect:** with the fix
off, a G-SYNC OLED or VA panel flickers in brightness, and its refresh counter (in the
monitor's menu) jumps around; with the fix on, it stays even and the counter holds still.
If it does not flicker even with the fix off, check that G-SYNC is on in the NVIDIA Control
Panel, set to *full screen mode* or *windowed and full screen mode*.

## Linux

There is a Linux version for KDE Plasma 6 in [`linux/`](linux/README.md). Linux drivers have
no refresh floor, so there the fix switches VRR off on the game's screen while it has focus.

## Requirements

- Windows 10 or 11, 64-bit.
- An NVIDIA GPU with a G-SYNC or G-SYNC Compatible display, with G-SYNC switched on.
- No administrator rights.

## How it fixes it

With variable refresh rate (VRR) the monitor refreshes whenever the focused program delivers
a frame. A program drawing at 20 to 50 fps, or in bursts, drags the refresh rate down and
makes it jump around. Many panels, OLED and VA in particular, change brightness slightly with
the refresh rate, and those jumps are the flicker.

Flickerless sets a **refresh floor** through NVIDIA's NVAPI: it shortens the longest time the
driver may wait between two refreshes. While a switched-on game or program has focus, the
panel cannot drop below that floor. This is a timing limit, not a mode change, so the screen
does not blank. It is put on at once when the program takes focus and taken off 1.5 seconds
after it loses focus, when the app exits, and when Windows shuts down.

### How far the rate may drop

| Choice | While it has focus | Meant for |
| --- | --- | --- |
| **Steady** (full rate) | The display stays at its full rate. No flicker, no VRR. | Desktop programs. |
| **Never below half** the full rate | The rate moves freely above half the full rate. VRR keeps working; the slow rates that flicker most are cut off. | Games. The default for a game switched on in the window. |
| **Never below three quarters** | Less room, less flicker. VRR only helps above that rate. | Games that still flicker. |

The drop-down shows the numbers for your display (on a 165 Hz display: 165, 82 and 124 Hz),
and leaves out a choice that would change nothing because your display does not go that low.
For any other value, write the number of Hz after the program's name in `apps.txt`, for
example `mygame.exe 100`.

## Experimental fixes (hidden)

The original app has two more fixes that have only been tested against emulated drivers, not
real hardware: switching AMD FreeSync off while a listed program has focus, and an NVIDIA
driver setting that changes when frame doubling starts. Flickerless hides both. To show them
in the tray menu anyway, add `experimental=1` to `settings.ini` and restart the app. They
work as described in the [original README](https://github.com/snaketech-tu/vrr-deflicker#readme).

## Good to know

- **The fix covers the whole display**, not one window.
- **Undoing everything:** exit the app. It changes nothing on the system besides its own
  folder and, if you switch on *Start with Windows*, one autostart entry.
- **If the app is killed while the floor is on**, it takes it off the next time it starts.
- **Games with the same exe name** (rare, for example two games that both use `game.exe`)
  share one switch, because the fix recognises a program by its exe name.
- Settings, the program list (`apps.txt`) and the log are in `%APPDATA%\Flickerless`.

## Building

MinGW-w64, no other dependencies.

```sh
sh build.sh             # Linux, cross-compiles; needs g++-mingw-w64-x86-64
CROSS= sh build.sh      # Windows, in an MSYS2 MinGW shell
```

## Tests

```sh
bash tests/run.sh
```

1. **Unit tests** for the portable logic: list parsing, focus timing, hotkeys, the floor's
   arithmetic (`tests/core_test.cpp`), and the game finder: Steam's library and manifest
   files, Epic's manifests, the Xbox app's game config, and picking the right exe
   (`tests/games_test.cpp`), and the updater: versions and GitHub's release answers
   (`tests/update_test.cpp`).
2. **Vendor header check:** the hand-written driver declarations against NVIDIA's and AMD's
   SDK headers (downloads them).
3. **End-to-end under Wine:** the real exe against mock driver DLLs, including that the
   experimental fixes stay hidden by default and that the games window finds fake Steam and
   games added by their exe, that the flicker test holds the floor while it has focus and lets Space
   switch it, that an update is installed only when it matches its checksum (with the exe
   swapped and the new copy started), the notifications, and the names you give games.

## Source layout

| File | Role |
| --- | --- |
| `src/main.cpp` | The app: tray icon, menu, hotkey, following the focus. |
| `src/ui.*` | The main window. |
| `src/games.*`, `src/games_core.h` | Finding installed games and their exe files. |
| `src/flicker_test.*` | The flicker test. |
| `src/update.*`, `src/update_core.h` | Updates from GitHub releases. |
| `src/nvidia.*`, `src/nvidia_abi.h` | NVIDIA refresh floor through NVAPI. |
| `src/lfc.*` | NVIDIA frame doubling setting (experimental, hidden). |
| `src/amd.*`, `src/adlx_abi.h` | AMD FreeSync switch through ADLX (experimental, hidden). |
| `src/config.*` | Settings, program list, start with Windows. |
| `src/core.h` | Portable logic shared with the unit tests. |
| `src/util.*` | Logging, text files, process lookup. |
| `res/` | Icon, manifest, version info. `tools/make_icon.py` draws the icon. |
| `tests/` | The tests above and the mock drivers. |

## What Flickerless changes

Compared with VRR De-Flickerer at commit `1a58882`:

- New name throughout: `Flickerless.exe`, `%APPDATA%\Flickerless`, its own autostart entry.
- A main window listing installed games with an on/off switch each (off until switched on),
  a Programs page and a Settings page, in the style of Windows 11.
- The AMD and frame doubling fixes hidden unless `experimental=1`.
- A click on the tray icon opens the window; starting the exe again brings it to the front.
- First run opens the window and shows a short notification instead of a dialog.
- A built-in flicker test.
- Game icons, notifications when the fix starts or stops, updates from GitHub releases.
- A new icon, and new tests.

## Disclaimer

An independent project, not affiliated with or endorsed by NVIDIA, AMD, Valve, Epic Games,
GOG, Electronic Arts, Ubisoft or Microsoft.

## License

Apache License 2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE). Based on VRR De-Flickerer,
Copyright 2026 SnakeTech.
