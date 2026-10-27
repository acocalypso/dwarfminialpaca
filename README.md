# DWARF Mini Alpaca

Native ASCOM Alpaca for DWARF Mini, with a browser interface to switch between
the original DWARFLAB application and the Alpaca runtime.

The runtime provides camera, telescope, filter-wheel and focuser devices
through the existing Mini Linux hardware interfaces. The independent mode
controller transfers hardware ownership between stock Bilbo and Alpaca while
keeping the browser service available.

## Build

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
