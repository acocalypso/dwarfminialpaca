/* SPDX-License-Identifier: MIT
 * Copyright (c) 2025 ASCOM Initiative, Peter Simpson, Bob Denny, Danial Van Noord
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
 * associated documentation files (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the Software is furnished to
 *  do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next paragraph) shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 * BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
 * WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
/* Alpaca interface registry imported from the original project.
 * Source: https://raw.githubusercontent.com/ASCOMInitiative/ASCOMRemote/0c8b60d88983cb2d8a5e5128e29cea0539d8e380/Swagger/AlpacaDeviceAPI_v1.yaml
 * SHA-256: 07119ad5df107c791b2403de42c62f3770894ae7d283dfaff41b8dc03bd49ec5
 * Registry describes interfaces, not implemented capabilities. */
#include "alpaca_contract.h"
#include <string.h>
#include <strings.h>

typedef struct {unsigned mask;int put;const char *member;size_t count;const char *required[2];} contract;
static const contract contracts[]={
    {1,1,"abortexposure",0,{NULL}},
    {1,0,"bayeroffsetx",0,{NULL}},
    {1,0,"bayeroffsety",0,{NULL}},
    {1,0,"binx",0,{NULL}},
    {1,1,"binx",1,{"BinX"}},
    {1,0,"biny",0,{NULL}},
    {1,1,"biny",1,{"BinY"}},
    {1,0,"camerastate",0,{NULL}},
    {1,0,"cameraxsize",0,{NULL}},
    {1,0,"cameraysize",0,{NULL}},
    {1,0,"canabortexposure",0,{NULL}},
    {1,0,"canasymmetricbin",0,{NULL}},
    {1,0,"canfastreadout",0,{NULL}},
    {1,0,"cangetcoolerpower",0,{NULL}},
    {1,0,"canpulseguide",0,{NULL}},
    {1,0,"cansetccdtemperature",0,{NULL}},
    {1,0,"canstopexposure",0,{NULL}},
    {1,0,"ccdtemperature",0,{NULL}},
    {1,0,"cooleron",0,{NULL}},
    {1,1,"cooleron",1,{"CoolerOn"}},
    {1,0,"coolerpower",0,{NULL}},
    {1,0,"electronsperadu",0,{NULL}},
    {1,0,"exposuremax",0,{NULL}},
    {1,0,"exposuremin",0,{NULL}},
    {1,0,"exposureresolution",0,{NULL}},
    {1,0,"fastreadout",0,{NULL}},
    {1,1,"fastreadout",1,{"FastReadout"}},
    {1,0,"fullwellcapacity",0,{NULL}},
    {1,0,"gain",0,{NULL}},
    {1,1,"gain",1,{"Gain"}},
    {1,0,"gainmax",0,{NULL}},
    {1,0,"gainmin",0,{NULL}},
    {1,0,"gains",0,{NULL}},
    {1,0,"hasshutter",0,{NULL}},
    {1,0,"heatsinktemperature",0,{NULL}},
    {1,0,"imagearray",0,{NULL}},
    {1,0,"imagearrayvariant",0,{NULL}},
    {1,0,"imageready",0,{NULL}},
    {1,0,"ispulseguiding",0,{NULL}},
    {1,0,"lastexposureduration",0,{NULL}},
    {1,0,"lastexposurestarttime",0,{NULL}},
    {1,0,"maxadu",0,{NULL}},
    {1,0,"maxbinx",0,{NULL}},
    {1,0,"maxbiny",0,{NULL}},
    {1,0,"numx",0,{NULL}},
    {1,1,"numx",1,{"NumX"}},
    {1,0,"numy",0,{NULL}},
    {1,1,"numy",1,{"NumY"}},
    {1,0,"offset",0,{NULL}},
    {1,1,"offset",1,{"Offset"}},
    {1,0,"offsetmax",0,{NULL}},
    {1,0,"offsetmin",0,{NULL}},
    {1,0,"offsets",0,{NULL}},
    {1,0,"percentcompleted",0,{NULL}},
    {1,0,"pixelsizex",0,{NULL}},
    {1,0,"pixelsizey",0,{NULL}},
    {1,1,"pulseguide",2,{"Direction","Duration"}},
    {1,0,"readoutmode",0,{NULL}},
    {1,1,"readoutmode",1,{"ReadoutMode"}},
    {1,0,"readoutmodes",0,{NULL}},
    {1,0,"sensorname",0,{NULL}},
    {1,0,"sensortype",0,{NULL}},
    {1,0,"setccdtemperature",0,{NULL}},
    {1,1,"setccdtemperature",1,{"SetCCDTemperature"}},
    {1,1,"startexposure",2,{"Duration","Light"}},
    {1,0,"startx",0,{NULL}},
    {1,1,"startx",1,{"StartX"}},
    {1,0,"starty",0,{NULL}},
    {1,1,"starty",1,{"StartY"}},
    {1,1,"stopexposure",0,{NULL}},
    {1,0,"subexposureduration",0,{NULL}},
    {1,1,"subexposureduration",1,{"SubExposureDuration"}},
    {2,1,"abortslew",0,{NULL}},
    {2,0,"alignmentmode",0,{NULL}},
    {2,0,"altitude",0,{NULL}},
    {2,0,"aperturearea",0,{NULL}},
    {2,0,"aperturediameter",0,{NULL}},
    {2,0,"athome",0,{NULL}},
    {2,0,"atpark",0,{NULL}},
    {2,0,"axisrates",1,{"Axis"}},
    {2,0,"azimuth",0,{NULL}},
    {2,0,"canfindhome",0,{NULL}},
    {2,0,"canmoveaxis",1,{"Axis"}},
    {2,0,"canpark",0,{NULL}},
    {2,0,"canpulseguide",0,{NULL}},
    {2,0,"cansetdeclinationrate",0,{NULL}},
    {2,0,"cansetguiderates",0,{NULL}},
    {2,0,"cansetpark",0,{NULL}},
    {2,0,"cansetpierside",0,{NULL}},
    {2,0,"cansetrightascensionrate",0,{NULL}},
    {2,0,"cansettracking",0,{NULL}},
    {2,0,"canslew",0,{NULL}},
    {2,0,"canslewaltaz",0,{NULL}},
    {2,0,"canslewaltazasync",0,{NULL}},
    {2,0,"canslewasync",0,{NULL}},
    {2,0,"cansync",0,{NULL}},
    {2,0,"cansyncaltaz",0,{NULL}},
    {2,0,"canunpark",0,{NULL}},
    {2,0,"declination",0,{NULL}},
    {2,0,"declinationrate",0,{NULL}},
    {2,1,"declinationrate",1,{"DeclinationRate"}},
    {2,0,"destinationsideofpier",2,{"Declination","RightAscension"}},
    {2,0,"doesrefraction",0,{NULL}},
    {2,1,"doesrefraction",1,{"DoesRefraction"}},
    {2,0,"equatorialsystem",0,{NULL}},
    {2,1,"findhome",0,{NULL}},
    {2,0,"focallength",0,{NULL}},
    {2,0,"guideratedeclination",0,{NULL}},
    {2,1,"guideratedeclination",1,{"GuideRateDeclination"}},
    {2,0,"guideraterightascension",0,{NULL}},
    {2,1,"guideraterightascension",1,{"GuideRateRightAscension"}},
    {2,0,"ispulseguiding",0,{NULL}},
    {2,1,"moveaxis",2,{"Axis","Rate"}},
    {2,1,"park",0,{NULL}},
    {2,1,"pulseguide",2,{"Direction","Duration"}},
    {2,0,"rightascension",0,{NULL}},
    {2,0,"rightascensionrate",0,{NULL}},
    {2,1,"rightascensionrate",1,{"RightAscensionRate"}},
    {2,1,"setpark",0,{NULL}},
    {2,0,"sideofpier",0,{NULL}},
    {2,1,"sideofpier",1,{"SideOfPier"}},
    {2,0,"siderealtime",0,{NULL}},
    {2,0,"siteelevation",0,{NULL}},
    {2,1,"siteelevation",1,{"SiteElevation"}},
    {2,0,"sitelatitude",0,{NULL}},
    {2,1,"sitelatitude",1,{"SiteLatitude"}},
    {2,0,"sitelongitude",0,{NULL}},
    {2,1,"sitelongitude",1,{"SiteLongitude"}},
    {2,0,"slewing",0,{NULL}},
    {2,0,"slewsettletime",0,{NULL}},
    {2,1,"slewsettletime",1,{"SlewSettleTime"}},
    {2,1,"slewtoaltaz",2,{"Altitude","Azimuth"}},
    {2,1,"slewtoaltazasync",2,{"Altitude","Azimuth"}},
    {2,1,"slewtocoordinates",2,{"Declination","RightAscension"}},
    {2,1,"slewtocoordinatesasync",2,{"Declination","RightAscension"}},
    {2,1,"slewtotarget",0,{NULL}},
    {2,1,"slewtotargetasync",0,{NULL}},
    {2,1,"synctoaltaz",2,{"Altitude","Azimuth"}},
    {2,1,"synctocoordinates",2,{"Declination","RightAscension"}},
    {2,1,"synctotarget",0,{NULL}},
    {2,0,"targetdeclination",0,{NULL}},
    {2,1,"targetdeclination",1,{"TargetDeclination"}},
    {2,0,"targetrightascension",0,{NULL}},
    {2,1,"targetrightascension",1,{"TargetRightAscension"}},
    {2,0,"tracking",0,{NULL}},
    {2,1,"tracking",1,{"Tracking"}},
    {2,0,"trackingrate",0,{NULL}},
    {2,1,"trackingrate",1,{"TrackingRate"}},
    {2,0,"trackingrates",0,{NULL}},
    {2,1,"unpark",0,{NULL}},
    {2,0,"utcdate",0,{NULL}},
    {2,1,"utcdate",1,{"UTCDate"}},
    {4,0,"absolute",0,{NULL}},
    {4,1,"halt",0,{NULL}},
    {4,0,"ismoving",0,{NULL}},
    {4,0,"maxincrement",0,{NULL}},
    {4,0,"maxstep",0,{NULL}},
    {4,1,"move",1,{"Position"}},
    {4,0,"position",0,{NULL}},
    {4,0,"stepsize",0,{NULL}},
    {4,0,"tempcomp",0,{NULL}},
    {4,1,"tempcomp",1,{"TempComp"}},
    {4,0,"tempcompavailable",0,{NULL}},
    {4,0,"temperature",0,{NULL}},
    {8,0,"focusoffsets",0,{NULL}},
    {8,0,"names",0,{NULL}},
    {8,0,"position",0,{NULL}},
    {8,1,"position",1,{"Position"}},
    {15,1,"action",2,{"Action","Parameters"}},
    {15,1,"commandblind",2,{"Command","Raw"}},
    {15,1,"commandbool",2,{"Command","Raw"}},
    {15,1,"commandstring",2,{"Command","Raw"}},
    {15,1,"connect",0,{NULL}},
    {15,0,"connected",0,{NULL}},
    {15,1,"connected",1,{"Connected"}},
    {15,0,"connecting",0,{NULL}},
    {15,0,"description",0,{NULL}},
    {15,0,"devicestate",0,{NULL}},
    {15,1,"disconnect",0,{NULL}},
    {15,0,"driverinfo",0,{NULL}},
    {15,0,"driverversion",0,{NULL}},
    {15,0,"interfaceversion",0,{NULL}},
    {15,0,"name",0,{NULL}},
    {15,0,"supportedactions",0,{NULL}},
};

