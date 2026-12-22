# SPDX-License-Identifier: GPL-3.0-or-later
"""Generated device scripts executed in a namespace sandbox (Linux only).

Covers boot after installation, ledger and cache restoration, the independent
management service, unsupported/changed firmware, overwritten startup,
missing or corrupted add-on files, interrupted installation, removal, duplicate
controller prevention, exclusive hardware ownership and the stock/Alpaca
lifecycle. Host stand-ins replace the ARM executables; everything else is the
generated kit content at its real device paths.
"""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest

import support
import sandbox
import mini_mode
import stock_update
import test_kit

VERSION = '9.8.7.6'
NETWORK_STUB = b'''#!/bin/sh
f=/tmp/net-stub.pid
case "${1:-}" in
run-managed) echo $$ >"$f"; trap 'rm -f "$f"; exit 0' TERM; while :; do sleep 0.2; done;;
check) [ -f "$f" ] && kill -0 "$(cat "$f")" 2>/dev/null;;
stop) [ -f "$f" ] || exit 0; kill "$(cat "$f")"; i=0; while [ -f "$f" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i+1)); done; [ ! -f "$f" ];;
*) exit 0;;
esac
'''


def md5(data):
    return hashlib.md5(data).hexdigest()


@unittest.skipUnless(sandbox.available(), 'needs Linux with unprivileged namespaces, unshare and gcc')
class DeviceSandboxTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        base = Path(cls.temp.name)
        fake = base / 'fake_app'
        subprocess.run(['gcc', '-O1', '-o', str(fake), str(support.ROOT / 'tests/fixtures/fake_app.c')], check=True)
        web_dir = base / 'web'
        subprocess.run(['make', '-s', 'BUILD_DIR=' + str(web_dir), str(web_dir / 'dwarf-wifi-setup')], cwd=support.ROOT, check=True)
        app = fake.read_bytes()
        cls.stock = app + b'\0OFFICIAL-STOCK'
        cls.candidate = app + b'\0ALPACA-CANDIDATE'
        binaries = base / 'binaries'
        binaries.mkdir()
        (binaries / 'bilbo').write_bytes(cls.candidate)
        (binaries / 'dwarf-wifi-setup').write_bytes((web_dir / 'dwarf-wifi-setup').read_bytes())
        (binaries / 'dwarf-mini-motor-probe').write_bytes(b'#!/bin/sh\nexit 0\n')
        cls.updater = b'#!/bin/sh\nexit 0\n'
        cls.saved = (stock_update.arm_binary, mini_mode.arm_elf)
        stock_update.arm_binary = lambda path: Path(path).read_bytes()
        mini_mode.arm_elf = lambda data, name: data
        cls.baseline = support.synthetic_baseline(base, VERSION, 'unverified', cls.stock, updater=cls.updater)
        _, cls.archive, cls.entry = cls.baseline.__enter__()
        cls.kits = {}
        for name, options in (('default', {}), ('validation', {'allow_unverified': True})):
            report = stock_update.build(cls.archive, binaries, base / name, release='sandbox', **options)
            cls.kits[name] = (report, base / name)

    @classmethod
    def tearDownClass(cls):
        cls.baseline.__exit__(None, None, None)
        stock_update.arm_binary, mini_mode.arm_elf = cls.saved
        cls.temp.cleanup()

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.box = sandbox.Sandbox(self.dir.name)
        self.box.install_official(VERSION, self.entry, self.stock, support.OFFICIAL_RUN, self.updater, self.archive.read_bytes())

    def tearDown(self):
        self.box.cleanup()
        self.dir.cleanup()

    def install(self, kit='default', package='mini-alpaca-install.zip', **options):
        report, path = self.kits[kit]
        self.box.apply_package(path / package, **options)
        # The vendor advances the ledger to the uploaded newVersion.
        self.box.write_ledger(self.entry['transport'])
        return report

    def run_box(self, script, **kw):
        result = self.box.run(script, **kw)
        self.last = result
        return result

    def assertKey(self, result, key, expected):
        self.assertEqual(result.get(key), expected, '%s: %s\nSTDOUT:\n%s\nSTDERR:\n%s' % (
            key, result.get(key), result['_stdout'][-3000:], result['_stderr'][-3000:]))

    # ---- boot after installation --------------------------------------------------

    def test_boot_after_install_restores_ledger_cache_and_starts_stock(self):
        report = self.install()
        self.box.path('/userdata/firmware/' + self.entry['archive_name']).unlink()
        r = self.run_box('''
boot
waitfor '[ "$(ctl mode.state)" = ready ]'
echo state=$(ctl mode.actual):$(ctl mode.state)
owners
waitfor '[ "$(diag controller)" = running ] && [ "$(diag owner)" = stock ]' 150
echo compat=$(diag compat); echo allowed=$(diag alpaca_allowed); echo hook=$(diag hook)
echo integrity=$(diag integrity); echo action=$(diag action); echo owner=$(diag owner); echo release=$(diag release)
echo ledger=$(md5sum </userdata/config/factory/firmware_version.json | cut -d' ' -f1)
echo cache=$(md5sum </userdata/firmware/%s | cut -d' ' -f1)
web GET /mode | grep -q '"alpaca_allowed":false' && echo mode_allowed=false
echo alpaca_post=$(web POST /mode mode=alpaca idle=true | sed -n 's/^status=//p')
web GET /diagnostics | grep -q '"compat":"unverified"' && echo diagnostics=ok
echo manager_before=$(cat /tmp/openmini-manager/owner)
sh /etc/init.d/S20openmini-manager start; echo manager_after=$(cat /tmp/openmini-manager/owner)
''' % self.entry['archive_name'])
        self.assertKey(r, 'state', 'stock:ready')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'compat', 'unverified')
        self.assertKey(r, 'allowed', 'no')
        self.assertKey(r, 'hook', 'installed')
        self.assertKey(r, 'integrity', 'ok')
        self.assertKey(r, 'action', 'none')
        self.assertKey(r, 'owner', 'stock')
        self.assertKey(r, 'release', 'sandbox')
        self.assertKey(r, 'ledger', self.entry['ledger_md5'])
        self.assertKey(r, 'cache', self.entry['archive_md5'])
        self.assertKey(r, 'mode_allowed', 'false')
        self.assertKey(r, 'alpaca_post', '409')
        self.assertKey(r, 'diagnostics', 'ok')
        self.assertEqual(r['manager_before'], r['manager_after'])
        self.assertEqual(md5(self.box.read('/userdata/run.sh')), report['startup_md5'])

    def test_later_official_ledger_is_never_reset(self):
        self.install()
        self.box.write_ledger('9.8.8.0')
        before = self.box.read('/userdata/config/factory/firmware_version.json')
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
sleep 1
owners
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
echo integrity=$(diag integrity); echo firmware=$(diag firmware)
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')
        self.assertIn('ledger', r.get('integrity', ''))
        self.assertKey(r, 'firmware', '9.8.8.0')
        self.assertEqual(self.box.read('/userdata/config/factory/firmware_version.json'), before)

    # ---- firmware changed underneath the add-on --------------------------------

    def test_official_update_to_unknown_firmware(self):
        self.install()
        self.run_box('boot\nwaitfor \'[ "$(ctl mode.state)" = ready ]\'\n')
        # A later official update: new Bilbo, new startup script, new ledger.
        self.box.write('/userdata/bin/bilbo', self.stock + b'NEW-VENDOR', 0o755)
        self.box.write('/userdata/run.sh', support.OFFICIAL_RUN.replace(b'mkdir -p /var/log', b'mkdir -p /var/log /var/tmp'), 0o755)
        self.box.write_ledger('9.8.8.0')
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
sleep 1
owners
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
echo compat=$(diag compat); echo allowed=$(diag alpaca_allowed); echo action=$(diag action); echo hook=$(diag hook)
echo detected=$(diag detected)
echo page=$(web GET / | sed -n 's/^status=//p')
echo alpaca_post=$(web POST /mode mode=alpaca idle=true | sed -n 's/^status=//p')
echo join_post=$(web POST /join ssid=test password=password123 | sed -n 's/^status=//p')
echo scan_post=$(web POST /scan | sed -n 's/^status=//p')
web GET /diagnostics | grep -q '"compat":"unsupported"' && echo diagnostics=ok
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')
        self.assertKey(r, 'compat', 'unsupported')
        self.assertKey(r, 'allowed', 'no')
        self.assertKey(r, 'action', 'await_release')
        self.assertKey(r, 'hook', 'unknown')
        self.assertKey(r, 'detected', 'unknown')
        self.assertKey(r, 'page', '200')
        self.assertKey(r, 'alpaca_post', '503')
        self.assertKey(r, 'join_post', '409')
        self.assertKey(r, 'scan_post', '409')
        self.assertKey(r, 'diagnostics', 'ok')

    def test_changed_bilbo_with_surviving_hook_falls_back_to_official(self):
        self.install()
        self.box.write('/userdata/bin/bilbo', self.stock + b'CHANGED', 0o755)
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
sleep 2
owners
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
echo compat=$(diag compat)
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')
        self.assertKey(r, 'compat', 'unsupported')

    def test_overwritten_startup_keeps_management_page(self):
        self.install()
        self.run_box('boot\nwaitfor \'[ "$(ctl mode.state)" = ready ]\'\n')
        # Same official version reinstalled: startup and ledger overwritten.
        self.box.write('/userdata/run.sh', support.OFFICIAL_RUN, 0o755)
        self.box.write_ledger(VERSION)
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
sleep 1
owners
echo hook=$(diag hook); echo action=$(diag action); echo compat=$(diag compat)
echo page=$(web GET / | sed -n 's/^status=//p')
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'hook', 'missing')
        self.assertKey(r, 'action', 'reinstall')
        self.assertKey(r, 'compat', 'unverified')
        self.assertKey(r, 'page', '200')

    # ---- missing, corrupted or partially installed add-on ------------------------

    def _broken_addon(self, damage):
        report = self.install()
        directory = report['device_directory']
        damage(self.box, directory)
        return self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
