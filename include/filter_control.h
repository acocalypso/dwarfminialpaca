/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_FILTER_CONTROL_H
#define DWARF_FILTER_CONTROL_H
#include <pthread.h>

/* Mini primary-camera firmware positions1..3. Position0 is unsupported by the
 * concrete camera0 filter. No motor MCU axis or step count is involved. */
typedef int (*filter_gpio_writer)(void *context, unsigned gpio, unsigned value);
typedef int (*filter_delay)(void *context, unsigned microseconds);
typedef struct {
    pthread_mutex_t owner;
    filter_gpio_writer write_gpio;
    filter_delay delay;
    void *context;
    int commanded_position;   /* -1 unknown; never an optical readback. */
    int needs_idle;            /* A failed command may have left a strobe low. */
} filter_control;

/* Callbacks return0 or -1 with errno and must return promptly. Initialization
 * does no I/O and assumes no default physical state or device path. Lifecycle
 * operations require exclusive access; commands/getter fail EBUSY when owned. */
int filter_control_init(filter_control *control, filter_gpio_writer write_gpio,
                         filter_delay delay, void *context);
void filter_control_destroy(filter_control *control);
/* Verified waveform:71=0,3=0,(70,2)=positionmapping,150000us,71=1,3=1.
 * Always sends the command. On failure command history becomes unknown and
 * both final idle writes are attempted; the original
 * error is preserved. No hardware acknowledgement or optical success claimed. */
int filter_control_set(filter_control *control, unsigned firmware_position);
/* Retry the idle writes after a partial command. No writes when already idle. */
int filter_control_recover(filter_control *control);
int filter_control_get_commanded(filter_control *control, int *position);
/* Native zero-based slots0..2 map to firmware positions1..3. Names derive
 * from current binary251c98; Dark capitalization is presentation only. */
const char *filter_control_name(unsigned native_index);
int filter_control_firmware_position(unsigned native_index, unsigned *position);
#endif
