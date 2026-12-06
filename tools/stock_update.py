#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build an additive stock-Mini installer; upload only with explicit --execute."""
import argparse
import hashlib
import io
import ipaddress
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import tarfile
import urllib.parse
import urllib.request
import uuid
import zipfile

import firmware_baselines
import mini_mode

ROOT=Path(__file__).resolve().parents[1]
MAX_ZIP=64*1024*1024
SCHEMA=3
# Kit files copied next to the packages so the kit is self-contained.
KIT_TOOLS=('stock_update.py','mini_mode.py','firmware_baselines.py','mini_recover.py')


def digest(data):return hashlib.sha256(data).hexdigest()
def md5(data):return hashlib.md5(data).hexdigest()


def identify_archive(path,baseline=None):
    """Return (registry entry, archive bytes, official run.sh, ledger bytes) for a pinned official ZIP."""
    data=Path(path).read_bytes()
    found=[v for v in firmware_baselines.installer_versions()
           if firmware_baselines.BASELINES[v]['archive_sha256']==digest(data)]
    if not found:
        raise ValueError('Not a pinned official Mini archive; supported: '+', '.join(firmware_baselines.installer_versions()))
    version=found[0]
    if baseline is not None and baseline!=version:
        raise ValueError('Archive is official Mini %s, not the requested %s'%(version,baseline))
    entry=firmware_baselines.installer(version)
    if len(data)!=entry['archive_size'] or md5(data)!=entry['archive_md5']:raise ValueError('Archive size/MD5 mismatch')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name,key in [('bin/bilbo','bilbo_sha256'),('bin/run.sh','run_sha256'),('bin/bilbo_upgrade','updater_sha256')]:
            if digest(z.read(name))!=entry[key]:raise ValueError('Official member mismatch: '+name)
        ledger=z.read('config/factory/firmware_version.json')
        original=z.read('bin/run.sh')
    if json.loads(ledger)!=firmware_baselines.ledger_values(version) or md5(ledger)!=entry['ledger_md5']:
        raise ValueError('Unexpected official version ledger')
    if md5(original)!=entry['run_md5'] or original.count(firmware_baselines.LAUNCH_LINE)!=1:
        raise ValueError('Official startup does not contain exactly one application launch line')
    return entry,data,original,ledger


def official_startup(path):
    """Backward-compatible helper: official run.sh of a pinned archive."""
    return identify_archive(path)[2]


def arm_binary(path):
    data=Path(path).read_bytes()
    if len(data)<52 or data[:6]!=b'\x7fELF\x01\x01' or data[18:20]!=b'\x28\x00':
        raise ValueError('Expected ARM32 little-endian ELF: '+str(path))
    # The camera requires the Mini time32/uClibc ABI, not the static musl build.
    phoff=struct.unpack_from('<I',data,28)[0]
    phsize,phcount=struct.unpack_from('<HH',data,42)
    if phsize!=32 or not phcount or phoff+phsize*phcount>len(data):raise ValueError('Invalid ELF program headers')
    loaders=[]
    for i in range(phcount):
        header=struct.unpack_from('<8I',data,phoff+i*phsize)
        if header[0]==3:
            start,length=header[1],header[4]
            if start+length>len(data):raise ValueError('Invalid ELF interpreter')
            loaders.append(data[start:start+length])
    if loaders!=[b'/lib/ld-uClibc.so.0\0']:raise ValueError('Use the uClibc build: '+str(path))
    return data


def write_package(path,entries):
    """Entries are (group, fixed basename, fixed absolute target directory, bytes, executable)."""
    info=[]
    with zipfile.ZipFile(path,'x',zipfile.ZIP_DEFLATED) as z:
        # The vendor extractor does not create implicit parent directories.
        for group in sorted({e[0] for e in entries}):
            zi=zipfile.ZipInfo(group+'/',(2026,1,1,0,0,0));zi.create_system=3
            zi.external_attr=((stat.S_IFDIR|0o755)<<16)|0x10;z.writestr(zi,b'')
        for group,name,target,data,execute in entries:
            if group not in ('bin','config') or not re.fullmatch(r'[A-Za-z0-9_.-]+',name):raise ValueError('Unsafe package name')
            if not re.fullmatch(r'/(?:[A-Za-z0-9_.-]+/)*[A-Za-z0-9_.-]+',target):raise ValueError('Unsafe installation target')
            zi=zipfile.ZipInfo(group+'/'+name,(2026,1,1,0,0,0));zi.create_system=3
            zi.external_attr=(stat.S_IFREG | (0o755 if execute else 0o644))<<16
            zi.compress_type=zipfile.ZIP_DEFLATED;z.writestr(zi,data)
            info.append(dict(group=group,name=name,target_path=target,is_directory=False,need_execute=int(execute),sha256=digest(data)))
        for group in ('bin','config'):
            rows=[{k:r[k] for k in ('name','target_path','is_directory','need_execute')} for r in info if r['group']==group]
            if rows:z.writestr(group+'/update.json',json.dumps({'fileInfo':rows},indent=2)+'\n')
    data=path.read_bytes()
    return dict(filename=path.name,size=len(data),md5=md5(data),sha256=digest(data),files=info)


