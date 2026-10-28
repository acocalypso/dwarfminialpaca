#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Exactly one application owner; web service survives network handoffs.
set -u
umask 077
control='/tmp/openmini-control'
persistent='/userdata/openmini'
stock='/userdata/bin/bilbo'
stock_md5='558770715b26a9112d73d8eff2154242'
candidate='@CANDIDATE@'
candidate_md5='@CANDIDATE_MD5@'
mount_mode='@MOUNT_MODE@'
mount_mode_available='@MOUNT_MODE_AVAILABLE@'
profile='/etc/profile.d/RkEnv.sh'
web_port=11112
proc='/proc'
gpio='/sys/class/gpio'
network="$persistent/network.sh"
stock_network="$persistent/stock-network.sh"
health="$persistent/mode-health.sh"
guard="$persistent/dwarf-mini-motor-probe"
web="$persistent/dwarf-wifi-setup"
[ "$(id -u)" = 0 ] || exit 1
stamp() { busybox awk '{print $22}' "$proc/$1/stat" 2>/dev/null; }
alive() { [ -r "$proc/$1/stat" ] && [ "$(busybox awk '{print $3}' "$proc/$1/stat" 2>/dev/null)" != Z ]; }
digest() { busybox md5sum "$1" 2>/dev/null | busybox awk '{print $1}'; }
publish() { printf '%s\n' "$2" >"$control/$1.new" && mv "$control/$1.new" "$control/$1"; }
release_lock() {
    local contents
    contents=$(ls -A "$control/controller.lock") || return 1
    [ -z "$contents" ] && rm -r "$control/controller.lock"
}
matches() {
    alive "$1" && [ "$(stamp "$1")" = "$2" ] &&
        [ "$(busybox readlink "$proc/$1/exe" 2>/dev/null)" = "$3" ]
}
controller_stopped() {
    [ "$(cat "$control/controller.stopped" 2>/dev/null)" = "$1 $2 0" ] &&
        [ ! -e "$control/controller.pid" ] && [ ! -d "$control/controller.lock" ] &&
        { ! alive "$1" || [ "$(stamp "$1")" != "$2" ]; }
}
case "${1:-}" in
check|stop)
    if [ ! -r "$control/controller.pid" ];then
        [ "$1" = stop ] && [ -r "$control/controller.stopped" ] || exit 1
        read -r pid born result <"$control/controller.stopped"
        case "$pid:$born:$result" in *[!0-9:]*|:*|*::*|*:) exit 1;; esac
        [ "$pid" -gt 1 ] && controller_stopped "$pid" "$born";exit $?
    fi
    read -r pid born <"$control/controller.pid"
    case "$pid:$born" in *[!0-9:]*|:*|*:) exit 1;; esac
    [ "$pid" -gt 1 ] || exit 1
    matches "$pid" "$born" "$(busybox readlink "$proc/$$/exe")" || exit 1
    [ "$1" != check ] || exit 0
    kill -TERM "$pid" || exit 1
    n=0
    while [ "$n" -lt 1200 ];do
        controller_stopped "$pid" "$born" && exit 0
        if ! matches "$pid" "$born" "$(busybox readlink "$proc/$$/exe")";then
            # It may have finished between the ledger read and identity check.
            controller_stopped "$pid" "$born" && exit 0
            echo 'Mode controller exited or changed identity without a successful shutdown record';exit 1
        fi
        n=$((n+1));sleep 0.1
    done
    echo 'Mode controller did not join';exit 1;;
