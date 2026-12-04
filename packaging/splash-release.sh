#!/bin/sh
# Runs as root at boot (cardputerzero-launcher-splash.service): wait up to 5 minutes for the launcher, then stop the
# boot logo service so the display shows the launcher's framebuffer. Exits early when fb_load is gone.
i=0
while [ "$i" -lt 600 ]; do
    systemctl is-active -q fb_load.service || exit 0
    if pgrep -f '^[^ ]*/bin/cardputerzero-launcher( |$)' >/dev/null; then
        sleep 0.5
        echo "cardputerzero-launcher is running, stopping fb_load.service"
        systemctl stop fb_load.service
        exit 0
    fi
    sleep 0.5
    i=$((i + 1))
done
echo "cardputerzero-launcher did not start within 5 minutes, leaving fb_load.service alone"
