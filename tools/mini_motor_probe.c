/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Read-only Mini main-channel experiment. Never shares UART with stock Bilbo. */
#include "motor_session.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

int main(int argc,char **argv)
{
    int mount=argc==4 && !strcmp(argv[3],"--mount-reference");
    int idle=argc==4 && !strcmp(argv[3],"--idle-check");
    if((argc!=3 && !mount && !idle) || !argv[1][0] || strcmp(argv[2],"921600")) {
        fputs("Usage: dwarf-mini-motor-probe DEVICE 921600 [--mount-reference|--idle-check]\n"
              "Requires exclusive ownership after stock Bilbo stops. Sends only\n"
              "E queries for main-channel IDs 1..3 and tele P selector 8.\n"
              "Mount-reference mode queries E, P selector0 and { for axes1/2.\n"
              "Idle-check sends only E for IDs1..3; exit3 means moving.\n"
              "No handshake, reset, homing, movement or stop commands.\n",stderr);
        return 2;
    }
    motor_session session;
    if(motor_session_init(&session,NULL,NULL)) {perror("session init");return 1;}
    if(motor_session_open(&session,argv[1],921600,14)) {
        perror("open main channel");motor_session_destroy(&session);return 1;
    }
    int failed=0,busy=0;
    for(unsigned i=0;i<(mount?6u:idle?3u:4u);++i) {
        uint8_t query=mount?(i<2?'E':i<4?'P':'{'):(i==3?'P':'E');
        uint8_t id=mount?(uint8_t)(1+i%2):(i==3?3:(uint8_t)(i+1)),selector=!mount && i==3?8:0;
        motor_protocol_event event;
        int result=motor_session_query(&session,query,id,selector,&event,1000);
        int error=result?errno:0;
        printf("{\"query\":\"%c\",\"motor_id\":%u,\"selector\":%u,\"error\":%d",
               query,id,selector,error);
        if(!result) {
            printf(",\"flags\":%u,\"detail\":%u,\"value\":%u,\"raw\":\"",event.flags,event.detail,(unsigned)event.value);
            for(unsigned j=0;j<event.length;++j) printf("%02x",event.raw[j]);
            fputc('"',stdout);
            if(idle) {
                if(event.tag!='E' || event.motor_id!=id || event.length!=4 || event.flags>3)failed=1;
                if(event.flags&3u)busy=1;
            }
        }
        puts("}");fflush(stdout);
        if(result || failed) {failed=1;break;}
    }
    if(motor_session_close(&session)) failed=1;
    motor_session_destroy(&session);
    return failed?1:busy?3:0;
}
