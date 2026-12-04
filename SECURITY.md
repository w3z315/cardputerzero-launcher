# Security

The launcher runs as your normal desktop user and starts the programs named in `/usr/share/APPLaunch/applications/*.desktop` (a system directory only root can write to). Privileged and system operations are deliberately narrow:

- **Root actions (`sudo -S`):** uninstalling a non-essential Debian app package (`dpkg -r`), changing network time / system clock / time zone (`timedatectl`), and toggling ADB over USB (`/usr/share/APPLaunch/adb/cardputer-adb`). All run via `execv` without a shell; the password is read over stdin, zeroed with `explicit_bzero`, and never stored or passed as an argument.
- **Wi-Fi credentials:** passed to `nmcli` through a `0600` temporary password file in `$XDG_RUNTIME_DIR` that is unlinked immediately after `nmcli` exits.
- **Polkit / D-Bus / hardware groups:** Wi-Fi/Ethernet (`nmcli`), Bluetooth (`org.bluez` over D-Bus via `libsystemd.so.0`), reboot/power-off/app-updater (`systemctl`), audio (`wpctl`), and 5 V port LEDs (`gpio` group) use only what the local desktop session is already authorised to do.

If you find a way to make the launcher run something it shouldn't, leak credentials, bypass a confirmation, or otherwise misuse privileges, please report it privately rather than in a public issue:

**[Report a vulnerability](https://github.com/w3z315/cardputerzero-launcher/security/advisories/new)** (GitHub private vulnerability reporting).

Please include the launcher version (`cardputerzero-launcher --version`) and the steps to reproduce. You will get an answer as soon as the maintainer can; this is a hobby project, so please allow a few days.

Only the latest release gets fixes.
