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

import mini_mode

ROOT=Path(__file__).resolve().parents[1]
BASELINE='1.1.4.19'
TRANSPORT_VERSION='1.1.4.20'
OFFICIAL_SHA256='40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05'
BILBO_SHA256='e644d0c90ef78dd3b6de63f32312ce62b1240e3c3728cb67985dfc8836959246'
RUN_SHA256='6cf890effed15f59d5bb4884f7664e776cd17ef8c08ff4a5bc3f1c38ace89875'
UPDATER_SHA256='764e8fe6ceb5902f3c4ebce6c0084ca23efbb455f029b2d3a68241e192df5ec9'
MAX_ZIP=64*1024*1024


def digest(data):return hashlib.sha256(data).hexdigest()


def official_startup(path):
    data=Path(path).read_bytes()
    if digest(data)!=OFFICIAL_SHA256:raise ValueError('Expected pinned official Mini 1.1.4.19 ZIP')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name,expected in [('bin/bilbo',BILBO_SHA256),('bin/run.sh',RUN_SHA256),('bin/bilbo_upgrade',UPDATER_SHA256)]:
            if digest(z.read(name))!=expected:raise ValueError('Official member mismatch: '+name)
        return z.read('bin/run.sh')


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
    """Entries are (fixed source basename, fixed absolute target directory, bytes)."""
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
    return dict(filename=path.name,size=len(data),md5=hashlib.md5(data).hexdigest(),sha256=digest(data),files=info)


