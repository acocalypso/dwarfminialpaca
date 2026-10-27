/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_PREPARE_H
#define DW_CAMERA_PREPARE_H
#include <stddef.h>
#include <stdint.h>

/* Exact write-only sensor command from55e04c, not an RK SDK struct.
 * word1=320 and word2=180 remain opaque; no pixel geometry is assumed. */
typedef struct { uint32_t mode, word1, word2; } dw_camera_cmos_profile;
int dw_camera_prepare_profile(unsigned resolution, dw_camera_cmos_profile *profile);
int dw_camera_prepare_encode(const dw_camera_cmos_profile *profile, uint8_t command[12]);
const char *dw_camera_prepare_compact_path(unsigned camera);
typedef struct {
    void *context;
    int (*read_compact)(void *,unsigned,int *);
    int (*write_compact)(void *,unsigned,int);
    int (*write_sensor)(void *,const uint8_t *,size_t);
} dw_camera_prepare_ops;
typedef struct {
    dw_camera_prepare_ops ops;
    dw_camera_cmos_profile restore_sensor;
    unsigned camera;
    int original_compact;
    int active, compact_owned, sensor_owned, release_error;
} dw_camera_prepare_lease;
/* Zero lease before first use. Caller exclusively owns the board configuration
 * and serializes acquire/release. Tele camera0 REQUIRES a known caller-owned
 * previous CMOS profile for restoration: the device command is write-only.
 * Wide camera1 does not write /dev/imx662 and requires restore_sensor==NULL.
 * Capture originalcompact0/1 -> Tele mode command -> compact0. No AIQ/SYS,
 * stream start, exposure, GPIO exports or guessed sensor readback.
 * On error cleanup is attempted; inspect lease ownership if cleanup failed. */
int dw_camera_prepare_acquire(dw_camera_prepare_lease *lease,
                               const dw_camera_prepare_ops *ops,
                               unsigned camera,unsigned resolution,
                               const dw_camera_cmos_profile *restore_sensor);
/* Restore capturedcompact then caller-ownedCMOS profile. Successful restores
 * clear their flags; failed restores retain ownership for explicit retry.
 * release_error records first cleanup errno; successful repeated release no-ops. */
int dw_camera_prepare_release(dw_camera_prepare_lease *lease);
/* Constructing optional POSIX ops opens nothing. Exact known kernel paths only;
 * sensor command uses one12-byte write, shortcommand fails without suffix retry. */
/* Linux compact reads accept the observed four-stream vector as well as scalar
 * fixtures. Only stream0 is captured/restored: one-byte stores address stream0
 * and do not overwrite the remaining three stream settings. */
dw_camera_prepare_ops dw_camera_prepare_linux_ops(void);
#endif
