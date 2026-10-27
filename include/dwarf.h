/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_H
#define DWARF_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define DW_VERSION "0.1.0-dev"
/* Physical availability is established by registered native providers. */
typedef enum { DW_BACKEND_UNAVAILABLE, DW_BACKEND_SIMULATED } dw_backend;
/* Coordinates in degrees, longitude positive east. UTC is Unix seconds.
 * Geometric unrefracted horizontal coordinates, no alignment/pointing model. */
int dw_equatorial_to_horizontal(double ra, double dec, double latitude,
    double longitude, double utc, double *altitude, double *azimuth);
/* Local mean sidereal time in [0,24) hours; NAN for invalid inputs. */
double dw_local_sidereal_time(double longitude, double utc);
/* Strict UTC ISO8601 with required Z; optional 1..9 fractional digits.
 * Gregorian years1..9999, independent of libc time_t width/time zone. */
int dw_utc_parse(const char *text,double *unix_seconds);
int dw_utc_format(double unix_seconds,char output[32]);
#endif
