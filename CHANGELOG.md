# Changelog

## 1.2.0

From VRR De-Flickerer 1.2.0 (upstream), brought into Flickerless:

- The refresh floor goes only on the monitor the game is on. Other monitors keep their full VRR range.
- If the NVIDIA driver doesn't answer at logon or while it restarts, Flickerless pauses and asks again (after 10 seconds, then less and less often, up to every 5 minutes). It also asks as soon as the displays change.
- After a display change or waking from sleep, a display that is still owed its own range gets it back.
- If a display keeps refusing the floor, Flickerless gives up after three tries in a row instead of retrying forever.
- An old noted range the display no longer accepts (changed with CRU, or another monitor) is corrected.
- Less work in the background: the driver library stays loaded for a minute after use and is then unloaded, the timer fires only when something is due, and edits to apps.txt are noticed without polling.
- settings.ini is written only when something changed, and written safely (to a temporary file first).
- Store apps and games behind anti-cheat are recognised.
- Autostart follows the exe if it was moved.
- The release exe has no test switches; the tests use a separate test build.

Flickerless itself:

- The in-game overlay also shows whether flicker is being reduced: a green dot with the setting in use, or an orange one when it can't be.
- Settings no longer repeats "Games you added": games are added in the Games tab, and removed there with a right-click.
- Only screens with G-SYNC are worked on: a game on a TV or a monitor without G-SYNC is left alone (no floor, no notification, no orange dot, no overlay).
- In-game overlay, switched per game with a slider in the Games and Programs tabs (also for a game whose fix is off): the screen's live refresh rate in the top left corner while that game is in front, read from Windows' own vsync events. It needs to be in the Performance Log Users group once (Settings has the command). Click-through, never takes focus, injects nothing into the game; windowed and borderless full screen only.
- New Monitors tab: your G-SYNC screens (screens without G-SYNC, such as a TV, are left out), with their refresh rate, what Flickerless is doing on each right now, and a switch to turn flicker reduction off for a screen.
- The tray icon shows a green dot while it reduces flicker for the game in front, and an orange dot when a listed game is in front but nothing can be done right now (G-SYNC off, the fix switched off, the driver not answering). Hovering shows the game's name and the setting.
- The app now says "Reduce flicker" instead of "Fix flicker".
- GitHub Actions: every push is built and tested, and a version tag builds and publishes the release. The in-app updater picks that release up.

Fixed in a code review:

- "Check now" said GitHub could not be reached when there was simply no release yet.
- Letters outside ASCII (such as æ, ø and å) in game names and paths were garbled each time the settings were saved, so an added game in such a folder was lost.
- An editor that saves apps.txt by deleting and renaming it could get the whole list replaced by the default one (on Linux: emptied).
- A game stayed "left alone" if G-SYNC came on, or the driver finished starting, without Windows announcing a display change. The screen is now looked at again when the game comes to the front.
- The Monitors tab could name the wrong program, or keep saying "Reducing flicker now" after the game lost focus.
- Renaming a game while a scan finished could rename another game.
- The overlay asked the display driver for the screen's number four times a second; now once.
- The flicker test says so when it was started on a screen without G-SYNC.

## 1.1.0

- Games list (Steam, Epic, GOG, EA, Ubisoft, Xbox), Add game / Add program by exe, renaming, game icons.
- Flicker test, notifications when the fix starts or stops, auto-update from GitHub releases.
- Linux version for KDE Plasma 6 (AppImage).

## 1.0.0

- First version, forked from VRR De-Flickerer by SnakeTech.
