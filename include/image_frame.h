/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_IMAGE_FRAME_H
#define DW_IMAGE_FRAME_H
#include <stddef.h>
#include <stdint.h>

/* An allocation policy for owned copies, not a physical sensor specification. */
#define DW_IMAGE_FRAME_MAX_PIXELS ((size_t)32 * 1024 * 1024)
typedef struct dw_image_frame dw_image_frame;

/* Copy unsigned, right-justified samples from a strided little-endian 16-bit
 * container. Valid bit_depth is 1..16. Padding is ignored; length must cover
 * (height-1)*stride + width*2 bytes, without requiring final-row padding.
 * The source can be changed/freed after return. The returned frame owns one
 * reference and never changes its metadata or pixels.
 * NULL errors: EINVAL geometry/stride/arguments, EOVERFLOW size arithmetic,
 * EFBIG pixel policy, EBADMSG sample exceeds bit depth, ENOMEM allocation. */
dw_image_frame *dw_image_frame_copy_le16(const void *data, size_t length,
    size_t stride, unsigned width, unsigned height, unsigned bit_depth);

/* Optional immutable CLOCK_MONOTONIC metadata, in seconds. EOF timestamps
 * yield an estimate of integration start using the reported duration. */
dw_image_frame *dw_image_frame_copy_timed_le16(const void *data,size_t length,
    size_t stride,unsigned width,unsigned height,unsigned bit_depth,
    double timestamp,int end_of_frame);
double dw_image_frame_start(const dw_image_frame *frame,double duration);

/* Retain requires an already live reference, or external synchronization that
 * keeps one alive. It cannot resurrect an unowned pointer during final release.
 * NULL is accepted. Retain returns NULL/EOVERFLOW on reference-count overflow.
 * Callers publish/share their references using their own synchronization. */
dw_image_frame *dw_image_frame_retain(dw_image_frame *frame);
void dw_image_frame_release(dw_image_frame *frame);

/* NULL metadata reads return zero. Pixel access returns 0, or -1/EINVAL for a
 * NULL frame/output, or -1/ERANGE for coordinates outside the frame. A caller
 * must hold a live reference throughout any read. Samples are host uint16_t. */
unsigned dw_image_frame_width(const dw_image_frame *frame);
unsigned dw_image_frame_height(const dw_image_frame *frame);
unsigned dw_image_frame_bit_depth(const dw_image_frame *frame);
size_t dw_image_frame_pixel_count(const dw_image_frame *frame);
int dw_image_frame_pixel(const dw_image_frame *frame, unsigned x, unsigned y,
    uint16_t *value);
#endif
