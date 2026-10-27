/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_FILTER_BINDING_H
#define DW_FILTER_BINDING_H
#include "controller.h"
#include "filter_control.h"

typedef struct dw_filter_binding dw_filter_binding;
typedef struct {
    void *context;
    /* Explicit caller readiness policy. Probe must not move the filter. */
    int (*probe)(void *);
    /* Bounded resource release, including partial probe/write failures.
     * Must not move the filter. Failure retains resources for retry. */
    int (*cleanup)(void *);
    filter_gpio_writer write_gpio;
    filter_delay delay;
    /* Opt in to a joined worker; successful PUT means accepted command.
     * Position stays -1 until terminal completion, still command history only. */
    int asynchronous;
} dw_filter_binding_config;
/* Registers only: no probe, GPIO, delay or cleanup calls. Caller keeps callback
 * context alive until successful destroy. Destroy binding before controller;
 * controller unbind/destroy alone never frees this binding allocation. */
dw_filter_binding *dw_filter_binding_create(dw_controller *,const dw_filter_binding_config *);
/* On failure binding remains live and registered for cleanup retry. */
int dw_filter_binding_destroy(dw_filter_binding *);
#endif
