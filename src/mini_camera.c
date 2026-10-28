/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mini_camera.h"
#include "camera_binding.h"
#include "camera_prepare.h"
#include "temperature.h"
#include <time.h>
#include <linux/videodev2.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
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
    unsigned sensor;
    const char *path;
    uint32_t pixel_format;
    int manual_owned,original_manual;
    int format_fd;
};
static int format_io(dw_mini_camera *camera,unsigned long request,struct v4l2_format *format) {
    if(camera->format_fd>=0)return ioctl(camera->format_fd,request,format);
    int fd=open(camera->path,(request==VIDIOC_G_FMT?O_RDONLY:O_RDWR)|O_NONBLOCK|O_CLOEXEC);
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
static int snapshot(dw_mini_camera *camera,struct v4l2_format *format) {
    memset(format,0,sizeof *format);format->type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    return format_io(camera,VIDIOC_G_FMT,format);
}
static int probe(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;struct v4l2_format format;int compact;
    if(camera->compact_owned || camera->format_owned || strcmp(profile->path,camera->path) ||
       camera->sensor>1)return -1;
    int opened=camera->sensor && camera->format_fd<0;
    if(opened) {
        camera->format_fd=open(camera->path,O_RDWR|O_NONBLOCK|O_CLOEXEC);
        if(camera->format_fd<0)return -1;
    }
    if(snapshot(camera,&format) || camera->compact.read_compact(NULL,camera->sensor,&compact))goto failed;
    const struct v4l2_pix_format_mplane *p=&format.fmt.pix_mp;
    if(p->width!=1920 || p->height!=1080 || p->pixelformat!=camera->pixel_format || p->num_planes!=1) {
        errno=ENOTSUP;goto failed;
    }
    return 0;
failed:
    if(opened) {
        int fd=camera->format_fd,saved=errno;camera->format_fd=-1;
        (void)close(fd);errno=saved;
    }
    return -1;
}
static int unprepare(void *context) {
    dw_mini_camera *camera=context;
    if(camera->manual_owned) {
        int fd=open("/dev/v4l-subdev5",O_RDWR|O_CLOEXEC);
        if(fd<0)return -1;
        struct v4l2_control control={.id=0x980916,.value=camera->original_manual};
        int status=ioctl(fd,VIDIOC_S_CTRL,&control);if(close(fd))status=-1;
        if(status)return -1;
        camera->manual_owned=0;
    }
    if(camera->compact_owned) {
        if(camera->compact.write_compact(NULL,camera->sensor,camera->original_compact))return -1;
        camera->compact_owned=0;
    }
    if(camera->format_owned) {
        struct v4l2_format restored=camera->prior,actual;
        if(format_io(camera,VIDIOC_S_FMT,&restored) || snapshot(camera,&actual) || !same_layout(&camera->prior,&actual))return -1;
        camera->format_owned=0;
    }
    return 0;
}
static int release_camera(void *context) {
    dw_mini_camera *camera=context;
    if(unprepare(context))return -1;
    if(camera->format_fd>=0) {
        int fd=camera->format_fd;camera->format_fd=-1;
        if(close(fd))return -1;
    }
    return 0;
}
static int prepare(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;
    /* The wide connection keeps one non-stream file description through format
     * snapshot, RAW capture and restoration. Reopen only after a full release. */
    if(probe(context,profile) || snapshot(camera,&camera->prior) ||
       camera->compact.read_compact(NULL,camera->sensor,&camera->original_compact))goto failed;
    if(camera->sensor) {
        int fd=open("/dev/v4l-subdev5",O_RDONLY|O_CLOEXEC);
        if(fd<0)goto failed;
        struct v4l2_control control={.id=0x980916};
        int status=ioctl(fd,VIDIOC_G_CTRL,&control);if(close(fd))status=-1;
        if(status)goto failed;
        camera->original_manual=control.value;camera->manual_owned=1;
    }
    camera->compact_owned=camera->format_owned=1;
    camera->prepare_error=camera->compact.write_compact(NULL,camera->sensor,0);
    /* Transfer the restoration lease even on an uncertain sysfs write. The
     * pre-stream gate rejects it; RAW stop then retries owned cleanup normally. */
    return 0;
failed:
    return -1;
}
static int wide_raw_open(void *context,const char *path,int flags) {
    dw_mini_camera *camera=context;
    if(camera->format_fd<0 || strcmp(path,camera->path) || (flags&O_ACCMODE)!=O_RDWR) {
        errno=EINVAL;return -1;
    }
    /* Duplicate the same V4L2 file description, including queue ownership.
     * RAW closes this descriptor before unprepare restores the format. Abort or
     * disconnect releases the remaining non-stream connection descriptor. */
    int fd=dup(camera->format_fd);
    if(fd>=0 && fcntl(fd,F_SETFD,FD_CLOEXEC)) {
        int saved=errno;(void)close(fd);errno=saved;return -1;
    }
    return fd;
}
static int pre_stream(void *context,const dw_camera_raw_profile *profile) {
    dw_mini_camera *camera=context;(void)profile;
    return camera->prepare_error;
}
static int duration(void *context,double requested,double *reported) {
    dw_mini_camera *camera=context;dw_camera_control_plan plan;
    if(dw_camera_plan_exposure(camera->sensor,requested,&plan))return -1;
    if(!camera->sensor)*reported=plan.control_value/1000000.0;
    else {
        unsigned ticks=plan.registers[0].value+256u*plan.registers[1].value;
        unsigned line=plan.registers[4].value+256u*plan.registers[5].value;
        *reported=ticks*(requested<=.8766?13.4e-6:line/107646729.0);
    }
    return 0;
}
static int temperature(void *context,double *celsius) {
    (void)context;
    /* Mini camera telemetry follows the CPU temperature, as in official DWARF.
     * This is not a separate image-sensor thermometer or cooler setpoint. */
    return dw_temperature_read_millicelsius("/sys/class/thermal/thermal_zone0/temp",celsius);
}
static int wide_plan(void *context,double seconds,int gain,dw_camera_control_plan plans[3]) {
    (void)context;
    if(gain<0 || gain>2500 || dw_camera_plan_sensor_manual(1,1,&plans[0]) ||
       dw_camera_plan_gain(1,gain,&plans[1]) || dw_camera_plan_exposure(1,seconds,&plans[2]))return -1;
    plans[1].i2c_address=plans[2].i2c_address=0x21;
    /* Mini 1.1.4.19's OS02K10 driver floors the low-gain digital code at 530,
     * unlike the older wide profile's 20. Preserve its analog/digital mapping. */
    if(gain<=70) {
        unsigned digital=(unsigned)(gain*1024/70);if(digital<530)digital=530;
        plans[1].registers[2].value=(uint8_t)(digital>>10);
        plans[1].registers[3].value=(uint8_t)(digital>>2);
        plans[1].registers[4].value=(uint8_t)((digital&3)<<6);
    }
    return 0;
}
/* Addressed messages leave the kernel driver's binding intact; the sensor
 * manual-mode gate excludes automatic register writes during capture. */
static int wide_open(void *context,const char *path,unsigned address) {
    (void)context;
    if(strcmp(path,"/dev/i2c-1") || address!=0x21) {errno=EINVAL;return -1;}
    return open(path,O_RDWR|O_CLOEXEC);
}
static int wide_write(void *context,int fd,uint16_t reg,uint8_t value) {
    (void)context;
    uint8_t bytes[3]={(uint8_t)(reg>>8),(uint8_t)reg,value};
    struct i2c_msg message={.addr=0x21,.len=3,.buf=bytes};
    struct i2c_rdwr_ioctl_data transfer={.msgs=&message,.nmsgs=1};
    return ioctl(fd,I2C_RDWR,&transfer)==1?0:-1;
}
static int wide_verify(const dw_camera_control_plan plans[3]) {
    int fd=open("/dev/i2c-1",O_RDWR|O_CLOEXEC);if(fd<0)return -1;
    int status=0;
    for(unsigned p=1;p<3 && !status;++p)for(size_t i=0;i<plans[p].count && !status;++i) {
        uint16_t reg=plans[p].registers[i].address;
        uint8_t address[2]={(uint8_t)(reg>>8),(uint8_t)reg},value=0;
        struct i2c_msg messages[2]={{.addr=0x21,.len=2,.buf=address},
            {.addr=0x21,.flags=I2C_M_RD,.len=1,.buf=&value}};
        struct i2c_rdwr_ioctl_data transfer={.msgs=messages,.nmsgs=2};
        if(ioctl(fd,I2C_RDWR,&transfer)!=2 || value!=plans[p].registers[i].value) {errno=EIO;status=-1;}
    }
    if(close(fd))status=-1;
    return status;
}
static int verify_controls(void *context,const dw_camera_control_plan plans[3]) {
    dw_mini_camera *camera=context;
    if(camera->sensor)return wide_verify(plans);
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
static dw_mini_camera *create_camera(dw_controller *controller,unsigned sensor,
    dw_camera_frame_observer observer,void *observer_context) {
#if defined(__arm__) && !defined(__UCLIBC__)
    /* Mini kernel uses the time32 V4L2 buffer ABI. The static musl build has
     * time64 buffers; do not issue its different ioctl number to this device. */
    (void)controller;(void)observer;(void)observer_context;errno=ENOTSUP;return NULL;
#endif
    dw_mini_camera *camera=calloc(1,sizeof *camera);if(!camera)return NULL;
    camera->format_fd=-1;
    camera->sensor=sensor;camera->path=sensor?"/dev/video11":"/dev/video0";
    camera->pixel_format=sensor?V4L2_PIX_FMT_SBGGR12:V4L2_PIX_FMT_SRGGB12;
    camera->compact=dw_camera_prepare_linux_ops();
    dw_camera_binding_config config={
        .capabilities={.width=1920,.height=1080,.gain_min=0,.gain_max=240,
            .sensor_name="IMX662",
            .pixel_size_x=2.9,.pixel_size_y=2.9,
            .exposure_min=0.000027,.exposure_max=189.999999,.exposure_resolution=0.000001},
        /* Drain startup at a short exposure, then fence the requested image by
         * its monotonic V4L2 timestamp. Never drain four full-length exposures. */
        .deadline_ms=1000000,.context=camera,.probe=probe,.duration=duration,.temperature=temperature,
        .job={.observer_context=observer_context,.observe_frame=observer,
            .camera=0,.controls_after_stream=1,.discard_frames=4,.startup_exposure_seconds=.01,
            .require_forward_sequence=1,.verify_controls=verify_controls,
            .profile={.path="/dev/video0",.width=1920,.height=1080},
            .raw_ops=dw_camera_raw_linux_ops(),.control_ops=dw_camera_linux_control_ops()}};
    config.job.control_ops.context=camera;
    if(sensor) {
        config.capabilities.gain_min=0;config.capabilities.gain_max=2500;
        strcpy(config.capabilities.sensor_name,"OS02K10");
        config.capabilities.exposure_min=.000014;config.capabilities.exposure_max=30;
        config.capabilities.bayer_offset_x=config.capabilities.bayer_offset_y=1;
        config.job.camera=1;config.job.profile.path=camera->path;config.job.profile.bggr=1;
        /* EOF frames may have integrated before the final I2C writes despite
         * a timestamp after the programming transaction began. Allow three
         * 30-fps periods after readback, retaining the long-exposure fence. */
        config.job.control_settle_ms=100;
        config.job.plan_controls=wide_plan;
        config.job.raw_ops.open=wide_raw_open;
        config.release=release_camera;
        config.job.control_ops.open_i2c=wide_open;config.job.control_ops.write_i2c=wide_write;
    }
    config.job.raw_ops.context=camera;config.job.raw_ops.prepare=prepare;
    config.job.raw_ops.unprepare=unprepare;config.job.raw_ops.pre_stream=pre_stream;
    config.job.raw_ops.pre_stream_context=camera;
    camera->binding=dw_camera_binding_create(controller,&config);
    if(!camera->binding){free(camera);return NULL;}
    return camera;
}
dw_mini_camera *dw_mini_camera_create(dw_controller *controller) {
    return create_camera(controller,0,NULL,NULL);
}
dw_mini_camera *dw_mini_camera_create_observed(dw_controller *controller,
    dw_camera_frame_observer observer,void *observer_context) {
    return create_camera(controller,0,observer,observer_context);
}
dw_mini_camera *dw_mini_wide_camera_create(dw_controller *controller) {
    return create_camera(controller,1,NULL,NULL);
}
int dw_mini_camera_destroy(dw_mini_camera *camera) {
    if(!camera)return 0;
    if(dw_camera_binding_destroy(camera->binding))return -1;
    free(camera);return 0;
}
