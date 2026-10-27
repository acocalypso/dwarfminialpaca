/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "site_store.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static int valid(const dw_site_config *c) {
    return !(c->valid&~7u) && isfinite(c->latitude) && fabs(c->latitude)<=90 &&
        isfinite(c->longitude) && fabs(c->longitude)<=180 &&
        isfinite(c->elevation) && c->elevation>=-300 && c->elevation<=10000;
}
static uint32_t crc(const char *p,size_t n) {
    uint32_t c=~0u;
    while(n--) {c^=(unsigned char)*p++;for(int i=0;i<8;++i)c=(c>>1)^((0u-(c&1u))&0xedb88320u);}
    return ~c;
}
static int safe_file(int fd) {
    struct stat st;
    if(fstat(fd,&st))return -1;
    if(!S_ISREG(st.st_mode) || st.st_nlink!=1 || st.st_uid!=geteuid() || (st.st_mode&0022)) {errno=EPERM;return -1;}
    return 0;
}
void dw_site_store_close(dw_site_store *s) {
    if(s->lock>=0)close(s->lock);
    if(s->directory>=0)close(s->directory);
    s->lock=s->directory=-1;
}
int dw_site_store_open(dw_site_store *s,const char *path,dw_site_config *c) {
    memset(s,0,sizeof(*s));s->lock=s->directory=-1;memset(c,0,sizeof(*c));
    if(!path || path[0]!='/') {errno=EINVAL;return -1;}
    char *copy=malloc(strlen(path)+1);if(!copy)return -1;
    strcpy(copy,path);
    char *base=strrchr(copy,'/');*base++=0;
    if(!*base || strlen(base)>200 || !strcmp(base,".") || !strcmp(base,"..")) {free(copy);errno=EINVAL;return -1;}
    strcpy(s->name,base);
    s->directory=open(*copy?copy:"/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);free(copy);
    if(s->directory<0)return -1;
    char lockname[256];snprintf(lockname,sizeof(lockname),"%.200s.lock",s->name);
    s->lock=openat(s->directory,lockname,O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
    if(s->lock<0 || safe_file(s->lock) || flock(s->lock,LOCK_EX|LOCK_NB))goto fail;
    int fd=openat(s->directory,s->name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
    if(fd<0) {if(errno==ENOENT)return 0;goto fail;}
    if(safe_file(fd)) {int e=errno;close(fd);errno=e;goto fail;}
    char data[512];size_t size=0;ssize_t n;
    do {n=read(fd,data+size,sizeof(data)-1-size);if(n>0)size+=(size_t)n;}while((n>0 && size<sizeof(data)-1) || (n<0 && errno==EINTR));
    int error=errno;close(fd);
    if(n<0) {errno=error;goto fail;}
    if(size==sizeof(data)-1 || memchr(data,0,size)) {errno=EINVAL;goto fail;}
    data[size]=0;
    int used=0,end=0;unsigned checksum=0;dw_site_config loaded;
    if(sscanf(data,"OPENMINI_SITE 1\n%u %lf %lf %lf\n%n",&loaded.valid,&loaded.latitude,&loaded.longitude,&loaded.elevation,&used)!=4 ||
       !used || sscanf(data+used,"CRC %8x\n%n",&checksum,&end)!=1 || !end || (size_t)(used+end)!=size ||
       checksum!=crc(data,(size_t)used) || !valid(&loaded)) {errno=EINVAL;goto fail;}
    *c=loaded;return 0;
fail: {int e=errno;dw_site_store_close(s);errno=e;return -1;}
}
int dw_site_store_save(dw_site_store *s,const dw_site_config *c) {
    if(s->directory<0 || s->lock<0 || !valid(c)) {errno=EINVAL;return -1;}
    char data[256],temp[256];
    int n=snprintf(data,sizeof(data),"OPENMINI_SITE 1\n%u %.17g %.17g %.17g\n",c->valid,c->latitude,c->longitude,c->elevation);
    n+=snprintf(data+n,sizeof(data)-(size_t)n,"CRC %08x\n",crc(data,(size_t)n));
    int fd=-1;
    for(unsigned tries=0;tries<100;++tries) {
        snprintf(temp,sizeof(temp),".%.200s.%lu.%u.tmp",s->name,(unsigned long)getpid(),++s->sequence);
        fd=openat(s->directory,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0 || errno!=EEXIST)break;
    }
    if(fd<0)return -1;
    size_t done=0;
    while(done<(size_t)n) {
        ssize_t wrote=write(fd,data+done,(size_t)n-done);
        if(wrote<0 && errno==EINTR)continue;
        if(wrote<=0) {if(!wrote)errno=EIO;goto fail;}
        done+=(size_t)wrote;
    }
    if(fsync(fd))goto fail;
    if(close(fd)) {fd=-1;goto fail;}fd=-1;
    if(renameat(s->directory,temp,s->directory,s->name))goto fail;
    return fsync(s->directory)?-2:0;
fail: {int e=errno;if(fd>=0)close(fd);unlinkat(s->directory,temp,0);errno=e;return -1;}
}