def recovery_root(baseline):
    # 1.1.4.19 keeps its historical directory; each baseline gets its own root.
    return '/userdata/fw-recovery-alpaca'+baseline.replace('.','')


def ledger_restore_script(entry,directory,ledger):
    """First-boot ledger and update-cache restoration.

    Runs from the boot entry, after the vendor wrote the transport ledger.
    It accepts only the pinned baseline or this kit's transport value, and only
    while the pinned official Bilbo is installed; any later official firmware
    (different Bilbo bytes or ledger) is refused, so a later ledger is never
    reset to an older version.
    """
    values=firmware_baselines.ledger_values(entry['version'])
    transport=firmware_baselines.ledger_values(entry['transport'])
    keys=('majorVersion','minorVersion','patchVersion','buildVersion')
    accepted=sorted({json.dumps(values,sort_keys=True,separators=(',',':')),
                     json.dumps({k:values[k] for k in keys},separators=(',',':')),
                     json.dumps(transport,sort_keys=True,separators=(',',':')),
                     json.dumps({k:transport[k] for k in keys},separators=(',',':'))})
    patterns='|'.join("'"+a+"'" for a in accepted)
    return ('''#!/bin/sh
set -eu
[ "$(id -u)" = 0 ]
md5() { busybox md5sum "$1" | busybox awk '{print $1}'; }
file=/userdata/config/factory/firmware_version.json
source='''+directory+'''/stock-version.json
archive='''+directory+'''/stock-firmware.zip
[ ! -L "$file" ] && [ ! -L "$source" ] && [ ! -L "$archive" ]
[ "$(md5 /userdata/bin/bilbo)" = '''+entry['bilbo_md5']+''' ]
[ "$(md5 "$source")" = '''+md5(ledger)+''' ]
current=$(busybox tr -d ' \\t\\r\\n' <"$file")
case "$current" in
 '''+patterns+''') ;;
 *) echo 'Unknown factory ledger; refusing version restoration' >&2;exit 1;;
esac
# Vendor upload cleanup deletes the previous full ZIP. Restore that exact ZIP
# as well, so a subsequent official delta has its correct baseline input.
cache=/userdata/firmware/'''+entry['archive_name']+'''
if [ ! -f "$cache" ] || [ -L "$cache" ] || [ "$(md5 "$cache")" != '''+entry['archive_md5']+''' ];then
 [ "$(md5 "$archive")" = '''+entry['archive_md5']+''' ]
 rm -f "$cache.alpaca-new"
 cp "$archive" "$cache.alpaca-new"
 [ "$(md5 "$cache.alpaca-new")" = '''+entry['archive_md5']+''' ]
 sync
 mv "$cache.alpaca-new" "$cache"
fi
# Rewrite only when needed; unchanged boots do not write flash.
if [ "$(md5 "$file")" != '''+md5(ledger)+''' ];then
 cp "$source" "$file.alpaca-new"
 chmod 644 "$file.alpaca-new"
 [ "$(md5 "$file.alpaca-new")" = '''+md5(ledger)+''' ]
 sync
 mv "$file.alpaca-new" "$file"
 sync
fi
''').encode()


