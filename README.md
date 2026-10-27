# DWARF Mini Alpaca

Native ASCOM Alpaca for DWARF Mini, with a browser interface to switch between
the original DWARFLAB application and the Alpaca runtime.

The runtime provides camera, telescope, filter-wheel and focuser devices
through the existing Mini Linux hardware interfaces. The independent mode
controller transfers hardware ownership between stock Bilbo and Alpaca while
keeping the browser service available.

## Create the flashable ZIP: step by step

This walkthrough creates **`mini-alpaca-install.zip`**, the add-on package for
the Mini's existing firmware updater. It also creates a removal ZIP so you can
restore the original startup. Building the package does not connect to or change
your Mini.

The stock installer supports **DWARF Mini firmware 1.1.4.19 only**. Check the
firmware version in the DWARFLAB app first. Do not substitute a DWARF II/3 package,
another Mini firmware version, or a Luckfox operating-system image. The compiler
download below comes from Luckfox; its firmware images are not used.

You need an Internet connection, an Intel/AMD 64-bit computer and about **5 GB
of free disk space**. The following route uses Windows 11 or a Windows 10 system
that supports WSL 2, with Ubuntu 24.04. On an existing x86-64 Ubuntu installation,
skip step 1. This particular compiler runs on x86-64 Linux; these commands do not
cover Apple Silicon or Windows on ARM.

### 1. Install Ubuntu on Windows

WSL lets you run Linux build tools on Windows. You only do this once.

1. Open the Windows Start menu and search for **PowerShell**.
2. Right-click it, choose **Run as administrator**, and run:

   ```powershell
   wsl --install -d Ubuntu-24.04
   ```

3. Restart Windows if requested. Open **Ubuntu 24.04** from the Start menu.
4. Complete Ubuntu's first-time setup and choose a Linux username and password.
   They can differ from your Windows login. Password characters are not displayed
   while you type; that is normal.

