# Changelog

User-visible changes per release. Pull requests add a line under **Unreleased**; the section gets its version number at release time.

## Unreleased

- Customization: configurable grid columns (2–6, default 5) and rows (1–3, default 2), tile styles (glass, solid, outline, minimal), tile label visibility (always or selected only), key number badges (always, ★ only, off), start tab (★, All, last used), background dim level, extra accent colours (Blue, Red, Ice), live grid preview (`OK` in Settings → Look), and customizable categories/tabs (add, rename, reorder, show/hide, delete, and bulk-assign apps in Settings → Apps → Tabs & categories, with automatic sliding tab bar overflow handling).
- Performance: Settings now preloads audio, system, network and wallpaper lists in the background while on the main Settings page, caches responses with instant local updates (0 ms accent colour and dim switches, no redundant `wpctl`/`nmcli`/`dpkg-query` calls), uses `poll()` instead of 20 ms sleep loops in `run_cmd()`, and renders an immediate target-page loading screen whenever an uncached page is opened.

## 0.6.0 – 2026-12-17

- Architecture & CI: replaced ad-hoc screen return state with a unified screen stack; hardened GitHub Actions with concurrency cancellation, `-Werror`, script linting (`sh -n`, `shellcheck`, `py_compile`), `.deb` content/architecture verification, and updated all repository docs (`README.md` with device hero render, `AGENTS.md`, `CONTRIBUTING.md`, `SECURITY.md`).
- Device control: new Quick controls panel (**D** in the grid, or via search) for Wi-Fi, Bluetooth, Flight mode, 5 V EXT/Grove, Mute, Lock and Power (restart / power off); compact status badges in the header (Wi-Fi signal, MUTE, BT, 5V, ADB).
- Device keys everywhere: brightness (`fn+U/I`), volume (`fn+S/D`), mute (`fn+A`) and screenshots (`fn+J`, directly from `/dev/fb0`) now work while an app is running and on the lock screen, with a compact OSD bar.
- Settings: PipeWire audio output (sink) switcher in Settings → Sound, time zone picker in Settings → System, estimated battery runtime in Settings → Info, and launcher release update check in Settings → System → Updates.
- Input and apps: full Shift and Sym punctuation mapping in password and text fields; newly installed or updated apps are picked up automatically after returning from an app or background update without restarting the launcher.
- Development: `make check` runs the font, layout and hint checks and scripted flows (sudo dialog, live lock-mode change, empty-battery countdown, broken config, Bluetooth pairing) against an AddressSanitizer/UBSan build; `make fuzz` fuzzes the config and `.desktop` parsers. CI runs both.
- Fixes: the lock mode now takes effect without a restart; Settings → Apps → Visibility and Categories list every app (they stopped at 80 rows); uninstall no longer kills dpkg on a timeout; config writes check for errors and sync before replacing the file; configs with the German sort values keep their sort order.
- Display changes (dimmed, locked, off, on, unlocked) are logged with the time, and a lock screen that stays lit too long is logged as `CHECK:`. The launcher writes its state to `$XDG_RUNTIME_DIR/cardputerzero-launcher.status` for scripts.
- The "Old launcher" tile is hidden by default now that Settings cover APPLaunch's settings (Settings → Apps → Visibility brings it back; Settings → More → "Open old launcher" stays). Apps with `Terminal=true` are dimmed and marked `>_`, and starting one explains that it needs APPLaunch. Info shows the user name.
- Settings → More → Licences, and the package installs the licence texts under `/usr/share/doc/cardputerzero-launcher/`.
- Power off on an empty battery: at 3 % (adjustable in Settings → System, or never) and on battery, a 30-second countdown that any key cancels, also while locked, dark or with an app running. Settings → Info shows the battery state, current and power.
- Settings → Network → Bluetooth: on/off, device name, visibility, paired devices (connect, disconnect, remove), search and pair with PIN or code confirmation. Every radio change asks first.
- Settings → System: switch ADB over USB on and off (sudo password), with a page that explains what ADB opens up.
- Settings → System → Updates: checks the preinstalled apps against their GitHub releases, lists old → new before anything installs, and starts the stock updater (no password needed for members of the sudo group).
- Settings → System: date and time (network time on/off, set the time by hand), 5 V on the EXT and Grove ports, restart and power off. Changes that need root ask for the sudo password, which is not stored.
- Repository: contributor guide, notes for coding agents, issue and pull request templates, CI that builds the package and renders before/after screenshots of every pull request, and a PC simulator for screenshots (`tools/screenshot.py`).
- README: comparison with the stock launcher, update, uninstall and troubleshooting sections.

## 0.5.1 – 2026-12-04

First public release.

- 5 × 2 grid with number keys, tabs for favourites, all apps and categories, type-to-search that learns.
- App menu: pin to a slot, change category, hide, info, uninstall.
- Sort by name, most used or recently used; empty favourite slots fill with the most used apps.
- Own lock screen and settings (display and lock, sound, Wi-Fi and Ethernet, look, apps, device info).
- Runs as an app inside APPLaunch or, with `launcher-switch.sh install`, as the default launcher.
