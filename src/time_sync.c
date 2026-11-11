/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "time_sync.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct dw_time_sync {
    dw_controller *controller;
    dw_time_sync_config config;
    char address[INET6_ADDRSTRLEN];
    pthread_t worker;
    int wake[2];
    atomic_int stopped,finished;
};
static int query(void *context,const char *address,unsigned port,unsigned timeout,dw_network_time *value) {
    (void)context;return dw_network_time_query(address,port,timeout,value);
}
static int needed(dw_time_sync *job) {
    if(atomic_load(&job->stopped))return 0;
    pthread_mutex_lock(&job->controller->mutex);
    int result=!job->controller->shutting_down && !job->controller->native.utc_set;
    pthread_mutex_unlock(&job->controller->mutex);return result;
}
static uint64_t milliseconds(void) {
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC,&now) || now.tv_sec<0)return UINT64_MAX;
    return (uint64_t)now.tv_sec*1000+(unsigned long)now.tv_nsec/1000000;
}
static int pause_retry(dw_time_sync *job) {
    uint64_t start=milliseconds();if(start==UINT64_MAX || start>UINT64_MAX-job->config.retry_ms)return -1;
    uint64_t end=start+job->config.retry_ms;
    while(!atomic_load(&job->stopped)) {
        uint64_t now=milliseconds();if(now==UINT64_MAX)return -1;
        if(now>=end)return 0;
        struct pollfd descriptor={job->wake[0],POLLIN,0};
        int result=poll(&descriptor,1,(int)(end-now));
        if(result>=0)return 0;
        if(errno!=EINTR)return -1;
    }
    return 0;
}
static void *worker(void *context) {
    dw_time_sync *job=context;
    while(needed(job)) {
        dw_network_time value;
        if(!job->config.query(job->config.context,job->address,job->config.port,job->config.timeout_ms,&value)) {
            if(atomic_load(&job->stopped))break;
            int status=dw_controller_initialize_utc(job->controller,value.unix_seconds);
            if(status>=0)break; /* Includes a concurrent client UTC update. */
        }
        if(!needed(job))break;
        if(pause_retry(job))break;
    }
    atomic_store(&job->finished,1);return NULL;
}
dw_time_sync *dw_time_sync_start(dw_controller *controller,const dw_time_sync_config *config) {
    struct in6_addr address;
    if(!controller || !config || !config->address || strlen(config->address)>=INET6_ADDRSTRLEN ||
       !config->port || config->port>65535 || !config->timeout_ms || config->timeout_ms>5000 ||
       !config->retry_ms || config->retry_ms>60000 ||
       (inet_pton(AF_INET,config->address,&address)!=1 && inet_pton(AF_INET6,config->address,&address)!=1)) {
        errno=EINVAL;return NULL;
    }
    dw_time_sync *job=calloc(1,sizeof *job);if(!job)return NULL;
    job->controller=controller;job->config=*config;strcpy(job->address,config->address);
    if(!job->config.query)job->config.query=query;
    atomic_init(&job->stopped,0);atomic_init(&job->finished,0);
    if(pipe(job->wake)) {free(job);return NULL;}
    for(unsigned i=0;i<2;++i) {
        if(fcntl(job->wake[i],F_SETFD,FD_CLOEXEC) || fcntl(job->wake[i],F_SETFL,O_NONBLOCK)) {
            int saved=errno;close(job->wake[0]);close(job->wake[1]);free(job);errno=saved;return NULL;
        }
    }
    int error=pthread_create(&job->worker,NULL,worker,job);
    if(error) {close(job->wake[0]);close(job->wake[1]);free(job);errno=error;return NULL;}
    return job;
}
int dw_time_sync_stop(dw_time_sync *job) {
    if(!job)return 0;
    atomic_store(&job->stopped,1);
    /* Best-effort wake-up: a full pipe already holds a pending wake byte. */
    char wake=1;if(write(job->wake[1],&wake,1)<0) {/* nothing more to do */}
    int error=pthread_join(job->worker,NULL);
    if(error) {errno=error;return -1;}
    close(job->wake[0]);close(job->wake[1]);free(job);return 0;
}

int dw_time_sync_finished(const dw_time_sync *job) {return job?atomic_load(&job->finished):1;}
