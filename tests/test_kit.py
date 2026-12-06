# SPDX-License-Identifier: GPL-3.0-or-later
"""Installer/removal package generation, validation and upload guards."""
import json
from pathlib import Path
import re
import tempfile
import unittest
import zipfile

import support
from support import md5
import firmware_baselines as fb
import stock_update


def payload(kit, package='mini-alpaca-install.zip'):
    with zipfile.ZipFile(Path(kit) / package) as z:
        return {n: z.read(n) for n in z.namelist() if not n.endswith('/')}


def manifest_rows(kit, package='mini-alpaca-install.zip'):
    with zipfile.ZipFile(Path(kit) / package) as z:
        rows = []
        for group in ('bin', 'config'):
            if group + '/update.json' in z.namelist():
                rows += [(group, r) for r in json.loads(z.read(group + '/update.json'))['fileInfo']]
        return rows


class KitTestBase(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.dir = Path(self.temp.name)
        self.binaries = support.write_binaries(self.dir / 'bin')

    def tearDown(self):
        self.temp.cleanup()

    def build(self, archive, name='kit', **options):
        return stock_update.build(archive, self.binaries, self.dir / name, **options), self.dir / name

    def check_structure(self, report, kit, entry):
        baseline = entry['version']
        files = payload(kit)
        directory = report['device_directory']
        self.assertRegex(directory, r'^/userdata/openmini/modes-[0-9a-f]{12}$')
        self.assertEqual(report['transport_version'], entry['transport'])
        self.assertTrue(report['candidate'].startswith('/userdata/fw-recovery-alpaca%s/candidate-' % baseline.replace('.', '')))
        # Startup: exactly the official bytes except the single launch line.
        original = files['bin/run.sh.original']
        self.assertEqual(md5(original), entry['run_md5'])
        new_run = files['bin/run.sh']
        self.assertEqual(new_run, original.replace(fb.LAUNCH_LINE, ('sh %s/boot-launch.sh > /dev/null 2>&1 &\n' % directory).encode()))
        self.assertEqual(md5(new_run), report['startup_md5'])
        # Vendor binaries and calibration are never installation targets.
        targets = [(r['target_path'], r['name']) for _, r in manifest_rows(kit)]
        for forbidden in [('/userdata/bin', 'bilbo'), ('/userdata/bin', 'bilbo_upgrade')]:
            self.assertNotIn(forbidden, targets)
        self.assertFalse(any('factory' in t or t.startswith('/userdata/config') or t.startswith('/userdata/mcu') for t, _ in targets))
        self.assertFalse(any(r['is_directory'] for _, r in manifest_rows(kit)))
        # Within the bin group the selector comes last, after hooks and bundle files.
        bin_targets = [(r['target_path'], r['name']) for g, r in manifest_rows(kit) if g == 'bin']
        self.assertEqual(bin_targets[-1], ('/userdata', 'run.sh'))
        self.assertLess(bin_targets.index(('/etc/init.d', 'S20openmini-manager')), len(bin_targets) - 1)
        self.assertIn(('/etc/init.d', 'S20openmini-manager'), targets)
        self.assertIn(('/etc/init.d', 'S18openmini-stop'), targets)
        hook = files['bin/S20openmini-manager'].decode()
        self.assertIn('[ -f %s/manager.sh ] || exit 0' % directory, hook)
        # Launcher pins equal the final payload bytes.
        launcher = files['bin/boot-launch.sh'].decode()
        for name, value in re.findall(r'md5 %s/([A-Za-z0-9_.-]+)\)" = ([0-9a-f]{32})' % re.escape(directory), launcher):
            self.assertEqual(md5(files['bin/' + name]), value, name)
        self.assertIn('md5 /userdata/bin/bilbo)" = %s' % entry['bilbo_md5'], launcher)
        self.assertLess(launcher.index('manager.sh start'), launcher.index('restore-ledger.sh;'))
        # Management service pins equal the final payload bytes too.
        manager = files['bin/manager.sh'].decode()
        self.assertIn("selected_run_md5='%s'" % md5(new_run), manager)
        self.assertIn("kit_baseline='%s'" % baseline, manager)
        required = manager.split("required='", 1)[1].split("'", 1)[0]
        for line in required.splitlines():
            name, value = line.split()
            self.assertEqual(md5(files['bin/' + name]), value, name)
        self.assertNotRegex(manager, r'@[A-Z_]+@')
        # Ledger restoration accepts only the baseline or this kit's transport.
        restore = files['bin/restore-ledger.sh'].decode()
        self.assertIn(entry['bilbo_md5'], restore)
        self.assertIn('/userdata/firmware/' + entry['archive_name'], restore)
        major, minor, patch, build = fb.version_tuple(baseline)
        self.assertIn('"buildVersion":%d,"majorVersion":%d,"minorVersion":%d,"patchVersion":%d' % (build, major, minor, patch), restore)
        self.assertIn('"buildVersion":%d,' % (build + 1), restore)
        self.assertNotIn('"buildVersion":%d,' % (build + 2), restore)
        self.assertEqual(md5(files['bin/stock-version.json']), entry['ledger_md5'])
        # Removal: original startup via one-shot helper, inert hooks.
        removal = payload(kit, 'mini-alpaca-remove.zip')
        self.assertEqual(removal['bin/S20openmini-manager'], b'#!/bin/sh\nexit 0\n')
        self.assertEqual(removal['bin/S18openmini-stop'], b'#!/bin/sh\nexit 0\n')
        self.assertEqual(removal['bin/run.sh.original'], original)
        self.assertIn(b'remove-on-boot.sh', removal['bin/run.sh'])
        for action in ('install', 'remove'):
            stock_update.inspect_kit(kit, action)


class SyntheticKitTest(KitTestBase):
    """Uses a synthetic registered baseline, so it runs without vendor archives."""

    def test_unverified_kit_disables_alpaca_by_default(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            report, kit = self.build(archive, release='t1')
            self.check_structure(report, kit, dict(entry, version=version))
            self.assertFalse(report['alpaca_enabled'])
            files = payload(kit)
            self.assertIn(b"alpaca_enabled='false'", files['bin/mode-control.sh'])
            self.assertIn(b"alpaca_enabled='false'", files['bin/manager.sh'])
            self.assertIn(b"release='t1'", files['bin/manager.sh'])

    def test_validation_kit_enables_alpaca_explicitly(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            report, kit = self.build(archive, allow_unverified=True)
            self.assertTrue(report['alpaca_enabled'])
            self.assertTrue(report['allow_unverified_firmware'])
            self.assertIn(b"alpaca_enabled='true'", payload(kit)['bin/mode-control.sh'])

    def test_verified_kit_enables_alpaca(self):
        with support.synthetic_baseline(self.dir, level='verified') as (version, archive, entry):
            report, kit = self.build(archive)
            self.assertTrue(report['alpaca_enabled'])
            self.assertFalse(report['allow_unverified_firmware'])

    def test_versioned_directories_differ_per_option(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            a, _ = self.build(archive, 'a')
            b, _ = self.build(archive, 'b', allow_unverified=True)
            c, _ = self.build(archive, 'c', usb_telnet=True)
            self.assertEqual(len({a['device_directory'], b['device_directory'], c['device_directory']}), 3)
            self.assertIn('remove-with-support', c['packages'])

    def test_wrong_baseline_and_tampered_archive_rejected(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            with self.assertRaises(ValueError):
                self.build(archive, baseline='1.1.5.19')
            tampered = self.dir / 'tampered.zip'
            tampered.write_bytes(archive.read_bytes() + b'x')
            with self.assertRaises(ValueError):
                self.build(tampered, 'k2')

    def test_changed_official_member_rejected(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            # Re-pin the archive but keep the old Bilbo pin: a changed Bilbo must be refused.
            data, _ = support.synthetic_archive(archive, version, b'changed bilbo bytes')
            entry.update(archive_size=len(data), archive_md5=md5(data), archive_sha256=support.sha256(data))
            with self.assertRaisesRegex(ValueError, 'bin/bilbo'):
                self.build(archive)

    def test_missing_launch_line_rejected(self):
        run = b'#!/bin/sh\n/userdata/bin/bilbo &\n'
        with support.synthetic_baseline(self.dir, run_sh=run) as (version, archive, entry):
            with self.assertRaises(ValueError):
                self.build(archive)

    def test_musl_and_host_binaries_rejected(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            (self.binaries / 'bilbo').write_bytes(support.stub_arm_elf(interpreter=b'/lib/ld-musl-armhf.so.1\0'))
            with self.assertRaisesRegex(ValueError, 'uClibc'):
                self.build(archive)
            (self.binaries / 'bilbo').write_bytes(b'\x7fELF\x02\x01' + bytes(60))
            with self.assertRaises(ValueError):
                self.build(archive, 'k3')

    def test_corrupted_package_detected(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            report, kit = self.build(archive)
            path = kit / 'mini-alpaca-install.zip'
            data = bytearray(path.read_bytes())
            data[len(data) // 2] ^= 0xFF
            path.write_bytes(bytes(data))
            with self.assertRaisesRegex(ValueError, 'checksum'):
                stock_update.inspect_kit(kit, 'install')

    def test_kit_registry_mismatch_detected(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            report, kit = self.build(archive)
            entry['transport'] = '9.8.7.7'
            data = json.loads((kit / 'package.json').read_text())
            data['transport_version'] = '9.8.7.8'
            (kit / 'package.json').write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError, 'registry'):
                stock_update.inspect_kit(kit, 'install')

    def test_upload_guards_without_network(self):
        with support.synthetic_baseline(self.dir) as (version, archive, entry):
            report, kit = self.build(archive)
            for current, new in [(version, '9.8.7.8'), ('9.8.7.5', entry['transport']), (entry['transport'], entry['transport'])]:
                with self.assertRaisesRegex(ValueError, 'transport transition'):
                    stock_update.upload(kit, 'install', '192.0.2.1', current, new)
            original = stock_update.device_version
            try:
                stock_update.device_version = lambda base: '9.8.8.0'
                with self.assertRaisesRegex(ValueError, 'baseline'):
                    stock_update.upload(kit, 'install', '192.0.2.1', version, entry['transport'])
                stock_update.device_version = lambda base: version
                preview = stock_update.upload(kit, 'install', '192.0.2.1', version, entry['transport'])
                self.assertFalse(preview['uploaded'])
                self.assertEqual(preview['firmwareInfo']['data']['newVersion'], entry['transport'])
                self.assertEqual(preview['firmwareInfo']['data']['oldVersion'], version)
            finally:
                stock_update.device_version = original


@unittest.skipUnless(support.firmware_archive('1.1.5.19'), 'official 1.1.5.19 archive not available offline')
class Official11519KitTest(KitTestBase):
    def test_kit_from_official_archive(self):
        archive = support.firmware_archive('1.1.5.19')
        report, kit = self.build(archive)
        entry = fb.installer('1.1.5.19')
        self.check_structure(report, kit, entry)
        self.assertEqual(report['baseline'], '1.1.5.19')
        self.assertTrue(report['hardware_verified'])
        self.assertTrue(report['alpaca_enabled'])
        self.assertEqual(md5(payload(kit)['bin/stock-firmware.zip']), entry['archive_md5'])
        self.assertLess(report['packages']['install']['size'], stock_update.MAX_ZIP)


@unittest.skipUnless(support.firmware_archive('1.1.4.19'), 'official 1.1.4.19 archive not available offline')
class Official11419KitTest(KitTestBase):
    def test_backward_compatible_kit(self):
        archive = support.firmware_archive('1.1.4.19')
        report, kit = self.build(archive)
        entry = fb.installer('1.1.4.19')
        self.check_structure(report, kit, entry)
        self.assertTrue(report['alpaca_enabled'])
        self.assertTrue(report['candidate'].startswith('/userdata/fw-recovery-alpaca11419/'))
        self.assertEqual(report['transport_version'], '1.1.4.20')

    def test_archive_versions_are_not_interchangeable(self):
        archive = support.firmware_archive('1.1.4.19')
        with self.assertRaises(ValueError):
            self.build(archive, baseline='1.1.5.19')


if __name__ == '__main__':
    unittest.main()
