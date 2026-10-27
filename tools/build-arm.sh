#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Static ARM tools; physical camera capture requires the uClibc build.
set -eu
cd "$(dirname "$0")/.."
exec make BUILD_DIR=build/armv7 CC="${ZIG:-zig} cc -target arm-linux-musleabihf -mcpu=cortex_a7 -static" all
