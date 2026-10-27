/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_MOTOR_SESSION_H
#define DWARF_MOTOR_SESSION_H
#include "motor_transport.h"
#include <pthread.h>

typedef struct {
    motor_transport transport;
    pthread_mutex_t owner;
    motor_protocol_callback observer;
    void *observer_context;
    uint16_t last_mcu_error;
    int desynchronized;
} motor_session;

/* Lifecycle init/destroy require exclusive caller access. Other operations
 * fail EBUSY if the channel is owned. Observers run under that ownership and
 * see every record, including replies and unsolicited notifications. Observers
 * must return promptly; their own execution time cannot be bounded here.
 * The struct transport is implementation state: callers must not access its
 * descriptor directly while using session ownership. No background thread. */
int motor_session_init(motor_session *session, motor_protocol_callback observer,
                        void *context);
int motor_session_open(motor_session *session, const char *path, unsigned baud,
                        uint8_t allowed_motor_mask);
int motor_session_close(motor_session *session);
void motor_session_destroy(motor_session *session);
/* Total timeout covers write+reply. No default device path, implicit handshake,
 * movement, logical routes or units. A timeout/I/O/protocol error marks channel
 * desynchronized; further transactions fail EPROTO until explicit close/open.
 * Frames have no transaction IDs: a late reply cannot be perfectly attributed
 * even after reopening. Callers must establish device quiescence for recovery. */
int motor_session_camera_model(motor_session *session, uint8_t camera_id,
                                uint8_t model, uint32_t *max_step, int timeout_ms);
/* Read-only wire queries E,P,p,y,~,{ only. flags must be zero except P (0..8; the tele getter requests 8).
 * Matches tag+channel-local ID, while dispatching unrelated records to observer.
 * Unsolicited records of identical tag+ID are indistinguishable on this wire. */
int motor_session_query(motor_session *session, uint8_t query, uint8_t motor_id,
                         uint8_t flags, motor_protocol_event *response,
                         int timeout_ms);
/* Serialized writes, NOT acknowledgements or completion. Caller supplies all
 * wire fields and mechanical bounds; there is no automatic reset or homing.
 * Failed writes may have sent part/all of a command: never blindly retry run.
 * run requires a synchronized channel. stop may attempt a write even on a
 * desynchronized channel, but never clears that state or proves motor halt.
 * stop_word is the already encoded high-byte + low-nibble payload (bits 4..7
 * must be zero); flags is the explicit packed control field, 0..63. */
int motor_session_run(motor_session *,const motor_protocol_run_fields *,int timeout_ms);
int motor_session_stop(motor_session *,uint8_t motor_id,uint8_t flags,
                         uint16_t stop_word,int timeout_ms);
/* Bounded event pump for asynchronous status/limit/error feedback. Returns
 * decoded record count, or -1. Idle ETIMEDOUT does not poison synchronization;
 * I/O failures and MCU error records do. Observers use the same ownership as
 * queries and sends. May be used after desynchronization for diagnostics only. */
int motor_session_receive(motor_session *,int timeout_ms);
#endif
