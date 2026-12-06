#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only recovery diagnosis for a Mini after an official firmware update.

`diagnose` runs one fixed, read-only shell script on the Mini and reports the
firmware, startup hooks, installed bundles, hardware owner and the recommended
next step. `plan` additionally checks a built kit against that state and prints
the exact upload commands. Neither command writes to the device: installation
always goes through `stock_update.py upload`, which previews unless --execute.

Transports: the optional USB Telnet support shell (10.10.10.1:4444) or the
pinned-key SSH maintenance route from mini_device.py (.local/device.json).
"""
import argparse
import json
from pathlib import Path
import re
import shlex
import socket
import sys
import time
import uuid

import firmware_baselines

ROOT=Path(__file__).resolve().parents[1]
USB_HOST='10.10.10.1'
TELNET_PORT=4444

# Read-only: md5sum, cat of small fixed files, directory listings and /proc.
# No file is created, changed or removed and no process is signalled.
DIAGNOSE=r'''
m() { busybox md5sum "$1" 2>/dev/null | busybox awk '{print $1}'; }
echo "ledger=$(busybox tr -d ' \t\r\n' </userdata/config/factory/firmware_version.json 2>/dev/null)"
echo "bilbo_md5=$(m /userdata/bin/bilbo)"
echo "updater_md5=$(m /userdata/bin/bilbo_upgrade)"
echo "run_md5=$(m /userdata/run.sh)"
echo "run_launch=$(busybox grep -c '^/userdata/bin/bilbo > /dev/null 2>&1 &$' /userdata/run.sh 2>/dev/null)"
echo "run_hook=$(busybox sed -n 's#^sh \(/userdata/openmini/modes-[0-9a-f]*\)/boot-launch\.sh > /dev/null 2>&1 &$#\1#p' /userdata/run.sh 2>/dev/null | busybox head -1)"
for hook in S18openmini-stop S20openmini-manager S20openmini-usb-telnet; do
 f=/etc/init.d/$hook
 if [ -f "$f" ]; then
  t=$(busybox sed -n 's#^exec sh \(/userdata/openmini/modes-[0-9a-f]*\)/.*#\1#p' "$f" | busybox head -1)
  if busybox grep -q '^exit 0$' "$f" && [ "$(busybox wc -l <"$f")" -le 2 ]; then t=inert; fi
  echo "init_$hook=${t:-present}"
 else echo "init_$hook=absent"; fi
done
t=$(busybox sed -n 's#^exec sh \(/userdata/openmini/modes-[0-9a-f]*\)/.*#\1#p' /userdata/alpaca-restore-stock.sh 2>/dev/null | busybox head -1)
echo "restore_hook=${t:-absent}"
for d in /userdata/openmini/modes-*; do [ -d "$d" ] && echo "bundle=${d##*/modes-} $( [ -f "$d/manager.sh" ] && echo manager || echo legacy )"; done
for d in /userdata/fw-recovery-*; do [ -d "$d" ] && echo "recovery_root=${d##*/}"; done
[ -f /userdata/openmini/site.settings ] && echo site_settings=present || echo site_settings=absent
for z in /userdata/firmware/*.zip; do [ -f "$z" ] && echo "cache=${z##*/} $(m "$z")"; done
# BusyBox df wraps a long device name onto its own line; Available is third from last.
echo "userdata_free_kb=$(busybox df -k /userdata | busybox awk 'NR>1 && NF>=4 {v=$(NF-2)} END {print v+0}')"
stock=0; alpaca=0
for e in /proc/[0-9]*/exe; do
 x=$(busybox readlink "$e" 2>/dev/null) || continue
 case "$x" in /userdata/bin/bilbo*) stock=$((stock+1));; /userdata/fw-recovery-*/bilbo*) alpaca=$((alpaca+1));; esac
done
echo "owner_stock=$stock"; echo "owner_alpaca=$alpaca"
busybox awk '$2 ~ /:2B68$/ && $4=="0A" {f=1} END {print "web_listening=" (f?"yes":"no")}' /proc/net/tcp /proc/net/tcp6 2>/dev/null
[ -r /tmp/openmini-control/controller.pid ] && echo controller_record=present || echo controller_record=absent
[ -r /tmp/openmini-control/diagnostics ] && busybox grep -E '^(compat|action|release|bundle)=' /tmp/openmini-control/diagnostics | busybox sed 's/^/manager_/'
echo "uptime=$(busybox awk '{print int($1)}' /proc/uptime)"
echo diagnose_complete=1
'''


def telnet_run(command,host=USB_HOST,port=TELNET_PORT,timeout=60):
    """Run one command over the USB support shell; returns (exit code, output)."""
    token=uuid.uuid4().hex
    line="printf '\\nBEGIN%s\\n'; sh -c %s; r=$?; printf '\\nEND%s:%%s\\n' \"$r\"\n"%(token,shlex.quote(command),token)
    with socket.create_connection((host,port),timeout=5) as s:
        s.settimeout(0.5)
        try:s.recv(4096)
        except (TimeoutError,socket.timeout):pass
        s.sendall(line.encode());data=b'';end=time.monotonic()+timeout
        while time.monotonic()<end:
            try:
                part=s.recv(65536)
                if not part:break
                data+=part
            except (TimeoutError,socket.timeout):continue
            # Drop Telnet option negotiation (IAC sequences) before parsing.
            text=re.sub(rb'\xff[\xfb-\xfe].|\xff[\xf0-\xfa]',b'',data).decode(errors='replace').replace('\r','')
            match=re.search(r'\nEND'+token+r':(\d+)\n',text)
            if match:
                start=text.find('\nBEGIN'+token+'\n')
                if start<0:raise RuntimeError('Malformed Telnet response')
                return int(match[1]),text[start+len(token)+7:match.start()]
    raise TimeoutError('No complete response from the USB support shell')


def ssh_run(command,config_path):
    import mini_device
    config=mini_device.configuration(Path(config_path))
    host=mini_device.select_host(config)
    result=mini_device.run(config,host,command,timeout=60)
    return result.returncode,result.stdout


def parse(text):
    facts={'bundles':{},'recovery_roots':[],'cache':{}}
    for line in text.splitlines():
        if '=' not in line:continue
        key,value=line.split('=',1)
        if key=='bundle':
            name,kind=(value.split()+['legacy'])[:2];facts['bundles'][name]=kind
        elif key=='recovery_root':facts['recovery_roots'].append(value)
        elif key=='cache':
            name,md5=(value.split()+[''])[:2];facts['cache'][name]=md5
        else:facts[key]=value
    if facts.get('diagnose_complete')!='1':raise RuntimeError('Incomplete diagnosis output')
    return facts


def ledger_version(text):
    values={}
    for key in ('majorVersion','minorVersion','patchVersion','buildVersion'):
        m=re.search(r'"%s":(\d{1,4})[,}]'%key,text or '')
        if not m:return None
        values[key]=m[1]
    return '.'.join(values[k] for k in ('majorVersion','minorVersion','patchVersion','buildVersion'))


def assess(facts):
    """Turn raw facts into findings and a recommendation; pure function (tested offline)."""
    detected=firmware_baselines.by_bilbo_md5(facts.get('bilbo_md5',''))
    ledger=ledger_version(facts.get('ledger'))
    entry=firmware_baselines.BASELINES.get(detected) if detected else None
    findings=[];warnings=[]
    stock=int(facts.get('owner_stock') or 0);alpaca=int(facts.get('owner_alpaca') or 0)
    owner='multiple' if stock+alpaca>1 else 'stock' if stock else 'alpaca' if alpaca else 'none'
    if owner=='multiple':warnings.append('More than one hardware owner is running; inspect before any change.')
    hook=facts.get('run_hook') or ''
    if hook:run_state='alpaca-hook'
    elif entry and facts.get('run_md5')==entry.get('run_md5'):run_state='official'
    elif facts.get('run_launch')=='1':run_state='official-unpinned'
    else:run_state='unknown'
    if detected is None:findings.append('Official application bytes are not in the firmware registry (unsupported firmware).')
    else:findings.append('Official application identified as firmware %s (%s).'%(detected,entry['level']))
    if ledger!=detected and not (entry and ledger==entry.get('transport')):
        warnings.append('Factory ledger %s does not match the identified firmware %s.'%(ledger,detected))
    if entry and facts.get('updater_md5')!=entry.get('updater_md5',facts.get('updater_md5')):
        warnings.append('Official updater bytes differ from the registry.')
    if run_state=='official':findings.append('Startup script is the unmodified official one: the Alpaca selector is not active.')
    if run_state=='unknown':warnings.append('Startup script is not recognised; inspect before installing.')
    manager_target=facts.get('init_S20openmini-manager','absent')
    if manager_target in ('absent','inert'):findings.append('No independent management service is installed.')
    if facts.get('web_listening')!='yes':findings.append('Nothing is listening on port 11112.')
    stale=[h for h in ('init_S18openmini-stop','restore_hook') if facts.get(h,'absent').startswith('/userdata/openmini/modes-')
           and facts[h].rsplit('-',1)[-1]!=(hook.rsplit('-',1)[-1] if hook else None)]
    if stale:findings.append('Recovery hooks still reference a previous bundle; a new kit replaces them, the old bundle stays on storage.')
    installable=entry is not None and entry['level'] in ('verified','unverified')
    if owner=='multiple':action='inspect'
    elif not installable:action='await_release'
    elif ledger!=detected:action='inspect_ledger'
    elif run_state=='unknown':action='inspect_startup'
    else:action='install_kit'
    rec=dict(action=action)
    if action=='install_kit':
        rec.update(baseline=detected,current_version=detected,new_version=entry['transport'],
                   alpaca_switching='enabled' if entry['level']=='verified' else 'disabled unless the kit was built with --allow-unverified-firmware',
                   cache_present=facts['cache'].get(entry['archive_name'])==entry['archive_md5'])
    return dict(detected_firmware=detected,ledger=ledger,level=entry['level'] if entry else 'unsupported',
                startup=run_state,active_bundle=hook.rsplit('-',1)[-1] if hook else None,hardware_owner=owner,
                web_listening=facts.get('web_listening')=='yes',management_service=manager_target,
                bundles=facts['bundles'],recovery_roots=facts['recovery_roots'],site_settings=facts.get('site_settings'),
                userdata_free_kb=int(facts.get('userdata_free_kb') or 0),findings=findings,warnings=warnings,recommendation=rec)


def check_kit(report,kit):
    """Compare a built kit with the assessed device; returns problems (empty = compatible)."""
    package=json.loads((Path(kit)/'package.json').read_text())
    problems=[]
    rec=report['recommendation']
    if rec['action']!='install_kit':problems.append('Device state requires %s before installing.'%rec['action'])
    if package.get('baseline')!=report['detected_firmware']:
        problems.append('Kit baseline %s does not match device firmware %s.'%(package.get('baseline'),report['detected_firmware']))
    size=package['packages']['install']['size']
    # Upload copy, extracted files and the restored update cache all use /userdata.
    if report['userdata_free_kb']*1024<3*size+64*1024*1024:problems.append('Insufficient free space on /userdata for this kit.')
    if package['device_directory'].rsplit('-',1)[-1] in report['bundles']:
        problems.append('This kit bundle is already present on the device; inspect before re-uploading.')
    return package,problems


def gather(args):
    if args.transport=='telnet':code,out=telnet_run(DIAGNOSE,args.host or USB_HOST)
    else:code,out=ssh_run(DIAGNOSE,args.config)
    if code:raise RuntimeError('Diagnosis script failed with exit code %d'%code)
    return assess(parse(out))


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--transport',choices=['telnet','ssh'],default='telnet',help='telnet: USB support shell 10.10.10.1:4444; ssh: pinned key from --config')
    p.add_argument('--host',help='Telnet host (default 10.10.10.1)')
    p.add_argument('--config',type=Path,default=ROOT/'.local/device.json')
    sub=p.add_subparsers(dest='command',required=True)
    sub.add_parser('diagnose',help='Read-only device diagnosis')
    q=sub.add_parser('plan',help='Read-only: check a kit against the device and print the upload commands')
    q.add_argument('--kit',type=Path,required=True);q.add_argument('--wifi-host',required=True,help="Mini's Wi-Fi/LAN address for the vendor upload")
    a=p.parse_args(argv)
    try:
        firmware_baselines.validate()
        report=gather(a)
        if a.command=='plan':
            package,problems=check_kit(report,a.kit)
            rec=report['recommendation']
            report['kit']=dict(baseline=package['baseline'],release=package.get('release'),bundle=package['device_directory'],
                               alpaca_enabled=package.get('alpaca_enabled'),problems=problems)
            if not problems:
                kit=shlex.quote(str(a.kit))
                base='python stock_update.py upload --kit %s --host %s --current-version %s --new-version %s'%(
                    kit,a.wifi_host,rec['current_version'],rec['new_version'])
                report['commands']=[base+'   # preview, uploads nothing',base+' --execute   # only after reviewing the preview']
        print(json.dumps(report,indent=2))
        return 0 if not report['warnings'] and not report.get('kit',{}).get('problems') else 3
    except (OSError,ValueError,RuntimeError,KeyError) as error:
        print(str(error),file=sys.stderr);return 1


if __name__=='__main__':raise SystemExit(main())
