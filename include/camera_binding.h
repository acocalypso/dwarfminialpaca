/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_BINDING_H
#define DW_CAMERA_BINDING_H
#include "camera_job.h"
#include "controller.h"

typedef struct dw_camera_binding dw_camera_binding;
typedef struct {
    dw_raw_camera_profile capabilities;
    /* Callback fields are replaced by this adapter. All ops/clock contexts must
     * remain live until binding destruction succeeds. profile.path is copied. */
    dw_camera_job_config job;
    unsigned deadline_ms; /* Entire setup/control/capture bound, 1..3600000. */
    void *context;
    /* Bounded readiness probe for the selected model/profile. Never start a
     * retained stream. A non-stream connection lease requires release below;
     * otherwise release all temporary resources before returning. */
    int (*probe)(void *,const dw_camera_raw_profile *);
    /* Explicit duration authority: report encoded/measured duration according to
     * the provider's documented policy. Returning requested time automatically
     * would invent timing evidence. Called on the joined job's worker thread. */
    int (*duration)(void *,double requested,double *reported);
    /* Optional live read-only Celsius telemetry, using context. */
    int (*temperature)(void *,double *);
    /* Optional connection-lease cleanup, after the worker/RAW resources have
     * joined. Called on abort, disconnect and unbind, including cleanup retry.
     * Not called merely between completed exposures. Uses context. */
    int (*release)(void *);
} dw_camera_binding_config;

/* Allocates and registers, opens nothing. No implicit Linux device selection or
 * daemon activation. Probe and duration authority are mandatory. Capabilities
 * must match full-frame RAW geometry and supported control encoding endpoints.
 * HasShutter=false: Light is ignored for capture. Dark/bias cover selection is
 * the client's responsibility; this binding never moves a filter or cover. */
dw_camera_binding *dw_camera_binding_create(dw_controller *,const dw_camera_binding_config *);
/* Owner-serialized; controller API users must be quiescent. Destroy this binding
 * before its controller; do not independently unbind/rebind its controller.
 * Failure retains object/job/provider contexts and controller for cleanup retry. */
int dw_camera_binding_destroy(dw_camera_binding *);
#endif