def build(archive,binaries,output,directions='0,0',mount_mode='altaz',usb_telnet=False,focuser_motion=False,
          baseline=None,allow_unverified=False,release='dev'):
    output=Path(output);binaries=Path(binaries)
    if output.exists():raise ValueError('Output directory must not exist')
    entry,archive_data,original,ledger=identify_archive(archive,baseline)
    baseline=entry['version'];transport=entry['transport']
    if entry['level']!='unverified':allow_unverified=False
    alpaca_enabled=mini_mode.alpaca_allowed(baseline,allow_unverified)
    if not re.fullmatch(r'[A-Za-z0-9._+-]{1,40}',release):raise ValueError('Release must be a short plain identifier')
    runtime=arm_binary(binaries/'bilbo')
    web=arm_binary(binaries/'dwarf-wifi-setup');probe=arm_binary(binaries/'dwarf-mini-motor-probe')
    # Include template identity so rebuilt tooling never collides with old bundles.
    identity=hashlib.sha256(runtime+web+probe)
    for f in sorted((ROOT/'tools/deployment').iterdir()):
        if f.is_file():identity.update(f.name.encode()+f.read_bytes())
    for n in ('stock_update.py','mini_mode.py','firmware_baselines.py'):identity.update((ROOT/'tools'/n).read_bytes())
    identity.update((directions+mount_mode+str(usb_telnet)+str(focuser_motion)+baseline+str(allow_unverified)+release).encode())
    version=identity.hexdigest()[:12]
    directory='/userdata/openmini/modes-'+version
    root=recovery_root(baseline)
    candidate=root+'/candidate-'+version+'/bilbo'
    output.mkdir(parents=True)
    source=output/'original-run.sh';source.write_bytes(original)
    bundle=output/'mode-bundle'
    manifest=mini_mode.render(source,candidate,md5(runtime),bundle,directory,binaries,
                             directions,'unrestricted',None,mount_mode,baseline,False,focuser_motion,allow_unverified,release)
    ledger_restore=ledger_restore_script(entry,directory,ledger)
    new_run=original.replace(mini_mode.OLD,('sh '+directory+'/boot-launch.sh > /dev/null 2>&1 &\n').encode())
    previous=manifest['selected_run_md5'];selected=md5(new_run)
    payload={n:(bundle/n).read_bytes() for n in manifest['files']}
    for n in payload:
        if n not in ('dwarf-wifi-setup','dwarf-mini-motor-probe'):
            payload[n]=payload[n].replace(previous.encode(),selected.encode())
    payload['run.sh']=new_run
    payload['stock-version.json']=ledger;payload['restore-ledger.sh']=ledger_restore
    payload['stock-firmware.zip']=archive_data
    # The management service verifies the final installed bytes.
    required={n:md5(payload[n]) for n in mini_mode.REQUIRED}
    required['restore-ledger.sh']=md5(ledger_restore)
    payload['manager.sh']=mini_mode.render_manager(directory,baseline,candidate,md5(runtime),selected,required,alpaca_enabled,release)
    # Guard the additive startup against missing files and later vendor updates.
    checks=['[ "$(md5 /userdata/bin/bilbo)" = '+entry['bilbo_md5']+' ]',
            '[ "$(md5 '+candidate+')" = '+md5(runtime)+' ]']
    checks += ['[ "$(md5 '+directory+'/'+n+')" = '+md5(payload[n])+' ]' for n in mini_mode.REQUIRED]
    launcher=('#!/bin/sh\n. /etc/profile.d/RkEnv.sh\nmd5() { busybox md5sum "$1" 2>/dev/null | busybox awk \'{print $1}\'; }\n'
              +'# The browser service is independent and never starts an application.\n'
              +'if [ "$(md5 '+directory+'/manager.sh)" = '+md5(payload['manager.sh'])+' ];then sh '+directory+'/manager.sh start >/dev/null 2>&1 || :;fi\n'
              +'if [ "$(md5 '+directory+'/restore-ledger.sh)" != '+md5(ledger_restore)+' ] || ! sh '+directory+'/restore-ledger.sh;then\n'
              +' echo "Version restoration needs inspection; starting official Bilbo" >&2\n exec /userdata/bin/bilbo\nfi\n'
              +'if '+ ' &&\n   '.join(checks)+';then\n exec sh '+directory+'/mode-control.sh run\nfi\n'
              +'echo "Alpaca add-on incomplete or stock changed; starting official Bilbo" >&2\nexec /userdata/bin/bilbo\n').encode()
    payload['boot-launch.sh']=launcher
    remove_boot=('''#!/bin/sh
set -eu
. /etc/profile.d/RkEnv.sh
directory='''+directory+'''
original="$directory/run.sh.original"
[ "$(busybox md5sum "$original" | busybox awk '{print $1}')" = '''+md5(original)+''' ]
if ! sh "$directory/restore-ledger.sh";then
 echo 'Removal incomplete: factory ledger needs inspection' >&2
 exec sh "$original"
fi
cp -p "$original" /userdata/run.sh.alpaca-remove
chmod 755 /userdata/run.sh.alpaca-remove
sync
mv /userdata/run.sh.alpaca-remove /userdata/run.sh
sync
exec sh /userdata/run.sh
''').encode()
    payload['remove-on-boot.sh']=remove_boot
    # Helpers first, shutdown and management hooks next, startup selector last.
    # Canonical Bilbo and the updater are never installation targets.
    # The vendor creates one target directory at a time, not missing parents.
    # Seed both roots before any nested destination is processed.
    entries=[('bin','openmini-root.marker','/userdata/openmini',b'DWARF Mini Alpaca\n',False),
             ('bin','recovery-root.marker',root,b'DWARF Mini Alpaca\n',False),
             ('config','bilbo',str(PurePosixPath(candidate).parent),runtime,True)]
    for n,data in payload.items():
        if n not in ('run.sh','activate.sh'):entries.append(('bin',n,directory,data,n not in ('stock-version.json','stock-firmware.zip')))
    hook=('#!/bin/sh\nexec sh '+directory+'/boot-stop "$@"\n').encode()
    # Runs from rcS after S20linkmount has mounted /userdata, before S21appinit
    # launches /userdata/run.sh. A missing bundle must never disturb boot.
    manager_hook=('#!/bin/sh\n[ -f '+directory+'/manager.sh ] || exit 0\nexec sh '+directory+'/manager.sh "$@"\n').encode()
    restore=('#!/bin/sh\nexec sh '+directory+'/restore.sh "$@"\n').encode()
    entries += [('bin','S18openmini-stop','/etc/init.d',hook,True),
                ('bin','S20openmini-manager','/etc/init.d',manager_hook,True),
                ('bin','alpaca-restore-stock.sh','/userdata',restore,True),
                ('bin','run.sh','/userdata',new_run,True)]
    if usb_telnet:
        entries.insert(-1,('bin','S20openmini-usb-telnet','/etc/init.d',
                          (ROOT/'tools/deployment/mini-usb-telnet.sh').read_bytes(),True))
    install=write_package(output/'mini-alpaca-install.zip',entries)
    inert=b'#!/bin/sh\nexit 0\n'
    rollback_entries=[
        ('bin','stock-firmware.zip',directory,archive_data,False),
        ('bin','stock-version.json',directory,ledger,False),
        ('bin','restore-ledger.sh',directory,ledger_restore,True),
        ('bin','run.sh.original',directory,original,True),
        ('bin','remove-on-boot.sh',directory,remove_boot,True),
        ('bin','S18openmini-stop','/etc/init.d',inert,True),
        ('bin','S20openmini-manager','/etc/init.d',inert,True),
        ('bin','run.sh','/userdata',('#!/bin/sh\nexec sh '+directory+'/remove-on-boot.sh\n').encode(),True)]
    rollback=write_package(output/'mini-alpaca-remove.zip',rollback_entries)
    report=dict(schema_version=SCHEMA,baseline=baseline,firmware_level=entry['level'],transport_version=transport,device_id=firmware_baselines.DEVICE_ID,
                device_directory=directory,candidate=candidate,official_sha256=entry['archive_sha256'],default_mode='stock',
                focuser_motion=focuser_motion,release=release,alpaca_enabled=alpaca_enabled,allow_unverified_firmware=allow_unverified,
                hardware_verified=entry['level']=='verified',hardware_installation_verified=False,
                startup_md5=selected,manager_md5=md5(payload['manager.sh']),packages={'install':install,'remove':rollback},
                transport_note='Next boot restores the pinned %s ledger after the vendor writes transport version %s. Both install and removal use the same %s -> %s transport transition.'%(baseline,transport,baseline,transport))
    report['usb_telnet']=usb_telnet
    if usb_telnet:
        report['packages']['remove-with-support']=write_package(output/'mini-alpaca-remove-with-support.zip',
            rollback_entries+[('bin','S20openmini-usb-telnet','/etc/init.d',inert,True)])
    (output/'package.json').write_text(json.dumps(report,indent=2)+'\n',newline='\n')
    # Project source is separate from the nested, unmodified vendor firmware.
    with tarfile.open(output/'source.tar.gz','w:gz') as tar:
        for n in ('src','include','tools','web','docs','tests','Makefile','README.md','LICENSE','NOTICE','.gitattributes','.gitignore'):
            if not (ROOT/n).exists():continue
            def clean(info):
                return None if '__pycache__' in PurePosixPath(info.name).parts else info
            tar.add(ROOT/n,arcname='dwarfminialpaca/'+n,filter=clean)
    shutil.copy2(ROOT/'LICENSE',output/'LICENSE')
    (output/'VENDOR_FIRMWARE.txt').write_text('The nested stock-firmware.zip is the unmodified DWARFLAB Mini %s firmware.\nIt retains the manufacturer and third-party licenses; it is not licensed by this project.\nSource URL: %s\nSHA256: %s\n'%(baseline,firmware_baselines.archive_url(baseline),entry['archive_sha256']),newline='\n')
    shutil.copy2(ROOT/'docs/INSTALL.md',output/'INSTALL.md')
    for n in KIT_TOOLS:
        if (ROOT/'tools'/n).exists():shutil.copy2(ROOT/'tools'/n,output/n)
    # Rendering intermediates are private build inputs, not release contents.
    source.unlink()
    for n in bundle.iterdir():n.unlink()
    bundle.rmdir()
    (output/'SHA256SUMS').write_text(''.join(digest(p.read_bytes())+'  '+p.name+'\n' for p in sorted(output.iterdir()) if p.is_file()),newline='\n')
    return report


