/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mini_filter.h"
#include "filter_linux.h"
static int cleanup(void *context) {(void)context;return 0;}
dw_filter_binding *dw_mini_filter_create(dw_controller *controller)
{
    const dw_filter_binding_config config={.probe=filter_linux_probe_idle,
        .cleanup=cleanup,.write_gpio=filter_linux_write_gpio,.delay=filter_linux_delay,.asynchronous=1};
    return dw_filter_binding_create(controller,&config);
}
