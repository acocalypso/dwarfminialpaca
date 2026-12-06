#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pinned-key Mini maintenance using OpenSSH and the installed recovery helpers."""
import argparse
import ipaddress
import json
import re
from pathlib import Path
import subprocess
import sys

import firmware_baselines

ROOT=Path(__file__).resolve().parents[1]
COMMANDS={
    'network-status':'sh /userdata/openmini/network.sh status',
    'rollback-check':'sh /userdata/nina-restore-stock.sh --check',
    'restore-stock':'sh /userdata/nina-restore-stock.sh',
    'power-restart':'sh /userdata/openmini/reboot.sh --execute',
}
BASELINE_CASES=''.join(" %s) echo 'Official baseline: %s';;\n"%(m,v) for v,m in
                       sorted(firmware_baselines.stock_md5().items(),key=lambda i:firmware_baselines.version_tuple(i[0])))
RECOVERY_STATUS='''set -eu
case "$(busybox md5sum /userdata/bin/bilbo | busybox awk '{print $1}')" in
'''+BASELINE_CASES+r''' *) echo 'Unrecognized official Bilbo bytes';exit 1;;
esac
if [ "$(busybox md5sum /userdata/run.sh | busybox awk '{print $1}')" = "$(busybox md5sum /userdata/openmini/run.sh.original | busybox awk '{print $1}')" ]; then
 echo 'Official Bilbo bytes and original startup verified.'
else
 sh /userdata/nina-restore-stock.sh --check
fi'''
STATUS={
    'network':r'''. /etc/profile.d/RkEnv.sh
if sh /userdata/openmini/network.sh check; then
 sh /userdata/openmini/network.sh status
else
 echo 'network_owner=stock-or-external'
 if ifconfig wlan1 | busybox grep -q 'inet addr:192.168.88.1 ' &&
    iw dev wlan1 info | busybox grep -q 'type AP' &&
    [ "$(cat /sys/class/net/wlan1/operstate)" = up ]; then
  echo 'hotspot=ready address=192.168.88.1'
 else echo 'hotspot=unavailable';fi
 timeout -t 3 wpa_cli -i wlan0 status 2>/dev/null | busybox grep -E '^(wpa_state|ip_address)=' || :
fi''',
    'recovery':RECOVERY_STATUS,
    'application':r'''stock='';custom='';count=0
for entry in /proc/[0-9]*/exe; do
 target=$(busybox readlink "$entry" 2>/dev/null) || continue
 case "$target" in
 /userdata/bin/bilbo) stock=${entry#/proc/};stock=${stock%/exe};count=$((count+1));;
 /userdata/fw-recovery-*/bilbo) custom=${entry#/proc/};custom=${custom%/exe};count=$((count+1));;
 esac
done
[ "$count" -le 1 ] || { echo 'Multiple application owners detected';exit 1; }
if [ -n "$stock" ];then printf 'mode=stock pid=%s\n' "$stock"
elif [ -n "$custom" ];then
 printf 'mode=alpaca-candidate pid=%s\n' "$custom"
 if [ -r /tmp/openmini-control/application.pid ] && [ -r /tmp/openmini-control/controller.pid ];then
  read -r app born exe mode </tmp/openmini-control/application.pid
  read -r owner owner_born </tmp/openmini-control/controller.pid
  case "$app:$born:$owner:$owner_born" in *[!0-9:]*|:*|*:) exit 1;;esac
  [ "$app" = "$custom" ] && [ "$mode" = alpaca ] &&
   [ "$(busybox awk '{print $22}' /proc/$app/stat)" = "$born" ] &&
   [ "$(busybox readlink /proc/$app/exe)" = "$exe" ] &&
   [ "$(busybox md5sum /proc/$app/exe | busybox awk '{print $1}')" = "$(busybox md5sum "$exe" | busybox awk '{print $1}')" ] &&
   [ "$(busybox awk '{print $22}' /proc/$owner/stat)" = "$owner_born" ] &&
   [ "$(busybox awk '{print $3}' /proc/$owner/stat)" != Z ] || exit 1
  echo 'Mode-controller application identity verified.'
 else sh /userdata/nina-restore-stock.sh --check;fi
else echo 'mode=none';fi''',
    'boot_id':'cat /proc/sys/kernel/random/boot_id',
}