def version_tuple(text):
    return firmware_baselines.version_tuple(text)


def inspect_kit(kit,action):
    kit=Path(kit);report=json.loads((kit/'package.json').read_text())
    if report.get('device_id')!=firmware_baselines.DEVICE_ID:raise ValueError('Not a Mini kit')
    entry=firmware_baselines.installer(report.get('baseline'))
    if report.get('transport_version')!=entry['transport'] or report.get('official_sha256')!=entry['archive_sha256']:
        raise ValueError('Kit does not match the firmware registry')
    if action not in report['packages']:raise ValueError('Kit has no %s package'%action)
    row=report['packages'][action];path=kit/row['filename'];data=path.read_bytes()
    if len(data)>MAX_ZIP or len(data)!=row['size'] or digest(data)!=row['sha256'] or md5(data)!=row['md5']:
        raise ValueError('Package checksum mismatch')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        if z.testzip():raise ValueError('ZIP CRC failed')
        expected=({r['group']+'/'+r['name'] for r in row['files']} | {r['group']+'/update.json' for r in row['files']}
                  | {r['group']+'/' for r in row['files']})
        if len(z.namelist())!=len(expected) or set(z.namelist())!=expected:raise ValueError('Unexpected ZIP contents')
        for r in row['files']:
            if digest(z.read(r['group']+'/'+r['name']))!=r['sha256']:raise ValueError('Payload checksum mismatch')
        for group in {r['group'] for r in row['files']}:
            expected_rows=[{k:r[k] for k in ('name','target_path','is_directory','need_execute')} for r in row['files'] if r['group']==group]
            if json.loads(z.read(group+'/update.json'))!={'fileInfo':expected_rows}:raise ValueError('Installation manifest mismatch')
    return report,row,data


