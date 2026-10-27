/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "motor_transport.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int wait_ready(int fd, short events, int64_t deadline)
{
    for (;;) {
        int64_t now = monotonic_ms();
        if (now < 0) return -1;
        int64_t remaining = deadline - now;
        if (remaining < 0) { errno = ETIMEDOUT; return -1; }
        struct pollfd descriptor = { .fd = fd, .events = events };
        int result = poll(&descriptor, 1, remaining <= 0 ? 0 :
                          remaining > INT_MAX ? INT_MAX : (int)remaining);
        if (result < 0) { if (errno == EINTR) continue; return -1; }
        if (!result) { errno = ETIMEDOUT; return -1; }
        if (descriptor.revents & POLLNVAL) { errno = EBADF; return -1; }
        /* Read buffered data before reporting simultaneous disconnect. */
        if (descriptor.revents & events) return 0;
        if (descriptor.revents & POLLHUP) { errno = ECONNRESET; return -1; }
        if (descriptor.revents & POLLERR) { errno = EIO; return -1; }
    }
}

static int baud_speed(unsigned baud, speed_t *speed)
{
    switch (baud) {
    case 300: *speed = B300; break;
    case 1200: *speed = B1200; break;
    case 2400: *speed = B2400; break;
    case 4800: *speed = B4800; break;
    case 9600: *speed = B9600; break;
    case 19200: *speed = B19200; break;
    case 115200: *speed = B115200; break;
#ifdef B460800
    case 460800: *speed = B460800; break;
#endif
#ifdef B921600
    case 921600: *speed = B921600; break;
#endif
    default: errno = EINVAL; return -1;
    }
    return 0;
}

void motor_transport_init(motor_transport *transport)
{
    if (!transport) return;
    memset(transport, 0, sizeof(*transport));
    transport->fd = -1;
}

int motor_transport_open(motor_transport *transport, const char *path,
                          unsigned baud, uint8_t allowed_motor_mask)
{
    speed_t speed;
    if (!transport || !path || !*path) { errno = EINVAL; return -1; }
    if (transport->fd >= 0) { errno = EALREADY; return -1; }
    if (baud_speed(baud, &speed)) return -1;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    struct termios original, attributes;
    if (tcgetattr(fd, &original)) goto fail;
    attributes = original;
    cfmakeraw(&attributes);
    attributes.c_iflag &= ~(IXON | IXOFF | IXANY);
    attributes.c_cflag &= ~(CSIZE | PARENB | CSTOPB);
#ifdef CRTSCTS
    attributes.c_cflag &= ~CRTSCTS;
#endif
    attributes.c_cflag |= CS8 | CLOCAL | CREAD;
    attributes.c_cc[VMIN] = 1;
    attributes.c_cc[VTIME] = 0;
    if (cfsetispeed(&attributes, speed) || cfsetospeed(&attributes, speed) ||
        tcflush(fd, TCIFLUSH) || tcsetattr(fd, TCSANOW, &attributes)) goto fail;
    transport->fd = fd;
    transport->original_termios = original;
    transport->restore_termios = 1;
    motor_protocol_init(&transport->parser, allowed_motor_mask);
    return 0;
fail: {
    int saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return -1;
    }
}

void motor_transport_close(motor_transport *transport)
{
    if (!transport || transport->fd < 0) return;
    int saved_errno = errno;
    if (transport->restore_termios)
        (void)tcsetattr(transport->fd, TCSANOW, &transport->original_termios);
    (void)close(transport->fd);
    motor_transport_init(transport);
    errno = saved_errno;
}

static int64_t operation_deadline(motor_transport *transport, int timeout_ms)
{
    if (!transport || transport->fd < 0) { errno = EBADF; return -1; }
    if (timeout_ms < 0) { errno = EINVAL; return -1; }
    int64_t now = monotonic_ms();
    return now < 0 ? -1 : now + timeout_ms;
}

int motor_transport_write(motor_transport *transport, const uint8_t *data,
                           size_t length, int timeout_ms)
{
    if (!data && length) { errno = EINVAL; return -1; }
    int64_t deadline = operation_deadline(transport, timeout_ms);
    if (deadline < 0) return -1;
    size_t offset = 0;
    while (offset < length) {
        if (wait_ready(transport->fd, POLLOUT, deadline)) return -1;
        size_t chunk = length - offset;
        if (chunk > 4096) chunk = 4096;
        ssize_t written = write(transport->fd, data + offset, chunk);
        if (written < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (!written) { errno = EIO; return -1; }
        offset += (size_t)written;
    }
    return 0;
}

int motor_transport_send_command(motor_transport *transport, uint8_t command,
                                  uint8_t motor_id, uint8_t flags,
                                  const uint8_t *payload, size_t payload_length,
                                  int timeout_ms)
{
    uint8_t frame[MOTOR_PROTOCOL_MAX_COMMAND];
    size_t length = motor_protocol_encode_command(command, motor_id, flags,
                                                  payload, payload_length,
                                                  frame, sizeof frame);
    if (!length) { errno = EINVAL; return -1; }
    return motor_transport_write(transport, frame, length, timeout_ms);
}

int motor_transport_receive(motor_transport *transport, int timeout_ms,
                             motor_protocol_callback callback, void *context)
{
    int64_t deadline = operation_deadline(transport, timeout_ms);
    if (deadline < 0) return -1;
    for (;;) {
        if (wait_ready(transport->fd, POLLIN, deadline)) return -1;
        uint8_t buffer[256];
        ssize_t received = read(transport->fd, buffer, sizeof buffer);
        if (received < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (!received) { errno = ECONNRESET; return -1; }
        size_t count = motor_protocol_feed(&transport->parser, buffer,
                                           (size_t)received, callback, context);
        if (count) return (int)count;
    }
}
