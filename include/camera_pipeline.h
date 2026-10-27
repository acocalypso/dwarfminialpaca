/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_PIPELINE_H
#define DW_CAMERA_PIPELINE_H
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
/* Recovered sensor boundary only. This does NOT initialize an RKAIQ/RK_MPI
 * pipeline or infer cross-component startup order or SDK structure layouts. */
enum {DW_CAM_INVALID=-1,DW_CAM_IO=-2,DW_CAM_UNSUPPORTED=-3};
enum {DW_CAM_V4L2,DW_CAM_I2C};
typedef struct {uint16_t address;uint8_t value;} dw_camera_register;
typedef struct {
    unsigned camera,transport;
    const char *path;
    unsigned i2c_address;
    uint32_t control_id;
    int32_t control_value;
    dw_camera_register registers[6];
    size_t count;
    int exposure,gamma_long;
    unsigned delay_us;
    int mode_command;
} dw_camera_control_plan;
/* Native seconds stay double. Legacy callers must apply their independently
 * recovered float conversion explicitly, never round native durations to indices.
 * Reject nonfinite/negative and values that cannot fit observed register/control
 * encodings; these guards are project policy, not physical sensor limits. */
int dw_camera_plan_exposure(unsigned camera,double seconds,dw_camera_control_plan *plan);
int dw_camera_plan_gain(unsigned camera,int32_t gain,dw_camera_control_plan *plan);
/* Expected volatile exposure getter for the inspected Mini IMX662 module.
 * Predicts its quantization/clamps and getter arithmetic bugs; this is NOT
 * calibrated physical integration. Encoded microseconds1..189999999 only.
 * Failure leaves output unchanged. */
int dw_camera_mini_exposure_readback(int32_t encoded_us,int32_t *readback_us);
/* Direct sensor part of the recovered mode switch. An active AIQ provider
 * still owns its separate mode/AE-lock policy; this does not synthesize it.
 * The sensor control uses special values, not exposure durations. */
int dw_camera_plan_sensor_manual(unsigned camera,int manual,dw_camera_control_plan *plan);
typedef struct {
    void *context;
    int (*delay_us)(void *,unsigned);
    int (*open_v4l2)(void *,const char *);
    int (*set_v4l2)(void *,int,uint32_t,int32_t);
    int (*open_i2c)(void *,const char *,unsigned);
    int (*write_i2c)(void *,int,uint16_t,uint8_t);
    int (*close)(void *,int);
    /* Optional AIQ gamma update after the sensor mutex is released. The native
     * provider owns typed AIQ context/attributes and skips an absent context. */
    int (*gamma_profile)(void *,unsigned,int);
} dw_camera_control_ops;
/* Real POSIX/Linux sensor callbacks; constructing this value opens nothing.
 * No RKAIQ gamma callback is supplied: bind a typed provider separately. */
dw_camera_control_ops dw_camera_linux_control_ops(void);
typedef struct {
    dw_camera_control_ops ops;
    pthread_mutex_t mutex[2];
    int initialized;
} dw_camera_pipeline;
/* Initializing this wrapper allocates host mutexes only, never hardware. Caller
 * must quiesce users before destroy; supplied callback context remains caller-owned. */
int dw_camera_pipeline_init(dw_camera_pipeline *pipeline,const dw_camera_control_ops *ops);
void dw_camera_pipeline_destroy(dw_camera_pipeline *pipeline);
int dw_camera_pipeline_apply(dw_camera_pipeline *pipeline,const dw_camera_control_plan *plan);

typedef struct {
    void *context;
    /* Success transfers one opaque native frame lease to the caller. On failure
     * the provider retains/cleans all ownership, regardless of output value. */
    int (*acquire)(void *,unsigned,unsigned,unsigned,void **);
    int (*release)(void *,unsigned,unsigned,void *);
} dw_camera_frame_ops;
typedef struct {
    dw_camera_frame_ops ops;
    unsigned pipe,channel;
    void *handle;
    int owned;
} dw_camera_frame_lease;
/* Lease must initially be zeroed and may not be shared concurrently. Provider
 * context must outlive all leases. Release is idempotent even if native release
 * reports an error: ownership is uncertain then and must not be released twice. */
int dw_camera_frame_acquire(const dw_camera_frame_ops *ops,unsigned pipe,unsigned channel,
                            dw_camera_frame_lease *lease);
int dw_camera_frame_release(dw_camera_frame_lease *lease);
int dw_camera_with_frame(const dw_camera_frame_ops *ops,unsigned pipe,unsigned channel,
                          int (*consume)(void *,void *),void *context);
#endif
