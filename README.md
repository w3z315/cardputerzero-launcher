# CardputerZero Launcher

An app launcher for the [M5Stack CardputerZero](https://docs.m5stack.com/en/CardputerZero): tabs for favourites and categories, a 5×2 grid with number keys, type-to-search, a lock screen and its own settings. Written in C with no dependencies besides libc/libm. It draws straight into the 320×170 framebuffer and reads the built-in keyboard through evdev.

This is a personal project, not affiliated with M5Stack.

| Favourites | All apps | Search |
|---|---|---|
| ![Favourites](screenshots/favourites.png) | ![All apps](screenshots/all.png) | ![Search](screenshots/search.png) |

| App menu | Settings | Key help |
|---|---|---|
| ![App menu](screenshots/menu.png) | ![Settings](screenshots/settings.png) | ![Key help](screenshots/help.png) |

Screenshots are rendered on a PC with the stock apps.

## Install

Download the `.deb` from the [latest release](../../releases/latest), copy it to the device and run:

```sh
sudo dpkg -i cardputerzero-launcher_*_arm64.deb
```

It now appears as **Launcher** inside the stock launcher (APPLaunch) and runs like any other app. Try it this way first.

## Use it instead of the stock launcher

Run on the device as your normal user, not with sudo:

```sh
sh /usr/share/cardputerzero-launcher/launcher-switch.sh install   # switch over
sh /usr/share/cardputerzero-launcher/launcher-switch.sh status    # show both services
sh /usr/share/cardputerzero-launcher/launcher-switch.sh restore   # back to APPLaunch
```

`install` saves the previous state to `~/launcher-backup-<date>/`, disables `APPLaunch.service` and enables `cardputerzero-launcher.service`. Nothing is deleted. The stock launcher stays reachable under *System → Old launcher*.

Run `restore` **before** removing the package:

```sh
sudo dpkg -r cardputerzero-launcher
```

## Keys

| Key | Grid |
|---|---|
| F X Z C or arrows | move; next page at the edge |
| 1 … 0 | start tile |
| OK | start selection |
| Space | search |
| Q / E | previous / next tab |
| S | sort order: A–Z, most used, recently used |
| P | settings |
| TAB | app menu (pin, category, hide, info, uninstall) |
| TAB held 3 s | lock; TAB then ENTER unlocks |
| ESC | back to ★ |
| ⌫ | select the last started app |
| fn+H | key help |
| fn+U / I | brightness |
| fn+A / S / D | mute, volume down / up |
| fn+J | screenshot |
| ESC held 1.5 s in an app | end the app and return |

In search: type to filter, fn+F / X to choose, OK to start, ESC to close.

## Build

With Docker or Podman on a PC:

```sh
./build.sh 0.5.1          # dist/cardputerzero-launcher_0.5.1_arm64.deb
```

Or on the device (needs `gcc` and `make`):

```sh
make deb VERSION=0.5.1
```

`make` alone builds a host binary, which is useful to check that the code compiles.

## Files

- Apps are read from `/usr/share/APPLaunch/applications/*.desktop`.
- Settings are stored in `~/.config/cardputerzero-launcher/config.json`.
- APPLaunch's settings are read, never written.

## Known limits

- Apps with `Terminal=true` are not supported yet.
- An update of the `applaunch` package re-enables APPLaunch. Run `launcher-switch.sh install` again.
- The package enables a small system service that releases the boot logo once this launcher runs.
- Uninstalling an app from the menu runs `sudo dpkg -r` and may ask for your sudo password.
- Tested on one CardputerZero only. Use at your own risk.

## Licence

[MIT](LICENSE). Bundled third-party material is listed in [THIRD_PARTY.md](THIRD_PARTY.md).
