/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "image_frame.h"
#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <math.h>

struct dw_image_frame {
    atomic_uint references;
    unsigned width,height,bit_depth;
    size_t count;
    double timestamp;
    int end_of_frame;
    uint16_t pixels[];
};
static int multiply(size_t a,size_t b,size_t *out) {
    if(b && a>SIZE_MAX/b) return -1;
    *out=a*b;return 0;
}
static int add(size_t a,size_t b,size_t *out) {
    if(a>SIZE_MAX-b) return -1;
    *out=a+b;return 0;
}
dw_image_frame *dw_image_frame_copy_le16(const void *data,size_t length,
    size_t stride,unsigned width,unsigned height,unsigned bit_depth) {
    return dw_image_frame_copy_timed_le16(data,length,stride,width,height,bit_depth,NAN,0);
}
double dw_image_frame_start(const dw_image_frame *frame,double duration) {
    if(!frame)return NAN;
    return frame->timestamp-(frame->end_of_frame?duration:0);
}
dw_image_frame *dw_image_frame_copy_timed_le16(const void *data,size_t length,
    size_t stride,unsigned width,unsigned height,unsigned bit_depth,
    double timestamp,int end_of_frame) {
    if(!data || !width || !height || !bit_depth || bit_depth>16) {errno=EINVAL;return NULL;}
    size_t count,row_bytes,prefix,needed,pixel_bytes,total;
    if(multiply(width,height,&count) || multiply(width,2,&row_bytes)) {errno=EOVERFLOW;return NULL;}
    if(count>DW_IMAGE_FRAME_MAX_PIXELS) {errno=EFBIG;return NULL;}
    if(stride<row_bytes) {errno=EINVAL;return NULL;}
    if(multiply(height-1,stride,&prefix) || add(prefix,row_bytes,&needed) ||
       multiply(count,sizeof(uint16_t),&pixel_bytes) ||
       add(sizeof(dw_image_frame),pixel_bytes,&total)) {errno=EOVERFLOW;return NULL;}
    if(length<needed) {errno=EINVAL;return NULL;}
    dw_image_frame *frame=malloc(total);
    if(!frame) {errno=ENOMEM;return NULL;}
    atomic_init(&frame->references,1);
    frame->timestamp=timestamp;frame->end_of_frame=end_of_frame;
    frame->width=width;frame->height=height;frame->bit_depth=bit_depth;frame->count=count;
    const uint8_t *bytes=data;
    unsigned maximum=(1u<<bit_depth)-1u;
    for(unsigned y=0;y<height;++y) {
        const uint8_t *row=bytes+(size_t)y*stride;
        for(unsigned x=0;x<width;++x) {
            unsigned sample=(unsigned)row[(size_t)x*2] | ((unsigned)row[(size_t)x*2+1]<<8);
            if(sample>maximum) {free(frame);errno=EBADMSG;return NULL;}
            frame->pixels[(size_t)y*width+x]=(uint16_t)sample;
        }
    }
    return frame;
}
dw_image_frame *dw_image_frame_retain(dw_image_frame *frame) {
    if(!frame) return NULL;
    unsigned references=atomic_load_explicit(&frame->references,memory_order_relaxed);
    for(;;) {
        if(references==UINT_MAX) {errno=EOVERFLOW;return NULL;}
        if(atomic_compare_exchange_weak_explicit(&frame->references,&references,references+1,
            memory_order_relaxed,memory_order_relaxed)) return frame;
    }
}
void dw_image_frame_release(dw_image_frame *frame) {
    if(frame && atomic_fetch_sub_explicit(&frame->references,1,memory_order_acq_rel)==1) free(frame);
}
unsigned dw_image_frame_width(const dw_image_frame *frame) {return frame?frame->width:0;}
unsigned dw_image_frame_height(const dw_image_frame *frame) {return frame?frame->height:0;}
unsigned dw_image_frame_bit_depth(const dw_image_frame *frame) {return frame?frame->bit_depth:0;}
size_t dw_image_frame_pixel_count(const dw_image_frame *frame) {return frame?frame->count:0;}
int dw_image_frame_pixel(const dw_image_frame *frame,unsigned x,unsigned y,uint16_t *value) {
    if(!frame || !value) {errno=EINVAL;return -1;}
    if(x>=frame->width || y>=frame->height) {errno=ERANGE;return -1;}
    *value=frame->pixels[(size_t)y*frame->width+x];return 0;
}
