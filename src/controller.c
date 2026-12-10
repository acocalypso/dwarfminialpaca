/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "controller.h"
#include "alpaca_contract.h"
#include <errno.h>
#include <math.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static double monotonic(void) {
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec+t.tv_nsec/1e9;
}
static int set_utc(dw_controller *c,double utc,int initialize) {
    char text[32];
    if(!c || dw_utc_format(utc,text)) {errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->mutex);
    int result=-1;
    if(c->shutting_down)errno=EBUSY;
    else if(initialize && c->native.utc_set)result=1;
    else {
        c->native.utc_reference=utc;c->native.utc_monotonic=monotonic();
        c->native.utc_set=1;result=0;
    }
    pthread_mutex_unlock(&c->mutex);return result;
}
int dw_controller_set_utc(dw_controller *c,double utc) {return set_utc(c,utc,0);}
int dw_controller_initialize_utc(dw_controller *c,double utc) {return set_utc(c,utc,1);}
int dw_controller_init(dw_controller *c,dw_backend backend) {
    c->shutting_down=0;
    c->wide_camera=NULL;
    int error=pthread_mutex_init(&c->mutex,NULL);
    if(error) {errno=error;return -1;}
    error=pthread_mutex_init(&c->camera_mutex,NULL);
    if(error) {pthread_mutex_destroy(&c->mutex);errno=error;return -1;}
    error=pthread_mutex_init(&c->filter_mutex,NULL);
    if(error) {pthread_mutex_destroy(&c->camera_mutex);pthread_mutex_destroy(&c->mutex);errno=error;return -1;}
    error=pthread_mutex_init(&c->aux_mutex,NULL);
    if(error) {pthread_mutex_destroy(&c->filter_mutex);pthread_mutex_destroy(&c->camera_mutex);pthread_mutex_destroy(&c->mutex);errno=error;return -1;}
    error=pthread_mutex_init(&c->site_mutex,NULL);
    if(error) {pthread_mutex_destroy(&c->aux_mutex);pthread_mutex_destroy(&c->filter_mutex);pthread_mutex_destroy(&c->camera_mutex);pthread_mutex_destroy(&c->mutex);errno=error;return -1;}
    c->site_store_enabled=0;c->site_store.directory=c->site_store.lock=-1;
    memset(c->aux,0,sizeof(c->aux));memset(c->aux_cleanup_failed,0,sizeof(c->aux_cleanup_failed));
    memset(&c->camera,0,sizeof(c->camera));c->camera_cleanup_failed=0;
    memset(&c->filter,0,sizeof(c->filter));c->filter_cleanup_failed=c->filter_moving=0;c->filter_generation=0;
    dw_native_init(&c->native,backend,monotonic());c->configured_exposure_seconds=0;return 0;
}
static void apply_site(dw_native *s,const dw_site_config *v) {
    s->site_lat=v->latitude;s->site_lon=v->longitude;s->site_elevation=v->elevation;
    s->site_lat_set=(v->valid&1)!=0;s->site_lon_set=(v->valid&2)!=0;s->site_elevation_set=(v->valid&4)!=0;
}
int dw_controller_site_settings(dw_controller *c,const char *path) {
    if(c->site_store_enabled) {errno=EBUSY;return -1;}
    dw_site_config v;
    if(dw_site_store_open(&c->site_store,path,&v))return -1;
    apply_site(&c->native,&v);c->site_store_enabled=1;return 0;
}
static void invalidate_camera(dw_controller *c) {
    dw_native *s=&c->native;
    s->connected[DW_CAMERA]=s->exposing=s->ready=s->capture_failed=0;
    if(!++s->exposure_generation) ++s->exposure_generation;
    dw_image_frame_release(s->last_image.frame);s->last_image.frame=NULL;
}
int dw_controller_destroy(dw_controller *c) {
    if(dw_controller_unbind_aux(c)) return -1;
    if(dw_controller_unbind_filter(c)) return -1;
    if(dw_controller_unbind_camera(c)) return -1;
    dw_site_store_close(&c->site_store);pthread_mutex_destroy(&c->site_mutex);
    pthread_mutex_destroy(&c->filter_mutex);pthread_mutex_destroy(&c->aux_mutex);
    dw_native_destroy(&c->native);pthread_mutex_destroy(&c->camera_mutex);
    pthread_mutex_destroy(&c->mutex);return 0;
}
static int aux_index(int device) {return device==DW_TELESCOPE?0:device==DW_FOCUSER?1:-1;}
int dw_controller_bind_aux(dw_controller *c,int device,const dw_aux_provider *p) {
    int index=aux_index(device);
    if(index<0 || !p || !p->connect || !p->request || !p->stop) {errno=EINVAL;return -1;}
    if(pthread_mutex_trylock(&c->aux_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);int result=-1;
    if(c->aux[index].request || c->native.connected[device]) errno=EBUSY;
    else {c->aux[index]=*p;c->aux_cleanup_failed[index]=0;result=0;}
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->aux_mutex);return result;
}
int dw_controller_release_aux(dw_controller *c,int device,void *context) {
    int index=aux_index(device);if(index<0) {errno=EINVAL;return -1;}
    if(pthread_mutex_trylock(&c->aux_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);dw_aux_provider p=c->aux[index];
    if(context && p.context!=context) {pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->aux_mutex);return 0;}
    c->native.connected[device]=0;pthread_mutex_unlock(&c->mutex);
    int status=p.request?p.stop(p.context,device):0;
    pthread_mutex_lock(&c->mutex);c->aux_cleanup_failed[index]=status!=0;
    if(!status)memset(&c->aux[index],0,sizeof(c->aux[index]));
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->aux_mutex);
    if(status) {errno=EIO;return -1;}return 0;
}
int dw_controller_unbind_aux(dw_controller *c) {
    int a=dw_controller_release_aux(c,DW_TELESCOPE,NULL);
    int b=dw_controller_release_aux(c,DW_FOCUSER,NULL);return a||b?-1:0;
}
int dw_controller_bind_filter(dw_controller *c,const dw_filter_provider *provider) {
    if(!provider || !provider->connect || !provider->move || !provider->stop) {errno=EINVAL;return -1;}
    if(pthread_mutex_trylock(&c->filter_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);
    int status=-1;
    if(c->filter.move || c->native.connected[DW_FILTERWHEEL] || c->native.filter_end) errno=EBUSY;
    else {
        c->filter=*provider;c->filter_cleanup_failed=c->filter_moving=0;
        c->native.filter_position=-1;c->native.filter_target=-1;status=0;
    }
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->filter_mutex);return status;
}
int dw_controller_complete_filter(dw_controller *c,void *context,uint64_t generation,int status) {
    pthread_mutex_lock(&c->mutex);int result=-1;
    if(c->filter.context==context && c->filter.start_move && generation &&
       c->filter_generation==generation && c->filter_moving &&
       c->native.connected[DW_FILTERWHEEL]) {
        c->filter_moving=0;c->filter_cleanup_failed=status!=0;
        c->native.filter_end=0;
        c->native.filter_position=status?-1:c->native.filter_target;result=0;
    }
    pthread_mutex_unlock(&c->mutex);return result;
}
static int release_filter(dw_controller *c,void *expected,int match) {
    if(pthread_mutex_trylock(&c->filter_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);
    dw_filter_provider provider=c->filter;
    if(match && provider.context!=expected) {
        pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->filter_mutex);return 0;
    }
    if(provider.move) {
        c->native.connected[DW_FILTERWHEEL]=0;c->native.filter_end=0;
        c->native.filter_position=c->native.filter_target=-1;
        c->filter_moving=1;
        if(!++c->filter_generation)++c->filter_generation;
    }
    pthread_mutex_unlock(&c->mutex);
    int status=provider.move?provider.stop(provider.context):0;
    pthread_mutex_lock(&c->mutex);
    c->filter_moving=0;c->filter_cleanup_failed=status!=0;
    if(!status) memset(&c->filter,0,sizeof(c->filter));
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->filter_mutex);
    if(status) {errno=EIO;return -1;}return 0;
}
int dw_controller_unbind_filter(dw_controller *c) {return release_filter(c,NULL,0);}
int dw_controller_release_filter(dw_controller *c,void *context) {return release_filter(c,context,1);}
int dw_controller_bind_camera(dw_controller *c,const dw_raw_camera_profile *p,const dw_camera_provider *provider) {
    if(!provider || !provider->connect || !provider->start || !provider->stop) {errno=EINVAL;return -1;}
    if(pthread_mutex_trylock(&c->camera_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);
    int status=-1;
    if(c->camera.start) errno=EBUSY;
    else if(!(status=dw_native_configure_raw_camera(&c->native,p))) c->camera=*provider;
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->camera_mutex);return status;
}
int dw_controller_unbind_camera(dw_controller *c) {
    if(pthread_mutex_trylock(&c->camera_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);
    dw_camera_provider provider=c->camera;
    if(provider.start) invalidate_camera(c);
    pthread_mutex_unlock(&c->mutex);
    int status=provider.start?provider.stop(provider.context):0;
    pthread_mutex_lock(&c->mutex);
    c->camera_cleanup_failed=status!=0;
    if(!status) memset(&c->camera,0,sizeof(c->camera));
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->camera_mutex);
    if(status) {errno=EIO;return -1;}return 0;
}
int dw_controller_configure_raw_camera(dw_controller *c,const dw_raw_camera_profile *p) {
    if(pthread_mutex_trylock(&c->camera_mutex)) {errno=EBUSY;return -1;}
    pthread_mutex_lock(&c->mutex);
    int status=-1;
    if(c->camera.start) errno=EBUSY;
    else status=dw_native_configure_raw_camera(&c->native,p);
    pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->camera_mutex);return status;
}
static void provider_error(dw_alpaca_reply *r,int error,const char *message) {
    r->error=error;r->has_value=r->image=0;
    snprintf(r->message,sizeof(r->message),"%s",message);
}
/* Keep normal transaction validation even when admission is rejected. */
static void rejected(dw_controller *c,const dw_alpaca_request *q,dw_alpaca_reply *r,int error,const char *message) {
    dw_alpaca_request check=*q;check.put=0;strcpy(check.member,"supportedactions");
    dw_alpaca_dispatch(&c->native,&check,r,monotonic());
    if(!r->error) provider_error(r,error,message);
}
/* Physical auxiliary dispatch never calls the simulator motion implementation.
 * Only storage/clock/metadata members pass through the shared native state. */
