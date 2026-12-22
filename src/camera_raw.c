/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "camera_raw.h"
#include <time.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <string.h>

/* Compiler-selected Linux UAPI, with independent current-binary ARM checks.
 * Host fixture ABI may differ and is intentionally not hardcoded to ARM. */
#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(struct v4l2_format)==204,"current ARM v4l2_format ABI");
_Static_assert(sizeof(struct v4l2_requestbuffers)==20,"current ARM requestbuffers ABI");
_Static_assert(VIDIOC_S_FMT==0xc0cc5605UL,"current ARM VIDIOC_S_FMT");
#if defined(__UCLIBC__)
_Static_assert(sizeof(struct v4l2_buffer)==68,"current ARM v4l2_buffer ABI");
_Static_assert(VIDIOC_DQBUF==0xc0445611UL,"current ARM VIDIOC_DQBUF");
#endif
#endif
_Static_assert(V4L2_PIX_FMT_SRGGB12==0x32314752,"current RG12 fourcc");
_Static_assert(V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE==9,"current capture type");

int dw_camera_raw_default_profile(unsigned camera,unsigned resolution,dw_camera_raw_profile *p) {
    if(!p||camera>1||resolution>3)return DW_RAW_INVALID;
    *p=(dw_camera_raw_profile){.path=camera?"/dev/video11":"/dev/video0",
        .width=!camera&&resolution==3?1280:1920,.height=!camera&&resolution==3?720:1080};
    return 0;
}
static int valid_ops(const dw_camera_raw_ops *o) {
    return o&&o->open&&o->close&&o->ioctl&&o->map&&o->unmap&&o->wait&&
        ((!o->prepare&&!o->unprepare)||(o->prepare&&o->unprepare));
}
int dw_camera_raw_init(dw_camera_raw *r,const dw_camera_raw_ops *ops) {
    if(!r||!valid_ops(ops))return DW_RAW_INVALID;
    memset(r,0,sizeof(*r));r->ops=*ops;r->fd=-1;r->initialized=1;return 0;
}
static int call(dw_camera_raw *r,unsigned long request,void *arg) {
    int result;
    do result=r->ops.ioctl(r->ops.context,r->fd,request,arg);while(result<0&&errno==EINTR);
    return result;
}
static void close_fd(dw_camera_raw *r,int *status) {
    if(r->fd<0)return;
    int fd=r->fd;r->fd=-1;
    /* A close error leaves ownership uncertain; never retry that descriptor. */
    if(r->ops.close(r->ops.context,fd)) *status=DW_RAW_IO;
}
int dw_camera_raw_stop(dw_camera_raw *r) {
    if(!r||!r->initialized||!valid_ops(&r->ops))return DW_RAW_INVALID;
    int status=0;
    if(r->stream_attempted&&r->fd>=0) {
        enum v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        r->stream_attempted=0;r->streaming=0;
        if(call(r,VIDIOC_STREAMOFF,&type)) {
            status=DW_RAW_IO;
            /* Closing first is the cancellation fallback when STREAMOFF fails;
             * do not trust an active DMA stream while releasing mappings. */
            close_fd(r,&status);
        }
    }
    for(unsigned i=0;i<r->buffer_count;++i) if(r->mappings[i].owned) {
        dw_camera_raw_mapping m=r->mappings[i];
        if(r->ops.unmap(r->ops.context,m.address,m.length))status=DW_RAW_IO;
        else r->mappings[i].owned=0;
    }
    if(r->buffers_requested&&r->fd>=0) {
        struct v4l2_requestbuffers request={0};
        request.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;request.memory=V4L2_MEMORY_MMAP;
        if(call(r,VIDIOC_REQBUFS,&request))status=DW_RAW_IO;
    }
    r->buffers_requested=0;
    close_fd(r,&status);
    int mapped=0;
    for(unsigned i=0;i<r->buffer_count;++i) if(r->mappings[i].owned) mapped=1;
    if(!mapped) r->buffer_count=0;
    if(r->prepared && !mapped) {
        if(r->ops.unprepare(r->ops.context))status=DW_RAW_IO;
        else r->prepared=0;
    }
    r->faulted=mapped || r->prepared;r->streaming=0;r->stream_attempted=0;return status;
}
static void buffer(struct v4l2_buffer *b,struct v4l2_plane *p,unsigned index,size_t length) {
    memset(b,0,sizeof(*b));memset(p,0,sizeof(*p));
    b->type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;b->memory=V4L2_MEMORY_MMAP;
    b->index=index;b->length=1;b->m.planes=p;p->length=(uint32_t)length;
}
int dw_camera_raw_start(dw_camera_raw *r,const dw_camera_raw_profile *p) {
    if(!r||!r->initialized||!p||!p->path||!p->width||!p->height||
        p->width>8192||p->height>8192||(p->bggr!=0 && p->bggr!=1)||
        (size_t)p->width*p->height>DW_IMAGE_FRAME_MAX_PIXELS)return DW_RAW_INVALID;
    if(r->fd>=0||r->prepared||r->streaming||r->buffer_count)return DW_RAW_BUSY;
    size_t path_size=strnlen(p->path,sizeof(r->path));
    if(!path_size||path_size>=sizeof(r->path))return DW_RAW_INVALID;
    memcpy(r->path,p->path,path_size+1);r->profile=*p;r->profile.path=r->path;
    r->faulted=0;int status=DW_RAW_IO;
    if(r->ops.prepare) {
        if(r->ops.prepare(r->ops.context,&r->profile))return DW_RAW_IO;
        r->prepared=1;
    }
    r->fd=r->ops.open(r->ops.context,r->path,O_RDWR|O_NONBLOCK|O_CLOEXEC);
    if(r->fd<0)goto failed;
    struct v4l2_format format={0};format.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    format.fmt.pix_mp.width=p->width;format.fmt.pix_mp.height=p->height;
    uint32_t pixel_format=p->bggr?V4L2_PIX_FMT_SBGGR12:V4L2_PIX_FMT_SRGGB12;
    format.fmt.pix_mp.pixelformat=pixel_format;
    if(call(r,VIDIOC_S_FMT,&format))goto failed;
    struct v4l2_pix_format_mplane *f=&format.fmt.pix_mp;
    if(format.type!=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE||f->width!=p->width||f->height!=p->height||
       f->pixelformat!=pixel_format||f->num_planes!=1||
       f->plane_fmt[0].bytesperline<(size_t)p->width*2||
       f->plane_fmt[0].bytesperline>SIZE_MAX/p->height||
       f->plane_fmt[0].sizeimage<(size_t)f->plane_fmt[0].bytesperline*p->height||
       f->plane_fmt[0].sizeimage>64u*1024u*1024u) {status=DW_RAW_FORMAT;goto failed;}
    r->stride=f->plane_fmt[0].bytesperline;r->size_image=f->plane_fmt[0].sizeimage;
    struct v4l2_requestbuffers request={0};request.count=3;
    request.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;request.memory=V4L2_MEMORY_MMAP;
    if(call(r,VIDIOC_REQBUFS,&request))goto failed;
    r->buffers_requested=1;
    if(!request.count||request.count>DW_RAW_MAX_BUFFERS){status=DW_RAW_FORMAT;goto failed;}
    r->buffer_count=request.count;
    for(unsigned i=0;i<r->buffer_count;++i) {
        struct v4l2_buffer b;struct v4l2_plane plane;buffer(&b,&plane,i,0);
        if(call(r,VIDIOC_QUERYBUF,&b))goto failed;
        if(b.index!=i||b.length!=1||plane.length<r->size_image||plane.length>64u*1024u*1024u) {
            status=DW_RAW_FORMAT;goto failed;
        }
        void *address=r->ops.map(r->ops.context,plane.length,PROT_READ|PROT_WRITE,
                                 MAP_SHARED,r->fd,(off_t)plane.m.mem_offset);
        if(address==MAP_FAILED)goto failed;
        r->mappings[i]=(dw_camera_raw_mapping){.address=address,.length=plane.length,.owned=1};
        if(call(r,VIDIOC_QBUF,&b))goto failed;
    }
    if(r->ops.pre_stream && r->ops.pre_stream(r->ops.pre_stream_context,&r->profile)) goto failed;
    enum v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    r->stream_attempted=1;
    if(call(r,VIDIOC_STREAMON,&type))goto failed;
    r->streaming=1;return 0;
failed:
    (void)dw_camera_raw_stop(r);return status;
}
static int64_t millis(void) {
    struct timespec now;if(clock_gettime(CLOCK_MONOTONIC,&now))return -1;
    return(int64_t)now.tv_sec*1000+now.tv_nsec/1000000;
}
int dw_camera_raw_capture(dw_camera_raw *r,unsigned timeout_ms,dw_camera_raw_frame *out) {
    if(!r||!out||!timeout_ms||timeout_ms>3600000)return DW_RAW_INVALID;
    if(out->image)return DW_RAW_BUSY;
    if(!r->initialized||!r->streaming||r->faulted)return DW_RAW_NOT_READY;
    int64_t now=millis();if(now<0)return DW_RAW_IO;
    int64_t deadline=now+timeout_ms;
    struct v4l2_buffer b;struct v4l2_plane plane;
    for(;;) {
        now=millis();if(now<0)return DW_RAW_IO;
        if(now>=deadline)return DW_RAW_TIMEOUT;
        int ready=r->ops.wait(r->ops.context,r->fd,(unsigned)(deadline-now));
        if(!ready)return DW_RAW_TIMEOUT;
        if(ready<0){if(errno==EINTR)continue;return DW_RAW_IO;}
        buffer(&b,&plane,0,0);
        if(!call(r,VIDIOC_DQBUF,&b))break;
        if(errno!=EAGAIN)return DW_RAW_IO;
    }
    if(b.index>=r->buffer_count||!r->mappings[b.index].owned) {
        r->faulted=1;return DW_RAW_FORMAT;
    }
    dw_camera_raw_mapping *mapping=&r->mappings[b.index];
    int status=0;dw_image_frame *image=NULL;
    size_t required=(size_t)(r->profile.height-1)*r->stride+(size_t)r->profile.width*2;
    if(b.type!=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE||b.memory!=V4L2_MEMORY_MMAP||b.length!=1||
       plane.length>mapping->length||plane.length<r->size_image||plane.bytesused>mapping->length||plane.bytesused>plane.length||
       plane.data_offset>plane.bytesused||required>plane.bytesused-plane.data_offset)
        status=DW_RAW_FORMAT;
    else if(b.flags&V4L2_BUF_FLAG_ERROR)status=DW_RAW_IO;
    else {
        unsigned source=b.flags&V4L2_BUF_FLAG_TSTAMP_SRC_MASK;
        double stamp=NAN;
        if((b.flags&V4L2_BUF_FLAG_TIMESTAMP_MASK)==V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC &&
           (source==V4L2_BUF_FLAG_TSTAMP_SRC_SOE || source==V4L2_BUF_FLAG_TSTAMP_SRC_EOF) &&
           b.timestamp.tv_sec>=0 && b.timestamp.tv_usec>=0 && b.timestamp.tv_usec<1000000)
            stamp=b.timestamp.tv_sec+b.timestamp.tv_usec/1e6;
        image=dw_image_frame_copy_timed_le16((const uint8_t*)mapping->address+plane.data_offset,
            plane.bytesused-plane.data_offset,r->stride,r->profile.width,r->profile.height,12,
            stamp,source==V4L2_BUF_FLAG_TSTAMP_SRC_EOF);
        if(!image)status=errno==ENOMEM?DW_RAW_MEMORY:DW_RAW_FORMAT;
    }
    /* Requeue even a corrupt-but-valid-index frame; transfer only the safe copy. */
    struct v4l2_buffer queued;struct v4l2_plane queued_plane;
    buffer(&queued,&queued_plane,b.index,mapping->length);
    if(call(r,VIDIOC_QBUF,&queued)) {
        dw_image_frame_release(image);r->faulted=1;return DW_RAW_IO;
    }
    if(status){dw_image_frame_release(image);return status;}
    *out=(dw_camera_raw_frame){.image=image,.sequence=b.sequence,.flags=b.flags,
        .timestamp=b.timestamp,.field=b.field};
    return 0;
}
void dw_camera_raw_frame_release(dw_camera_raw_frame *f) {
    if(!f)return;
    dw_image_frame_release(f->image);memset(f,0,sizeof(*f));
}
static int linux_open(void *c,const char*p,int flags){(void)c;return open(p,flags);}
static int linux_close(void*c,int fd){(void)c;return close(fd);}
static int linux_ioctl(void*c,int fd,unsigned long request,void*arg){
    (void)c;
#if defined(__arm__) && !defined(__UCLIBC__)
    /* Do not pass time64 capture buffers to the observed Mini time32 kernel.
     * Injectable fixture ops still exercise the generic worker on this ABI. */
    if(request==VIDIOC_QUERYBUF || request==VIDIOC_QBUF || request==VIDIOC_DQBUF) {
        errno=ENOTSUP;return -1;
    }
#endif
    return ioctl(fd,request,arg);
}
static void *linux_map(void*c,size_t n,int prot,int flags,int fd,off_t offset){(void)c;return mmap(NULL,n,prot,flags,fd,offset);}
static int linux_unmap(void*c,void*p,size_t n){(void)c;return munmap(p,n);}
static int linux_wait(void*c,int fd,unsigned ms){(void)c;struct pollfd p={.fd=fd,.events=POLLIN|POLLPRI};
    int status=poll(&p,1,(int)ms);if(status<=0)return status;
    if(p.revents&(POLLERR|POLLHUP|POLLNVAL)){errno=EIO;return -1;}
    return(p.revents&(POLLIN|POLLPRI))?1:0;}
dw_camera_raw_ops dw_camera_raw_linux_ops(void){return(dw_camera_raw_ops){.open=linux_open,.close=linux_close,
    .ioctl=linux_ioctl,.map=linux_map,.unmap=linux_unmap,.wait=linux_wait};}