sleep 2
owners
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
echo compat=$(diag compat); echo integrity=$(diag integrity); echo action=$(diag action)
''')

    def test_missing_addon_file(self):
        r = self._broken_addon(lambda box, d: box.path(d + '/mode-health.sh').unlink())
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')
        self.assertKey(r, 'compat', 'integrity_failed')
        self.assertIn('bundle', r['integrity'])
        self.assertKey(r, 'action', 'reinstall')

    def test_corrupted_addon_file(self):
        def damage(box, d):
            path = box.path(d + '/dwarf-mini-motor-probe')
            path.write_bytes(path.read_bytes() + b'#')
        r = self._broken_addon(damage)
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')
        self.assertIn('bundle', r['integrity'])

    def test_interrupted_install_before_startup_switch(self):
        report, path = self.kits['default']
        files = [r for g, r in test_kit.manifest_rows(path) if g == 'bin']
        hook_index = [r['name'] for r in files].index('S20openmini-manager')
        self.box.apply_package(path / 'mini-alpaca-install.zip', limit=hook_index + 1, groups=('bin',))
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
sleep 1
owners
echo hook=$(diag hook); echo integrity=$(diag integrity)
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'hook', 'missing')
        self.assertIn('candidate', r['integrity'])
        self.assertEqual(self.box.read('/userdata/run.sh'), support.OFFICIAL_RUN)

    def test_interrupted_install_without_runtime(self):
        self.install(groups=('bin',))
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
sleep 2
owners
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'controller', 'no')

    # ---- removal -------------------------------------------------------------------

    def test_removal_restores_official_startup(self):
        self.install()
        self.run_box('boot\nwaitfor \'[ "$(ctl mode.state)" = ready ]\'\n')
        self.install(package='mini-alpaca-remove.zip')
        r = self.run_box('''
