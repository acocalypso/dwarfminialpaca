/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "filter_linux.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int filter_linux_write_gpio(void *context, unsigned gpio, unsigned value)
{
    (void)context;
    if ((gpio != 2 && gpio != 3 && gpio != 70 && gpio != 71) || value > 1) {
        errno = EINVAL; return -1;
    }
    char path[64];
    int length = snprintf(path, sizeof path, "/sys/class/gpio/gpio%u/value", gpio);
    if (length < 0 || (size_t)length >= sizeof path) { errno = EINVAL; return -1; }
    int fd = open(path, O_WRONLY|O_CLOEXEC);
    if (fd < 0) return -1;
    const char byte = value ? '1' : '0';
    ssize_t written;
    do { written = write(fd, &byte, 1); } while (written < 0 && errno == EINTR);
    int write_error = written == 1 ? 0 : written < 0 ? errno : EIO;
    int closed = close(fd);
    if (write_error) { errno = write_error; return -1; }
    return closed;
}
int filter_linux_delay(void *context, unsigned microseconds)
{
    (void)context;
    struct timespec delay = {.tv_sec = microseconds / 1000000u,
                             .tv_nsec = (long)(microseconds % 1000000u) * 1000};
    while (nanosleep(&delay, &delay)) {
        if (errno != EINTR) return -1;
    }
    return 0;
}
static int read_attribute(unsigned gpio,const char *attribute,char *output,size_t capacity)
{
    char path[80];
    int length=snprintf(path,sizeof path,"/sys/class/gpio/gpio%u/%s",gpio,attribute);
    if(length<0 || (size_t)length>=sizeof path) {errno=EINVAL;return -1;}
    int fd=open(path,O_RDONLY|O_CLOEXEC);
    if(fd<0) return -1;
    ssize_t count;
    do {count=read(fd,output,capacity-1);} while(count<0 && errno==EINTR);
    int error=count<0?errno:0;
    if(close(fd) && !error) error=errno;
    if(error) {errno=error;return -1;}
    if(count<=0 || (size_t)count>=capacity-1) {errno=EIO;return -1;}
    output[count]=0;return 0;
}
int filter_linux_probe_idle(void *context)
{
    (void)context;
    const unsigned pins[]={70,71,2,3};
    for(unsigned i=0;i<4;++i) {
        char value[8];
        if(read_attribute(pins[i],"direction",value,sizeof value)) return -1;
        if(strcmp(value,"out\n") && strcmp(value,"out")) {errno=ENODEV;return -1;}
        if(read_attribute(pins[i],"value",value,sizeof value)) return -1;
        if(strcmp(value,"0\n") && strcmp(value,"1\n") && strcmp(value,"0") && strcmp(value,"1")) {
            errno=EIO;return -1;
        }
        if((pins[i]==71 || pins[i]==3) && value[0]!='1') {errno=EBUSY;return -1;}
    }
    return 0;
}
