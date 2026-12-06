#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render a versioned stock/Alpaca controller bundle; never changes a device."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import math
import ipaddress
import io
import subprocess
import tarfile

import firmware_baselines

ROOT=Path(__file__).resolve().parents[1]
OLD = firmware_baselines.LAUNCH_LINE
STOCK_MD5=firmware_baselines.stock_md5()
# Bundle files that the boot entry and the management service verify by MD5.
REQUIRED=('mode-control.sh','mode-health.sh','network.sh','stock-network.sh','dwarf-wifi-setup',
          'dwarf-mini-motor-probe','boot-stop','run.sh.original')
# The shell templates carry the 1.1.4.4 Bilbo digest; rendering substitutes the baseline's.
TEMPLATE_MD5='558770715b26a9112d73d8eff2154242'


def arm_elf(data,name):
    # Live bundles require ARM ELF, not an accidentally selected host build.
    if len(data)<20 or data[:6]!=b'\x7fELF\x01\x01' or data[18:20]!=b'\x28\x00':
        raise ValueError('Expected little-endian ARM ELF for '+name)
    return data


def alpaca_allowed(baseline,allow_unverified=False):
    """Alpaca switching: verified firmware, or unverified only for explicit hardware validation."""
    level=firmware_baselines.get(baseline)['level']
    return level in ('verified','maintenance') or (level=='unverified' and allow_unverified)


def render_manager(device_directory,baseline,candidate,candidate_md5,selected_run_md5,required,alpaca_enabled,release):
    """Independent management service; required maps bundle file names to MD5."""
    entry=firmware_baselines.get(baseline)
    if not re.fullmatch(r'[A-Za-z0-9._+-]{1,40}',release):raise ValueError('Release must be a short plain identifier')
    if not re.fullmatch(r'[0-9a-f]{32}',selected_run_md5):raise ValueError('Expected selected startup MD5')
    for name,md5 in required.items():
        if not re.fullmatch(r'[A-Za-z0-9_.-]+',name) or not re.fullmatch(r'[0-9a-f]{32}',md5):raise ValueError('Invalid required-file table')
    text=(ROOT/'tools/deployment/mini-manager.sh').read_text()
    values={'@MODE_DIRECTORY@':device_directory,'@KIT_BASELINE@':baseline,'@KIT_TRANSPORT@':entry.get('transport','none'),
            '@ALPACA_ENABLED@':'true' if alpaca_enabled else 'false','@RELEASE@':release,
            '@CANDIDATE@':candidate,'@CANDIDATE_MD5@':candidate_md5,'@RUN_MD5@':selected_run_md5,
            '@BASELINE_TABLE@':firmware_baselines.shell_table(),
            '@REQUIRED_FILES@':'\n'.join(n+' '+m for n,m in sorted(required.items()))}
    for key,value in values.items():text=text.replace(key,value)
    if re.search(r'@[A-Z_]+@',text):raise ValueError('Unresolved manager template')
    return text.encode()