boot
waitfor '[ "$(owners x)" = "x=1:0" ]'
sleep 2
owners
[ -e /tmp/openmini-manager/owner ] && echo manager=yes || echo manager=no
[ -e /tmp/openmini-control/controller.pid ] && echo controller=yes || echo controller=no
''')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'manager', 'no')
        self.assertKey(r, 'controller', 'no')
        self.assertEqual(self.box.read('/userdata/run.sh'), support.OFFICIAL_RUN)
        self.assertEqual(md5(self.box.read('/userdata/config/factory/firmware_version.json')), self.entry['ledger_md5'])
        self.assertTrue(self.box.path('/userdata/openmini/site.settings').exists())

    # ---- controller: lifecycle, duplicates, exclusive ownership ---------------------

    def _controller_setup(self, kit):
        report = self.install(kit)
        d = report['device_directory']
        self.box.write(d + '/network.sh', NETWORK_STUB, 0o700)
        self.box.write(d + '/stock-network.sh', b'#!/bin/sh\nexit 0\n', 0o700)
        self.box.write_ledger(VERSION)
        return d, report

    def test_stock_alpaca_stock_lifecycle_and_duplicate_controller(self):
        d, report = self._controller_setup('validation')
        r = self.run_box('''
D=%s
sh $D/mode-control.sh run >/tmp/ctl.log 2>&1 &
waitfor '[ "$(ctl mode.state)" = ready ] && [ "$(ctl mode.actual)" = stock ]'
echo s1=$(ctl mode.actual):$(ctl mode.state); owners o1
sh $D/mode-control.sh run >/tmp/dup.log 2>&1; echo dup_rc=$?
grep -q 'already owned' /tmp/dup.log && echo dup_msg=yes
echo alpaca >/tmp/openmini-control/mode.request
waitfor '[ "$(ctl mode.actual)" = alpaca ] && [ "$(ctl mode.state)" = ready ]' 400
echo s2=$(ctl mode.actual):$(ctl mode.state):$(ctl mode.error); owners o2
echo stock >/tmp/openmini-control/mode.request
waitfor '[ "$(ctl mode.actual)" = stock ] && [ "$(ctl mode.state)" = ready ]' 400
echo s3=$(ctl mode.actual):$(ctl mode.state):$(ctl mode.error); owners o3
sh $D/mode-control.sh stop; echo stop_rc=$?
owners o4
read -r p b result </tmp/openmini-control/controller.stopped; echo stopped_result=$result
''' % d)
        self.assertKey(r, 's1', 'stock:ready')
        self.assertKey(r, 'o1', '1:0')
        self.assertKey(r, 'dup_rc', '1')
        self.assertKey(r, 'dup_msg', 'yes')
        self.assertKey(r, 's2', 'alpaca:ready:none')
        self.assertKey(r, 'o2', '0:1')
        self.assertKey(r, 's3', 'stock:ready:none')
        self.assertKey(r, 'o3', '1:0')
        self.assertKey(r, 'stop_rc', '0')
        self.assertKey(r, 'o4', '0:0')
        self.assertKey(r, 'stopped_result', '0')

    def test_alpaca_refused_on_unverified_firmware(self):
        d, report = self._controller_setup('default')
        r = self.run_box('''
