/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "camera_prepare.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static int valid_profile(const dw_camera_cmos_profile *profile)
{
    return profile && profile->mode <= 1 && profile->word1 == 320 &&
           profile->word2 == 180;
}
int dw_camera_prepare_profile(unsigned resolution, dw_camera_cmos_profile *profile)
{
    if (!profile || resolution > 3) { errno = EINVAL; return -1; }
    *profile = (dw_camera_cmos_profile){resolution == 3 ? 0u : 1u,320,180};
    return 0;
}
int dw_camera_prepare_encode(const dw_camera_cmos_profile *profile, uint8_t command[12])
{
    if (!valid_profile(profile) || !command) { errno = EINVAL; return -1; }
    const uint32_t words[] = {profile->mode,profile->word1,profile->word2};
    for (size_t i=0; i<3; ++i) for (unsigned j=0; j<4; ++j)
        command[i*4+j] = (uint8_t)(words[i] >> (j*8));
    return 0;
}
const char *dw_camera_prepare_compact_path(unsigned camera)
{
    if (camera == 0) return "/sys/devices/platform/rkcif-mipi-lvds/compact_test";
    if (camera == 1) return "/sys/devices/platform/rkcif-mipi-lvds1/compact_test";
    return NULL;
}
static int sensor_write(dw_camera_prepare_lease *lease,const dw_camera_cmos_profile *profile)
{
    uint8_t command[12];
    if (dw_camera_prepare_encode(profile,command)) return -1;
    return lease->ops.write_sensor(lease->ops.context,command,sizeof command);
}
int dw_camera_prepare_release(dw_camera_prepare_lease *lease)
{
    if (!lease) { errno = EINVAL; return -1; }
    int first_error = 0;
    if (lease->compact_owned) {
        if (lease->ops.write_compact(lease->ops.context,lease->camera,lease->original_compact))
            first_error = errno ? errno : EIO;
        else lease->compact_owned = 0;
    }
    if (lease->sensor_owned) {
        if (sensor_write(lease,&lease->restore_sensor)) {
            if (!first_error) first_error = errno ? errno : EIO;
        } else lease->sensor_owned = 0;
    }
    lease->active = lease->compact_owned || lease->sensor_owned;
    lease->release_error = first_error;
    if (first_error) { errno = first_error; return -1; }
    return 0;
}
int dw_camera_prepare_acquire(dw_camera_prepare_lease *lease,
                               const dw_camera_prepare_ops *ops,
                               unsigned camera,unsigned resolution,
                               const dw_camera_cmos_profile *restore_sensor)
{
    if (!lease || !ops || !ops->read_compact || !ops->write_compact || camera > 1 ||
        resolution > 3 || (camera == 0 && (!ops->write_sensor || !valid_profile(restore_sensor))) ||
        (camera == 1 && restore_sensor)) { errno = EINVAL; return -1; }
    if (lease->active || lease->compact_owned || lease->sensor_owned) { errno = EBUSY; return -1; }
    memset(lease,0,sizeof(*lease));
    lease->ops = *ops;
    lease->camera = camera;
    if (camera == 0) lease->restore_sensor = *restore_sensor;
    if (ops->read_compact(ops->context,camera,&lease->original_compact)) return -1;
    if (lease->original_compact != 0 && lease->original_compact != 1) { errno = EPROTO; return -1; }
    if (camera == 0) {
        dw_camera_cmos_profile profile;
        (void)dw_camera_prepare_profile(resolution,&profile);
        lease->sensor_owned = lease->active = 1;
        if (sensor_write(lease,&profile)) goto failed;
    }
    lease->compact_owned = lease->active = 1;
    if (ops->write_compact(ops->context,camera,0)) goto failed;
    return 0;
failed: {
    int original_error = errno ? errno : EIO;
    (void)dw_camera_prepare_release(lease);
    errno = original_error;
    return -1;
    }
}

static int close_result(int fd,int operation_error)
{
    int result = close(fd);
    if (operation_error) { errno = operation_error; return -1; }
    return result;
}
static int linux_read_compact(void *context,unsigned camera,int *value)
{
    (void)context;
    const char *path = dw_camera_prepare_compact_path(camera);
    if (!path || !value) { errno = EINVAL; return -1; }
    int fd = open(path,O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char buffer[16];
    ssize_t count;
    do { count = read(fd,buffer,sizeof buffer); } while (count < 0 && errno == EINTR);
    int error = 0;
    if (count < 0) error = errno;
    else if (!count) error = EIO;
    else {
        int scalar=(count==1 || (count==2 && buffer[1]=='\n'));
        int vector=(count==7 || (count==8 && buffer[7]=='\n'));
        if(vector) {
            /* RKCIF exposes four stream flags. A one-byte store changes only
             * stream0; validate the complete readback and retain its flag. */
            for(unsigned i=0;i<4;++i) {
                if(buffer[i*2]!='0' && buffer[i*2]!='1') vector=0;
                if(i<3 && buffer[i*2+1]!=' ') vector=0;
            }
        }
        if((!scalar && !vector) || (buffer[0]!='0' && buffer[0]!='1')) error=EPROTO;
    }
    if (close_result(fd,error)) return -1;
    *value = buffer[0] - '0';
    return 0;
}
static int command_write(const char *path,int flags,const void *bytes,size_t length)
{
    int fd = open(path,flags | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t count;
    do { count = write(fd,bytes,length); } while (count < 0 && errno == EINTR);
    int error = count == (ssize_t)length ? 0 : count < 0 ? errno : EIO;
    /* This is a command, not a byte stream. Do not resend a partial suffix. */
    return close_result(fd,error);
}
static int linux_write_compact(void *context,unsigned camera,int value)
{
    (void)context;
    const char *path = dw_camera_prepare_compact_path(camera);
    if (!path || (value != 0 && value != 1)) { errno = EINVAL; return -1; }
    const char byte = value ? '1' : '0';
    return command_write(path,O_WRONLY,&byte,1);
}
static int linux_write_sensor(void *context,const uint8_t *bytes,size_t length)
{
    (void)context;
    if (!bytes || length != 12) { errno = EINVAL; return -1; }
    return command_write("/dev/imx662",O_RDWR,bytes,length);
}
dw_camera_prepare_ops dw_camera_prepare_linux_ops(void)
{
    return (dw_camera_prepare_ops){.read_compact=linux_read_compact,
        .write_compact=linux_write_compact,.write_sensor=linux_write_sensor};
}
