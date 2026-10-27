/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_MOTOR_PROTOCOL_H
#define DWARF_MOTOR_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

/* Recovered Mini 1.1.4.4 receive records. This module performs no device I/O.
 * Lowercase d framing is additionally verified by live Mini stop captures;
 * its raw 32-bit payload is not a second movement completion.
 * Motor identifiers are channel-local (two bits), not logical device routes.
 * The wire profile targets official Mini firmware 1.1.4.4. */
#define MOTOR_PROTOCOL_MAX_FRAME 9u
#define MOTOR_PROTOCOL_MAX_COMMAND 10u
#define MOTOR_PROTOCOL_RUN_FRAME_SIZE 17u

typedef struct {
    uint8_t tag;
    uint8_t length;
    uint8_t raw[MOTOR_PROTOCOL_MAX_FRAME];
    uint8_t has_motor;
    uint8_t motor_id;
    uint8_t camera_id;         /* Only populated by global 0x87 acknowledgement. */
    uint8_t flags;             /* Packed control bits above the motor ID. */
    uint8_t detail;            /* Extra byte for '~', V, 0x87, or signed '{'. */
    uint32_t value;            /* Big-endian payload, or 16-bit error code. */
} motor_protocol_event;

typedef void (*motor_protocol_callback)(void *context,
                                        const motor_protocol_event *event);

typedef struct {
    uint8_t pending[MOTOR_PROTOCOL_MAX_FRAME];
    size_t used;
    uint8_t allowed_motor_mask;
    size_t discarded_bytes;
    size_t rejected_motor_frames;
} motor_protocol_parser;

/* allowed_motor_mask bits 0..3 select configured channel-local IDs. */
void motor_protocol_init(motor_protocol_parser *parser, uint8_t allowed_motor_mask);
/* Callback event lifetime ends when callback returns. Returns emitted count.
 * Stream reset/truncation requires reinitialization; partial records persist. */
size_t motor_protocol_feed(motor_protocol_parser *parser, const uint8_t *data,
                           size_t length, motor_protocol_callback callback,
                           void *context);
/* Serialize only statically recovered TX shapes. command is one of E,F,X,S,R,
 * |,P,p,y,~,z,{,0x8d,D. flags holds packed bits above the two-bit ID.
 * S requires four payload bytes, | and D two, all others zero. D's second
 * payload byte must fit a nibble, matching the vendor's low-byte mask.
 * Returns frame length or zero for invalid input/insufficient capacity. The
 * output is untouched on failure. This API does not validate physical limits. */
size_t motor_protocol_encode_command(uint8_t command, uint8_t motor_id,
                                     uint8_t flags, const uint8_t *payload,
                                     size_t payload_length, uint8_t *output,
                                     size_t capacity);
/* Camera-model negotiation is global: camera_id is an entire byte, not a
 * packed motor field. Matching ack must carry a nonzero negotiated max_step. */
size_t motor_protocol_encode_camera_model(uint8_t camera_id, uint8_t model,
                                          uint8_t *output, size_t capacity);
int motor_protocol_camera_model_ack(const motor_protocol_event *event,
                                     uint8_t camera_id, uint8_t model,
                                     uint32_t *max_step);
/* Byte-shaped fields from FUN_003de578; no degrees, speeds or mechanical
 * bounds are implied. Caller dispatch3e4958 supplies control from its two
 * fields, word_a, word_b, count and mode. The original suppresses mode=count=0.
 * Fields use vendor wire widths; higher-level conversion remains separate. */
typedef struct {
    uint8_t motor_id;
    uint8_t control;
    uint16_t word_a;
    uint16_t word_b;
    uint32_t count;
    uint8_t mode;
} motor_protocol_run_fields;
size_t motor_protocol_encode_run(const motor_protocol_run_fields *fields,
                                  uint8_t *output, size_t capacity);
#endif
