# Security

The launcher runs as your normal user, starts the programs named in `/usr/share/APPLaunch/applications/*.desktop` (a system directory only root can write to), and can call `sudo dpkg -r` with a password you type in to uninstall an app. If you find a way to make it run something it shouldn't, leak that password, or otherwise misuse it, please report it privately rather than in a public issue:

**[Report a vulnerability](https://github.com/w3z315/cardputerzero-launcher/security/advisories/new)** (GitHub private vulnerability reporting).

Please include the launcher version (`cardputerzero-launcher --version`) and the steps to reproduce. You will get an answer as soon as the maintainer can; this is a hobby project, so please allow a few days.

Only the latest release gets fixes.
