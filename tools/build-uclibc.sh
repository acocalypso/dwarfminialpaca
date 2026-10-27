#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
compiler=${CC_UCLIBC:-${CROSS_COMPILE:-arm-rockchip830-linux-uclibcgnueabihf-}gcc}
exec make BUILD_DIR=build/uclibc CC="$compiler" TARGET_CFLAGS='-march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -Wno-missing-field-initializers' TARGET_LDLIBS=-lrt all
