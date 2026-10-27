# Building

For a complete first-time walkthrough, including Windows/Ubuntu setup, the
pinned compiler download and flashable ZIP creation, follow
[Create the flashable ZIP: step by step](../README.md#create-the-flashable-zip-step-by-step).

## Host

Use Linux/POSIX with a C11 compiler, Make, Python 3.10+ and POSIX threads.
On Windows, use WSL or a Linux container. Builds use this repository's sources
and standard system/toolchain headers and libraries.

```sh
make -j2
./build/dwarf-mini-alpaca --simulate --bind 127.0.0.1
```

Without simulation or physical-provider flags, devices report unavailable.
The default interface is loopback HTTP 11111; use `--bind 0.0.0.0` for network
clients. `--alpaca` remains accepted by existing deployment scripts. `--port`
overrides HTTP; `--alpaca-port` applies when no explicit `--port` was supplied.
Disable discovery with `--discovery-port 0`.

`make` builds only the runtime, browser service and read-only motor probe.
`build/bilbo` is byte-identical to `build/dwarf-mini-alpaca`, retaining the basename
expected by current immutable deployment and recovery paths.

## ARM/uClibc

Physical camera operation requires the matching Rockchip ARMv7 hard-float uClibc
toolchain: GCC 8.3, prefix `arm-rockchip830-linux-uclibcgnueabihf-`. Install it
separately and provide the prefix:

```sh
CROSS_COMPILE=/opt/toolchain/bin/arm-rockchip830-linux-uclibcgnueabihf- \
  sh tools/build-uclibc.sh
```

Alternatively set `CC_UCLIBC` to the compiler executable. Outputs are in
`build/uclibc/`. Target options are ARMv7-A, NEON/VFPv4 and hard-float arguments.
The Mini supplies its uClibc loader and system libraries. Manufacturer binaries
and extracted firmware images are not bundled here.

## Static ARM tools

Zig 0.15.2 can produce the separate static ARMv7 build:

```sh
ZIG=/path/to/zig sh tools/build-arm.sh
```

Outputs are in `build/armv7/`. Physical camera activation is rejected on this musl
target because its V4L2 buffer ABI differs from the Mini's time32 interface.
Use the uClibc build for the complete hardware runtime.

`BUILD_DIR` selects outputs, `CC` selects the compiler, `TARGET_CFLAGS` adds target
options and `TARGET_LDLIBS` adds target libraries. `make clean` removes generated
build outputs. The local web page is embedded at compilation and requires no
remote assets at runtime.
