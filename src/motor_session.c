/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "motor_session.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <time.h>

static int acquire(motor_session *session)
{
    if (!session) { errno = EINVAL; return -1; }
    int error = pthread_mutex_trylock(&session->owner);
    if (error) { errno = error; return -1; }
    return 0;
}
static int release(motor_session *session, int result)
{
    int saved_errno = errno;
    (void)pthread_mutex_unlock(&session->owner);
    errno = saved_errno;
    return result;
}
static int64_t now_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}
static int remaining_ms(int64_t deadline)
{
    int64_t now = now_ms();
    if (now < 0) return -1;
    int64_t left = deadline - now;
    if (left <= 0) { errno = ETIMEDOUT; return -1; }
    return left > INT_MAX ? INT_MAX : (int)left;
}
int motor_session_init(motor_session *session, motor_protocol_callback observer,
                        void *context)
{
    if (!session) { errno = EINVAL; return -1; }
    memset(session, 0, sizeof(*session));
    motor_transport_init(&session->transport);
    session->observer = observer;
    session->observer_context = context;
    int error = pthread_mutex_init(&session->owner, NULL);
    if (error) { errno = error; return -1; }
    return 0;
}
int motor_session_open(motor_session *session, const char *path, unsigned baud,
                        uint8_t allowed_motor_mask)
{
    if (acquire(session)) return -1;
    int result = motor_transport_open(&session->transport, path, baud, allowed_motor_mask);
    if (!result) { session->desynchronized = 0; session->last_mcu_error = 0; }
    return release(session, result);
}
int motor_session_close(motor_session *session)
{
    if (acquire(session)) return -1;
    motor_transport_close(&session->transport);
    session->desynchronized = 1;
    return release(session, 0);
}
void motor_session_destroy(motor_session *session)
{
    if (!session) return;
    motor_transport_close(&session->transport);
    (void)pthread_mutex_destroy(&session->owner);
}

struct matcher {
    motor_session *session;
    uint8_t tag, id, model;
    int camera, found, error;
    motor_protocol_event event;
};
static void observe(void *context, const motor_protocol_event *event)
{
    struct matcher *matcher = context;
    motor_session *session = matcher->session;
    if (session->observer) session->observer(session->observer_context, event);
    if (matcher->found || matcher->error) return;
    if (event->tag == 0x99) {
        session->last_mcu_error = (uint16_t)event->value;
#ifdef EREMOTEIO
        matcher->error = EREMOTEIO;
#else
        matcher->error = EIO;
#endif
        return;
    }
    if (event->tag != matcher->tag) return;
    if (matcher->camera) {
        if (event->camera_id != matcher->id || event->detail != matcher->model) return;
        if (!event->value) { matcher->error = EPROTO; return; }
    } else if (!event->has_motor || event->motor_id != matcher->id) return;
    matcher->event = *event;
    matcher->found = 1;
}

static void forward_only(void *context, const motor_protocol_event *event)
{
    motor_session *session = context;
    if (session->observer) session->observer(session->observer_context, event);
}

