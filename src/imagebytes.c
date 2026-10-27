/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "alpaca.h"
#include <math.h>
#include <string.h>
#include <strings.h>

static const char *separator(const char *s,const char *end,char delimiter) {
    int quoted=0,escaped=0;
    for(;s<end;++s) {
        if(escaped) {escaped=0;continue;}
        if(quoted && *s=='\\') {escaped=1;continue;}
        if(*s=='"') quoted=!quoted;
        else if(!quoted && *s==delimiter) return s;
    }
    return quoted?NULL:end;
}
static void trim(const char **start,const char **end) {
    while(*start<*end && (**start==' ' || **start=='\t')) ++*start;
    while(*end>*start && ((*end)[-1]==' ' || (*end)[-1]=='\t')) --*end;
}
static int quality(const char *s,const char *end) {
    if(s==end || (*s!='0' && *s!='1')) return -1;
    int whole=*s++-'0',fraction=0,scale=100;
    if(s<end) {
        if(*s++!='.' || end-s>3) return -1;
        while(s<end) {
            if(*s<'0' || *s>'9') return -1;
            fraction+=(*s++-'0')*scale;scale/=10;
        }
    }
    return whole && fraction ? -1 : whole*1000+fraction;
}
int dw_alpaca_image_format(const char *accept) {
    if(!accept || !*accept) return DW_IMAGE_JSON;
    int json=-1,binary=-1,application=-1,wildcard=-1;
    const char *end=accept+strlen(accept),*item=accept;
    while(item<end) {
        const char *next=separator(item,end,',');if(!next) return DW_IMAGE_NOT_ACCEPTABLE;
        const char *stop=next;trim(&item,&stop);
        const char *semi=separator(item,stop,';');if(!semi) return DW_IMAGE_NOT_ACCEPTABLE;
        const char *mime_end=semi;const char *mime=item;trim(&mime,&mime_end);
        int *target=NULL;
        size_t length=(size_t)(mime_end-mime);
        if(length==22 && !strncasecmp(mime,"application/imagebytes",22)) target=&binary;
        else if(length==16 && !strncasecmp(mime,"application/json",16)) target=&json;
        else if(length==13 && !strncasecmp(mime,"application/*",13)) target=&application;
        else if(length==3 && !strncmp(mime,"*/*",3)) target=&wildcard;
        int weight=1000,seen_q=0,unsupported=0;
        while(semi<stop) {
            const char *p=semi+1,*part_end=separator(p,stop,';');
            if(!part_end) return DW_IMAGE_NOT_ACCEPTABLE;
            const char *part_stop=part_end;trim(&p,&part_stop);
            const char *eq=memchr(p,'=',(size_t)(part_stop-p));
            if(!eq) {if(!seen_q) unsupported=1;semi=part_end;continue;}
            const char *key_end=eq,*val=eq+1;trim(&p,&key_end);trim(&val,&part_stop);
            if(key_end-p==1 && (*p=='q' || *p=='Q')) {
                if(seen_q++) {unsupported=1;break;}
                weight=quality(val,part_stop);if(weight<0) {unsupported=1;break;}
            } else if(!seen_q) unsupported=1; /* unknown representation parameter */
            semi=part_end;
        }
        if(target && !unsupported && weight>*target) *target=weight;
        item=next<end?next+1:end;
    }
    if(json<0) json=application>=0?application:wildcard;
    if(binary>0 && binary>=json) return DW_IMAGE_BYTES;
    return json>0?DW_IMAGE_JSON:DW_IMAGE_NOT_ACCEPTABLE;
}
static int valid_image(const dw_sim_image *i) {
    if(i && i->frame) {
        return i->width>0 && i->height>0 && i->start_x>=0 && i->start_y>=0 &&
            i->bin_x==1 && i->bin_y==1 &&
            (int64_t)i->start_x+i->width<=dw_image_frame_width(i->frame) &&
            (int64_t)i->start_y+i->height<=dw_image_frame_height(i->frame) &&
            isfinite(i->duration) && i->duration>0;
    }
    return i && i->width>0 && i->width<=1920 && i->height>0 && i->height<=1080 &&
        i->start_x>=0 && i->start_y>=0 && i->bin_x>=1 && i->bin_x<=2 && i->bin_y>=1 && i->bin_y<=2 &&
        ((int64_t)i->start_x+i->width)*i->bin_x<=1920 &&
        ((int64_t)i->start_y+i->height)*i->bin_y<=1080 &&
        i->gain>=0 && i->gain<=600 && (i->light==0 || i->light==1) &&
        isfinite(i->duration) && i->duration>=0 && i->duration<=3600;
}
static void little32(uint8_t *p,uint32_t value) {
    for(unsigned j=0;j<4;++j) p[j]=(uint8_t)(value>>(8*j));
}
int dw_imagebytes_header(const dw_alpaca_reply *r,uint8_t header[44],size_t *body_size) {
    if(!r || !header || !body_size) return -1;
    uint32_t fields[11]={1,(uint32_t)r->error,r->client_transaction,r->transaction,44,0,0,0,0,0,0};
    size_t size;
    if(r->error) {
        size=strnlen(r->message,sizeof(r->message));if(size==sizeof(r->message)) return -1;
    } else {
        if(!r->image || !valid_image(&r->snapshot)) return -1;
        size=(size_t)r->snapshot.width*r->snapshot.height*2;
        fields[5]=2; /* source Alpaca ImageArray is Int32 */
        fields[6]=8; /* transmitted samples are UInt16 */
        fields[7]=2;fields[8]=(uint32_t)r->snapshot.width;fields[9]=(uint32_t)r->snapshot.height;
    }
    for(unsigned i=0;i<11;++i) little32(header+i*4,fields[i]);
    *body_size=DW_IMAGEBYTES_HEADER_SIZE+size;return 0;
}
size_t dw_imagebytes_pixels(const dw_sim_image *image,size_t first,uint8_t *out,size_t capacity) {
    if(!out || capacity<2 || !valid_image(image)) return 0;
    size_t total=(size_t)image->width*image->height;if(first>=total) return 0;
    size_t count=capacity/2;if(count>total-first) count=total-first;
    for(size_t j=0;j<count;++j) {
        size_t index=first+j;
        unsigned sample=dw_image_sample(image,(int)(index/(size_t)image->height),(int)(index%(size_t)image->height));
        out[j*2]=(uint8_t)sample;out[j*2+1]=(uint8_t)(sample>>8);
    }
    return count*2;
}
