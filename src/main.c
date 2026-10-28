/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dwarf.h"
#include "alpaca.h"
#include "controller.h"
#include "mini_filter.h"
#include "mini_camera.h"
#include "mini_motor.h"
#include "time_sync.h"
#include <arpa/inet.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <signal.h>
typedef struct {dw_controller *controller;dw_time_sync *time_sync;} runtime;
static void *shutdown_hardware(void *arg) {
    runtime *services=arg;dw_controller *controller=services->controller;sigset_t signals;int signal_number;
    sigemptyset(&signals);sigaddset(&signals,SIGTERM);sigaddset(&signals,SIGINT);
    if(sigwait(&signals,&signal_number))return NULL;
    (void)signal_number;
    pthread_mutex_lock(&controller->mutex);controller->shutting_down=1;
    pthread_mutex_unlock(&controller->mutex);
    dw_controller *wide=controller->wide_camera;
    if(wide) {pthread_mutex_lock(&wide->mutex);wide->shutting_down=1;pthread_mutex_unlock(&wide->mutex);}
    /* Keep retrying retained cleanup instead of exiting with live DMA/leases.
     * Recovery must refuse to start stock until this process has exited. */
    for(;;) {
        int motors=dw_controller_unbind_aux(controller);
        int camera=dw_controller_unbind_camera(controller);
        int wide_camera=wide?dw_controller_unbind_camera(wide):0;
        int filter=dw_controller_unbind_filter(controller);
        if(!motors && !camera && !wide_camera && !filter && !dw_time_sync_stop(services->time_sync))_exit(0);
        sleep(1);
    }
}
static int configure_identity(dw_native *state,const char *identifier) {
    if(identifier)return dw_native_set_identifier(state,identifier);
    if(state->backend==DW_BACKEND_SIMULATED)return 0;
    FILE *file=fopen("/proc/device-tree/serial-number","rb");
    if(!file)return 0; /* Host builds retain the explicit unconfigured label. */
    char serial[66];size_t n=fread(serial,1,65,file);
    int complete=fgetc(file)==EOF && !ferror(file);
    if(fclose(file))complete=0;
    if(n && serial[n-1]==0)--n;
    while(n && (serial[n-1]=='\n' || serial[n-1]=='\r'))--n;
    if(!complete || !n || n>64 || memchr(serial,0,n)) {errno=EINVAL;return -1;}
    serial[n]=0;return dw_native_set_identifier(state,serial);
}

