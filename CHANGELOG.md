# Changelog

User-visible changes per release. Pull requests add a line under **Unreleased**; the section gets its version number at release time.

## Unreleased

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