static int present(const dw_alpaca_request *request,const char *name) {
    for(size_t i=0;i<request->count;++i)
        if(request->put?!strcmp(request->params[i].name,name):
           !strcasecmp(request->params[i].name,name)) return 1;
    return 0;
}
int dw_alpaca_contract(const dw_alpaca_request *request) {
    if(!request || (request->put!=0 && request->put!=1) ||
       !memchr(request->member,0,sizeof(request->member)) ||
       request->count>sizeof(request->params)/sizeof(*request->params)) return -1;
    for(size_t i=0;i<request->count;++i)
        if(!memchr(request->params[i].name,0,sizeof(request->params[i].name))) return -1;
    if(request->device<0) {
        return !request->put && (!strcmp(request->member,"apiversions") ||
            !strcmp(request->member,"description") ||
            !strcmp(request->member,"configureddevices"))?0:-1;
    }
    if(request->number>1 || (request->number && request->device!=DW_CAMERA))return -1;
    unsigned mask;
    switch(request->device) {
    case DW_CAMERA:mask=1;break;
    case DW_TELESCOPE:mask=2;break;
    case DW_FOCUSER:mask=4;break;
    case DW_FILTERWHEEL:mask=8;break;
    default:return -1;
    }
    for(size_t i=0;i<sizeof(contracts)/sizeof(*contracts);++i) {
        const contract *entry=&contracts[i];
        if(!(entry->mask&mask) || entry->put!=request->put ||
           strcmp(entry->member,request->member)) continue;
        for(size_t key=0;key<entry->count;++key)
            if(!present(request,entry->required[key])) return -1;
        return 0;
    }
    return -1;
}