def render(run_sh,candidate,candidate_md5,output,device_directory,binary_directory,
           directions=None,travel=None,time_server=None,mount_mode='altaz',baseline='1.1.4.4',focuser_readonly=True,focuser_motion=False,
           allow_unverified=False,release='dev'):
    if focuser_motion:focuser_readonly=False
    if baseline not in firmware_baselines.stock_md5():raise ValueError('Unsupported stock baseline')
    if not re.fullmatch(r'/userdata/openmini/modes-[a-f0-9]{7,40}',device_directory):
        raise ValueError('Use a versioned /userdata/openmini/modes-<commit> directory')
    output=Path(output)
    if output.exists():raise ValueError('Output must be a new directory')
    if not re.fullmatch(r'/userdata/fw-recovery-[A-Za-z0-9_-]+/[A-Za-z0-9_-]+/bilbo', candidate):
        raise ValueError('Candidate must be an immutable recovery-session Bilbo path')
    if not re.fullmatch(r'[0-9a-f]{32}', candidate_md5):
        raise ValueError('Expected candidate MD5')
    if directions is not None and not re.fullmatch(r'[01],[01]', directions):
        raise ValueError('Directions must be independently validated yaw,pitch bits')
    if mount_mode not in ('altaz','eq-north','eq-south'):
        raise ValueError('Mount mode must be altaz, eq-north or eq-south')
    if mount_mode!='altaz' and (directions is None or travel is None):
        raise ValueError('EQ mode requires directions and travel configuration')
    if travel is not None:
        if directions is None or (travel!='unrestricted' and not re.fullmatch(r'[0-9]+(?:\.[0-9]+)?,[0-9]+(?:\.[0-9]+)?', travel)):
            raise ValueError('Travel requires directions and explicit yaw,pitch degrees')
        if travel!='unrestricted':
            yaw,pitch=map(float,travel.split(','))
            if not math.isfinite(yaw) or not math.isfinite(pitch) or not 0<yaw<=180 or not 0<pitch<=90:
                raise ValueError('Travel must be positive, at most 180,90 degrees')
    if time_server is not None:
        if not isinstance(time_server,str) or not re.fullmatch(r'[0-9A-Fa-f:.]+',time_server):
            raise ValueError('Time server must be a numeric IPv4/IPv6 address')
        ipaddress.ip_address(time_server)
    original = Path(run_sh).read_bytes()
    if original.count(OLD) != 1:
        raise ValueError('Expected exactly one official application launch line')
    selected=original.replace(OLD,(device_directory+'/mode-control.sh run > /dev/null 2>&1 &\n').encode())
    values={
        '@CANDIDATE@':candidate,'@CANDIDATE_MD5@':candidate_md5,
        '@ORIGINAL_RUN_MD5@':hashlib.md5(original).hexdigest(),
        '@RUN_MD5@':hashlib.md5(selected).hexdigest(),
        '@MODE_DIRECTORY@':device_directory,
        '@DIRECTION_ARGUMENTS@':('set -- "$@" --mini-mount-directions '+directions) if directions else '# Manual motion remains gated.',
        '@TRAVEL_ARGUMENTS@':('set -- "$@" --mini-mount-unrestricted' if travel=='unrestricted' else 'set -- "$@" --mini-mount-travel '+travel) if travel else '# Coordinate slews remain gated.',
        '@TIME_ARGUMENTS@':('set -- "$@" --time-server '+time_server) if time_server else '# Client UTC provisioning remains available.',
        '@MOUNT_MODE_ARGUMENTS@':'set -- "$@" --mini-mount-mode "$mount_mode"' if directions and travel else '# AltAz geometry remains the default.',
        '@MOUNT_MODE@':mount_mode,
        '@MOUNT_MODE_AVAILABLE@':'true' if directions and travel else 'false',
        '@ALPACA_ENABLED@':'true' if alpaca_allowed(baseline,allow_unverified) else 'false',
        '@FOCUSER_ARGUMENTS@':'set -- "$@" --mini-focuser' if focuser_motion else ('set -- "$@" --mini-focuser-readonly' if focuser_readonly else '# No physical focuser provider configured.'),
    }
    files={'run.sh':selected,'run.sh.original':original}
    for name,source in {
        'mode-control.sh':'mini-mode-control.sh','mode-health.sh':'mini-mode-health.sh',
        'network.sh':'mini-network.sh','stock-network.sh':'mini-stock-network.sh',
        'restore.sh':'mini-mode-restore.sh','boot-stop':'mini-mode-stop',
        'activate.sh':'mini-mode-activate.sh',
        'reboot.sh':'mini-reboot.sh',
    }.items():
        text=(ROOT/'tools/deployment'/source).read_text()
        text=text.replace("persistent='/userdata/openmini'",f"persistent='{device_directory}'")
        text=text.replace("state='/userdata/openmini'",f"state='{device_directory}'")
        text=text.replace('/userdata/openmini/network.sh',device_directory+'/network.sh')
        text=text.replace('/userdata/openmini/dwarf-wifi-setup',device_directory+'/dwarf-wifi-setup')
        for key,value in values.items():text=text.replace(key,value)
        text=text.replace(TEMPLATE_MD5,firmware_baselines.stock_md5()[baseline])
        # Site configuration remains shared across versioned controller bundles.
        text=text.replace('"$persistent/site.settings"','"/userdata/openmini/site.settings"')
        if re.search(r'@[A-Z_]+@',text):raise ValueError('Unresolved controller template')
        files[name]=text.encode()
    for name in ['dwarf-wifi-setup','dwarf-mini-motor-probe']:
        files[name]=arm_elf((Path(binary_directory)/name).read_bytes(),name)
    files['manager.sh']=render_manager(device_directory,baseline,candidate,candidate_md5,values['@RUN_MD5@'],
        {n:hashlib.md5(files[n]).hexdigest() for n in REQUIRED},alpaca_allowed(baseline,allow_unverified),release)
    manifest=dict(candidate=candidate,candidate_md5=candidate_md5,directions=directions,travel=travel,time_server=time_server,mount_mode=mount_mode,baseline=baseline,focuser_readonly=focuser_readonly,focuser_motion=focuser_motion,
                  alpaca_enabled=alpaca_allowed(baseline,allow_unverified),release=release)
    manifest.update(schema_version=3,device_directory=device_directory,default_mode='stock',
                    original_run_md5=values['@ORIGINAL_RUN_MD5@'],selected_run_md5=values['@RUN_MD5@'],
                    files={name:hashlib.sha256(data).hexdigest() for name,data in files.items()})
    output.mkdir(parents=True)
    for name,data in files.items():(output/name).write_bytes(data)
    (output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n',newline='\n')
    return manifest

def main():
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(dest='action',required=True)
    render_parser=sub.add_parser('render',help='Build an offline bundle')
    render_parser.add_argument('--run-sh',required=True,type=Path);render_parser.add_argument('--candidate',required=True)
    render_parser.add_argument('--candidate-md5',required=True);render_parser.add_argument('--output',required=True,type=Path)
    render_parser.add_argument('--device-directory',required=True);render_parser.add_argument('--binary-directory',required=True,type=Path)
    render_parser.add_argument('--directions');render_parser.add_argument('--travel');render_parser.add_argument('--time-server')
    render_parser.add_argument('--mount-mode',choices=['altaz','eq-north','eq-south'],default='altaz')
    render_parser.add_argument('--baseline',choices=sorted(STOCK_MD5),default='1.1.4.4')
    render_parser.add_argument('--allow-unverified-firmware',action='store_true',help='Hardware validation only: allow Alpaca on unverified firmware')
    render_parser.add_argument('--release',default='dev')
    focus_group=render_parser.add_mutually_exclusive_group()
    focus_group.add_argument('--without-focuser',action='store_true')
    focus_group.add_argument('--focuser-motion',action='store_true',help='Healthy Mini only: enable native absolute focusing')
    for action,description in [('stage','Upload assets without changing startup or applications'),
                               ('verify-staged','Read back and finish a previously uploaded bundle'),
                               ('activate','Select verified stock-default startup and recovery hooks')]:
        stage_parser=sub.add_parser(action,help=description)
        stage_parser.add_argument('--bundle',required=True,type=Path)
        stage_parser.add_argument('--config',type=Path,default=ROOT/'.local/device.json')
        stage_parser.add_argument('--execute',action='store_true')
    candidate_parser=sub.add_parser('stage-candidate',help='Upload a new immutable ARM runtime, without running it')
    candidate_parser.add_argument('--binary',required=True,type=Path);candidate_parser.add_argument('--device-path',required=True)
    candidate_parser.add_argument('--config',type=Path,default=ROOT/'.local/device.json')
    candidate_parser.add_argument('--baseline',choices=sorted(STOCK_MD5),default='1.1.4.4')
    candidate_parser.add_argument('--execute',action='store_true')
    a=p.parse_args()
    if a.action=='render':
        print(json.dumps(render(a.run_sh,a.candidate,a.candidate_md5,a.output,a.device_directory,a.binary_directory,a.directions,a.travel,a.time_server,a.mount_mode,a.baseline,not a.without_focuser,a.focuser_motion,a.allow_unverified_firmware,a.release),indent=2))
    else:
        if not a.execute:p.error('Staging writes device files; add --execute intentionally')
        if a.action=='stage-candidate':report=stage_candidate(a.binary,a.device_path,a.config,a.baseline)
        elif a.action=='activate':report=activate(a.bundle,a.config)
        else:report=stage(a.bundle,a.config,verify_only=a.action=='verify-staged')
        print(json.dumps(report,indent=2))

def verified_bundle(bundle):
    bundle=Path(bundle);manifest=json.loads((bundle/'manifest.json').read_text())
    if manifest.get('schema_version') not in [1,2,3] or manifest.get('default_mode')!='stock':raise ValueError('Unsupported mode bundle')
    if not re.fullmatch(r'/userdata/openmini/modes-[a-f0-9]{7,40}',manifest.get('device_directory','')):raise ValueError('Invalid device directory')
    if not re.fullmatch(r'/userdata/fw-recovery-[A-Za-z0-9_-]+/[A-Za-z0-9_-]+/bilbo',manifest.get('candidate','')):raise ValueError('Invalid candidate path')
    for key in ['candidate_md5','original_run_md5','selected_run_md5']:
        if not re.fullmatch(r'[a-f0-9]{32}',manifest.get(key,'')):raise ValueError('Invalid pinned digest')
    names={'run.sh','run.sh.original','mode-control.sh','mode-health.sh','network.sh','stock-network.sh','restore.sh','boot-stop','reboot.sh','dwarf-wifi-setup','dwarf-mini-motor-probe'}
    if manifest['schema_version']>=2:names.add('activate.sh')
    if manifest['schema_version']>=3:names.add('manager.sh')
    if set(manifest.get('files',{}))!=names:raise ValueError('Unexpected bundle files')
    for name,expected in manifest['files'].items():
        path=bundle/name
        if path.is_symlink() or not re.fullmatch(r'[a-f0-9]{64}',expected) or hashlib.sha256(path.read_bytes()).hexdigest()!=expected:
            raise ValueError('Bundle verification failed: '+name)
    return manifest

def verify_readback(data,manifest):
    """Verify returned regular files without extracting an untrusted archive."""
    with tarfile.open(fileobj=io.BytesIO(data),mode='r:') as tar:
        members=tar.getmembers()
        if len(members)!=len(manifest['files']) or {m.name for m in members}!=set(manifest['files']):
            raise ValueError('Unexpected staged archive members')
        for member in members:
            if not member.isfile() or member.size>16*1024*1024:raise ValueError('Invalid staged file')
            stream=tar.extractfile(member)
            if hashlib.sha256(stream.read()).hexdigest()!=manifest['files'][member.name]:
                raise ValueError('Staged checksum mismatch: '+member.name)

def stage_candidate(binary,device_path,config_path,baseline='1.1.4.4'):
    if baseline not in STOCK_MD5:raise ValueError('Unsupported stock baseline')
    if not re.fullmatch(r'/userdata/fw-recovery-[A-Za-z0-9_-]+/[A-Za-z0-9_-]+/bilbo',device_path):raise ValueError('Invalid immutable candidate path')
    data=Path(binary).read_bytes()
    if len(data)<20 or data[:6]!=b'\x7fELF\x01\x01' or data[18:20]!=b'\x28\x00':raise ValueError('Expected little-endian ARM ELF candidate')
    spec=importlib.util.spec_from_file_location('candidate_device_transport',ROOT/'tools/mini_device.py')
    device=importlib.util.module_from_spec(spec);spec.loader.exec_module(device)
    config=device.configuration(Path(config_path));host=device.select_host(config)
    parent=device_path.rsplit('/',1)[0];base=parent.rsplit('/',1)[0]
    command=f'''set -eu
umask 077
[ "$(busybox md5sum /userdata/bin/bilbo | busybox awk '{{print $1}}')" = {STOCK_MD5[baseline]} ]
[ -d {base} ] && [ ! -L {base} ]
[ ! -e {parent} ]
mkdir {parent}
cat >{device_path}
printf uploaded
'''
    result=subprocess.run(device.ssh_arguments(config,host,command),input=data,capture_output=True,timeout=60)
    if result.returncode or result.stdout!=b'uploaded':raise RuntimeError('Candidate upload failed: '+result.stderr.decode(errors='replace'))
    result=subprocess.run(device.ssh_arguments(config,host,'cat '+device_path),capture_output=True,timeout=60)
    expected=hashlib.sha256(data).hexdigest()
    if result.returncode or hashlib.sha256(result.stdout).hexdigest()!=expected:raise RuntimeError('Candidate readback mismatch; candidate not activated')
    result=device.run(config,host,'chmod 700 '+device_path,timeout=20)
    if result.returncode:raise RuntimeError('Candidate permissions failed')
    return {'host':host,'candidate':device_path,'candidate_md5':hashlib.md5(data).hexdigest(),'sha256':expected,'application_changed':False}

def stage(bundle,config_path,verify_only=False):
    """Pinned SSH upload into a new directory; no application/startup mutation."""
    manifest=verified_bundle(bundle)
    spec=importlib.util.spec_from_file_location('mode_device_transport',ROOT/'tools/mini_device.py')
    device=importlib.util.module_from_spec(spec);spec.loader.exec_module(device)
    config=device.configuration(Path(config_path));host=device.select_host(config)
    archive=io.BytesIO()
    with tarfile.open(fileobj=archive,mode='w',format=tarfile.USTAR_FORMAT) as tar:
        for name in [*manifest['files'],'manifest.json']:
            data=(Path(bundle)/name).read_bytes();info=tarfile.TarInfo(name);info.size=len(data);info.mode=0o600
            tar.addfile(info,io.BytesIO(data))
    directory=manifest['device_directory']
    startup_test=f'[ "$(digest /userdata/run.sh)" = {manifest["original_run_md5"]} ]'
    if verify_only:startup_test=f'case "$(digest /userdata/run.sh)" in {manifest["original_run_md5"]}|{manifest["selected_run_md5"]}) ;;*) exit 1;;esac'
    baseline=manifest.get('baseline','1.1.4.4')
    if baseline not in STOCK_MD5:raise ValueError('Unsupported stock baseline')
    preflight=f'''set -eu
umask 077
digest() {{ busybox md5sum "$1" | busybox awk '{{print $1}}'; }}
[ ! -L /userdata/bin/bilbo ] && [ "$(digest /userdata/bin/bilbo)" = {STOCK_MD5[baseline]} ]
[ ! -L {manifest['candidate']} ] && [ "$(digest {manifest['candidate']})" = {manifest['candidate_md5']} ]
[ ! -L /userdata/run.sh ]
{startup_test}
'''
    command=preflight+f'''
[ ! -e {directory} ]
mkdir {directory}
busybox tar xf - -C {directory}
printf uploaded
'''
    if not verify_only:
        result=subprocess.run(device.ssh_arguments(config,host,command),input=archive.getvalue(),capture_output=True,timeout=60)
        if result.returncode or result.stdout!=b'uploaded':
            raise RuntimeError('Bundle upload failed; inspect the versioned directory before retrying: '+result.stderr.decode(errors='replace'))
    # This stock image has MD5 but no SHA-256 utility. Readback keeps SHA-256
    # verification independent of device tool availability and changes no files.
    command=preflight+f'[ -d {directory} ] && [ ! -L {directory} ]\nbusybox tar cf - -C {directory} '+ ' '.join(manifest['files'])
    result=subprocess.run(device.ssh_arguments(config,host,command),capture_output=True,timeout=60)
    if result.returncode:raise RuntimeError('Staged readback failed: '+result.stderr.decode(errors='replace'))
    verify_readback(result.stdout,manifest)
    command=preflight+f'chmod 700 {directory}/*.sh {directory}/boot-stop {directory}/dwarf-wifi-setup {directory}/dwarf-mini-motor-probe\nprintf staged\n'
    result=device.run(config,host,command,timeout=20)
    if result.returncode or result.stdout!='staged':raise RuntimeError('Verified bundle could not be finalized: '+result.stderr)
    return {'host':host,'device_directory':directory,'staged':True,'startup_changed':False,'application_changed':False}

def activate(bundle,config_path):
    manifest=verified_bundle(bundle)
    if manifest['schema_version']<2:raise ValueError('Activation requires a current bundle')
    spec=importlib.util.spec_from_file_location('activate_device_transport',ROOT/'tools/mini_device.py')
    device=importlib.util.module_from_spec(spec);spec.loader.exec_module(device)
    config=device.configuration(Path(config_path));host='10.10.10.1'
    if host not in config['hosts']:raise ValueError('Boot activation requires configured USB recovery')
    probe=device.run(config,host,'printf usb-recovery',timeout=8)
    if probe.returncode or probe.stdout!='usb-recovery':raise RuntimeError('USB recovery is not responding')
    # All remote assets are read back before invoking any persistent installer.
    stage(bundle,config_path,verify_only=True)
    result=device.run(config,host,'sh '+manifest['device_directory']+'/activate.sh --execute',timeout=40)
    if result.returncode:raise RuntimeError('Boot activation failed: '+result.stdout+result.stderr)
    return {'host':host,'device_directory':manifest['device_directory'],'default_mode':'stock','startup_selected':True,'output':result.stdout.strip()}

if __name__=='__main__':main()
