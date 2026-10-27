/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mini_camera.h"
#include "camera_binding.h"
#include "camera_prepare.h"
#include "temperature.h"
#include <time.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct dw_mini_camera {
    dw_camera_binding *binding;
    dw_camera_prepare_ops compact;
    struct v4l2_format prior;
    int original_compact,compact_owned,format_owned,prepare_error;
};
static int format_io(unsigned long request,struct v4l2_format *format) {
    int fd=open("/dev/video0",(request==VIDIOC_G_FMT?O_RDONLY:O_RDWR)|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return -1;
    int status=ioctl(fd,request,format),saved=errno;
    if(close(fd) && !status)return -1;
    errno=saved;return status;
}
static int same_layout(const struct v4l2_format *a,const struct v4l2_format *b) {
    const struct v4l2_pix_format_mplane *x=&a->fmt.pix_mp,*y=&b->fmt.pix_mp;
    return a->type==b->type && x->width==y->width && x->height==y->height &&
        x->pixelformat==y->pixelformat && x->num_planes==y->num_planes &&
        x->plane_fmt[0].bytesperline==y->plane_fmt[0].bytesperline &&
        x->plane_fmt[0].sizeimage==y->plane_fmt[0].sizeimage;
}
static int snapshot(struct v4l2_format *format) {
    memset(format,0,sizeof *format);format->type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    return format_io(VIDIOC_G_FMT,format);
}
static int probe(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;struct v4l2_format format;int compact;
    if(camera->compact_owned || camera->format_owned || strcmp(profile->path,"/dev/video0") ||
       snapshot(&format) || camera->compact.read_compact(NULL,0,&compact))return -1;
    const struct v4l2_pix_format_mplane *p=&format.fmt.pix_mp;
    if(p->width!=1920 || p->height!=1080 || p->pixelformat!=V4L2_PIX_FMT_SRGGB12 || p->num_planes!=1) {
        errno=ENOTSUP;return -1;
    }
    return 0;
}
static int unprepare(void *context) {
    dw_mini_camera *camera=context;
    if(camera->compact_owned) {
        if(camera->compact.write_compact(NULL,0,camera->original_compact))return -1;
        camera->compact_owned=0;
    }
    if(camera->format_owned) {
        struct v4l2_format restored=camera->prior,actual;
        if(format_io(VIDIOC_S_FMT,&restored) || snapshot(&actual) || !same_layout(&camera->prior,&actual))return -1;
        camera->format_owned=0;
    }
    return 0;
}
static int prepare(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;
    if(probe(context,profile) || snapshot(&camera->prior) ||
       camera->compact.read_compact(NULL,0,&camera->original_compact))return -1;
    camera->compact_owned=camera->format_owned=1;
    camera->prepare_error=camera->compact.write_compact(NULL,0,0);
    /* Transfer the restoration lease even on an uncertain sysfs write. The
     * pre-stream gate rejects it; RAW stop then retries owned cleanup normally. */
    return 0;
}
static int pre_stream(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;(void)profile;
    return camera->prepare_error;
}
static int duration(void *context,double requested,double *reported) {
    dw_camera_control_plan plan;(void)context;
    if(dw_camera_plan_exposure(0,requested,&plan))return -1;
    *reported=plan.control_value/1000000.0;return 0;
}
static int temperature(void *context,double *celsius) {
    (void)context;
    /* Mini camera telemetry follows the CPU temperature, as in official DWARF.
     * This is not a separate image-sensor thermometer or cooler setpoint. */
    return dw_temperature_read_millicelsius("/sys/class/thermal/thermal_zone0/temp",celsius);
}
static int verify_controls(void *context,const dw_camera_control_plan plans[3]) {
    (void)context;
    int32_t expected;
    if(dw_camera_mini_exposure_readback(plans[2].control_value,&expected) || expected<=0)return -1;
    int fd=open("/dev/v4l-subdev2",O_RDONLY|O_CLOEXEC);
    if(fd<0)return -1;
    /* These are the module's volatile hardware getters, not the writable
     * control cache (whose gain value is decremented by the vendor driver). */
    struct v4l2_control gain={.id=0x980919},exposure={.id=0x980918};
    int status=ioctl(fd,VIDIOC_G_CTRL,&gain);
    if(!status)status=ioctl(fd,VIDIOC_G_CTRL,&exposure);
    if(close(fd))status=-1;
    if(!status && (gain.value!=plans[1].control_value || exposure.value!=expected)) {
        errno=EIO;status=-1;
    }
    return status;
}
dw_mini_camera *dw_mini_camera_create(dw_controller *controller) {
    return dw_mini_camera_create_observed(controller,NULL,NULL);
}
dw_mini_camera *dw_mini_camera_create_observed(dw_controller *controller,
    dw_camera_frame_observer observer,void *observer_context) {
#if defined(__arm__) && !defined(__UCLIBC__)
    /* Mini kernel uses the time32 V4L2 buffer ABI. The static musl build has
     * time64 buffers; do not issue its different ioctl number to this device. */
    (void)controller;(void)observer;(void)observer_context;errno=ENOTSUP;return NULL;
#endif
    dw_mini_camera *camera=calloc(1,sizeof *camera);if(!camera)return NULL;
    camera->compact=dw_camera_prepare_linux_ops();
    dw_camera_binding_config config={
        .capabilities={.width=1920,.height=1080,.gain_min=0,.gain_max=240,
            .sensor_name="IMX662",
            .pixel_size_x=2.9,.pixel_size_y=2.9,
            .exposure_min=0.000027,.exposure_max=189.999999,.exposure_resolution=0.000001},
        /* Three queued buffers plus one integration may predate controls.
         * Drain four frames; optical/sensor latch timing still needs validation.
         * Five frames at the advertised maximum fit inside this bound. */
        .deadline_ms=1000000,.context=camera,.probe=probe,.duration=duration,.temperature=temperature,
        .job={.observer_context=observer_context,.observe_frame=observer,
            .camera=0,.controls_after_stream=1,.discard_frames=4,.require_forward_sequence=1,.verify_controls=verify_controls,
            .profile={"/dev/video0",1920,1080},
            .raw_ops=dw_camera_raw_linux_ops(),.control_ops=dw_camera_linux_control_ops()}};
    config.job.raw_ops.context=camera;config.job.raw_ops.prepare=prepare;
    config.job.raw_ops.unprepare=unprepare;config.job.raw_ops.pre_stream=pre_stream;
    config.job.raw_ops.pre_stream_context=camera;
    camera->binding=dw_camera_binding_create(controller,&config);
    if(!camera->binding){free(camera);return NULL;}
    return camera;
}
int dw_mini_camera_destroy(dw_mini_camera *camera) {
    if(!camera)return 0;
    if(dw_camera_binding_destroy(camera->binding))return -1;
    free(camera);return 0;
}
