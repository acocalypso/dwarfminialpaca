/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "alpaca.h"
#include "controller.h"
#include "alpaca_contract.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct {dw_controller *controller;int done;} native_server;
typedef struct {native_server *server;int fd;} native_client;
static uint64_t io_milliseconds(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t) || t.tv_sec<0)return UINT64_MAX;
    return (uint64_t)t.tv_sec*1000+(unsigned long)t.tv_nsec/1000000;
}
static uint64_t io_deadline(unsigned milliseconds) {
    uint64_t start=io_milliseconds();
    return start>UINT64_MAX-milliseconds?0:start+milliseconds;
}
static int send_all(int fd,const void *data,size_t n,uint64_t deadline) {
    const char *p=data;uint64_t idle=io_deadline(5000);
    while(n) {
        uint64_t now=io_milliseconds(),end=idle<deadline?idle:deadline;
        if(now==UINT64_MAX || now>=end) {errno=ETIMEDOUT;return -1;}
        ssize_t k=send(fd,p,n,MSG_DONTWAIT);
        if(k<0 && errno==EINTR)continue;
        if(k<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) {
            struct pollfd output={.fd=fd,.events=POLLOUT};
            int ready=poll(&output,1,(int)(end-now));
            if(ready<0 && errno==EINTR)continue;
            if(ready<=0) {if(!ready)errno=ETIMEDOUT;return -1;}
            continue;
        }
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;idle=io_deadline(5000);
    }
    return 0;
}
/* A socket's per-recv timeout resets whenever a byte arrives. Bound the entire
 * header/body admission instead, so dribbling input cannot retain a worker. */
