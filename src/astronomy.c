/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dwarf.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

static double wrap(double v) { v = fmod(v, 360); return v < 0 ? v + 360 : v; }
double dw_local_sidereal_time(double lon, double utc) {
    if (!isfinite(lon) || !isfinite(utc) || fabs(lon) > 180 || fabs(utc) > 1e12) return NAN;
    double jd = utc / 86400.0 + 2440587.5;
    double d = jd - 2451545.0, t = d / 36525.0;
    double gmst = 280.46061837 + 360.98564736629 * d +
                  0.000387933 * t * t - t * t * t / 38710000.0;
    return wrap(gmst + lon) / 15.0;
}
int dw_equatorial_to_horizontal(double ra, double dec, double lat,
    double lon, double utc, double *alt, double *az) {
    if (!alt || !az || !isfinite(ra) || !isfinite(dec) || !isfinite(lat) ||
        !isfinite(lon) || !isfinite(utc) || fabs(dec) > 90 || fabs(lat) > 90 ||
        fabs(lon) > 180 || fabs(utc) > 1e12) return -1;
    const double rad = 0.017453292519943295;
    double ha = wrap(dw_local_sidereal_time(lon,utc) * 15 - wrap(ra)) * rad;
    dec *= rad; lat *= rad;
    double sin_alt = sin(dec) * sin(lat) + cos(dec) * cos(lat) * cos(ha);
    if (sin_alt > 1) sin_alt = 1;
    if (sin_alt < -1) sin_alt = -1;
    *alt = asin(sin_alt) / rad;
    double east = -cos(dec) * sin(ha);
    double north = sin(dec) * cos(lat) - cos(dec) * sin(lat) * cos(ha);
    /* Azimuth is undefined at zenith/nadir. Report the singularity explicitly. */
    if (hypot(east, north) < 1e-12) return -1;
    *az = wrap(atan2(east, north) / rad);
    return 0;
}
static int leap(int year) {return !(year%4) && ((year%100) || !(year%400));}
static int month_days(int year,int month) {
    static const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month-1]+(month==2 && leap(year));
}
static int decimal(const char *text,size_t length) {
    int result=0;
    for(size_t i=0;i<length;++i) {
        if(text[i]<'0' || text[i]>'9')return -1;
        result=result*10+text[i]-'0';
    }
    return result;
}
int dw_utc_parse(const char *text,double *unix_seconds) {
    if(!text || !unix_seconds)return -1;
    size_t length=strlen(text);
    if(length<20 || length>30 || text[4]!='-' || text[7]!='-' || text[10]!='T' ||
       text[13]!=':' || text[16]!=':' || text[length-1]!='Z')return -1;
    int year=decimal(text,4),month=decimal(text+5,2),day=decimal(text+8,2);
    int hour=decimal(text+11,2),minute=decimal(text+14,2),second=decimal(text+17,2);
    if(year<1 || month<1 || month>12 || day<1 || day>month_days(year,month) ||
       hour<0 || hour>23 || minute<0 || minute>59 || second<0 || second>59)return -1;
    double fraction=0,scale=0.1;
    if(length>20) {
        if(text[19]!='.' || length<22)return -1;
        for(size_t i=20;i<length-1;++i) {
            if(text[i]<'0' || text[i]>'9')return -1;
            fraction+=(text[i]-'0')*scale;scale*=0.1;
        }
    }
    int64_t prior=year-1;
    int64_t days=365*prior+prior/4-prior/100+prior/400-719162;
    for(int m=1;m<month;++m)days+=month_days(year,m);
    *unix_seconds=(days+day-1)*86400.0+hour*3600+minute*60+second+fraction;
    return 0;
}
int dw_utc_format(double utc,char output[32]) {
    if(!output || !isfinite(utc) || utc < -62135596800.0 || utc >= 253402300800.0)return -1;
    int64_t seconds=(int64_t)floor(utc),days=(int64_t)floor(utc/86400.0);
    unsigned in_day=(unsigned)(seconds-days*86400);
    int64_t ad_days=days+719162;
    int year=(int)(ad_days/146097)*400+1;
    ad_days%=146097;
    while(ad_days>=365+leap(year))ad_days-=365+leap(year++);
    int month=1;
    while(ad_days>=month_days(year,month))ad_days-=month_days(year,month++);
    unsigned milliseconds=(unsigned)floor((utc-floor(utc))*1000);
    return snprintf(output,32,"%04d-%02d-%02dT%02u:%02u:%02u.%03uZ",year,month,
        (int)ad_days+1,in_day/3600,in_day/60%60,in_day%60,milliseconds)==24?0:-1;
}
