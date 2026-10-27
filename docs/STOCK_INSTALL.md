# Stock Mini installer (firmware 1.1.4.19)

This add-on targets a stock DWARF Mini running official **1.1.4.19**.
Its HTTP install, startup, native camera/mount/filter operation and HTTP removal
were validated on the development Mini upgraded to that baseline, including
repeated installed boots and restoration of the original stock startup. Installation
on a separate, previously unmodified 1.1.4.19 Mini also passed: stock startup,
stock-to-Alpaca handoff, physical camera connection, Bayer metadata and CPU
temperature. The return to stock on that unit failed with `network_failed`,
including a retry; USB/browser access remained available. A power cycle and
network-cleanup diagnosis are required before calling its round trip validated.
A normal power cycle recovered stock mode, its official HTTP API and Wi-Fi;
the handoff defect remains unvalidated on hardware. A diagnostic build identified
`unrecorded_udhcpd` after shutdown. The captured vendor DHCP server writes its
PID file before and after daemonization; a local reproduction confirmed that
recording the first PID loses the daemon. Startup now waits for launcher exit
and the final daemon PID; local cleanup tests pass. On the second Mini, live
startup instead reached `dhcp_identity_timeout`, followed by `unrecorded_udhcpd`
and `recovery_failed`. The captured development-unit binary and local
reproduction are insufficient to establish this unit's DHCP behavior. The read-only snapshot then confirmed a live `/userdata/bin/udhcpd` daemon
with its final PID in `server.pid`, its own session ID, and no ownership record.
The candidate startup now validates that daemon executable and session identity
directly, rather than requiring launcher exit. Local startup/cleanup tests pass;
this revised condition also failed live acceptance with `dhcp_identity_timeout`
and `recovery_failed`. Further candidate installations are paused pending an
execution trace on the development Mini with existing root access.
Movement, image capture and removal on that second unit have not yet been tested. No pre-existing Telnet or root SSH login is needed for uploading. Python 3.10+ on a Windows, macOS or Linux
computer is sufficient; the upload tool uses only the standard library.

The installer adds the native Alpaca executable, browser, mode/network helpers,
original startup copy and shutdown hook. It changes `/userdata/run.sh` to start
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

## Current support

Camera, mount, filters, CPU temperature, site/time input and EQ/AltAz selection
come from the current native runtime. Camera exposure/ImageBytes, CPU temperature,
site/time input, short manual movements on both axes and optical Dark/Astro
filter response passed on 1.1.4.19. On-sky slew accuracy and EQ/TPPA remain
unverified. **Focuser movement is not implemented**, even if your unit has a working
focuser. This installer omits the mechanically damaged development unit's
read-only focuser provider. A healthy focuser is not a reason to enable that
provider or to guess its motion protocol.

The official 1.1.4.19 archive changes `mcu/motor.bin` compared with 1.1.4.4.
An unchanged inner updater does not prove unchanged motor protocol or behavior.
The configured direction bits and short native movements were validated on the
development unit after that update. This does not establish every MCU command
or per-unit calibration.

## Files

- `mini-alpaca-install.zip`: additive vendor-updater package.
- `mini-alpaca-remove.zip`: original startup and inactive custom shutdown hook.
- `stock_update.py`, `mini_mode.py`: portable upload helper, without dependencies.
- `package.json`, `SHA256SUMS`: baseline, payload/target list and checksums.
- `source.tar.gz`, `LICENSE`: corresponding project source and license.

Both packages carry the unmodified official firmware ZIP to restore the
full-update cache after the vendor deletes its previous package. The nested
archive retains its manufacturer and third-party licenses; it is not covered
by this project's GPL license. The builder obtains that archive separately from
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

The kit uses exactly **1.1.4.19 -> 1.1.4.20** as its transport transition.
1.1.4.20 here is a package transport value, not an official DWARFLAB release.
At the next boot, a helper verifies the official Bilbo hash and accepts only the
exact 1.1.4.19 or 1.1.4.20 ledger values. It restores the byte-identical official full ZIP to the vendor update cache
(needed by subsequent differential updates), then restores the pinned official
1.1.4.19 ledger using a synchronized temporary file and rename. It refuses other
versions rather than overwriting a later official update.

Installation and removal both require the same 19 -> 20 transition. Finish the
post-update boot before attempting the next upload. A removal package installs
a one-shot startup helper that restores the ledger and the exact original
startup script before running stock. An interrupted or failed first boot can
leave the temporary transport ledger in place; do not guess a higher number to
retry. Inspect or recover that state first. Displayed application version alone
does not independently prove that ledger restoration completed.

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
and then explicitly execute the removal package, after confirming the previous post-update boot completed:

```sh
python stock_update.py upload --kit . --action remove --host DEVICE_IP \
  --current-version 1.1.4.19 --new-version 1.1.4.20
```

Add `--execute` only when ready to upload. Wait for completion before powering
off/on. The next boot restores the original startup and 1.1.4.19 ledger; the custom
browser will be absent. Inert add-on files remain on storage. If the application or network is unavailable, HTTP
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
waiting for USB passed local tests. Installation on the second Mini remains
pending until the first live Telnet connection is verified.
