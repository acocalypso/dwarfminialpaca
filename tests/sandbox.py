# SPDX-License-Identifier: GPL-3.0-or-later
"""Linux sandbox that runs generated device scripts at their real absolute paths.

Each scenario runs in fresh user, mount, PID and network namespaces with a
chroot whose /userdata, /etc and /tmp are private test directories, while /usr
and /dev are bind-mounted from the host. Pinned MD5 values therefore apply to
the real installed bytes. When the scenario ends, the PID namespace ends and
every process it started is killed. No root privileges are needed.
"""
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import zipfile

SETUP = r'''
set -e
R=$1
mount --rbind /usr "$R/usr"
mount --rbind /dev "$R/dev"
mount -t proc proc "$R/proc"
if command -v ip >/dev/null 2>&1; then ip link set lo up; fi
set +e
chroot "$R" /usr/bin/env -i PATH=/opt/shim:/usr/bin:/bin HOME=/ LANG=C /bin/sh /scenario.sh
'''

SHIMS = {
    # BusyBox applets map onto the host tools of the same name.
    'busybox': '#!/bin/sh\nexec "$@"\n',
    'timeout': '#!/bin/sh\nif [ "${1:-}" = -t ];then t=$2;shift 2;set -- "$t" "$@";fi\nexec /usr/bin/timeout "$@"\n',
    'ifconfig': '#!/bin/sh\necho "wlan1     Link encap:Ethernet"\necho "          inet addr:192.168.88.1  Bcast:192.168.88.255  Mask:255.255.255.0"\n',
    'iw': '#!/bin/sh\necho "Interface wlan1"\necho "	type AP"\n',
    'wpa_cli': '#!/bin/sh\nexit 1\n',
}

PRELUDE = r'''
export PATH=/opt/shim:/usr/bin:/bin
dump() {
    for f in /tmp/*.log /tmp/openmini-control/* /tmp/openmini-manager/*; do
        [ -f "$f" ] && { echo "--- $f"; tail -n 40 "$f"; }
    done >&2
}
trap dump EXIT
owners() {
    s=0;a=0
    for e in /proc/[0-9]*/exe; do
        x=$(readlink "$e" 2>/dev/null) || continue
        case "$x" in /userdata/bin/bilbo*) s=$((s+1));; /userdata/fw-recovery-*/bilbo*) a=$((a+1));; esac
    done
    echo "${1:-owners}=$s:$a"
}
count_cmd() { n=0; for c in /proc/[0-9]*/cmdline; do tr '\000' ' ' <"$c" 2>/dev/null | grep -q -- "$1" && n=$((n+1)); done; echo "$n"; }
waitfor() { i=0; while [ "$i" -lt "${2:-300}" ]; do eval "$1" && return 0; i=$((i+1)); sleep 0.1; done; return 1; }
ctl() { cat "/tmp/openmini-control/$1" 2>/dev/null; }
diag() { sed -n "s/^$1=//p" /tmp/openmini-control/diagnostics 2>/dev/null; }
web() { python3 /opt/webclient.py "$@"; }
boot() { sh /etc/init.d/S20openmini-manager start >/dev/null 2>&1; sh /userdata/run.sh >/dev/null 2>&1; }
'''

HTTP = r'''
import http.client, re, sys, urllib.parse
method, path = sys.argv[1], sys.argv[2]
def request(m, p, body=None, headers=None):
    c = http.client.HTTPConnection('127.0.0.1', 11112, timeout=5)
    c.request(m, p, body=body, headers=headers or {})
    r = c.getresponse(); data = r.read().decode(errors='replace'); c.close()
    return r.status, data
if method == 'GET':
    status, data = request('GET', path)
else:
    status, page = request('GET', '/')
    token = re.search(r"value='([0-9a-f]{64})'", page).group(1)
    fields = dict(a.split('=', 1) for a in sys.argv[3:])
    fields['token'] = token
    status, data = request('POST', path, urllib.parse.urlencode(fields),
                           {'Content-Type': 'application/x-www-form-urlencoded', 'Origin': 'http://127.0.0.1:11112'})
print('status=%d' % status)
print(data)
'''