def build(archive,binaries,output,directions='0,0',mount_mode='altaz',usb_telnet=False,focuser_motion=False):
    output=Path(output);binaries=Path(binaries)
    if output.exists():raise ValueError('Output directory must not exist')
    original=official_startup(archive)
    with zipfile.ZipFile(archive) as z:ledger=z.read('config/factory/firmware_version.json')
    values=json.loads(ledger)
    if values!={'buildVersion':19,'majorVersion':1,'minorVersion':1,'patchVersion':4}:
        raise ValueError('Unexpected official version ledger')
    runtime=arm_binary(binaries/'bilbo')
    web=arm_binary(binaries/'dwarf-wifi-setup');probe=arm_binary(binaries/'dwarf-mini-motor-probe')
    # Include template identity so rebuilt tooling never collides with old bundles.
    identity=hashlib.sha256(runtime+web+probe)
    for f in sorted((ROOT/'tools/deployment').iterdir()):
        if f.is_file():identity.update(f.name.encode()+f.read_bytes())
    identity.update(Path(__file__).read_bytes());identity.update((ROOT/'tools/mini_mode.py').read_bytes())
    identity.update((directions+mount_mode+str(usb_telnet)+str(focuser_motion)).encode());version=identity.hexdigest()[:12]
    directory='/userdata/openmini/modes-'+version
    candidate='/userdata/fw-recovery-alpaca11419/candidate-'+version+'/bilbo'
    output.mkdir(parents=True)
    source=output/'original-run.sh';source.write_bytes(original)
    bundle=output/'mode-bundle'
    manifest=mini_mode.render(source,candidate,hashlib.md5(runtime).hexdigest(),bundle,directory,binaries,
                             directions,'unrestricted',None,mount_mode,BASELINE,False,focuser_motion)
    normalized=json.dumps(values,sort_keys=True,separators=(',',':'))
    normalized_archive=json.dumps(values,separators=(',',':'))
    transport=dict(values,buildVersion=20)
    normalized_transport=json.dumps(transport,sort_keys=True,separators=(',',':'))
    # Run only at the next boot, after the vendor's post-install ledger write.
    # Accept exactly the pinned baseline or this kit's one transport version.
    ledger_restore=('''#!/bin/sh
set -eu
[ "$(id -u)" = 0 ]
md5() { busybox md5sum "$1" | busybox awk '{print $1}'; }
file=/userdata/config/factory/firmware_version.json
source='''+directory+'''/stock-version.json
[ ! -L "$file" ] && [ ! -L "$source" ]
[ "$(md5 /userdata/bin/bilbo)" = '''+mini_mode.STOCK_MD5[BASELINE]+''' ]
[ "$(md5 "$source")" = '''+hashlib.md5(ledger).hexdigest()+''' ]
archive='''+directory+'''/stock-firmware.zip
[ "$(md5 "$archive")" = 5bacf8c6c26fe6b908fede16eecfc30e ]
current=$(busybox tr -d ' \\t\\r\\n' <"$file")
case "$current" in
 'NORMAL_BASELINE'|'NORMAL_ARCHIVE'|'NORMAL_TRANSPORT') ;;
 *) echo 'Unknown factory ledger; refusing version restoration' >&2;exit 1;;
esac
# Vendor upload cleanup deletes the previous full ZIP. Restore that exact ZIP
# as well, so a subsequent official delta has its correct baseline input.
cache=/userdata/firmware/dwarf_mini_upgrade_firmware_v1.1.4.19.zip
if [ ! -f "$cache" ] || [ "$(md5 "$cache")" != 5bacf8c6c26fe6b908fede16eecfc30e ];then
 cp "$archive" "$cache.alpaca-new"
 [ "$(md5 "$cache.alpaca-new")" = 5bacf8c6c26fe6b908fede16eecfc30e ]
 sync
 mv "$cache.alpaca-new" "$cache"
fi
cp "$source" "$file.alpaca-new"
chmod 644 "$file.alpaca-new"
[ "$(md5 "$file.alpaca-new")" = '''+hashlib.md5(ledger).hexdigest()+''' ]
sync
mv "$file.alpaca-new" "$file"
sync
''').replace('NORMAL_BASELINE',normalized).replace('NORMAL_ARCHIVE',normalized_archive).replace('NORMAL_TRANSPORT',normalized_transport).encode()
    # Guard the additive startup against missing files and later vendor updates.
    required=['mode-control.sh','mode-health.sh','network.sh','stock-network.sh','dwarf-wifi-setup','dwarf-mini-motor-probe','boot-stop','run.sh.original']
    checks=['[ "$(md5 /userdata/bin/bilbo)" = '+mini_mode.STOCK_MD5[BASELINE]+' ]',
            '[ "$(md5 '+candidate+')" = '+hashlib.md5(runtime).hexdigest()+' ]']
    checks += ['[ "$(md5 '+directory+'/'+n+')" = '+hashlib.md5((bundle/n).read_bytes()).hexdigest()+' ]' for n in required]
    launcher=('#!/bin/sh\n. /etc/profile.d/RkEnv.sh\nmd5() { busybox md5sum "$1" 2>/dev/null | busybox awk \'{print $1}\'; }\n'
              +'if [ "$(md5 '+directory+'/restore-ledger.sh)" != '+hashlib.md5(ledger_restore).hexdigest()+' ] || ! sh '+directory+'/restore-ledger.sh;then\n'
              +' echo "Version restoration needs inspection; starting official Bilbo" >&2\n exec /userdata/bin/bilbo\nfi\n'
              +'if '+ ' &&\n   '.join(checks)+';then\n exec sh '+directory+'/mode-control.sh run\nfi\n'
              +'echo "Alpaca add-on incomplete or stock changed; starting official Bilbo" >&2\nexec /userdata/bin/bilbo\n').encode()
    new_run=original.replace(mini_mode.OLD,('sh '+directory+'/boot-launch.sh > /dev/null 2>&1 &\n').encode())
    previous=manifest['selected_run_md5'];selected=hashlib.md5(new_run).hexdigest()
    payload={n:(bundle/n).read_bytes() for n in manifest['files']}
    for n in payload:
        if n not in ('dwarf-wifi-setup','dwarf-mini-motor-probe'):
            payload[n]=payload[n].replace(previous.encode(),selected.encode())
    payload['run.sh']=new_run;payload['boot-launch.sh']=launcher
    payload['stock-version.json']=ledger;payload['restore-ledger.sh']=ledger_restore
    payload['stock-firmware.zip']=Path(archive).read_bytes()
    remove_boot=('''#!/bin/sh
set -eu
. /etc/profile.d/RkEnv.sh
directory='''+directory+'''
original="$directory/run.sh.original"
[ "$(busybox md5sum "$original" | busybox awk '{print $1}')" = '''+hashlib.md5(original).hexdigest()+''' ]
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
    # Helpers first, shutdown hook next, startup selector last. Canonical Bilbo
    # and the updater are never installation targets.
    # The vendor creates one target directory at a time, not missing parents.
    # Seed both roots before any nested destination is processed.
    entries=[('bin','openmini-root.marker','/userdata/openmini',b'DWARF Mini Alpaca\n',False),
             ('bin','recovery-root.marker','/userdata/fw-recovery-alpaca11419',b'DWARF Mini Alpaca\n',False),
             ('config','bilbo',str(PurePosixPath(candidate).parent),runtime,True)]
    for n,data in payload.items():
        if n not in ('run.sh','activate.sh'):entries.append(('bin',n,directory,data,n not in ('stock-version.json','stock-firmware.zip')))
    hook=('#!/bin/sh\nexec sh '+directory+'/boot-stop "$@"\n').encode()
    restore=('#!/bin/sh\nexec sh '+directory+'/restore.sh "$@"\n').encode()
    entries += [('bin','S18openmini-stop','/etc/init.d',hook,True),
                ('bin','alpaca-restore-stock.sh','/userdata',restore,True),
                ('bin','run.sh','/userdata',new_run,True)]
    if usb_telnet:
        entries.insert(-1,('bin','S20openmini-usb-telnet','/etc/init.d',
                          (ROOT/'tools/deployment/mini-usb-telnet.sh').read_bytes(),True))
    install=write_package(output/'mini-alpaca-install.zip',entries)
    rollback_entries=[
        ('bin','stock-firmware.zip',directory,Path(archive).read_bytes(),False),
        ('bin','stock-version.json',directory,ledger,False),
        ('bin','restore-ledger.sh',directory,ledger_restore,True),
        ('bin','run.sh.original',directory,original,True),
        ('bin','remove-on-boot.sh',directory,remove_boot,True),
        ('bin','S18openmini-stop','/etc/init.d',b'#!/bin/sh\nexit 0\n',True),
        ('bin','run.sh','/userdata',('#!/bin/sh\nexec sh '+directory+'/remove-on-boot.sh\n').encode(),True)]
    rollback=write_package(output/'mini-alpaca-remove.zip',rollback_entries)
    report=dict(schema_version=2,baseline=BASELINE,transport_version=TRANSPORT_VERSION,device_id=4,device_directory=directory,candidate=candidate,
                official_sha256=OFFICIAL_SHA256,default_mode='stock',focuser_motion=focuser_motion,
                hardware_installation_verified=False,packages={'install':install,'remove':rollback},
                transport_note='Next boot restores the pinned 1.1.4.19 ledger after the vendor writes transport version 1.1.4.20. Both install and removal use the same 19 -> 20 transport transition.')
    report['usb_telnet']=usb_telnet
    if usb_telnet:
        report['packages']['remove-with-support']=write_package(output/'mini-alpaca-remove-with-support.zip',
            rollback_entries+[('bin','S20openmini-usb-telnet','/etc/init.d',b'#!/bin/sh\nexit 0\n',True)])
    (output/'package.json').write_text(json.dumps(report,indent=2)+'\n',newline='\n')
    # Project source is separate from the nested, unmodified vendor firmware.
    with tarfile.open(output/'source.tar.gz','w:gz') as tar:
        for n in ('src','include','tools','web','docs','Makefile','README.md','LICENSE','NOTICE','.gitattributes','.gitignore'):
            def clean(info):
                return None if '__pycache__' in PurePosixPath(info.name).parts else info
            tar.add(ROOT/n,arcname='dwarfminialpaca/'+n,filter=clean)
    shutil.copy2(ROOT/'LICENSE',output/'LICENSE')
    (output/'VENDOR_FIRMWARE.txt').write_text('The nested stock-firmware.zip is the unmodified DWARFLAB Mini 1.1.4.19 firmware.\nIt retains the manufacturer and third-party licenses; it is not licensed by this project.\nSource URL: https://global.dwarflabapp.com/dwarf-prod/system/fireware/version/4/dwarf_mini_upgrade_firmware_v1.1.4.19.zip\nSHA256: '+OFFICIAL_SHA256+'\n',newline='\n')
    shutil.copy2(ROOT/'docs/STOCK_INSTALL.md',output/'INSTALL.md')
    for n in ('stock_update.py','mini_mode.py'):shutil.copy2(ROOT/'tools'/n,output/n)
    # Rendering intermediates are private build inputs, not release contents.
    source.unlink()
    for n in bundle.iterdir():n.unlink()
    bundle.rmdir()
    (output/'SHA256SUMS').write_text(''.join(digest(p.read_bytes())+'  '+p.name+'\n' for p in sorted(output.iterdir()) if p.is_file()),newline='\n')
    return report


def version_tuple(text):
    if not re.fullmatch(r'\d+\.\d+\.\d+\.\d+',text):raise ValueError('Use a four-part numeric version')
    return tuple(map(int,text.split('.')))


def inspect_kit(kit,action):
    kit=Path(kit);report=json.loads((kit/'package.json').read_text())
    if report.get('baseline')!=BASELINE or report.get('device_id')!=4:raise ValueError('Wrong Mini baseline')
    row=report['packages'][action];path=kit/row['filename'];data=path.read_bytes()
    if len(data)>MAX_ZIP or len(data)!=row['size'] or digest(data)!=row['sha256'] or hashlib.md5(data).hexdigest()!=row['md5']:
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


def upload(kit,action,host,current,new,execute=False):
    host=str(ipaddress.IPv4Address(host));base='http://'+host+':8082'
    report,row,data=inspect_kit(kit,action)
    if report.get('schema_version')!=2 or report.get('transport_version')!=TRANSPORT_VERSION:
        raise ValueError('Rebuild a kit with first-boot version-ledger restoration')
    if current!=BASELINE or new!=TRANSPORT_VERSION:
        raise ValueError('This kit requires the exact 1.1.4.19 -> 1.1.4.20 transport transition; finish the previous boot first')
    if version_tuple(new)<=version_tuple(current):raise ValueError('newVersion must exceed the confirmed factory/update ledger')
    if action in ('remove','remove-with-support'):
        with urllib.request.urlopen('http://'+host+':11112/mode',timeout=8) as r:mode=json.load(r)
        if not mode.get('available') or mode.get('pending') or mode.get('actual')!='stock' or mode.get('state')!='ready':
            raise ValueError('Return to DWARFLAB mode and finish the handoff before removal')
    actual=device_version(base)
    if actual!=BASELINE:raise ValueError('Application version is not the pinned 1.1.4.19 baseline')
    metadata={'data':dict(deviceId=4,fileMd5=row['md5'],fileName=row['filename'],fileSize=len(data),
                         fullFileMd5=row['md5'],newVersion=new,oldVersion=current,updateFileType=0,updateType=0)}
    result=dict(host=host,application_version=actual,package=row['filename'],bytes=len(data),firmwareInfo=metadata,
                uploaded=False,note='Displayed application version does not independently confirm the factory update ledger.')
    if not execute:return result
    boundary='Alpaca'+uuid.uuid4().hex
    body=(f'--{boundary}\r\nContent-Disposition: form-data; name="firmwareFileName"; filename="{row["filename"]}"\r\nContent-Type: application/zip\r\n\r\n'.encode()
          +data+f'\r\n--{boundary}\r\nContent-Disposition: form-data; name="firmwareInfo"\r\n\r\n'.encode()
          +json.dumps(metadata).encode()+f'\r\n--{boundary}--\r\n'.encode())
    request=urllib.request.Request(base+'/uploadFirmwareDiff',data=body,headers={'Content-Type':'multipart/form-data; boundary='+boundary})
    # No automatic retries: a lost response does not prove installation failed.
    with urllib.request.urlopen(request,timeout=120) as r:response=json.load(r)
    result['response']=response;result['uploaded']=response.get('code')==0
    if not result['uploaded']:raise RuntimeError('Vendor updater rejected package: '+json.dumps(response))
    result['installation_verified']=False
    return result


def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    b=sub.add_parser('build');b.add_argument('--official-archive',type=Path,required=True)
    b.add_argument('--binary-directory',type=Path,required=True);b.add_argument('--output',type=Path,required=True)
    b.add_argument('--directions',default='0,0');b.add_argument('--mount-mode',choices=['altaz','eq-north','eq-south'],default='altaz')
    b.add_argument('--usb-telnet',action='store_true',help='Opt-in USB-only root Telnet support on 10.10.10.1:4444')
    b.add_argument('--focuser-motion',action='store_true',help='Healthy Mini only: enable native absolute focusing')
    u=sub.add_parser('upload');u.add_argument('--kit',type=Path,required=True);u.add_argument('--host',required=True)
    u.add_argument('--action',choices=['install','remove','remove-with-support'],default='install');u.add_argument('--current-version',required=True)
    u.add_argument('--new-version',required=True);u.add_argument('--execute',action='store_true')
    a=p.parse_args()
    try:
        if a.command=='build':r=build(a.official_archive,a.binary_directory,a.output,a.directions,a.mount_mode,a.usb_telnet,a.focuser_motion)
        else:r=upload(a.kit,a.action,a.host,a.current_version,a.new_version,a.execute)
        print(json.dumps(r,indent=2));return 0
    except (OSError,ValueError,RuntimeError,KeyError,zipfile.BadZipFile) as e:p.exit(1,str(e)+'\n')


if __name__=='__main__':raise SystemExit(main())
