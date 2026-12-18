# CardputerZero Launcher

[![Build](https://github.com/w3z315/cardputerzero-launcher/actions/workflows/build.yml/badge.svg)](https://github.com/w3z315/cardputerzero-launcher/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/w3z315/cardputerzero-launcher)](https://github.com/w3z315/cardputerzero-launcher/releases/latest)
[![MIT licence](https://img.shields.io/github/license/w3z315/cardputerzero-launcher)](LICENSE)

A keyboard-first launcher for the [M5Stack CardputerZero](https://docs.m5stack.com/en/CardputerZero) that works on the **stock M5Stack system**. [Install one Debian package](#install) and try it as an app. Keep your SD card, installed apps and APPLaunch settings. You can [make it the default](#make-it-the-default-launcher) or [switch back](#switch-back-to-the-stock-launcher) with one command.

Choose a [grid and tabs](#customise-the-grid-and-tabs) that fit your apps. On ★, your ten favourites keep their number keys even when they span several pages. Press **Space** to search apps and settings, **D** for quick controls or **P** for settings.

The launcher is a single C program that draws straight into the 320×170 framebuffer and reads the built-in keyboard through evdev. It links against libc and libm and loads `libsystemd.so.0` for Bluetooth. See [resource usage](#resource-usage) for measurements on a CardputerZero.

This is a community project, not affiliated with M5Stack.

| CardputerZero | CardputerZero Transparent Black |
|---|---|
| ![M5Stack CardputerZero showing the CardputerZero Launcher](screenshots/hero.jpg) | ![M5Stack CardputerZero Transparent Black edition showing the CardputerZero Launcher](screenshots/hero-translucent.jpg) |

| Favourites | All apps | Search |
|---|---|---|
| ![Favourites tab: ten tiles with number keys](screenshots/favourites.png) | ![All apps, sorted A to Z](screenshots/all.png) | ![Search results while typing](screenshots/search.png) |

| App menu | Settings | Key help |
|---|---|---|
| ![App menu with pin, category, hide, info and uninstall](screenshots/menu.png) | ![Settings overview](screenshots/settings.png) | ![Key help page](screenshots/help.png) |

<sub>Screenshots are rendered on a PC from the real code with the stock apps installed (see [Screenshots](CONTRIBUTING.md#screenshots)).</sub>

## Contents

- [Compared with the stock launcher](#compared-with-the-stock-launcher)
- [Resource usage](#resource-usage)
- [Install](#install)
- [Make it the default launcher](#make-it-the-default-launcher)
- [Update](#update)
- [Switch back to the stock launcher](#switch-back-to-the-stock-launcher)
- [Uninstall](#uninstall)
- [Customise the grid and tabs](#customise-the-grid-and-tabs)
- [Keys](#keys)
- [Files and settings](#files-and-settings)
- [Troubleshooting](#troubleshooting)
- [Known limits](#known-limits)
- [Build from source](#build-from-source)
- [Contributing](#contributing)

## Compared with the stock launcher

The CardputerZero ships with APPLaunch. This launcher reads the same app list, including apps installed from the App Store or your own `.deb`. It respects APPLaunch’s hidden apps by default. Change their visibility in **Settings → Apps → Visibility** without affecting APPLaunch.

| | Stock launcher (APPLaunch 0.6) | This launcher |
|---|---|---|
| Home screen | Carousel, three apps visible, one at a time in focus | 5 × 2 by default, adjustable from 2 × 1 to 6 × 3 |
| Starting an app | Arrow to it, one app per key press, then Enter | Press **1 … 0** for a favourite slot or one of the first ten tiles on a page. Use arrows and Enter for any tile. |
| Finding an app | Scroll through the carousel | **Space** opens search: matches name, description, package and category, ignores case and accents, and also finds settings |
| Search learns | No | The app you start for a query moves to the top next time |
| Favourites | No | ★ tab with 10 fixed slots; empty slots fill with your most used apps (can be turned off) |
| Groups | No | All apps plus up to eight category tabs. Rename, reorder or hide tabs and assign apps individually. |
| Order | Installation time | A–Z, most used or recently used (**S** switches); new, never started apps are marked |
| Hide, pin, recategorise | Hide and reorder in the settings, away from the app | **TAB** on the app: pin to a slot, category, hide, info, uninstall |
| Uninstall an app | App Store | App menu → Uninstall (asks for your sudo password) |
| Lock | Locks after 30–60 s idle; any key, then TAB, then Enter | Dims first, then locks or only turns the display off (your choice); TAB, then Enter unlocks; hold TAB 3 s to lock now |
| Lock screen and look | APPLaunch's lock picture | Its picture or your own PNGs; grid background and accent colour can follow the picture; optional lock sounds |
| Settings | Inside the launcher | Own settings for display & lock, sound (including audio output), Wi-Fi, Ethernet & Bluetooth, look, apps, system (updates, date/time/timezone, 5 V EXT/Grove, ADB, restart/power off), licences and device info; **D** opens Quick controls, **fn+H** shows key help |
| Built-in CLI/SSH pages | Inside the launcher | Not built in; the **Old launcher** option in Settings opens APPLaunch if needed |
| Apps with `Terminal=true` | Supported | Not yet |
| Made with | C++ and LVGL | C with direct framebuffer drawing |

Brightness (fn+U/I), volume (fn+A/S/D), screenshots (fn+J) and ending a running app (hold ESC) work as in the stock launcher.

## Resource usage

The [v0.7.1 arm64 package](https://github.com/w3z315/cardputerzero-launcher/releases/tag/v0.7.1) is about **183 KiB** to download and takes about **0.5 MiB** on disk.

We measured v0.7.1 as the default launcher on one CardputerZero running Debian 13.7 with the 5 × 2 grid. Each row covers one minute with no input and no app open.

In each state, median RAM use was **2.25 MiB (0.44%)** by PSS and **3.69 MiB (0.72%)** by RSS, with **0 MiB of swap**. We took 60 samples per state, one per second. RAM percentages use 512 MiB of [physical memory](https://docs.m5stack.com/en/CardputerZero#specifications) as the baseline.

| Launcher state | CPU time in 60 s | Average CPU (one core) | Context switches |
|---|---:|---:|---:|
| Home screen, first minute after launcher restart | 835.11 ms | 1.39% | 129 |
| Home screen after unlocking | 22.74 ms | 0.038% | 48 |
| Locked, display off | 1.78 ms | 0.0030% | 14 |

In these runs, the launcher used **20.96 ms less CPU time (92%)** and made **34 fewer context switches (71%)** with the display off than on the unlocked home screen. Battery life was not measured.

For the first 30 seconds after startup, the launcher redraws the screen twice a second so it appears as soon as the boot logo clears. With the display off, it waits for input, Bluetooth events or the next battery check.

<details>
<summary>Check memory on your CardputerZero</summary>

**PSS** counts private RAM plus the launcher's share of shared pages. **RSS** counts those shared pages in full. Don't add the two.

If the launcher is running as your default, run these commands as your normal user. They show a single snapshot. Your app list, wallpaper and other activity can change the numbers.

```sh
pid=$(systemctl --user show -p MainPID --value cardputerzero-launcher.service)
awk '/^(Pss|Rss|Swap):/ {printf "%s %.2f MiB\n", $1, $2 / 1024}' "/proc/$pid/smaps_rollup"
```

</details>

## Install

You need a CardputerZero with the stock system image (APPLaunch installed), a network connection or an SD card to copy a file, and a terminal on the device (SSH, or the CLI page in the stock launcher).

1. Download `cardputerzero-launcher_<version>_arm64.deb` from the [latest release](https://github.com/w3z315/cardputerzero-launcher/releases/latest).
2. Copy it to the device, for example `scp cardputerzero-launcher_*_arm64.deb <user>@<device>:`
3. Install it on the device:

   ```sh
   sudo apt install ./cardputerzero-launcher_*_arm64.deb
   ```

   (`sudo dpkg -i …` works as well.)

Open **Launcher** from the stock launcher to try it. Hold ESC for 3 seconds to return to APPLaunch. Nothing else on the device changes, apart from a small system service that hands the display over from the boot logo when this launcher is the default (it does nothing otherwise).

## Make it the default launcher

Run this on the device as your normal user, **not** with sudo:

```sh
sh /usr/share/cardputerzero-launcher/launcher-switch.sh install
```

This saves the current state to `~/launcher-backup-<date>/`, disables `APPLaunch.service` and enables `cardputerzero-launcher.service`. The stock launcher stays installed and remains reachable through **Settings → More → Open old launcher** (or you can unhide the **Old launcher** tile under **Settings → Apps → Visibility**). Check the state at any time with:

```sh
sh /usr/share/cardputerzero-launcher/launcher-switch.sh status
```

## Update

Download the arm64 package from the [latest release](https://github.com/w3z315/cardputerzero-launcher/releases/latest) and install it over the old one. Your favourites and settings are kept. For v0.7.1, run the following command on the device.

```sh
sudo apt install ./cardputerzero-launcher_0.7.1_arm64.deb
```

If it is your default launcher, restart it to load the new version (or reboot):

```sh
systemctl --user restart cardputerzero-launcher.service
```

The version is shown at the bottom right of the key help (fn+H) and by `/usr/share/APPLaunch/bin/cardputerzero-launcher --version`.

> [!NOTE]
> A system update that upgrades the `applaunch` package turns APPLaunch back on. Run `launcher-switch.sh install` again afterwards.

## Switch back to the stock launcher

```sh
sh /usr/share/cardputerzero-launcher/launcher-switch.sh restore
```

APPLaunch is enabled and started again, this launcher's service is disabled. The package stays installed, so you can still start **Launcher** from inside APPLaunch, or switch over again later.

## Uninstall

1. If this is your default launcher, switch back first. This matters: removing the package while it is the default leaves the device without a launcher on the next boot.

   ```sh
   sh /usr/share/cardputerzero-launcher/launcher-switch.sh restore
   ```

2. Remove the package:

   ```sh
   sudo apt remove cardputerzero-launcher
   ```

   This removes the program, its services and the **Launcher** entry, and disables the boot logo service.

3. Optional, to remove every trace in your home directory:

   ```sh
   rm -rf ~/.config/cardputerzero-launcher   # favourites, settings, usage counters
   rm -rf ~/launcher-backup-*                 # backups made by launcher-switch.sh install
   ```

   Screenshots you took with fn+J stay in `~/Pictures/Screenshots/`.

APPLaunch's own settings are never written by this launcher, so there is nothing to undo there.

**Removed the package without switching back first?** Log in over SSH as your normal user and run:

```sh
systemctl --user disable cardputerzero-launcher.service
systemctl --user enable --now APPLaunch.service
```

## Customise the grid and tabs

Open **Settings → Look** to set the number of columns (2–6) and rows (1–3). Use **Z/C** to change a value. Press **OK** on Columns, Rows, Tile style, Tile labels, Key numbers or Accent colour to preview the grid. Press any key to return. Changes are saved as you go.

| 3 × 1, minimal | 4 × 3, glass | 6 × 3, selected label only |
|---|---|---|
| ![Wide tiles with descriptions](screenshots/grid-3x1.png) | ![Twelve apps on a page](screenshots/grid-4x3.png) | ![Compact grid with one label](screenshots/grid-6x3.png) |

**Start tab** opens favourites, All or the last tab you used. Choose glass, solid, outline or minimal tiles. You can show labels only on the selected tile and hide number badges without disabling the keys. Adjust the background and accent colour under **Theme**. **Reset look to defaults** restores the original grid and theme, sort order and automatic filling of empty slots.

| Look | Apps | Tabs & categories |
|---|---|---|
| ![Grid controls](screenshots/look.png) | ![App settings](screenshots/apps.png) | ![Category list](screenshots/tabs.png) |

Open **Settings → Apps → Tabs & categories** and choose **+ Add category**. Type a name and press **OK**. In **Assign apps**, press **OK** to move an app into the category.

You can have up to eight categories, including the four defaults. Select a category to rename it or change its **Tab position**. Each app belongs to one category. Tabs with no visible apps stay out of the header unless you set **Show in header** to **always**. Hiding a tab leaves its apps in All. Assigning a hidden app keeps it hidden. Use **Settings → Apps → Visibility** to show it.

| Edit a category | Assign apps | Custom tab |
|---|---|---|
| ![Name, visibility and tab position](screenshots/edit-tab.png) | ![Calculator assigned to the dev tab](screenshots/assign.png) | ![The dev tab with Calculator](screenshots/custom.png) |

## Keys

In the grid:

| Key | Action |
|---|---|
| F X Z C, or fn + F X Z C (arrows) | Move the selection; at the edge, go to the next page |
| 1 … 0 | On ★, start the fixed favourite slot, even on another page. Elsewhere, start one of the first ten tiles on this page. Use arrows and OK for the rest. |
| OK (Enter) | Start the selected app; on an empty ★ slot, choose an app for it |
| Space | Search |
| Q / E | Previous / next tab |
| S | Sort order: A–Z, most used, recently used |
| D | Quick controls: Wi-Fi, Bluetooth, flight mode, 5 V EXT/Grove, mute, lock, power |
| P | Settings |
| TAB | App menu: pin to a slot, category, hide, info, sort order, uninstall |
| TAB held 3 s | Lock (TAB, then Enter unlocks) |
| ESC | Return to ★. On ★, select slot 1. |
| ⌫ | Select the app you started last |
| fn+H | Key help |

In search: type to filter, fn+F / fn+X to choose a hit, fn+L / fn+M to jump three hits, OK to start, TAB for the hit's app menu, ESC to close.

Brightness, audio and screenshot keys also work on the lock screen and while an app is running.

| Key | Action |
|---|---|
| fn+U / fn+I | Brightness down / up |
| fn+A | Mute / unmute |
| fn+S / fn+D | Volume down / up |
| fn+J | Screenshot to `~/Pictures/Screenshots/` |
| ESC held 1.5 s | End the running app and return to the grid |
| ESC held 3 s | Return to APPLaunch when running inside it |

## Files and settings

| Path | What |
|---|---|
| `/usr/share/APPLaunch/applications/*.desktop` | The app list, shared with the stock launcher. Read only. |
| `~/.config/cardputerzero-launcher/config.json` | Favourites, grid layout, tabs, app assignments, hidden apps, sort order, theme, lock and usage counters. Written by the settings; a damaged file is kept aside and defaults are loaded. |
| `~/.config/cardputerzero/config.json` | APPLaunch's settings. Read for defaults (brightness, idle time, hidden apps), never written. |
| `~/Pictures/Sperrbilder/*.png` | Your own lock screen pictures, chosen in Settings → Look. |
| `~/Pictures/Screenshots/` | Screenshots taken with fn+J. |
| `/usr/share/cardputerzero-launcher/` | `launcher-switch.sh` and the boot logo helper. |

## Troubleshooting

**The boot logo stays on screen after switching.** The system's boot logo service only lets go of the display for APPLaunch. The package ships `cardputerzero-launcher-splash.service` to stop it once this launcher runs. Check it with `systemctl status cardputerzero-launcher-splash.service`; it should be enabled. Reinstalling the package enables it again.

**APPLaunch is back after a system update.** Expected: the `applaunch` package re-enables itself. Run `launcher-switch.sh install` again.

**"Keyboard not found" on screen.** The launcher looks for the built-in TCA8418 keyboard under `/dev/input` and retries every two seconds. Check that the device exists (`ls /dev/input/by-path/`) and that your user may read it.

**An app hangs.** Hold ESC for 1.5 seconds to end it.

**Logs**, when running as the default launcher:

```sh
journalctl --user -u cardputerzero-launcher -b --no-pager | tail -50
```

## Known limits

- Apps with `Terminal=true` do not start yet (they are marked `>_` and can be started via APPLaunch).
- Uninstalling an app from the menu runs `sudo dpkg -r` and may ask for your sudo password.
- Tested on one CardputerZero. Use at your own risk, and see [Switch back](#switch-back-to-the-stock-launcher) if anything goes wrong.

## Build from source

On a PC with Docker or Podman, cross-compiled for arm64:

```sh
./build.sh                # writes dist/cardputerzero-launcher_<version>_arm64.deb
```

On the device itself (needs `gcc` and `make`):

```sh
make deb
```

The package version defaults to the version in `src/main.c`. Run `./build.sh 0.7.1` or `make deb VERSION=0.7.1` to set the package version explicitly. This leaves the version shown in the launcher unchanged.

`make` alone builds a binary for the machine you are on. On a Linux PC you can run checks and take screenshots in the simulator without a device:

```sh
make
make check
tools/screenshot.py home.png space m u search.png
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for the simulator, the checks and how the code is laid out.

## Contributing

Bug reports, ideas and pull requests are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) first. The short version: keep it small and dependency-free, run the checks, and **show a before/after screenshot for every change that is visible on screen**. Coding agents find their notes in [AGENTS.md](AGENTS.md).

## Licence

[MIT](LICENSE). Bundled third-party material (stb_image, DejaVu glyphs) is listed in [THIRD_PARTY.md](THIRD_PARTY.md).
