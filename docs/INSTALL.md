# Stock Mini installer (official firmware 1.1.4.19 and 1.1.5.19)

Each kit targets exactly one official DWARF Mini firmware. Use the kit whose
baseline equals the firmware on your Mini; the builder, the upload helper and
the device refuse any other combination.

| Official firmware | Support level | Transport upload | Alpaca switching in the default kit |
|---|---|---|---|
| 1.1.4.19 | verified on hardware | 1.1.4.19 -> 1.1.4.20 | enabled |
| 1.1.5.19 | verified on hardware | 1.1.5.19 -> 1.1.5.20 | enabled |
| 1.1.4.4 | maintenance only (existing installs) | none | no new kit |

The registry is [tools/firmware_baselines.py](../tools/firmware_baselines.py);
`python tools/firmware_baselines.py list` prints it. A firmware added to the
registry starts as `unverified`: its default kit restores the management page
and keeps Alpaca switching disabled, and a kit built with
`--allow-unverified-firmware` is a **hardware-validation kit** that enables it
for testing. What changed in 1.1.5.19, and its hardware results, are in
[FIRMWARE-1.1.5.19.md](FIRMWARE-1.1.5.19.md).

## Results on 1.1.4.19

HTTP installation, startup, native camera/mount/filter operation and HTTP removal
were validated on the development Mini upgraded to that baseline, including
repeated installed boots and restoration of the original stock startup.

On a separate, previously unmodified Mini, installation, stock startup,
stock/Alpaca round trips, physical camera connection, Bayer metadata and CPU
temperature passed. USB Telnet support also survived a power-controller reboot.
Native focuser movement, Halt, position feedback and reconnect also passed on
that second unit, including a short move and return through NINA 3.2.
Mount movement, image capture and removal on that second unit have not been tested.
No pre-existing root login is needed for uploading. Python 3.10+ is sufficient;
the upload tool uses only the standard library.

The vendor DHCP server can take longer than three seconds to daemonize; about
six seconds was observed on the second Mini. Startup waits up to 30 seconds for
the final daemon and the controller allows 60 seconds for network readiness.
Cleanup retains the launcher's identity and can recover a late daemon only when
its executable, session identity and private configuration path match this
network owner. Unidentified network processes still block the handoff.

An application that is still starting after the initial readiness checks keeps
exclusive ownership. The browser reports `starting` while the controller checks
that same process for readiness; it does not launch a competing application.
After the startup deadline, an unready application reports `start_failed`.
If it later becomes healthy with the same process identity and pinned binary,
the browser returns to `ready`. Errors from a failed transition's fallback are
retained so a healthy fallback is not mistaken for the requested mode.
Shutdown waits for the matching successful cleanup record. Retrying a completed
stop succeeds only when that controller is gone and its PID file and lock have
been removed; failed cleanup or a new controller still blocks it.

The installer adds the native Alpaca executable, browser, mode/network helpers,
original startup copy, shutdown hook and the management service hook
`/etc/init.d/S20openmini-manager`. It changes `/userdata/run.sh` to start
the mode controller at boot. **Stock remains the default operating mode.** The
controller starts the original Bilbo, and the browser lets you select Alpaca.
Official Bilbo, its updater, Wi-Fi credentials, camera tuning, MCU firmware,
bootloader, kernel and calibration files are not replaced. The default kit adds
no Telnet service, user account, SSH key or password. An explicit support build
can enable the USB-address Telnet service described below.

The startup launcher checks the pinned official application and required add-on
files before launching the controller. Missing/mismatched files fall back to
starting the official application. This does not guarantee recovery from every
interrupted vendor update or hardware/storage fault.

## Management page and official firmware updates

The browser page on port **11112** belongs to a separate management service,
not to the mode controller. Its init hook `S20openmini-manager` runs at every
boot after `/userdata` is mounted and before the vendor's `S21appinit`. An
official update that rewrites `/userdata/run.sh` therefore removes the Alpaca
startup, but the page keeps running and reports what happened.

