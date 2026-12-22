#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Independent management service: keeps the browser on port 11112 available
# and reports firmware compatibility. It never starts, stops or signals an
# application and performs no hardware access. The mode controller (started
# from the boot entry only on verified firmware) remains the only process
# that may change the hardware owner.
set -u
umask 077
directory='@MODE_DIRECTORY@'
self="$directory/manager.sh"
control='/tmp/openmini-control'
state='/tmp/openmini-manager'
web="$directory/dwarf-wifi-setup"
web_port=11112
kit_baseline='@KIT_BASELINE@'
kit_transport='@KIT_TRANSPORT@'
alpaca_enabled='@ALPACA_ENABLED@'
release='@RELEASE@'
candidate='@CANDIDATE@'
candidate_md5='@CANDIDATE_MD5@'
selected_run_md5='@RUN_MD5@'
proc='/proc'
ledger='/userdata/config/factory/firmware_version.json'
stock='/userdata/bin/bilbo'
updater='/userdata/bin/bilbo_upgrade'
startup='/userdata/run.sh'
integrity_period=300
# version level bilbo_md5 run_md5 updater_md5
baselines='@BASELINE_TABLE@'
# name md5: bundle files the boot entry also requires
required='@REQUIRED_FILES@'
stamp() { busybox awk '{print $22}' "$proc/$1/stat" 2>/dev/null; }
alive() { [ -r "$proc/$1/stat" ] && [ "$(busybox awk '{print $3}' "$proc/$1/stat" 2>/dev/null)" != Z ]; }
digest() { busybox md5sum "$1" 2>/dev/null | busybox awk '{print $1}'; }
uptime_s() { busybox awk '{print int($1)}' "$proc/uptime"; }
# Identity: live process with the recorded birth time running a manager script.
owner() {
    local pid born
    [ -r "$state/owner" ] || return 1
    read -r pid born <"$state/owner" || return 1
    case "$pid:$born" in *[!0-9:]*|:*|*:) return 1;;esac
    [ "$pid" -gt 1 ] && alive "$pid" && [ "$(stamp "$pid")" = "$born" ] || return 1
    busybox tr '\000' '\n' <"$proc/$pid/cmdline" 2>/dev/null |
        busybox grep -Eqx '/userdata/openmini/modes-[0-9a-f]+/manager\.sh' || return 1
    owner_pid=$pid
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
    [ "$(id -u)" = 0 ] || exit 1
    owner && exit 0
    if [ -e "$state" ];then
        # A recorded owner that is no longer alive cannot be signalled, so its
        # private state is removed. Live unknown processes are never touched.
        [ -d "$state" ] && [ ! -L "$state" ] || exit 1
        rm -f "$state/owner" "$state/web.log" && remove_empty_state || exit 1
    fi
    busybox setsid sh "$self" run </dev/null >/dev/null 2>&1 &
    exit 0;;
stop)
    [ "$(id -u)" = 0 ] || exit 1
    [ -e "$state" ] || exit 0
    owner || exit 1
    kill -TERM "$owner_pid" || exit 1
    n=0
    while alive "$owner_pid" && [ "$n" -lt 80 ];do n=$((n+1));sleep 0.1;done
    ! alive "$owner_pid";exit $?;;
status)
    [ -r "$control/diagnostics" ] && cat "$control/diagnostics";exit $?;;
