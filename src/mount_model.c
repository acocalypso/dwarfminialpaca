/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mount_model.h"
#include "dwarf.h"
#include <math.h>
#include <string.h>
static double wrap(double x) {x=fmod(x,360);return x<0?x+360:x;}
int dw_mount_model_configure(dw_mount_model *m,double yaw,double pitch) {
    if(!m || !isfinite(yaw) || !isfinite(pitch) || yaw<=0 || yaw>180 || pitch<=0 || pitch>90)return -1;
    memset(m,0,sizeof(*m));m->travel[0]=yaw;m->travel[1]=pitch;m->enabled=1;return 0;
}
int dw_mount_model_sync(dw_mount_model *m,double alt,double az) {
    if(!m || !m->enabled || !isfinite(alt) || !isfinite(az) || fabs(alt)>90 || az<0 || az>=360)return -1;
    double sign=m->polar?m->polar:1;
    m->offset[0]=az-sign*m->position[0];m->offset[1]=alt-sign*m->position[1];m->referenced=1;return 0;
}
int dw_mount_model_horizontal(const dw_mount_model *m,double *alt,double *az) {
    if(!m || !m->referenced || !alt || !az)return -1;
    double sign=m->polar?m->polar:1;
    double a=sign*m->position[1]+m->offset[1];if(fabs(a)>90)return -1;
    *alt=a;*az=wrap(sign*m->position[0]+m->offset[0]);return 0;
}
int dw_mount_model_target(const dw_mount_model *m,double alt,double az,double t[2]) {
    double a,z;
    if(!t || !isfinite(alt) || !isfinite(az) || fabs(alt)>90 || az<0 || az>=360 ||
       dw_mount_model_horizontal(m,&a,&z))return -1;
    double sign=m->polar?m->polar:1;
    double p[2]={m->position[0]+(wrap(az-z+180)-180)/sign,(alt-m->offset[1])/sign};
    for(int i=0;i<2;i++)if(fabs(p[i])>m->travel[i])return -1;
    t[0]=p[0];t[1]=p[1];return 0;
}
int dw_horizontal_to_equatorial(double alt,double az,double lat,double lon,double utc,double *ra,double *dec) {
    if(!ra || !dec || !isfinite(alt) || !isfinite(az) || !isfinite(lat) ||
       fabs(alt)>90 || fabs(lat)>90)return -1;
    double lst=dw_local_sidereal_time(lon,utc);if(!isfinite(lst))return -1;
    const double rad=0.017453292519943295;
    alt*=rad;az*=rad;lat*=rad;
    double sd=sin(alt)*sin(lat)+cos(alt)*cos(lat)*cos(az);
    sd=fmax(-1,fmin(1,sd));
    double y=-sin(az)*cos(alt),x=sin(alt)*cos(lat)-cos(alt)*sin(lat)*cos(az);
    if(hypot(x,y)<1e-12)return -1;
    *dec=asin(sd)/rad;*ra=wrap(lst*15-atan2(y,x)/rad)/15;return 0;
}
