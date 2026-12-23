# DWARF Mini Alpaca: hands-on guide

This walkthrough takes you from an unmodified DWARF Mini to a working Alpaca connection in N.I.N.A. (NINA). The Mini runs the Alpaca server itself; you do not need a separate DwarfAlp installation or a computer running an Alpaca bridge.

The screenshots were taken on a real DWARF Mini running official firmware **1.1.5.19**, Alpaca **0.2.4** and NINA **3.2**. Both operating modes and all five Alpaca devices were checked. The add-on was already installed on this unit, so the installation commands below come from the verified [installer documentation](INSTALL.md); the actual firmware upload was not repeated for these screenshots.

Device identifiers, local network addresses and observing-site information have been removed from the screenshots. The address `192.0.2.10` in the examples is reserved for documentation: replace it everywhere with your own Mini's current IP address.

> **Before you begin:** This is an independent, unofficial project. Installing an add-on through the vendor's firmware updater carries risk. Read [INSTALL.md](INSTALL.md) before uploading anything, use a matching kit, and keep the removal package.

## 1. Prepare the Mini and download the kit

You will need:

- A DWARF Mini running official firmware **1.1.4.19** or **1.1.5.19**. Check the version in the DWARFLAB app before downloading anything.
- A charged battery and stable power throughout installation.
- A computer on the same local network as your Mini, with its IP address available (for example from your router's device list).
- Python 3.10 or later for the installation helper. No extra Python packages or existing root access are required.
- NINA on Windows for the connection steps later in this guide.

Stop any capture, recording, tracking or motor movement, then disconnect the DWARFLAB app and other astronomy clients.

Go to the project's [Releases page](https://github.com/acocalypso/dwarfminialpaca/releases) and download the kit matching the official firmware on your Mini:

| Official firmware | Kit filename pattern | Temporary upload version |
| --- | --- | --- |
| 1.1.4.19 | `dwarf-mini-alpaca-kit-<version>-fw1.1.4.19.zip` | 1.1.4.20 |
| 1.1.5.19 | `dwarf-mini-alpaca-kit-<version>-fw1.1.5.19.zip` | 1.1.5.20 |

Choose the standard kit for a healthy focuser; use the corresponding `-focuser-readonly` kit if the focuser must not be driven. Do not install a kit for another model or firmware version. For a firmware version that is not supported, wait for a matching verified release rather than downgrading.

Extract the entire kit into a new folder. It contains, among other files:

- `mini-alpaca-install.zip` — the package sent to the Mini.
- `mini-alpaca-remove.zip` — the package for restoring the original startup.
- `stock_update.py` — the uploader.
- `package.json`, `SHA256SUMS`, `INSTALL.md` — package details, checksums and instructions.

Keep the extracted files together; there is no need to extract the inner install ZIP. If you prefer to build the kit yourself, see [BUILD.md](BUILD.md).

## 2. Install ("flash") the Alpaca add-on

This is an additive update, not a replacement of the full DWARFLAB firmware. It goes through the stock updater and leaves the original application, kernel, bootloader, camera calibration and MCU firmware in place. The normal DWARFLAB operating mode remains the default at boot.

### Preview the upload

Open PowerShell or a terminal in the extracted kit folder. On Windows, check that Python is available:

```powershell
python --version
```

If you installed Python with the Windows launcher, you can use `py -3` in place of `python` throughout this guide; on Linux/macOS, use `python3` if needed.

For a Mini on official **1.1.5.19**:

```sh
python stock_update.py upload --kit . --host 192.0.2.10 --current-version 1.1.5.19 --new-version 1.1.5.20
```

Replace the example address with the actual address of your Mini. For **1.1.4.19**, the corresponding command is:

```sh
python stock_update.py upload --kit . --host 192.0.2.10 --current-version 1.1.4.19 --new-version 1.1.4.20
```

Without `--execute`, the helper queries the application version, validates the local package and prints the intended upload. It does not send an update. Check that the selected kit, detected firmware and target address are correct.

### Send the package

After reviewing the preview, repeat the matching command with `--execute`. For 1.1.5.19:

```sh
python stock_update.py upload --kit . --host 192.0.2.10 --current-version 1.1.5.19 --new-version 1.1.5.20 --execute
```

For 1.1.4.19:

```sh
python stock_update.py upload --kit . --host 192.0.2.10 --current-version 1.1.4.19 --new-version 1.1.4.20 --execute
```

The `.20` version is only a transport number required by the vendor updater. It is not a newer official firmware release. During the next successful boot the add-on restores the original `.19` version in the firmware ledger and the official update cache.

Wait for the update to finish in the official application. **Do not interrupt the update.** Once it has completed, physically power the Mini off and on; do not use a plain Linux `reboot` command.

If the upload times out, do not immediately retry or invent a higher version number. The Mini may have received the package even if the response was lost. Follow the [version ledger and recovery instructions](INSTALL.md#version-ledger-read-before-uploading).

After the power cycle, confirm that the original DWARFLAB app still connects. Then stop any activity and disconnect the app again.

## 3. Open the Mini's setup page

With your computer on the same network, open the following address in a browser, substituting your actual Mini IP:

```text
http://192.0.2.10:11112/
```

The setup page runs directly on the telescope. The operating mode should initially be **DWARFLAB app**, with the status **Ready**.

![DWARFLAB mode and device status on the Mini setup page](images/hands-on/01-stock-and-device-status.jpg)

Open **Device status** to check the installation:

| Item | Expected result for a verified kit |
| --- | --- |
| Firmware | Matches the official version on the telescope |
| Compatibility | Verified for Alpaca |
| Alpaca add-on | Installed version and matching firmware baseline |
| Startup hook | Alpaca startup selector active |
| Mode controller | Running |
| Hardware owner | DWARFLAB app (official software) |
| Integrity checks | All checks passed |
| Required action | None |

Do not force a mode switch if the page reports an unsupported firmware, an integrity problem or a required action. See [management page and firmware updates](INSTALL.md#management-page-and-official-firmware-updates).

## 4. Switch from DWARFLAB to Alpaca

The original DWARFLAB app and the Alpaca runtime cannot control the telescope at the same time. To hand control over to Alpaca:

1. Under **Mount setup**, select the geometry that matches your physical setup:
   - **Alt/Az — level base** for normal horizontal use.
   - **EQ — northern celestial pole** or **EQ — southern celestial pole** if you have physically polar-aligned the primary rotation axis at the corresponding pole. The setting does not physically align the Mini.
2. Make sure the DWARFLAB app is disconnected and the telescope is idle.
3. Tick the confirmation checkbox.
4. Click **Enable Alpaca**.

![Idle confirmation selected, with Enable Alpaca available](images/hands-on/02-confirm-idle.jpg)

The mode change can restart Wi-Fi and the Mini's hotspot. If the browser loses its connection, reconnect your computer to the relevant network and reopen the page. A changed DHCP lease may also mean a new IP address.

Wait until the page displays **Alpaca for NINA** and **Ready**. Open **Device status** again and verify that the hardware owner is now **Alpaca runtime**.

![Alpaca ready and all device integrity checks passed](images/hands-on/03-alpaca-ready.jpg)

The Mini is now ready to serve Alpaca clients. Mount geometry is locked while Alpaca is active; return to DWARFLAB mode to change it, then reconnect the devices.

## 5. Other functions of the setup page

### Wi-Fi network setup

The page can also help connect the telescope to your observing network. With the mode controller running, use the Wi-Fi section in Alpaca mode:

1. Click **Scan networks** to look for nearby Wi-Fi networks.
2. Select your network or enter its SSID manually.
3. Enter the network password, or select the open-network option if the network really has no password. WPA/WPA2 Personal networks are supported.
4. Click **Connect to Wi-Fi** and allow the network transition to finish.

![Wi-Fi scan and connection controls with empty network and password fields](images/hands-on/04-wifi-settings.jpg)

If joining fails, the previous Wi-Fi settings are restored automatically. After a successful join, make sure your computer is connected to that network and use the Mini's new LAN address. Use the original app for its stock-mode network configuration; avoid publishing screenshots containing Wi-Fi names or passwords.

The page also provides read-only device diagnostics and a shortcut to switch back to the official DWARFLAB application. It is not a full imaging application: exposures, telescope control and sequencing happen in the Alpaca client.

### Ports and alternate access

| Service | Protocol | Port |
| --- | --- | --- |
| Browser setup and device status | HTTP over TCP | 11112 |
| ASCOM Alpaca API | HTTP over TCP | 11111 |
| Alpaca device discovery | UDP | 32227 |

If the Mini's LAN address is unavailable, you can try its hotspot setup address, `http://192.168.88.1:11112/`, while connected directly to the Mini's hotspot. The USB networking address is `http://10.10.10.1:11112/` when the computer's USB network adapter is configured as `10.10.10.2/24`. See [network handoff diagnosis](INSTALL.md#network-handoff-diagnosis). Keep the setup page and unauthenticated Alpaca API on a trusted local network; do not forward these ports to the Internet.

## 6. Discover the Mini in NINA

Open NINA on a Windows computer connected to the same network as the Mini. It is helpful to use a separate equipment profile for this telescope.

1. Open **Equipment**, then **Camera**.
2. Click the circular-arrow **Scan for devices** button next to the device selector.
3. Open the device dropdown and look for the **ASCOM Alpaca** group.

![NINA device discovery showing both Mini Alpaca cameras](images/hands-on/05-nina-discovery.jpg)

The five devices are available under the appropriate equipment categories:

| NINA equipment | Discovered name pattern | Device number |
| --- | --- | --- |
| Camera (telephoto) | `Dwarf_mini_camera_[ID]` | 0 |
| Camera (wide angle) | `Dwarf_mini_wide_camera_[ID]` | 1 |
| Filter Wheel | `Dwarf_mini_filterwheel_[ID]` | 0 |
| Focuser | `Dwarf_mini_focuser_[ID]` | 0 |
| Mount | `Dwarf_mini_mount_[ID]` | 0 |

NINA appends the IP address and device number to the display name. The actual ID suffix is specific to each Mini; the screenshots use `[ID]` and `[IP]` instead.

Select the device entry belonging to your Mini and click the power-symbol **Connect** button in each equipment panel. If the list is empty, scan again from the appropriate panel and check the [troubleshooting steps](#9-troubleshooting).

### Connect the telephoto camera

In **Equipment > Camera**, select the `Dwarf_mini_camera` entry (device **#0**) and click Connect.

![Connected IMX662 telephoto camera in NINA](images/hands-on/06-nina-tele-camera.jpg)

A successful connection shows the camera state as **Idle** and reports its sensor details. On the tested Mini:

- Sensor: Sony IMX662, 1920 × 1080 pixels at 2.90 µm.
- RAW format: 12-bit RGGB Bayer data stored in 16-bit containers.
- Exposure range: approximately 27 µs to 190 seconds.
- Gain range: 0–240.

The value shown under sensor temperature is the Mini's CPU temperature, not a cooled camera sensor measurement. Cooling control is not available.

### Connect the wide-angle camera

The wide-angle sensor is a separate Alpaca camera. To try it in NINA's main camera slot, disconnect the telephoto camera, select the `Dwarf_mini_wide_camera` entry (device **#1**) and connect it.

![Connected OS02K10 wide-angle camera in NINA](images/hands-on/07-nina-wide-camera.jpg)

The wide camera uses an OS02K10 sensor with 1920 × 1080 pixels at 2.90 µm, exposure times from approximately 14 µs to 30 seconds, and a gain range of 0–2500. Its 12-bit RAW Bayer layout is BGGR: Alpaca reports RGGB with X/Y Bayer offsets of 1/1, which explains the RGGB label in the NINA panel.

NINA has one main imaging camera slot. Disconnect the wide camera and reconnect the telephoto camera if you intend to use the latter for your imaging session.

### Connect the filter wheel

Open **Equipment > Filter Wheel**. Scan if necessary, select the Mini's filter wheel and click Connect.

![Connected Mini filter wheel and its filter list in NINA](images/hands-on/08-nina-filter-wheel.jpg)

NINA lists the available filter positions. The tested profile shows **Astro**, **HO** and **Dark**; displayed names can depend on the profile or driver release. Select the required filter and use **Change** when it is safe to change the filter. The provider reports the commanded position; it is not an independent optical position readout.

### Connect the focuser

Open **Equipment > Focuser**, select the Mini's focuser and connect it.

![Connected physical absolute focuser with position feedback in NINA](images/hands-on/09-nina-focuser.jpg)

On a healthy Mini with the standard kit, NINA receives the actual absolute focus position from the MCU. The tested unit reported position 30 and maximum step/increment 702. It was not moving or settling.

The controls can request a target position or relative steps. Do not drive a damaged focuser. The read-only kit is intended for units where movement must not be commanded. There is no automatic homing; full-range travel and image-based autofocus remain to be validated.

### Connect the mount

Open **Equipment > Mount**, select the Mini's mount and connect it.

![Connected Mini mount showing NINA manual control, with site and pointing information redacted](images/hands-on/10-nina-mount.jpg)

NINA exposes manual direction and coordinate controls. The connection in this example succeeded, with tracking **Stopped**. Connecting does not establish a valid sky pointing reference.

Before commanding a move, ensure the telescope has sufficient clearance. Verify physical geometry and direction with short, controlled manual movements and stop normally between tests. Enter the correct observing site and UTC. Establish the initial reference using a plate-solved field and a successful sync before requesting coordinate slews. NINA has particular initial-sync requirements in Alt/Az mode; follow [First pointing reference in NINA](ALPACA.md#first-pointing-reference-in-nina) rather than slewing to an unsolved coordinate.

On-sky pointing accuracy, EQ polar alignment via TPPA and full autofocus operation are not established by this connection test. The mount's native tracking and pulse-guiding behavior, including NINA Mount Dither, is described in [ALPACA.md](ALPACA.md#mount-and-time). Do not assume that every button displayed by NINA is supported (for example, home/park operations).

## 7. Check the equipment before imaging

The following connections were verified during this walkthrough:

| Device | Connection result |
| --- | --- |
| Telephoto camera (#0) | Connected, Idle; IMX662 sensor information visible |
| Wide-angle camera (#1) | Connected, Idle; OS02K10 sensor information visible |
| Filter wheel | Connected; filter list visible |
| Absolute focuser (standard kit) | Connected; measured position visible |
| Mount | Connected; manual controls visible, tracking stopped |

This was a connection and metadata check, not an on-sky imaging run. No exposure, motor movement, filter change or Wi-Fi reconfiguration was performed for these screenshots. For prior hardware results and known limitations, see [FIRMWARE-1.1.5.19.md](FIRMWARE-1.1.5.19.md) and [ALPACA.md](ALPACA.md).

For an actual imaging session, configure the equipment profile for the selected camera, optics (150 mm focal length for the telephoto camera, 6.7 mm for wide), site and mount geometry. Start with a short exposure from NINA to verify image retrieval and RAW debayering before attempting a sequence. Do not begin automated slews or autofocus until the individual functions have been checked on your own unit.

## 8. Return to the official DWARFLAB app or remove the add-on

To return to normal use, stop captures and tracking, wait for motion to stop, and disconnect the devices in NINA. Open the web setup page on port 11112 and click **Use DWARFLAB app**.

Wait until **DWARFLAB app** and **Ready** are displayed again before connecting the official app. The add-on remains installed, so you can enable Alpaca again later. A normal power cycle also returns the Mini to DWARFLAB mode by default.

To remove the custom startup entirely, return to DWARFLAB mode and use the removal package in the matching kit. For 1.1.5.19, preview the command:

```sh
python stock_update.py upload --kit . --action remove --host 192.0.2.10 --current-version 1.1.5.19 --new-version 1.1.5.20
```

Substitute your Mini's IP and the matching version pair for your baseline. After reviewing the preview, repeat with `--execute`. Wait for the update to complete, then power-cycle. The original startup and official ledger are restored, the custom management page becomes unavailable, and inert add-on files remain on storage. See [removal instructions](INSTALL.md#return-to-stock--remove-the-add-on) for details.

## 9. Troubleshooting

| Symptom | What to check |
| --- | --- |
| No setup page after installation | Check the Mini's current IP and port 11112; confirm the first post-update power cycle completed. |
| The setup page works, but Enable Alpaca is disabled | Check that the app is disconnected, idle confirmation is selected, firmware is verified, and status/integrity checks are healthy. |
| Page disappears during a mode switch or Wi-Fi join | Reconnect to the correct network, check the router for an updated address, or use hotspot/USB networking. |
| NINA does not find the Mini | Confirm Alpaca mode is Ready, rescan, and check that both devices share a local network where UDP discovery on port 32227 is allowed. VPNs or virtual network adapters may interfere. Allow NINA the appropriate local-network firewall access rather than disabling the firewall. |
| Discovery fails but the Mini is reachable | Test `http://192.0.2.10:11111/management/apiversions` using the Mini's real IP. If the client supports manual configuration, specify that IP and port 11111. |
| DWARFLAB app cannot connect | In Alpaca mode this is expected. Disconnect NINA and switch back to DWARFLAB mode. |
| Alpaca has stopped working after an official update | Leave the official update in place. Check Device status and use the new matching verified kit when available. Do not downgrade. |
| Mount connects but cannot slew to coordinates | Check the selected geometry, site and UTC, valid pointing sync and tracking requirements in [ALPACA.md](ALPACA.md#first-pointing-reference-in-nina). |

Further reading: [Installation and recovery](INSTALL.md) · [Alpaca device behavior](ALPACA.md) · [Firmware 1.1.5.19 hardware results](FIRMWARE-1.1.5.19.md) · [Remaining work](BACKLOG.md).