The management service only starts the page and reads status. It never starts,
stops or replaces Bilbo, never touches the network and never changes files.
Exactly one hardware owner remains: the mode controller when the add-on startup
is intact, otherwise the official startup's own Bilbo.

The page shows a compatibility banner and a **Device status** panel:

| Field | Meaning |
|---|---|
| Firmware | ledger version and the firmware identified from Bilbo's MD5 |
| Compatibility | `verified`, `unverified`, `unsupported` (unknown Bilbo), `kit_mismatch` (known firmware, other kit), `integrity_failed` |
| Add-on | kit baseline and release |
| Startup hook | `installed`, `missing` (official startup restored), `unknown` |
| Mode controller | `running` / `stopped` |
| Hardware owner | `stock`, `alpaca`, `none`, `multiple` |
| Integrity | `ok` or the failed checks (`ledger`, `run_sh`, `updater`, `candidate`, `bundle`) |
| Action | `none`, `reinstall` (same firmware: upload the kit again), `install_for_firmware` (use the kit for the detected firmware), `await_release` (unknown firmware: wait for a new kit), `inspect` |

The same data is `GET /diagnostics` (fixed keys, no credentials or network
configuration). Alpaca switching is refused (HTTP 409) unless the controller is
running, the firmware is verified (or the kit is a validation kit), integrity
is intact and exactly one owner exists. Wi-Fi join and scan need the controller
and are refused without it.

### After an official firmware update

1. Leave the official update in place. Never reinstall an older firmware to
   get Alpaca back; the kits never downgrade.
2. Diagnose read-only. This needs a shell on the Mini: the optional USB Telnet
   support service (`--transport telnet`, default host `10.10.10.1`) or a
   working SSH key in `.local/device.json` (`--transport ssh`):

   ```sh
   python mini_recover.py --transport telnet diagnose
   ```

   It reads the ledger, MD5s, startup state, hooks, bundles, cache, free space
   and owners, and recommends an action. It changes nothing on the device.
   Without a shell, use the version shown in the DWARFLAB app and, if the
   management page still answers, `GET /diagnostics`.
3. If it recommends `install_kit`, check the kit for that firmware:

   ```sh
   python mini_recover.py --transport telnet plan --kit DIR --wifi-host DEVICE_IP
   ```

   This checks baseline, free space and an already present bundle, and prints
   the upload preview and the `--execute` command. Then follow **Install**.

A new kit installs into a new versioned directory. Older bundles, the restore
script, `site.settings`, recovery directories and the USB Telnet service are
kept. A previous bundle is not reactivated: its pinned Bilbo no longer matches.

## Current support

Camera, mount, filters, CPU temperature, site/time input and EQ/AltAz selection
come from the current native runtime. Camera exposure/ImageBytes, CPU temperature,
site/time input, short manual movements on both axes and optical Dark/Astro
filter response passed on 1.1.4.19. On-sky slew accuracy and EQ/TPPA remain
unverified. Healthy units can opt into native absolute focuser movement with
`--focuser-motion` when building the kit. Without that flag, this installer omits
the physical focuser provider. Do not enable motion on a damaged unit. Local
fault/lifecycle tests and short hardware moves in both directions passed.
An interrupted move stopped before its target, and reconnect preserved the
measured position. Full-range travel and an image-based autofocus curve remain
unverified.

The official 1.1.4.19 archive changes `mcu/motor.bin` compared with 1.1.4.4.
An unchanged inner updater does not prove unchanged motor protocol or behavior.
The configured direction bits and short native movements were validated on the
development unit after that update. This does not establish every MCU command
or per-unit calibration.

## Files

- `mini-alpaca-install.zip`: additive vendor-updater package.
- `mini-alpaca-remove.zip`: original startup and inactive custom shutdown hook.
- `stock_update.py`, `mini_mode.py`, `firmware_baselines.py`: portable upload
  helper and firmware registry, without dependencies.
- `mini_recover.py`: read-only diagnosis and upload planning.
- `package.json`, `SHA256SUMS`: baseline, payload/target list and checksums.
- `source.tar.gz`, `LICENSE`: corresponding project source and license.

