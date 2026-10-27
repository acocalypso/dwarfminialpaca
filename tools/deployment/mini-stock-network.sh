#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit handoff of the inspected Mini1.1.4.4 stock network daemons.
set -eu
umask 077
control='/tmp/openmini-control'
snapshot="$control/stock-network"
proc='/proc'
[ "$(id -u)" = 0 ] || exit 1
[ -d "$control" ] && [ ! -L "$control" ] || exit 1
stamp() { busybox awk '{print $22}' "$proc/$1/stat" 2>/dev/null; }
running() { [ -r "$proc/$1/stat" ] && [ "$(busybox awk '{print $3}' "$proc/$1/stat")" != Z ]; }
validate() {
    pid=$1
    name=$2
    exe=$(busybox readlink "$proc/$pid/exe" 2>/dev/null) || return 1
    args=$(busybox tr '\000' ' ' <"$proc/$pid/cmdline") || return 1
    case "$name:$exe" in
    wpa_supplicant:/usr/bin/wpa_supplicant)
        case "$args" in *' -i wlan0 '*) ;; *) return 1;; esac
        case "$args" in *' -c /userdata/config/wifi/sta.conf '*) ;; *) return 1;; esac;;
    hostapd:/usr/bin/hostapd)
        case "$args" in *' /userdata/config/wifi/hostapd.conf '*) ;; *) return 1;; esac;;
    udhcpd:/userdata/bin/udhcpd)
        case "$args" in *' /userdata/wireless/udhcpd.conf '*) ;; *) return 1;; esac;;
    udhcpc:/bin/busybox)
        case "$args" in *' -i wlan0 '*) ;; *) return 1;; esac
        case "$args" in *' -s /etc/udhcpc.script '*) ;; *) return 1;; esac;;
    *) return 1;;
    esac
}
case "${1:-}" in
capture|capture-partial)
    [ ! -e "$snapshot.new" ] || { echo 'Incomplete network snapshot exists';exit 1; }
    mkdir "$snapshot.new"
    trap 'rm -rf "$snapshot.new"' 0
    [ "$1" != capture-partial ] || : >"$snapshot.new/partial"
    for entry in "$proc"/[0-9]*/comm; do
        name=$(cat "$entry" 2>/dev/null) || continue
        case "$name" in wpa_supplicant|hostapd|udhcpc|udhcpd) ;; *) continue;; esac
        pid=${entry#"$proc"/};pid=${pid%/comm}
        running "$pid" || continue
        validate "$pid" "$name" || { echo 'Unexpected stock network identity/arguments';exit 1; }
        [ ! -e "$snapshot.new/$name.pid" ] || { echo 'Duplicate stock network role';exit 1; }
        printf '%s %s %s\n' "$pid" "$(stamp "$pid")" "$exe" >"$snapshot.new/$name.pid"
    done
    for name in wpa_supplicant hostapd udhcpc udhcpd; do
        [ "$1" = capture-partial ] || [ -s "$snapshot.new/$name.pid" ] || { echo 'Stock network role missing';exit 1; }
    done
    rm -rf "$snapshot"
    mv "$snapshot.new" "$snapshot"
    trap - 0
    echo 'Stock network identities captured';;
stop)
    for name in udhcpd hostapd udhcpc wpa_supplicant; do
        if [ ! -r "$snapshot/$name.pid" ];then
            [ -f "$snapshot/partial" ] && continue
            echo 'Missing network identity';exit 1
        fi
        read -r pid born expected <"$snapshot/$name.pid"
        case "$pid:$born" in *[!0-9:]*|:*|*:) exit 1;; esac
        [ "$pid" -gt 1 ] || exit 1
        running "$pid" || continue
        [ "$(stamp "$pid")" = "$born" ] && validate "$pid" "$name" && [ "$exe" = "$expected" ] || {
            echo 'Stock network process identity changed';exit 1;
        }
        kill -TERM "$pid"
        n=0
        while running "$pid" && [ "$n" -lt 30 ]; do n=$((n+1));sleep 0.1;done
        running "$pid" && { echo 'Stock network process did not stop';exit 1; }
    done
    for entry in "$proc"/[0-9]*/comm; do
        name=$(cat "$entry" 2>/dev/null) || continue
        case "$name" in wpa_supplicant|hostapd|udhcpc|udhcpd) ;; *) continue;; esac
        pid=${entry#"$proc"/};pid=${pid%/comm}
        if running "$pid";then echo 'Unrecorded network owner remains';exit 1;fi
    done
    echo 'Recorded stock network processes joined';;
*) echo 'Usage: mini-stock-network.sh capture|capture-partial|stop';exit 2;;
esac
