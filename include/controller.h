/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CONTROLLER_H
#define DW_CONTROLLER_H
#include "alpaca.h"
#include "site_store.h"
#include <pthread.h>

/* Caller-owned provider and contexts remain live until successful unbind.
 * connect probes readiness; registration alone never connects a device.
 * start accepts one generation and delivers through complete/fail_image, even
 * synchronously. stop cancels, joins callbacks and retries retained cleanup;
 * zero guarantees no further callbacks or owned resources. All calls must be
 * bounded. They run outside mutex, serialized with camera PUT operations.
 * No callback may reenter a camera PUT or bind/unbind/destroy. */
typedef struct {
    void *context;
    int (*connect)(void *);
    int (*start)(void *,uint64_t generation,double seconds,int gain,int light);
    int (*stop)(void *);
    /* Optional read-only Celsius telemetry; source is provider documented.
     * Called outside state mutex, serialized with camera lifetime operations. */
    int (*temperature)(void *,double *);
} dw_camera_provider;

/* Caller-owned, bounded callbacks; never reenter filter PUT/bind/unbind/destroy.
 * connect establishes readiness and returns commanded slot -1..2. It may
 * initialize the filter while no camera exposure or cleanup is in progress.
 * move completes a command, not an optical readback. stop releases resources;
 * failure retains ownership for retry. Calls run outside the state mutex. */
typedef struct {
    void *context;
    int (*connect)(void *,int *commanded_slot);
    int (*move)(void *,unsigned slot);
    int (*stop)(void *);
    /* Optional asynchronous admission instead of move. Return0 accepts a
     * generation; complete_filter reports its terminal command result. stop
     * must join every callback. A synchronous callback is permitted. */
    int (*start_move)(void *,uint64_t generation,unsigned slot);
} dw_filter_provider;

/* Auxiliary physical mount/focuser. All callbacks run outside the state mutex,
 * under one auxiliary admission mutex. request handles device-specific members;
 * common metadata, UTC/site/target values remain shared controller state.
 * stop must halt owned motion and release its device; failure retains ownership.
 * No callback may reenter auxiliary dispatch/bind/release or destroy. */
typedef struct {
    void *context;
    int (*connect)(void *,int device);
    void (*request)(void *,const dw_alpaca_request *,dw_alpaca_reply *);
    int (*stop)(void *,int device);
} dw_aux_provider;

/* One independent device state shared across native providers. Transport
 * connection/master state is not a global gate on native Alpaca operations. */
typedef struct dw_controller {
    pthread_mutex_t mutex;
    pthread_mutex_t camera_mutex;
    pthread_mutex_t filter_mutex;
    pthread_mutex_t aux_mutex;
    pthread_mutex_t site_mutex;
    dw_site_store site_store;
    int site_store_enabled;
    dw_aux_provider aux[2]; /* telescope, focuser */
    int aux_cleanup_failed[2];
    /* Under aux_mutex only. The mount may retain a synchronous reply
     * until completion, abort or disconnect. Dispatch waits for release. */
    dw_alpaca_reply *pending_slew;
    dw_camera_provider camera;
    int camera_cleanup_failed;
    int shutting_down; /* Reject new hardware requests while joining providers. */
    dw_filter_provider filter;
    int filter_cleanup_failed,filter_moving;
    uint64_t filter_generation;
    dw_native native;
    double configured_exposure_seconds;
    /* Optional caller-owned camera #1 controller. Set before serving; retain
     * until API callers are quiescent. It owns independent capture state. */
    struct dw_controller *wide_camera;
} dw_controller;
/* Configure once before serving requests; path must be absolute. */
int dw_controller_site_settings(dw_controller *,const char *path);
int dw_controller_init(dw_controller *controller,dw_backend backend);
/* Shared application UTC, advancing monotonically. Does not change OS time.
 * Usable by provisioning before a telescope connection; rejects invalid dates
 * and shutdown without changing the preceding reference. */
int dw_controller_set_utc(dw_controller *,double unix_seconds);
/* Startup seed: atomically refuses to replace any previous client/network UTC.
 * Returns0 applied,1 already set,-1 invalid/shutting down. No OS clock change. */
int dw_controller_initialize_utc(dw_controller *,double unix_seconds);
/* Requires quiescent API callers. Failure retains controller/provider ownership
 * for cleanup retry; never destroy provider contexts after a failed return. */
int dw_controller_destroy(dw_controller *controller);
int dw_controller_bind_aux(dw_controller *,int device,const dw_aux_provider *);
int dw_controller_release_aux(dw_controller *,int device,void *context);
int dw_controller_unbind_aux(dw_controller *);
int dw_controller_bind_camera(dw_controller *,const dw_raw_camera_profile *,const dw_camera_provider *);
int dw_controller_unbind_camera(dw_controller *);
int dw_controller_bind_filter(dw_controller *,const dw_filter_provider *);
int dw_controller_unbind_filter(dw_controller *);
/* Command completion only; no optical position feedback. Stale generations,
 * detached contexts and disconnected devices cannot publish a position. */
int dw_controller_complete_filter(dw_controller *,void *context,uint64_t generation,int status);
/* Release only the matching context; a previously unbound owner cannot detach
 * a subsequently registered provider. Controller must still be live. */
int dw_controller_release_filter(dw_controller *,void *context);
void dw_controller_alpaca(dw_controller *controller,const dw_alpaca_request *request,
                           dw_alpaca_reply *reply);
void dw_controller_snapshot(dw_controller *controller,dw_native *state);
int dw_controller_configure_raw_camera(dw_controller *,const dw_raw_camera_profile *);
/* Snapshot is metadata only; its last_image.frame is always NULL. */
int dw_controller_complete_image(dw_controller *controller,uint64_t generation,
                                  dw_image_frame *frame,double reported_duration);
int dw_controller_fail_image(dw_controller *controller,uint64_t generation);
/* Worker reports cleanup independently of delivery acceptance. A stale callback
 * cannot publish an image but failed resource cleanup still blocks new work. */
int dw_controller_fail_camera(dw_controller *,uint64_t generation,int cleanup_status);
int dw_alpaca_serve(const char *address,unsigned port,unsigned discovery_port,
                     dw_controller *controller);
#endif
