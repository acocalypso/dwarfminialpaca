/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "network_time.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}
static int timestamp(const uint8_t *p,double *seconds) {
    uint32_t whole=be32(p),fraction=be32(p+4);
    if(!whole && !fraction)return -1;
    uint64_t unfolded=whole;
    /* No dependency on a stale host/target date or 32-bit time_t after2038. */
    if(unfolded<UINT64_C(3786825600))unfolded+=UINT64_C(4294967296);
    double unix_seconds=(double)unfolded-2208988800.0+fraction/4294967296.0;
    if(unix_seconds<1577836800.0 || unix_seconds>=4102444800.0)return -1;
    *seconds=unix_seconds;return 0;
}
int dw_network_time_decode(const uint8_t *p,size_t size,const uint8_t nonce[8],
    double rtt,dw_network_time *result) {
    if(!p || !nonce || !result || !isfinite(rtt) || rtt<0 || rtt>5) {errno=EINVAL;return -1;}
    double received,transmitted;
    if(size!=48 || (p[0]&7)!=4 || ((p[0]>>3)&7)!=4 || (p[0]>>6)==3 ||
       !p[1] || p[1]>15 || memcmp(p+24,nonce,8) ||
       timestamp(p+32,&received) || timestamp(p+40,&transmitted) ||
       transmitted<received || transmitted-received>rtt+0.001) {errno=EPROTO;return -1;}
    double propagation=fmax(0,rtt-(transmitted-received));
    dw_network_time value={transmitted+propagation/2,rtt,p[1],p[0]>>6};
    if(value.unix_seconds>=4102444800.0) {errno=EPROTO;return -1;}
    *result=value;return 0;
}
static int now_ms(uint64_t *value) {
    struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t) || t.tv_sec<0)return -1;
    *value=(uint64_t)t.tv_sec*1000+(unsigned long)t.tv_nsec/1000000;return 0;
}
static int wait_until(int fd,short events,uint64_t deadline) {
    for(;;) {
        uint64_t now;if(now_ms(&now))return -1;
        if(now>=deadline) {errno=ETIMEDOUT;return -1;}
        struct pollfd descriptor={fd,events,0};
        int ready=poll(&descriptor,1,(int)(deadline-now));
        if(ready>0)return 0;
        if(ready<0 && errno!=EINTR)return -1;
    }
}
static int nonce_bytes(uint8_t nonce[8]) {
    int fd=open("/dev/urandom",O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return -1;
    /* No entropy wait or unbounded EINTR retry in startup. */
    ssize_t n=read(fd,nonce,8);int error=errno;
    if(close(fd) && n==8)return -1;
    if(n!=8) {errno=n<0?error:EIO;return -1;}
    return 0;
}
int dw_network_time_query(const char *address,unsigned port,unsigned timeout_ms,dw_network_time *result) {
    if(!address || !result || !port || port>65535 || !timeout_ms || timeout_ms>5000) {errno=EINVAL;return -1;}
    struct sockaddr_storage peer={0};socklen_t length;int family;
    struct sockaddr_in *v4=(struct sockaddr_in *)&peer;
    struct sockaddr_in6 *v6=(struct sockaddr_in6 *)&peer;
    if(inet_pton(AF_INET,address,&v4->sin_addr)==1) {
        family=AF_INET;length=sizeof *v4;v4->sin_family=AF_INET;v4->sin_port=htons((uint16_t)port);
    } else if(inet_pton(AF_INET6,address,&v6->sin6_addr)==1) {
        family=AF_INET6;length=sizeof *v6;v6->sin6_family=AF_INET6;v6->sin6_port=htons((uint16_t)port);
    } else {errno=EINVAL;return -1;}
    uint8_t request[48]={0},response[49];request[0]=0x23; /* v4 client, unsynchronised local clock. */
    if(nonce_bytes(request+40))return -1;
    uint64_t started;if(now_ms(&started))return -1;
    int fd=socket(family,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    int status=-1;
    if(connect(fd,(struct sockaddr *)&peer,length))goto done;
    ssize_t sent=send(fd,request,sizeof request,0);
    if(sent!=(ssize_t)sizeof request) {if(sent>=0)errno=EIO;goto done;}
    for(;;) {
        if(wait_until(fd,POLLIN,started+timeout_ms))goto done;
        ssize_t n=recv(fd,response,sizeof response,0);
        if(n<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK))continue;
        if(n<0)goto done;
        uint64_t received;if(now_ms(&received))goto done;
        if(received<started || received-started>=timeout_ms) {errno=ETIMEDOUT;goto done;}
        dw_network_time value;
        if(dw_network_time_decode(response,(size_t)n,request+40,(received-started)/1000.0,&value))goto done;
        if(close(fd))return -1;
        *result=value;return 0;
    }
done:
    {int error=errno;(void)close(fd);errno=error;}
    return status;
}
