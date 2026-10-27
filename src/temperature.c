/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "temperature.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int dw_temperature_read_millicelsius(const char *path,double *celsius) {
    if(!path || !celsius) {errno=EINVAL;return -1;}
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK);if(fd<0)return -1;
    struct stat st;int status=fstat(fd,&st),error=errno;char bytes[64];size_t used=0;
    if(!status && !S_ISREG(st.st_mode)) {status=-1;error=EINVAL;}
    while(!status) {
        ssize_t n=read(fd,bytes+used,sizeof(bytes)-1-used);
        if(n<0 && errno==EINTR)continue;
        if(n<0) {status=-1;error=errno;break;}
        if(!n)break;
        used+=(size_t)n;
        if(used==sizeof(bytes)-1) {status=-1;error=EOVERFLOW;}
    }
    if(close(fd) && !status) {status=-1;error=errno;}
    if(status) {errno=error;return -1;}
    if(!used) {errno=EPROTO;return -1;}
    for(size_t i=0;i<used;++i)if(!bytes[i]) {errno=EPROTO;return -1;}
    bytes[used]=0;char *end;errno=0;long milli=strtol(bytes,&end,10);
    if(end==bytes || errno || milli < -273150 || milli>1000000) {errno=ERANGE;return -1;}
    while(isspace((unsigned char)*end))++end;
    if(*end) {errno=EPROTO;return -1;}
    *celsius=milli/1000.0;return 0;
}
