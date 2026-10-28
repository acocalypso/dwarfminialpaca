/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_JOB_H
#define DW_CAMERA_JOB_H
#include "camera_raw.h"
#include "camera_pipeline.h"

enum {DW_JOB_INVALID=-60,DW_JOB_BUSY=-61,DW_JOB_CANCELLED=-62,
      DW_JOB_TIMEOUT=-63,DW_JOB_CONTROL=-64,DW_JOB_RAW=-65,DW_JOB_THREAD=-66,DW_JOB_SEQUENCE=-67};
typedef struct dw_camera_job dw_camera_job;
/* Optional diagnostics run on the capture worker while RAW ownership is held.
 * The immutable frame is borrowed only during the callback. Do not block, do
 * device I/O, or join/destroy this job. Copy bounded statistics for later output.
 * index starts at zero per job; discarded is the startup-drain decision, not
 * proof that a retained frame will pass later verification/cleanup. */
typedef void (*dw_camera_frame_observer)(void *context,uint64_t token,
    unsigned index,int discarded,const dw_camera_raw_frame *frame);
typedef struct {
    unsigned camera;
    dw_camera_raw_profile profile;
    dw_camera_raw_ops raw_ops;
    dw_camera_control_ops control_ops;
    /* Optional pure sensor-specific planner. Context is control_ops.context;
     * writes no hardware. Output order is manual, gain, exposure. */
    int (*plan_controls)(void *,double,int,dw_camera_control_plan plans[3]);
    /* Some sensor drivers replay cached controls during STREAMON. Opt in to
     * manual/gain/exposure programming afterwards. A short startup exposure, when configured,
     * is also seeded before STREAMON to replace cached long exposures. */
    int controls_after_stream;
    /* Bounded startup drain after controls; discarded frames never reach the
     * consumer. This is a provider policy, not measured sensor latch timing. */
    unsigned discard_frames;
    /* Optional short-exposure startup drain. After discard_frames, apply the
     * requested exposure and retain only a fresh monotonic timestamped frame
     * covering its integration interval. Zero preserves the fixed drain policy. */
    double startup_exposure_seconds;
    /* Optional EOF guard after control readback, in addition to the integration
     * fence. Allows queued/delayed sensor frames to drain at short exposures
     * without discarding a fixed number of full-length target exposures. */
    unsigned control_settle_ms;
    /* Progressive-frame providers may require strictly forward uint32 sequence
     * numbers across drained and retained frames. Gaps/wrap are valid; duplicate
     * or backwards/ambiguous half-range steps fail without publishing an image.
     * Reset for every fresh stream; does not prove sensor control latch timing. */
    int require_forward_sequence;
    /* Optional sensor readback gate, after the three writes and again after
     * the retained capture, before stopping the powered sensor.
     * Uses control_ops.context; nonzero fails the job and unwinds RAW ownership. */
    int (*verify_controls)(void *,const dw_camera_control_plan plans[3]);
    /* Separate from completion context so binding layers preserve diagnostics. */
    void *observer_context;
    dw_camera_frame_observer observe_frame;
    void *callback_context;
    /* Frame is borrowed for callback duration: retain it to keep a snapshot.
     * requested_duration is metadata from the request, NOT measured sensor
     * integration time. Callback runs after RAW stop, on the worker thread. */
    void (*complete)(void *,uint64_t token,dw_image_frame *,double requested_duration);
    /* cleanup_status is independent of the primary failure, including cancel:
     * callers must not silently reuse a device after failed resource cleanup. */
    void (*failed)(void *,uint64_t token,int status,int provider_status,int cleanup_status);
    /* Optional testable monotonic millisecond clock; UINT64_MAX means error.
     * Contexts and every provider callback must remain live until destroy. */
    void *clock_context;
    uint64_t (*milliseconds)(void *);
} dw_camera_job_config;

/* Allocates host state only. Copies profile.path and owns a private fresh RAW
 * instance and sensor-control pipeline. Caller grants exclusive camera access
 * to these ops until join; no existing running stream is consumed. Provider
 * preparation, format and buffers precede control application. By default
 * manual->gain->exposure precedes STREAMON; controls_after_stream reverses
 * these two stages. Optional startup frames are drained before delivery.
 * This fresh-stream policy is not proof of sensor latching/exposure timing. */
dw_camera_job *dw_camera_job_create(const dw_camera_job_config *);
int dw_camera_job_plan(const dw_camera_job_config *,double seconds,int gain,
    dw_camera_control_plan plans[3]);
/* One accepted request produces exactly one completion/failure callback after
 * cleanup. start rejects an active OR unjoined job. deadline_ms1..3600000
 * covers setup/control/capture, checked between bounded provider operations.
 * Capture waits use <=50ms slices. Provider calls themselves must be bounded;
 * unsafe asynchronous pthread cancellation is deliberately not used. */
int dw_camera_job_start(dw_camera_job *,uint64_t token,double requested_seconds,
    int32_t gain,unsigned deadline_ms);
/* Cooperative cancel can race delivery already begun; the consumer must also
 * validate its generation token. join guarantees no subsequent callbacks.
 * Start/join/destroy are owner-serialized; cancel may run concurrently.
 * A callback must not join/destroy its own job. */
void dw_camera_job_cancel(dw_camera_job *);
int dw_camera_job_join(dw_camera_job *);
/* Returns0 after freeing. On join/cleanup failure returns an error and retains
 * the object for explicit retry; provider contexts must stay alive meanwhile. */
int dw_camera_job_destroy(dw_camera_job *);
#endif
