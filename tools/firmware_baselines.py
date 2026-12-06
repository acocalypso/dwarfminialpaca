#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Single registry of official DWARF Mini firmware baselines.

Every firmware-specific pin used by the kit builder, the mode-controller
renderer, the management service and the maintenance tools comes from here.
Values were taken from official archives whose SHA-256 matched the vendor
download and, for 1.1.5.19, from MD5 readings on a physical Mini.

Support levels:
  verified   -- installer packages and Alpaca operation validated on hardware.
  unverified -- installer packages build and install; native hardware access
                has not been validated on this firmware. The management page
                keeps Alpaca switching disabled unless a kit was explicitly
                built for hardware validation (--allow-unverified-firmware).
  maintenance -- recognised for read-only status and legacy SSH maintenance
                only; no installer kit.
Anything not listed is unsupported.
"""
import argparse
import json
import re

DEVICE_ID = 4
DOWNLOAD_BASE = 'https://global.dwarflabapp.com/dwarf-prod/system/fireware/version/4/'
# The single official launch line replaced by the add-on startup selector.
LAUNCH_LINE = b'/userdata/bin/bilbo > /dev/null 2>&1 &\n'

BASELINES = {
    '1.1.4.4': dict(
        level='maintenance',
        bilbo_md5='558770715b26a9112d73d8eff2154242',
    ),
    '1.1.4.19': dict(
        level='verified',
        transport='1.1.4.20',
        archive_name='dwarf_mini_upgrade_firmware_v1.1.4.19.zip',
        archive_size=14533835,
        archive_md5='5bacf8c6c26fe6b908fede16eecfc30e',
        archive_sha256='40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05',
        bilbo_md5='1bf16ed5f3fca85732caec7ba21ca9a1',
        bilbo_sha256='e644d0c90ef78dd3b6de63f32312ce62b1240e3c3728cb67985dfc8836959246',
        run_md5='8998fc31ebc8cec06d1316a9e2c15c85',
        run_sha256='6cf890effed15f59d5bb4884f7664e776cd17ef8c08ff4a5bc3f1c38ace89875',
        updater_md5='169c4b735bbad7da3ac100f7731c5f1b',
        updater_sha256='764e8fe6ceb5902f3c4ebce6c0084ca23efbb455f029b2d3a68241e192df5ec9',
        ledger_md5='4589e18717f5a859f19ce8ae6647b70f',
        motor_sha256='239d2f553584a0f28e615075f873335ad3665964b794349f544ec18c3e945a2a',
    ),
    '1.1.5.19': dict(
        # Hardware-verified 2026-12-06 on the development Mini: install upload
        # 1.1.5.19 -> 1.1.5.20, first-boot ledger/cache restoration, management
        # page, stock/Alpaca handoff, camera exposure, filter, short mount and
        # focuser moves.
        level='verified',
        transport='1.1.5.20',
        archive_name='dwarf_mini_upgrade_firmware_v1.1.5.19.zip',
        archive_size=27790753,
        archive_md5='3b30833e2cc398f5b72e535ca138760b',
        archive_sha256='124f980ec0ce72fe2d7d6197105ea6d59c0d7add3266ac56767f56034580ddac',
        bilbo_md5='3f817d30d0643dd755b020b0d7bcb7ad',
        bilbo_sha256='9ed7dfd6732c69b980ec9268dd47774b89238c5388ebdfde7272d52d88fec240',
        run_md5='46b9c850e4b129e0dc4d72dd0765208d',
        run_sha256='25f38383cc6b0b6d43dbf8194cb4e062b51ef131343051277b4aa02c0e7f1b8a',
        # The updater is byte-identical to 1.1.4.19.
        updater_md5='169c4b735bbad7da3ac100f7731c5f1b',
        updater_sha256='764e8fe6ceb5902f3c4ebce6c0084ca23efbb455f029b2d3a68241e192df5ec9',
        ledger_md5='81225ccad036b0652387709ef639b338',
        # Byte-identical to 1.1.4.19: the MCU motor firmware did not change.
        motor_sha256='239d2f553584a0f28e615075f873335ad3665964b794349f544ec18c3e945a2a',
    ),
}
LEVELS = ('verified', 'unverified', 'maintenance')
INSTALLER_KEYS = ('transport', 'archive_name', 'archive_size', 'archive_md5', 'archive_sha256', 'bilbo_md5',
                  'bilbo_sha256', 'run_md5', 'run_sha256', 'updater_md5', 'updater_sha256', 'ledger_md5')


def version_tuple(text):
    if not isinstance(text, str) or not re.fullmatch(r'\d{1,4}\.\d{1,4}\.\d{1,4}\.\d{1,4}', text):
        raise ValueError('Use a four-part numeric version')
    return tuple(map(int, text.split('.')))


def ledger_values(version):
    major, minor, patch, build = version_tuple(version)
    return {'buildVersion': build, 'majorVersion': major, 'minorVersion': minor, 'patchVersion': patch}


def get(version):
    if version not in BASELINES:
        raise ValueError('Unsupported Mini firmware ' + str(version))
    return dict(BASELINES[version], version=version)


def installer(version):
    """Baseline with installer pins; refuses maintenance-only entries."""
    entry = get(version)
    if entry['level'] not in ('verified', 'unverified') or any(k not in entry for k in INSTALLER_KEYS):
        raise ValueError('No stock installer for Mini firmware ' + version)
    return entry


def installer_versions():
    return sorted((v for v, e in BASELINES.items() if e['level'] in ('verified', 'unverified')), key=version_tuple)


def stock_md5():
    """Official Bilbo MD5 per recognised baseline (the device has MD5 only)."""
    return {v: e['bilbo_md5'] for v, e in BASELINES.items()}


def by_bilbo_md5(md5):
    for version, entry in BASELINES.items():
        if entry['bilbo_md5'] == md5:
            return version
    return None


def archive_url(version):
    return DOWNLOAD_BASE + installer(version)['archive_name']


def validate():
    """Registry self-check; every installer entry must be complete and coherent."""
    seen = {}
    for version, entry in BASELINES.items():
        version_tuple(version)
        if entry.get('level') not in LEVELS:
            raise ValueError('Invalid level for ' + version)
        md5 = entry['bilbo_md5']
        if md5 in seen:
            raise ValueError('Duplicate Bilbo MD5 for %s and %s' % (seen[md5], version))
        seen[md5] = version
        for key, value in entry.items():
            if key.endswith('_md5') and not re.fullmatch(r'[0-9a-f]{32}', value):
                raise ValueError('Invalid %s for %s' % (key, version))
            if key.endswith('_sha256') and not re.fullmatch(r'[0-9a-f]{64}', value):
                raise ValueError('Invalid %s for %s' % (key, version))
        if entry['level'] in ('verified', 'unverified'):
            installer(version)
            transport = version_tuple(entry['transport'])
            base = version_tuple(version)
            # The transport differs only by one build number, so it can never
            # step over a genuinely later official minor/patch release.
            if transport[:3] != base[:3] or transport[3] != base[3] + 1:
                raise ValueError('Transport must be the next build number of ' + version)
            if entry['transport'] in BASELINES:
                raise ValueError('Transport collides with an official baseline: ' + entry['transport'])
            if entry['archive_name'] != 'dwarf_mini_upgrade_firmware_v%s.zip' % version:
                raise ValueError('Unexpected archive name for ' + version)
    return True


def shell_table(versions=None):
    """Lines 'version level bilbo_md5 run_md5 updater_md5' for device scripts."""
    rows = []
    for version in sorted(versions or BASELINES, key=version_tuple):
        e = BASELINES[version]
        rows.append(' '.join([version, e['level'], e['bilbo_md5'], e.get('run_md5', '-'), e.get('updater_md5', '-')]))
    return '\n'.join(rows)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = p.add_subparsers(dest='command', required=True)
    sub.add_parser('list', help='Print the registry as JSON')
    sub.add_parser('installers', help='Print installer-capable versions, one per line')
    for name in ('url', 'sha256', 'archive-name', 'transport', 'level'):
        q = sub.add_parser(name)
        q.add_argument('version')
    a = p.parse_args(argv)
    validate()
    if a.command == 'list':
        print(json.dumps(BASELINES, indent=2, sort_keys=True))
    elif a.command == 'installers':
        print('\n'.join(installer_versions()))
    elif a.command == 'url':
        print(archive_url(a.version))
    elif a.command == 'sha256':
        print(installer(a.version)['archive_sha256'])
    elif a.command == 'archive-name':
        print(installer(a.version)['archive_name'])
    elif a.command == 'transport':
        print(installer(a.version)['transport'])
    else:
        print(get(a.version)['level'])
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
