#!/bin/sh
# Usage: build-deb.sh [version] (default: VERSION in src/main.c). Compile for arm64 and pack cardputerzero-launcher_<ver>_arm64.deb.
set -eu
cd "$(dirname "$0")/.."
VERSION="${1:-$(make -s version)}"
out="$PWD/dist"
mkdir -p "$out" /tmp/zb
# the Makefile holds the sources and flags; a fresh build directory so no host objects are reused
rm -rf /tmp/zb/bin
make -s BUILD=/tmp/zb/bin CC="${CC:-aarch64-linux-gnu-gcc}" CFLAGS=-O2
cp /tmp/zb/bin/cardputerzero-launcher /tmp/zb/cardputerzero-launcher
"${STRIP:-aarch64-linux-gnu-strip}" /tmp/zb/cardputerzero-launcher
root=/tmp/zb/pkgroot
rm -rf "$root"
install -Dm755 /tmp/zb/cardputerzero-launcher "$root/usr/share/APPLaunch/bin/cardputerzero-launcher"
install -Dm644 LICENSE "$root/usr/share/doc/cardputerzero-launcher/LICENSE"
install -Dm644 THIRD_PARTY.md "$root/usr/share/doc/cardputerzero-launcher/THIRD_PARTY.md"
install -Dm644 packaging/cardputerzero-launcher.desktop "$root/usr/share/APPLaunch/applications/cardputerzero-launcher.desktop"
install -Dm644 packaging/cardputerzero-launcher.png "$root/usr/share/APPLaunch/share/images/cardputerzero-launcher.png"
# user service for running the launcher instead of APPLaunch; not enabled here (tools/launcher-switch.sh)
install -Dm644 packaging/cardputerzero-launcher.service "$root/usr/lib/systemd/user/cardputerzero-launcher.service"
install -Dm755 tools/launcher-switch.sh "$root/usr/share/cardputerzero-launcher/launcher-switch.sh"
# boot logo hand-over (fb_load only releases the display for APPLaunch)
install -Dm644 packaging/cardputerzero-launcher-splash.service "$root/usr/lib/systemd/system/cardputerzero-launcher-splash.service"
install -Dm755 packaging/splash-release.sh "$root/usr/share/cardputerzero-launcher/splash-release.sh"
mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/control" <<CTRL
Package: cardputerzero-launcher
Version: $VERSION
Section: utils
Priority: optional
Architecture: arm64
Depends: libc6
Maintainer: w3z315 <4093898+w3z315@users.noreply.github.com>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Description: App launcher for the CardputerZero with favourites, categories and search
 Grid of 10 tiles per page with number keys 1-0, tabs for favourites and categories,
 type-to-search and a per-app menu. Runs as a normal APPLaunch app.
CTRL
cat > "$root/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
if [ "$1" = configure ] && [ -d /run/systemd/system ]; then
    systemctl daemon-reload || true
    systemctl enable cardputerzero-launcher-splash.service || true
fi
exit 0
POST
cat > "$root/DEBIAN/prerm" <<'PRE'
#!/bin/sh
set -e
if [ "$1" = remove ] && [ -d /run/systemd/system ]; then
    systemctl disable cardputerzero-launcher-splash.service || true
fi
exit 0
PRE
chmod 755 "$root/DEBIAN/postinst" "$root/DEBIAN/prerm"
dpkg-deb --root-owner-group --build "$root" "$out/cardputerzero-launcher_${VERSION}_arm64.deb" >/dev/null
