#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Mini 1.1.4.4 network ownership; independent of the camera/motor application.
set -eu
umask 077
state='/tmp/openmini-network'
profile='/etc/profile.d/RkEnv.sh'
wifi='/userdata/config/wifi'
dhcp='/userdata/wireless/udhcpd.conf'
proc='/proc'
sys='/sys/class/net'
setup='/userdata/openmini/dwarf-wifi-setup'
control='/tmp/openmini-control'
requests="$state"
external_web=0
[ ! -f "$state/external-web" ] || external_web=1
[ "$(id -u)" = 0 ] || { echo 'Run as root.'; exit 1; }
. "$profile"

stamp() { busybox awk '{print $22}' "$proc/$1/stat" 2>/dev/null; }
record() {
    local recorded_pid=$2 recorded_born recorded_exe
    recorded_born=$(stamp "$recorded_pid") || return 1
    recorded_exe=$(busybox readlink "$proc/$recorded_pid/exe") || return 1
    case "$recorded_born" in ''|*[!0-9]*) return 1;;esac
    [ "$(stamp "$recorded_pid")" = "$recorded_born" ] || return 1
    printf '%s %s %s\n' "$recorded_pid" "$recorded_born" "$recorded_exe" >"$state/$1.pid.new"
    mv "$state/$1.pid.new" "$state/$1.pid"
}
matches() {
    [ -f "$state/$1.pid" ] || return 1
    read -r p born exe <"$state/$1.pid"
    case "$p:$born" in *[!0-9:]*|:*|*:) return 1;; esac
    [ "$(stamp "$p")" = "$born" ] &&
        [ "$(busybox readlink "$proc/$p/exe" 2>/dev/null)" = "$exe" ] &&
        [ "$(busybox awk '{print $3}' "$proc/$p/stat" 2>/dev/null)" != Z ]
}
network_error() {
    # Fixed service identifiers only; never publish daemon arguments or Wi-Fi secrets.
    [ -d "$control" ] || return 0
    printf '%s\n' "$1" >"$control/network.error.new"
    mv "$control/network.error.new" "$control/network.error"
}
stop_one() {
    name=$1
    if matches "$name"; then
        kill -TERM "$p"
        n=0
        while matches "$name" && [ "$n" -lt 30 ]; do n=$((n+1)); sleep 0.1; done
        if matches "$name";then
            network_error "stop_${name}_timeout"
            return 1
        fi
    fi
    rm -f "$state/$name.pid"
    return 0
}
ap_ready() {
    matches hostapd && matches dhcp &&
        ifconfig wlan1 | busybox grep -q 'inet addr:192.168.88.1 ' &&
        iw dev wlan1 info | busybox grep -q 'type AP' &&
        [ "$(cat "$sys/wlan1/operstate" 2>/dev/null)" = up ]
}
check() { matches service && ap_ready; }
capture_dhcp() {
    local candidate args
    [ -s "$state/server.pid" ] || return 1
    read -r candidate <"$state/server.pid" || return 1
    case "$candidate" in ''|*[!0-9]*) return 1;;esac
    [ "$(busybox readlink "$proc/$candidate/exe" 2>/dev/null)" = /userdata/bin/udhcpd ] &&
        [ "$(busybox awk '{print $6}' "$proc/$candidate/stat" 2>/dev/null)" = "$candidate" ] || return 1
    args=$(busybox tr '\000' ' ' <"$proc/$candidate/cmdline") || return 1
    [ "$args" = "/userdata/bin/udhcpd $state/udhcpd.conf " ] || return 1
    record dhcp "$candidate"
}
cleanup() {
    trap '' HUP INT TERM
    failed=0
    # Stop a still-starting launcher before capturing a late daemon. Only the
    # daemon using this owner's private config/PID file may be recovered.
    stop_one dhcp_launcher || failed=1
    matches dhcp || capture_dhcp || :
    for service in web dhcp hostapd lease station; do stop_one "$service" || failed=1; done
    # A corrupt/missing record must not turn an orphan into permission to start
    # a competing stock network owner. Keep the lock for explicit recovery.
    for entry in "$proc"/[0-9]*/comm; do
        [ "$(busybox awk '{print $3}' "${entry%comm}stat" 2>/dev/null)" = Z ] && continue
        name=$(cat "$entry" 2>/dev/null) || continue
        case "$name" in
            wpa_supplicant|hostapd|udhcpc|udhcpd)
                network_error "unrecorded_${name}";failed=1;;
            dwarf-wifi-setu) if [ "$external_web" != 1 ];then
                network_error unrecorded_web;failed=1
            fi;;
        esac
    done
    if [ "$failed" = 0 ]; then
        rm -f "$state/ready" "$state/service.pid" "$state/external-web"
        rm -rf "$state/lock"
    fi
    return "$failed"
}
case "${1:-}" in
check) check; exit $?;;
status)
    if check; then echo 'hotspot=ready address=192.168.88.1'; else echo 'hotspot=unavailable'; fi
    timeout -t 3 wpa_cli -i wlan0 status 2>/dev/null | busybox grep -E '^(wpa_state|ip_address)=' || :
    exit 0;;