D=%s
sh $D/mode-control.sh run >/tmp/ctl.log 2>&1 &
waitfor '[ "$(ctl mode.state)" = ready ]'
read -r before rest </tmp/openmini-control/application.pid
echo alpaca >/tmp/openmini-control/mode.request
waitfor '[ "$(ctl mode.error)" = identity_failed ]' 100
sleep 1
read -r after rest </tmp/openmini-control/application.pid
echo result=$(ctl mode.actual):$(ctl mode.error); owners
[ "$before" = "$after" ] && echo same_owner=yes
echo enabled=$(ctl alpaca.enabled)
''' % d)
        self.assertKey(r, 'result', 'stock:identity_failed')
        self.assertKey(r, 'owners', '1:0')
        self.assertKey(r, 'same_owner', 'yes')
        self.assertKey(r, 'enabled', 'false')

    def test_controller_refuses_unrecorded_alpaca_owner(self):
        d, report = self._controller_setup('validation')
        r = self.run_box('''
D=%s
%s --alpaca >/dev/null 2>&1 &
waitfor '[ "$(owners x)" = "x=0:1" ]'
sh $D/mode-control.sh run >/tmp/ctl.log 2>&1; echo rc=$?
sleep 1
owners
''' % (d, report['candidate']))
        self.assertKey(r, 'rc', '1')
        self.assertKey(r, 'owners', '0:1')

    def test_controller_adopts_existing_stock_without_second_owner(self):
        d, report = self._controller_setup('validation')
        r = self.run_box('''
