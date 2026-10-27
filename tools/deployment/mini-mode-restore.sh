#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Emergency restore disables mode startup before stopping its controller.
set -eu
directory='@MODE_DIRECTORY@'
stock='/userdata/bin/bilbo'
stock_md5='558770715b26a9112d73d8eff2154242'
original_md5='@ORIGINAL_RUN_MD5@'
selected_md5='@RUN_MD5@'
digest() { busybox md5sum "$1" | busybox awk '{print $1}'; }
[ "$(id -u)" = 0 ] || exit 1
[ ! -L "$stock" ] && [ "$(digest "$stock")" = "$stock_md5" ] || exit 1
[ ! -L "$directory/run.sh.original" ] && [ "$(digest "$directory/run.sh.original")" = "$original_md5" ] || exit 1
[ ! -L /userdata/run.sh ] || exit 1
current=$(digest /userdata/run.sh)
case "$current" in "$original_md5"|"$selected_md5") ;;*) echo 'Unexpected startup bytes';exit 1;;esac
case "${1:-}" in
--check) echo 'Official binary and reversible startup verified';exit 0;;
'') ;;
*) exit 2;;esac
[ ! -e /tmp/openmini-shutdown ] || { echo 'Shutdown in progress';exit 1; }
if [ "$current" = "$selected_md5" ];then
    cp -p "$directory/run.sh.original" /userdata/run.sh.mode-restore
    chmod 755 /userdata/run.sh.mode-restore
    [ "$(digest /userdata/run.sh.mode-restore)" = "$original_md5" ] || exit 1
    mv /userdata/run.sh.mode-restore /userdata/run.sh
    sync
fi
if [ -f /tmp/openmini-control/controller.pid ];then
    sh "$directory/mode-control.sh" stop || { echo 'Controller cleanup needs inspection';exit 1; }
fi
stock_count=0
for entry in /proc/[0-9]*/exe;do
    target=$(busybox readlink "$entry" 2>/dev/null) || continue
    case "$target" in
    "$stock") [ "$(digest "$entry")" = "$stock_md5" ] || exit 1;stock_count=$((stock_count+1));;
    "$stock (deleted)"|/userdata/fw-recovery-*/bilbo) echo 'Unjoined hardware owner';exit 1;;
    esac
done
[ "$stock_count" -le 1 ] || exit 1
if [ "$stock_count" = 1 ];then echo 'Stock already running; original startup selected';exit 0;fi
# A stale controller lock is evidence of interrupted cleanup, not permission to
# adopt or kill an unverified daemon. Preserve access for explicit recovery.
[ ! -d /tmp/openmini-control/controller.lock ] || { echo 'Interrupted controller requires inspection';exit 1; }
[ ! -d /tmp/openmini-network/lock ] || exit 1
. /etc/profile.d/RkEnv.sh
busybox setsid "$stock" </dev/null >"$directory/stock-restoration.log" 2>&1 &
echo 'Original startup restored; official Bilbo starting'