run) ;;
*) echo 'Usage: mode-control.sh run|check|stop';exit 2;;
esac
mkdir -p "$control" || exit 1
[ ! -L "$control" ] && [ "$(busybox ls -nd "$control" | busybox awk '{print $3}')" = 0 ] || exit 1
chmod 700 "$control" || exit 1
mkdir "$control/controller.lock" 2>/dev/null || { echo 'Mode control already owned';exit 1; }
app_pid='';app_born='';app_exe='';actual=none
readiness_pending=0;readiness_deadline=0;readiness_recover=0
web_pid='';web_born='';network_pid='';network_born='';network_kind=none
controller_born=$(stamp $$)
. "$profile"
# Use local counters: nested lifecycle calls must not overwrite caller state.
wait_gone() {
    local p=$1 b=$2 ticks=$3 i=0
    while alive "$p" && [ "$(stamp "$p")" = "$b" ] && [ "$i" -lt "$ticks" ];do i=$((i+1));sleep 0.1;done
    ! alive "$p" || [ "$(stamp "$p")" != "$b" ]
}
record_started() {
    local p=$1 exe=$2 i=0
    while [ "$i" -lt 60 ];do
        alive "$p" || return 1
        [ "$(busybox readlink "$proc/$p/exe" 2>/dev/null)" != "$exe" ] || return 0
        i=$((i+1));sleep 0.05
    done
    return 1
}
clear_app() {
    app_pid='';app_born='';app_exe='';actual=none
    readiness_pending=0;readiness_recover=0
    rm -f "$control/application.pid" "$persistent/candidate.pid"
    publish mode.actual none
}
stop_app() {
    local expected
    [ -n "$app_pid" ] || return 0
    if alive "$app_pid";then
        matches "$app_pid" "$app_born" "$app_exe" || return 1
        expected=$stock_md5;[ "$actual" != alpaca ] || expected=$candidate_md5
        [ "$(digest "$proc/$app_pid/exe")" = "$expected" ] || return 1
        kill -TERM "$app_pid" || return 1
        wait_gone "$app_pid" "$app_born" 150 || return 1
    fi
    wait "$app_pid" 2>/dev/null || :
    clear_app
}
no_app_owner() {
    local entry target
    for entry in "$proc"/[0-9]*/exe;do
        target=$(busybox readlink "$entry" 2>/dev/null) || continue
        case "$target" in "$stock"|"$candidate"|"$stock (deleted)"|"$candidate (deleted)"|/userdata/fw-recovery-*/bilbo) return 1;;esac
    done
    return 0
}
start_app() {
    local target_mode=$1 i=0
    no_app_owner || return 1
    if [ "$target_mode" = stock ];then
        [ ! -L "$stock" ] && [ "$(digest "$stock")" = "$stock_md5" ] || return 1
        busybox setsid "$stock" </dev/null >>"$persistent/mode-stock.log" 2>&1 &
        app_pid=$!;app_exe=$stock;actual=stock
        network_kind=stock
    else
        [ ! -L "$candidate" ] && [ "$(digest "$candidate")" = "$candidate_md5" ] || return 1
        set -- --alpaca --site-settings "$persistent/site.settings" --mini-filter --mini-camera --mini-wide-camera --mini-mount --bind 0.0.0.0
        @FOCUSER_ARGUMENTS@
        @DIRECTION_ARGUMENTS@
        @TRAVEL_ARGUMENTS@
        @MOUNT_MODE_ARGUMENTS@
        @TIME_ARGUMENTS@
        busybox setsid "$candidate" "$@" </dev/null >>"$persistent/mode-alpaca.log" 2>&1 &
        app_pid=$!;app_exe=$candidate;actual=alpaca
    fi
    app_born=$(stamp "$app_pid")
    record_started "$app_pid" "$app_exe" || return 1
    readiness_pending=1;readiness_recover=1
    readiness_deadline=$(busybox awk '{print int($1)+120}' "$proc/uptime")
    printf '%s %s %s %s\n' "$app_pid" "$app_born" "$app_exe" "$actual" >"$control/application.pid"
    [ "$actual" != alpaca ] || printf '%s %s\n' "$app_pid" "$app_born" >"$persistent/candidate.pid"
    while [ "$i" -lt 30 ];do
        matches "$app_pid" "$app_born" "$app_exe" || return 1
        if sh "$health" "$actual";then readiness_pending=0;publish mode.actual "$actual";return 0;fi
        i=$((i+1));sleep 1
    done
    # The verified owner is still starting. Keep it exclusive and let the main
    # loop reconcile readiness instead of killing a late but healthy startup.
    publish mode.actual "$actual"
    return 0
}
publish_app_state() {
    publish mode.actual "$actual"
    if [ "$readiness_pending" = 1 ];then publish mode.state starting
    else publish mode.state ready;fi
}
reconcile_readiness() {
    [ "$readiness_pending" = 1 ] || return 0
    matches "$app_pid" "$app_born" "$app_exe" || return 0
    if sh "$health" "$actual";then
        local expected=$stock_md5
        [ "$actual" != alpaca ] || expected=$candidate_md5
        [ "$(digest "$proc/$app_pid/exe")" = "$expected" ] || { failure identity_failed;return 0; }
        readiness_pending=0
        publish mode.actual "$actual"
        # A fallback may be healthy while the requested transition still failed.
        if [ "$readiness_recover" = 1 ];then publish mode.error none;publish mode.state ready;fi
    elif [ "$readiness_recover" = 1 ] &&
        [ "$(busybox awk '{print int($1)}' "$proc/uptime")" -ge "$readiness_deadline" ];then
        publish mode.error start_failed;publish mode.state error
    fi
}
start_network() {
    local i=0
    [ "$network_kind" = none ] || return 1
    sh "$network" run-managed >>"$persistent/mode-network.log" 2>&1 &
    network_pid=$!;network_born=$(stamp "$network_pid");network_kind=managed
    while [ "$i" -lt 20 ];do
        alive "$network_pid" && [ "$(stamp "$network_pid")" = "$network_born" ] || return 1
        if sh "$network" check;then return 0;fi
        i=$((i+1));sleep 1
    done
    return 1
}
stop_network() {
    case "$network_kind" in
    stock)
        # Also covers a failed stock start which created only some daemons.
        sh "$stock_network" capture-partial && sh "$stock_network" stop || return 1;;
    managed)
        sh "$network" stop || return 1
        wait_gone "$network_pid" "$network_born" 30 || return 1
        wait "$network_pid" 2>/dev/null || :;;
    none) return 0;;
    *) return 1;;
    esac
    network_kind=none
    return 0
}
idle_check() {
    no_app_owner && "$guard" /dev/ttyS3 921600 --idle-check >>"$persistent/mode-idle.log" 2>&1 &&
        [ "$(cat "$gpio/gpio71/value" 2>/dev/null)" = 1 ] && [ "$(cat "$gpio/gpio3/value" 2>/dev/null)" = 1 ]
}
failure() { readiness_recover=0;publish mode.error "$1";publish mode.state error; }
restore_stock() {
    stop_app && idle_check && stop_network && start_app stock
}
restore_alpaca() {
    stop_app && idle_check && stop_network && start_network && start_app alpaca
}
transition() {
    local requested=$1 previous=$actual
    if [ "$requested" = stock ];then
        [ ! -L "$stock" ] && [ "$(digest "$stock")" = "$stock_md5" ] || { failure identity_failed;return 0; }
    else
        [ ! -L "$candidate" ] && [ "$(digest "$candidate")" = "$candidate_md5" ] || { failure identity_failed;return 0; }
    fi
    if [ "$requested" = "$actual" ] && [ -n "$app_pid" ] && matches "$app_pid" "$app_born" "$app_exe";then
        if sh "$health" "$actual";then readiness_pending=0;publish mode.error none;publish mode.state ready;return 0;fi
    fi
    publish mode.state switching;publish mode.error none
    if [ "$network_kind" = stock ];then
        sh "$stock_network" capture-partial || { failure network_failed;return 0; }
    fi
    stop_app || { failure stop_failed;return 0; }
    idle_check || { failure stop_failed;return 0; }
    stop_network || { failure network_failed;return 0; }
    if [ "$requested" = alpaca ];then
        if start_network && start_app alpaca;then publish_app_state;return 0;fi
        if restore_stock;then failure start_failed;else failure recovery_failed;fi
    elif start_app stock;then publish_app_state
    else
        if [ "$previous" = alpaca ];then
            if restore_alpaca;then failure start_failed;else failure recovery_failed;fi
        else failure start_failed;fi
    fi
}
start_web() {
    "$web" "$control" "$web_port" >>"$persistent/mode-web.log" 2>&1 &
    web_pid=$!;web_born=$(stamp "$web_pid")
    record_started "$web_pid" "$web"
}
finish() {
    local result=0
    trap '' HUP INT TERM
    stop_app || result=1
    [ "$result" != 0 ] || idle_check || result=1
    [ "$result" != 0 ] || stop_network || result=1
    if [ -n "$web_pid" ] && alive "$web_pid";then
        if matches "$web_pid" "$web_born" "$web";then
            kill -TERM "$web_pid" || result=1
            if wait_gone "$web_pid" "$web_born" 50;then wait "$web_pid" 2>/dev/null || :
            else result=1;fi
        else result=1;fi
    fi
    publish mode.state stopped
    if [ "$result" = 0 ];then
        if release_lock;then rm -f "$control/controller.pid" || result=1
        else result=1;fi
    fi
    printf '%s %s %s\n' "$$" "$controller_born" "$result" >"$control/controller.stopped"
    return "$result"
}
# Inspect all owners before adoption; a failed installation must not stop stock.
for entry in "$proc"/[0-9]*/exe;do
    target=$(busybox readlink "$entry" 2>/dev/null) || continue
    case "$target" in
    "$stock")
        if [ -n "$app_pid" ] || [ "$(digest "$entry")" != "$stock_md5" ];then release_lock;exit 1;fi
        app_pid=${entry#"$proc"/};app_pid=${app_pid%/exe};app_born=$(stamp "$app_pid");app_exe=$stock;actual=stock;;
    "$candidate"|"$stock (deleted)"|"$candidate (deleted)"|/userdata/fw-recovery-*/bilbo)
        release_lock;exit 1;;
    esac
