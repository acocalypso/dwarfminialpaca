/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mini_motor.h"
#include "mount_model.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <stdatomic.h>

typedef struct {
    double ra,dec,stamp,until[2],velocity[2]; /* Sky axes: RA degrees/s, Dec degrees/s. */
} guide_motion;
struct dw_mini_motor {
    dw_controller *controller;
    motor_session session;
    dw_mini_motor_ops ops;
    int initialized,opened,connected[2],bound[2],owned[2],positive[2],fault[2];
    motor_protocol_run_fields segment[2];
    double requested[2],last_contact[2];
    double segment_sent[2];
    int seen_busy[2];
    int reported_busy[2];
    uint32_t client[2];
    pthread_t watcher;
    atomic_int stopping;
    int watching;
    dw_mount_model model;
    int pending[2],completed[2],kind[2],goto_active,goto_failed,tracking;
    uint32_t executed[2];
    double stop_until[2];
    double goto_deadline,goto_target[2],hold_ra,hold_dec;
    double polar_epoch,polar_origin,polar_last;
    int guiding;double guide_end,guide_deadline,guide_rate[2];
    guide_motion guide;
    int focus_motion,focus_owned,focus_fault,focus_limit,focus_position,focus_target,focus_direction;
    double focus_sent,focus_deadline,focus_poll;
};
enum { MANUAL, GOTO, TRACK, GUIDE };
static const double quantum=0.0000703125;
static const double maximum_rate=18.0;
/* A tracking correction may request at most one 100 ms interval at the
 * fine-step rate (~2 deg/s). A discontinuity requires a fresh sync. */
static const double max_tracking_step=0.2;
static double segment_quantum(const motor_protocol_run_fields *segment) {
    return ldexp(quantum,segment->control>>1);
}
/* Ordinary MCU frequency words stay below 30000 Hz. Stock control packs
 * direction in bit 0 and microstep code in bits 1..4; each code doubles
 * degrees/pulse. Keep code 0 for fine motion and select coarser steps only
 * when the requested angular rate cannot fit the ordinary frequency word. */
