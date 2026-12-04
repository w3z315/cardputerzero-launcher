#!/bin/sh
# Switch the CardputerZero between APPLaunch and this launcher. Run on the device as the desktop
# user (not root): sh /usr/share/cardputerzero-launcher/launcher-switch.sh install
#
#   install  back up the current state to ~/launcher-backup-<date>/, disable and stop
#            APPLaunch.service, enable and start cardputerzero-launcher.service. The applaunch
#            package stays installed; nothing is deleted.
#   restore  disable and stop cardputerzero-launcher.service, enable and start APPLaunch.service.
#   status   show both services.
set -u
ACTION=${1:-status}
SC="systemctl --user"
OURS=cardputerzero-launcher.service

state() { printf '%s: %s/%s\n' "$1" "$($SC is-enabled "$1" 2>/dev/null || true)" "$($SC is-active "$1" 2>/dev/null || true)"; }

case "$ACTION" in
install)
    if ! $SC cat "$OURS" >/dev/null 2>&1; then
        echo "$OURS not found (is the package installed?)" >&2
        exit 1
    fi
    B="$HOME/launcher-backup-$(date +%Y-%m-%d)"
    if [ ! -d "$B" ]; then   # keep the first backup of the day, it shows the state before any switch
        mkdir -p "$B"
        $SC cat APPLaunch.service > "$B/APPLaunch.service" 2>&1 || true
        $SC is-enabled APPLaunch.service > "$B/APPLaunch.is-enabled" 2>&1 || true
        $SC is-active APPLaunch.service > "$B/APPLaunch.is-active" 2>&1 || true
        dpkg-query -W -f='${Package} ${Version}\n' applaunch cardputerzero-launcher > "$B/packages.txt" 2>&1 || true
        cp -p "$HOME/.config/cardputerzero/config.json" "$B/cardputerzero-config.json" 2>/dev/null || true
        echo "Backup: $B"
    fi
    $SC disable --now APPLaunch.service
    $SC enable --now "$OURS"
    sleep 2
    state APPLaunch.service
    state "$OURS"
    if [ "$($SC is-active "$OURS")" = active ] && [ "$($SC is-enabled APPLaunch.service 2>/dev/null)" != enabled ]; then
        echo "OK: this is now the launcher. To go back: $0 restore"
    else
        echo "ERROR: check the state, go back with: $0 restore" >&2
        exit 1
    fi
    ;;
restore)
    $SC disable --now "$OURS" 2>/dev/null || true
    $SC enable --now APPLaunch.service
    sleep 2
    state APPLaunch.service
    state "$OURS"
    if [ "$($SC is-active APPLaunch.service)" = active ] && [ "$($SC is-enabled APPLaunch.service)" = enabled ]; then
        echo "OK: APPLaunch is the launcher again."
    else
        echo "ERROR: APPLaunch is not running. Check: systemctl --user status APPLaunch.service" >&2
        exit 1
    fi
    ;;
status)
    state APPLaunch.service
    state "$OURS"
    ;;
*)
    echo "Usage: $0 install|restore|status" >&2
    exit 2
    ;;
esac
