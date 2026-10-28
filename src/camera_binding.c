/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "camera_binding.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct dw_camera_binding {
    dw_controller *controller;
    dw_camera_binding_config config;
    char path[4096];
    dw_camera_job *job;
};
static void complete(void *context,uint64_t generation,dw_image_frame *frame,double requested) {
    dw_camera_binding *binding=context;double reported=0;
    if(binding->config.duration(binding->config.context,requested,&reported) ||
       !isfinite(reported) || reported<=0 ||
       dw_controller_complete_image(binding->controller,generation,frame,reported))
        (void)dw_controller_fail_image(binding->controller,generation);
}
static void failed(void *context,uint64_t generation,int status,int provider,int cleanup) {
    dw_camera_binding *binding=context;(void)status;(void)provider;
    (void)dw_controller_fail_camera(binding->controller,generation,cleanup);
}
static int temperature(void *context,double *celsius) {
    dw_camera_binding *binding=context;
    return binding->config.temperature(binding->config.context,celsius);
}
static int connect_camera(void *context) {
    dw_camera_binding *binding=context;
    return binding->config.probe(binding->config.context,&binding->config.job.profile);
}
static int stop_job(void *context) {
    dw_camera_binding *binding=context;
    int status=dw_camera_job_destroy(binding->job);
    if(!status) binding->job=NULL;
    return status;
}
static int stop_camera(void *context) {
    dw_camera_binding *binding=context;
    int status=stop_job(binding);
    if(!status && binding->config.release)status=binding->config.release(binding->config.context);
    return status;
}
static int start_camera(void *context,uint64_t generation,double seconds,int gain,int light) {
    dw_camera_binding *binding=context;
    (void)light; /* HasShutter=false: capture cannot act on the Light flag. */
    /* A preceding completion can precede worker exit. Join it before reuse;
     * never join under the controller state lock. Failed leases remain owned. */
    int status=stop_job(binding);if(status) return status;
    binding->job=dw_camera_job_create(&binding->config.job);
    if(!binding->job) return DW_JOB_INVALID;
    return dw_camera_job_start(binding->job,generation,seconds,gain,binding->config.deadline_ms);
}
dw_camera_binding *dw_camera_binding_create(dw_controller *controller,const dw_camera_binding_config *config) {
    if(!controller || !config || !config->probe || !config->duration ||
       !config->job.profile.path || strlen(config->job.profile.path)>=4096 ||
       !config->deadline_ms || config->deadline_ms>3600000 ||
       config->capabilities.width!=config->job.profile.width ||
       config->capabilities.height!=config->job.profile.height) {errno=EINVAL;return NULL;}
    dw_camera_control_plan plans[3];
    if(dw_camera_job_plan(&config->job,config->capabilities.exposure_min,config->capabilities.gain_min,plans) ||
       dw_camera_job_plan(&config->job,config->capabilities.exposure_max,config->capabilities.gain_max,plans)) {errno=EINVAL;return NULL;}
    dw_camera_binding *binding=calloc(1,sizeof(*binding));if(!binding) return NULL;
    binding->controller=controller;binding->config=*config;
    strcpy(binding->path,config->job.profile.path);binding->config.job.profile.path=binding->path;
    binding->config.job.callback_context=binding;
    binding->config.job.complete=complete;binding->config.job.failed=failed;
    /* Validate all operation tables now without performing device I/O. */
    binding->job=dw_camera_job_create(&binding->config.job);
    if(!binding->job) {free(binding);return NULL;}
    dw_camera_provider provider={binding,connect_camera,start_camera,stop_camera,
        config->temperature?temperature:NULL};
    if(dw_controller_bind_camera(controller,&config->capabilities,&provider)) {
        int saved=errno;(void)dw_camera_job_destroy(binding->job);free(binding);errno=saved;return NULL;
    }
    return binding;
}
int dw_camera_binding_destroy(dw_camera_binding *binding) {
    if(!binding) return 0;
    if(dw_controller_unbind_camera(binding->controller)) return -1;
    free(binding);return 0;
}
