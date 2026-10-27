/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "motor_protocol.h"
#include <string.h>

static size_t record_length(uint8_t tag)
{
    switch (tag) {
    case 'D': case 'd': case 'R': case 'P': case 'p': return 8;
    case '{': case 0x87: return 9;
    case '~': case 'V': case 0x99: return 5;
    case 'E': case 'F': case 'X': case 'S': case 'L': case 'J':
    case 'w': case 'y': case 'z': case '|': case '}': return 4;
    default: return 0;
    }
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void decode(motor_protocol_event *event, const uint8_t *p, size_t length)
{
    memset(event, 0, sizeof(*event));
    event->tag = p[0];
    event->length = (uint8_t)length;
    memcpy(event->raw, p, length);
    switch (p[0]) {
    case 'D': case 'd': case 'R': case 'P': case 'p':
        event->value = be32(p + 2);
        /* fall through */
    case 'E': case 'L': case 'J': case 'y': case '{': case '~':
        event->has_motor = 1;
        event->motor_id = p[1] & 3u;
        event->flags = p[1] >> 2;
        break;
    default: break;
    }
    switch (p[0]) {
    case '{': event->detail = p[2]; event->value = be32(p + 3); break;
    case '~': case 'V': event->detail = p[2]; break;
    case 0x87:
        /* Byte 1 is a camera ID, not the packed motor field. */
        event->camera_id = p[1]; event->detail = p[2];
        event->value = be32(p + 3); break;
    case 0x99: event->value = ((uint32_t)p[1] << 8) | p[2]; break;
    case '}': event->detail = p[1]; break;
    default: break;
    }
}

void motor_protocol_init(motor_protocol_parser *parser, uint8_t allowed_motor_mask)
{
    if (!parser) return;
    memset(parser, 0, sizeof(*parser));
    parser->allowed_motor_mask = allowed_motor_mask & 15u;
}

size_t motor_protocol_feed(motor_protocol_parser *parser, const uint8_t *data,
                           size_t length, motor_protocol_callback callback,
                           void *context)
{
    size_t emitted = 0;
    if (!parser || (!data && length)) return 0;
    for (size_t i = 0; i < length; ++i) {
        /* The drain loop ensures used < MAX_FRAME before each append. */
        parser->pending[parser->used++] = data[i];
        while (parser->used) {
            size_t expected = record_length(parser->pending[0]);
            if (expected && parser->used < expected) break;
            if (!expected || parser->pending[expected - 2] != '\r' ||
                parser->pending[expected - 1] != '\n') {
                --parser->used;
                ++parser->discarded_bytes;
                memmove(parser->pending, parser->pending + 1, parser->used);
                continue;
            }
            motor_protocol_event event;
            decode(&event, parser->pending, expected);
            if (event.has_motor &&
                !(parser->allowed_motor_mask & (1u << event.motor_id))) {
                ++parser->rejected_motor_frames;
            } else {
                ++emitted;
                if (callback) callback(context, &event);
            }
            parser->used -= expected;
            memmove(parser->pending, parser->pending + expected, parser->used);
        }
    }
    return emitted;
}

size_t motor_protocol_encode_command(uint8_t command, uint8_t motor_id,
                                     uint8_t flags, const uint8_t *payload,
                                     size_t payload_length, uint8_t *output,
                                     size_t capacity)
{
    size_t expected;
    int supports_flags = 0;
    switch (command) {
    case 'S': expected = 4; supports_flags = 1; break;
    case 'D': expected = 2; supports_flags = 1; break;
    case '|': expected = 2; break;
    case 'F': case 'X': case 'R': case 'P': case 0x8d:
        expected = 0; supports_flags = 1; break;
    case 'E': case 'p': case 'y': case '~': case 'z': case '{':
        expected = 0; break;
    default: return 0;
    }
    if (motor_id > 3 || flags > 63 || (!supports_flags && flags) ||
        payload_length != expected || (!payload && expected) || !output ||
        capacity < expected + 6 ||
        (command == 'D' && payload[1] > 15)) return 0;
    uint8_t frame[MOTOR_PROTOCOL_MAX_COMMAND];
    frame[0] = '>';
    frame[1] = command;
    frame[2] = (uint8_t)((flags << 2) | motor_id);
    uint8_t checksum = (uint8_t)(command + frame[2]);
    for (size_t i = 0; i < expected; ++i) {
        frame[3 + i] = payload[i];
        checksum = (uint8_t)(checksum + payload[i]);
    }
    frame[3 + expected] = checksum;
    frame[4 + expected] = '\r';
    frame[5 + expected] = '\n';
    memcpy(output, frame, expected + 6);
    return expected + 6;
}

size_t motor_protocol_encode_camera_model(uint8_t camera_id, uint8_t model,
                                          uint8_t *output, size_t capacity)
{
    if (!output || capacity < 7) return 0;
    const uint8_t frame[] = {'>', 0x87, camera_id, model,
                            (uint8_t)(0x87 + camera_id + model), '\r', '\n'};
    memcpy(output, frame, sizeof frame);
    return sizeof frame;
}

int motor_protocol_camera_model_ack(const motor_protocol_event *event,
                                     uint8_t camera_id, uint8_t model,
                                     uint32_t *max_step)
{
    if (!event || !max_step || event->tag != 0x87 || event->length != 9 ||
        event->camera_id != camera_id || event->detail != model || !event->value)
        return 0;
    *max_step = event->value;
    return 1;
}

size_t motor_protocol_encode_run(const motor_protocol_run_fields *fields,
                                  uint8_t *output, size_t capacity)
{
    if (!fields || !output || capacity < MOTOR_PROTOCOL_RUN_FRAME_SIZE ||
        fields->motor_id > 3 || (!fields->mode && !fields->count)) return 0;
    uint8_t frame[MOTOR_PROTOCOL_RUN_FRAME_SIZE] = {
        '>', (uint8_t)(0x40 + fields->motor_id), fields->control, 0, 2,
        (uint8_t)(fields->word_a >> 8), (uint8_t)fields->word_a,
        (uint8_t)(fields->word_b >> 8), (uint8_t)fields->word_b,
        (uint8_t)(fields->count >> 24), (uint8_t)(fields->count >> 16),
        (uint8_t)(fields->count >> 8), (uint8_t)fields->count,
        fields->mode, 0, '\r', '\n'
    };
    for (size_t i = 1; i < 14; ++i) frame[14] = (uint8_t)(frame[14] + frame[i]);
    memcpy(output, frame, sizeof frame);
    return sizeof frame;
}
