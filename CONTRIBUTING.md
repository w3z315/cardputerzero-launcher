# Contributing

Thanks for helping. Bug reports, ideas, fixes and new features are all welcome, from people and from people working with coding agents. This page explains how the project is put together and what makes a pull request easy to merge.

**The one hard rule:** a pull request that changes anything on the screen shows it, with a screenshot before and after. The [Screenshots](#screenshots) section explains how to make them, with or without a device.

## Before you start

- **Small fixes** (typos, obvious bugs, docs): just open a pull request.
- **Features and larger changes**: open an issue first and describe what you want to do. A two-line sketch of the keys and screens saves everyone a rewrite.
- **Not sure?** Open an issue with a question. There are no wrong ones.

## Set up

Everything except the `.deb` builds on any Linux PC with `gcc` and `make`. Python 3 runs the checks and the simulator.

```sh
git clone https://github.com/w3z315/cardputerzero-launcher
cd cardputerzero-launcher
make                                  # build/cardputerzero-launcher for your PC
tools/screenshot.py /tmp/home.png     # render the home screen, no device needed
```

To build the arm64 package you need Docker or Podman (`./build.sh`), or a CardputerZero with `gcc` and `make` (`make deb`). Both take the version from `src/main.c`. Running `./build.sh 0.7.1` or `make deb VERSION=0.7.1` overrides only the package version.

## How the code is laid out

| File | What it does |
|---|---|
| `src/main.c` | Main loop, screen stack (`S_GRID`..`S_QUICK`), `render()`, global device keys, status file, version |
| `src/ui.h` | Shared state, screen stack API and functions of the screen units below |
| `src/fb.c` | Framebuffer and keyboard devices, full Shift/Sym character mapping |
| `src/display.c` | Battery, dimming and display off, lock screen, empty-battery countdown |
| `src/draw.c` | Header (tabs, clock, battery, status badges), hint bar, toast, OSD overlay, shared drawing |
| `src/grid.c` | Tabs, sort orders, the tile grid and its keys, favourite slots |
| `src/search.c` | Search (apps, settings and quick controls) |
| `src/menu.c` | App menu and the uninstall dialog |
| `src/help.c` | Key help (fn+H) |
| `src/quick.c` | Quick controls overlay (`D` in grid: Wi-Fi, Bluetooth, flight mode, 5 V, mute, lock, power) |
| `src/launch.c` | Starting apps, ESC held to end them, global device keys + OSD strip while an app runs |
| `src/checks.c` | `--layout-check` and `--hint-check` |
| `src/settings.c` | The settings screens; `src/settings.h` is shared by the settings units |
| `src/net.c` | Wi-Fi and Ethernet through `nmcli` |
| `src/bt.c` | Bluetooth through BlueZ over D-Bus (`libsystemd.so.0` loaded at run time) |
| `src/system.c` | Settings → System: updates (apps + launcher), date/time/timezone, 5 V outputs, ADB, restart, power off |
| `src/apps.c` | `.desktop` parsing, hot-reload, categories, sorting, search, the config file (also linked standalone by `make fuzz`) |
| `src/gfx.c` | Drawing: rectangles, rounded corners, text, icons |
| `src/wall.c` | Background and lock pictures, accent colour |
| `src/sys.c` | Backlight (including I2C PWM 0 %), volume & PipeWire sinks (`wpctl`), PNG screenshots |
| `src/pkg.c` | Package lookups and uninstall through `dpkg` |
| `src/launcher.h` | Shared declarations, screen size, colours |
| `src/font_data.h` | **Generated** glyph bitmaps, see [Fonts](#fonts) |
| `packaging/` | Debian package, systemd units, build container |
| `tools/` | Simulator, screenshot tour, font generator, checks, `launcher-switch.sh` |

It is plain C (gnu11) with no dependencies beyond libc and libm, and that is deliberate: the device has little memory, and a launcher that needs nothing else keeps working when other things break. Please don't add libraries, a GUI toolkit or a build system. A single-header library like `vendor/stb_image.h` can be fine; ask in an issue first.

## Style

Match the code around you. In short:

- Four spaces, braces on the same line except for functions, compact one-line `if`s where they read well.
- Comments explain *why*, or what a value means on the device, not what the next line does.
- Fixed-size buffers with `snprintf`, no unbounded string functions.
- Settings go into `config.json` through the existing reader and writer in `apps.c`. Never write APPLaunch's config.
- New user-facing text is English and short: the screen is 320 × 170 pixels.

## UI guidelines

The launcher has a consistent feel. Please keep it:

- **ESC always goes one step back.** Never two, never nowhere.
- **The hint bar at the bottom shows only keys that do something right now**, and every key that matters on a screen is either in the hint bar or on the key help (fn+H). `--hint-check` enforces the first part.
- **Number keys mean the same thing everywhere they work**: the tile at that position.
- **Readability:** don't go below the existing smallest font (`F_TAB`, 10 px). Text needs a contrast of at least 4.5:1 against its background, lines and frames at least 3:1. The colours in `launcher.h` already meet this; reuse them.
- **Everything works with the keyboard alone**, including fn combinations for arrows (fn+F/X/Z/C arrive as arrow keys; plain F/X/Z/C as letters).

## Checks

Run these before you push. CI runs them too.

```sh
make CFLAGS="-O2 -g -Werror"   # must build with zero warnings (CI enforces -Werror)
make check                     # font check, --layout-check, --hint-check and scripted flows (tools/check.py)
make fuzz                      # mutation fuzzer for config.json and .desktop parsing (FUZZ_ROUNDS=… to change)
```

`make check` builds a second binary with AddressSanitizer and UndefinedBehaviorSanitizer (`build/asan/`) and runs the flows in `tools/check.py` with it: each starts the launcher in the simulator, presses keys and checks the state file (`$XDG_RUNTIME_DIR/cardputerzero-launcher.status`), the launcher's log and the calls the stubbed commands received. If your host lacks `libasan`, run `python3 tools/check.py --bin build/cardputerzero-launcher` locally and let CI run the sanitizer build. A new feature that changes state or calls a command should get a flow there. The Bluetooth flows need `python3-dbus`, `python3-gi` and `dbus-daemon`; without them they are skipped.

## Screenshots

### Make them on a PC

`tools/screenshot.py` runs your build in simulator mode (framebuffer in a file, keyboard through a FIFO), presses keys and saves PNGs. It uses a set of demo apps and a fresh config in a temporary home directory, stubs out `nmcli`, `wpctl`, `sudo`, `dpkg-query`, `systemctl`, `timedatectl` and `curl`, and changes nothing on your PC.

```sh
make
tools/screenshot.py after.png                    # home screen
tools/screenshot.py e e after-radio.png          # two tabs to the right
tools/screenshot.py space s n after-search.png   # search for "sn"
tools/screenshot.py tab after-menu.png           # app menu
tools/screenshot.py p ok after-display.png       # Settings → Display & lock
tools/screenshot.py tab:3.5 after-lock.png       # hold TAB to lock
```

Steps are key names (`a`–`z`, `0`–`9`, `up down left right`, `ok esc tab space bksp pgup pgdn help shift minus equal dot slash blup bldown volup voldown mute print`), `key:seconds` to hold a key, `sleep:seconds`, and any `name.png` to save the screen at that point. `--scale 1` gives the native 320 × 170, the default 3 matches the README. `--root` points at a copy of a device's `/usr/share/APPLaunch` for real icons; `tools/screenshot.py --help` lists the rest.

For **before** images, build the main branch next to your branch:

```sh
git worktree add ../launcher-main main && make -C ../launcher-main
tools/screenshot.py --bin ../launcher-main/build/cardputerzero-launcher e before.png
tools/screenshot.py e after.png
```

`tools/screen-tour.sh DIR` renders a fixed tour of about forty screens. CI runs it for the base branch and for your pull request and lists every screen that changed in the job summary, with before | after images in the `screens` artifact. That is a safety net, not a replacement: put the screenshots that show your change into the pull request description.

### On a device

fn+J saves the current screen to `~/Pictures/Screenshots/`. Screens such as Settings → Network or Settings → Info show your real network names, addresses and serial details: crop them or use the simulator.

### When are screenshots needed?

Whenever pixels change: layout, colours, text, hints, a new screen, a new state of an old screen. Not needed for packaging, docs, or refactoring that leaves every screen identical (the CI tour shows that).

## Testing on a device

Most contributors won't have a CardputerZero, and that is fine. Say in the pull request what you tested and where: "simulator only" is a perfectly good answer. Some things can only be checked on the device (key repeat, timings, the backlight, starting real apps, the boot hand-over); the maintainer tests those before a release.

If you do have one: install your build as an app inside the stock launcher first (`sudo apt install ./dist/*.deb`), and only switch the default launcher once that works. `launcher-switch.sh restore` always brings the stock launcher back.

## Fonts

The device has no font rasteriser, so glyphs are baked into `src/font_data.h` by `tools/gen_font.py`. It needs Pillow and the DejaVu fonts including the condensed ones:

```sh
python3 tools/gen_font.py                                              # Fedora
FONTDIR=/usr/share/fonts/truetype/dejavu python3 tools/gen_font.py     # Debian/Ubuntu: fonts-dejavu-core, fonts-dejavu-extra
```

Without changes to the script this reproduces the committed file byte for byte; if yours differs, say so in the pull request. If you use a character outside Latin-1 in a UI string, add it to `CHARS` in `gen_font.py`, regenerate, and commit both files. Never edit `font_data.h` by hand. `tools/check_chars.py` catches characters that are missing.

## Pull requests

- One topic per pull request. Small and focused gets merged faster.
- Fill in the template: what and why, screenshots, what you tested.
- Commit messages in the imperative, with a short prefix where it helps: `search: keep the selection after hiding an app`.
- Don't bump the version or edit the changelog's release sections; that happens at release time. Do add a line under **Unreleased** in [CHANGELOG.md](CHANGELOG.md) for anything a user would notice.
- Keep personal data out: no hostnames, IP addresses, user names, Wi-Fi names or serial numbers in code, commits or screenshots.

## Working with coding agents

Using Claude, Codex, Copilot or any other agent is welcome. [AGENTS.md](AGENTS.md) (also linked as `CLAUDE.md`) gives agents the project's conventions and commands. Two things we ask of you as the human:

- You are the author. Read the diff, look at the screenshots yourself, and make sure the description is true.
- Mention in the pull request that an agent did most of the work. It helps the review, and it is not held against you.

## Reporting bugs

Use the [bug report form](https://github.com/w3z315/cardputerzero-launcher/issues/new?template=bug_report.yml). The launcher version (fn+H, bottom right), how it runs (app inside APPLaunch or default launcher) and a screenshot (fn+J) answer most questions before they are asked. Security problems: see [SECURITY.md](SECURITY.md).

## Licence

By contributing you agree that your contribution is licensed under the [MIT licence](LICENSE), like the rest of the project.