stop)
    network_error none
    if matches service; then
        kill -TERM "$p"
        n=0
        while matches service && [ "$n" -lt 300 ]; do n=$((n+1)); sleep 0.1; done
        matches service && { network_error stop_supervisor_timeout;echo 'Network service did not stop.'; exit 1; }
    fi
    # Retained child identities also permit recovery after a killed supervisor.
    cleanup; exit $?;;
run) external_web=0;;
run-managed) external_web=1;requests="$control";;
*) echo 'Usage: mini-network.sh run|run-managed|check|status|stop'; exit 2;;
esac

mkdir -p "$state"
[ ! -L "$state" ] && [ "$(busybox ls -nd "$state" | busybox awk '{print $3}')" = 0 ] || exit 1
chmod 700 "$state"
mkdir "$state/lock" 2>/dev/null || { echo 'Network ownership already held; inspect before recovery.'; exit 1; }
# Never adopt/kill stock services, or compete with a second network owner.
for entry in "$proc"/[0-9]*/comm; do
    [ "$(busybox awk '{print $3}' "${entry%comm}stat" 2>/dev/null)" = Z ] && continue
    name=$(cat "$entry" 2>/dev/null) || continue
    case "$name" in
    dwarf-wifi-setu) [ "$external_web" = 1 ] && continue;;
    bilbo|wpa_supplicant|hostapd|udhcpc|udhcpd) ;;
    *) continue;;
    esac
    rm -rf "$state/lock"; echo 'Existing application/network owner; refusing startup.'; exit 1
done
if [ "$external_web" = 1 ]; then
    [ -d "$control" ] && [ ! -L "$control" ] || { rm -rf "$state/lock";exit 1; }
    [ "$(busybox ls -nd "$control" | busybox awk '{print $3}')" = 0 ] || { rm -rf "$state/lock";exit 1; }
    : >"$state/external-web"
else
    rm -f "$state/external-web"
fi
record service $$
trap 'cleanup' EXIT
trap 'exit 0' HUP INT TERM
for command in iw ifconfig hostapd udhcpd wpa_supplicant udhcpc wpa_cli timeout; do
    command -v "$command" >/dev/null || { echo "Missing network tool: $command"; exit 1; }
done
[ -s "$wifi/hostapd.conf" ] && [ -s "$dhcp" ] || exit 1
# Preserve the installed SSID, passphrase, channel and regional configuration.
busybox grep -q '^interface=wlan1$' "$wifi/hostapd.conf" || exit 1
busybox awk '$1=="interface" && $2=="wlan1" {ok=1} END {exit !ok}' "$dhcp" || exit 1
interface_up() {
    interface=$1
    attempts=0
    until ifconfig "$interface" up; do
        attempts=$((attempts+1))
        [ "$attempts" -lt 10 ] || return 1
        sleep 1
    done
}
# The Broadcom driver can reject its first open while SDIO power settles after
# a down/up cycle. Stock also waits between interface setup operations.
interface_up wlan0
sleep 1
if [ ! -d "$sys/wlan1" ]; then iw phy0 interface add wlan1 type managed; fi
sleep 0.5
interface_up wlan1
ifconfig wlan1 192.168.88.1 netmask 255.255.255.0 up

# Runtime copies keep vendor settings unchanged and isolate PID/lease ownership.
cp "$wifi/hostapd.conf" "$state/hostapd.conf"
busybox awk '$1!="pidfile" && $1!="lease_file" {print}' "$dhcp" >"$state/udhcpd.conf"
printf '\npidfile %s/server.pid\nlease_file %s/leases\n' "$state" "$state" >>"$state/udhcpd.conf"
touch "$state/leases"

start_station() {
    config="$wifi/sta.conf"
    [ ! -s "$requests/trial.conf" ] || config="$requests/trial.conf"
    if [ ! -s "$config" ]; then
        printf '%s\n' 'ctrl_interface=/var/run/wpa_supplicant' 'update_config=0' >"$state/empty-station.conf"
        config="$state/empty-station.conf"
    fi
    wpa_supplicant -D nl80211 -i wlan0 -c "$config" >"$state/station.log" 2>&1 &
    station=$!
    sleep 0.1
    record station "$station"
    udhcpc -f -i wlan0 -s /etc/udhcpc.script -p "$state/client.pid" -x lease:86400 >"$state/client.log" 2>&1 &
    lease=$!
    sleep 0.1
    record lease "$lease"
}
start_ap() {
    hostapd "$state/hostapd.conf" >"$state/ap.log" 2>&1 &
    ap=$!
    sleep 0.1
    record hostapd "$ap"
    rm -f "$state/server.pid"
    /userdata/bin/udhcpd "$state/udhcpd.conf" >"$state/server.log" 2>&1 &
    launcher=$!
    record dhcp_launcher "$launcher" 2>/dev/null || :
    n=0
    # The vendor udhcpd writes its PID both before and after daemon(). The
    # first PID may be the launcher, not the DHCP server we must join. The
    # verified vendor daemon becomes its own session leader. Validate that
    # final process directly, without depending on launcher/wrapper lifetime.
    while [ "$n" -lt 300 ];do
        n=$((n+1))
        if capture_dhcp;then
            if [ ! -r "$proc/$launcher/stat" ] || [ "$(busybox awk '{print $3}' "$proc/$launcher/stat" 2>/dev/null)" = Z ];then
                wait "$launcher" 2>/dev/null || :
            fi
            network_error none
            return 0
        fi
        sleep 0.1
    done
    network_error dhcp_identity_timeout
    return 1
}
# A process restart abandons an uncommitted trial; saved station settings are intact.
if [ -f "$requests/trial.conf" ]; then
    rm -f "$requests/trial.conf"
    printf '%s\n' failed >"$requests/join-status"