def configuration(path,hosts=None,key=None,known_hosts=None,port=None):
    data=json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {}
    if not isinstance(data,dict) or set(data)-{'hosts','key','known_hosts','port','host_key_alias'}:
        raise ValueError('Unsupported device configuration fields')
    addresses=hosts or data.get('hosts',[])
    if not isinstance(addresses,list) or not addresses:raise ValueError('Supply --host or a local config with hosts')
    addresses=[str(ipaddress.ip_address(h)) for h in addresses]
    paths=[]
    for value in [key or data.get('key'),known_hosts or data.get('known_hosts')]:
        if not value:raise ValueError('Supply a private key and pinned known-hosts file')
        p=Path(value).expanduser().resolve(strict=True)
        if not p.is_file():raise ValueError('Key and known-hosts paths must be files')
        paths.append(p)
    selected_port=port if port is not None else data.get('port',54227)
    if not isinstance(selected_port,int) or isinstance(selected_port,bool) or not 1<=selected_port<=65535:
        raise ValueError('Invalid SSH port')
    alias=data.get('host_key_alias')
    if alias is not None and (not isinstance(alias,str) or not re.fullmatch(r'[A-Za-z0-9_.:\[\]-]{1,255}',alias)):
        raise ValueError('Invalid pinned host-key alias')
    return dict(hosts=addresses,key=paths[0],known_hosts=paths[1],port=selected_port,host_key_alias=alias)

def ssh_arguments(config,host,command):
    alias=['-o','HostKeyAlias='+config['host_key_alias']] if config.get('host_key_alias') else []
    return ['ssh',*alias,'-T','-p',str(config['port']),'-o','BatchMode=yes',
        '-o','StrictHostKeyChecking=yes','-o','IdentitiesOnly=yes',
        '-o','ConnectTimeout=4','-o','ConnectionAttempts=1',
        '-o','ServerAliveInterval=5','-o','ServerAliveCountMax=2',
        '-o','UserKnownHostsFile='+str(config['known_hosts']),'-i',str(config['key']),
        '-l','root',host,command]

def run(config,host,command,timeout=20):
    return subprocess.run(ssh_arguments(config,host,command),capture_output=True,text=True,
                          timeout=timeout,check=False)

def select_host(config):
    for host in config['hosts']:
        try:
            result=run(config,host,'printf openmini-maintenance',timeout=8)
        except subprocess.TimeoutExpired:continue
        if result.returncode==0 and result.stdout=='openmini-maintenance':return host
    raise RuntimeError('No configured Mini route accepted the pinned SSH identity')


def active_mode_directory(config,host):
    command=r'''if [ -r /tmp/openmini-control/controller.pid ];then
 read -r pid born </tmp/openmini-control/controller.pid
 case "$pid:$born" in *[!0-9:]*|:*|*:) exit 1;;esac
 [ "$pid" -gt 1 ] && [ "$(busybox awk '{print $22}' /proc/$pid/stat 2>/dev/null)" = "$born" ] &&
 [ "$(busybox awk '{print $3}' /proc/$pid/stat 2>/dev/null)" != Z ] || exit 1
 busybox tr '\000' '\n' </proc/$pid/cmdline | busybox awk '/^\/userdata\/openmini\/modes-[0-9a-f]+\/mode-control.sh$/ {print}'
fi'''
    result=run(config,host,command,timeout=10)
    path=result.stdout.strip()
    if result.returncode==0 and re.fullmatch(r'/userdata/openmini/modes-[a-f0-9]{7,40}/mode-control.sh',path):
        return path.rsplit('/',1)[0]
    return None

def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--config',type=Path,default=ROOT/'.local/device.json')
    p.add_argument('--host',action='append',help='Numeric address; repeat USB first, then LAN')
    p.add_argument('--key',type=Path);p.add_argument('--known-hosts',type=Path)
    p.add_argument('--port',type=int)
    p.add_argument('action',choices=['status',*COMMANDS])
    p.add_argument('--execute',action='store_true',help='Required for stock restoration or power-controller restart')
    a=p.parse_args(argv)
    if a.action in ['restore-stock','power-restart'] and not a.execute:
        p.error('This changes the running device; add --execute intentionally')
    try:
        config=configuration(a.config,a.host,a.key,a.known_hosts,a.port)
        host=select_host(config)
        commands=dict(STATUS) if a.action=='status' else {a.action:COMMANDS[a.action]}
        directory=active_mode_directory(config,host)
        if a.action=='status' and directory:
            commands['recovery']='sh '+directory+'/restore.sh --check'
        elif a.action!='status':
            if directory:
                scripts={'network-status':'network.sh status','rollback-check':'restore.sh --check',
                         'restore-stock':'restore.sh','power-restart':'reboot.sh --execute'}
                commands={a.action:'sh '+directory+'/'+scripts[a.action]}
        report={'host':host,'results':{}}
        for name,command in commands.items():
            r=run(config,host,command,timeout=40 if a.execute else 20)
            report['results'][name]={'exit_code':r.returncode,'output':r.stdout.strip(),'error':r.stderr.strip()}
        print(json.dumps(report,indent=2));return int(any(r['exit_code'] for r in report['results'].values()))
    except (OSError,ValueError,RuntimeError,subprocess.TimeoutExpired) as error:
        print(str(error),file=sys.stderr);return 1

if __name__=='__main__':raise SystemExit(main())