static dw_time_sync *start_time(dw_controller *controller,const char *server,unsigned port,unsigned timeout,unsigned retry) {
    if(!server)return NULL;
    dw_time_sync_config config={.address=server,.port=port,.timeout_ms=timeout,.retry_ms=retry};
    dw_time_sync *job=dw_time_sync_start(controller,&config);
    if(!job)perror("Application UTC background sync unavailable; client provisioning remains available");
    else fputs("Application UTC background sync enabled\n",stderr);
    return job;
}
int main(int argc, char **argv) {
    const char *bind_address="127.0.0.1";
    const char *device_identifier=NULL,*site_settings=NULL;
    const char *time_server=NULL;unsigned time_port=123,time_timeout=1000,time_retry=15000,time_options=0;
    double travel_yaw=0,travel_pitch=0;
    int unrestricted=0,polar=0,mode_set=0;
    unsigned port=11111,alpaca_port=11111,discovery=32227;
    int port_set=0,mini_filter=0,mini_camera=0,mini_wide=0,mini_mount=0,mini_focus=0,positive_yaw=-1,positive_pitch=-1;dw_backend backend=DW_BACKEND_UNAVAILABLE;
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--simulate")) backend=DW_BACKEND_SIMULATED;
        else if(!strcmp(argv[i],"--mini-filter")) mini_filter=1;
        else if(!strcmp(argv[i],"--mini-camera")) mini_camera=1;
        else if(!strcmp(argv[i],"--mini-wide-camera")) mini_wide=1;
        else if(!strcmp(argv[i],"--mini-mount")) mini_mount=1;
        else if(!strcmp(argv[i],"--mini-focuser-readonly")) {
            if(mini_focus==2) {fputs("Choose one focuser mode\n",stderr);return 2;}mini_focus=1;
        }
        else if(!strcmp(argv[i],"--mini-focuser")) {
            if(mini_focus==1) {fputs("Choose one focuser mode\n",stderr);return 2;}mini_focus=2;
        }
        else if(!strcmp(argv[i],"--mini-mount-unrestricted")) unrestricted=1;
        else if(!strcmp(argv[i],"--mini-mount-mode") && i+1<argc && !mode_set) {
            const char *mode=argv[++i];mode_set=1;
            if(!strcmp(mode,"eq-north"))polar=1;
            else if(!strcmp(mode,"eq-south"))polar=-1;
            else if(strcmp(mode,"altaz")) {fputs("Mount mode requires altaz, eq-north or eq-south\n",stderr);return 2;}
        }
        else if(!strcmp(argv[i],"--mini-mount-travel") && i+1<argc) {
            char extra;const char *v=argv[++i];
            if(sscanf(v,"%lf,%lf%c",&travel_yaw,&travel_pitch,&extra)!=2 ||
               !isfinite(travel_yaw) || !isfinite(travel_pitch) || travel_yaw<=0 || travel_yaw>180 || travel_pitch<=0 || travel_pitch>90) {
                fputs("Mount travel requires positive yaw,pitch degrees (max180,90)\n",stderr);return 2;
            }
        }
        else if(!strcmp(argv[i],"--site-settings") && i+1<argc && !site_settings) site_settings=argv[++i];
        else if(!strcmp(argv[i],"--time-server") && i+1<argc && !time_server) time_server=argv[++i];
        else if((!strcmp(argv[i],"--time-port") || !strcmp(argv[i],"--time-timeout-ms") || !strcmp(argv[i],"--time-retry-ms")) && i+1<argc) {
            unsigned bit=!strcmp(argv[i],"--time-port")?1u:!strcmp(argv[i],"--time-timeout-ms")?2u:4u;
            char *end;errno=0;unsigned long value=strtoul(argv[++i],&end,10);
            if((time_options&bit) || errno || end==argv[i] || *end || !value || value>(bit==1?65535u:bit==2?5000u:60000u)) {
                fputs("Invalid or repeated network time option\n",stderr);return 2;
            }
            time_options|=bit;if(bit==1)time_port=(unsigned)value;else if(bit==2)time_timeout=(unsigned)value;else time_retry=(unsigned)value;
        }
        else if(!strcmp(argv[i],"--device-id") && i+1<argc) device_identifier=argv[++i];
        else if(!strcmp(argv[i],"--mini-mount-directions") && i+1<argc) {
            const char *directions=argv[++i];
            if(strlen(directions)!=3 || directions[1]!=',' ||
               (directions[0]!='0' && directions[0]!='1') || (directions[2]!='0' && directions[2]!='1')) {
                fputs("Mount directions require explicit validated yaw,pitch bits (e.g.0,1)\n",stderr);return 2;
            }
            positive_yaw=directions[0]-'0';positive_pitch=directions[2]-'0';
        }
        else if(!strcmp(argv[i],"--alpaca")) { /* Compatibility with installed mode controllers. */ }
        else if(!strcmp(argv[i],"--bind") && i+1<argc) bind_address=argv[++i];
        else if((!strcmp(argv[i],"--port") || !strcmp(argv[i],"--alpaca-port") || !strcmp(argv[i],"--discovery-port")) && i+1<argc) {
            int is_discovery=!strcmp(argv[i],"--discovery-port");
            int is_alpaca=!strcmp(argv[i],"--alpaca-port");
            char *end;errno=0;unsigned long v=strtoul(argv[++i],&end,10);
            if(errno || end==argv[i] || *end || (!v && !is_discovery) || v>65535) {fputs("Invalid port\n",stderr);return 2;}
            if(is_discovery) discovery=(unsigned)v;
            else if(is_alpaca) alpaca_port=(unsigned)v;
            else {port=(unsigned)v;port_set=1;}
        } else {
            fprintf(stderr,"Usage: %s [--simulate] [--alpaca] [--device-id identifier] [--site-settings /absolute/path] [--time-server NUMERIC_IP [--time-port 123] [--time-timeout-ms 1000] [--time-retry-ms 15000]] [--mini-filter] [--mini-camera] [--mini-wide-camera] [--mini-mount] [--mini-mount-directions yaw,pitch] [--mini-mount-mode altaz|eq-north|eq-south] [--mini-mount-travel yaw_degrees,pitch_degrees|--mini-mount-unrestricted] [--mini-focuser|--mini-focuser-readonly] [--bind IPv4] [--port PORT] [--alpaca-port 11111] [--discovery-port 32227|0]\n",argv[0]);
            return !strcmp(argv[i],"--help")?0:2;
        }
    }
    if(time_server || time_options) {
        struct in6_addr address;
        if(!time_server || (inet_pton(AF_INET,time_server,&address)!=1 && inet_pton(AF_INET6,time_server,&address)!=1)) {
            fputs("Network time requires a numeric IP\n",stderr);return 2;
        }
    }
    if((mini_filter || mini_camera || mini_wide || mini_mount || mini_focus || positive_yaw>=0) && backend==DW_BACKEND_SIMULATED) {
        fputs("Mini physical providers cannot be combined with simulation\n",stderr);return 2;
    }
    if(positive_yaw>=0 && !mini_mount) {fputs("Mount directions require --mini-mount\n",stderr);return 2;}
    if(travel_yaw>0 && (!mini_mount || positive_yaw<0)) {fputs("Mount travel requires a direction-configured physical mount\n",stderr);return 2;}
    if(unrestricted && (!mini_mount || positive_yaw<0 || travel_yaw>0)) {
        fputs("Unrestricted mount requires directions and no travel envelope\n",stderr);return 2;
    }
    if(mode_set && (!mini_mount || positive_yaw<0 || (!unrestricted && !travel_yaw))) {
        fputs("Mount mode requires a physical mount, directions and travel configuration\n",stderr);return 2;
    }
    if(!port_set)port=alpaca_port;
    dw_controller controller;
    if(dw_controller_init(&controller,backend)) {perror("controller");return 1;}
    if(site_settings && dw_controller_site_settings(&controller,site_settings)) {perror("Site settings");dw_controller_destroy(&controller);return 1;}
    if(configure_identity(&controller.native,device_identifier)) {perror("Device identifier");dw_controller_destroy(&controller);return 2;}
    dw_controller wide_controller;
    if(mini_wide) {
        if(dw_controller_init(&wide_controller,DW_BACKEND_UNAVAILABLE) ||
           dw_native_set_identifier(&wide_controller.native,controller.native.device_identifier)) {
            perror("Wide camera controller");return 1;
        }
        wide_controller.native.camera_number=1;controller.wide_camera=&wide_controller;
        controller.native.wide_camera_available=1;
    }
    int hardware=mini_camera || mini_wide || mini_filter || mini_mount || mini_focus;
    /* Hardware workers inherit blocked shutdown signals; sigwait owns cleanup. */
    if(hardware) {
        sigset_t signals;sigemptyset(&signals);sigaddset(&signals,SIGTERM);sigaddset(&signals,SIGINT);
        int error=pthread_sigmask(SIG_BLOCK,&signals,NULL);
        if(error) {fprintf(stderr,"Cannot block shutdown signals: %s\n",strerror(error));return 1;}
    }
    runtime services={.controller=&controller};
    services.time_sync=start_time(&controller,time_server,time_port,time_timeout,time_retry);
    if(hardware) {
        pthread_t shutdown_thread;
        int error=pthread_create(&shutdown_thread,NULL,shutdown_hardware,&services);
        if(error) {fprintf(stderr,"Cannot install hardware cleanup: %s\n",strerror(error));return 1;}
    }
    dw_filter_binding *filter=NULL;
    if(mini_filter && !(filter=dw_mini_filter_create(&controller))) {
        /* The background worker still references controller. Keep its
         * mutexes live until process exit on startup failure. */
        perror("Mini filter registration");return 1;
    }
    dw_mini_camera *camera=NULL;
    if(mini_camera && !(camera=dw_mini_camera_create(&controller))) {
        perror("Mini camera registration");return 1;
    }
    if(mini_wide && !dw_mini_wide_camera_create(&wide_controller)) {
        perror("Mini wide camera registration");return 1;
    }
    dw_mini_motor *motors=NULL;
    if((mini_mount || mini_focus) && !(motors=dw_mini_motor_create_configured(&controller,mini_mount,mini_focus,positive_yaw,positive_pitch))) {
        perror("Mini motor registration");return 1;
    }
    if(mini_focus==2 && dw_mini_motor_enable_focuser(motors)) {
        perror("enable physical focuser");(void)dw_mini_motor_destroy(motors);return 1;
    }
    if(travel_yaw>0 && dw_mini_motor_set_travel(motors,travel_yaw,travel_pitch)) {perror("Mount travel");return 1;}
    if(unrestricted && dw_mini_motor_set_unrestricted(motors)) {perror("Unrestricted mount");return 1;}
    if(mode_set && dw_mini_motor_set_mode(motors,polar)) {perror("Mount geometry");return 1;}
    fputs("DWARF Mini native Alpaca service\n",stderr);
    (void)dw_alpaca_serve(bind_address,port,discovery,&controller);
    perror("Alpaca service failed");return 1;
}
