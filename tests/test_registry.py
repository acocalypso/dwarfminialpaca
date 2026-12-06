# SPDX-License-Identifier: GPL-3.0-or-later
"""Firmware baseline registry: selection, rejection and coherence."""
import contextlib
import copy
import io
import unittest

import support  # noqa: F401  (sets sys.path)
import firmware_baselines as fb
import mini_device
import mini_mode


class RegistryTest(unittest.TestCase):
    def setUp(self):
        self.saved = copy.deepcopy(fb.BASELINES)

    def tearDown(self):
        fb.BASELINES.clear()
        fb.BASELINES.update(self.saved)

    def test_registry_is_valid(self):
        self.assertTrue(fb.validate())

    def test_supported_versions(self):
        self.assertEqual(fb.installer_versions(), ['1.1.4.19', '1.1.5.19'])
        self.assertEqual(fb.get('1.1.4.4')['level'], 'maintenance')
        self.assertEqual(fb.get('1.1.4.19')['level'], 'verified')
        self.assertEqual(fb.get('1.1.5.19')['level'], 'verified')

    def test_device_measured_pins_for_1_1_5_19(self):
        e = fb.installer('1.1.5.19')
        # MD5 values read on the physical Mini after the official update.
        self.assertEqual(e['archive_md5'], '3b30833e2cc398f5b72e535ca138760b')
        self.assertEqual(e['bilbo_md5'], '3f817d30d0643dd755b020b0d7bcb7ad')
        self.assertEqual(e['updater_md5'], '169c4b735bbad7da3ac100f7731c5f1b')
        self.assertEqual(e['run_md5'], '46b9c850e4b129e0dc4d72dd0765208d')
        self.assertEqual(e['archive_size'], 27790753)
        self.assertEqual(e['transport'], '1.1.5.20')

    def test_legacy_1_1_4_19_pins_unchanged(self):
        e = fb.installer('1.1.4.19')
        self.assertEqual(e['archive_sha256'], '40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05')
        self.assertEqual(e['bilbo_sha256'], 'e644d0c90ef78dd3b6de63f32312ce62b1240e3c3728cb67985dfc8836959246')
        self.assertEqual(e['run_sha256'], '6cf890effed15f59d5bb4884f7664e776cd17ef8c08ff4a5bc3f1c38ace89875')
        self.assertEqual(e['transport'], '1.1.4.20')
        self.assertEqual(mini_mode.STOCK_MD5['1.1.4.19'], '1bf16ed5f3fca85732caec7ba21ca9a1')
        self.assertEqual(mini_mode.STOCK_MD5['1.1.4.4'], '558770715b26a9112d73d8eff2154242')

    def test_unknown_firmware_rejected(self):
        for version in ('1.1.5.20', '1.1.6.1', '9.9.9.9'):
            with self.assertRaises(ValueError):
                fb.installer(version)
        with self.assertRaises(ValueError):
            fb.installer('1.1.4.4')  # maintenance only, no installer
        self.assertIsNone(fb.by_bilbo_md5('0' * 32))
        self.assertEqual(fb.by_bilbo_md5('3f817d30d0643dd755b020b0d7bcb7ad'), '1.1.5.19')

    def test_transport_rules(self):
        fb.BASELINES['1.1.5.19']['transport'] = '1.1.6.0'
        with self.assertRaises(ValueError):
            fb.validate()
        fb.BASELINES['1.1.5.19']['transport'] = '1.1.4.19'
        with self.assertRaises(ValueError):
            fb.validate()

    def test_transport_may_not_collide_with_official_release(self):
        fb.BASELINES['1.1.5.20'] = dict(level='maintenance', bilbo_md5='f' * 32)
        with self.assertRaises(ValueError):
            fb.validate()

    def test_duplicate_bilbo_rejected(self):
        fb.BASELINES['1.1.5.21'] = dict(level='maintenance', bilbo_md5=fb.BASELINES['1.1.5.19']['bilbo_md5'])
        with self.assertRaises(ValueError):
            fb.validate()

    def test_ledger_values(self):
        self.assertEqual(fb.ledger_values('1.1.5.19'),
                         {'buildVersion': 19, 'majorVersion': 1, 'minorVersion': 1, 'patchVersion': 5})
        with self.assertRaises(ValueError):
            fb.version_tuple('1.1.5')

    def test_recovery_status_lists_every_baseline(self):
        for version, digest in fb.stock_md5().items():
            self.assertIn("%s) echo 'Official baseline: %s'" % (digest, version), mini_device.RECOVERY_STATUS)

    def test_alpaca_permission(self):
        self.assertTrue(mini_mode.alpaca_allowed('1.1.4.19'))
        self.assertTrue(mini_mode.alpaca_allowed('1.1.5.19'))
        fb.BASELINES['1.1.5.19']['level'] = 'unverified'
        self.assertFalse(mini_mode.alpaca_allowed('1.1.5.19'))
        self.assertTrue(mini_mode.alpaca_allowed('1.1.5.19', allow_unverified=True))

    def test_shell_table(self):
        rows = fb.shell_table().splitlines()
        self.assertIn('1.1.5.19 verified 3f817d30d0643dd755b020b0d7bcb7ad 46b9c850e4b129e0dc4d72dd0765208d '
                      '169c4b735bbad7da3ac100f7731c5f1b', rows)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(fb.main(['sha256', '1.1.5.19']), 0)
        self.assertEqual(out.getvalue().strip(), fb.get('1.1.5.19')['archive_sha256'])


if __name__ == '__main__':
    unittest.main()
