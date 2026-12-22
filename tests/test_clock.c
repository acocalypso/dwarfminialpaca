/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "controller.h"
#include <assert.h>
#include <string.h>
#include <time.h>
#include <math.h>

static dw_alpaca_reply call(dw_controller *c,int device,unsigned number,const char *member) {
    dw_alpaca_request q={.device=device,.number=number};
    strcpy(q.member,member);
    if(!strcmp(member,"startexposure")) {
        q.put=1;q.count=2;
        strcpy(q.params[0].name,"Duration");strcpy(q.params[0].value,"0.01");
        strcpy(q.params[1].name,"Light");strcpy(q.params[1].value,"true");
    }
    dw_alpaca_reply r;
    dw_controller_alpaca(c,&q,&r);
    return r;
}

static void test_frame_time(double utc,double stamp,int eof,const char *expected) {
    dw_native state;
    dw_native_init(&state,DW_BACKEND_UNAVAILABLE,10);
    state.external_capture=state.exposing=state.connected[DW_CAMERA]=1;
    state.exposure_generation=1;
    state.exposure_start=10;
    state.exposure_start_utc=utc;
    state.last_image=(dw_sim_image){.width=1,.height=1,.bin_x=1,.bin_y=1};
    unsigned char pixel[2]={0};
    dw_image_frame *frame=dw_image_frame_copy_timed_le16(pixel,2,2,1,1,12,stamp,eof);
    assert(frame);
    assert(!dw_native_complete_image(&state,1,frame,.25));
    assert(state.ready && !strcmp(state.last_start,expected));
    dw_image_frame_release(frame);
    dw_native_destroy(&state);
}

int main(void) {
    test_frame_time(1797897600,11.125,0,"2026-12-22T00:00:01.125");
    test_frame_time(1797897600,11.375,1,"2026-12-22T00:00:01.125");
    test_frame_time(NAN,11.125,0,"");
    test_frame_time(1797897600,NAN,0,"");
    test_frame_time(1797897600,10.125,1,"");
    dw_controller c,wide;
    assert(!dw_controller_init(&c,DW_BACKEND_UNAVAILABLE));
    assert(!dw_controller_init(&wide,DW_BACKEND_UNAVAILABLE));
    c.wide_camera=&wide;
    wide.native.camera_number=1;
    c.native.wide_camera_available=1;
    c.native.connected[DW_TELESCOPE]=1;
    c.native.connected[DW_CAMERA]=wide.native.connected[DW_CAMERA]=1;
    assert(call(&c,DW_TELESCOPE,0,"utcdate").error==DW_INVALID_OPERATION);
    const char *members[]={"siderealtime","altitude","azimuth"};
    for(unsigned i=0;i<3;i++)
        assert(call(&c,DW_TELESCOPE,0,members[i]).error==DW_VALUE_NOT_SET);
    for(unsigned pass=0;pass<2;pass++) {
        for(unsigned n=0;n<2;n++)
            assert(!call(&c,DW_CAMERA,n,"startexposure").error);
        if(!pass) {
            /* A time fix during integration cannot date an earlier request. */
            assert(!dw_controller_initialize_utc(&c,1797897600));
            assert(!call(&c,DW_TELESCOPE,0,"utcdate").error);
        }
        struct timespec delay={.tv_nsec=30000000};
        nanosleep(&delay,NULL);
        for(unsigned n=0;n<2;n++) {
            dw_alpaca_reply ready=call(&c,DW_CAMERA,n,"imageready");
            assert(!ready.error && !strcmp(ready.value,"true"));
            assert(!call(&c,DW_CAMERA,n,"lastexposureduration").error);
            dw_alpaca_reply start=call(&c,DW_CAMERA,n,"lastexposurestarttime");
            assert(start.error==(pass?0:DW_VALUE_NOT_SET));
            if(pass)assert(strstr(start.value,"2026-12-22T"));
        }
    }
    dw_controller_destroy(&wide);
    dw_controller_destroy(&c);
}
