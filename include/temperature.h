/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_TEMPERATURE_H
#define DW_TEMPERATURE_H
/* Bounded read of a Linux thermal ABI millidegree-Celsius regular file.
 * Failure preserves output and returns -1 with errno; never substitutes zero. */
int dw_temperature_read_millicelsius(const char *path,double *celsius);
#endif
