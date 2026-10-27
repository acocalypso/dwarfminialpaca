# Stock Mini installer (firmware 1.1.4.19)

This is an **experimental, not yet device-installation-validated** add-on kit for
a stock DWARF Mini running official **1.1.4.19**. No pre-existing Telnet or root
SSH login is needed for uploading. Python 3.10+ on a Windows, macOS or Linux
computer is sufficient; the upload tool uses only the standard library.

The installer adds the native Alpaca executable, browser, mode/network helpers,
original startup copy and shutdown hook. It changes `/userdata/run.sh` to start
the mode controller at boot. **Stock remains the default operating mode.** The
controller starts the original Bilbo, and the browser lets you select Alpaca.
Official Bilbo, its updater, Wi-Fi credentials, camera tuning, MCU firmware,
bootloader, kernel and calibration files are not replaced. No Telnet daemon,
user account, SSH key or password is installed.

The startup launcher checks the pinned official application and required add-on
files before launching the controller. Missing/mismatched files fall back to
starting the official application. This does not guarantee recovery from every
interrupted vendor update or hardware/storage fault.

## Current support

Camera, mount, filters, CPU temperature, site/time input and EQ/AltAz selection
come from the current native runtime. Hardware acceptance on 1.1.4.19 is still
pending. **Focuser movement is not implemented**, even if your unit has a working
focuser. This installer omits the mechanically damaged development unit's
read-only focuser provider. A healthy focuser is not a reason to enable that
provider or to guess its motion protocol.

The official 1.1.4.19 archive changes `mcu/motor.bin` compared with 1.1.4.4.
An unchanged inner updater does not prove unchanged motor protocol or behavior.
The configured direction bits and native movement must therefore be validated
on this firmware before this kit is offered as a supported release to other users.

## Files

- `mini-alpaca-install.zip`: additive vendor-updater package.
- `mini-alpaca-remove.zip`: original startup and inactive custom shutdown hook.
- `stock_update.py`, `mini_mode.py`: portable upload helper, without dependencies.
- `package.json`, `SHA256SUMS`: baseline, payload/target list and checksums.
- `source.tar.gz`, `LICENSE`: corresponding project source and license.

Neither package contains the manufacturer's Bilbo executable. Obtain the
official firmware separately from
[DWARFLAB's download page](https://www.dwarflab.com/gb/pages/dwarflab-app-firmware-download).
The builder pins its full ZIP SHA-256 to
`40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05`.

## Version ledger: read before uploading

The inspected vendor HTTP upload path requires a numeric `newVersion` greater
than the current **factory/update ledger**, and advances that ledger even for an
application-only package. The displayed application version alone may differ
from the ledger after a prior custom update. The helper therefore requires an
explicit `--current-version` and `--new-version`; it never guesses a new release
number or silently resets the ledger.

For a genuinely untouched 1.1.4.19 device, `1.1.4.20` is an example transport
version for installing this add-on; it is **not an official DWARFLAB release**.
Removing through the same HTTP path would then require a greater version, for
example `1.1.4.21`. These numbers can prevent official same/lower-version updates
from being admitted later. Neither package promises to restore the original
factory ledger, although stock application bytes remain untouched throughout.
Do not proceed if exact factory-version restoration is required. A separately
validated ledger-restoration path is still needed for that guarantee.

## Install

1. Verify this is a Mini on official 1.1.4.19, with sufficient battery and stable
   power. Keep it idle and disconnect the DWARFLAB app and astronomy clients.
   Use the Mini's actual LAN address. When testing USB networking, connect only
   one Mini at a time: different units may share `10.10.10.1`.
2. Extract the kit into a new directory. Preview the upload:

   ```sh
   python stock_update.py upload --kit . --host 192.168.178.90 \
     --current-version 1.1.4.19 --new-version 1.1.4.20
   ```

   This performs a read-only application-version query, verifies the local
   package, and prints the intended request. It uploads nothing.
3. After reviewing the ledger implications, repeat with `--execute` to POST to
   the stock `/uploadFirmwareDiff` endpoint. Do not retry automatically after a
   timeout: the device may have accepted the package despite a lost response.
   An HTTP success code is not proof that every installed file is correct.
4. Wait for update completion in the official application. Only after it has
   finished, power the Mini off and on. The startup change takes effect on the
   next boot. Do not use a plain Linux `reboot` command.
5. Confirm the DWARFLAB app still connects. Open `http://DEVICE_IP:11112/`.
   Disconnect the app, confirm idle in the browser and enable Alpaca. Connect
   NINA on port **11111**. Discovery uses UDP **32227**.

For EQ, physically set up the Mini first, select the correct celestial pole
while in stock mode, then enable Alpaca. Verify directions with short manual
movements before a large slew. Coordinate slews need site/time and a known
pointing sync. Physical EQ/TPPA acceptance is pending.

## Return to stock / remove the add-on

For ordinary use, choose **Use DWARFLAB app** in the browser. This keeps the
add-on installed and its browser available, with official Bilbo running.

For startup removal, first return to stock and leave all devices idle. Preview
and then explicitly execute the removal package, using the actual current
ledger and a greater transport version:

```sh
python stock_update.py upload --kit . --action remove --host DEVICE_IP \
  --current-version 1.1.4.20 --new-version 1.1.4.21
```

Add `--execute` only when ready to upload. Wait for completion before powering
off/on. The next boot uses the original startup; the custom browser will be
absent. Inert add-on files remain on storage. The factory update ledger remains
advanced as explained above. If the application or network is unavailable, HTTP
removal cannot work; USB networking is an alternate route, not a guaranteed root
shell or independently validated stock-device recovery procedure.

## Build a kit from source

Build the three uClibc executables as described in [BUILD.md](BUILD.md), then:

```sh
python tools/stock_update.py build \
  --official-archive /path/to/dwarf_mini_upgrade_firmware_v1.1.4.19.zip \
  --binary-directory build/uclibc --output artifacts/mini-stock-kit \
  --directions 0,0 --mount-mode altaz
```

The output must be a new directory. Direction bits are physical wiring
configuration, carried explicitly in the package; this is not per-unit optical
or polar calibration. The builder verifies the official archive/startup/Bilbo/
updater hashes and refuses a musl camera build. Package creation never contacts
or changes a Mini.
