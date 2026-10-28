/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "camera_job.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <linux/videodev2.h>

struct dw_camera_job {
    dw_camera_job_config config;
    char path[4096];
    dw_camera_raw raw;
    dw_camera_pipeline pipeline;
    dw_camera_control_plan plans[3];
    pthread_mutex_t mutex;
    pthread_t thread;
    atomic_int cancelled;
    int joinable,joining;
    uint64_t token,deadline;
    double requested;
    int gain;
    int hook_status,hook_provider;
};
static uint64_t milliseconds(dw_camera_job *job) {
    if(job->config.milliseconds) return job->config.milliseconds(job->config.clock_context);
    struct timespec now;if(clock_gettime(CLOCK_MONOTONIC,&now)) return UINT64_MAX;
    return (uint64_t)now.tv_sec*1000+(unsigned long)now.tv_nsec/1000000;
}
static int interrupted(dw_camera_job *job) {
    if(atomic_load_explicit(&job->cancelled,memory_order_acquire)) return DW_JOB_CANCELLED;
    uint64_t now=milliseconds(job);
    return now==UINT64_MAX || now>=job->deadline?DW_JOB_TIMEOUT:0;
}
int dw_camera_job_plan(const dw_camera_job_config *config,double seconds,int gain,
    dw_camera_control_plan plans[3]) {
    if(!config || !plans)return DW_JOB_INVALID;
    if(config->plan_controls)return config->plan_controls(config->control_ops.context,seconds,gain,plans);
    return dw_camera_plan_sensor_manual(config->camera,1,&plans[0]) ||
        dw_camera_plan_gain(config->camera,gain,&plans[1]) ||
        dw_camera_plan_exposure(config->camera,seconds,&plans[2])?DW_JOB_INVALID:0;
}
static int apply_controls(dw_camera_job *job,int startup) {
    dw_camera_control_plan plans[3];memcpy(plans,job->plans,sizeof plans);
    if(startup && job->config.startup_exposure_seconds>0 &&
       dw_camera_job_plan(&job->config,job->config.startup_exposure_seconds,job->gain,plans))
        return DW_JOB_INVALID;
    int status=interrupted(job);
    for(unsigned i=0;i<3 && !status;++i) {
        int result=dw_camera_pipeline_apply(&job->pipeline,&plans[i]);
        if(result) {status=DW_JOB_CONTROL;job->hook_provider=result;}
        else status=interrupted(job);
    }
    if(!status && job->config.verify_controls) {
        int result=job->config.verify_controls(job->config.control_ops.context,plans);
        if(result) {status=DW_JOB_CONTROL;job->hook_provider=result;}
        else status=interrupted(job);
    }
    job->hook_status=status;
    return status;
}
static int pre_stream(void *context,const dw_camera_raw_profile *profile) {
    dw_camera_job *job=context;
    int status=interrupted(job);
    if(!status && job->config.raw_ops.pre_stream) {
        int result=job->config.raw_ops.pre_stream(job->config.raw_ops.pre_stream_context,profile);
        if(result) {status=DW_JOB_RAW;job->hook_provider=result;}
        else status=interrupted(job);
    }
    if(!status && (!job->config.controls_after_stream || job->config.startup_exposure_seconds>0))
        status=apply_controls(job,1);
    job->hook_status=status;
    return status;
}
static void *worker(void *context) {
    dw_camera_job *job=context;
    int status=interrupted(job),provider=0;
    dw_camera_raw_frame frame={0};
    unsigned discarded=0;
    int warming=job->config.startup_exposure_seconds>0;
    uint64_t applied_us=0,completed_us=0;
    uint32_t previous_sequence=0;int have_sequence=0;
    if(!status) {
        provider=dw_camera_raw_start(&job->raw,&job->config.profile);
        if(provider) status=job->hook_status?job->hook_status:DW_JOB_RAW;
        if(job->hook_status) provider=job->hook_provider;
        if(!status && job->config.controls_after_stream) {
            status=apply_controls(job,1);
            if(status) provider=job->hook_provider;
        }
        if(!status) status=interrupted(job);
    }
    while(!status && !frame.image) {
        status=interrupted(job);if(status) break;
        uint64_t now=milliseconds(job);
        if(now==UINT64_MAX || now>=job->deadline) {status=DW_JOB_TIMEOUT;break;}
        uint64_t remaining=job->deadline-now;
        unsigned slice=remaining>50?50:(unsigned)remaining;
        provider=dw_camera_raw_capture(&job->raw,slice,&frame);
        if(provider && provider!=DW_RAW_TIMEOUT) status=DW_JOB_RAW;
        else status=interrupted(job);
        if(!status && frame.image && job->config.require_forward_sequence) {
            uint32_t step=frame.sequence-previous_sequence;
            if(have_sequence && (!step || step>=UINT32_C(0x80000000))) {
                status=DW_JOB_SEQUENCE;provider=0;
            }
            previous_sequence=frame.sequence;have_sequence=1;
        }
        int discard=discarded<job->config.discard_frames;
        if(!status && frame.image && !warming && job->config.startup_exposure_seconds>0) {
            uint64_t stamp=(uint64_t)frame.timestamp.tv_sec*1000000+(unsigned long)frame.timestamp.tv_usec;
            if((frame.flags&V4L2_BUF_FLAG_TIMESTAMP_MASK)!=V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC ||
               frame.timestamp.tv_sec<0 || frame.timestamp.tv_usec<0 || frame.timestamp.tv_usec>=1000000)
                {status=DW_JOB_SEQUENCE;provider=0;}
            else {
                uint64_t exposure_us=(uint64_t)ceil(job->requested*1000000);
                int soe=(frame.flags&V4L2_BUF_FLAG_TSTAMP_SRC_MASK)==V4L2_BUF_FLAG_TSTAMP_SRC_SOE;
                uint64_t now=milliseconds(job);
                discard=stamp<(soe?completed_us:applied_us) ||
                    (soe?now==UINT64_MAX || now*1000<stamp+exposure_us:stamp<applied_us+exposure_us);
                if(job->config.control_settle_ms && !soe &&
                   stamp<completed_us+(uint64_t)job->config.control_settle_ms*1000)discard=1;
            }
        }
        if(!status && frame.image && job->config.observe_frame) {
            job->config.observe_frame(job->config.observer_context,job->token,
                discarded,discard,&frame);
            /* Diagnostics cannot extend the deadline or publish after cancel. */
            status=interrupted(job);
        }
        if(!status && frame.image && discard) {
            dw_camera_raw_frame_release(&frame);++discarded;
            if(warming && discarded>=job->config.discard_frames) {
                /* EOF may precede control readback completion by a few ms.
                 * Fence from the programming transaction, not its readback.
                 * SOE must still follow the completed transaction. */
                uint64_t start=milliseconds(job);
                status=start==UINT64_MAX?DW_JOB_TIMEOUT:apply_controls(job,0);
                if(status)provider=job->hook_provider;
                else {
                    uint64_t end=milliseconds(job);
                    if(end==UINT64_MAX)status=DW_JOB_TIMEOUT;
                    else {applied_us=start*1000;completed_us=end*1000;warming=0;}
                }
            }
        }
    }
    /* Startup can restore saved settings after the initial writes. Check the
     * hardware again after the retained frame, while the sensor is powered. */
    if(!status && job->config.verify_controls) {
        provider=job->config.verify_controls(job->config.control_ops.context,job->plans);
        if(provider)status=DW_JOB_CONTROL;
        else status=interrupted(job);
    }
    int stopped=dw_camera_raw_stop(&job->raw);
    if(!status && stopped) {status=DW_JOB_RAW;provider=stopped;}
    if(!status) status=interrupted(job);
    if(status) job->config.failed(job->config.callback_context,job->token,status,provider,stopped);
    else job->config.complete(job->config.callback_context,job->token,frame.image,job->requested);
    dw_camera_raw_frame_release(&frame);
    return NULL;
}
dw_camera_job *dw_camera_job_create(const dw_camera_job_config *config) {
    if(!config || config->camera>1 || config->discard_frames>64 || config->control_settle_ms>1000 ||
       (config->control_settle_ms && config->startup_exposure_seconds<=0) ||
       !isfinite(config->startup_exposure_seconds) || config->startup_exposure_seconds<0 ||
       (config->startup_exposure_seconds>0 && !config->discard_frames) || !config->profile.path ||
       !config->profile.width || !config->profile.height ||
       strlen(config->profile.path)>=4096 || !config->complete || !config->failed) {errno=EINVAL;return NULL;}
    dw_camera_job *job=calloc(1,sizeof(*job));if(!job) return NULL;
    job->config=*config;strcpy(job->path,config->profile.path);job->config.profile.path=job->path;
    dw_camera_raw_ops raw=config->raw_ops;raw.pre_stream_context=job;raw.pre_stream=pre_stream;
    if(dw_camera_raw_init(&job->raw,&raw) || dw_camera_pipeline_init(&job->pipeline,&config->control_ops)) {
        free(job);errno=EINVAL;return NULL;
    }
    int error=pthread_mutex_init(&job->mutex,NULL);
    if(error) {dw_camera_pipeline_destroy(&job->pipeline);free(job);errno=error;return NULL;}
    atomic_init(&job->cancelled,0);return job;
}
int dw_camera_job_start(dw_camera_job *job,uint64_t token,double requested,int32_t gain,unsigned deadline_ms) {
    if(!job || !token || !isfinite(requested) || requested<=0 || !deadline_ms || deadline_ms>3600000) return DW_JOB_INVALID;
    pthread_mutex_lock(&job->mutex);
    if(job->joinable || job->raw.fd>=0 || job->raw.prepared || job->raw.buffer_count || job->raw.streaming) {
        pthread_mutex_unlock(&job->mutex);return DW_JOB_BUSY;
    }
    dw_camera_control_plan plans[3];
    if(dw_camera_job_plan(&job->config,requested,gain,plans)) {
        pthread_mutex_unlock(&job->mutex);return DW_JOB_INVALID;
    }
    uint64_t now=milliseconds(job);
    if(now==UINT64_MAX || now>=UINT64_MAX-deadline_ms) {pthread_mutex_unlock(&job->mutex);return DW_JOB_INVALID;}
    memcpy(job->plans,plans,sizeof(plans));job->token=token;job->requested=requested;job->gain=gain;
    job->deadline=now+deadline_ms;job->hook_status=job->hook_provider=0;
    atomic_store_explicit(&job->cancelled,0,memory_order_release);
    int error=pthread_create(&job->thread,NULL,worker,job);
    if(!error) job->joinable=1;
    pthread_mutex_unlock(&job->mutex);
    if(error) {errno=error;return DW_JOB_THREAD;}return 0;
}
void dw_camera_job_cancel(dw_camera_job *job) {
    if(job) atomic_store_explicit(&job->cancelled,1,memory_order_release);
}
int dw_camera_job_join(dw_camera_job *job) {
    if(!job) return DW_JOB_INVALID;
    pthread_mutex_lock(&job->mutex);
    if(!job->joinable) {pthread_mutex_unlock(&job->mutex);return 0;}
    if(job->joining || pthread_equal(pthread_self(),job->thread)) {pthread_mutex_unlock(&job->mutex);return DW_JOB_BUSY;}
    job->joining=1;pthread_t thread=job->thread;pthread_mutex_unlock(&job->mutex);
    int error=pthread_join(thread,NULL);
    pthread_mutex_lock(&job->mutex);job->joining=0;if(!error) job->joinable=0;pthread_mutex_unlock(&job->mutex);
    if(error) {errno=error;return DW_JOB_THREAD;}return 0;
}
int dw_camera_job_destroy(dw_camera_job *job) {
    if(!job) return 0;
    dw_camera_job_cancel(job);
    int status=dw_camera_job_join(job);
    if(status) return status; /* Never free a potentially live worker. */
    if(dw_camera_raw_stop(&job->raw)) return DW_JOB_RAW;
    dw_camera_pipeline_destroy(&job->pipeline);pthread_mutex_destroy(&job->mutex);free(job);
    return 0;
}