static void camera_temperature(dw_controller *c,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    /* Keep the provider alive across its bounded read without holding the global
     * state mutex or stopping a real exposure. Disconnect waits for this read. */
    pthread_mutex_lock(&c->camera_mutex);pthread_mutex_lock(&c->mutex);
    dw_camera_provider p=c->camera;int read_temperature=0;
    if(!p.temperature)dw_alpaca_dispatch(&c->native,q,r,monotonic());
    else {
        dw_alpaca_request check=*q;strcpy(check.member,"connected");
        dw_alpaca_dispatch(&c->native,&check,r,monotonic());r->has_value=0;
        if(!r->error && !c->native.connected[DW_CAMERA])provider_error(r,DW_NOT_CONNECTED,"Camera is not connected");
        else if(!r->error && c->camera_cleanup_failed)provider_error(r,DW_CAPTURE_FAILED,"Camera cleanup requires retry");
        else if(!r->error)read_temperature=1;
    }
    pthread_mutex_unlock(&c->mutex);
    if(read_temperature) {
        double celsius=NAN;
        if(p.temperature(p.context,&celsius) || !isfinite(celsius))
            provider_error(r,DW_HARDWARE_UNAVAILABLE,"Camera temperature telemetry is unavailable");
        else {r->has_value=1;snprintf(r->value,sizeof(r->value),"%.12g",celsius);}
    }
    pthread_mutex_unlock(&c->camera_mutex);
}
static int aux_shared(const dw_alpaca_request *q) {
    const char *m=q->member;
    if(!q->put && (!strcmp(m,"connected") || !strcmp(m,"name") ||
       !strcmp(m,"driverversion") || !strcmp(m,"interfaceversion") || !strcmp(m,"supportedactions")))return 1;
    return q->device==DW_TELESCOPE && (!strcmp(m,"utcdate") ||
        !strcmp(m,"sitelatitude") || !strcmp(m,"sitelongitude") || !strcmp(m,"siteelevation") ||
        !strcmp(m,"targetrightascension") || !strcmp(m,"targetdeclination") ||
        (!q->put && !strcmp(m,"siderealtime")));
}
static void aux_dispatch(dw_controller *c,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    int index=aux_index(q->device);
    /* The MCU monitor also owns this mutex for bounded status reads. Queue
     * requests behind it instead of randomly rejecting NINA's release/stop. */
    if(pthread_mutex_lock(&c->aux_mutex)) {
        pthread_mutex_lock(&c->mutex);rejected(c,q,r,DW_INVALID_OPERATION,"Motor provider operation in progress");
        pthread_mutex_unlock(&c->mutex);return;
    }
    pthread_mutex_lock(&c->mutex);
    dw_aux_provider p=c->aux[index];
    if(!p.request) {
        dw_alpaca_dispatch(&c->native,q,r,monotonic());
        pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->aux_mutex);return;
    }
    int shared=aux_shared(q);dw_alpaca_request check=*q;
    if(!shared || (c->shutting_down && q->put)) {check.put=0;strcpy(check.member,"supportedactions");}
    dw_alpaca_dispatch(&c->native,&check,r,monotonic());
    if(!shared)r->has_value=0;
    int action=0,connected=c->native.connected[q->device];
    if(!r->error && c->shutting_down && q->put)provider_error(r,DW_INVALID_OPERATION,"Hardware providers are shutting down");
    if(!r->error && q->put && !strcmp(q->member,"connected")) {
        const char *v=NULL;for(size_t i=0;i<q->count;i++)if(!strcasecmp(q->params[i].name,"Connected"))v=q->params[i].value;
        if(!v || (strcasecmp(v,"true") && strcasecmp(v,"false")))provider_error(r,DW_INVALID_VALUE,"Missing or invalid Boolean parameter");
        else if(!strcasecmp(v,"false")) {action=2;c->native.connected[q->device]=0;}
        else if(c->aux_cleanup_failed[index])provider_error(r,DW_HARDWARE_UNAVAILABLE,"Motor cleanup requires disconnect retry");
        else if(!connected)action=1;
    } else if(!r->error && shared) {
        /* Metadata and clock/site storage were dispatched exactly once. */
    } else if(!r->error && c->aux_cleanup_failed[index])provider_error(r,DW_HARDWARE_UNAVAILABLE,"Motor cleanup requires disconnect retry");
    else if(!r->error)action=3;
    pthread_mutex_unlock(&c->mutex);
    int status=0,synchronous=0;
    dw_alpaca_request operation=*q;
    if(q->put && q->device==DW_TELESCOPE &&
       (!strcmp(q->member,"slewtocoordinates") || !strcmp(q->member,"slewtotarget") || !strcmp(q->member,"slewtoaltaz"))) {
        strcpy(operation.member,!strcmp(q->member,"slewtocoordinates")?"slewtocoordinatesasync":
            !strcmp(q->member,"slewtotarget")?"slewtotargetasync":"slewtoaltazasync");synchronous=1;
    }
    if(action==1)status=p.connect(p.context,q->device);
    else if(action==2)status=p.stop(p.context,q->device);
    else if(action==3)p.request(p.context,&operation,r);
    if(action==1 || action==2) {
        pthread_mutex_lock(&c->mutex);
        c->native.connected[q->device]=action==1 && !status;c->aux_cleanup_failed[index]=status!=0;
        if(status)provider_error(r,DW_HARDWARE_UNAVAILABLE,"Motor provider operation failed; disconnect to retry cleanup");
        pthread_mutex_unlock(&c->mutex);
    }
    pthread_mutex_unlock(&c->aux_mutex);
    if(synchronous && action==3 && !r->error) {
        /* Synchronous v3 compatibility waits outside both admission locks.
         * Abort/disconnect and the feedback monitor must remain serviceable. */
        dw_alpaca_request poll={.device=DW_TELESCOPE};strcpy(poll.member,"slewing");
        double deadline=monotonic()+420;
        for(;;) {
            dw_alpaca_reply state;dw_controller_alpaca(c,&poll,&state);
            if(state.error) {provider_error(r,state.error,state.message);break;}
            if(!strcmp(state.value,"false"))break;
            if(monotonic()>deadline) {
                dw_alpaca_request abort={.device=DW_TELESCOPE,.put=1};strcpy(abort.member,"abortslew");
                dw_controller_alpaca(c,&abort,&state);
                provider_error(r,DW_HARDWARE_UNAVAILABLE,"Synchronous slew deadline exceeded; halt requested");break;
            }
            struct timespec delay={0,20000000};nanosleep(&delay,NULL);
        }
    }
}
/* Disk I/O never owns the device admission or global state mutex. A separate
 * writer lock prevents concurrent site PUTs from losing each other's fields. */