If installation is unavailable or reports a virtualization error, follow
[Microsoft's WSL installation instructions](https://learn.microsoft.com/en-us/windows/wsl/install)
and [Ubuntu's WSL guide](https://ubuntu.com/wsl/docs/stable/howto/install-ubuntu-wsl2/).

**Run every remaining command in the Ubuntu terminal**, not in PowerShell.
Copy one command block at a time and wait for it to finish. Lines ending in `\`
continue onto the next line; copy the entire block. Stop if a command reports
an error and consult the troubleshooting table below.

### 2. Install the build programs

In Ubuntu, run:

```bash
sudo apt update
sudo apt install -y build-essential git python3 curl ca-certificates file binutils zlib1g
uname -m
python3 --version
```

Enter your **Linux password** when `sudo` asks. The last two commands should show
`x86_64` and Python 3.10 or newer. Ubuntu 24.04 supplies a suitable Python version.
There are no Python packages to install with `pip` for this build.

### 3. Put the project source in Ubuntu

Keep the build inside Ubuntu's home directory. Choose **one** way to obtain the
project source; repository access or a source archive from the maintainer is
required.

**If you have repository access**, run:

```bash
mkdir -p ~/dwarf-mini-build
cd ~/dwarf-mini-build
git clone https://github.com/acocalypso/dwarfminialpaca.git
cd dwarfminialpaca
```

For a private repository, authenticate using your organization's approved GitHub
method. An access error is not a build failure; request access or use the archive
route below. Do not put access tokens in the commands or source files.

**If you received a source ZIP**, extract it in Windows and rename the extracted
project folder to `dwarfminialpaca`. In Ubuntu, run:

```bash
mkdir -p ~/dwarf-mini-build
cd ~/dwarf-mini-build
explorer.exe .
```

Windows File Explorer opens the Linux build directory. Copy the extracted
`dwarfminialpaca` folder into that window, then return to Ubuntu and run:

```bash
cd ~/dwarf-mini-build/dwarfminialpaca
```

With either route, check that you are in the right folder:

```bash
ls README.md Makefile tools/stock_update.py
```

All three names must be listed. If they are missing, open the folder containing
those files rather than an outer ZIP-extraction folder. On native Linux, copy
the source folder into `~/dwarf-mini-build` using your usual file manager.

### 4. Download the exact compiler

The Mini needs a special ARM/uClibc compiler. A normal `make` with Ubuntu's
default compiler creates desktop executables, which cannot be put in this kit.

Copy this complete block into Ubuntu. It downloads only the relevant part of
the [Luckfox SDK repository](https://github.com/LuckfoxTECH/luckfox-pico), then
selects the pinned revision used for the validated compiler:

```bash
git clone --depth 1 --filter=blob:none --no-checkout \
  https://github.com/LuckfoxTECH/luckfox-pico.git \
  ~/dwarf-mini-build/luckfox-pico
git -C ~/dwarf-mini-build/luckfox-pico sparse-checkout init --cone
git -C ~/dwarf-mini-build/luckfox-pico sparse-checkout set \
  tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf
git -C ~/dwarf-mini-build/luckfox-pico fetch --depth 1 origin \
  824b817f889c2cbff1d48fcdb18ab494a68f69d1
git -C ~/dwarf-mini-build/luckfox-pico checkout --detach FETCH_HEAD
```

This can take several minutes. A message about a **detached HEAD** is expected:
it means the compiler files are pinned to that revision. You do not need to run
Luckfox's `build.sh` or its environment-installation script.

Check the downloaded compiler subtree:

```bash
git -C ~/dwarf-mini-build/luckfox-pico rev-parse \
  HEAD:tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf
```

Expected result:

```text
c3fe8cde3c2b3d1322aa620046c89d629bc2b88a
```

Set the compiler location for this Ubuntu terminal, then check its version:

```bash
export CROSS_COMPILE="$HOME/dwarf-mini-build/luckfox-pico/tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf/bin/arm-rockchip830-linux-uclibcgnueabihf-"
"${CROSS_COMPILE}gcc" --version
```

The first line should identify **crosstool-NG 1.24.0 / GCC 8.3.0**. Repeat these
last two commands if you open a new Ubuntu terminal before rebuilding.

### 5. Compile the Mini executables

```bash
cd ~/dwarf-mini-build/dwarfminialpaca
sh tools/build-uclibc.sh
ls -lh build/uclibc/bilbo build/uclibc/dwarf-wifi-setup build/uclibc/dwarf-mini-motor-probe
file build/uclibc/bilbo
readelf -l build/uclibc/bilbo | sed -n '/Requesting program interpreter/p'
```

Compilation prints compiler commands. Wait until the normal terminal prompt
returns without errors. The three listed executables must exist. `file` must
identify an **ELF 32-bit ARM** executable, and the final command must show:

```text
[Requesting program interpreter: /lib/ld-uClibc.so.0]
```

Do not try to launch `bilbo` directly on your PC: it is compiled for the Mini.
Use the uClibc files in `build/uclibc`, not the host or static-musl builds.

### 6. Download and check the original Mini firmware

The package builder needs the **unmodified official 1.1.4.19 ZIP**. It checks the
original startup, application and updater, and includes the original archive
for update-cache restoration. Keep it zipped; do not extract or repack it.

```bash
mkdir -p artifacts/vendor
curl --fail --location \
  --output artifacts/vendor/dwarf_mini_upgrade_firmware_v1.1.4.19.zip \
  https://global.dwarflabapp.com/dwarf-prod/system/fireware/version/4/dwarf_mini_upgrade_firmware_v1.1.4.19.zip
printf '%s  %s\n' \
  40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05 \
  artifacts/vendor/dwarf_mini_upgrade_firmware_v1.1.4.19.zip | sha256sum --check
```

The final line must end in **`OK`**. If the download URL stops working, obtain
that exact version from [DWARFLAB's firmware download page](https://www.dwarflab.com/gb/pages/dwarflab-app-firmware-download)
and place the ZIP at the same path. A newer firmware ZIP is not interchangeable.
If the checksum fails, stop; do not edit the builder's expected hash to bypass it.

### 7. Generate the install and removal ZIPs

Choose **one** command block below. The output directory must not exist yet;
running both blocks with the same output path will fail by design.

**For a Mini with a mechanically healthy focuser**, enable the physical focuser:

```bash
python3 tools/stock_update.py build \
  --official-archive artifacts/vendor/dwarf_mini_upgrade_firmware_v1.1.4.19.zip \
  --binary-directory build/uclibc \
  --output artifacts/mini-stock-kit \
  --directions 0,0 --mount-mode altaz --focuser-motion
```

**For a damaged focuser, or to leave physical focusing disabled**, use:

```bash
python3 tools/stock_update.py build \
  --official-archive artifacts/vendor/dwarf_mini_upgrade_firmware_v1.1.4.19.zip \
  --binary-directory build/uclibc \
  --output artifacts/mini-stock-kit \
  --directions 0,0 --mount-mode altaz
```

The second command omits the physical focuser provider; it does not enable a
simulated focuser. Both commands print a JSON package summary when successful.

`--directions 0,0` is the direction profile used for the validated Mini setup;
it does not establish an arbitrary unit's mechanical or optical calibration.
`--mount-mode altaz` selects a level-base default. The browser also offers EQ
north/south for a physically prepared mount. Check direction with short manual
movements before attempting a large slew; see [mount requirements](docs/ALPACA.md).

These ordinary builds do not install Telnet or change login credentials. The
optional `--usb-telnet` flag is for explicit troubleshooting builds and enables
an **unauthenticated root shell on the USB address**. Leave it out for the normal
kit; see [USB Telnet support](docs/STOCK_INSTALL.md#optional-usb-telnet-support).

### 8. Check the finished kit

```bash
cd ~/dwarf-mini-build/dwarfminialpaca/artifacts/mini-stock-kit
sha256sum --check SHA256SUMS
python3 -m zipfile -t mini-alpaca-install.zip
python3 -m zipfile -t mini-alpaca-remove.zip
ls -lh mini-alpaca-install.zip mini-alpaca-remove.zip
```

Every checksum line must end in `OK`; both ZIP checks must report `Done testing`
without an error. Keep the whole kit folder, not just the installation ZIP:

| File | What it is for |
| --- | --- |
| **`mini-alpaca-install.zip`** | The flashable add-on ZIP used by the stock updater. |
| **`mini-alpaca-remove.zip`** | Restores the original startup through the stock updater. |
| `stock_update.py`, `mini_mode.py` | Upload helpers; keep them together. |
| `INSTALL.md` | Installation, mode switching and removal instructions. |
| `package.json`, `SHA256SUMS` | Package settings, file manifests and checksums. |
| `source.tar.gz`, `LICENSE`, `VENDOR_FIRMWARE.txt` | Source and licensing information supplied with the kit. |

`source.tar.gz`, the project-download ZIP and the original vendor firmware ZIP
are **not** the add-on installation ZIP. Do not unpack, edit or re-zip the finished
install/removal packages: their file layout and checksums are significant.
The generated `hardware_installation_verified: false` value is normal: creating
a package does not prove that it has been installed and tested on a Mini.

### 9. Copy the kit to Windows

While still in the kit folder, run:

```bash
explorer.exe .
```

Copy the entire `mini-stock-kit` folder to a convenient Windows location, such
as Documents. Keep the removal ZIP with it. On native Linux, open or copy
`~/dwarf-mini-build/dwarfminialpaca/artifacts/mini-stock-kit` with your file manager.

**The package is now ready. Nothing has been uploaded to your Mini.** Follow
[the installation and removal guide](docs/STOCK_INSTALL.md#install) for the next
step. This is an updater package, not an SD-card image or a USB disk image.
The supported upload helper uses the stock HTTP updater; copying the ZIP to a
USB drive or selecting an unrelated board-flashing tool will not install it.

The installer uses **1.1.4.19 → 1.1.4.20** as an updater transport transition;
1.1.4.20 is not claimed to be a new official firmware release. The next boot
restores the pinned official 1.1.4.19 version ledger. Read the guide's
[version-ledger explanation](docs/STOCK_INSTALL.md#version-ledger-read-before-uploading)
before uploading, and do not guess a higher version to retry an interrupted
installation. Stock remains the default operating mode after installation.

### Rebuild later or troubleshoot

To rebuild in a new Ubuntu session, open the project folder, repeat the
`export CROSS_COMPILE=...` command from step 4, and run step 5. Then repeat step 7
with a **new output name**, for example `--output artifacts/mini-stock-kit-2`.
Use that new name in steps 8–9 as well. Keep the original official ZIP; it can be
reused. Do not build from an old generated `source.tar.gz` unless you intend to
rebuild that older source version.

| Message or symptom | What to do |
| --- | --- |
| `destination path ... already exists` | That source/compiler folder already exists. Reuse a verified existing folder, or choose a fresh build directory and use it consistently. Do not clone into an unrelated existing folder. |
| `README.md` or `Makefile` not found | Run `cd ~/dwarf-mini-build/dwarfminialpaca` and check step 3. |
| `arm-rockchip...gcc: not found` | Repeat the compiler export in step 4, then check its version. |
| Compiler file exists but reports `No such file or directory` or `Exec format error` | Check `uname -m` is `x86_64`, that you are in Ubuntu rather than PowerShell, and that step 2 completed. |
| `Expected ARM32 little-endian ELF` or `Use the uClibc build` | Repeat step 5 with the pinned compiler and pass `--binary-directory build/uclibc`. |
| `Expected pinned official Mini 1.1.4.19 ZIP` | Repeat step 6 and check its checksum. Do not use the project source ZIP or another firmware version. |
| `Output directory must not exist` | Choose a new output name, such as `artifacts/mini-stock-kit-2`, and use it for the remaining steps. |
| ZIP/checksum verification fails | Do not upload. Build a fresh kit and check the original download. |
| Upload times out | Do not immediately upload again or change the version number. Follow the installation guide to inspect the Mini's state. |

## Developer build reference

Requires Linux/POSIX, a C11 compiler, Make and Python 3.10 or later.

```sh
make
./build/dwarf-mini-alpaca --simulate --bind 127.0.0.1
```

Alpaca uses HTTP **11111** and discovery UDP **32227**. Management uses HTTP
**11112**. Real devices require explicit provider flags and the matching ARM build:

```sh
CROSS_COMPILE=/path/to/arm-rockchip830-linux-uclibcgnueabihf- sh tools/build-uclibc.sh
```

Outputs include `dwarf-mini-alpaca`, its compatible deployment basename `bilbo`,
`dwarf-wifi-setup` and the read-only `dwarf-mini-motor-probe`. See
[building](docs/BUILD.md) and [deployment](docs/DEPLOYMENT.md).

## Operation

With the controller running, open [USB management](http://10.10.10.1:11112/) or
[hotspot management](http://192.168.88.1:11112/). Finish captures/movement and
disconnect the current client before selecting **Enable Alpaca** or
**Use DWARFLAB app**. Wireless clients may need to reconnect during handoff.

In Alpaca mode, connect NINA or another client to the Mini on port 11111. The same
page can scan Wi-Fi networks and join a router or mobile hotspot.

- IMX662 tele RAW camera, ImageBytes/JSON transfers and CPU temperature.
- Mount manual control, pointing sync, coordinate slews, tracking and pulse guiding.
- Asynchronous GPIO filter selection; reported position represents command history.
- Native absolute focuser on healthy units; separate read-only mode for damaged units.
- Client-supplied UTC/location, persistent site settings and optional application UTC sync.

See [Alpaca behavior](docs/ALPACA.md) and [architecture](docs/ARCHITECTURE.md).
The stock installer targets official Mini firmware **1.1.4.19**; maintenance
deployment also supports **1.1.4.4** with existing pinned SSH/recovery access.
Stock-default startup and mode handoffs have been validated. On-sky accuracy
and complete ASCOM conformance are not established.

For an experimental stock-device installation package requiring no Telnet, see
[stock Mini 1.1.4.19 installation](docs/STOCK_INSTALL.md). Its version-ledger and
rollback limitations must be reviewed before uploading.

## Source and license

GPL-3.0-or-later; see [LICENSE](LICENSE) and [NOTICE](NOTICE). Extracted from
[DWARF Mini open firmware](https://github.com/acocalypso/dwarfcustomfirmware).
This repository is the maintained source for Alpaca and its mode controller.
