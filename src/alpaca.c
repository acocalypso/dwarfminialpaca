/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "alpaca.h"
#include <errno.h>
#include <math.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static void value(dw_alpaca_reply *r,const char *format,...) {
    va_list args;va_start(args,format);vsnprintf(r->value,sizeof(r->value),format,args);va_end(args);
    r->has_value=1;
}
static void fail(dw_alpaca_reply *r,int code,const char *message) {
    r->error=code;r->has_value=0;r->image=0;snprintf(r->message,sizeof(r->message),"%s",message);
}
static const char *param(const dw_alpaca_request *q,const char *name) {
    for(size_t i=0;i<q->count;++i) if(!strcasecmp(q->params[i].name,name)) return q->params[i].value;
    return NULL;
}
static int number(const dw_alpaca_request *q,const char *key,double low,double high,double *out,dw_alpaca_reply *r) {
    const char *s=param(q,key);char *end;errno=0;
    double v=s?strtod(s,&end):0;
    if(!s || !*s || errno || end==s || *end || !isfinite(v) || v<low || v>high) {
        fail(r,DW_INVALID_VALUE,"Missing or out-of-range numeric parameter");return -1;
    }
    *out=v;return 0;
}
static int integer(const dw_alpaca_request *q,const char *key,int low,int high,int *out,dw_alpaca_reply *r) {
    const char *text=param(q,key);char *end;errno=0;
    long v=text?strtol(text,&end,10):0;
    if(!text || !*text || errno || end==text || *end || v<low || v>high) {
        fail(r,DW_INVALID_VALUE,"Missing or invalid integer parameter");return -1;
    }
    *out=(int)v;return 0;
}
static int boolean(const dw_alpaca_request *q,const char *key,int *out,dw_alpaca_reply *r) {
    const char *v=param(q,key);
    if(v && !strcasecmp(v,"true")) {*out=1;return 0;}
    if(v && !strcasecmp(v,"false")) {*out=0;return 0;}
    fail(r,DW_INVALID_VALUE,"Missing or invalid Boolean parameter");return -1;
}
static double wrap(double x,double period) {x=fmod(x,period);return x<0?x+period:x;}
static double utc_now(const dw_native *s,double now) {
    if(s->utc_set)return s->utc_reference+fmax(0,now-s->utc_monotonic);
    return s->backend==DW_BACKEND_SIMULATED?(double)time(NULL):NAN;
}
static void record_start(dw_native *s,double start) {
    /* Use the UTC mapping at admission even if the client changes it during
     * capture. Never date a frame from before the request or invent UTC. */
    double elapsed=start-s->exposure_start;
    if(!isfinite(elapsed) || elapsed<0 ||
       dw_utc_format(s->exposure_start_utc+elapsed,s->last_start))s->last_start[0]=0;
    else s->last_start[23]=0; /* FITS UTC, keep milliseconds and omit Z. */
}
static void clear_image(dw_native *s) {
    dw_image_frame_release(s->last_image.frame);s->last_image.frame=NULL;
}
static void next_exposure(dw_native *s) {
    if(!++s->exposure_generation) ++s->exposure_generation;
}
static double fraction(double now,double start,double end) {return now>=end?1:(now-start)/(end-start);}
void dw_native_update(dw_native *s,double now) {
    double previous=s->last_tick;
    double elapsed=fmax(0,now-previous);s->last_tick=fmax(previous,now);
    if(s->slewing) {
        double f=fraction(now,s->slew_start,s->slew_end);
        double delta=wrap(s->slew_ra-s->slew_from_ra+12,24)-12;
        s->ra=wrap(s->slew_from_ra+f*delta,24);s->dec=s->slew_from_dec+f*(s->slew_dec-s->slew_from_dec);
        if(f>=1) s->slewing=0;
    } else if(!s->parked) {
        s->ra=wrap(s->ra+s->axis_rate[0]*elapsed/15,24);
        s->dec=fmax(-90,fmin(90,s->dec+s->axis_rate[1]*elapsed));
        /* Integrate only the portion before each pulse deadline, even when
         * polling resumes long after completion. RA is stored in hours. */
        for(int axis=0;axis<2;++axis) if(s->guide_until[axis]) {
            double seconds=fmax(0,fmin(now,s->guide_until[axis])-previous);
            double delta=s->guide_velocity[axis]*seconds;
            if(axis==0) s->ra=wrap(s->ra+delta/15,24);
            else s->dec=fmax(-90,fmin(90,s->dec+delta));
            if(now>=s->guide_until[axis]) s->guide_until[axis]=s->guide_velocity[axis]=0;
        }
    }
    if(s->focus_moving) {
        double f=fraction(now,s->focus_start,s->focus_end);
        s->focus_position=(int)lround(s->focus_from+f*(s->focus_target-s->focus_from));
        if(f>=1) s->focus_moving=0;
    }
    if(s->filter_end && now>=s->filter_end) {s->filter_position=s->filter_target;s->filter_end=0;}
    if(s->exposing && !s->external_capture && now-s->exposure_start>=s->exposure_duration) {
        s->exposing=0;s->ready=1;s->last_duration=s->exposure_duration;
        record_start(s,s->exposure_start);
    }
}
void dw_native_destroy(dw_native *s) {if(s) clear_image(s);}
void dw_native_init(dw_native *s,dw_backend backend,double now) {
    memset(s,0,sizeof(*s));s->backend=backend;s->last_tick=now;
    strcpy(s->device_identifier,backend==DW_BACKEND_SIMULATED?"simulator":"unconfigured");
    s->num_x=1920;s->num_y=1080;s->bin_x=s->bin_y=1;
    s->focus_position=s->focus_target=10000;
    s->guide_rate[0]=s->guide_rate[1]=180.0/86164.0905; /* Half sidereal, degrees/s. */
}
int dw_native_set_identifier(dw_native *s,const char *identifier) {
    if(!s || !identifier || !*identifier || strlen(identifier)>64 ||
       strspn(identifier,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=strlen(identifier)) {
        errno=EINVAL;return -1;
    }
    memmove(s->device_identifier,identifier,strlen(identifier)+1);return 0;
}
int dw_native_configure_raw_camera(dw_native *s,const dw_raw_camera_profile *p) {
    if(!s || !p || !p->width || !p->height || p->width>INT_MAX || p->height>INT_MAX ||
       (uint64_t)p->width*p->height>DW_IMAGE_FRAME_MAX_PIXELS ||
       p->gain_min<0 || p->gain_max<p->gain_min ||
       !isfinite(p->exposure_min) || !isfinite(p->exposure_max) ||
       !isfinite(p->exposure_resolution) || p->exposure_min<=0 ||
       p->exposure_max<p->exposure_min || p->exposure_resolution<=0 ||
       !isfinite(p->pixel_size_x) || !isfinite(p->pixel_size_y) ||
       p->pixel_size_x<0 || p->pixel_size_y<0 ||
       p->bayer_offset_x>1 || p->bayer_offset_y>1) {errno=EINVAL;return -1;}
    size_t name_length=strnlen(p->sensor_name,sizeof(p->sensor_name));
    if(name_length==sizeof(p->sensor_name)) {errno=EINVAL;return -1;}
    for(size_t i=0;i<name_length;++i) {
        unsigned char ch=(unsigned char)p->sensor_name[i];
        if(ch<32 || ch>126 || ch=='"' || ch=='\\') {errno=EINVAL;return -1;}
    }
    if(s->connected[DW_CAMERA] || s->exposing) {errno=EBUSY;return -1;}
    clear_image(s);next_exposure(s);s->ready=s->capture_failed=0;
    s->raw_profile=*p;s->raw_profile_active=1;s->external_capture=1;
    s->num_x=(int)p->width;s->num_y=(int)p->height;s->start_x=s->start_y=0;
    s->bin_x=s->bin_y=1;s->gain=p->gain_min;return 0;
}
static void clear_guides(dw_native *s) {
    s->guide_until[0]=s->guide_until[1]=s->guide_velocity[0]=s->guide_velocity[1]=0;
}
static void disconnect(dw_native *s,int d) {
    s->connected[d]=0;
    if(d==DW_CAMERA) {s->exposing=0;s->ready=0;s->capture_failed=0;next_exposure(s);clear_image(s);}
    if(d==DW_TELESCOPE) {s->slewing=0;s->axis_rate[0]=s->axis_rate[1]=0;s->tracking=0;clear_guides(s);}
    if(d==DW_FOCUSER) s->focus_moving=0;
    if(d==DW_FILTERWHEEL) s->filter_end=0;
}
static void begin_slew(dw_native *s,double ra,double dec,double now) {
    s->target_ra=ra;s->target_dec=dec;s->target_ra_set=s->target_dec_set=1;
    s->slew_from_ra=s->ra;s->slew_from_dec=s->dec;s->slew_ra=ra;s->slew_dec=dec;
    s->slew_start=now;s->slew_end=now+.3;s->slewing=1;s->axis_rate[0]=s->axis_rate[1]=0;
}
static const char *short_identifier(const dw_native *s) {
    size_t length=strlen(s->device_identifier);
    return s->device_identifier+(length>5?length-5:0);
}
static const char *device_label(unsigned device,unsigned number) {
    static const char *labels[]={"camera","mount","focuser","filterwheel"};
    return device==DW_CAMERA && number==1?"wide_camera":labels[device];
}
static int common(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    const char *m=q->member;
    if(!strcmp(m,"connected")) {
        if(!q->put) value(r,"%s",s->connected[q->device]?"true":"false");
        else {
            int enabled;if(boolean(q,"Connected",&enabled,r)) return 1;
            if(enabled && s->backend!=DW_BACKEND_SIMULATED) fail(r,DW_HARDWARE_UNAVAILABLE,"Native physical driver not implemented");
            else if(enabled) s->connected[q->device]=1;
            else disconnect(s,q->device);
        }
        return 1;
    }
    if(q->put) return 0;
    if(!strcmp(m,"name")) value(r,"\"Dwarf_mini_%s_%s\"",
        device_label((unsigned)q->device,s->camera_number),short_identifier(s));
    else if(!strcmp(m,"description")) value(r,"\"Independent native controller; simulated devices\"");
    else if(!strcmp(m,"driverinfo")) value(r,"\"Author: " DW_AUTHOR "; C native runtime, no bilbo workflow dependency; backend %s\"",s->backend==DW_BACKEND_SIMULATED?"simulated":"unavailable");
    else if(!strcmp(m,"driverversion")) value(r,"\"%s\"",DW_VERSION);
    else if(!strcmp(m,"interfaceversion")) value(r,"%d",q->device==DW_FILTERWHEEL?2:3);
    else if(!strcmp(m,"supportedactions")) value(r,"[]");
    else return 0;
    return 1;
}
static void camera(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r,double now) {
    const char *m=q->member;
    const dw_raw_camera_profile *p=s->raw_profile_active?&s->raw_profile:NULL;
    unsigned width=p?p->width:1920,height=p?p->height:1080;
    if(!q->put) {
        if(!strcmp(m,"cameraxsize")) value(r,"%u",width);
        else if(!strcmp(m,"cameraysize")) value(r,"%u",height);
        else if(!strcmp(m,"maxbinx") || !strcmp(m,"maxbiny")) value(r,"%d",s->external_capture?1:2);
        else if(!strcmp(m,"maxadu")) value(r,"%u",p?4095:65535);
        else if(!strcmp(m,"sensortype")) value(r,"%d",p?2:0); /* ASCOM RGGB or monochrome */
        else if(!strcmp(m,"sensorname")) value(r,"\"%s\"",p?(p->sensor_name[0]?p->sensor_name:"External RGGB12"):"Synthetic monochrome Mini geometry");
        else if(!strcmp(m,"pixelsizex") || !strcmp(m,"pixelsizey")) {
            double pitch=p?(!strcmp(m,"pixelsizex")?p->pixel_size_x:p->pixel_size_y):2.9;
            if(pitch>0) value(r,"%.12g",pitch);
            else fail(r,DW_NOT_IMPLEMENTED,"Pixel pitch is not calibrated");
        }
        else if(!strcmp(m,"electronsperadu") || !strcmp(m,"fullwellcapacity")) {
            if(p) fail(r,DW_NOT_IMPLEMENTED,"Sensor electron calibration unavailable");
            else value(r,"%d",!strcmp(m,"electronsperadu")?1:65535);
        }
        else if(!strcmp(m,"bayeroffsetx") || !strcmp(m,"bayeroffsety")) {
            if(p) value(r,"%u",!strcmp(m,"bayeroffsetx")?p->bayer_offset_x:p->bayer_offset_y);
            else fail(r,DW_NOT_IMPLEMENTED,"Monochrome images have no Bayer offsets");
        }
        else if(!strcmp(m,"gainmin")) value(r,"%d",p?p->gain_min:0);
        else if(!strcmp(m,"gainmax")) value(r,"%d",p?p->gain_max:600);
        else if(!strcmp(m,"exposuremin")) value(r,"%.12g",p?p->exposure_min:.001);
        else if(!strcmp(m,"exposureresolution")) value(r,"%.12g",p?p->exposure_resolution:.001);
        else if(!strcmp(m,"exposuremax")) value(r,"%.12g",p?p->exposure_max:3600);
        else if(!strcmp(m,"canstopexposure")) value(r,"%s",s->backend==DW_BACKEND_SIMULATED && !s->external_capture?"true":"false");
        else if(!strcmp(m,"canasymmetricbin")) value(r,"%s",s->backend==DW_BACKEND_SIMULATED && !s->external_capture?"true":"false");
        else if(!strcmp(m,"canabortexposure"))
            value(r,"%s",s->backend==DW_BACKEND_SIMULATED?"true":"false");
        else if(!strcmp(m,"canfastreadout") || !strcmp(m,"cangetcoolerpower") ||
                !strcmp(m,"cansetccdtemperature") || !strcmp(m,"hasshutter") || !strcmp(m,"canpulseguide")) value(r,"false");
        else if(!strcmp(m,"readoutmodes")) value(r,"[\"%s\"]",p?
            (p->bayer_offset_x && p->bayer_offset_y?"BGGR12 in LE16":"RGGB12 in LE16"):"Synthetic RAW16");
        else if(!strcmp(m,"readoutmode")) value(r,"0");
        else goto dynamic;
        return;
    }
dynamic:
    if(!s->connected[DW_CAMERA]) {fail(r,DW_NOT_CONNECTED,"Camera is not connected");return;}
    int *field=NULL,max=0;
    if(!strcmp(m,"binx")) {field=&s->bin_x;max=s->external_capture?1:2;}
    else if(!strcmp(m,"biny")) {field=&s->bin_y;max=s->external_capture?1:2;}
    /* ASCOM validates ROI geometry when starting an exposure, so clients can
     * update its fields in either order. Scalar sign/range checks remain here. */
    else if(!strcmp(m,"numx")) {field=&s->num_x;max=INT_MAX;}
    else if(!strcmp(m,"numy")) {field=&s->num_y;max=INT_MAX;}
    else if(!strcmp(m,"startx")) {field=&s->start_x;max=INT_MAX;}
    else if(!strcmp(m,"starty")) {field=&s->start_y;max=INT_MAX;}
    else if(!strcmp(m,"gain")) {field=&s->gain;max=p?p->gain_max:600;}
    if(field) {
        if(!q->put) value(r,"%d",*field);
        else if(s->exposing) fail(r,DW_INVALID_OPERATION,"Camera configuration is locked during this exposure");
        else {int v;int low=(field==&s->num_x || field==&s->num_y || field==&s->bin_x || field==&s->bin_y)?1:0;
            if(field==&s->gain && p) low=p->gain_min;
            if(!integer(q,m,low,max,&v,r)) *field=v;}
        return;
    }
    if(!q->put) {
        if(s->capture_failed && (!strcmp(m,"imageready") || !strcmp(m,"imagearray")))
            fail(r,DW_CAPTURE_FAILED,"Capture backend failed");
        else if(!strcmp(m,"imageready")) value(r,"%s",s->ready?"true":"false");
        else if(!strcmp(m,"camerastate")) value(r,"%d",s->capture_failed?5:s->exposing?2:0);
        else if(!strcmp(m,"percentcompleted")) value(r,"%d",s->exposing?(int)fmin(99,100*(now-s->exposure_start)/s->exposure_duration):s->ready?100:0);
        else if(!strcmp(m,"lastexposureduration")) {if(s->last_duration<=0) fail(r,DW_INVALID_OPERATION,"No completed exposure");else value(r,"%.12g",s->last_duration);}
        else if(!strcmp(m,"lastexposurestarttime")) {
            if(s->last_duration<=0) fail(r,DW_INVALID_OPERATION,"No completed exposure");
            else if(!s->last_start[0]) fail(r,DW_VALUE_NOT_SET,"UTC was unavailable at exposure start");
            else value(r,"\"%s\"",s->last_start);
        }
        else if(!strcmp(m,"imagearray")) {
            if(!s->ready) fail(r,DW_INVALID_OPERATION,"Image is not ready");
            else if(s->last_image.frame && !dw_image_frame_retain(s->last_image.frame)) fail(r,DW_INVALID_OPERATION,"Image reference capacity exceeded");
            else {r->image=1;r->snapshot=s->last_image;}
        }
        else fail(r,DW_NOT_IMPLEMENTED,"Camera member not implemented");
    } else if(!strcmp(m,"startexposure")) {
        double duration;int light;
        double minimum=p?p->exposure_min:.001;
        if(boolean(q,"Light",&light,r) || number(q,"Duration",light?minimum:0,p?p->exposure_max:3600,&duration,r)) return;
        /* Bias/dark requests may be zero or below the hardware minimum.
         * The sensor still integrates for its supported minimum duration. */
        if(duration<minimum)duration=minimum;
        if(s->exposing) {fail(r,DW_INVALID_OPERATION,"An exposure is already running");return;}
        if(((int64_t)s->start_x+s->num_x)*s->bin_x>width || ((int64_t)s->start_y+s->num_y)*s->bin_y>height) {
            fail(r,DW_INVALID_VALUE,"ROI exceeds the binned sensor dimensions");return;
        }
        clear_image(s);next_exposure(s);s->capture_failed=0;
        s->last_image=(dw_sim_image){.width=s->num_x,.height=s->num_y,.start_x=s->start_x,.start_y=s->start_y,
            .bin_x=s->bin_x,.bin_y=s->bin_y,.gain=s->gain,.light=light,.duration=duration};
        s->exposing=1;s->ready=0;s->light=light;s->exposure_start=now;s->exposure_duration=duration;
        s->exposure_start_utc=utc_now(s,now);
    } else if(!strcmp(m,"abortexposure")) {s->exposing=0;s->ready=0;s->capture_failed=0;next_exposure(s);clear_image(s);}
    else if(!strcmp(m,"stopexposure")) {
        if(s->external_capture) fail(r,DW_NOT_IMPLEMENTED,"Capture backend cannot stop with a partial image");
        else if(s->exposing) {s->exposing=0;s->ready=1;s->last_duration=fmax(.001,now-s->exposure_start);s->last_image.duration=s->last_duration;
            record_start(s,s->exposure_start);}
    } else if(!strcmp(m,"readoutmode")) {int v;(void)integer(q,"ReadoutMode",0,0,&v,r);}
    else fail(r,DW_NOT_IMPLEMENTED,"Camera member not implemented");
}
static void focuser(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r,double now) {
    const char *m=q->member;
    if(!q->put) {
        if(!strcmp(m,"absolute")) {value(r,"true");return;}
        if(!strcmp(m,"maxstep") || !strcmp(m,"maxincrement")) {value(r,"100000");return;}
        if(!strcmp(m,"tempcompavailable")) {value(r,"false");return;}
    }
    if(!s->connected[DW_FOCUSER]) {fail(r,DW_NOT_CONNECTED,"Focuser is not connected");return;}
    if(!q->put) {
        if(!strcmp(m,"position")) value(r,"%d",s->focus_position);
        else if(!strcmp(m,"ismoving")) value(r,"%s",s->focus_moving?"true":"false");
        else if(!strcmp(m,"tempcomp")) value(r,"false");
        else fail(r,DW_NOT_IMPLEMENTED,"Focuser member not implemented");
    } else if(!strcmp(m,"move")) {
        int position;if(integer(q,"Position",0,100000,&position,r)) return;
        s->focus_from=s->focus_position;s->focus_target=position;s->focus_start=now;
        s->focus_end=now+fmax(.01,fabs((double)position-s->focus_position)/100000.0);s->focus_moving=1;
    } else if(!strcmp(m,"halt")) s->focus_moving=0;
    else if(!strcmp(m,"tempcomp")) {int enabled;if(!boolean(q,"TempComp",&enabled,r) && enabled) fail(r,DW_NOT_IMPLEMENTED,"Temperature compensation is unavailable");}
    else fail(r,DW_NOT_IMPLEMENTED,"Focuser member not implemented");
}
static void filters(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r,double now) {
    const char *m=q->member;
    if(!q->put && !strcmp(m,"names")) {value(r,"[\"Astro\",\"Duo-Band\",\"Dark\"]");return;}
    if(!q->put && !strcmp(m,"focusoffsets")) {value(r,"[0,0,0]");return;}
    if(!s->connected[DW_FILTERWHEEL]) {fail(r,DW_NOT_CONNECTED,"Filter wheel is not connected");return;}
    if(!strcmp(m,"position")) {
        if(!q->put) value(r,"%d",s->filter_end?-1:s->filter_position);
        else {int v;if(!integer(q,"Position",0,2,&v,r)) {s->filter_target=v;s->filter_end=now+.2;}}
    } else fail(r,DW_NOT_IMPLEMENTED,"Filter wheel member not implemented");
}
static void telescope(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r,double now) {
    const char *m=q->member;
    if(!q->put) {
        if(!strcmp(m,"alignmentmode")) {value(r,"0");return;}
        if(!strcmp(m,"equatorialsystem")) {value(r,"1");return;}
        if(!strcmp(m,"trackingrates")) {value(r,"[0,1,2]");return;}
        if(!strcmp(m,"axisrates") || !strcmp(m,"canmoveaxis")) {
            int axis;if(integer(q,"Axis",0,2,&axis,r)) return;
            int can=axis<2 && s->backend==DW_BACKEND_SIMULATED;
            if(!strcmp(m,"canmoveaxis")) value(r,"%s",can?"true":"false");
            else value(r,"%s",can?"[{\"Minimum\":0,\"Maximum\":4}]":"[]");
            return;
        }
        if(!strcmp(m,"canslewasync") || !strcmp(m,"cansync") || !strcmp(m,"cansettracking") ||
           !strcmp(m,"canpulseguide") || !strcmp(m,"cansetguiderates") ||
           !strcmp(m,"canpark") || !strcmp(m,"canunpark")) {value(r,"%s",s->backend==DW_BACKEND_SIMULATED?"true":"false");return;}
        if(!strcmp(m,"canslew") || !strcmp(m,"canslewaltaz") || !strcmp(m,"canslewaltazasync") ||
           !strcmp(m,"cansyncaltaz") || !strcmp(m,"canfindhome") ||
           !strcmp(m,"cansetpark") || !strcmp(m,"cansetpierside") || !strcmp(m,"cansetdeclinationrate") ||
           !strcmp(m,"cansetrightascensionrate")) {value(r,"false");return;}
    }
    if(!s->connected[DW_TELESCOPE]) {fail(r,DW_NOT_CONNECTED,"Telescope is not connected");return;}
    if(q->put && !strcmp(m,"utcdate")) {
        double utc;
        if(dw_utc_parse(param(q,"UTCDate"),&utc))fail(r,DW_INVALID_VALUE,"UTCDate must be a valid UTC ISO8601 timestamp ending in Z");
        else {s->utc_reference=utc;s->utc_monotonic=now;s->utc_set=1;}
        return;
    }
    if(!q->put && (!strcmp(m,"utcdate") || !strcmp(m,"siderealtime") ||
                   !strcmp(m,"altitude") || !strcmp(m,"azimuth")) && !isfinite(utc_now(s,now))) {
        /* ASCOM Telescope.UTCDate requires InvalidOperation before the first
         * write. Clients including NINA use this signal to initialize UTC. */
        fail(r,!strcmp(m,"utcdate")?DW_INVALID_OPERATION:DW_VALUE_NOT_SET,
             "Mount UTC is unset. Set UTCDate or configure a time server");
        return;
    }
    if(!strcmp(m,"guideraterightascension") || !strcmp(m,"guideratedeclination")) {
        if(s->backend!=DW_BACKEND_SIMULATED) {fail(r,DW_NOT_IMPLEMENTED,"Physical guiding is unavailable");return;}
        int axis=!strcmp(m,"guideratedeclination");
        if(!q->put) value(r,"%.12g",s->guide_rate[axis]);
        else {double rate;if(!number(q,m,0,4,&rate,r)) {
            if(rate<=0) fail(r,DW_INVALID_VALUE,"Simulated guide rate must be positive and at most 4 degrees per second");
            else s->guide_rate[axis]=rate;
        }}
        return;
    }
    if(!q->put && s->backend!=DW_BACKEND_SIMULATED) {
        if((!strcmp(m,"sitelatitude") && !s->site_lat_set) ||
           (!strcmp(m,"sitelongitude") && !s->site_lon_set) ||
           (!strcmp(m,"siteelevation") && !s->site_elevation_set)) {
            fail(r,DW_INVALID_OPERATION,"Site property unset. Write this property before reading it");return;
        }
        if(!strcmp(m,"siderealtime") && !s->site_lon_set) {
            fail(r,DW_VALUE_NOT_SET,"Set SiteLongitude before reading local sidereal time");return;
        }
    }
    double *field=NULL,low=0,high=0;
    if(!strcmp(m,"sitelatitude")) {field=&s->site_lat;low=-90;high=90;}
    else if(!strcmp(m,"sitelongitude")) {field=&s->site_lon;low=-180;high=180;}
    else if(!strcmp(m,"siteelevation")) {field=&s->site_elevation;low=-300;high=10000;}
    else if(!strcmp(m,"targetrightascension")) {field=&s->target_ra;high=24;}
    else if(!strcmp(m,"targetdeclination")) {field=&s->target_dec;low=-90;high=90;}
    if(field) {
        int unset=(field==&s->target_ra && !s->target_ra_set)||(field==&s->target_dec && !s->target_dec_set);
        if(!q->put) {if(unset) fail(r,DW_VALUE_NOT_SET,"Target coordinate has not been set");else value(r,"%.12g",*field);}
        else {double v;if(!number(q,m,low,high,&v,r)) {
            if(field==&s->target_ra && v>=24) {fail(r,DW_INVALID_VALUE,"Right ascension must be below 24 hours");return;}
            *field=v;if(field==&s->target_ra) s->target_ra_set=1;if(field==&s->target_dec) s->target_dec_set=1;
            if(field==&s->site_lat)s->site_lat_set=1;
            if(field==&s->site_elevation)s->site_elevation_set=1;
            if(field==&s->site_lon)s->site_lon_set=1;
        }}
        return;
    }
    if(!q->put) {
        if(!strcmp(m,"rightascension")) value(r,"%.12g",s->ra);
        else if(!strcmp(m,"declination")) value(r,"%.12g",s->dec);
        else if(!strcmp(m,"atpark")) value(r,"%s",s->parked?"true":"false");
        else if(!strcmp(m,"athome")) value(r,"false");
        else if(!strcmp(m,"tracking")) value(r,"%s",s->tracking?"true":"false");
        else if(!strcmp(m,"trackingrate")) value(r,"%d",s->tracking_rate);
        else if(!strcmp(m,"slewing")) value(r,"%s",(s->slewing || s->axis_rate[0] || s->axis_rate[1])?"true":"false");
        else if(!strcmp(m,"declinationrate") || !strcmp(m,"rightascensionrate")) value(r,"0");
        else if(!strcmp(m,"siderealtime")) value(r,"%.12g",dw_local_sidereal_time(s->site_lon,utc_now(s,now)));
        else if(!strcmp(m,"ispulseguiding")) {
            if(s->backend!=DW_BACKEND_SIMULATED) fail(r,DW_NOT_IMPLEMENTED,"Physical guiding is unavailable");
            else value(r,"%s",(s->guide_until[0] || s->guide_until[1])?"true":"false");
        }
        else if(!strcmp(m,"utcdate")) {
            char iso[32];
            if(dw_utc_format(utc_now(s,now),iso))fail(r,DW_INVALID_OPERATION,"Mount UTC is outside the supported calendar");
            else value(r,"\"%s\"",iso);
        }
        else if(!strcmp(m,"altitude") || !strcmp(m,"azimuth")) {
            double alt,az;if(dw_equatorial_to_horizontal(s->ra*15,s->dec,s->site_lat,s->site_lon,utc_now(s,now),&alt,&az)) fail(r,DW_INVALID_OPERATION,"Horizontal coordinate is singular");
            else value(r,"%.12g",!strcmp(m,"altitude")?alt:az);
        } else fail(r,DW_NOT_IMPLEMENTED,"Telescope member not implemented");
        return;
    }
    if(!strcmp(m,"abortslew")) {
        if(s->parked) {fail(r,DW_PARKED,"Mount is parked");return;}
        s->slewing=0;s->axis_rate[0]=s->axis_rate[1]=0;clear_guides(s);return;
    }
    if(!strcmp(m,"park")) {s->parked=1;s->tracking=0;s->slewing=0;s->axis_rate[0]=s->axis_rate[1]=0;clear_guides(s);return;}
    if(!strcmp(m,"unpark")) {s->parked=0;return;}
    if(!strcmp(m,"trackingrate")) {int rate;if(!integer(q,"TrackingRate",0,2,&rate,r)) s->tracking_rate=rate;return;}
    if(!strcmp(m,"tracking")) {int enabled;if(boolean(q,"Tracking",&enabled,r)) return;
        if(enabled && s->parked) fail(r,DW_PARKED,"Mount is parked");
        else {s->tracking=enabled;if(!enabled) clear_guides(s);}return;}
    if(s->parked) {fail(r,DW_PARKED,"Mount is parked");return;}
    if(!strcmp(m,"pulseguide")) {
        int direction,duration;
        if(integer(q,"Direction",0,3,&direction,r) || integer(q,"Duration",0,INT_MAX,&duration,r)) return;
        if(s->backend!=DW_BACKEND_SIMULATED) {fail(r,DW_NOT_IMPLEMENTED,"Physical guiding is unavailable");return;}
        if(!s->tracking || s->slewing || s->axis_rate[0] || s->axis_rate[1]) {
            fail(r,DW_INVALID_OPERATION,"Pulse guiding requires tracking without a slew or manual axis motion");return;
        }
        /* ASCOM: 0 North(+Dec), 1 South(-Dec), 2 East(+RA), 3 West(-RA).
         * Replacement cancels the selected axis's remaining pulse only. */
        int axis=direction<2?1:0;
        s->guide_velocity[axis]=duration?s->guide_rate[axis]*(direction%2?-1:1):0;
        s->guide_until[axis]=duration?now+(double)duration/1000.0:0;
        return;
    }
    if((s->guide_until[0] || s->guide_until[1]) &&
       (!strcmp(m,"moveaxis") || !strcmp(m,"slewtocoordinatesasync") ||
        !strcmp(m,"slewtotargetasync") || !strcmp(m,"synctocoordinates") || !strcmp(m,"synctotarget"))) {
        fail(r,DW_INVALID_OPERATION,"Stop pulse guiding before changing mount motion or coordinates");return;
    }
    if(!strcmp(m,"moveaxis")) {
        int axis;double rate;if(integer(q,"Axis",0,2,&axis,r)||number(q,"Rate",-4,4,&rate,r)) return;
        if(axis==2) {fail(r,DW_NOT_IMPLEMENTED,"No tertiary axis");return;}
        s->slewing=0;s->axis_rate[axis]=rate;return;
    }
    if(!strcmp(m,"slewtocoordinatesasync") || !strcmp(m,"synctocoordinates")) {
        double ra,dec;if(number(q,"RightAscension",0,24,&ra,r)||number(q,"Declination",-90,90,&dec,r)) return;
        if(ra>=24) {fail(r,DW_INVALID_VALUE,"Right ascension must be below 24 hours");return;}
        if(!strcmp(m,"synctocoordinates")) {
            s->ra=ra;s->dec=dec;s->target_ra=ra;s->target_dec=dec;s->target_ra_set=s->target_dec_set=1;
            s->slewing=0;s->axis_rate[0]=s->axis_rate[1]=0;
        } else if(!s->tracking) fail(r,DW_INVALID_OPERATION,"ASCOM equatorial slews require Tracking=true");
        else begin_slew(s,ra,dec,now);
    } else if(!strcmp(m,"slewtotargetasync") || !strcmp(m,"synctotarget")) {
        if(!s->target_ra_set || !s->target_dec_set) fail(r,DW_VALUE_NOT_SET,"Set both target coordinates first");
        else if(!strcmp(m,"synctotarget")) {s->ra=s->target_ra;s->dec=s->target_dec;s->slewing=0;s->axis_rate[0]=s->axis_rate[1]=0;}
        else if(!s->tracking) fail(r,DW_INVALID_OPERATION,"ASCOM equatorial slews require Tracking=true");
        else begin_slew(s,s->target_ra,s->target_dec,now);
    } else fail(r,DW_NOT_IMPLEMENTED,"Telescope member not implemented");
}
void dw_alpaca_dispatch(dw_native *s,const dw_alpaca_request *q,dw_alpaca_reply *r,double now) {
    memset(r,0,sizeof(*r));++s->transaction;
    if(!s->transaction) s->transaction=1;
    r->transaction=s->transaction;
    const char *tx=param(q,"ClientTransactionID");
    if(tx) {
        double n;if(number(q,"ClientTransactionID",1,4294967295.0,&n,r)||floor(n)!=n || strspn(tx,"0123456789")!=strlen(tx)) {fail(r,DW_INVALID_VALUE,"Invalid ClientTransactionID");return;}
        r->client_transaction=(uint32_t)n;
    }
    const char *id=param(q,"ClientID");
    if(id) {double n;if(number(q,"ClientID",1,4294967295.0,&n,r)||floor(n)!=n || strspn(id,"0123456789")!=strlen(id)) {fail(r,DW_INVALID_VALUE,"Invalid ClientID");return;}}
    dw_native_update(s,now);
    if(q->device<0) {
        if(q->put) {fail(r,DW_NOT_IMPLEMENTED,"Management endpoint is read-only");return;}
        if(!strcmp(q->member,"apiversions")) value(r,"[1]");
        else if(!strcmp(q->member,"description")) value(r,"{\"ServerName\":\"Dwarf_mini_%s\",\"Manufacturer\":\"Independent open firmware project\",\"ManufacturerVersion\":\"%s\",\"Location\":\"Device runtime\"}",short_identifier(s),DW_VERSION);
        else if(!strcmp(q->member,"configureddevices")) {
            static const char *types[]={"Camera","Telescope","Focuser","FilterWheel"};
            static const char *keys[]={"camera","telescope","focuser","filterwheel"};
            size_t used=0;r->value[used++]='[';
            for(unsigned i=0;i<DW_DEVICE_COUNT;++i) {
                int n=snprintf(r->value+used,sizeof(r->value)-used,
                    "%s{\"DeviceName\":\"Dwarf_mini_%s_%s\",\"DeviceType\":\"%s\",\"DeviceNumber\":0,\"UniqueID\":\"dwarfmini-%s-%s-0\"}",
                    i?",":"",device_label(i,0),short_identifier(s),types[i],s->device_identifier,keys[i]);
                if(n<0 || (size_t)n>=sizeof(r->value)-used-1) {fail(r,DW_INVALID_OPERATION,"Device identity serialization failed");return;}
                used+=(size_t)n;
            }
            if(s->wide_camera_available) {
                int n=snprintf(r->value+used,sizeof(r->value)-used,
                    ",{\"DeviceName\":\"Dwarf_mini_wide_camera_%s\",\"DeviceType\":\"Camera\",\"DeviceNumber\":1,\"UniqueID\":\"dwarfmini-%s-camera-1\"}",
                    short_identifier(s),s->device_identifier);
                if(n<0 || (size_t)n>=sizeof(r->value)-used-1) {fail(r,DW_INVALID_OPERATION,"Device identity serialization failed");return;}
                used+=(size_t)n;
            }
            r->value[used++]=']';r->value[used]=0;r->has_value=1;
        }
        else fail(r,DW_NOT_IMPLEMENTED,"Management member not implemented");
        return;
    }
    if(q->device>=DW_DEVICE_COUNT) {fail(r,DW_INVALID_VALUE,"Invalid device");return;}
    if(common(s,q,r)) return;
    if(q->device==DW_CAMERA) camera(s,q,r,now);
    else if(q->device==DW_TELESCOPE) telescope(s,q,r,now);
    else if(q->device==DW_FOCUSER) focuser(s,q,r,now);
    else filters(s,q,r,now);
}
int dw_native_complete_image(dw_native *s,uint64_t generation,dw_image_frame *frame,double duration) {
    if(!s || !frame || !isfinite(duration) || duration<=0) {errno=EINVAL;return -1;}
    if(!s->external_capture || !s->exposing || !generation || generation!=s->exposure_generation ||
       !s->connected[DW_CAMERA]) {errno=ESTALE;return -1;}
    dw_sim_image *image=&s->last_image;
    if(s->raw_profile_active && (dw_image_frame_width(frame)!=s->raw_profile.width ||
       dw_image_frame_height(frame)!=s->raw_profile.height || dw_image_frame_bit_depth(frame)!=12)) {
        errno=ERANGE;return -1;
    }
    if(image->bin_x!=1 || image->bin_y!=1 || image->width<=0 || image->height<=0 ||
       image->start_x<0 || image->start_y<0 ||
       (int64_t)image->start_x+image->width>dw_image_frame_width(frame) ||
       (int64_t)image->start_y+image->height>dw_image_frame_height(frame)) {errno=ERANGE;return -1;}
    dw_image_frame *owned=dw_image_frame_retain(frame);if(!owned) return -1;
    clear_image(s);image->frame=owned;image->duration=duration;
    record_start(s,dw_image_frame_start(frame,duration));
    s->last_duration=duration;s->ready=1;s->exposing=0;s->capture_failed=0;return 0;
}
int dw_native_fail_image(dw_native *s,uint64_t generation) {
    if(!s) {errno=EINVAL;return -1;}
    if(!s->external_capture || !s->exposing || !generation || generation!=s->exposure_generation ||
       !s->connected[DW_CAMERA]) {errno=ESTALE;return -1;}
    clear_image(s);s->ready=0;s->exposing=0;s->capture_failed=1;return 0;
}
void dw_alpaca_reply_release(dw_alpaca_reply *r) {
    if(r) {dw_image_frame_release(r->snapshot.frame);r->snapshot.frame=NULL;r->image=0;}
}
unsigned dw_image_sample(const dw_sim_image *image,int x,int y) {
    if(!image || x<0 || y<0 || x>=image->width || y>=image->height) return 0;
    if(image->frame) {
        int64_t sx=((int64_t)x+image->start_x)*image->bin_x,sy=((int64_t)y+image->start_y)*image->bin_y;
        uint16_t pixel=0;
        if(sx<0 || sy<0 || sx>UINT_MAX || sy>UINT_MAX ||
           dw_image_frame_pixel(image->frame,(unsigned)sx,(unsigned)sy,&pixel)) return 0;
        return pixel;
    }
    int sx=(x+image->start_x)*image->bin_x,sy=(y+image->start_y)*image->bin_y;
    /* The simulator also reports HasShutter=false. The request's Light flag
     * must not manufacture an optically covered sensor or black pixels. */
    double signal=((sx*13+sy*7)%4096)*image->duration*(1+image->gain/100.0);
    return (unsigned)fmin(65535,100+signal);
}
unsigned dw_sim_pixel(const dw_sim_image *image,int x,int y) {return dw_image_sample(image,x,y);}
