/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "filter_binding.h"
#include <errno.h>
#include <stdlib.h>

struct dw_filter_binding {
    dw_controller *controller;
    dw_filter_binding_config config;
    filter_control control;
    pthread_t worker;
    int joinable;
    uint64_t generation;
    unsigned slot;
};
static int move_filter(void *context,unsigned slot) {
    dw_filter_binding *b=context;unsigned position;
    if(filter_control_firmware_position(slot,&position)) return -1;
    return filter_control_set(&b->control,position);
}
static int connect_filter(void *context,int *slot) {
    dw_filter_binding *b=context;
    int commanded;
    if(b->config.probe(b->config.context) ||
       filter_control_get_commanded(&b->control,&commanded)) return -1;

    /* Reassert the last requested slot after a reconnect. Command history
     * picks the target but cannot establish the current physical position. */
    unsigned target=commanded<0?0u:(unsigned)(commanded-1);
    if(move_filter(b,target)) return -1;
    *slot=(int)target;
    return 0;
}
static int join_worker(dw_filter_binding *b) {
    if(!b->joinable)return 0;
    int status=pthread_join(b->worker,NULL);
    if(status) {errno=status;return -1;}
    b->joinable=0;return 0;
}
static void *worker(void *context) {
    dw_filter_binding *b=context;
    int status=move_filter(b,b->slot);
    (void)dw_controller_complete_filter(b->controller,b,b->generation,status);
    return NULL;
}
static int start_move(void *context,uint64_t generation,unsigned slot) {
    dw_filter_binding *b=context;
    if(join_worker(b))return -1;
    b->generation=generation;b->slot=slot;
    int error=pthread_create(&b->worker,NULL,worker,b);
    if(error) {errno=error;return -1;}
    b->joinable=1;return 0;
}
static int stop_filter(void *context) {
    dw_filter_binding *b=context;
    if(join_worker(b) || filter_control_recover(&b->control)) return -1;
    /* A client disconnect does not transfer hardware ownership. */
    return b->config.cleanup(b->config.context);
}
dw_filter_binding *dw_filter_binding_create(dw_controller *controller,const dw_filter_binding_config *config) {
    if(!controller || !config || !config->probe || !config->cleanup ||
       !config->write_gpio || !config->delay) {errno=EINVAL;return NULL;}
    dw_filter_binding *b=calloc(1,sizeof(*b));if(!b) return NULL;
    b->controller=controller;b->config=*config;
    if(filter_control_init(&b->control,config->write_gpio,config->delay,config->context)) {free(b);return NULL;}
    dw_filter_provider provider={b,connect_filter,move_filter,stop_filter,config->asynchronous?start_move:NULL};
    if(dw_controller_bind_filter(controller,&provider)) {
        int saved=errno;filter_control_destroy(&b->control);free(b);errno=saved;return NULL;
    }
    return b;
}
int dw_filter_binding_destroy(dw_filter_binding *b) {
    if(!b) return 0;
    if(dw_controller_release_filter(b->controller,b)) return -1;
    filter_control_destroy(&b->control);free(b);return 0;
}