done
[ -x "$web" ] && [ -x "$guard" ] && start_web || { release_lock;exit 1; }
[ "$actual" != stock ] || network_kind=stock
trap 'finish' 0
trap 'exit 0' HUP INT TERM
printf '%s %s\n' "$$" "$controller_born" >"$control/controller.pid"
rm -f "$control/mode.request" "$control/mode.new" "$control/controller.stopped"
publish mount.geometry "$mount_mode";publish mount.available "$mount_mode_available"
publish mode.actual "$actual";publish mode.error none;publish mode.state starting
if [ "$actual" = stock ];then
    printf '%s %s %s %s\n' "$app_pid" "$app_born" "$app_exe" "$actual" >"$control/application.pid"
    readiness_pending=1;readiness_recover=1
    readiness_deadline=$(busybox awk '{print int($1)+120}' "$proc/uptime")
    reconcile_readiness
elif start_app stock;then publish_app_state
else failure start_failed;fi
network_misses=0
while :;do
    # A dead owner is joined before any fallback. An identity mismatch is never killed.
    if [ -n "$app_pid" ] && ! matches "$app_pid" "$app_born" "$app_exe";then
        if alive "$app_pid";then failure identity_failed
        elif [ "$actual" = alpaca ];then
            publish mode.state switching
            if restore_stock;then failure start_failed;else failure recovery_failed;fi
        else stop_app;failure start_failed;fi
    fi
    reconcile_readiness
    if [ "$actual" = alpaca ] && [ "$network_kind" = managed ];then
        if alive "$network_pid" && [ "$(stamp "$network_pid")" = "$network_born" ] && sh "$network" check;then network_misses=0
        else
            network_misses=$((network_misses+1))
            if ! alive "$network_pid" || [ "$(stamp "$network_pid")" != "$network_born" ] || [ "$network_misses" -ge 15 ];then
                publish mode.state switching
                if restore_stock;then failure network_failed;else failure recovery_failed;fi
                network_misses=0
            fi
        fi
    else network_misses=0;fi
    if ! matches "$web_pid" "$web_born" "$web";then
        if alive "$web_pid";then failure identity_failed
        else wait "$web_pid" 2>/dev/null || :;start_web || failure start_failed;fi
    fi
    if [ -f "$control/mode.request" ];then
        requested=$(cat "$control/mode.request");rm -f "$control/mode.request"
        case "$requested" in
            stock|alpaca) transition "$requested";;
            alpaca:altaz|alpaca:eq-north|alpaca:eq-south)
                if [ "$actual" = stock ] && [ "$mount_mode_available" = true ];then
                    mount_mode=${requested#alpaca:};publish mount.geometry "$mount_mode"
                    transition alpaca
                else failure identity_failed;fi;;
            *) failure identity_failed;;
        esac
    fi
    if [ "$actual" = stock ];then
        status=$(timeout -t 3 wpa_cli -i wlan0 status 2>/dev/null) || status=''
        printf '%s\n' "$status" | busybox awk -F= '$1=="ip_address" {print $2}' >"$control/station-address"
        # Scanning reads stock WPA state; changing its configuration requires Alpaca mode.
        if [ -f "$control/scan.request" ];then
            rm -f "$control/scan.request"
            if timeout -t 3 wpa_cli -i wlan0 scan 2>/dev/null | busybox grep -q '^OK$';then
                publish scan-status scanning;sleep 2
                if timeout -t 3 wpa_cli -i wlan0 scan_results >"$control/scan-results.new" 2>/dev/null &&
                   busybox grep -q '^bssid / frequency / signal level / flags / ssid' "$control/scan-results.new";then
                    mv "$control/scan-results.new" "$control/scan-results";publish scan-status ready
                else rm -f "$control/scan-results.new";publish scan-status failed;fi
            else publish scan-status failed;fi
        fi
    fi
    sleep 1
done
