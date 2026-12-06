# SPDX-License-Identifier: GPL-3.0-or-later
"""Recovery diagnosis: assessment of device facts (no device access)."""
import json
from pathlib import Path
import tempfile
import unittest

import support  # noqa: F401
import firmware_baselines as fb
import mini_recover

LEDGER_11519 = '{"buildVersion":19,"majorVersion":1,"minorVersion":1,"patchVersion":5}'


def facts(**overrides):
    """Output of the diagnose script as read on the development Mini after its official update."""
    e = fb.installer('1.1.5.19')
    lines = ['ledger=' + LEDGER_11519, 'bilbo_md5=' + e['bilbo_md5'], 'updater_md5=' + e['updater_md5'],
             'run_md5=' + e['run_md5'], 'run_launch=1', 'run_hook=',
             'init_S18openmini-stop=/userdata/openmini/modes-9065d990a204', 'init_S20openmini-manager=absent',
             'init_S20openmini-usb-telnet=present', 'restore_hook=/userdata/openmini/modes-9065d990a204',
             'bundle=9065d990a204 legacy', 'recovery_root=fw-recovery-alpaca11419', 'site_settings=present',
             'cache=%s %s' % (e['archive_name'], e['archive_md5']), 'userdata_free_kb=1075176',
             'owner_stock=1', 'owner_alpaca=0', 'web_listening=no', 'controller_record=absent', 'uptime=457',
             'diagnose_complete=1']
    parsed = mini_recover.parse('\n'.join(lines))
    parsed.update(overrides)
    return parsed


class RecoverTest(unittest.TestCase):
    def test_current_device_state(self):
        report = mini_recover.assess(facts())
        self.assertEqual(report['detected_firmware'], '1.1.5.19')
        self.assertEqual(report['ledger'], '1.1.5.19')
        self.assertEqual(report['startup'], 'official')
        self.assertEqual(report['hardware_owner'], 'stock')
        self.assertFalse(report['web_listening'])
        self.assertEqual(report['warnings'], [])
        rec = report['recommendation']
        self.assertEqual((rec['action'], rec['current_version'], rec['new_version']), ('install_kit', '1.1.5.19', '1.1.5.20'))
        self.assertTrue(rec['cache_present'])
        self.assertIn('9065d990a204', report['bundles'])

    def test_unknown_firmware(self):
        report = mini_recover.assess(facts(bilbo_md5='0' * 32, run_md5='1' * 32))
        self.assertIsNone(report['detected_firmware'])
        self.assertEqual(report['recommendation']['action'], 'await_release')

    def test_ledger_mismatch(self):
        report = mini_recover.assess(facts(ledger='{"buildVersion":19,"majorVersion":1,"minorVersion":1,"patchVersion":4}'))
        self.assertEqual(report['recommendation']['action'], 'inspect_ledger')
        self.assertTrue(report['warnings'])

    def test_transport_ledger_is_not_a_mismatch_warning(self):
        report = mini_recover.assess(facts(ledger='{"buildVersion":20,"majorVersion":1,"minorVersion":1,"patchVersion":5}'))
        self.assertEqual(report['warnings'], [])
        # A pending first boot must finish before any new upload.
        self.assertEqual(report['recommendation']['action'], 'inspect_ledger')

    def test_multiple_owners(self):
        report = mini_recover.assess(facts(owner_alpaca='1'))
        self.assertEqual(report['hardware_owner'], 'multiple')
        self.assertEqual(report['recommendation']['action'], 'inspect')

    def test_unrecognised_startup(self):
        report = mini_recover.assess(facts(run_md5='2' * 32, run_launch='0'))
        self.assertEqual(report['startup'], 'unknown')
        self.assertEqual(report['recommendation']['action'], 'inspect_startup')

    def test_installed_hook(self):
        report = mini_recover.assess(facts(run_hook='/userdata/openmini/modes-0123456789ab', run_md5='3' * 32))
        self.assertEqual(report['startup'], 'alpaca-hook')
        self.assertEqual(report['active_bundle'], '0123456789ab')

    def test_incomplete_output_rejected(self):
        with self.assertRaises(RuntimeError):
            mini_recover.parse('ledger=x\n')

    def test_plan_checks_kit(self):
        report = mini_recover.assess(facts())
        with tempfile.TemporaryDirectory() as d:
            package = dict(baseline='1.1.5.19', device_directory='/userdata/openmini/modes-0123456789ab',
                           packages={'install': {'size': 28_000_000}})
            Path(d, 'package.json').write_text(json.dumps(package))
            _, problems = mini_recover.check_kit(report, d)
            self.assertEqual(problems, [])
            package['baseline'] = '1.1.4.19'
            Path(d, 'package.json').write_text(json.dumps(package))
            _, problems = mini_recover.check_kit(report, d)
            self.assertTrue(any('does not match' in p for p in problems))
            package.update(baseline='1.1.5.19', device_directory='/userdata/openmini/modes-9065d990a204')
            Path(d, 'package.json').write_text(json.dumps(package))
            _, problems = mini_recover.check_kit(report, d)
            self.assertTrue(any('already present' in p for p in problems))
        low = mini_recover.assess(facts(userdata_free_kb='1000'))
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'package.json').write_text(json.dumps(dict(baseline='1.1.5.19', device_directory='/userdata/openmini/modes-0123456789ab',
                                                               packages={'install': {'size': 28_000_000}})))
            _, problems = mini_recover.check_kit(low, d)
            self.assertTrue(any('space' in p for p in problems))

    def test_diagnose_script_is_read_only(self):
        script = mini_recover.DIAGNOSE
        for forbidden in (' rm ', 'mv ', ' cp ', '>/userdata', '> /userdata', 'kill ', 'reboot', 'chmod', 'mkdir', 'tee ', 'dd '):
            self.assertNotIn(forbidden, script)
        # No output redirection to any file other than /dev/null.
        self.assertNotRegex(script, r'>\s*/(?!dev/null)')
        self.assertNotRegex(script, r'>\s*"?\$')


if __name__ == '__main__':
    unittest.main()
