# Deployment and recovery

These tools recognize the pinned Mini application baselines of
`tools/firmware_baselines.py` (1.1.4.4 maintenance, 1.1.4.19, 1.1.5.19),
with existing root SSH, Telnet and USB
recovery access. Firmware-specific binary/startup checks remain enforced.
Deployment does not replace the kernel, bootloader or MCU. Physical camera
operation requires the uClibc build.

## Connection

Create the ignored file `.local/device.json`:

```json
{
  "hosts": ["10.10.10.1", "192.168.178.110"],
  "port": 54227,
  "key": "/absolute/path/to/private-key",
  "known_hosts": "/absolute/path/to/pinned-known-hosts",
  "host_key_alias": "[192.168.178.110]:54227"
}
```

Use your device's addresses and verified host keys. The optional alias lets USB
and LAN routes use one pinned device identity. Host keys are never accepted
automatically. The tools use OpenSSH and the Python standard library.

```sh
python3 tools/mini_device.py status
python3 tools/mini_device.py rollback-check
```

Keep connection settings, firmware backups and rendered bundles outside tracked
source files.

## Candidate and bundle

Upload into a new candidate directory under an existing verified recovery session:

```sh
python3 tools/mini_mode.py stage-candidate \
  --binary build/uclibc/bilbo \
  --device-path /userdata/fw-recovery-SESSION/alpaca-COMMIT/bilbo --execute
```

Add `--baseline VERSION` (for example `1.1.5.19`) to both `stage-candidate`
and `render`; `render` also needs `--allow-unverified-firmware` to enable Alpaca
switching on firmware not yet hardware-verified. This selects its verified official Bilbo hash rather than accepting
arbitrary firmware bytes. Baseline recognition does not establish native motor
or focuser compatibility; see [stock-install limits](INSTALL.md).

The command refuses existing directories and verifies bytes through pinned-SSH
readback. Record its candidate MD5. It does not start the application.

Obtain the exact original `/userdata/run.sh` bytes through the trusted maintenance
connection, then render and stage:

```sh
python3 tools/mini_mode.py render \
  --run-sh /private/original-run.sh \
  --candidate /userdata/fw-recovery-SESSION/alpaca-COMMIT/bilbo \
  --candidate-md5 CANDIDATE_MD5 \
  --device-directory /userdata/openmini/modes-COMMIT \
  --binary-directory build/uclibc \
  --output .local/bundle-COMMIT
python3 tools/mini_mode.py stage --bundle .local/bundle-COMMIT --execute
```

The mode-directory COMMIT must be 7–40 lowercase hexadecimal characters. Supply
independently established `--directions`, `--travel` and optional numeric
`--time-server` settings when rendering. Omitted direction/travel settings leave
the corresponding mount operations gated. Add `--mount-mode eq-north` or
`--mount-mode eq-south` to choose an EQ default for the bundle; `altaz` is the
default. With directions and travel configured, the browser also offers the
geometry choice before entering Alpaca. Focus remains read-only by default in
maintenance bundles. Add `--focuser-motion` when rendering for a healthy unit;
never enable it on the mechanically damaged development unit.

Rendering preserves every startup byte except the official application launch
line. It includes the original startup, pinned hashes, stock-default controller,
web/network helpers and emergency restorer. Staging changes no running application
or startup hook. `verify-staged` can finish a previously uploaded bundle without
overwriting assets.

## Run and startup selection

With the official application idle and clients disconnected, start the staged
controller through the pinned maintenance connection:

```sh
sh /userdata/openmini/modes-COMMIT/mode-control.sh run
```

For a detached session, redirect its input/output before leaving SSH. It adopts
one verified stock process or starts stock by default. Open port 11112 to choose
Alpaca or DWARFLAB. Establish client recovery in both modes before startup selection.

```sh
python3 tools/mini_mode.py activate --bundle .local/bundle-COMMIT --execute
```

Activation requires working USB SSH and the matching controller in ready stock
mode. It verifies assets, backs up hooks, publishes recovery/shutdown wrappers and
finally selects stock-default startup atomically. It leaves the running stock
application in place. Persistent boot/shutdown acceptance remains in progress;
automatic Alpaca-at-boot is not implemented.

## Stock restoration

For a session change, disconnect NINA and choose **Use DWARFLAB app**. Emergency
restoration from the root maintenance connection uses the versioned helper:

```sh
sh /userdata/openmini/modes-COMMIT/restore.sh --check
sh /userdata/openmini/modes-COMMIT/restore.sh
```

After activation, `/userdata/nina-restore-stock.sh` points to that restorer. It
restores original startup and joins the controller before starting stock. A failed
identity, idle or cleanup check requires inspection. Preserve official Bilbo and
independent recovery access.

The versioned `reboot.sh --execute` uses the Mini's power controller after joined
shutdown. Linux reboot is not a supported restart path for this device.