static int read_exact(int fd,void *data,size_t n,uint64_t deadline) {
    char *p=data;
    while(n) {
        uint64_t now=io_milliseconds();
        if(now==UINT64_MAX || now>=deadline) {errno=ETIMEDOUT;return -1;}
        ssize_t k=recv(fd,p,n,MSG_DONTWAIT);
        if(k<0 && errno==EINTR)continue;
        if(k<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) {
            struct pollfd input={.fd=fd,.events=POLLIN};
            int ready=poll(&input,1,(int)(deadline-now));
            if(ready<0 && errno==EINTR)continue;
            if(ready<=0) {if(!ready)errno=ETIMEDOUT;return -1;}
            continue;
        }
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
static int hex(char c) {if(c>='0'&&c<='9') return c-'0';c=(char)tolower((unsigned char)c);return c>='a'&&c<='f'?c-'a'+10:-1;}
static int decode(char *out,size_t cap,const char *input,size_t n) {
    size_t at=0;
    for(size_t i=0;i<n;++i) {
        unsigned char c=(unsigned char)input[i];
        if(c=='%') {
            if(i+2>=n || hex(input[i+1])<0 || hex(input[i+2])<0) return -1;
            c=(unsigned char)(hex(input[i+1])*16+hex(input[i+2]));i+=2;
        } else if(c=='+') c=' ';
        if(c<32 || c==127 || at+1>=cap) return -1;
        out[at++]=(char)c;
    }
    out[at]=0;return 0;
}
static int form(dw_alpaca_request *q,const char *input) {
    while(*input) {
        const char *end=strchr(input,'&');if(!end) end=input+strlen(input);
        const char *eq=memchr(input,'=',(size_t)(end-input));
        if(!eq || eq==input || q->count>=32) return -1;
        dw_alpaca_param *p=&q->params[q->count];
        if(decode(p->name,sizeof(p->name),input,(size_t)(eq-input)) ||
           decode(p->value,sizeof(p->value),eq+1,(size_t)(end-eq-1))) return -1;
        for(size_t i=0;i<q->count;++i) if(!strcasecmp(p->name,q->params[i].name)) return -1;
        ++q->count;input=*end?end+1:end;
    }
    return 0;
}
static int request(int fd,dw_alpaca_request *q,int *format) {
    char header[8192],body[4097];size_t used=0;
    char accept[1024]={0};size_t accept_used=0;int seen_accept=0;
    memset(q,0,sizeof(*q));*format=DW_IMAGE_JSON;
    uint64_t deadline=io_deadline(5000);if(!deadline)return -1;
    uint64_t first=io_deadline(1000);
    while(used<sizeof(header)-1) {
        if(read_exact(fd,header+used,1,used?deadline:first) || !header[used]) return -1;
        ++used;if(used>=4 && !memcmp(header+used-4,"\r\n\r\n",4)) break;
    }
    if(used<4 || memcmp(header+used-4,"\r\n\r\n",4)) return -1;
    header[used]=0;
    char *save,*line=strtok_r(header,"\r\n",&save),method[8],path[512],version[16],extra;
    if(!line || sscanf(line,"%7s %511s %15s %c",method,path,version,&extra)!=3 ||
       strcmp(version,"HTTP/1.1") || (strcmp(method,"GET") && strcmp(method,"PUT"))) return -1;
    q->put=!strcmp(method,"PUT");
    size_t length=0;int seen_length=0,content_type=0,host=0;
    while((line=strtok_r(NULL,"\r\n",&save))) {
        char *colon=strchr(line,':');if(!colon) return -1;*colon++=0;
        while(*colon==' ' || *colon=='\t') ++colon;
        char *tail=colon+strlen(colon);while(tail>colon && (tail[-1]==' '||tail[-1]=='\t')) *--tail=0;
        if(!strcasecmp(line,"Host")) {if(host++ || !*colon) return -1;}
        else if(!strcasecmp(line,"Accept")) {
            size_t n=strlen(colon),comma=seen_accept?1:0;
            if(n+comma>=sizeof(accept)-accept_used) return -1;
            if(comma) accept[accept_used++]=',';
            memcpy(accept+accept_used,colon,n+1);accept_used+=n;seen_accept=1;
        }
        else if(!strcasecmp(line,"Content-Length")) {
            if(seen_length++ || !*colon) return -1;
            for(const char *p=colon;*p;++p) if(!isdigit((unsigned char)*p)) return -1;
            errno=0;unsigned long n=strtoul(colon,NULL,10);if(errno || n>4096) return -1;length=(size_t)n;
        } else if(!strcasecmp(line,"Transfer-Encoding")) return -1;
        else if(!strcasecmp(line,"Content-Type")) {
            const char *type="application/x-www-form-urlencoded";size_t n=strlen(type);
            content_type=!strncasecmp(colon,type,n) && (!colon[n] || colon[n]==';');
        }
    }
    if(!host || (q->put && (!seen_length || !content_type))) return -1;
    if(!q->put && length) return -1;
    if(length && read_exact(fd,body,length,deadline)) return -1;
    if(memchr(body,0,length)) return -1;
    body[length]=0;
    char *query=strchr(path,'?');if(query) *query++=0;
    if(q->put && query && *query) return -1; /* PUT parameters belong in the body */
    if(form(q,q->put?body:query?query:"")) return -1;
    if(!strcmp(path,"/management/apiversions")) {q->device=-1;strcpy(q->member,"apiversions");}
    else if(!strcmp(path,"/management/v1/description")) {q->device=-1;strcpy(q->member,"description");}
    else if(!strcmp(path,"/management/v1/configureddevices")) {q->device=-1;strcpy(q->member,"configureddevices");}
    else {
        char device[32];unsigned number;
        if(sscanf(path,"/api/v1/%31[^/]/%u/%63[a-z]%c",device,&number,q->member,&extra)!=3 ||
           number>1 || (number && strcmp(device,"camera"))) return -1;
        /* Reject noncanonical /00/ and signs as well as extra URL segments. */
        char canonical[160];snprintf(canonical,sizeof(canonical),"/api/v1/%s/%u/%s",device,number,q->member);
        if(strcmp(canonical,path)) return -1;
        q->number=number;
        if(!strcmp(device,"camera")) q->device=DW_CAMERA;
        else if(!strcmp(device,"telescope")) q->device=DW_TELESCOPE;
        else if(!strcmp(device,"focuser")) q->device=DW_FOCUSER;
        else if(!strcmp(device,"filterwheel")) q->device=DW_FILTERWHEEL;
        else return -1;
    }
    if(!q->put && q->device==DW_CAMERA && !strcmp(q->member,"imagearray"))
        *format=dw_alpaca_image_format(seen_accept?accept:NULL);
    return dw_alpaca_contract(q);
}
typedef struct {int fd,error;size_t used;uint64_t deadline;char data[8192];} stream;
static void flush(stream *s) {
    if(!s->used || s->error) return;
    char header[32];int n=snprintf(header,sizeof(header),"%zx\r\n",s->used);
    if(send_all(s->fd,header,(size_t)n,s->deadline)||send_all(s->fd,s->data,s->used,s->deadline)||send_all(s->fd,"\r\n",2,s->deadline)) s->error=1;
    s->used=0;
}
static void text_stream(stream *s,const char *text) {
    while(*text && !s->error) {if(s->used==sizeof(s->data)) flush(s);s->data[s->used++]=*text++;}
}
static void unsigned_stream(stream *s,unsigned value) {
    char digits[16];unsigned n=0;do{digits[n++]=(char)('0'+value%10);value/=10;}while(value);
    while(n && !s->error) {if(s->used==sizeof(s->data)) flush(s);s->data[s->used++]=digits[--n];}
}
static void binary_reply(int fd,const dw_alpaca_reply *r,uint64_t deadline) {
    uint8_t metadata[DW_IMAGEBYTES_HEADER_SIZE],pixels[8192];size_t body_size;
    if(dw_imagebytes_header(r,metadata,&body_size)) {
        const char *failure="HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)send_all(fd,failure,strlen(failure),deadline);return;
    }
    char header[256];int n=snprintf(header,sizeof(header),
        "HTTP/1.1 200 OK\r\nContent-Type: application/imagebytes\r\nContent-Length: %zu\r\nVary: Accept\r\nConnection: close\r\n\r\n",body_size);
    if(send_all(fd,header,(size_t)n,deadline)||send_all(fd,metadata,sizeof(metadata),deadline)) return;
    if(r->error) {(void)send_all(fd,r->message,body_size-DW_IMAGEBYTES_HEADER_SIZE,deadline);return;}
    size_t first=0,total=(size_t)r->snapshot.width*r->snapshot.height;
    while(first<total) {
        size_t count=dw_imagebytes_pixels(&r->snapshot,first,pixels,sizeof(pixels));
        if(!count || send_all(fd,pixels,count,deadline)) return;
        first+=count/2;
    }
}
static void reply(int fd,const dw_alpaca_reply *r,int format) {
    char json[4608],header[256];int n;uint64_t deadline=io_deadline(30000);
    if(format==DW_IMAGE_BYTES) {binary_reply(fd,r,deadline);return;}
    if(r->image && !r->error) {
        const char *head="HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\nVary: Accept\r\nConnection: close\r\n\r\n";
        if(send_all(fd,head,strlen(head),deadline)) return;
        stream out={.fd=fd,.deadline=deadline};
        snprintf(json,sizeof(json),"{\"ClientTransactionID\":%u,\"ServerTransactionID\":%u,\"ErrorNumber\":0,\"ErrorMessage\":\"\",\"Type\":2,\"Rank\":2,\"Value\":[",r->client_transaction,r->transaction);
        text_stream(&out,json);
        /* Alpaca's outer image dimension is X; each column contains Y values. */
        for(int x=0;x<r->snapshot.width && !out.error;++x) {
            if(x) text_stream(&out,",");
            text_stream(&out,"[");
            for(int y=0;y<r->snapshot.height && !out.error;++y) {
                if(y) text_stream(&out,",");
                unsigned_stream(&out,dw_image_sample(&r->snapshot,x,y));
            }
            text_stream(&out,"]");
        }
        text_stream(&out,"]}");flush(&out);if(!out.error) (void)send_all(fd,"0\r\n\r\n",5,deadline);
        return;
    }
    n=snprintf(json,sizeof(json),"{\"ClientTransactionID\":%u,\"ServerTransactionID\":%u,\"ErrorNumber\":%d,\"ErrorMessage\":\"%s\"%s%s}",
        r->client_transaction,r->transaction,r->error,r->message,r->has_value?",\"Value\":" : "",r->has_value?r->value:"");
    if(n<0 || (size_t)n>=sizeof(json)) return;
    int hn=snprintf(header,sizeof(header),"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nVary: Accept\r\nConnection: close\r\n\r\n",n);
    if(!send_all(fd,header,(size_t)hn,deadline)) (void)send_all(fd,json,(size_t)n,deadline);
}
static void *worker(void *arg) {
    native_client *c=arg;dw_alpaca_request q;dw_alpaca_reply r;int format;
    if(request(c->fd,&q,&format)) {
        const char *bad="HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)send_all(c->fd,bad,strlen(bad),io_deadline(30000));
    } else if(format==DW_IMAGE_NOT_ACCEPTABLE) {
        const char *unacceptable="HTTP/1.1 406 Not Acceptable\r\nVary: Accept\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)send_all(c->fd,unacceptable,strlen(unacceptable),io_deadline(30000));
    } else {
        dw_controller_alpaca(c->server->controller,&q,&r);
        reply(c->fd,&r,format);
        dw_alpaca_reply_release(&r);
    }
    shutdown(c->fd,SHUT_WR);close(c->fd);
    int done=c->server->done;
    free(c);
    while(write(done,".",1)<0 && errno==EINTR) {}
    return NULL;
}
static void unavailable(int fd) {
    static const char response[]="HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    (void)send(fd,response,sizeof(response)-1,MSG_DONTWAIT);
    shutdown(fd,SHUT_WR);
    close(fd);
}
static int listener(const char *address,unsigned port,int type) {
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons((uint16_t)port)};
    if(inet_pton(AF_INET,address,&addr.sin_addr)!=1) {errno=EINVAL;return -1;}
    int fd=socket(AF_INET,type,0);if(fd<0) return -1;
    int reuse=1;if(type==SOCK_STREAM) setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse));
    if(bind(fd,(struct sockaddr *)&addr,sizeof(addr)) || (type==SOCK_STREAM && listen(fd,32))) {close(fd);return -1;}
    return fd;
}
int dw_alpaca_serve(const char *address,unsigned port,unsigned discovery_port,dw_controller *controller) {
    enum { MAX_CLIENTS=8 };
    signal(SIGPIPE,SIG_IGN);
    int tcp=listener(address,port,SOCK_STREAM);if(tcp<0) return -1;
    int udp=discovery_port?listener(address,discovery_port,SOCK_DGRAM):-1;
    if(discovery_port && udp<0) {close(tcp);return -1;}
    dw_native initial;dw_controller_snapshot(controller,&initial);
    fprintf(stderr,"Native Alpaca %s on %s:%u; discovery=%u; backend=%s\n",DW_VERSION,address,port,discovery_port,initial.backend==DW_BACKEND_SIMULATED?"SIMULATED":"UNAVAILABLE");
    int done[2];
    if(pipe(done))goto cleanup;
    native_server s={.controller=controller,.done=done[1]};
    pthread_attr_t attr;
    if(pthread_attr_init(&attr))goto close_pipe;
    if(pthread_attr_setstacksize(&attr,256*1024) ||
       pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED))goto destroy_attr;
    /* Only the listener counts slots. Each worker returns one byte after
     * its last use of s. At most MAX_CLIENTS bytes can be outstanding. */
    unsigned clients=0;
    struct pollfd fds[3]={{tcp,POLLIN,0},{udp,POLLIN,0},{done[0],POLLIN,0}};
    for(;;) {
        fds[0].fd=clients<MAX_CLIENTS?tcp:-1;
        int status=poll(fds,3,-1);if(status<0) {if(errno==EINTR) continue;break;}
        if(fds[2].revents&POLLIN) {
            char completed[MAX_CLIENTS];
            ssize_t n=read(done[0],completed,sizeof(completed));
            if(n>0)clients-=(unsigned)n;
        }
        if(fds[1].revents&POLLIN) {
            char buf[64];struct sockaddr_in peer;socklen_t len=sizeof(peer);
            ssize_t n=recvfrom(udp,buf,sizeof(buf),0,(struct sockaddr *)&peer,&len);
            if(n==16 && !memcmp(buf,"alpacadiscovery1",16)) {
                char answer[64];int count=snprintf(answer,sizeof(answer),"{\"AlpacaPort\":%u}",port);
                (void)sendto(udp,answer,(size_t)count,0,(struct sockaddr *)&peer,len);
            }
        }
        if(!(fds[0].revents&POLLIN)) continue;
        int fd=accept(tcp,NULL,NULL);if(fd<0) continue;
        /* Bound queued output on the memory-limited Mini. Linux accounts twice
         * this requested value; avoid multi-megabyte autotuned queues per client. */
        int send_buffer=64*1024;
        if(setsockopt(fd,SOL_SOCKET,SO_SNDBUF,&send_buffer,sizeof(send_buffer))) {unavailable(fd);continue;}
        native_client *c=malloc(sizeof(*c));if(!c) {unavailable(fd);continue;}
        *c=(native_client){&s,fd};
        pthread_t thread;
        if(pthread_create(&thread,&attr,worker,c)) {free(c);unavailable(fd);continue;}
        ++clients;
    }
    while(clients) {
        char byte;
        if(read(done[0],&byte,1)==1)--clients;
    }
destroy_attr:
    pthread_attr_destroy(&attr);
close_pipe:
    close(done[0]);close(done[1]);
cleanup:
    close(tcp);if(udp>=0)close(udp);
    return -1;
}
int dw_alpaca_server(const char *address,unsigned port,unsigned discovery_port,dw_backend backend) {
    dw_controller controller;if(dw_controller_init(&controller,backend)) return -1;
    int status=dw_alpaca_serve(address,port,discovery_port,&controller);
    dw_controller_destroy(&controller);return status;
}