static void save_site(dw_controller *c,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    pthread_mutex_lock(&c->site_mutex);pthread_mutex_lock(&c->mutex);
    if(c->shutting_down) {
        rejected(c,q,r,DW_INVALID_OPERATION,"Hardware providers are shutting down");
        pthread_mutex_unlock(&c->mutex);pthread_mutex_unlock(&c->site_mutex);return;
    }
    dw_native shadow=c->native;
    dw_alpaca_dispatch(&shadow,q,r,monotonic());
    c->native.transaction=shadow.transaction;
    dw_site_config v={shadow.site_lat,shadow.site_lon,shadow.site_elevation,
        (shadow.site_lat_set?1u:0u)|(shadow.site_lon_set?2u:0u)|(shadow.site_elevation_set?4u:0u)};
    pthread_mutex_unlock(&c->mutex);
    if(!r->error) {
        int status=dw_site_store_save(&c->site_store,&v);
        pthread_mutex_lock(&c->mutex);
        if(status==0 || status==-2)apply_site(&c->native,&v);
        if(status)provider_error(r,DW_HARDWARE_UNAVAILABLE,status==-2?
            "Site published but directory durability is uncertain":"Site storage failed; settings unchanged");
        pthread_mutex_unlock(&c->mutex);
    }
    pthread_mutex_unlock(&c->site_mutex);
}
void dw_controller_alpaca(dw_controller *c,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    if(q->device==DW_CAMERA && q->number) {
        if(q->number!=1 || !c->wide_camera || dw_alpaca_contract(q)) {
            pthread_mutex_lock(&c->mutex);rejected(c,q,r,DW_INVALID_VALUE,"Camera number is not configured");
            pthread_mutex_unlock(&c->mutex);return;
        }
        dw_controller *wide=c->wide_camera;
        /* Both cameras use the mount/client UTC, including on devices whose
         * Linux wall clock is unset. Never share exposure generations/frames. */
        pthread_mutex_lock(&c->mutex);pthread_mutex_lock(&wide->mutex);
        wide->native.utc_set=c->native.utc_set;
        wide->native.utc_reference=c->native.utc_reference;
        wide->native.utc_monotonic=c->native.utc_monotonic;
        pthread_mutex_unlock(&wide->mutex);pthread_mutex_unlock(&c->mutex);
        dw_alpaca_request routed=*q;routed.number=0;
        dw_controller_alpaca(wide,&routed,r);return;
    }
    if(!q->put && q->device==DW_CAMERA && !strcmp(q->member,"ccdtemperature")) {
        camera_temperature(c,q,r);return;
    }

    pthread_mutex_lock(&c->mutex);
    int persist=c->site_store_enabled && q->put && q->device==DW_TELESCOPE &&
        (!strcmp(q->member,"sitelatitude") || !strcmp(q->member,"sitelongitude") || !strcmp(q->member,"siteelevation"));
    int index=aux_index(q->device),physical_aux=index>=0 && c->aux[index].request!=NULL;
    pthread_mutex_unlock(&c->mutex);
    if(persist) {save_site(c,q,r);return;}
    if(physical_aux) {aux_dispatch(c,q,r);return;}
    pthread_mutex_lock(&c->mutex);
    if(c->shutting_down && q->put) {
        rejected(c,q,r,DW_INVALID_OPERATION,"Hardware providers are shutting down");
        pthread_mutex_unlock(&c->mutex);return;
    }
    pthread_mutex_unlock(&c->mutex);
    int camera_put=q->put && q->device==DW_CAMERA;
    int filter_put=q->put && q->device==DW_FILTERWHEEL;
    if(filter_put && pthread_mutex_trylock(&c->filter_mutex)) {
        pthread_mutex_lock(&c->mutex);
        rejected(c,q,r,DW_INVALID_OPERATION,"Filter provider operation in progress");
        pthread_mutex_unlock(&c->mutex);return;
    }
    if(camera_put && pthread_mutex_trylock(&c->camera_mutex)) {
        pthread_mutex_lock(&c->mutex);
        rejected(c,q,r,DW_INVALID_OPERATION,"Camera provider operation in progress");
        pthread_mutex_unlock(&c->mutex);return;
    }
    pthread_mutex_lock(&c->mutex);
    dw_native_update(&c->native,monotonic());
    dw_camera_provider provider=c->camera;
    dw_filter_provider filter=c->filter;
    int filter_connection=filter_put && !strcmp(q->member,"connected");
    int filter_move=filter_put && !strcmp(q->member,"position");
    int filter_was_connected=c->native.connected[DW_FILTERWHEEL];
    int connection=camera_put && !strcmp(q->member,"connected");
    int abort=camera_put && !strcmp(q->member,"abortexposure");
    int start=camera_put && !strcmp(q->member,"startexposure");
    int was_connected=c->native.connected[DW_CAMERA];
    int filter_holds_camera=0;
    dw_backend backend=c->native.backend;
    /* Reuse native validation; only a registered camera can pass admission.
     * Temporary simulator policy never escapes the state mutex. */
    if(provider.start && connection) c->native.backend=DW_BACKEND_SIMULATED;
    if(filter.move && filter_connection) c->native.backend=DW_BACKEND_SIMULATED;
    if(start && (c->filter_moving || c->filter_cleanup_failed))
        rejected(c,q,r,DW_INVALID_OPERATION,"Filter movement or cleanup in progress");
    else if(filter.move && filter_move && c->filter_moving)
        rejected(c,q,r,DW_INVALID_OPERATION,"Filter movement in progress");
    else if(filter.move && filter_move && (c->native.exposing || c->camera_cleanup_failed))
        rejected(c,q,r,DW_INVALID_OPERATION,"Camera exposure or cleanup in progress");
    else if(filter.move && filter_put && c->filter_cleanup_failed && !filter_connection)
        rejected(c,q,r,DW_HARDWARE_UNAVAILABLE,"Filter cleanup requires retry");
    else if(filter.move && filter_move && pthread_mutex_trylock(&c->camera_mutex))
        rejected(c,q,r,DW_INVALID_OPERATION,"Camera provider operation in progress");
    else if(provider.start && camera_put && c->camera_cleanup_failed && !connection && !abort)
        rejected(c,q,r,DW_CAPTURE_FAILED,"Camera cleanup requires retry");
    else {
        filter_holds_camera=filter.move && filter_move;
        dw_alpaca_dispatch(&c->native,q,r,monotonic());
    }
    c->native.backend=backend;
    int enabled=c->native.connected[DW_CAMERA];
    uint64_t generation=c->native.exposure_generation;
    double seconds=c->native.exposure_duration;int gain=c->native.gain,light=c->native.light;
    int action=0;
    int filter_action=0,filter_slot=c->native.filter_target;
    if(filter.move && filter_put && !r->error) {
        if(filter_connection && c->native.connected[DW_FILTERWHEEL] && !filter_was_connected) {
            c->native.connected[DW_FILTERWHEEL]=0;
            if(c->filter_cleanup_failed) provider_error(r,DW_HARDWARE_UNAVAILABLE,"Filter cleanup requires retry");
            else if(c->native.exposing || c->camera_cleanup_failed)
                provider_error(r,DW_INVALID_OPERATION,"Camera exposure or cleanup in progress");
            /* Camera abort/disconnect clear exposure state before stop returns.
             * Try-lock under the state mutex to avoid reversing the lock order. */
            else if(pthread_mutex_trylock(&c->camera_mutex))
                provider_error(r,DW_INVALID_OPERATION,"Camera provider operation in progress");
            else {
                filter_holds_camera=1;
                filter_action=1;
            }
        } else if(filter_connection && !c->native.connected[DW_FILTERWHEEL]) filter_action=2;
        else if(filter_move) filter_action=3;
        if(filter_action) {
            c->filter_moving=1;c->native.filter_end=0;c->native.filter_position=-1;
            if(!++c->filter_generation)++c->filter_generation;
        }
    }
    /* ASCOM defines zero offsets when corrections are unavailable. The native
     * array means no correction, not measured focus calibration or motion. */
    if(filter.move && !q->put && q->device==DW_FILTERWHEEL && !r->error) {
        if(!strcmp(q->member,"position") && filter.start_move && c->filter_cleanup_failed)
            provider_error(r,DW_HARDWARE_UNAVAILABLE,"Filter command failed; disconnect for cleanup retry");
        else if(!strcmp(q->member,"description")) strcpy(r->value,"\"Registered filter provider; commanded position only\"");
        else if(!strcmp(q->member,"driverinfo")) strcpy(r->value,"\"Author: " DW_AUTHOR "; C native runtime; registered filter provider\"");
    }
    if(provider.start && camera_put && !r->error) {
        if(connection && enabled && !was_connected) {
            c->native.connected[DW_CAMERA]=0;
            if(c->camera_cleanup_failed) provider_error(r,DW_CAPTURE_FAILED,"Camera cleanup requires retry");
            else action=1;
        } else if(connection && !enabled) action=2;
        else if(abort) action=2;
        else if(start) action=3;
    }
    if(provider.start && !q->put && q->device==DW_CAMERA && !r->error) {
        if(!strcmp(q->member,"canabortexposure")) strcpy(r->value,"true");
        else if(!strcmp(q->member,"description")) strcpy(r->value,"\"Independent native controller; registered RAW camera provider\"");
        else if(!strcmp(q->member,"driverinfo")) strcpy(r->value,"\"Author: " DW_AUTHOR "; C native runtime; registered RAW camera provider\"");
    }
    if(!r->error && q->put && q->device==DW_CAMERA && !strcmp(q->member,"startexposure"))
        c->configured_exposure_seconds=c->native.exposure_duration;
    uint64_t filter_generation=c->filter_generation;
    pthread_mutex_unlock(&c->mutex);
    int filter_status=0,commanded=-1;
    if(filter_action==1) {
        filter_status=filter.connect(filter.context,&commanded);
        if(!filter_status && (commanded < -1 || commanded > 2)) filter_status=-1;
    } else if(filter_action==2) filter_status=filter.stop(filter.context);
    else if(filter_action==3) filter_status=filter.start_move?
        filter.start_move(filter.context,filter_generation,(unsigned)filter_slot):
        filter.move(filter.context,(unsigned)filter_slot);
    /* Successful asynchronous admission may already have completed on its
     * worker. Never overwrite that terminal result or clear its reservation. */
    if(filter_action && !(filter_action==3 && filter.start_move && !filter_status)) {
        pthread_mutex_lock(&c->mutex);
        c->filter_moving=0;
        if(filter_action==1) c->native.connected[DW_FILTERWHEEL]=!filter_status;
        if(filter_status) {
            c->filter_cleanup_failed=1;c->native.filter_position=-1;
            provider_error(r,DW_HARDWARE_UNAVAILABLE,"Filter provider operation failed");
        } else {
            c->filter_cleanup_failed=0;
            c->native.filter_position=filter_action==1?commanded:filter_action==3?filter_slot:-1;
        }
        pthread_mutex_unlock(&c->mutex);
    }
    int status=0;
    if(action==1) status=provider.connect(provider.context);
    else if(action==2) status=provider.stop(provider.context);
    else if(action==3) status=provider.start(provider.context,generation,seconds,gain,light);
    if(action) {
        pthread_mutex_lock(&c->mutex);
        if(action==1) {
            c->native.connected[DW_CAMERA]=!status;
            /* Failed connect may own partially initialized resources. */
            if(status) c->camera_cleanup_failed=1;
        } else if(action==2) {
            c->camera_cleanup_failed=status!=0;
            if(status && c->native.connected[DW_CAMERA]) c->native.capture_failed=1;
        }
        else if(status) {
            /* Even a synchronous delivery cannot survive failed admission. */
            if(c->native.exposure_generation==generation) {
                c->native.exposing=c->native.ready=0;c->native.capture_failed=1;
                dw_image_frame_release(c->native.last_image.frame);c->native.last_image.frame=NULL;
            }
            c->camera_cleanup_failed=1;
        }
        if(status) provider_error(r,DW_CAPTURE_FAILED,"Camera provider operation failed");
        pthread_mutex_unlock(&c->mutex);
    }
    if(camera_put || filter_holds_camera) pthread_mutex_unlock(&c->camera_mutex);
    if(filter_put) pthread_mutex_unlock(&c->filter_mutex);
}
void dw_controller_snapshot(dw_controller *c,dw_native *s) {
    pthread_mutex_lock(&c->mutex);
    dw_native_update(&c->native,monotonic());*s=c->native;
    s->last_image.frame=NULL;
    pthread_mutex_unlock(&c->mutex);
}
int dw_controller_complete_image(dw_controller *c,uint64_t generation,dw_image_frame *frame,double duration) {
    pthread_mutex_lock(&c->mutex);
    int status=dw_native_complete_image(&c->native,generation,frame,duration);
    pthread_mutex_unlock(&c->mutex);return status;
}
int dw_controller_fail_image(dw_controller *c,uint64_t generation) {
    pthread_mutex_lock(&c->mutex);
    int status=dw_native_fail_image(&c->native,generation);
    pthread_mutex_unlock(&c->mutex);return status;
}
int dw_controller_fail_camera(dw_controller *c,uint64_t generation,int cleanup_status) {
    pthread_mutex_lock(&c->mutex);
    int status=dw_native_fail_image(&c->native,generation);
    if(c->camera.start && cleanup_status) c->camera_cleanup_failed=1;
    pthread_mutex_unlock(&c->mutex);return status;
}