run) ;;
*) echo 'Usage: manager.sh start|stop|status|run';exit 2;;
esac
[ "$(id -u)" = 0 ] || exit 1
mkdir "$state" 2>/dev/null || exit 1
printf '%s %s\n' "$$" "$(stamp $$)" >"$state/owner"
mkdir -p "$control" || exit 1
[ ! -L "$control" ] && [ "$(busybox ls -nd "$control" | busybox awk '{print $3}')" = 0 ] || exit 1
chmod 700 "$control" || exit 1
web_pid='';web_born='';web_started=0;web_failures=0;web_retry=0
detected=unknown;level=unknown;failures='';bilbo_md5='';integrity_at=-1000000
baseline_field() { printf '%s\n' "$baselines" | busybox awk -v v="$1" -v f="$2" '$1==v {print $f}'; }
ledger_version() {
    local text major minor patch build
    [ -f "$ledger" ] && [ ! -L "$ledger" ] || { echo unknown;return; }
    text=$(busybox tr -d ' \t\r\n' <"$ledger" 2>/dev/null) || { echo unknown;return; }
    field() { printf '%s' "$text" | busybox sed -n "s/.*\"$1\":\([0-9]\{1,4\}\)[,}].*/\1/p"; }
    major=$(field majorVersion);minor=$(field minorVersion);patch=$(field patchVersion);build=$(field buildVersion)
    if [ -n "$major" ] && [ -n "$minor" ] && [ -n "$patch" ] && [ -n "$build" ];then
        echo "$major.$minor.$patch.$build"
    else echo unknown;fi
}
add_failure() { case ",$failures," in *",$1,"*) ;;*) failures="${failures:+$failures,}$1";;esac; }
# Full-file digests are refreshed periodically, not every status update.
refresh_integrity() {
    local entry name expected
    failures=''
    bilbo_md5=$(digest "$stock")
    detected=$(printf '%s\n' "$baselines" | busybox awk -v m="$bilbo_md5" '$3==m {print $1}')
    [ -n "$bilbo_md5" ] && [ -n "$detected" ] || detected=unknown
    level=unknown;[ "$detected" = unknown ] || level=$(baseline_field "$detected" 2)
    if [ "$detected" = "$kit_baseline" ];then
        [ ! -L "$stock" ] || add_failure bilbo
        [ "$(digest "$updater")" = "$(baseline_field "$detected" 5)" ] || add_failure updater
        [ ! -L "$candidate" ] && [ "$(digest "$candidate")" = "$candidate_md5" ] || add_failure candidate
        printf '%s\n' "$required" | while read -r name expected;do
            [ -n "$name" ] || continue
            [ ! -L "$directory/$name" ] && [ "$(digest "$directory/$name")" = "$expected" ] || echo bundle
        done | busybox grep -q bundle && add_failure bundle
    fi
    integrity_at=$(uptime_s)
}
hardware_owner() {
    local entry target count=0 kind=none
    for entry in "$proc"/[0-9]*/exe;do
        target=$(busybox readlink "$entry" 2>/dev/null) || continue
        case "$target" in
        "$stock"|"$stock (deleted)") count=$((count+1));kind=stock;;
        /userdata/fw-recovery-*/bilbo|/userdata/fw-recovery-*/bilbo' (deleted)') count=$((count+1));kind=alpaca;;
        esac
    done
    [ "$count" -le 1 ] || kind=multiple
    echo "$kind"
}
controller_state() {
    local pid born
    [ -r "$control/controller.pid" ] || { echo stopped;return; }
    read -r pid born <"$control/controller.pid" || { echo stopped;return; }
    case "$pid:$born" in *[!0-9:]*|:*|*:) echo stopped;return;;esac
    if [ "$pid" -gt 1 ] && alive "$pid" && [ "$(stamp "$pid")" = "$born" ];then echo running;else echo stopped;fi
}
publish_status() {
    local firmware hook run_md5 compat allowed action owner_kind controller list
    firmware=$(ledger_version)
    run_md5=$(digest "$startup")
    if [ ! -L "$startup" ] && [ "$run_md5" = "$selected_run_md5" ];then hook=installed
    elif [ "$detected" != unknown ] && [ "$run_md5" = "$(baseline_field "$detected" 4)" ];then hook=missing
    else hook=unknown;fi
    list=$failures
    if [ "$detected" = "$kit_baseline" ];then
        case "$firmware" in "$kit_baseline"|"$kit_transport") ;;*) list="${list:+$list,}ledger";;esac
        [ "$hook" != unknown ] || list="${list:+$list,}run_sh"
    fi
    if [ "$detected" = unknown ];then compat=unsupported
    elif [ "$detected" != "$kit_baseline" ];then compat=kit_mismatch
    elif [ -n "$list" ];then compat=integrity_failed
    elif [ "$level" = verified ];then compat=verified
    else compat=unverified;fi
    owner_kind=$(hardware_owner);controller=$(controller_state)
    allowed=no
    case "$compat" in verified|unverified)
        [ "$alpaca_enabled" = true ] && [ "$hook" = installed ] && [ "$controller" = running ] && allowed=yes;;
    esac
    if [ "$owner_kind" = multiple ];then action=inspect;allowed=no
    else case "$compat" in
        unsupported) action=await_release;;
        kit_mismatch) case "$level" in verified|unverified) action=install_for_firmware;;*) action=await_release;;esac;;
        integrity_failed) action=reinstall;;
        *) if [ "$hook" = installed ];then action=none;else action=reinstall;fi;;
    esac;fi
    {
        echo schema=1
        echo "firmware=$firmware"
        echo "detected=$detected"
        echo "level=$level"
        echo "kit_baseline=$kit_baseline"
        echo "release=$release"
        echo "bundle=${directory##*/modes-}"
        echo "compat=$compat"
        echo "alpaca_enabled=$alpaca_enabled"
        echo "alpaca_allowed=$allowed"
        echo "hook=$hook"
        echo "controller=$controller"
        echo "owner=$owner_kind"
        echo "integrity=${list:-ok}"
        echo "action=$action"
        echo "bilbo_md5=${bilbo_md5:-unknown}"
        echo "checked=$integrity_at"
    } >"$control/diagnostics.new" && mv "$control/diagnostics.new" "$control/diagnostics"
}
start_web() {
    local i=0
    "$web" "$control" "$web_port" --managed >>"$state/web.log" 2>&1 &
    web_pid=$!;web_born=$(stamp "$web_pid");web_started=$(uptime_s)
    while [ "$i" -lt 60 ];do
        alive "$web_pid" || return 1
        [ "$(busybox readlink "$proc/$web_pid/exe" 2>/dev/null)" != "$web" ] || return 0
        i=$((i+1));sleep 0.05
    done
    return 1
}
web_running() {
    [ -n "$web_pid" ] && alive "$web_pid" && [ "$(stamp "$web_pid")" = "$web_born" ] &&
        [ "$(busybox readlink "$proc/$web_pid/exe" 2>/dev/null)" = "$web" ]
}
finish() {
    trap '' HUP INT TERM
    if web_running;then
        kill -TERM "$web_pid" 2>/dev/null
        n=0;while alive "$web_pid" && [ "$n" -lt 50 ];do n=$((n+1));sleep 0.1;done
    fi
    [ -z "$web_pid" ] || wait "$web_pid" 2>/dev/null
    rm -f "$control/diagnostics" "$state/owner" "$state/web.log"
    remove_empty_state 2>/dev/null
    exit 0
}
trap finish HUP INT TERM
refresh_integrity
publish_status
while :;do
    now=$(uptime_s)
    if ! web_running && [ "$now" -ge "$web_retry" ];then
        [ -z "$web_pid" ] || wait "$web_pid" 2>/dev/null
        if [ -x "$web" ] && [ ! -L "$web" ] && start_web;then :;else web_pid='';fi
        # A port held by another owner is retried with growing back-off.
        if [ -n "$web_started" ] && [ $((now-web_started)) -lt 10 ];then web_failures=$((web_failures+1));else web_failures=0;fi
        delay=$((2*web_failures));[ "$delay" -le 60 ] || delay=60
        web_retry=$((now+delay))
    fi
    [ $((now-integrity_at)) -lt "$integrity_period" ] || refresh_integrity
    publish_status
    sleep 5 &
    wait $!
done