D=%s
/userdata/bin/bilbo >/dev/null 2>&1 &
external=$!
waitfor '[ "$(owners x)" = "x=1:0" ]'
sh $D/mode-control.sh run >/tmp/ctl.log 2>&1 &
waitfor '[ "$(ctl mode.state)" = ready ]'
read -r adopted rest </tmp/openmini-control/application.pid
[ "$adopted" = "$external" ] && echo adopted=yes
owners
''' % d)
        self.assertKey(r, 'adopted', 'yes')
        self.assertKey(r, 'owners', '1:0')

    def test_shutdown_hooks_leave_no_owner(self):
        self.install()
        r = self.run_box('''
boot
waitfor '[ "$(ctl mode.state)" = ready ]'
sh /etc/init.d/S18openmini-stop stop; echo stop_rc=$?
owners
sh /etc/init.d/S20openmini-manager stop; echo manager_rc=$?
[ -e /tmp/openmini-manager ] && echo manager=yes || echo manager=no
''')
        self.assertKey(r, 'stop_rc', '0')
        self.assertKey(r, 'owners', '0:0')
        self.assertKey(r, 'manager_rc', '0')
        self.assertKey(r, 'manager', 'no')

    def test_manager_restart_without_rmdir(self):
        self.install()
        r = self.run_box('''
printf '#!/bin/sh\\nexit 127\\n' >/opt/shim/rmdir
chmod 755 /opt/shim/rmdir
manager=/etc/init.d/S20openmini-manager
mkdir /tmp/openmini-manager
touch /tmp/openmini-manager/.unexpected
sh "$manager" start; echo refused=$?
[ -f /tmp/openmini-manager/.unexpected ] && echo preserved=yes
rm /tmp/openmini-manager/.unexpected
sh "$manager" start
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
sh "$manager" stop; echo stopped=$?
[ ! -e /tmp/openmini-manager ] && echo released=yes
sh "$manager" start
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
echo restarted=$(diag controller)
''')
        self.assertKey(r, 'refused', '1')
        self.assertKey(r, 'preserved', 'yes')
        self.assertKey(r, 'stopped', '0')
        self.assertKey(r, 'released', 'yes')
        self.assertKey(r, 'restarted', 'stopped')

    def test_manager_never_starts_an_application(self):
        self.install()
        r = self.run_box('''
sh /etc/init.d/S20openmini-manager start
waitfor '[ -s /tmp/openmini-control/diagnostics ]'
sleep 6
owners
echo owner=$(diag owner); echo controller=$(diag controller); echo allowed=$(diag alpaca_allowed)
echo page=$(web GET / | sed -n 's/^status=//p')
''')
        self.assertKey(r, 'owners', '0:0')
        self.assertKey(r, 'owner', 'none')
        self.assertKey(r, 'controller', 'stopped')
        self.assertKey(r, 'allowed', 'no')
        self.assertKey(r, 'page', '200')


if __name__ == '__main__':
    unittest.main()
