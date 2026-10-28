/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_RAW_H
#define DW_CAMERA_RAW_H
#include "image_frame.h"
#include <sys/types.h>
#include <sys/time.h>
#include <stddef.h>
#include <stdint.h>
enum {DW_RAW_INVALID=-40,DW_RAW_IO=-41,DW_RAW_FORMAT=-42,DW_RAW_TIMEOUT=-43,
      DW_RAW_BUSY=-44,DW_RAW_NOT_READY=-45,DW_RAW_MEMORY=-46};
typedef struct {const char *path;unsigned width,height;int bggr;} dw_camera_raw_profile;
/* Explicit descriptor construction opens nothing. Additional negotiated sizes
 * may be supplied explicitly; these defaults are observations, not sensorlimits. */
int dw_camera_raw_default_profile(unsigned camera,unsigned resolution,dw_camera_raw_profile *);
typedef struct {
    void *context;
    int (*open)(void *,const char *,int);
    int (*close)(void *,int);
    int (*ioctl)(void *,int,unsigned long,void *);
    void *(*map)(void *,size_t,int,int,int,off_t);
    int (*unmap)(void *,void *,size_t); /* Failure retains mapping for retry. */
    /* Return1 readable,0 timeout,-1 error with errno. */
    int (*wait)(void *,int,unsigned);
    /* Optional paired preparation lease. Caller/provider owns camera-exclusive
     * mode, compact_test0, CMOS mode and any shared-system prerequisite. No AIQ
     * struct or order is guessed; absence means caller already prepared it.
     * A failed prepare transfers no ownership; provider cleans partial work. */
    int (*prepare)(void *,const dw_camera_raw_profile *);
    int (*unprepare)(void *); /* Failure retains preparation; retryable. */
    /* Optional application policy hook after negotiated format and all queued
     * buffers, immediately before STREAMON. It can program exposure controls
     * after preparation/S_FMT effects. Failure unwinds the new stream setup.
     * This ordering is software policy; sensor timing remains unverified. */
    void *pre_stream_context;
    int (*pre_stream)(void *,const dw_camera_raw_profile *);
} dw_camera_raw_ops;
#define DW_RAW_MAX_BUFFERS 16
typedef struct {void *address;size_t length;int owned;} dw_camera_raw_mapping;
typedef struct {
    dw_camera_raw_ops ops;
    dw_camera_raw_profile profile;
    char path[4096];
    int initialized,fd,prepared,buffers_requested,stream_attempted,streaming,faulted;
    unsigned buffer_count;
    size_t stride,size_image;
    dw_camera_raw_mapping mappings[DW_RAW_MAX_BUFFERS];
} dw_camera_raw;
typedef struct {
    dw_image_frame *image; /* owned immutable right-justified12-bit samples */
    uint32_t sequence,flags;
    struct timeval timestamp; /* clock domain indicated by V4L2 flags, not UTC */
    unsigned field;
} dw_camera_raw_frame;
/* Natural Linux UAPI calls only; this constructor opens no device. */
dw_camera_raw_ops dw_camera_raw_linux_ops(void);
/* Caller serializes start/capture/stop. Owned output images can outlive stop.
 * Initialize once; provider/context must remain live until stop completes. */
int dw_camera_raw_init(dw_camera_raw *,const dw_camera_raw_ops *);
int dw_camera_raw_start(dw_camera_raw *,const dw_camera_raw_profile *);
/* timeout1..3600000ms is an application wait bound, not an exposure limit.
 * RG12 is SRGGB12 (RGGB),16-bitLE containers, native MaxADU4095. No scaling.
 * Output frame must initially be zeroed; release is idempotent.
 * On malformeddriveroutput no image transfers; validdequeuedindex is requeued.
 * Requeue failure faults the stream and requires stop; never publish stale data. */
int dw_camera_raw_capture(dw_camera_raw *,unsigned timeout_ms,dw_camera_raw_frame *);
void dw_camera_raw_frame_release(dw_camera_raw_frame *);
int dw_camera_raw_stop(dw_camera_raw *);
/* Stop reports failed cleanup and retains failed mappings/preparation for an
 * explicit retry. New streams remain BUSY until that ownership is resolved. */
#endif