def available():
    """True when unprivileged namespaces, chroot and a compiler are usable."""
    if not sys.platform.startswith('linux') or not shutil.which('unshare') or not shutil.which('gcc'):
        return False
    try:
        r = subprocess.run(['unshare', '-r', '-m', '-p', '-f', '-n', '--mount-proc', 'sh', '-c', 'id -u'],
                           capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return r.returncode == 0 and r.stdout.strip() == '0'


class Sandbox:
    def __init__(self, base):
        self.root = Path(base) / 'root'
        r = self.root
        for d in ('usr', 'dev', 'proc', 'tmp', 'var', 'opt/shim', 'etc/init.d', 'etc/profile.d', 'userdata/bin',
                  'userdata/config/factory', 'userdata/firmware', 'userdata/openmini', 'userdata/lib',
                  'sys/class/gpio/gpio71', 'sys/class/gpio/gpio3', 'sys/class/net/wlan1'):
            (r / d).mkdir(parents=True, exist_ok=True)
        for link, target in (('bin', 'usr/bin'), ('sbin', 'usr/sbin'), ('lib', 'usr/lib'), ('lib64', 'usr/lib64')):
            if (Path('/') / target).exists():
                (r / link).symlink_to(target)
        (r / 'tmp').chmod(0o1777)
        # Host tools such as awk resolve through /etc/alternatives (links into /usr).
        alternatives = Path('/etc/alternatives')
        if alternatives.is_dir():
            (r / 'etc/alternatives').mkdir()
            for link in alternatives.iterdir():
                if link.is_symlink():
                    (r / 'etc/alternatives' / link.name).symlink_to(os.readlink(link))
        for name, text in SHIMS.items():
            self.write('/opt/shim/' + name, text.encode(), 0o755)
        self.write('/opt/webclient.py', HTTP.encode())
        self.write('/etc/profile.d/RkEnv.sh', b'export PATH=/opt/shim:/usr/bin:/bin\n')
        self.write('/sys/class/gpio/gpio71/value', b'1\n')
        self.write('/sys/class/gpio/gpio3/value', b'1\n')
        self.write('/sys/class/net/wlan1/operstate', b'up\n')
        self.write('/userdata/openmini/site.settings', b'test site\n', 0o600)

    def path(self, absolute):
        return self.root / absolute.lstrip('/')

    def write(self, absolute, data, mode=0o644):
        p = self.path(absolute)
        p.parent.mkdir(parents=True, exist_ok=True)
        if p.exists() or p.is_symlink():
            p.unlink()
        p.write_bytes(data)
        p.chmod(mode)

    def read(self, absolute):
        return self.path(absolute).read_bytes()

    def write_ledger(self, version):
        """Vendor writes the ledger with sorted keys, as read on a real Mini."""
        major, minor, patch, build = (int(x) for x in version.split('.'))
        text = '{\n    "buildVersion": %d,\n    "majorVersion": %d,\n    "minorVersion": %d,\n    "patchVersion": %d\n}' % (
            build, major, minor, patch)
        self.write('/userdata/config/factory/firmware_version.json', text.encode(), 0o600)

    def install_official(self, version, entry, bilbo, run_sh, updater, archive):
        self.write('/userdata/bin/bilbo', bilbo, 0o755)
        self.write('/userdata/bin/bilbo_upgrade', updater, 0o755)
        self.write('/userdata/run.sh', run_sh, 0o755)
        self.write('/userdata/firmware/' + entry['archive_name'], archive, 0o600)
        self.write_ledger(version)

    def apply_package(self, package, limit=None, groups=('bin', 'config')):
        """Vendor updater model: copy listed files; creates only the final target directory."""
        applied = 0
        with zipfile.ZipFile(package) as z:
            for group in groups:
                if group + '/update.json' not in z.namelist():
                    continue
                for row in json.loads(z.read(group + '/update.json'))['fileInfo']:
                    if limit is not None and applied >= limit:
                        return applied
                    target = self.path(row['target_path'])
                    if not target.is_dir():
                        if not target.parent.is_dir():
                            raise RuntimeError('vendor extractor cannot create ' + row['target_path'])
                        target.mkdir()
                    self.write(row['target_path'] + '/' + row['name'], z.read(group + '/' + row['name']),
                               0o755 if row['need_execute'] else 0o644)
                    applied += 1
        return applied

    def run(self, script, timeout=150):
        # Each run is a power cycle: /tmp is tmpfs on the Mini.
        tmp = self.path('/tmp')
        shutil.rmtree(tmp)
        tmp.mkdir()
        tmp.chmod(0o1777)
        self.write('/scenario.sh', (PRELUDE + script).encode(), 0o755)
        r = subprocess.run(['unshare', '-r', '-m', '-p', '-f', '-n', '--mount-proc', 'sh', '-c', SETUP, 'setup', str(self.root)],
                           capture_output=True, text=True, timeout=timeout)
        values = {}
        for line in r.stdout.splitlines():
            if '=' in line and not line.startswith(' '):
                key, value = line.split('=', 1)
                values.setdefault(key.strip(), value.strip())
        values['_stdout'] = r.stdout
        values['_stderr'] = r.stderr
        return values

    def cleanup(self):
        # Directories created inside the namespace are owned by the caller.
        for p in sorted(self.root.rglob('*'), key=lambda x: len(x.parts), reverse=True):
            try:
                if p.is_symlink() or p.is_file():
                    p.unlink()
                elif p.is_dir():
                    os.chmod(p, stat.S_IRWXU)
                    p.rmdir()
            except OSError:
                pass
