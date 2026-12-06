#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Called only after all bundle assets have passed pinned-SSH SHA-256 readback.
set -eu
umask 077
directory='@MODE_DIRECTORY@'
original_md5='@ORIGINAL_RUN_MD5@'
selected_md5='@RUN_MD5@'
root='/userdata'
init='/etc/init.d/S18openmini-stop'
manager_init='/etc/init.d/S20openmini-manager'
control='/tmp/openmini-control'
stock_md5='558770715b26a9112d73d8eff2154242'
digest() { busybox md5sum "$1" | busybox awk '{print $1}'; }
[ "$(id -u)" = 0 ] || exit 1
case "${1:-}" in --check|--execute) ;;*) exit 2;;esac
[ ! -e /tmp/openmini-shutdown ] || exit 1
[ ! -L "$root/bin/bilbo" ] && [ "$(digest "$root/bin/bilbo")" = "$stock_md5" ] || exit 1
[ ! -L "$root/run.sh" ] && [ "$(digest "$directory/run.sh.original")" = "$original_md5" ] || exit 1
[ "$(digest "$directory/run.sh")" = "$selected_md5" ] || exit 1
current=$(digest "$root/run.sh")
case "$current" in "$original_md5"|"$selected_md5") ;;*) echo 'Unexpected startup bytes';exit 1;;esac
sh "$directory/mode-control.sh" check
read -r pid born <"$control/controller.pid"
busybox tr '\000' '\n' <"/proc/$pid/cmdline" | busybox grep -Fxq "$directory/mode-control.sh"
[ "$(cat "$control/mode.actual")" = stock ] && [ "$(cat "$control/mode.state")" = ready ]
sh "$directory/mode-health.sh" stock
for path in "$root/openmini/boot-stop" "$root/openmini/reboot.sh" "$root/nina-restore-stock.sh" "$init";do
    [ -f "$path" ] && [ ! -L "$path" ] || { echo 'Unexpected recovery hook';exit 1; }
done
[ "$1" != --check ] || { echo 'Stock-default activation preflight passed';exit 0; }
[ "$current" != "$selected_md5" ] || { echo 'Mode startup already selected';exit 0; }
backup="$directory/previous-hooks"
if [ ! -d "$backup" ];then
    mkdir "$backup.new"
    cp -p "$root/openmini/boot-stop" "$backup.new/boot-stop"
    cp -p "$root/openmini/reboot.sh" "$backup.new/reboot.sh"
    cp -p "$root/nina-restore-stock.sh" "$backup.new/nina-restore-stock.sh"
    cp -p "$init" "$backup.new/S18openmini-stop"
    [ ! -f "$manager_init" ] || cp -p "$manager_init" "$backup.new/S20openmini-manager"
    : >"$backup.new/complete"
    sync
    mv "$backup.new" "$backup"
fi
[ -f "$backup/complete" ] || exit 1
install_hook() {
    # Fixed rendered paths only; publish complete executable files atomically.
    printf '#!/bin/sh\nexec sh "%s/%s" "$@"\n' "$directory" "$2" >"$1.mode-new"
    chmod 700 "$1.mode-new"
    mv "$1.mode-new" "$1"
}
# Install recovery and shutdown paths before selecting the new startup line.
# An interrupted installation still boots stock until the final rename.
install_hook "$root/nina-restore-stock.sh" restore.sh
install_hook "$root/openmini/boot-stop" boot-stop
install_hook "$init" boot-stop
install_hook "$root/openmini/reboot.sh" reboot.sh
[ ! -L "$manager_init" ] || exit 1
install_hook "$manager_init" manager.sh
sync
cp -p "$directory/run.sh" "$root/run.sh.mode-new"
[ "$(digest "$root/run.sh.mode-new")" = "$selected_md5" ]
mv "$root/run.sh.mode-new" "$root/run.sh"
sync
echo 'Stock-default mode startup selected; running stock unchanged'
