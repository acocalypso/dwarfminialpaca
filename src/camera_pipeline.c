/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "camera_pipeline.h"
#include <limits.h>
#include <math.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static void reg(dw_camera_control_plan *plan,unsigned address,unsigned value) {
    plan->registers[plan->count++]=(dw_camera_register){(uint16_t)address,(uint8_t)value};
}
static int base(unsigned camera,dw_camera_control_plan *plan) {
    if(!plan || camera>1) return DW_CAM_INVALID;
    *plan=(dw_camera_control_plan){.camera=camera,
        .transport=camera?DW_CAM_I2C:DW_CAM_V4L2,
        .path=camera?"/dev/i2c-1":"/dev/v4l-subdev2",.i2c_address=camera?0x36:0,.delay_us=50000};
    return 0;
}
int dw_camera_plan_exposure(unsigned camera,double seconds,dw_camera_control_plan *plan) {
    if(!isfinite(seconds) || seconds<=0 || base(camera,plan)) return DW_CAM_INVALID;
    plan->exposure=1;plan->gamma_long=seconds>=.2;
    if(!camera) {
        double micros=seconds*1000000.0;
        if(!isfinite(micros) || micros>INT32_MAX) return DW_CAM_INVALID;
        plan->control_id=0x980916;plan->control_value=(int32_t)micros;
        /* These exact encodings are used by the sensor mode switch. They
         * cannot also be represented as ordinary native exposure durations. */
        if(plan->control_value==190000000 || plan->control_value==200000000) return DW_CAM_INVALID;
        return 0;
    }
    double ticks_value=seconds*1000000.0/13.4;
    if(!isfinite(ticks_value) || ticks_value>INT32_MAX) return DW_CAM_INVALID;
    uint32_t ticks=(uint32_t)ticks_value;
    uint32_t exposure_ticks=ticks<0xfff8?ticks:0xfff7;
    uint32_t frame_length,line_length;
    if(seconds<.033) {
        if(!exposure_ticks) exposure_ticks=1;
        frame_length=0x9c0;line_length=0x5a0;
    } else if(seconds<=.8766) {
        frame_length=ticks;line_length=0x5a0;
    } else {
        double line_value=seconds*107646729.0/65535.0;
        /* Vendor masks to16 bits; native guard prevents destructive wrapping. */
        if(!isfinite(line_value) || line_value>65535) return DW_CAM_INVALID;
        frame_length=0xffff;line_length=(uint32_t)line_value;
    }
    reg(plan,0x3502,exposure_ticks&255);reg(plan,0x3501,(exposure_ticks>>8)&255);
    reg(plan,0x380f,frame_length&255);reg(plan,0x380e,(frame_length>>8)&255);
    reg(plan,0x380d,line_length&255);reg(plan,0x380c,(line_length>>8)&255);
    return 0;
}
int dw_camera_plan_sensor_manual(unsigned camera,int manual,dw_camera_control_plan *plan) {
    if((manual!=0 && manual!=1) || base(camera,plan)) return DW_CAM_INVALID;
    plan->transport=DW_CAM_V4L2;
    plan->path=camera?"/dev/v4l-subdev5":"/dev/v4l-subdev2";
    plan->control_id=0x980916;
    plan->control_value=camera?(manual?90000000:100000000):(manual?190000000:200000000);
    plan->delay_us=100000;plan->mode_command=1;return 0;
}
int dw_camera_plan_gain(unsigned camera,int32_t gain,dw_camera_control_plan *plan) {
    if(gain<0 || base(camera,plan)) return DW_CAM_INVALID;
    if(!camera) {plan->control_id=0x980917;plan->control_value=gain;return 0;}
    uint32_t analog=(uint32_t)gain,digital=0x400;
    if(gain<71) {
        analog=0;digital=(uint32_t)((double)gain*1024.0/70.0);
        if(digital<20) digital=20;
    } else if(gain>=993) {
        double scaled=(double)gain*1024.0/992.0;
        if(scaled>0x3fff) return DW_CAM_INVALID; /* prevent register truncation */
        analog=992;digital=(uint32_t)scaled;
    }
    reg(plan,0x3508,(analog&0x3fff)>>6);reg(plan,0x3509,(analog&0x3c)<<2);
    reg(plan,0x350a,(digital&0x3fff)>>10);reg(plan,0x350b,(digital&0x3ff)>>2);
    reg(plan,0x350c,(digital&3)<<6);return 0;
}
int dw_camera_mini_exposure_readback(int32_t encoded_us,int32_t *readback_us) {
    if(!readback_us || encoded_us<=0 || encoded_us>=190000000)return DW_CAM_INVALID;
    uint32_t us=(uint32_t)encoded_us,lines=us*10u/267u,vmax,hmax=1980u,shutter=4u;
    if(us<33000u) {vmax=1250u;shutter=vmax-lines;}
    else if(us<=7700000u) {vmax=lines+2u;if(vmax>262143u)vmax=262143u;}
    else {vmax=262143u;hmax=(us/100u)*283u/10000u;}
    uint32_t result;
    if(vmax==1250u && hmax==1980u)result=(vmax-shutter)*267u/10u;
    else if(vmax==262143u) {
        /* Match the driver's32-bit intermediate overflow before division.
         * Fixing that overflow here would reject its actual hardware getter. */
        uint32_t wrapped=hmax*226800u;
        result=hmax*3500u+wrapped/7425u;
    } else result=(vmax*267u-534u)/10u;
    *readback_us=(int32_t)result;return 0;
}
int dw_camera_pipeline_init(dw_camera_pipeline *pipeline,const dw_camera_control_ops *ops) {
    if(!pipeline || !ops || !ops->delay_us || !ops->close) return DW_CAM_INVALID;
    *pipeline=(dw_camera_pipeline){.ops=*ops};
    if(pthread_mutex_init(&pipeline->mutex[0],NULL)) return DW_CAM_IO;
    if(pthread_mutex_init(&pipeline->mutex[1],NULL)) {
        pthread_mutex_destroy(&pipeline->mutex[0]);return DW_CAM_IO;
    }
    pipeline->initialized=1;return 0;
}
void dw_camera_pipeline_destroy(dw_camera_pipeline *pipeline) {
    if(!pipeline || !pipeline->initialized) return;
    pthread_mutex_destroy(&pipeline->mutex[0]);pthread_mutex_destroy(&pipeline->mutex[1]);
    pipeline->initialized=0;
}
int dw_camera_pipeline_apply(dw_camera_pipeline *pipeline,const dw_camera_control_plan *plan) {
    if(!pipeline || !pipeline->initialized || !plan || plan->camera>1 ||
       plan->count>6 || !plan->path) return DW_CAM_INVALID;
    dw_camera_control_ops *ops=&pipeline->ops;
    if((plan->transport==DW_CAM_V4L2 && (!ops->open_v4l2 || !ops->set_v4l2)) ||
       (plan->transport==DW_CAM_I2C && (!ops->open_i2c || !ops->write_i2c))) return DW_CAM_UNSUPPORTED;
    if(plan->transport!=DW_CAM_V4L2 && plan->transport!=DW_CAM_I2C) return DW_CAM_INVALID;
    if(plan->mode_command && ops->delay_us(ops->context,plan->delay_us)) return DW_CAM_IO;
    pthread_mutex_lock(&pipeline->mutex[plan->camera]);
    int status=DW_CAM_IO;
    if(!plan->mode_command && ops->delay_us(ops->context,plan->delay_us)) goto unlock;
    int fd=plan->transport==DW_CAM_V4L2?ops->open_v4l2(ops->context,plan->path):
           ops->open_i2c(ops->context,plan->path,plan->i2c_address);
    if(fd<0) goto unlock;
    status=0;
    if(plan->transport==DW_CAM_V4L2) {
        if(ops->set_v4l2(ops->context,fd,plan->control_id,plan->control_value)) status=DW_CAM_IO;
    } else {
        for(size_t i=0;i<plan->count;++i) {
            if(ops->write_i2c(ops->context,fd,plan->registers[i].address,plan->registers[i].value)) {
                status=DW_CAM_IO;break; /* project policy: stop partial programming on failure */
            }
        }
    }
    if(ops->close(ops->context,fd)) status=DW_CAM_IO;
unlock:
    pthread_mutex_unlock(&pipeline->mutex[plan->camera]);
    if(!status && plan->exposure && ops->gamma_profile &&
       ops->gamma_profile(ops->context,plan->camera,plan->gamma_long)) status=DW_CAM_IO;
    return status;
}
int dw_camera_frame_acquire(const dw_camera_frame_ops *ops,unsigned pipe,unsigned channel,
                            dw_camera_frame_lease *lease) {
    if(!ops || !ops->acquire || !ops->release || !lease || lease->owned) return DW_CAM_INVALID;
    void *handle=NULL;
    if(ops->acquire(ops->context,pipe,channel,1000,&handle)) return DW_CAM_IO;
    /* Opaque handles may be NULL: the native provider defines handle identity. */
    *lease=(dw_camera_frame_lease){.ops=*ops,.pipe=pipe,.channel=channel,.handle=handle,.owned=1};
    return 0;
}
int dw_camera_frame_release(dw_camera_frame_lease *lease) {
    if(!lease) return DW_CAM_INVALID;
    if(!lease->owned) return 0;
    void *handle=lease->handle;lease->owned=0;lease->handle=NULL;
    return lease->ops.release(lease->ops.context,lease->pipe,lease->channel,handle)?DW_CAM_IO:0;
}
int dw_camera_with_frame(const dw_camera_frame_ops *ops,unsigned pipe,unsigned channel,
                          int (*consume)(void *,void *),void *context) {
    if(!consume) return DW_CAM_INVALID;
    dw_camera_frame_lease lease={0};int status=dw_camera_frame_acquire(ops,pipe,channel,&lease);
    if(status) return status;
    status=consume(context,lease.handle);
    int released=dw_camera_frame_release(&lease);
    return status?status:released;
}