fi
start_station
start_ap
start_web() {
    [ "$external_web" = 0 ] && [ -x "$setup" ] || return 0
    "$setup" "$state" 11112 >"$state/web.log" 2>&1 &
    web=$!
    sleep 0.1
    record web "$web"
}
join_status() {
    printf '%s\n' "$1" >"$requests/join-status.new"
    mv "$requests/join-status.new" "$requests/join-status"
}
station_restart() {
    stop_one lease && stop_one station || return 1
    # Clear the previous station address so it cannot count as a new DHCP lease.
    # This never changes wlan1 or usb0.
    ifconfig wlan0 0.0.0.0 || return 1
    start_station
}
rollback_station() {
    rm -f "$requests/trial.conf"
    if station_restart; then join_status failed; else
        join_status rollback_failed
        station_failed=1
    fi
}
start_web
misses=0
trial_ticks=0
scan_ticks=0
scan_active=0
station_failed=0
rm -f "$requests/scan.request"
printf '%s\n' idle >"$requests/scan-status"
# Status publication never includes the station password.
: >"$requests/station-address"
while :; do
    if ap_ready; then
        misses=0
        : >"$state/ready"
    else
        rm -f "$state/ready"
        misses=$((misses+1))
        if [ "$misses" -ge 5 ]; then
            stop_one dhcp && stop_one hostapd || exit 1
            ifconfig wlan1 192.168.88.1 netmask 255.255.255.0 up
            start_ap || exit 1
            misses=0
        fi
    fi
    if [ "$external_web" = 0 ] && [ -x "$setup" ] && ! matches web; then
        stop_one web && start_web || :
    fi
    if [ -f "$requests/scan.request" ] && [ "$scan_active" = 0 ]; then
        rm -f "$requests/scan.request"
        if [ ! -s "$requests/trial.conf" ] &&
           timeout -t 3 wpa_cli -i wlan0 scan 2>/dev/null | busybox grep -q '^OK$'; then
            printf '%s\n' scanning >"$requests/scan-status"
            scan_active=1
            scan_ticks=0
        else
            printf '%s\n' failed >"$requests/scan-status"
        fi
    fi
    if [ "$scan_active" = 1 ]; then
        scan_ticks=$((scan_ticks+1))
        if [ "$scan_ticks" -ge 4 ]; then
            if timeout -t 3 wpa_cli -i wlan0 scan_results >"$requests/scan-results.new" 2>/dev/null &&
               busybox grep -q '^bssid / frequency / signal level / flags / ssid' "$requests/scan-results.new"; then
                mv "$requests/scan-results.new" "$requests/scan-results"
                printf '%s\n' ready >"$requests/scan-status"
            else
                rm -f "$requests/scan-results.new"
                printf '%s\n' failed >"$requests/scan-status"
            fi
            scan_active=0
        fi
    fi
    if [ -s "$requests/join.conf" ] && [ ! -f "$requests/trial.conf" ] && [ "$station_failed" = 0 ]; then
        mv "$requests/join.conf" "$requests/trial.conf"
        join_status connecting
        trial_ticks=0
        station_restart || rollback_station
    fi
    status=$(timeout -t 3 wpa_cli -i wlan0 status 2>/dev/null) || status=''
    printf '%s\n' "$status" | busybox awk -F= '$1=="ip_address" {print $2}' >"$requests/station-address"
    if [ -s "$requests/trial.conf" ]; then
        trial_ticks=$((trial_ticks+1))
        if printf '%s\n' "$status" | busybox grep -q '^wpa_state=COMPLETED$' &&
           printf '%s\n' "$status" | busybox grep -q '^ip_address=[0-9]'; then
            # Write a complete same-filesystem file before publishing saved settings.
            if cp "$requests/trial.conf" "$wifi/sta.conf.openmini-new" &&
               chmod 600 "$wifi/sta.conf.openmini-new" &&
               mv "$wifi/sta.conf.openmini-new" "$wifi/sta.conf"; then
                rm -f "$requests/trial.conf"
                join_status connected
            else
                rm -f "$wifi/sta.conf.openmini-new"
                rollback_station
            fi
        elif [ "$trial_ticks" -ge 20 ]; then
            rollback_station
        fi
    fi
    if [ "$station_failed" = 0 ]; then
        if ! matches station || ! matches lease; then
            stop_one lease && stop_one station || exit 1
            start_station || exit 1
        fi
    fi
    sleep 2
done
