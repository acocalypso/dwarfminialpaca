#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Optional, explicitly requested root support shell, bound only to USB.
set -u
self=/etc/init.d/S20openmini-usb-telnet
state=/tmp/openmini-usb-telnet
stamp() { busybox awk '{print $22}' "/proc/$1/stat" 2>/dev/null; }
alive() { [ -r "/proc/$1/stat" ] && [ "$(busybox awk '{print $3}' "/proc/$1/stat" 2>/dev/null)" != Z ]; }
owner() {
    [ -r "$state/owner" ] || return 1
    read -r pid born <"$state/owner"
    case "$pid:$born" in *[!0-9:]*|:*|*:) return 1;;esac
    [ "$pid" -gt 1 ] && alive "$pid" && [ "$(stamp "$pid")" = "$born" ] || return 1
    busybox tr '\000' '\n' <"/proc/$pid/cmdline" | busybox grep -Fxq "$self"
}
# Mini BusyBox has no rmdir applet. Keep unexpected state for inspection.
remove_empty_state() {
    local entries
    [ -d "$state" ] && [ ! -L "$state" ] || return 1
    entries=$(ls -A "$state") || return 1
    [ -z "$entries" ] && rm -r "$state"
}
case "${1:-}" in
start)
    owner && exit 0
    # A stale ownership directory needs explicit inspection, never a broad kill.
    [ ! -e "$state" ] || exit 1
    sh "$self" run >/tmp/openmini-usb-telnet.log 2>&1 &
    exit 0;;
stop)
    [ -e "$state" ] || exit 0
    owner || exit 1
    kill -TERM "$pid" || exit 1
    n=0
    while alive "$pid" && [ "$n" -lt 50 ];do n=$((n+1));sleep 0.1;done
    ! alive "$pid";exit $?;;
run) ;;
*) echo 'Usage: S20openmini-usb-telnet start|stop';exit 2;;
esac
umask 077
mkdir "$state" || exit 1
printf '%s %s\n' "$$" "$(stamp $$)" >"$state/owner"
child='';child_born=''
finish() {
    trap '' HUP INT TERM
    if [ -n "$child" ] && alive "$child";then
        [ "$(stamp "$child")" = "$child_born" ] || exit 1
        kill -TERM "$child" || exit 1
        wait "$child" 2>/dev/null || :
    fi
    rm -f "$state/owner"
    remove_empty_state
    exit 0
}
trap finish HUP INT TERM
while :;do
    # USB appears later in startup. A missing USB address must not block boot.
    if busybox ifconfig 2>/dev/null | busybox grep -q 'inet addr:10.10.10.1 ';then
        /bin/busybox telnetd -F -l /bin/sh -p 4444 -b 10.10.10.1 &
        child=$!;child_born=$(stamp "$child")
        wait "$child" 2>/dev/null || :
        child='';child_born=''
    fi
    sleep 2
done
