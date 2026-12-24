# DWARF Mini Alpaca

Native ASCOM Alpaca for the DWARF Mini smart telescope, so astronomy software
such as **NINA** can use its cameras, mount, filters and focuser directly. A
small web page on the telescope switches between the original DWARFLAB app and
Alpaca mode.

An additive package installs through the telescope's own firmware-update path.
The stock DWARFLAB software (`bilbo`) stays installed and is the default at
every boot, and exactly one of the two programs controls the hardware at any
time. Sibling project: DWARF 3 Alpaca (same approach and layout).

> **Independent project, no warranty.** Not affiliated with or endorsed by
> DWARFLAB. Installing it uses an unofficial package. Read the
> [installation guide](docs/INSTALL.md) before uploading, and keep the removal
> package at hand.

## What works

| Alpaca device | Status |
| --- | --- |
| Camera 0: telephoto IMX662 | **Works.** RAW exposures, ImageBytes/JSON transfer, Bayer metadata, CPU temperature as sensor temperature. |
| Camera 1: wide angle | Available as a second Alpaca camera. |
| Telescope (mount) | **Manual control works in NINA** (directions checked on the device). Pointing sync, Alt/Az and EQ coordinate slews, tracking and pulse guiding. EQ mode and NINA Three Point Polar Alignment (TPPA) tested on hardware. |
| Filter wheel | Works (GPIO filter selection; optical Dark/Astro response checked). |
| Focuser | Absolute focuser with motor position feedback in the standard kit; read-only in the `-focuser-readonly` kit. |

The setup page shows the current mode, switches between **DWARFLAB app** and
**Enable Alpaca**, and can scan and join Wi-Fi networks. Details:
[docs/ALPACA.md](docs/ALPACA.md), open work: [docs/BACKLOG.md](docs/BACKLOG.md).

## Requirements

- A DWARF Mini on official firmware **1.1.4.19** or **1.1.5.19** (check in the
  DWARFLAB app), and the kit built for exactly that version. Do not use this on
  another firmware version, a DWARF II or a DWARF 3.
  Both are verified on hardware; see
  [docs/FIRMWARE-1.1.5.19.md](docs/FIRMWARE-1.1.5.19.md) for what changed in 1.1.5.19.
- To install: a computer with **Python 3.10+** on the same network as the Mini.
- To build it yourself (optional): Linux or WSL (x86-64); see [docs/BUILD.md](docs/BUILD.md).

## Get the update kit

**Ready-made:** download `dwarf-mini-alpaca-kit-<version>-fw<firmware>.zip`
from the repository's **Releases** page and extract it. Use the
`-focuser-readonly` kit for a Mini whose focuser must not be driven. The folder
contains the install and remove ZIPs, the upload helper (`stock_update.py`),
`INSTALL.md`, checksums and the corresponding source. Releases are built by
GitHub Actions (`.github/workflows/release.yml`) from a version tag.

**Or build it yourself:** follow [docs/BUILD.md](docs/BUILD.md) (step-by-step,
including Windows/WSL setup and the pinned compiler). Building never contacts
the telescope.

## Install

For an illustrated walkthrough from installing the kit to connecting each device in
NINA, see the [hands-on guide](docs/HANDS-ON.md).

Short version; the [installation guide](docs/INSTALL.md) explains the version
ledger and every check.

1. Mini on the official firmware of the kit, battery charged, DWARFLAB app and astronomy
   clients disconnected.
2. From inside the extracted kit folder, check what would be sent (nothing is
   uploaded without `--execute`):

   ```sh
   python3 stock_update.py upload --kit . --host <MINI-IP> \
       --current-version 1.1.5.19 --new-version 1.1.5.20
   ```

   (1.1.4.19 kit: `--current-version 1.1.4.19 --new-version 1.1.4.20`.)
3. Upload for real by adding `--execute`. The `.20` number is only a transport
   number for the updater; the next boot puts the version back to `.19`.
4. Wait until the update has finished, then **power-cycle** the Mini. Never use
   a Linux `reboot`.
5. Open `http://<MINI-IP>:11112`. It should show **DWARFLAB app** as the
   operating mode.

## Use with NINA

