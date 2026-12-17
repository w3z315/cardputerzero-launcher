#!/bin/sh
# Render the standard set of screens into OUTDIR with tools/screenshot.py.
#
#   tools/screen-tour.sh OUTDIR [BINARY]
#
# BINARY defaults to build/cardputerzero-launcher. With faketime installed the clock shows
# 12:00, so two runs of an unchanged build give identical PNGs; CI uses that to list the
# screens a pull request changes. Add screens here when you add a new one to the UI.
set -eu
OUT="${1:?usage: $0 OUTDIR [BINARY]}"
HERE="$(cd "$(dirname "$0")" && pwd)"
BIN="${2:-$HERE/../build/cardputerzero-launcher}"
BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"   # absolute: the tour runs inside OUTDIR
mkdir -p "$OUT"

CLOCK=
command -v faketime >/dev/null 2>&1 && CLOCK='2026-01-01 12:00:00'
shot() { python3 "$HERE/screenshot.py" --bin "$BIN" ${CLOCK:+--clock "$CLOCK"} "$@"; }

cd "$OUT"
shot 01-favourites.png e 02-all.png e 03-radio.png e e 04-games.png
shot space s n 05-search.png bksp bksp z z z 06-search-empty.png
shot tab 07-app-menu.png esc e tab x x x x 08-app-menu-all.png
shot right right down 09-selection.png s 10-sort.png
# Capture the hint after the centre note expires. The normal --clock path samples
# for another 1.2 s to filter out blinking cursors, by which time the hint is gone.
if [ -n "$CLOCK" ]; then
    FAKETIME_DONT_FAKE_MONOTONIC=1 faketime "$CLOCK" python3 "$HERE/screenshot.py" --bin "$BIN" right right down s sleep:1.1 52-sort-hint.png
else
    shot right right down s sleep:1.1 52-sort-hint.png
fi
shot p 11-settings.png ok 12-settings-display.png esc x x x ok 13-settings-look.png
shot p x x x x ok 14-settings-apps.png esc f f ok 15-settings-network.png
shot p x x ok x x x x x x x x x x ok 29-bluetooth.png x x x 30-bluetooth-device.png x x ok right sleep:0.5 ok 31-bluetooth-new-devices.png x ok right sleep:0.5 ok sleep:1 32-bluetooth-confirm-code.png
shot --battery 3 sleep:2 33-battery-empty.png
shot p x x x x x x ok x x x x x x x x x x 34-system-battery.png
shot p x x x x x x x x x ok 35-licences.png
shot q 36-system-tab.png
shot help 16-help-1.png c 17-help-2.png c 18-help-3.png
shot tab:3.5 19-lock.png
shot p x x x x x x ok 20-settings-system.png ok 24-updates.png x ok sleep:1 25-updates-checked.png esc x x x x x x x x ok 21-confirm-power-off.png
shot p x x x x x x ok x x x ok 22-confirm-ntp.png right ok 23-sudo-password.png
shot p x x x x x x ok x x x x x x x x 26-system-developer.png ok 27-what-is-adb.png esc up ok 28-confirm-adb.png
shot d 37-quick-controls.png 8 38-quick-power.png
shot d 4 sleep:0.5 right sleep:0.5 ok 6 esc sleep:1.6 39-header-badges.png
shot p x ok 40-settings-sound.png
shot p x x x x x x ok x x ok 41-settings-timezone.png
shot p x x x ok left x right esc esc e 42-grid-4x3.png
shot p x x x ok left left x left x left esc esc e 43-grid-3x1-minimal.png
shot p x x x x ok x ok 44-settings-tabs.png ok d e v ok sleep:1.6 45-settings-tab-edit.png x x x ok ok 46-settings-tab-apps.png esc esc esc esc esc q 47-custom-tab-grid.png
shot p x x x ok right x right x x right esc esc e 48-grid-6x3-selected.png
shot p x x x ok left ok 49-grid-preview.png
shot p x x x x ok x x ok ok esc f ok ok d e v ok sleep:1.6 x x x ok ok 50-hidden-assignment.png esc 51-hidden-count.png
