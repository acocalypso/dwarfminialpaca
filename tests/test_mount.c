/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mini_motor.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

/* Virtual MCU with explicit service ticks and partial stop acknowledgements.
 * No UART is opened, and no background motor thread is created. */
typedef struct {
    dw_controller *c;
    int stop_fail,closes,runs,busy[4];
    motor_protocol_run_fields run;
    double clock;
    dw_mini_motor *model_motor;
} fixture;

static double seconds(void *v) {return ((fixture *)v)->clock;}
static void outside(fixture *f) {
    assert(!pthread_mutex_trylock(&f->c->mutex));
    pthread_mutex_unlock(&f->c->mutex);
}
static int open_uart(void *v) {outside(v);return 0;}
static int close_uart(void *v) {fixture *f=v;outside(f);f->closes++;return 0;}
static int query(void *v,unsigned motor,motor_protocol_event *e) {
    fixture *f=v;outside(f);
    *e=(motor_protocol_event){.tag='E',.length=4,.motor_id=(uint8_t)motor,
                              .has_motor=1,.flags=(uint8_t)f->busy[motor]};
    return 0;
}
static int run(void *v,const motor_protocol_run_fields *r) {
    fixture *f=v;outside(f);
    f->runs++;f->run=*r;f->busy[r->motor_id]=1;
    return 0;
}
static int stop(void *v,unsigned motor) {
    fixture *f=v;outside(f);
    if(f->stop_fail)return -1;
    if(f->busy[motor]) {
        motor_protocol_event e={.tag='D',.has_motor=1,.motor_id=(uint8_t)motor,.value=0};
        dw_mini_motor_feedback(f->model_motor,&e);
    }
    f->busy[motor]=0;return 0;
}
static dw_alpaca_reply call(dw_controller *c,int device,int put,const char *member,const char *name,const char *v) {
    dw_alpaca_request q={.device=device,.put=put};strcpy(q.member,member);
    if(name) {q.count=1;snprintf(q.params[0].name,sizeof(q.params[0].name),"%s",name);snprintf(q.params[0].value,sizeof(q.params[0].value),"%s",v);}
    dw_alpaca_reply r;dw_controller_alpaca(c,&q,&r);return r;
}
static dw_alpaca_reply move(dw_controller *c,int axis,const char *rate) {
    dw_alpaca_request q={.device=DW_TELESCOPE,.put=1,.count=2};strcpy(q.member,"moveaxis");
    strcpy(q.params[0].name,"Axis");snprintf(q.params[0].value,sizeof(q.params[0].value),"%d",axis);
    strcpy(q.params[1].name,"Rate");strcpy(q.params[1].value,rate);dw_alpaca_reply r;dw_controller_alpaca(c,&q,&r);return r;
}
static dw_alpaca_reply coordinates(dw_controller *c,const char *member,double a,double b) {
    dw_alpaca_request q={.device=DW_TELESCOPE,.put=1,.count=2};strcpy(q.member,member);
    int horizontal=strstr(member,"altaz")!=NULL;
    strcpy(q.params[0].name,horizontal?"Altitude":"RightAscension");snprintf(q.params[0].value,sizeof(q.params[0].value),"%.12g",a);
    strcpy(q.params[1].name,horizontal?"Azimuth":"Declination");snprintf(q.params[1].value,sizeof(q.params[1].value),"%.12g",b);
    dw_alpaca_reply r;dw_controller_alpaca(c,&q,&r);return r;
}