/* These are recovered Linux UAPI boundaries, not an RK SDK struct cast. */
static int linux_delay(void *context,unsigned microseconds) {
    (void)context;
    struct timespec duration={.tv_sec=microseconds/1000000,
                              .tv_nsec=(long)(microseconds%1000000)*1000};
    while(nanosleep(&duration,&duration)) if(errno!=EINTR) return -1;
    return 0;
}
static int linux_open_video(void *context,const char *path) {
    (void)context;return open(path,O_RDWR|O_CLOEXEC);
}
static int linux_video_control(void *context,int fd,uint32_t id,int32_t value) {
    (void)context;
    struct {uint32_t id;int32_t value;} control={id,value};
    _Static_assert(sizeof(control)==8,"Recovered V4L2 control ABI requires8 bytes");
    return ioctl(fd,0xc008561cUL,&control);
}
static int linux_open_sensor(void *context,const char *path,unsigned address) {
    (void)context;
    int fd=open(path,O_RDWR|O_CLOEXEC);
    if(fd<0) return -1;
    if(ioctl(fd,0x703UL,(unsigned long)address)<0) {
        int saved=errno;close(fd);errno=saved;return -1;
    }
    return fd;
}
static int linux_sensor_write(void *context,int fd,uint16_t address,uint8_t value) {
    (void)context;
    const uint8_t bytes[3]={(uint8_t)(address>>8),(uint8_t)address,value};
    /* A partial I2C message is an error; retrying its suffix would address the
     * wrong sensor register, so this is intentionally not a write_all loop. */
    return write(fd,bytes,sizeof(bytes))==(ssize_t)sizeof(bytes)?0:-1;
}
static int linux_close_sensor(void *context,int fd) {(void)context;return close(fd);}
dw_camera_control_ops dw_camera_linux_control_ops(void) {
    return (dw_camera_control_ops){.delay_us=linux_delay,.open_v4l2=linux_open_video,
        .set_v4l2=linux_video_control,.open_i2c=linux_open_sensor,
        .write_i2c=linux_sensor_write,.close=linux_close_sensor};
}