1. On the setup page, confirm the telescope is idle and choose **Enable
   Alpaca**. Wait until it reports Alpaca / ready. (The DWARFLAB app cannot
   connect in this mode.)
2. In NINA, choose the Alpaca camera, mount, filter wheel and focuser of the
   Mini (discovery, or manually `<MINI-IP>` port `11111`). Connect.
3. Mount: check directions with short manual moves first. For coordinates,
   set site/time and plate-solve with **Sync** enabled; for EQ, set the mount up
   physically and pick the pole on the setup page while in stock mode.
4. When done, disconnect in NINA and choose **Use DWARFLAB app** (or power-cycle:
   the Mini always starts in DWARFLAB mode).

## Remove

Return to DWARFLAB mode, then upload the removal package from the same kit and
power-cycle:

```sh
python3 stock_update.py upload --kit . --action remove --host <MINI-IP> \
    --current-version 1.1.5.19 --new-version 1.1.5.20 --execute
```

The original startup and version entry are restored; inert add-on files stay
on storage. See [docs/INSTALL.md](docs/INSTALL.md#return-to-stock--remove-the-add-on).

## If something goes wrong

- **Stock is the default:** if an add-on file fails its check at boot, the Mini
  starts the official application as if nothing was installed. A power cycle
  always returns it to DWARFLAB mode.
- **After an official firmware update** the Alpaca startup is gone, but the
  setup page on port 11112 keeps running and shows what to do (**Device
  status**). Install the kit for the new firmware; see
  [after an official firmware update](docs/INSTALL.md#after-an-official-firmware-update).
- **Upload timed out:** do not upload again or change the version number;
  follow the [installation guide](docs/INSTALL.md) to check the Mini's state.
- **Mode switch or network problems:** see
  [network handoff diagnosis](docs/INSTALL.md#network-handoff-diagnosis).
- **Support build:** a kit built with `--usb-telnet` adds an unauthenticated
  root shell on the USB address only; see
  [USB Telnet support](docs/INSTALL.md#optional-usb-telnet-support).

## Documentation

| Document | Contents |
| --- | --- |
| [docs/HANDS-ON.md](docs/HANDS-ON.md) | Illustrated installation, web setup and NINA device connection |
| [docs/INSTALL.md](docs/INSTALL.md) | Installation, version ledger, removal, recovery (shipped in the kit as `INSTALL.md`) |
| [docs/FIRMWARE-1.1.5.19.md](docs/FIRMWARE-1.1.5.19.md) | Official 1.1.5.19 compared with 1.1.4.19, hashes, hardware results |
| [docs/BUILD.md](docs/BUILD.md) | Building the kit step by step, and build reference |
| [docs/ALPACA.md](docs/ALPACA.md) | Alpaca device behaviour: camera, mount, filters, focuser, time/site |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Runtime and mode-controller design |
| [docs/DEPLOYMENT.md](docs/DEPLOYMENT.md) | Maintenance deployment on development units |
| [docs/BACKLOG.md](docs/BACKLOG.md) | Remaining work |

## Developer quick reference

| Command | Output |
| --- | --- |
| `make && ./build/dwarf-mini-alpaca --simulate --bind 127.0.0.1` | host build, simulated devices |
| `CROSS_COMPILE=…/arm-rockchip830-linux-uclibcgnueabihf- sh tools/build-uclibc.sh` | `build/uclibc/` device binaries |
| `python3 tools/stock_update.py build …` | the update kit (see `--help`, [docs/BUILD.md](docs/BUILD.md)) |

Ports: Alpaca HTTP **11111**, discovery UDP **32227**, setup page HTTP **11112**.
Layout: `src/` runtime, `include/`, `web/` setup page, `tools/deployment/`
on-device scripts (mode controller, network owner), `tools/` build and upload
tools.

## Licensing

GPL-3.0-or-later. See [LICENSE](LICENSE) and [NOTICE](NOTICE). Extracted from
[DWARF Mini open firmware](https://github.com/acocalypso/dwarfcustomfirmware);
this repository is the maintained source for Alpaca and its mode controller.
The kit carries the unmodified official DWARFLAB firmware ZIP (needed to
restore the vendor update cache); it keeps its own manufacturer and
third-party licenses and is not covered by this project's license. DWARFLAB and
DWARF identify compatible hardware and the official application.