static motor_protocol_run_fields rate_plan(dw_mini_motor *m,unsigned axis,double rate) {
    unsigned code=0;double step=quantum;
    while(floor(fabs(rate)/step)>28444 && code<8) {++code;step*=2;}
    return (motor_protocol_run_fields){.motor_id=(uint8_t)(axis+1),
        .control=(uint8_t)((code<<1)|(m->positive[axis]^(rate<0))),
        .word_a=(uint16_t)fmax(2,fmin(28444,floor(fabs(rate)/step)))};
}
static void fail(dw_alpaca_reply *r,int code,const char *text) {
    r->error=code;r->has_value=r->image=0;snprintf(r->message,sizeof(r->message),"%s",text);
}
static void value(dw_alpaca_reply *r,const char *text) {r->has_value=1;snprintf(r->value,sizeof(r->value),"%s",text);}
static const char *param(const dw_alpaca_request *q,const char *name) {
    for(size_t i=0;i<q->count;i++)if(!strcasecmp(q->params[i].name,name))return q->params[i].value;
    return NULL;
}
static int number(const dw_alpaca_request *q,const char *name,double low,double high,double *v,dw_alpaca_reply *r) {
    const char *s=param(q,name);char *end=NULL;errno=0;double n=s?strtod(s,&end):NAN;
    if(!s || end==s || *end || errno || !isfinite(n) || n<low || n>high) {
        fail(r,DW_INVALID_VALUE,"Missing or out-of-range motor parameter");return -1;
    }
    *v=n;return 0;
}
static int linux_open(void *v) {return motor_session_open(v,"/dev/ttyS3",921600,14);}
static int linux_close(void *v) {return motor_session_close(v);}
static int linux_query(void *v,unsigned motor,motor_protocol_event *e) {return motor_session_query(v,'E',(uint8_t)motor,0,e,250);}
static int linux_focus_position(void *v,motor_protocol_event *e) {return motor_session_query(v,'P',3,8,e,250);}
static int linux_run(void *v,const motor_protocol_run_fields *f) {return motor_session_run(v,f,250);}
static int linux_stop(void *v,unsigned motor) {return motor_session_stop(v,(uint8_t)motor,0,0,250);}
static double now(void) {struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double moment(dw_mini_motor *m) {return m->ops.seconds?m->ops.seconds(m->ops.context):now();}
static void tracking_log(dw_mini_motor *m,const char *context) {
    fprintf(stderr,"Mini tracking=%d context=%s time=%.3f reference=%d faults=%d,%d goto=%d/%d guide=%d owned=%d,%d pending=%d,%d completed=%d,%d counts=%u/%u,%u/%u\n",
        m->tracking,context,moment(m),m->model.referenced,m->fault[0],m->fault[1],
        m->goto_active,m->goto_failed,m->guiding,m->owned[0],m->owned[1],
        m->pending[0],m->pending[1],m->completed[0],m->completed[1],
        (unsigned)m->executed[0],(unsigned)m->segment[0].count,
        (unsigned)m->executed[1],(unsigned)m->segment[1].count);
}
void dw_mini_motor_feedback(dw_mini_motor *m,const motor_protocol_event *e) {
    if(!m || !e)return;
    if(e->tag=='D' && e->has_motor && e->motor_id>=1 && e->motor_id<=2 && m->model.enabled) {
        unsigned a=e->motor_id-1;
        /* Stop acknowledgements can trail E=idle or repeat the last count.
         * Drain them during explicit stop, without treating an idle ack as a
         * new movement or adding the same completed steps twice. */
        if(now()<m->stop_until[a] && (!m->pending[a] ||
           (m->completed[a] && e->value==m->executed[a])))return;
        if(m->pending[a] && !m->completed[a] && e->value<=m->segment[a].count) {
            double sign=((m->segment[a].control&1)==m->positive[a])?1:-1;
            m->model.position[a]+=sign*e->value*segment_quantum(&m->segment[a]);
            m->executed[a]=e->value;
            m->completed[a]=1;
        } else if(m->pending[a] || e->value) {m->model.referenced=0;m->tracking=0;m->fault[a]=1;}
    }
    if(e->has_motor && e->motor_id>=1 && e->motor_id<=2 && m->owned[e->motor_id-1]) {
        unsigned a=e->motor_id-1;
        if(e->tag=='E' && m->reported_busy[a]!=((e->flags&3u)!=0)) {
            m->reported_busy[a]=(e->flags&3u)!=0;
            fprintf(stderr,"Mini motor %u MCU moving=%d\n",e->motor_id,m->reported_busy[a]);
        } else if(e->tag=='D')fprintf(stderr,"Mini motor %u MCU completed count=%u\n",e->motor_id,(unsigned)e->value);
    }
    if(e->tag==0x99) {
        fprintf(stderr,"Mini MCU error value=%u\n",(unsigned)e->value);
        m->fault[0]=m->fault[1]=1;m->focus_fault=1;
    }
    if(e->has_motor && e->motor_id==3 && m->focus_owned) {
        if(e->tag=='L')m->focus_limit=1;
        else if(e->tag=='J' && e->flags)m->focus_fault=1;
    }
    else if(e->has_motor && e->motor_id>=1 && e->motor_id<=2 &&
       (e->tag=='L' || (e->tag=='J' && e->flags))) {
        fprintf(stderr,"Mini motor %u fault tag=%c flags=%u value=%u\n",
            e->motor_id,e->tag,e->flags,(unsigned)e->value);
        m->fault[e->motor_id-1]=1;
    }
    if(m->fault[0] || m->fault[1]) {m->model.referenced=0;m->tracking=0;if(m->goto_active || m->guiding)m->goto_failed=1;}
}
static void feedback(void *v,const motor_protocol_event *e) {dw_mini_motor_feedback(v,e);}
static int moving(dw_mini_motor *m,unsigned motor,int *result) {
    motor_protocol_event e={0};
    int queried=m->ops.query(m->ops.context,motor,&e),saved=errno;
    if(queried && !saved)saved=EIO;
    if(queried || e.tag!='E' || e.motor_id!=motor || e.length!=4 || e.flags>3) {
        if(motor==3)m->focus_fault=1;
        else {m->fault[0]=m->fault[1]=1;m->model.referenced=0;m->tracking=0;}
        if(m->goto_active || m->guiding)m->goto_failed=1;
        fprintf(stderr,"Mini motor %u state query failed: %s (tag=%u length=%zu flags=%u)\n",
            motor,strerror(queried?saved:EPROTO),(unsigned)e.tag,(size_t)e.length,(unsigned)e.flags);
        errno=queried?saved:EPROTO;return -1;
    }
    /* Current receive parser treats either packed bit2/3 as moving. */
    *result=(e.flags & 3u)!=0;
    if(motor<=2 && *result && m->owned[motor-1])m->seen_busy[motor-1]=1;
    return 0;
}
static int focus_position(dw_mini_motor *m) {
    motor_protocol_event e={0};
    if(!m->ops.focus_position || m->ops.focus_position(m->ops.context,&e))return -1;
    if(e.tag!='P' || e.length!=8 || !e.has_motor || e.motor_id!=3 || e.flags>1 || e.value>702) {
        errno=e.flags==2?EAGAIN:EPROTO;return -1;
    }
    if(m->focus_owned && m->focus_direction!=(int)e.flags) {errno=EPROTO;return -1;}
    m->focus_position=(int)e.value;m->focus_direction=(int)e.flags;return 0;
}
static int stop_focus(dw_mini_motor *m) {
    if(!m->focus_owned)return 0;
    if(m->ops.stop(m->ops.context,3))return -1;
    double until=now()+1.0;
    do {
        int active;
        if(moving(m,3,&active))return -1;
        if(!active) {m->focus_owned=0;return 0;}
        struct timespec delay={0,10000000};nanosleep(&delay,NULL);
    }while(now()<until);
    errno=ETIMEDOUT;return -1;
}
static int service_focus(dw_mini_motor *m) {
    if(!m->focus_owned)return 0;
    if(m->focus_limit) {
        if(stop_focus(m) || focus_position(m) || m->focus_position!=m->focus_target)m->focus_fault=1;
        m->focus_limit=0;return m->focus_fault?-1:0;
    }
    double t=moment(m);
    if(m->focus_fault || !isfinite(t) || t>m->focus_deadline) {
        m->focus_fault=1;return stop_focus(m);
    }
    if(t-m->focus_poll<.1)return 0;
    m->focus_poll=t;
    int active;
    if(moving(m,3,&active) || focus_position(m)) {
        m->focus_fault=1;(void)stop_focus(m);return -1;
    }
    if(!active && m->focus_position==m->focus_target) {m->focus_owned=0;return 0;}
    if(!active && t-m->focus_sent>=1.0) {
        m->focus_fault=1;(void)stop_focus(m);errno=EIO;return -1;
    }
    return 0;
}
static void finish_slew(dw_mini_motor *m,int error,const char *message) {
    dw_alpaca_reply *reply=m->controller->pending_slew;
    if(reply && error)fail(reply,error,message);
    m->controller->pending_slew=NULL;
}
static int try_stop_axis(dw_mini_motor *m,unsigned axis) {
    m->requested[axis]=0;
    /* A failed write may already have changed hardware; retain ownership. */
    m->owned[axis]=1;
    m->stop_until[axis]=now()+.3;
    if(m->ops.stop(m->ops.context,axis+1))return -1;
    double deadline=now()+1.0;
    do {
        int active;if(moving(m,axis+1,&active)) {
            /* Stop is allowed on a desynchronized channel. A fresh explicit
             * close/open after both stop writes permits halt verification;
             * never retry a movement command or touch the focus route. */
            if(!m->initialized || !m->session.desynchronized)return -1;
            finish_slew(m,DW_HARDWARE_UNAVAILABLE,"Mount channel lost synchronization");
            m->model.referenced=0;m->tracking=0;m->goto_active=0;
            m->requested[0]=m->requested[1]=0;m->owned[0]=m->owned[1]=1;
            if(linux_stop(&m->session,1) || linux_stop(&m->session,2) ||
               linux_close(&m->session) || linux_open(&m->session) || moving(m,axis+1,&active))return -1;
        }
        if(!active) {
            m->stop_until[axis]=now()+.3;
            if(m->initialized && m->pending[axis] && !m->completed[axis]) {
                double until=now()+.1;
                while(!m->completed[axis] && now()<until) {
                    int received=motor_session_receive(&m->session,10);
                    if(received<0 && errno!=ETIMEDOUT)break;
                }
            }
            if(m->pending[axis] && !m->completed[axis]) {
                m->model.referenced=0;m->tracking=0;tracking_log(m,"stop missing completion");
            }
            m->pending[axis]=0;m->owned[axis]=0;m->fault[axis]=0;return 0;
        }
        struct timespec delay={0,10000000};nanosleep(&delay,NULL);
    } while(now()<deadline);
    errno=ETIMEDOUT;return -1;
}
static int stop_axis(dw_mini_motor *m,unsigned axis) {
    if(!try_stop_axis(m,axis))return 0;
    /* Keep ownership for watchdog retries. A retry cannot re-establish
     * pointing or authorize a return to the previous tracking target. */
    m->tracking=0;m->model.referenced=0;m->goto_failed=1;
    m->fault[axis]=1;
    m->requested[0]=m->requested[1]=0;
    return -1;
}
static int sky(dw_mini_motor *m,double *lat,double *lon,double *utc) {
    pthread_mutex_lock(&m->controller->mutex);
    dw_native *n=&m->controller->native;
    int ready=n->utc_set && n->site_lat_set && n->site_lon_set;
    *lat=n->site_lat;*lon=n->site_lon;*utc=n->utc_reference+fmax(0,now()-n->utc_monotonic);
    pthread_mutex_unlock(&m->controller->mutex);return ready?0:-1;
}
static int equatorial(dw_mini_motor *m,double *ra,double *dec) {
    double lat,lon,utc,alt,az;
    if(sky(m,&lat,&lon,&utc) || dw_mount_model_horizontal(&m->model,&alt,&az))return -1;
    if(!m->model.polar)return dw_horizontal_to_equatorial(alt,az,lat,lon,utc,ra,dec);
    *ra=fmod(dw_local_sidereal_time(lon,utc)-az/15+48,24);*dec=alt;return 0;
}
static int sky_axes(dw_mini_motor *m,double ra,double dec,double lat,double lon,double utc,double *a,double *z) {
    if(!m->model.polar)return dw_equatorial_to_horizontal(ra*15,dec,lat,lon,utc,a,z);
    *a=dec;*z=fmod((dw_local_sidereal_time(lon,utc)-ra)*15+720,360);
    return isfinite(*a) && isfinite(*z)?0:-1;
}
static void polar_anchor(dw_mini_motor *m) {
    m->polar_last=m->polar_epoch=moment(m);m->polar_origin=m->model.position[0];
}
static int run_segment(dw_mini_motor *m,unsigned a,double delta,double rate,int kind) {
    /* Small corrections retain the original fine resolution. Coarse GoTo
     * counts are followed by a fine residual before Slewing becomes false. */
    if(kind!=GOTO || fabs(delta)<.1)rate=fmin(rate,28444*quantum);
    motor_protocol_run_fields f=rate_plan(m,a,copysign(rate,delta));
    double count=round(fabs(delta)/segment_quantum(&f));
    if(count<1)return 0;
    if(!isfinite(count) || count>INT32_MAX)return -1;
    f.count=(uint32_t)count;
    m->segment[a]=f;m->kind[a]=kind;m->owned[a]=1;m->pending[a]=1;m->completed[a]=0;
    m->seen_busy[a]=0;m->segment_sent[a]=moment(m);
    if(m->ops.run(m->ops.context,&f)) {m->fault[a]=1;m->model.referenced=0;m->tracking=0;return -1;}
    return 0;
}
static int guide_advance(guide_motion *g,double at) {
    if(!isfinite(at) || at<g->stamp)return -1;
    for(unsigned a=0;a<2;++a) {
        double elapsed=fmax(0,fmin(at,g->until[a])-g->stamp);
        double offset=g->velocity[a]*elapsed;
        if(a)g->dec+=offset;
        else g->ra=fmod(g->ra+offset/15+24,24);
        if(at>=g->until[a])g->velocity[a]=0;
    }
    g->stamp=at;return fabs(g->dec)<=90?0:-1;
}
static int guide_project(dw_mini_motor *m,const guide_motion *g,double at,double target[2]) {
    guide_motion end=*g;double lat,lon,utc,alt,az;
    return guide_advance(&end,at) || sky(m,&lat,&lon,&utc) ||
        sky_axes(m,end.ra,end.dec,lat,lon,utc+at-moment(m),&alt,&az) ||
        dw_mount_model_target(&m->model,alt,az,target)?-1:0;
}
/* Split the combined sky trajectory at the first independent pulse deadline.
 * Reproject both mechanical axes in Alt/Az; neither sky direction is assumed
 * to correspond to an individual physical motor. */
static int guide_plan(dw_mini_motor *m,const guide_motion *g,double target[2],double *end) {
    double first=INFINITY,last=0,at=moment(m);
    for(unsigned a=0;a<2;++a)if(g->velocity[a] && g->until[a]>at) {
        first=fmin(first,g->until[a]);last=fmax(last,g->until[a]);
    }
    if(!isfinite(first))return 0;
    double final[2];
    if(guide_project(m,g,last,final) || guide_project(m,g,first,target))return -1;
    double seconds=first-at;
    for(unsigned a=0;a<2;++a) {
        double steps=round(fabs(target[a]-m->model.position[a])/quantum);
        if(!isfinite(steps) || steps>INT32_MAX || steps/seconds>28444)return -1;
    }
    *end=first;return 1;
}
static int guide_stage(dw_mini_motor *m) {
    if(guide_advance(&m->guide,moment(m)))return -1;
    double target[2],end;int plan=guide_plan(m,&m->guide,target,&end);
    if(plan<0)return -1;
    if(!plan) {
        m->hold_ra=m->guide.ra;m->hold_dec=m->guide.dec;m->guiding=0;return 0;
    }
    double seconds=end-moment(m);
    if(seconds<=0)return -1;
    m->guide_end=end;m->guide_deadline=end+3;
    for(unsigned a=0;a<2;++a) {
        double delta=target[a]-m->model.position[a],steps=round(fabs(delta)/quantum);
        if(run_segment(m,a,delta,steps*quantum/seconds,GUIDE))return -1;
        if(m->owned[a])m->guide_deadline=fmax(m->guide_deadline,
            moment(m)+(double)m->segment[a].count/m->segment[a].word_a+3);
    }
    return 0;
}
int dw_mini_motor_service(dw_mini_motor *m) {
    if(!m) {errno=EINVAL;return -1;}
    if(pthread_mutex_trylock(&m->controller->aux_mutex))return 0;
    int status=0,was_goto=m->goto_active,was_guiding=m->guiding,was_tracking=m->tracking;
    if(m->opened && m->initialized) {
        int received=motor_session_receive(&m->session,1);
        if(received<0 && errno!=ETIMEDOUT) {m->fault[0]=m->fault[1]=1;m->focus_fault=1;}
    }
    if(service_focus(m))status=-1;
    for(unsigned a=0;a<2;++a) {
        if(!m->owned[a])continue;
        int fault=m->fault[a],active=0;
        double age=moment(m)-m->last_contact[a];
        int expired=m->kind[a]==MANUAL && (!isfinite(age) || age<0 || age>=3.0);
        /* Never chase the pre-manual sky target after losing contact. */
        if(expired)m->tracking=0;
        if(fault || expired || (m->goto_failed && (m->kind[a]==GOTO || m->kind[a]==GUIDE)) || (m->kind[a]==MANUAL && !m->requested[a]) ||
           (m->kind[a]==GOTO && moment(m)>m->goto_deadline) ||
           (m->kind[a]==GUIDE && moment(m)>m->guide_deadline)) {
            if(m->kind[a]==GOTO || m->kind[a]==GUIDE) {m->goto_failed=1;m->tracking=0;}
            if(fault) {m->tracking=0;m->model.referenced=0;}
            if(stop_axis(m,a))status=-1;
            if(a==0 && m->kind[a]==MANUAL)polar_anchor(m);
            if(fault)m->fault[a]=1;
            continue;
        }
        if(moving(m,a+1,&active) || m->fault[a]) {
            if(m->kind[a]!=MANUAL)m->goto_failed=1;
            m->tracking=0;m->model.referenced=0;
            (void)stop_axis(m,a);m->fault[a]=1;status=-1;continue;
        }
        if(!active && m->model.enabled && m->completed[a] && m->executed[a]!=m->segment[a].count) {
            m->goto_failed=1;m->tracking=0;m->model.referenced=0;m->fault[a]=1;
            (void)stop_axis(m,a);m->fault[a]=1;status=-1;continue;
        }
        if(m->kind[a]!=MANUAL && !active && m->completed[a]) {
            m->owned[a]=0;m->pending[a]=0;continue;
        }
        if(m->kind[a]!=MANUAL && !active) {
            if(moment(m)-m->segment_sent[a]>=1.0) {
                m->goto_failed=1;m->tracking=0;m->model.referenced=0;
                (void)stop_axis(m,a);m->fault[a]=1;status=-1;
            }
            continue;
        }
        if(!active && !m->seen_busy[a]) {
            /* An immediate idle reply can precede command startup. Never
             * infer completion from that alone and flood duplicate runs. */
            if(moment(m)-m->segment_sent[a]>=1.0) {
                (void)stop_axis(m,a);m->fault[a]=1;m->goto_failed=1;m->tracking=0;status=-1;
            }
            continue;
        }
        if(!active) {
            if(m->kind[a]!=MANUAL)continue;
            if(m->model.enabled && !m->completed[a]) {m->model.referenced=0;m->tracking=0;}
            double next=m->model.position[a]+copysign(m->segment[a].count*segment_quantum(&m->segment[a]),m->requested[a]);
            if(m->model.enabled && fabs(next)>m->model.travel[a]) {
                (void)stop_axis(m,a);continue;
            }
            m->seen_busy[a]=0;m->segment_sent[a]=moment(m);
            m->pending[a]=1;m->completed[a]=0;
            if(m->ops.run(m->ops.context,&m->segment[a])) {
                m->fault[a]=1;m->requested[a]=0;(void)stop_axis(m,a);m->fault[a]=1;status=-1;
            }
        }
    }
    if(m->goto_active && !m->goto_failed) {
        for(unsigned a=0;a<2;++a)if(!m->owned[a]) {
            double residual=m->goto_target[a]-m->model.position[a];
            if(fabs(residual)>=quantum/2 && run_segment(m,a,residual,maximum_rate,GOTO)) {
                m->goto_failed=1;m->tracking=0;status=-1;
                (void)stop_axis(m,0);(void)stop_axis(m,1);break;
            }
        }
    }
    if(m->goto_active && !m->owned[0] && !m->owned[1])m->goto_active=0;
    if(was_goto && (m->goto_failed || !m->goto_active))
        finish_slew(m,m->goto_failed?DW_HARDWARE_UNAVAILABLE:0,"Slew failed or timed out");
    if(m->guiding && m->tracking && !m->goto_failed && !m->fault[0] && !m->fault[1] &&
       !m->owned[0] && !m->owned[1] && moment(m)>=m->guide_end && guide_stage(m)) {
        m->goto_failed=1;m->tracking=0;status=-1;
        (void)stop_axis(m,0);(void)stop_axis(m,1);
    }
    if((was_goto && !m->goto_active) || (was_guiding && !m->guiding))polar_anchor(m);
    if(m->model.polar && m->tracking && !m->guiding && !m->goto_active && !m->fault[0] && !m->fault[1] &&
       !(m->owned[0] && m->kind[0]==MANUAL)) {
        /* Polar tracking is mechanical: it needs no solved sky reference.
         * Keep an accumulated target so quantization never loses sidereal time. */
        double tick=moment(m),gap=tick-m->polar_last;
        double target=m->polar_origin+m->model.polar*(360.0/86164.0905)*(tick-m->polar_epoch);
        double delta=target-m->model.position[0];
        m->polar_last=tick;
        /* Three seconds is 60 missed monitor cycles. Bound accumulated
         * error separately in case service continues but motion stalls. */
        if(!isfinite(gap) || gap<0 || gap>=3 || !isfinite(delta) ||
           fabs(delta)>max_tracking_step || fabs(target)>m->model.travel[0]) {
            m->tracking=0;m->goto_failed=1;m->model.referenced=0;
            tracking_log(m,"unsafe EQ tracking correction");
            if(m->owned[0] && m->kind[0]==TRACK)(void)stop_axis(m,0);
        } else if(!m->owned[0]) {
            if(fabs(delta)>quantum && run_segment(m,0,delta,fabs(delta)/.1,TRACK))status=-1;
        }
    }
    if(!m->model.polar && m->tracking && !m->guiding && !m->goto_active && !m->fault[0] && !m->fault[1] &&
       !(m->owned[0] && m->kind[0]==MANUAL) && !(m->owned[1] && m->kind[1]==MANUAL)) {
        double lat,lon,utc,alt,az,t[2];
        if(sky(m,&lat,&lon,&utc) || sky_axes(m,m->hold_ra,m->hold_dec,lat,lon,utc,&alt,&az) ||
           dw_mount_model_target(&m->model,alt,az,t) ||
           fabs(t[0]-m->model.position[0])>max_tracking_step ||
           fabs(t[1]-m->model.position[1])>max_tracking_step) {
            /* Validate both axes before sending either command. UTC or site
             * updates can change the projected target between service ticks. */
            m->tracking=0;m->goto_failed=1;m->model.referenced=0;
            tracking_log(m,"unsafe AltAz tracking correction");
            for(unsigned a=0;a<2;++a)if(m->owned[a] && m->kind[a]==TRACK)(void)stop_axis(m,a);
        } else for(unsigned a=0;a<2;++a)if(!m->owned[a]) {
            double delta=t[a]-m->model.position[a];
            if(fabs(delta)>quantum && run_segment(m,a,delta,fabs(delta)/.1,TRACK))status=-1;
        }
    }
    if(was_tracking!=m->tracking)tracking_log(m,"service");
    pthread_mutex_unlock(&m->controller->aux_mutex);return status;
}
static void *watch(void *v) {
    dw_mini_motor *m=v;
    while(!atomic_load_explicit(&m->stopping,memory_order_acquire)) {
        (void)dw_mini_motor_service(m);
        struct timespec delay={0,50000000};nanosleep(&delay,NULL);
    }
    return NULL;
}
static int connect_device(void *v,int device) {
    dw_mini_motor *m=v;int index=device==DW_TELESCOPE?0:1;
    if(!m->opened) {if(m->ops.open(m->ops.context))return -1;m->opened=1;}
    unsigned first=index?3:1,last=index?3:2;
    for(unsigned motor=first;motor<=last;motor++) {
        int active;if(moving(m,motor,&active))return -1;
        if(index && m->focus_motion && active) {errno=EBUSY;return -1;}
    }
    if(index && m->focus_motion) {
        if(focus_position(m))return -1;
        m->focus_fault=0;
    }
    m->connected[index]=1;return 0;
}
static int disconnect_device(void *v,int device) {
    dw_mini_motor *m=v;int index=device==DW_TELESCOPE?0:1;
    if(index && m->opened && stop_focus(m))return -1;
    if(!index && m->opened) {
        finish_slew(m,DW_NOT_CONNECTED,"Mount disconnected during slew");
        m->tracking=0;m->goto_active=0;m->guiding=0;
        m->model.referenced=0; /* The focuser may keep the UART open. */
        tracking_log(m,"disconnect");
        int a=0,b=0;
        if(m->owned[0])a=stop_axis(m,0);
        if(m->owned[1])b=stop_axis(m,1);
        if(a || b)return -1;
    }
    m->connected[index]=0;
    if(m->opened && !m->connected[!index]) {
        if(m->ops.close(m->ops.context))return -1;
        m->opened=0;m->fault[0]=m->fault[1]=0;
        m->model.referenced=0;
    }
    return 0;
}
static int axis(const dw_alpaca_request *q,unsigned *a,dw_alpaca_reply *r) {
    double v;if(number(q,"Axis",0,2,&v,r))return -1;
    if(floor(v)!=v) {fail(r,DW_INVALID_VALUE,"Axis must be an integer");return -1;}
    *a=(unsigned)v;return 0;
}
static int point_request(dw_mini_motor *m,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    const char *s=q->member;
    if(!q->put && (!strcmp(s,"atpark") || !strcmp(s,"athome"))) {value(r,"false");return 1;}
    if(!q->put && !strcmp(s,"tracking")) {value(r,m->tracking?"true":"false");return 1;}
    if(!q->put && !strcmp(s,"trackingrate")) {value(r,"0");return 1;}
    if(q->put && !strcmp(s,"trackingrate")) {
        double rate;if(!number(q,"TrackingRate",0,0,&rate,r))return 1;
        return 1;
    }
    if(!m->model.enabled)return 0;
    if(!q->put && (!strcmp(s,"altitude") || !strcmp(s,"azimuth") ||
       !strcmp(s,"rightascension") || !strcmp(s,"declination"))) {
        double a,z;
        int eq=!strcmp(s,"rightascension") || !strcmp(s,"declination"),bad;
        if(!eq && m->model.polar) {
            double ra,dec,lat,lon,utc;
            bad=equatorial(m,&ra,&dec) || sky(m,&lat,&lon,&utc) ||
                dw_equatorial_to_horizontal(ra*15,dec,lat,lon,utc,&a,&z);
        } else bad=eq?equatorial(m,&a,&z):dw_mount_model_horizontal(&m->model,&a,&z);
        if(bad)
            fail(r,DW_VALUE_NOT_SET,"Sync a known pointing reference and set site/UTC before sky coordinates");
        else {char out[64];snprintf(out,sizeof(out),"%.12g",(!strcmp(s,"altitude") || !strcmp(s,"rightascension"))?a:z);value(r,out);}
        return 1;
    }
    if(q->put && !strcmp(s,"tracking")) {
        const char *v=param(q,"Tracking");
        if(!v || (strcasecmp(v,"true") && strcasecmp(v,"false"))) {fail(r,DW_INVALID_VALUE,"Tracking must be Boolean");return 1;}
        if(!strcasecmp(v,"false")) {
            m->tracking=0;m->guiding=0;
            for(unsigned a=0;a<2;++a)if(m->owned[a] && (m->kind[a]==TRACK || m->kind[a]==GUIDE) && stop_axis(m,a))
                {m->goto_failed=1;fail(r,DW_HARDWARE_UNAVAILABLE,"Tracking halt failed");}
        } else if(m->fault[0] || m->fault[1])fail(r,DW_HARDWARE_UNAVAILABLE,"Verify mount halt with AbortSlew before tracking");
        else if(m->tracking) { /* Already enabled; the tracking worker may own an axis. */ }
        else if(m->owned[0] || m->owned[1])fail(r,DW_INVALID_OPERATION,"Stop movement before enabling tracking");
        else if(!m->model.polar && equatorial(m,&m->hold_ra,&m->hold_dec))fail(r,DW_VALUE_NOT_SET,"Tracking needs a synced reference and site/UTC");
        else {m->tracking=1;m->goto_failed=0;polar_anchor(m);}
        return 1;
    }
    int sync=!strcmp(s,"synctoaltaz") || !strcmp(s,"synctocoordinates") || !strcmp(s,"synctotarget");
    int synchronous=!strcmp(s,"slewtoaltaz") || !strcmp(s,"slewtocoordinates") || !strcmp(s,"slewtotarget");
    int slew=synchronous || !strcmp(s,"slewtoaltazasync") || !strcmp(s,"slewtocoordinatesasync") || !strcmp(s,"slewtotargetasync");
    if(!q->put || (!sync && !slew))return 0;
    if(m->guiding) {fail(r,DW_INVALID_OPERATION,"Abort pulse guiding before coordinate requests");return 1;}
    /* A coordinate request supersedes short tracking corrections. It must not
     * be rejected merely because the sidereal worker currently owns an axis. */
    for(unsigned a=0;a<2;++a)if(m->owned[a] && m->kind[a]==TRACK && stop_axis(m,a)) {
        fail(r,DW_HARDWARE_UNAVAILABLE,"Tracking halt failed before coordinate request");return 1;
    }
    if(m->owned[0] || m->owned[1]) {fail(r,DW_INVALID_OPERATION,"Mount is already moving");return 1;}
    if(m->positive[0]<0 || m->positive[1]<0 || m->fault[0] || m->fault[1]) {
        fail(r,DW_HARDWARE_UNAVAILABLE,"Direction calibration and verified halt are required");return 1;
    }
    int horizontal=strstr(s,"altaz")!=NULL,target=strstr(s,"target")!=NULL;
    double alt,az,ra=0,dec=0,lat=0,lon=0,utc=0;
    if(horizontal) {
        if(m->tracking) {fail(r,DW_INVALID_OPERATION,"Horizontal slew/sync requires Tracking=false");return 1;}
        if(number(q,"Altitude",-90,90,&alt,r) || number(q,"Azimuth",0,360,&az,r))return 1;
        if(az>=360) {fail(r,DW_INVALID_VALUE,"Azimuth must be below 360 degrees");return 1;}
        if(m->model.polar) {
            double a=alt,z=az;
            if(sky(m,&lat,&lon,&utc) || dw_horizontal_to_equatorial(a,z,lat,lon,utc,&ra,&dec) ||
               sky_axes(m,ra,dec,lat,lon,utc,&alt,&az)) {
                fail(r,DW_VALUE_NOT_SET,"Set site/UTC before horizontal coordinates in EQ mode");return 1;
            }
        }
    } else {
        if(target) {
            pthread_mutex_lock(&m->controller->mutex);dw_native *n=&m->controller->native;
            int ready=n->target_ra_set && n->target_dec_set;ra=n->target_ra;dec=n->target_dec;
            pthread_mutex_unlock(&m->controller->mutex);
            if(!ready) {fail(r,DW_VALUE_NOT_SET,"Target coordinates are not set");return 1;}
        } else if(number(q,"RightAscension",0,24,&ra,r) || number(q,"Declination",-90,90,&dec,r))return 1;
        if(ra>=24) {fail(r,DW_INVALID_VALUE,"Right ascension must be below 24 hours");return 1;}
        if(sky(m,&lat,&lon,&utc)) {fail(r,DW_VALUE_NOT_SET,"Set UTCDate, SiteLatitude and SiteLongitude first");return 1;}
        if(sky_axes(m,ra,dec,lat,lon,utc,&alt,&az)) {
            fail(r,DW_INVALID_VALUE,"Target is at a coordinate singularity");return 1;
        }
        if(slew && !m->model.referenced) {
            fail(r,DW_VALUE_NOT_SET,"Sync a known pointing position (for example a plate-solved NINA image), then enable Tracking before slewing");return 1;
        }
        if(slew && !m->tracking) {fail(r,DW_INVALID_OPERATION,"Enable Tracking in NINA or your client before an equatorial slew");return 1;}
    }
    if(sync) {
        if(dw_mount_model_sync(&m->model,alt,az))fail(r,DW_INVALID_VALUE,"Invalid pointing reference");
        else if(m->tracking) {m->hold_ra=ra;m->hold_dec=dec;}
        if(!r->error) {
            pthread_mutex_lock(&m->controller->mutex);
            m->controller->native.target_ra=ra;m->controller->native.target_dec=dec;
            m->controller->native.target_ra_set=m->controller->native.target_dec_set=!horizontal;
            pthread_mutex_unlock(&m->controller->mutex);
        }
        return 1;
    }
    double t[2];
    if(dw_mount_model_target(&m->model,alt,az,t)) {
        fail(r,m->model.referenced?DW_INVALID_OPERATION:DW_VALUE_NOT_SET,
             m->model.referenced?"Target exceeds configured session travel envelope":"Sync a known pointing reference before slewing");return 1;
    }
    m->goto_failed=0;m->goto_active=1;m->goto_deadline=moment(m)+3+
        2*fmax(fabs(t[0]-m->model.position[0]),fabs(t[1]-m->model.position[1]))/maximum_rate;
    memcpy(m->goto_target,t,sizeof t);
    m->hold_ra=ra;m->hold_dec=dec;
    if(!horizontal) {
        pthread_mutex_lock(&m->controller->mutex);
        m->controller->native.target_ra=ra;m->controller->native.target_dec=dec;
        m->controller->native.target_ra_set=m->controller->native.target_dec_set=1;
        pthread_mutex_unlock(&m->controller->mutex);
    }
    for(unsigned a=0;a<2;++a)if(run_segment(m,a,t[a]-m->model.position[a],maximum_rate,GOTO)) {
        m->goto_failed=1;m->tracking=0;
        (void)stop_axis(m,0);(void)stop_axis(m,1);
        fail(r,DW_HARDWARE_UNAVAILABLE,"Slew command failed; reference invalidated");break;
    }
    if(!m->owned[0] && !m->owned[1])m->goto_active=0;
    else if(synchronous && !r->error)m->controller->pending_slew=r;
    return 1;
}
/* Independent RA/Dec pulse deadlines share a projected finite trajectory.
 * Completion requires MCU counts and idle feedback for every stage. */
static int guide_request(dw_mini_motor *m,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    const char *s=q->member;
    int rate=!strcmp(s,"guideraterightascension") || !strcmp(s,"guideratedeclination");
    int pulse=q->put && !strcmp(s,"pulseguide");
    int state=!q->put && !strcmp(s,"ispulseguiding");
    if(!rate && !pulse && !state)return 0;
    if(!m->model.enabled || m->positive[0]<0 || m->positive[1]<0) {
        fail(r,DW_NOT_IMPLEMENTED,"Guiding requires configured physical direction and pointing model");return 1;
    }
    if(state) {
        if(m->goto_failed || m->fault[0] || m->fault[1])fail(r,DW_HARDWARE_UNAVAILABLE,"Guide/mount feedback failed; verify halt and reference");
        else value(r,m->guiding?"true":"false");
        return 1;
    }
    if(rate) {
        unsigned a=!strcmp(s,"guideratedeclination");
        if(q->put) {
            double v;if(number(q,"GuideRate",0,2,&v,r))return 1;
            if(v<=0)fail(r,DW_INVALID_VALUE,"GuideRate must be positive, at most 2 degrees per second");
            else if(m->guiding)fail(r,DW_INVALID_OPERATION,"Guide rate cannot change during a pulse");
            else m->guide_rate[a]=v;
        } else {char out[64];snprintf(out,sizeof(out),"%.12g",m->guide_rate[a]);value(r,out);}
        return 1;
    }
    double direction,duration;
    if(number(q,"Direction",0,3,&direction,r) || number(q,"Duration",0,60000,&duration,r))return 1;
    if(floor(direction)!=direction || floor(duration)!=duration) {
        fail(r,DW_INVALID_VALUE,"Guide direction and duration must be integers; duration is 0..60000ms");return 1;
    }
    if(!duration)return 1;
    if(!m->tracking || m->goto_active || m->requested[0] || m->requested[1]) {
        fail(r,DW_INVALID_OPERATION,"Pulse guiding requires tracking without slew or manual movement");return 1;
    }
    if(m->goto_failed || m->fault[0] || m->fault[1] || !m->model.referenced) {
        fail(r,DW_HARDWARE_UNAVAILABLE,"Guiding requires a valid reference and verified feedback");return 1;
    }
    unsigned axis=direction<2?1:0;
    double at=moment(m),seconds=duration/1000;
    if(m->guiding && m->guide.velocity[axis] && m->guide.until[axis]>at) {
        fail(r,DW_INVALID_OPERATION,"A guide pulse is already active on this sky axis");return 1;
    }
    guide_motion next=m->guide;
    if(!m->guiding) {
        memset(&next,0,sizeof next);next.stamp=at;
        if(equatorial(m,&next.ra,&next.dec)) {
            fail(r,DW_VALUE_NOT_SET,"Sync a pointing reference and set site/UTC before guiding");return 1;
        }
    } else if(guide_advance(&next,at)) {
        fail(r,DW_HARDWARE_UNAVAILABLE,"Guide clock or pointing reference is invalid");return 1;
    }
    next.velocity[axis]=m->guide_rate[axis]*(((unsigned)direction%2)?-1:1);
    next.until[axis]=at+seconds;
    double target[2],end;
    if(guide_plan(m,&next,target,&end)!=1) {
        fail(r,DW_INVALID_OPERATION,"Guide trajectory exceeds the sky model, travel or MCU frequency range");return 1;
    }
    for(unsigned a=0;a<2;++a) {
        int active;
        if(moving(m,a+1,&active)) {fail(r,DW_HARDWARE_UNAVAILABLE,"Cannot verify guide axis state");return 1;}
        if(active && (!m->owned[a] || (m->kind[a]!=TRACK && m->kind[a]!=GUIDE))) {
            fail(r,DW_INVALID_OPERATION,"Axis motion is owned by another operation");return 1;
        }
    }
    /* A new orthogonal pulse changes the projected trajectory. Join the finite
     * stage with measured partial counts before issuing its replacement. The
     * existing sky pulse keeps its original deadline and integrated offset. */
    for(unsigned a=0;a<2;++a)if(m->owned[a] && stop_axis(m,a)) {
        m->goto_failed=1;m->tracking=0;
        fail(r,DW_HARDWARE_UNAVAILABLE,"Motor halt failed before guide pulse");return 1;
    }
    if(!m->model.referenced || !m->tracking) {
        m->goto_failed=1;m->tracking=0;fail(r,DW_HARDWARE_UNAVAILABLE,"Guide handoff lost tracking or the pointing reference");return 1;
    }
    at=moment(m);
    if(m->guiding) {
        next=m->guide;
        if(guide_advance(&next,at)) {
            m->goto_failed=1;m->tracking=0;
            fail(r,DW_HARDWARE_UNAVAILABLE,"Guide clock or pointing reference is invalid");return 1;
        }
    } else {
        memset(&next,0,sizeof next);next.stamp=at;
        if(equatorial(m,&next.ra,&next.dec)) {
            m->goto_failed=1;m->tracking=0;fail(r,DW_VALUE_NOT_SET,"Guide handoff lost the sky reference");return 1;
        }
    }
    next.velocity[axis]=m->guide_rate[axis]*(((unsigned)direction%2)?-1:1);
    next.until[axis]=at+seconds;m->guide=next;m->guiding=1;m->goto_failed=0;
    if(guide_stage(m)) {
        m->goto_failed=1;m->tracking=0;
        (void)stop_axis(m,0);(void)stop_axis(m,1);
        fail(r,DW_HARDWARE_UNAVAILABLE,"Guide stage failed; verify halt and pointing reference");return 1;
    }
    fprintf(stderr,"Mini guide sky_axis=%u duration_ms=%.0f until=%.6f other_until=%.6f stage_end=%.6f\n",
        axis,duration,m->guide.until[axis],m->guide.until[!axis],m->guide_end);
    return 1;
}

static void abort_motion(dw_mini_motor *m,dw_alpaca_reply *r) {
    m->goto_active=0;m->guiding=0;
    int a=stop_axis(m,0),b=stop_axis(m,1);
    finish_slew(m,(a || b)?DW_HARDWARE_UNAVAILABLE:DW_INVALID_OPERATION,
                (a || b)?"Mount halt could not be verified":"Slew aborted before reaching target");
    if(a || b) {m->goto_failed=1;m->tracking=0;fail(r,DW_HARDWARE_UNAVAILABLE,"Mount halt could not be verified");}
    else {
        m->goto_failed=0;polar_anchor(m);
        if(m->tracking && !m->model.polar && equatorial(m,&m->hold_ra,&m->hold_dec))m->tracking=0;
    }
}
static void request_device_inner(void *v,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    dw_mini_motor *m=v;const char *member=q->member;int focus=q->device==DW_FOCUSER;
    const char *client_text=param(q,"ClientID");
    uint32_t client=client_text?(uint32_t)strtoul(client_text,NULL,10):0;
    if(!focus)for(unsigned a=0;a<2;++a)if(m->owned[a] && m->client[a]==client)m->last_contact[a]=moment(m);
    if(!q->put) {
        if(!strcmp(member,"description")) {value(r,focus?(m->focus_motion?"\"Mini physical absolute focuser; MCU position feedback; no automatic homing\"":"\"Mini physical focuser; movement disabled; read-only\""):"\"Mini physical AltAz axes; explicit reference; finite slew, tracking and guiding\"");return;}
        if(!strcmp(member,"driverinfo")) {value(r,"\"Author: " DW_AUTHOR "; Original native MCU provider; shared serialized UART\"");return;}
        if(focus && !strcmp(member,"absolute")) {value(r,m->focus_motion?"true":"false");return;}
        if(focus && (!strcmp(member,"maxstep") || !strcmp(member,"maxincrement"))) {value(r,m->focus_motion?"702":"0");return;}
        if(focus && !strcmp(member,"tempcompavailable")) {value(r,"false");return;}
        if(!focus && (!strcmp(member,"canmoveaxis") || !strcmp(member,"axisrates"))) {
            unsigned a;if(axis(q,&a,r))return;
            int enabled=a<2 && m->positive[0]>=0 && m->positive[1]>=0;
            if(!strcmp(member,"canmoveaxis"))value(r,enabled?"true":"false");
            else value(r,enabled?"[{\"Minimum\":0.000140625,\"Maximum\":18}]":"[]");
            return;
        }
        if(!focus && (!strcmp(member,"canslew") || !strcmp(member,"canslewasync") || !strcmp(member,"canslewaltaz") ||
           !strcmp(member,"canslewaltazasync") || !strcmp(member,"cansync") || !strcmp(member,"cansyncaltaz") || !strcmp(member,"cansettracking") ||
           !strcmp(member,"canpulseguide") || !strcmp(member,"cansetguiderates"))) {
            value(r,m->model.enabled && m->positive[0]>=0 && m->positive[1]>=0?"true":"false");return;
        }
        if(!focus && !strncmp(member,"can",3)) {value(r,"false");return;}
        if(!focus && !strcmp(member,"alignmentmode")) {value(r,m->model.polar?"1":"0");return;}
        if(!focus && !strcmp(member,"equatorialsystem")) {value(r,"1");return;}
        if(!focus && !strcmp(member,"trackingrates")) {value(r,m->model.enabled?"[0]":"[]");return;}
    }
    if(!m->connected[focus]) {fail(r,DW_NOT_CONNECTED,"Motor device is not connected");return;}
    /* Tracking offsets are read-required even when their setters are absent.
     * They are not the physical axis velocities used by MoveAxis. */
    if(!focus && !q->put && (!strcmp(member,"rightascensionrate") || !strcmp(member,"declinationrate"))) {
        value(r,"0");return;
    }
    if(!focus && guide_request(m,q,r))return;
    if(!focus && point_request(m,q,r))return;
    if(focus && m->focus_motion && !q->put && !strcmp(member,"ismoving")) {
        int active;
        if(service_focus(m) || m->focus_fault || moving(m,3,&active))fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser movement failed; verify halt and reconnect");
        else value(r,(m->focus_owned || active)?"true":"false");
        return;
    }
    if(!q->put && ((!focus && !strcmp(member,"slewing")) || (focus && !strcmp(member,"ismoving")))) {
        int a,b=0;
        if(moving(m,focus?3:1,&a) || (!focus && moving(m,2,&b)))fail(r,DW_HARDWARE_UNAVAILABLE,"MCU motion query failed");
        else if(!focus && m->goto_failed)fail(r,DW_HARDWARE_UNAVAILABLE,"Slew/tracking failed; verify halt and pointing reference");
        else {
            int active=focus?a:((a && (!m->owned[0] || (m->kind[0]!=TRACK && m->kind[0]!=GUIDE))) ||
                (b && (!m->owned[1] || (m->kind[1]!=TRACK && m->kind[1]!=GUIDE))) || m->goto_active || m->requested[0]!=0 || m->requested[1]!=0);
            value(r,active?"true":"false");
        }
        return;
    }
    if(focus) {
        if(m->focus_motion) {
            if(!q->put && !strcmp(member,"position")) {
                if(focus_position(m))fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser position invalid or reset required");
                else {r->has_value=1;snprintf(r->value,sizeof r->value,"%d",m->focus_position);}
            } else if(q->put && !strcmp(member,"move")) {
                double target;
                if(number(q,"Position",0,702,&target,r))return;
                if(floor(target)!=target) {fail(r,DW_INVALID_VALUE,"Focuser position must be an integer");return;}
                if(m->focus_owned) {fail(r,DW_INVALID_OPERATION,"Focuser is already moving");return;}
                int active;
                if(m->focus_fault || moving(m,3,&active) || focus_position(m)) {fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser state invalid; reconnect after checking halt");return;}
                if(active) {fail(r,DW_INVALID_OPERATION,"Focuser has externally owned motion");return;}
                m->focus_target=(int)target;
                int delta=m->focus_target-m->focus_position;
                if(!delta)return;
                motor_protocol_run_fields f={.motor_id=3,.control=(uint8_t)(16+(delta>0?m->focus_direction:1-m->focus_direction)),.word_a=305,.count=(uint32_t)abs(delta)};
                m->focus_owned=1;m->focus_limit=0;m->focus_sent=m->focus_poll=moment(m);m->focus_deadline=m->focus_sent+15;
                if(m->ops.run(m->ops.context,&f)) {m->focus_fault=1;(void)stop_focus(m);fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser command failed; halt verification required");}
            } else if(q->put && !strcmp(member,"halt")) {
                int active=0;
                if(m->focus_owned) {
                    if(stop_focus(m))fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser halt could not be verified");
                } else if(moving(m,3,&active))fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser state query failed");
                else if(active)fail(r,DW_INVALID_OPERATION,"Focuser motion belongs to another owner");
            } else if(!q->put && !strcmp(member,"tempcomp"))value(r,"false");
            else if(q->put && !strcmp(member,"tempcomp") && param(q,"TempComp") && !strcasecmp(param(q,"TempComp"),"false"))return;
            else fail(r,DW_NOT_IMPLEMENTED,"Focuser member is unavailable");
            return;
        }
        if(q->put && !strcmp(member,"move"))fail(r,DW_INVALID_OPERATION,"Focuser motion disabled because of mechanical damage");
        else if(q->put && !strcmp(member,"halt")) {int active;if(moving(m,3,&active))fail(r,DW_HARDWARE_UNAVAILABLE,"Focuser state query failed");else if(active)fail(r,DW_INVALID_OPERATION,"Read-only focuser cannot stop externally owned motion");}
        else if(!q->put && !strcmp(member,"tempcomp"))value(r,"false");
        else fail(r,DW_NOT_IMPLEMENTED,"Read-only focuser has no calibrated position or movement");
        return;
    }
    if(!q->put && (!strcmp(member,"rightascension") || !strcmp(member,"declination") ||
       !strcmp(member,"altitude") || !strcmp(member,"azimuth") || !strcmp(member,"athome") || !strcmp(member,"atpark"))) {
        fail(r,DW_VALUE_NOT_SET,"Mount reference and sky alignment have not been established");return;
    }
    if(!q->put && (!strcmp(member,"tracking") || !strcmp(member,"ispulseguiding"))) {value(r,"false");return;}
    if(q->put && !strcmp(member,"abortslew")) {
        /* An idle abort must not interrupt sidereal tracking. During motion,
         * retain tracking only if stop feedback preserves a valid position. */
        if(!m->goto_active && !m->guiding && !m->requested[0] && !m->requested[1] &&
           !m->goto_failed && !m->fault[0] && !m->fault[1] &&
           (!m->owned[0] || m->kind[0]==TRACK) && (!m->owned[1] || m->kind[1]==TRACK))return;
        abort_motion(m,r);
        return;
    }
    if(q->put && !strcmp(member,"moveaxis")) {
        if(m->guiding) {fail(r,DW_INVALID_OPERATION,"Abort pulse guiding before manual movement");return;}
        unsigned a;double rate;
        if(axis(q,&a,r) || number(q,"Rate",-maximum_rate,maximum_rate,&rate,r))return;
        if(a==2) {fail(r,DW_NOT_IMPLEMENTED,"No tertiary axis");return;}
        if(rate==0) {
            /* A single-axis halt leaves the GoTo residual active. Cancel the
             * coordinated move before reporting a successful stop. */
            if(m->goto_active) {abort_motion(m,r);return;}
            if(stop_axis(m,a))fail(r,DW_HARDWARE_UNAVAILABLE,"Mount halt could not be verified");
            else if(m->model.polar) {if(a==0)polar_anchor(m);}
            else if(m->tracking && equatorial(m,&m->hold_ra,&m->hold_dec))m->tracking=0;
            return;
        }
        if(m->goto_active) {fail(r,DW_INVALID_OPERATION,"Abort the current coordinate slew before manual movement");return;}
        if(m->positive[0]<0 || m->positive[1]<0) {fail(r,DW_NOT_IMPLEMENTED,"Physical axis direction calibration is required before movement");return;}
        if(m->fault[0] || m->fault[1]) {fail(r,DW_HARDWARE_UNAVAILABLE,"MCU query fault requires verified halt before new movement");return;}
        for(unsigned i=0;i<2;++i)if(m->owned[i] && m->kind[i]==TRACK && stop_axis(m,i)) {
            fail(r,DW_HARDWARE_UNAVAILABLE,"Tracking halt failed before manual movement");return;
        }
        int active;if(moving(m,a+1,&active)) {fail(r,DW_HARDWARE_UNAVAILABLE,"Cannot establish current axis state");return;}
        if(m->fault[a]) {fail(r,DW_HARDWARE_UNAVAILABLE,"Limit/error feedback requires verified halt before movement");return;}
        if(active && !m->owned[a]) {fail(r,DW_INVALID_OPERATION,"Axis motion is owned by another controller");return;}
        if(m->owned[a] && m->client[a]!=client) {fail(r,DW_INVALID_OPERATION,"Axis motion belongs to another Alpaca client");return;}
        motor_protocol_run_fields f=rate_plan(m,a,rate);
        double hz=f.word_a;
        if(fabs(rate)<2*quantum) {fail(r,DW_INVALID_VALUE,"Rate cannot be encoded in the ordinary MCU frequency range");return;}
        if(m->owned[a] && stop_axis(m,a)) {fail(r,DW_HARDWARE_UNAVAILABLE,"Previous motion could not be stopped");return;}
        /* Firmware-bounded segments prevent a killed process leaving an
         * indefinite run. Renew only after E reports the preceding halt. */
        f.count=(uint32_t)fmax(1,floor(hz*.25));
        if(m->model.enabled && fabs(m->model.position[a]+copysign(f.count*segment_quantum(&f),rate))>m->model.travel[a]) {
            fail(r,DW_INVALID_OPERATION,"Manual movement exceeds configured session travel envelope");return;
        }
        m->owned[a]=1;m->requested[a]=rate;m->segment[a]=f;m->client[a]=client;m->last_contact[a]=moment(m);
        m->kind[a]=MANUAL;m->pending[a]=1;m->completed[a]=0;
        m->seen_busy[a]=0;m->segment_sent[a]=moment(m);
        if(m->fault[a] || m->ops.run(m->ops.context,&f)) {
            m->fault[a]=1;m->requested[a]=0;
            fail(r,DW_HARDWARE_UNAVAILABLE,"Mount command failed; halt or disconnect is required");
        }
        return;
    }
    fail(r,DW_NOT_IMPLEMENTED,"Physical GOTO, tracking and alignment are not implemented");
}
static void request_device(void *v,const dw_alpaca_request *q,dw_alpaca_reply *r) {
    dw_mini_motor *m=v;int was_tracking=m->tracking;
    request_device_inner(v,q,r);
    if(q->device==DW_TELESCOPE && q->put && !strcmp(q->member,"moveaxis")) {
        fprintf(stderr,"Mini manual axis=%s rate=%s client=%s transaction=%s connected=%d error=%d message=%s\n",
            param(q,"Axis")?param(q,"Axis"):"missing",param(q,"Rate")?param(q,"Rate"):"missing",
            param(q,"ClientID")?param(q,"ClientID"):"0",
            param(q,"ClientTransactionID")?param(q,"ClientTransactionID"):"0",
            m->connected[0],r->error,r->message);
    }
    if(was_tracking!=m->tracking || (q->device==DW_TELESCOPE && q->put &&
       (!strcmp(q->member,"tracking") || !strcmp(q->member,"abortslew")))) {
        fprintf(stderr,"Mini mount request=%s put=%d client=%s transaction=%s error=%d\n",
            q->member,q->put,param(q,"ClientID")?param(q,"ClientID"):"0",
            param(q,"ClientTransactionID")?param(q,"ClientTransactionID"):"0",r->error);
        tracking_log(m,q->member);
    }
}
dw_mini_motor *dw_mini_motor_create_with_ops(dw_controller *c,int mount,int focus,const dw_mini_motor_ops *ops) {
    if(!c || (!mount && !focus) || (ops && (!ops->open || !ops->close || !ops->query || !ops->run || !ops->stop))) {errno=EINVAL;return NULL;}
    dw_mini_motor *m=calloc(1,sizeof(*m));if(!m)return NULL;m->controller=c;m->positive[0]=m->positive[1]=-1;
    m->guide_rate[0]=m->guide_rate[1]=180.0/86164.0905;
    atomic_init(&m->stopping,0);
    if(ops)m->ops=*ops;
    else {
        if(motor_session_init(&m->session,feedback,m)) {free(m);return NULL;}
        m->initialized=1;m->ops=(dw_mini_motor_ops){.context=&m->session,.open=linux_open,.close=linux_close,.query=linux_query,.run=linux_run,.stop=linux_stop,.focus_position=linux_focus_position};
    }
    dw_aux_provider provider={m,connect_device,request_device,disconnect_device};
    if(mount) {if(dw_controller_bind_aux(c,DW_TELESCOPE,&provider))goto failed;m->bound[0]=1;}
    if(focus) {if(dw_controller_bind_aux(c,DW_FOCUSER,&provider))goto failed;m->bound[1]=1;}
    if(!ops) {
        int error=pthread_create(&m->watcher,NULL,watch,m);
        if(error) {errno=error;goto failed;}
        m->watching=1;
    }
    return m;
failed:
    if(m->bound[1])dw_controller_release_aux(c,DW_FOCUSER,m);
    if(m->bound[0])dw_controller_release_aux(c,DW_TELESCOPE,m);
    if(m->initialized)motor_session_destroy(&m->session);
    free(m);return NULL;
}
dw_mini_motor *dw_mini_motor_create(dw_controller *c,int mount,int focus) {return dw_mini_motor_create_with_ops(c,mount,focus,NULL);}
int dw_mini_motor_enable_focuser(dw_mini_motor *m) {
    if(!m || !m->bound[1] || !m->ops.focus_position) {errno=EINVAL;return -1;}
    if(m->opened) {errno=EBUSY;return -1;}
    m->focus_motion=1;return 0;
}
int dw_mini_motor_set_directions(dw_mini_motor *m,int yaw,int pitch) {
    if(!m || yaw<0 || yaw>1 || pitch<0 || pitch>1) {errno=EINVAL;return -1;}
    /* Configuration is immutable after API connection; caller is quiescent. */
    if(m->opened) {errno=EBUSY;return -1;}
    m->positive[0]=yaw;m->positive[1]=pitch;return 0;
}
int dw_mini_motor_set_travel(dw_mini_motor *m,double yaw,double pitch) {
    if(!m || m->opened) {errno=m?EBUSY:EINVAL;return -1;}
    int polar=m->model.polar;
    if(dw_mount_model_configure(&m->model,yaw,pitch)) {errno=EINVAL;return -1;}
    m->model.polar=polar;
    return 0;
}
int dw_mini_motor_set_unrestricted(dw_mini_motor *m) {
    if(!m || m->opened) {errno=m?EBUSY:EINVAL;return -1;}
    int polar=m->model.polar;
    memset(&m->model,0,sizeof(m->model));m->model.enabled=1;m->model.polar=polar;
    m->model.travel[0]=m->model.travel[1]=INFINITY;return 0;
}
int dw_mini_motor_set_mode(dw_mini_motor *m,int polar) {
    if(!m || polar < -1 || polar > 1) {errno=EINVAL;return -1;}
    if(m->opened) {errno=EBUSY;return -1;}
    m->model.polar=polar;m->model.referenced=0;m->tracking=0;return 0;
}
dw_mini_motor *dw_mini_motor_create_configured(dw_controller *c,int mount,int focus,int yaw,int pitch) {
    if((yaw!=-1 || pitch!=-1) && (yaw<0 || yaw>1 || pitch<0 || pitch>1)) {errno=EINVAL;return NULL;}
    dw_mini_motor *m=dw_mini_motor_create(c,mount,focus);
    if(m && yaw>=0)dw_mini_motor_set_directions(m,yaw,pitch);
    return m;
}
int dw_mini_motor_destroy(dw_mini_motor *m) {
    if(!m)return 0;
    if(m->bound[0] && dw_controller_release_aux(m->controller,DW_TELESCOPE,m))return -1;
    m->bound[0]=0;
    if(m->bound[1] && dw_controller_release_aux(m->controller,DW_FOCUSER,m))return -1;
    m->bound[1]=0;
    if(m->watching) {
        atomic_store_explicit(&m->stopping,1,memory_order_release);
        int error=pthread_join(m->watcher,NULL);if(error){errno=error;return -1;}
        m->watching=0;
    }
    if(m->initialized)motor_session_destroy(&m->session);
    free(m);return 0;
}
