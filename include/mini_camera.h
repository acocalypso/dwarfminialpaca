/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_MINI_CAMERA_H
#define DW_MINI_CAMERA_H
#include "controller.h"
#include "camera_job.h"
typedef struct dw_mini_camera dw_mini_camera;
/* Explicit tele RAW provider for the observed 1920x1080 RG12 mode. Opens
 * nothing until connect/capture. The caller must exclude stock/other owners.
 * Preserves the write-only CMOS mode; does not initialize RKAIQ. */
dw_mini_camera *dw_mini_camera_create(dw_controller *);
/* Mini OS02K10 wide RAW provider; independent controller/capture state. */
dw_mini_camera *dw_mini_wide_camera_create(dw_controller *);
/* Same capture policy, with optional bounded frame diagnostics. Observer and
 * context must remain live through successful destroy; constructor opens nothing. */
dw_mini_camera *dw_mini_camera_create_observed(dw_controller *,
    dw_camera_frame_observer,void *observer_context);
/* Quiesce controller users first. Failure retains the provider for retry. */
int dw_mini_camera_destroy(dw_mini_camera *);
#endif