typedef struct {dw_controller *c;dw_alpaca_reply reply;} slew_call;
static void *slew_thread(void *v) {
    slew_call *s=v;
    s->reply=coordinates(s->c,"slewtoaltaz",45,180.01);
    return NULL;
}
enum { RECONNECT,STOP_GOTO,CLOCK_JUMP,SITE_JUMP,TIMEOUT,NORMAL_STOP,FAILED_STOP,ABORT,ZERO,FINISH,DISCONNECT,DEADLINE,EQ_NORTH,EQ_SOUTH,EQ_STALL,CASES };
static void check_motion(int scenario) {
    dw_controller c;
    assert(!dw_controller_init(&c,DW_BACKEND_UNAVAILABLE));
    fixture f={.c=&c};
    dw_mini_motor_ops ops={&f,open_uart,close_uart,query,run,stop,seconds,NULL};
    dw_mini_motor *m=dw_mini_motor_create_with_ops(&c,1,1,&ops);
    assert(m);
    f.model_motor=m;
    assert(!dw_mini_motor_set_directions(m,0,0));
    assert(!dw_mini_motor_set_unrestricted(m));
    if(scenario>=EQ_NORTH)assert(!dw_mini_motor_set_mode(m,scenario==EQ_SOUTH?-1:1));
    assert(!call(&c,DW_TELESCOPE,1,"connected","Connected","true").error);
    if(scenario==RECONNECT) {
        const char *fields[]={"sitelatitude","siteelevation","sitelongitude"};
        assert(!call(&c,DW_TELESCOPE,1,"utcdate","UTCDate","2026-10-27T17:47:00Z").error);
        for(unsigned i=0;i<3;i++) {
            assert(call(&c,DW_TELESCOPE,0,fields[i],NULL,NULL).error==DW_INVALID_OPERATION);
            assert(call(&c,DW_TELESCOPE,0,"siderealtime",NULL,NULL).error==DW_VALUE_NOT_SET);
            assert(!call(&c,DW_TELESCOPE,1,fields[i],fields[i],"0").error);
            dw_alpaca_reply zero=call(&c,DW_TELESCOPE,0,fields[i],NULL,NULL);
            assert(!zero.error && !strcmp(zero.value,"0"));
        }
        assert(!call(&c,DW_TELESCOPE,0,"siderealtime",NULL,NULL).error);
    }
    assert(!call(&c,DW_TELESCOPE,1,"sitelatitude","SiteLatitude","49").error);
    assert(!call(&c,DW_TELESCOPE,1,"sitelongitude","SiteLongitude","11").error);
    assert(!call(&c,DW_TELESCOPE,1,"utcdate","UTCDate","2026-10-27T17:47:00Z").error);
    if(scenario>=EQ_NORTH) {
        assert(!call(&c,DW_TELESCOPE,1,"tracking","Tracking","true").error);
        if(scenario==EQ_STALL) {
            /* Regular service but the MCU never finishes its first step. */
            for(int i=1;i<=50;i++) {
                f.clock=i;
                assert(!dw_mini_motor_service(m));
            }
            assert(f.runs==1 && !f.busy[1]);
        } else {
            f.clock=scenario==EQ_NORTH?120:4;
            assert(!dw_mini_motor_service(m));
            assert(!f.runs);
        }
        assert(!strcmp(call(&c,DW_TELESCOPE,0,"tracking",NULL,NULL).value,"false"));
        assert(!dw_mini_motor_destroy(m));
        assert(!dw_controller_destroy(&c));
        return;
    }
    assert(!coordinates(&c,"synctoaltaz",45,180).error);

    if(scenario>=ABORT && scenario<=DEADLINE) {
        slew_call s={.c=&c};
        pthread_t thread;
        assert(!pthread_create(&thread,NULL,slew_thread,&s));
        for(int i=0;;i++) {
            assert(i<500);
            if(!strcmp(call(&c,DW_TELESCOPE,0,"slewing",NULL,NULL).value,"true"))break;
            struct timespec delay={0,2000000};nanosleep(&delay,NULL);
        }
        int expected=DW_INVALID_OPERATION;
        if(scenario==ABORT) {
            assert(!call(&c,DW_TELESCOPE,1,"abortslew",NULL,NULL).error);
            assert(!coordinates(&c,"slewtoaltazasync",45,181).error);
        } else if(scenario==ZERO)assert(!move(&c,0,"0").error);
        else if(scenario==DISCONNECT) {
            assert(!call(&c,DW_TELESCOPE,1,"connected","Connected","false").error);
            expected=DW_NOT_CONNECTED;
        } else {
            if(scenario==FINISH) {
                motor_protocol_event done={.tag='D',.has_motor=1,.motor_id=1,.value=f.run.count};
                dw_mini_motor_feedback(m,&done);f.busy[1]=0;
                expected=0;
            } else {f.clock=10;expected=DW_HARDWARE_UNAVAILABLE;}
            assert(!dw_mini_motor_service(m));
        }
        assert(!pthread_join(thread,NULL));
        assert(s.reply.error==expected);
        if(scenario==ABORT)assert(f.busy[1]);
    } else if(scenario==FAILED_STOP) {
        assert(!call(&c,DW_TELESCOPE,1,"tracking","Tracking","true").error);
        assert(!move(&c,0,"0.1").error);
        f.clock=.1;
        assert(!dw_mini_motor_service(m));
        motor_protocol_event done={.tag='D',.has_motor=1,.motor_id=1,.value=f.run.count};
        dw_mini_motor_feedback(m,&done);f.busy[1]=0;
        assert(!dw_mini_motor_service(m));
        f.stop_fail=1;
        assert(move(&c,0,"0").error==DW_HARDWARE_UNAVAILABLE);
        int runs=f.runs;
        f.stop_fail=0;f.clock=.3;
        assert(!dw_mini_motor_service(m));
        assert(!strcmp(call(&c,DW_TELESCOPE,0,"tracking",NULL,NULL).value,"false"));
        assert(f.runs==runs && !f.busy[1] && !f.busy[2]);
        assert(move(&c,1,"0.1").error==DW_HARDWARE_UNAVAILABLE);
        assert(call(&c,DW_TELESCOPE,1,"tracking","Tracking","true").error==DW_HARDWARE_UNAVAILABLE);
        assert(!call(&c,DW_TELESCOPE,1,"abortslew",NULL,NULL).error);
        assert(!coordinates(&c,"synctoaltaz",45,180).error);
    } else if(scenario==RECONNECT) {
        assert(!call(&c,DW_FOCUSER,1,"connected","Connected","true").error);
        assert(!call(&c,DW_TELESCOPE,1,"connected","Connected","false").error);
        assert(!call(&c,DW_TELESCOPE,1,"connected","Connected","true").error);
        assert(!f.closes);
        assert(call(&c,DW_TELESCOPE,0,"rightascension",NULL,NULL).error==DW_VALUE_NOT_SET);
        assert(coordinates(&c,"slewtoaltazasync",45,181).error==DW_VALUE_NOT_SET);
        assert(!f.runs);
    } else if(scenario==STOP_GOTO) {
        assert(!coordinates(&c,"slewtoaltazasync",46,190).error);
        assert(f.busy[1] && f.busy[2]);
        assert(!move(&c,0,"0").error);
        assert(!dw_mini_motor_service(m));
        assert(f.runs==2 && !f.busy[1] && !f.busy[2]);
        assert(!strcmp(call(&c,DW_TELESCOPE,0,"slewing",NULL,NULL).value,"false"));
    } else {
        assert(!call(&c,DW_TELESCOPE,1,"tracking","Tracking","true").error);
        if(scenario==CLOCK_JUMP)
            assert(!call(&c,DW_TELESCOPE,1,"utcdate","UTCDate","2026-10-27T18:47:00Z").error);
        else if(scenario==SITE_JUMP)
            assert(!call(&c,DW_TELESCOPE,1,"sitelatitude","SiteLatitude","53").error);
        else {
            assert(!move(&c,0,"0.1").error);
            /* A small displacement must also stay stopped on timeout. */
            motor_protocol_event done={.tag='D',.has_motor=1,.motor_id=1,.value=f.run.count};
            dw_mini_motor_feedback(m,&done);
            f.busy[1]=0;
            if(scenario==NORMAL_STOP)assert(!move(&c,0,"0").error);
            f.clock=3.1;
        }
        int runs=f.runs;
        assert(!dw_mini_motor_service(m));
        assert(!dw_mini_motor_service(m));
        assert(!strcmp(call(&c,DW_TELESCOPE,0,"tracking",NULL,NULL).value,
                       scenario==NORMAL_STOP?"true":"false"));
        if(scenario!=NORMAL_STOP)assert(f.runs==runs && !f.busy[1] && !f.busy[2]);
        if(scenario==CLOCK_JUMP || scenario==SITE_JUMP)
            assert(call(&c,DW_TELESCOPE,0,"rightascension",NULL,NULL).error==DW_VALUE_NOT_SET);
    }
    assert(!dw_mini_motor_destroy(m));
    assert(!dw_controller_destroy(&c));
}
int main(void) {
    for(int scenario=0;scenario<CASES;scenario++)check_motion(scenario);
    return 0;
}