static int transact(motor_session *session, const uint8_t *frame, size_t length,
                     struct matcher *matcher, int timeout_ms)
{
    if (session->transport.fd < 0) { errno = EBADF; return -1; }
    if (session->desynchronized) { errno = EPROTO; return -1; }
    if (timeout_ms <= 0) { errno = EINVAL; return -1; }
    int64_t now = now_ms();
    if (now < 0) return -1;
    int64_t deadline = now + timeout_ms;
    /* Already-buffered replies predate this transaction. Dispatch them as
     * unsolicited events rather than accepting a stale query response. */
    for (;;) {
        if (remaining_ms(deadline) < 0) goto fail;
        struct pollfd pending = {.fd=session->transport.fd, .events=POLLIN};
        int ready = poll(&pending, 1, 0);
        if (ready < 0) { if (errno == EINTR) continue; goto fail; }
        if (!ready && !session->transport.parser.used) break;
        /* A previous short event pump may have consumed only the beginning
         * of a UART record. Complete that unsolicited record within this
         * operation's original deadline before sending a new query. */
        int budget=session->transport.parser.used?remaining_ms(deadline):1;
        if(budget<0)goto fail;
        int result = motor_transport_receive(&session->transport, budget, forward_only, session);
        if (result < 0 && errno != ETIMEDOUT) goto fail;
    }
    if (session->transport.parser.used) { errno = EPROTO; goto fail; }
    int remaining = remaining_ms(deadline);
    if (remaining < 0 || motor_transport_write(&session->transport, frame, length, remaining))
        goto fail;
    while (!matcher->found && !matcher->error) {
        int remaining = remaining_ms(deadline);
        if (remaining < 0 || motor_transport_receive(&session->transport, remaining,
                                                    observe, matcher) < 0) goto fail;
    }
    if (matcher->error) { errno = matcher->error; goto fail; }
    return 0;
fail:
    session->desynchronized = 1;
    return -1;
}
int motor_session_camera_model(motor_session *session, uint8_t camera_id,
                                uint8_t model, uint32_t *max_step, int timeout_ms)
{
    if (!max_step) { errno = EINVAL; return -1; }
    if (acquire(session)) return -1;
    uint8_t frame[7];
    size_t length = motor_protocol_encode_camera_model(camera_id, model, frame, sizeof frame);
    struct matcher matcher = {.session=session, .tag=0x87, .id=camera_id,
                              .model=model, .camera=1};
    int result = transact(session, frame, length, &matcher, timeout_ms);
    if (!result) *max_step = matcher.event.value;
    return release(session, result);
}
int motor_session_query(motor_session *session, uint8_t query, uint8_t motor_id,
                         uint8_t flags, motor_protocol_event *response,
                         int timeout_ms)
{
    if (!response || motor_id > 3 || (query == 'P' ? flags > 8 : flags != 0)) {
        errno = EINVAL; return -1;
    }
    switch (query) {
    case 'E': case 'P': case 'p': case 'y': case '~': case '{': break;
    default: errno = EINVAL; return -1;
    }
    if (acquire(session)) return -1;
    if (session->transport.fd < 0) { errno = EBADF; return release(session, -1); }
    if (!(session->transport.parser.allowed_motor_mask & (1u << motor_id))) {
        errno = ENODEV;
        return release(session, -1);
    }
    uint8_t frame[6];
    size_t length = motor_protocol_encode_command(query, motor_id, flags, NULL, 0,
                                                  frame, sizeof frame);
    struct matcher matcher = {.session=session, .tag=query, .id=motor_id};
    int result = transact(session, frame, length, &matcher, timeout_ms);
    if (!result) *response = matcher.event;
    return release(session, result);
}

static int send_locked(motor_session *session,uint8_t id,const uint8_t *frame,
                         size_t length,int timeout_ms,int stopping)
{
    if (!length || timeout_ms <= 0) { errno=EINVAL; return -1; }
    if (session->transport.fd < 0) { errno=EBADF; return -1; }
    if (!(session->transport.parser.allowed_motor_mask & (1u << id))) {
        errno=ENODEV; return -1;
    }
    if (session->desynchronized && !stopping) { errno=EPROTO; return -1; }
    int result=motor_transport_write(&session->transport,frame,length,timeout_ms);
    if (result) session->desynchronized=1;
    return result;
}
int motor_session_run(motor_session *session,const motor_protocol_run_fields *fields,
                        int timeout_ms)
{
    uint8_t frame[MOTOR_PROTOCOL_RUN_FRAME_SIZE];
    size_t length=motor_protocol_encode_run(fields,frame,sizeof frame);
    if (!length) { errno=EINVAL; return -1; }
    if (acquire(session)) return -1;
    int result=send_locked(session,fields->motor_id,frame,length,timeout_ms,0);
    return release(session,result);
}
int motor_session_stop(motor_session *session,uint8_t id,uint8_t flags,
                         uint16_t stop_word,int timeout_ms)
{
    if (stop_word & 0x00f0u) { errno=EINVAL; return -1; }
    uint8_t payload[]={(uint8_t)(stop_word >> 8),(uint8_t)stop_word};
    uint8_t frame[8];
    size_t length=motor_protocol_encode_command('D',id,flags,payload,sizeof payload,
                                                  frame,sizeof frame);
    if (!length) { errno=EINVAL; return -1; }
    if (acquire(session)) return -1;
    int result=send_locked(session,id,frame,length,timeout_ms,1);
    return release(session,result);
}
struct pump { motor_session *session; int error; };
static void pump_event(void *context,const motor_protocol_event *event)
{
    struct pump *pump=context;
    motor_session *session=pump->session;
    if (session->observer) session->observer(session->observer_context,event);
    if (event->tag==0x99) {
        session->last_mcu_error=(uint16_t)event->value;
        session->desynchronized=1;
#ifdef EREMOTEIO
        pump->error=EREMOTEIO;
#else
        pump->error=EIO;
#endif
    }
}
int motor_session_receive(motor_session *session,int timeout_ms)
{
    if (timeout_ms <= 0) { errno=EINVAL; return -1; }
    if (acquire(session)) return -1;
    struct pump pump={.session=session};
    int result=motor_transport_receive(&session->transport,timeout_ms,pump_event,&pump);
    if (pump.error) { errno=pump.error; result=-1; }
    if (result < 0 && errno!=ETIMEDOUT && errno!=EBADF) session->desynchronized=1;
    return release(session,result);
}
