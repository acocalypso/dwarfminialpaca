/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "filter_control.h"
#include <errno.h>
#include <string.h>

static int acquire(filter_control *control)
{
    if (!control) { errno = EINVAL; return -1; }
    int result = pthread_mutex_trylock(&control->owner);
    if (result) { errno = result; return -1; }
    return 0;
}
static int release(filter_control *control, int result)
{
    int error = errno;
    (void)pthread_mutex_unlock(&control->owner);
    errno = error;
    return result;
}
int filter_control_init(filter_control *control, filter_gpio_writer write_gpio,
                         filter_delay delay, void *context)
{
    if (!control || !write_gpio || !delay) { errno = EINVAL; return -1; }
    memset(control, 0, sizeof(*control));
    control->write_gpio = write_gpio;
    control->delay = delay;
    control->context = context;
    control->commanded_position = -1;
    int error = pthread_mutex_init(&control->owner, NULL);
    if (error) { errno = error; return -1; }
    return 0;
}
void filter_control_destroy(filter_control *control)
{
    if (control) (void)pthread_mutex_destroy(&control->owner);
}
int filter_control_get_commanded(filter_control *control, int *position)
{
    if (!position) { errno = EINVAL; return -1; }
    if (acquire(control)) return -1;
    *position = control->commanded_position;
    return release(control, 0);
}
static int restore_idle(filter_control *control)
{
    int first = control->write_gpio(control->context, 71, 1);
    int first_error = first ? errno : 0;
    int second = control->write_gpio(control->context, 3, 1);
    control->needs_idle = first || second;
    if(first) errno = first_error;
    return control->needs_idle ? -1 : 0;
}
int filter_control_recover(filter_control *control)
{
    if (acquire(control)) return -1;
    int result = control->needs_idle ? restore_idle(control) : 0;
    return release(control, result);
}
int filter_control_set(filter_control *control, unsigned firmware_position)
{
    if (firmware_position < 1 || firmware_position > 3) { errno = EINVAL; return -1; }
    if (acquire(control)) return -1;
    if (control->needs_idle) { errno = EBUSY; return release(control, -1); }
    const unsigned pin70 = firmware_position == 3 ? 0 : 1;
    const unsigned pin2 = firmware_position == 2 ? 1 : 0;
    int result;
    result = control->write_gpio(control->context, 71, 0);
    if (!result) result = control->write_gpio(control->context, 3, 0);
    if (!result) result = control->write_gpio(control->context, 70, pin70);
    if (!result) result = control->write_gpio(control->context, 2, pin2);
    if (!result) result = control->delay(control->context, 150000);
    if (!result) result = control->write_gpio(control->context, 71, 1);
    if (!result) result = control->write_gpio(control->context, 3, 1);
    if (result) {
        int original_error = result < 0 && errno ? errno : EIO;
        control->commanded_position = -1;
        /* Same terminal levels as the verified successful sequence. */
        (void)restore_idle(control);
        errno = original_error;
        return release(control, -1);
    }
    control->commanded_position = (int)firmware_position;
    return release(control, 0);
}

const char *filter_control_name(unsigned native_index)
{
    static const char *const names[] = {"Astro", "Duo-Band", "Dark"};
    return native_index < 3 ? names[native_index] : NULL;
}
int filter_control_firmware_position(unsigned native_index, unsigned *position)
{
    if (native_index >= 3 || !position) { errno = EINVAL; return -1; }
    *position = native_index + 1;
    return 0;
}
