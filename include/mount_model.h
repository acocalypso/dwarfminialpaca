/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_MOUNT_MODEL_H
#define DW_MOUNT_MODEL_H
/* Level AltAz or polar hour-angle/declination, single explicit reference;
 * relative MCU step counts, not an
 * optical encoder or automatic alignment. Limits are an operator test envelope
 * around the session origin, not recovered mechanical travel limits. */
typedef struct {
    double position[2],offset[2],travel[2];
    int enabled,referenced,polar; /* 0=level AltAz, +1=north EQ, -1=south EQ */
} dw_mount_model;
int dw_mount_model_configure(dw_mount_model *,double yaw,double pitch);
/* In polar mode the altitude/azimuth arguments represent declination/hour
 * angle (degrees). Public horizontal endpoints convert through site/UTC. */
int dw_mount_model_sync(dw_mount_model *,double altitude,double azimuth);
int dw_mount_model_horizontal(const dw_mount_model *,double *altitude,double *azimuth);
int dw_mount_model_target(const dw_mount_model *,double altitude,double azimuth,double target[2]);
int dw_horizontal_to_equatorial(double altitude,double azimuth,double latitude,
    double longitude,double utc,double *ra_hours,double *declination);
#endif
