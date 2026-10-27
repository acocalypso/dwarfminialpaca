/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DWARF_FILTER_LINUX_H
#define DWARF_FILTER_LINUX_H
/* Optional callbacks for explicit filter_control_init use. No startup action,
 * GPIO export/direction changes, automatic state claim or device readback.
 * context is unused. Only the verified filter GPIOs2,3,70,71 and values0/1 are
 * accepted. Calls occur only when the owner explicitly issues a command. */
int filter_linux_write_gpio(void *context, unsigned gpio, unsigned value);
int filter_linux_delay(void *context, unsigned microseconds);
/* Read-only readiness check: four exported outputs, binary value readbacks,
 * and both pulse-enable pins71/3 high (idle). No position inference or export.
 * The caller must exclusively own filter control; this is not a GPIO lock. */
int filter_linux_probe_idle(void *context);
#endif
