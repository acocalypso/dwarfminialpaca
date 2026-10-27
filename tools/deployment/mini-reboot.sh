#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Mini1.1.4.4 command 13505: RGB/power MCU, not Linux reboot.
set -eu
state='/userdata/openmini'
uart='/dev/ttyS1'
[ "$(id -u)" = 0 ] || exit 1
case "${1:-}" in --execute) ;; *) echo 'Usage: mini-reboot.sh --execute'; exit 2;; esac
[ -c "$uart" ] || { echo 'Power-controller UART unavailable.'; exit 1; }
# A failed stop must never result in a power command or forced Linux reboot.
sh "$state/boot-stop" stop
for entry in /proc/[0-9]*/exe; do
    target=$(busybox readlink "$entry" 2>/dev/null) || continue
    case "$target" in /userdata/bin/bilbo|'/userdata/bin/bilbo (deleted)'|/userdata/fw-recovery-*/bilbo)
        echo 'Application still active; refusing power command.'; exit 1;;
    esac
done
# Same port, baud and six bytes as official 0x48f318 via 0x48e9f8.
# No retries: successful UART delivery is not proof that reboot completed.
stty -F "$uart" 460800 raw -echo -ixon -ixoff cs8 -parenb -cstopb
echo 'Sending Mini power-controller reboot request.'
sync
timeout -t 2 sh -c 'printf "\076\062\067\151\015\012" >"$1"' sh "$uart"
sleep 0.02