def device_version(base):
    with urllib.request.urlopen(base+'/getDefaultParamsConfig',timeout=8) as r:v=json.load(r)
    if v.get('code')!=0 or not isinstance(v.get('data'),dict):raise ValueError('Device config unavailable')
    d=v['data'];return '.'.join(str(d['fw'+k+'Version']) for k in ('Major','Minor','Patch','Build'))


def mode_state(host):
    with urllib.request.urlopen('http://'+host+':11112/mode',timeout=8) as r:return json.load(r)


def upload(kit,action,host,current,new,execute=False):
    host=str(ipaddress.IPv4Address(host));base='http://'+host+':8082'
    report,row,data=inspect_kit(kit,action)
    if report.get('schema_version') not in (2,SCHEMA):raise ValueError('Rebuild a kit with first-boot version-ledger restoration')
    baseline=report['baseline'];transport=report['transport_version']
    if current!=baseline or new!=transport:
        raise ValueError('This kit requires the exact %s -> %s transport transition; finish the previous boot first'%(baseline,transport))
    if version_tuple(new)<=version_tuple(current):raise ValueError('newVersion must exceed the confirmed factory/update ledger')
    if action in ('remove','remove-with-support'):
        mode=mode_state(host)
        if not mode.get('available') or mode.get('pending') or mode.get('actual')!='stock' or mode.get('state')!='ready':
            raise ValueError('Return to DWARFLAB mode and finish the handoff before removal')
    actual=device_version(base)
    if actual!=baseline:raise ValueError('Application version %s is not this kit\'s pinned %s baseline'%(actual,baseline))
    metadata={'data':dict(deviceId=firmware_baselines.DEVICE_ID,fileMd5=row['md5'],fileName=row['filename'],fileSize=len(data),
                         fullFileMd5=row['md5'],newVersion=new,oldVersion=current,updateFileType=0,updateType=0)}
    result=dict(host=host,application_version=actual,package=row['filename'],bytes=len(data),firmwareInfo=metadata,
                firmware_level=report.get('firmware_level'),alpaca_enabled=report.get('alpaca_enabled'),
                uploaded=False,note='Displayed application version does not independently confirm the factory update ledger.')
    if not execute:return result
    boundary='Alpaca'+uuid.uuid4().hex
    body=(f'--{boundary}\r\nContent-Disposition: form-data; name="firmwareFileName"; filename="{row["filename"]}"\r\nContent-Type: application/zip\r\n\r\n'.encode()
          +data+f'\r\n--{boundary}\r\nContent-Disposition: form-data; name="firmwareInfo"\r\n\r\n'.encode()
          +json.dumps(metadata).encode()+f'\r\n--{boundary}--\r\n'.encode())
    request=urllib.request.Request(base+'/uploadFirmwareDiff',data=body,headers={'Content-Type':'multipart/form-data; boundary='+boundary})
    # No automatic retries: a lost response does not prove installation failed.
    with urllib.request.urlopen(request,timeout=180) as r:response=json.load(r)
    result['response']=response;result['uploaded']=response.get('code')==0
    if not result['uploaded']:raise RuntimeError('Vendor updater rejected package: '+json.dumps(response))
    result['installation_verified']=False
    return result


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    b=sub.add_parser('build');b.add_argument('--official-archive',type=Path,required=True)
    b.add_argument('--binary-directory',type=Path,required=True);b.add_argument('--output',type=Path,required=True)
    b.add_argument('--baseline',choices=firmware_baselines.installer_versions(),help='Expected firmware; default: identified from the archive')
    b.add_argument('--directions',default='0,0');b.add_argument('--mount-mode',choices=['altaz','eq-north','eq-south'],default='altaz')
    b.add_argument('--usb-telnet',action='store_true',help='Opt-in USB-only root Telnet support on 10.10.10.1:4444')
    b.add_argument('--focuser-motion',action='store_true',help='Healthy Mini only: enable native absolute focusing')
    b.add_argument('--allow-unverified-firmware',action='store_true',
                   help='Hardware validation kit: allow Alpaca switching on firmware whose hardware access is not yet verified')
    b.add_argument('--release',default='dev',help='Release identifier shown in the browser')
    u=sub.add_parser('upload');u.add_argument('--kit',type=Path,required=True);u.add_argument('--host',required=True)
    u.add_argument('--action',choices=['install','remove','remove-with-support'],default='install');u.add_argument('--current-version',required=True)
    u.add_argument('--new-version',required=True);u.add_argument('--execute',action='store_true')
    a=p.parse_args(argv)
    try:
        firmware_baselines.validate()
        if a.command=='build':r=build(a.official_archive,a.binary_directory,a.output,a.directions,a.mount_mode,a.usb_telnet,a.focuser_motion,
                                      a.baseline,a.allow_unverified_firmware,a.release)
        else:r=upload(a.kit,a.action,a.host,a.current_version,a.new_version,a.execute)
        print(json.dumps(r,indent=2));return 0
    except (OSError,ValueError,RuntimeError,KeyError,zipfile.BadZipFile) as e:p.exit(1,str(e)+'\n')


if __name__=='__main__':raise SystemExit(main())
