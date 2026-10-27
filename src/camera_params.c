/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "camera_params.h"
#include <math.h>
#include <stddef.h>

typedef struct {int32_t index;double seconds;} exposure_entry;
/* BEGIN RECOVERED TABLE */
static const exposure_entry exposures[]={
    {0,0x1.a36e2eb1c432dp-14},
    {3,0x1.0624dd2f1a9fcp-13},
    {6,0x1.47ae147ae147bp-13},
    {9,0x1.a36e2eb1c432dp-13},
    {12,0x1.0624dd2f1a9fcp-12},
    {15,0x1.47ae147ae147bp-12},
    {18,0x1.a36e2eb1c432dp-12},
    {21,0x1.0624dd2f1a9fcp-11},
    {24,0x1.47ae147ae147bp-11},
    {27,0x1.a36e2eb1c432dp-11},
    {30,0x1.0624dd2f1a9fcp-10},
    {33,0x1.47ae147ae147bp-10},
    {36,0x1.999999999999ap-10},
    {39,0x1.0624dd2f1a9fcp-9},
    {42,0x1.47ae147ae147bp-9},
    {45,0x1.999999999999ap-9},
    {48,0x1.0624dd2f1a9fcp-8},
    {51,0x1.47ae147ae147bp-8},
    {54,0x1.999999999999ap-8},
    {57,0x1.0624dd2f1a9fcp-7},
    {60,0x1.47ae147ae147bp-7},
    {63,0x1.999999999999ap-7},
    {66,0x1.1111111a3ab10p-6},
    {69,0x1.47ae147ae147bp-6},
    {72,0x1.999999999999ap-6},
    {75,0x1.1111110c7c411p-5},
    {78,0x1.47ae147ae147bp-5},
    {81,0x1.999999999999ap-5},
    {84,0x1.111111135b791p-4},
    {87,0x1.3b13b1397db80p-4},
    {90,0x1.999999999999ap-4},
    {93,0x1.0000000000000p-3},
    {96,0x1.555555567a895p-3},
    {99,0x1.999999999999ap-3},
    {102,0x1.0000000000000p-2},
    {105,0x1.55555554c2bb5p-2},
    {108,0x1.999999999999ap-2},
    {111,0x1.0000000000000p-1},
    {114,0x1.3333333333333p-1},
    {117,0x1.999999999999ap-1},
    {120,0x1.0000000000000p+0},
    {123,0x1.4cccccccccccdp+0},
    {126,0x1.999999999999ap+0},
    {129,0x1.0000000000000p+1},
    {132,0x1.4000000000000p+1},
    {135,0x1.999999999999ap+1},
    {138,0x1.0000000000000p+2},
    {141,0x1.4000000000000p+2},
    {144,0x1.8000000000000p+2},
    {147,0x1.0000000000000p+3},
    {150,0x1.4000000000000p+3},
    {153,0x1.a000000000000p+3},
    {156,0x1.e000000000000p+3},
    {159,0x1.e000000000000p+4},
    {160,0x1.6800000000000p+5},
    {162,0x1.e000000000000p+5},
    {163,0x1.6800000000000p+6},
    {165,0x1.e000000000000p+6},
    {168,0x1.6800000000000p+7},
    {171,0x1.e000000000000p+7},
    {174,0x1.2c00000000000p+8},
};
/* END RECOVERED TABLE */

int dw_camera_exposure_seconds(int32_t index,double *seconds) {
    if(!seconds) return -1;
    for(size_t i=0;i<sizeof(exposures)/sizeof(*exposures);++i)
        if(exposures[i].index==index) {*seconds=exposures[i].seconds;return 0;}
    return -1;
}
int dw_camera_exposure_exact_index(double seconds,int32_t *index) {
    if(!index || !isfinite(seconds) || seconds<=0) return -1;
    for(size_t i=0;i<sizeof(exposures)/sizeof(*exposures);++i)
        if(exposures[i].seconds==seconds) {*index=exposures[i].index;return 0;}
    return -1;
}
unsigned dw_camera_param_camera(uint64_t id) {return (unsigned)(id>>44)&0xf;}
unsigned dw_camera_param_category(uint64_t id) {return (unsigned)(id>>48)&0xff;}
unsigned dw_camera_param_number(uint64_t id) {return (unsigned)id&0xffff;}
