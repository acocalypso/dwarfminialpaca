# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared helpers for the offline regression tests (standard library only)."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / 'tools'
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import firmware_baselines  # noqa: E402

LAUNCH = firmware_baselines.LAUNCH_LINE


def md5(data):
    return hashlib.md5(data).hexdigest()


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def stub_arm_elf(tag=b'', interpreter=b'/lib/ld-uClibc.so.0\0'):
    """Minimal ARM32 little-endian ELF header with one PT_INTERP segment."""
    header = bytearray(52)
    header[:6] = b'\x7fELF\x01\x01'
    struct.pack_into('<HH', header, 16, 2, 0x28)
    struct.pack_into('<I', header, 28, 52)
    struct.pack_into('<HH', header, 42, 32, 1)
    interp_offset = 52 + 32
    program = struct.pack('<8I', 3, interp_offset, 0, 0, len(interpreter), len(interpreter), 4, 1)
    return bytes(header) + program + interpreter + b'STUB' + tag


def firmware_archive(version):
    """Path to a verified official archive, or None when it is not available offline."""
    entry = firmware_baselines.installer(version)
    roots = [os.environ.get('MINI_FIRMWARE_DIR'), ROOT / 'artifacts' / 'mini-firmware', ROOT / 'artifacts' / 'vendor']
    for root in roots:
        if not root:
            continue
        path = Path(root) / entry['archive_name']
        if path.is_file() and path.stat().st_size == entry['archive_size'] and sha256(path.read_bytes()) == entry['archive_sha256']:
            return path
    return None


def write_binaries(directory, tag=b''):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    for name in ('bilbo', 'dwarf-wifi-setup', 'dwarf-mini-motor-probe'):
        (directory / name).write_bytes(stub_arm_elf(name.encode() + tag))
    return directory


OFFICIAL_RUN = (b'#!/bin/sh\n'
                b'# Synthetic official startup used by the offline tests.\n'
                b'mkdir -p /var/log\n'
                + LAUNCH +
                b'/userdata/bin/bilbo_upgrade &\n')


def synthetic_archive(path, version, bilbo, run_sh=OFFICIAL_RUN, updater=b'#!/bin/sh\nexit 0\n'):
    """A vendor-shaped ZIP; returns its bytes."""
    major, minor, patch, build = firmware_baselines.version_tuple(version)
    ledger = ('{\n  "majorVersion": %d,\n  "minorVersion": %d,\n  "patchVersion": %d,\n  "buildVersion": %d\n}\n'
              % (major, minor, patch, build)).encode()
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('bin/bilbo', bilbo)
        z.writestr('bin/run.sh', run_sh)
        z.writestr('bin/bilbo_upgrade', updater)
        z.writestr('config/factory/firmware_version.json', ledger)
        z.writestr('bin/update.json', json.dumps({'fileInfo': []}))
    data = buffer.getvalue()
    Path(path).write_bytes(data)
    return data, ledger


@contextlib.contextmanager
def synthetic_baseline(directory, version='9.8.7.6', level='unverified', bilbo=b'synthetic official bilbo',
                       run_sh=OFFICIAL_RUN, updater=b'#!/bin/sh\nexit 0\n'):
    """Register a synthetic official baseline whose pins match generated files."""
    archive = Path(directory) / ('dwarf_mini_upgrade_firmware_v%s.zip' % version)
    data, ledger = synthetic_archive(archive, version, bilbo, run_sh, updater)
    major, minor, patch, build = firmware_baselines.version_tuple(version)
    entry = dict(level=level, transport='%d.%d.%d.%d' % (major, minor, patch, build + 1), archive_name=archive.name,
                 archive_size=len(data), archive_md5=md5(data), archive_sha256=sha256(data),
                 bilbo_md5=md5(bilbo), bilbo_sha256=sha256(bilbo), run_md5=md5(run_sh), run_sha256=sha256(run_sh),
                 updater_md5=md5(updater), updater_sha256=sha256(updater), ledger_md5=md5(ledger))
    firmware_baselines.BASELINES[version] = entry
    try:
        firmware_baselines.validate()
        yield version, archive, entry
    finally:
        del firmware_baselines.BASELINES[version]
