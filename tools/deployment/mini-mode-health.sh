#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Coarse readiness only; device/client acceptance is tested separately.
set -eu
. /etc/profile.d/RkEnv.sh
case "${1:-}" in
stock)
    busybox awk '$2 ~ /:26AC$/ && $4=="0A" {ready=1} END {exit !ready}' /proc/net/tcp
    ifconfig wlan1 | busybox grep -q 'inet addr:192.168.88.1 '
    iw dev wlan1 info | busybox grep -q 'type AP'
    [ "$(cat /sys/class/net/wlan1/operstate)" = up ];;
alpaca)
    sh /userdata/openmini/network.sh check
    response=$(printf 'GET /management/apiversions HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n' |
        timeout -t 3 busybox nc -w2 127.0.0.1 11111)
    printf '%s\n' "$response" | busybox grep -q '^HTTP/1\.[01] 200 '
    printf '%s\n' "$response" | busybox grep -q '"ErrorNumber"[[:space:]]*:[[:space:]]*0';;
*) exit 2;;
esac
