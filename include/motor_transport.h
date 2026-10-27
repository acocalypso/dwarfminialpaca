/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_MOTOR_TRANSPORT_H
#define DWARF_MOTOR_TRANSPORT_H
#include "motor_protocol.h"
#include <termios.h>

typedef struct {
    int fd;
    struct termios original_termios;
    int restore_termios;
    motor_protocol_parser parser;
} motor_transport;

/* Must initialize before use. Only an explicitly supplied path is opened. */
void motor_transport_init(motor_transport *transport);
int motor_transport_open(motor_transport *transport, const char *path,
                          unsigned baud, uint8_t allowed_motor_mask);
void motor_transport_close(motor_transport *transport);
/* All timeouts are milliseconds, nonnegative, and cover the whole operation.
 * Returns 0 on complete write; -1 preserves I/O errno or sets ETIMEDOUT.
 * Partial transmission can precede failure: callers must not blindly retry. */
int motor_transport_write(motor_transport *transport, const uint8_t *data,
                           size_t length, int timeout_ms);
int motor_transport_send_command(motor_transport *transport, uint8_t command,
                                  uint8_t motor_id, uint8_t flags,
                                  const uint8_t *payload, size_t payload_length,
                                  int timeout_ms);
/* Waits for one or more decoded records, preserving partial input between calls.
 * Returns emitted count, or -1 (ETIMEDOUT, underlying errno, ECONNRESET on EOF).
 * Callback executes synchronously; the transport is not internally thread-safe. */
int motor_transport_receive(motor_transport *transport, int timeout_ms,
                             motor_protocol_callback callback, void *context);
#endif
