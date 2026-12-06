# Flickerless for Linux (KDE Plasma)

The Linux version of Flickerless, for **KDE Plasma 6 on Wayland**. Same idea as on Windows:
a list of your games, each with an on/off switch, and the fix only while a game you
switched on has focus.

## What is different from Windows

Linux has **no refresh floor**: no driver (NVIDIA, AMD or Intel) offers a "never below X Hz"
setting there yet. So on Linux the fix is the strongest one: **VRR is switched off on the
game's screen while it has focus**, and the screen's own VRR setting comes back 1.5 s after
it loses focus, when Flickerless quits, or (after a crash) at the next start. That stops the
flicker completely, at the cost of VRR in that game.

| | Windows | Linux |
| --- | --- | --- |
| The fix | NVIDIA refresh floor (steady, half, three quarters) | VRR off on the game's screen |
| Games found | Steam, Epic, GOG, EA, Ubisoft, Xbox, added | Steam (native and Proton, also Flatpak), Heroic (Epic, GOG), added |
| Following the focus | Windows events | a small KWin script |
| Window | Windows 11 style | Qt, takes on the KDE theme |
| Not yet | | flicker test, hotkey, updates |

The program list (`apps.txt`) has the same format on both systems. A Proton game is listed by
its Windows exe (`eldenring.exe`), exactly as on Windows; a native game by its program name.

## Download

`Flickerless-x86_64.AppImage`: one file with Qt included. Make it executable and run it:

```sh
chmod +x Flickerless-x86_64.AppImage
./Flickerless-x86_64.AppImage
```

It needs a distro from 2024 or later (glibc 2.39: Kubuntu 24.04, KDE neon, Fedora 40, Arch,
openSUSE Tumbleweed and newer) and FUSE, which most desktops have. Build it with
`RUNTIME=/path/to/runtime-x86_64 bash linux/make-appimage.sh`.

## Building

Needs Qt 6 (Widgets, D-Bus), CMake and a C++17 compiler. On KDE neon, Kubuntu or Debian:
`sudo apt install qt6-base-dev cmake g++`; on Arch: `sudo pacman -S qt6-base cmake`;
on Fedora: `sudo dnf install qt6-qtbase-devel cmake gcc-c++`.

```sh
cd linux
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/flickerless
```

It needs `kscreen-doctor` (part of KDE Plasma) to switch VRR.

## How it works

- **Focus:** on Wayland, programs cannot watch other programs' windows, but KWin can run a
  script that does. Flickerless loads a tiny one (through KWin's scripting D-Bus interface)
  that calls Flickerless's D-Bus method `Focus(pid, screen)` on every window switch. The pid
  is turned into a program name from `/proc`; for Proton and Wine games, the Windows exe in
  the command line.
- **VRR:** `kscreen-doctor output.<screen>.vrrpolicy.never`, and the screen's own policy back
  afterwards. The policy to put back is saved first, so a crash is undone at the next start.
- **Settings:** `~/.config/flickerless` (`settings.ini`, `apps.txt`, `log.txt`).
- **Start at login:** `~/.config/autostart/flickerless.desktop`.

## Tests

```sh
cd linux && cmake --build build && QT_QPA_PLATFORM=offscreen ./build/linux_test
bash linux/tests/e2e.sh
```

`linux_test` covers recognising native and Proton programs, finding games in a made-up home
folder (Steam with a second library and a linked folder, Heroic Epic and GOG, added games)
and reading screens through a stand-in `kscreen-doctor`. `e2e.sh` runs the real program on
its own D-Bus session with fake games and a stand-in `kscreen-doctor`: VRR off and back on,
the alt-tab delay, Proton games, a screen without VRR, quitting, crash recovery, a second
start, and the fix switched off.