Both packages carry the unmodified official firmware ZIP to restore the
full-update cache after the vendor deletes its previous package. The nested
archive retains its manufacturer and third-party licenses; it is not covered
by this project's GPL license. The builder obtains that archive separately from
[DWARFLAB's download page](https://www.dwarflab.com/gb/pages/dwarflab-app-firmware-download)
and pins its SHA-256 from the registry (`python tools/firmware_baselines.py sha256 VERSION`).

## Version ledger: read before uploading

The vendor HTTP upload path requires a numeric `newVersion` strictly greater
than the **factory ledger** `/userdata/config/factory/firmware_version.json`,
and Bilbo writes `newVersion` into that ledger even for an application-only
package. This was verified on hardware for 1.1.4.19 and by decompiling both
Bilbo builds for 1.1.5.19 (same check, same write-back; see
[FIRMWARE-1.1.5.19.md](FIRMWARE-1.1.5.19.md#upload-handler-static-analysis)).
The displayed application version can differ from the ledger after a custom
update. The helper therefore requires an explicit `--current-version` and
`--new-version`; it never guesses a release number or silently resets the ledger.

Each kit uses exactly one transport transition, from the registry:
**1.1.4.19 -> 1.1.4.20** or **1.1.5.19 -> 1.1.5.20**. The `.20` value is a
package transport value, not an official DWARFLAB release. At the next boot a
helper verifies the official Bilbo hash and accepts only the exact baseline or
transport ledger. It restores the byte-identical official full ZIP to the vendor
update cache (needed by later differential updates) when it is missing or
different, then restores the official baseline ledger with a synchronized
temporary file and rename. Any other ledger, for example a later official
update, is left untouched.

Installation and removal both use the same transition. Finish the post-update
boot before attempting the next upload. A removal package installs a one-shot
startup helper that restores the ledger and the exact original startup script
before running stock. An interrupted or failed first boot can leave the
temporary transport ledger in place; do not guess a higher number to retry.
Inspect it first (`mini_recover.py diagnose` reports `inspect_ledger`).

## Install

1. Verify that the Mini runs the official firmware of this kit
   (`package.json` `baseline`), with sufficient battery and stable power. Keep it idle and disconnect the DWARFLAB app and astronomy clients.
   Replace the documentation-only address `192.0.2.10` in the example with the Mini's actual LAN address. When testing USB networking, connect only
   one Mini at a time: different units may share `10.10.10.1`.
2. Extract the kit into a new directory. Preview the upload:

   ```sh
   python stock_update.py upload --kit . --host 192.0.2.10 \
     --current-version 1.1.5.19 --new-version 1.1.5.20
   ```

   For a 1.1.4.19 kit use `--current-version 1.1.4.19 --new-version 1.1.4.20`.

   This performs a read-only application-version query, verifies the local
   package, and prints the intended request. It uploads nothing.
3. After reviewing the ledger implications, repeat with `--execute` to POST to
   the stock `/uploadFirmwareDiff` endpoint. Do not retry automatically after a
   timeout: the device may have accepted the package despite a lost response.
   An HTTP success code is not proof that every installed file is correct.
4. Wait for update completion in the official application. Only after it has
   finished, power the Mini off and on. The startup change takes effect on the
   next boot. Do not use a plain Linux `reboot` command.
5. Confirm the DWARFLAB app still connects. Open `http://DEVICE_IP:11112/` and
   check **Device status**. Disconnect the app, confirm idle in the browser and
   enable Alpaca (not offered by a default kit on unverified firmware). Connect
   NINA on port **11111**. Discovery uses UDP **32227**.

For EQ, physically set up the Mini first, select the correct celestial pole
while in stock mode, then enable Alpaca. Verify directions with short manual
movements before a large slew. Coordinate slews need site/time and a known
pointing sync. Physical EQ/TPPA acceptance is pending.

## Return to stock / remove the add-on

For ordinary use, choose **Use DWARFLAB app** in the browser. This keeps the
add-on installed and its browser available, with official Bilbo running.

For startup removal, first return to stock and leave all devices idle. Preview
and then explicitly execute the removal package, after confirming the previous post-update boot completed:

```sh
python stock_update.py upload --kit . --action remove --host DEVICE_IP \
  --current-version BASELINE --new-version TRANSPORT
```

Add `--execute` only when ready to upload. Wait for completion before powering
off/on. The next boot restores the original startup and baseline ledger; the
management hook becomes an inert stub and the custom browser will be absent. Inert add-on files remain on storage. If the application or network is unavailable, HTTP
removal cannot work; USB networking is an alternate route, not a guaranteed root
shell or independently validated stock-device recovery procedure.

## Build a kit from source

New to firmware builds? Start with the
[step-by-step build guide](BUILD.md#create-the-flashable-zip-step-by-step).
It covers every prerequisite and the complete package-generation process.

Build the three uClibc executables as described in [BUILD.md](BUILD.md), then:

```sh
python tools/stock_update.py build \
  --official-archive /path/to/dwarf_mini_upgrade_firmware_v1.1.5.19.zip \
  --binary-directory build/uclibc --output artifacts/mini-stock-kit \
  --directions 0,0 --mount-mode altaz --release v0.3.0
```

The baseline is identified from the archive SHA-256 (`--baseline` makes it
explicit). Add `--allow-unverified-firmware` only for a hardware-validation kit.

The output must be a new directory. Direction bits are physical wiring
configuration, carried explicitly in the package; this is not per-unit optical
or polar calibration. The ZIP includes explicit directory entries and parent-directory seed files,
which the vendor extractor requires. The builder verifies the official archive/startup/Bilbo/
updater hashes and refuses a musl camera build. Package creation never contacts
or changes a Mini.

## Network handoff diagnosis

`GET http://DEVICE_IP:11112/mode` includes `network_detail` in diagnostic builds.
It reports a fixed service identifier when managed network shutdown times out
or an unrecorded network owner remains. It does not expose Wi-Fi configuration
or daemon arguments. `none` means no specific network-stop failure was recorded;
it is not proof that every network operation succeeded.

On Windows, configure the USB adapter from Administrator PowerShell. Replace
`Ethernet 2` with the connected Mini adapter name:

```powershell
netsh interface ipv4 set address name="Ethernet 2" source=static address=10.10.10.2 mask=255.255.255.0 gateway=none store=persistent
```

The PC uses `10.10.10.2`; the Mini is `10.10.10.1`. Confirm the saved address with
`Get-NetIPAddress -InterfaceAlias "Ethernet 2" -AddressFamily IPv4 -PolicyStore PersistentStore`.

`GET /network-diagnostics` in support builds returns fixed DHCP PID records and
live `udhcpd` process IDs, process statistics and executable paths. Byte fields
use hexadecimal encoding to retain exact contents. Wi-Fi configuration, passwords
and process command lines are excluded. This endpoint performs no actions and
adds no remote shell or login credential.

## Optional USB Telnet support

Use `--usb-telnet` with the build command only when root troubleshooting access
is wanted. This starts the existing BusyBox Telnet applet on **10.10.10.1:4444**
with an unauthenticated root shell. It binds the USB address instead of listening
on all addresses. No password, account or SSH key is changed. The init service
waits independently for the USB address; it does not depend on Alpaca or Wi-Fi.
Its process ownership is checked before stopping it.

After the support package is uploaded and the Mini power-cycled, use MobaXterm
**Telnet**, host `10.10.10.1`, port `4444`. The PC must have `10.10.10.2/24`.

The ordinary `--action remove` preserves this support service. The support kit
also contains `mini-alpaca-remove-with-support.zip`: upload using
`--action remove-with-support` from stock mode to restore stock startup and
disable Telnet at the next boot. This leaves an inert init stub. Neither removal
mode disables any separately installed SSH or Telnet service.

The captured Mini BusyBox was checked under emulation for foreground operation,
custom port and address binding. Supervisor start/stop, duplicate start and
waiting for USB passed local tests. Root Telnet access was verified on the
second Mini over USB, remained available across mode handoffs and returned after
a power-controller reboot. Port 4444 refused connections on its Wi-Fi address.
