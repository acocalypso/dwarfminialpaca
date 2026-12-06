/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Local setup UI. Queues a config; only the independent network owner applies it. */
#include <arpa/inet.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "wifi_setup_page.h"
static volatile sig_atomic_t stopped;
/* Started by the independent management service. Without a running mode
 * controller (unsupported or unverified firmware), state-changing requests are refused. */
static int managed;
static void stop(int sig) {(void)sig;stopped=1;}
static long long now(void) {struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return -1;return (long long)t.tv_sec*1000+t.tv_nsec/1000000;}
static int transfer(int fd,void *bytes,size_t n,int writing,long long deadline) {
    char *p=bytes;
    while(n && !stopped) {
        long long remaining=deadline-now();if(remaining<=0 || remaining>10000)return -1;
        struct pollfd event={fd,writing?POLLOUT:POLLIN,0};int ready=poll(&event,1,(int)remaining);
        if(ready<0 && errno==EINTR)continue;
        if(ready<=0)return -1;
        ssize_t count=writing?send(fd,p,n,MSG_NOSIGNAL|MSG_DONTWAIT):recv(fd,p,n,MSG_DONTWAIT);
        if(count<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK))continue;
        if(count<=0)return -1;
        p+=count;n-=(size_t)count;
    }
    return n?-1:0;
}
static void reply(int fd,int status,const char *type,const char *body) {
    char h[512];int n=snprintf(h,sizeof h,"HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",status,status==200?"OK":status==202?"Accepted":"Error",type,strlen(body));
    long long deadline=now()+5000;
    if(!transfer(fd,h,(size_t)n,1,deadline))(void)transfer(fd,(void *)body,strlen(body),1,deadline);
}
static int hex(char c) {if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;return -1;}
static int decode(char *out,size_t cap,const char *p,size_t n) {
    size_t at=0;
    for(size_t i=0;i<n;++i) {
        unsigned char c=(unsigned char)p[i];
        if(c=='%') {if(i+2>=n || hex(p[i+1])<0 || hex(p[i+2])<0)return -1;c=(unsigned char)(hex(p[i+1])*16+hex(p[i+2]));i+=2;}
        else if(c=='+')c=' ';
        if(c<32 || c==127 || at+1>=cap)return -1;
        out[at++]=(char)c;
    }
    out[at]=0;return 0;
}
/* wpa_cli scan_results escapes arbitrary SSID bytes rather than shell quoting. */
static int scan_ssid(const char *text,unsigned char out[32]) {
    unsigned n=0;
    for(size_t i=0;text[i] && text[i]!='\r' && text[i]!='\n';++i) {
        unsigned char c=(unsigned char)text[i];
        if(c=='\\') {
            ++i;if(!text[i])return -1;
            if(text[i]=='x') {if(!text[i+1] || !text[i+2] || hex(text[i+1])<0 || hex(text[i+2])<0)return -1;c=(unsigned char)(hex(text[i+1])*16+hex(text[i+2]));i+=2;}
            else if(text[i]=='\\' || text[i]=='"')c=(unsigned char)text[i];
            else return -1;
        }
        if(n==32 || c<32 || c==127)return -1;
        out[n++]=c;
    }
    return (int)n;
}
static void scan_reply(int fd) {
    char json[16384];size_t used=0;char state[32]="idle",line[512];
    FILE *f=fopen("scan-status","r");if(f) {if(fgets(line,sizeof line,f)) {
        line[strcspn(line,"\r\n")]=0;
        if(!strcmp(line,"scanning") || !strcmp(line,"ready") || !strcmp(line,"failed"))strcpy(state,line);
    }fclose(f);}
    if(!access("scan.request",F_OK))strcpy(state,"scanning");
    used=(size_t)snprintf(json,sizeof json,"{\"state\":\"%s\",\"networks\":[",state);
    unsigned count=0;f=!strcmp(state,"ready")?fopen("scan-results","r"):NULL;
    if(f) {
        for(unsigned rows=0;rows<256 && count<64 && fgets(line,sizeof line,f);++rows) {
            char *parts[5];parts[0]=line;int valid=1;
            for(unsigned i=1;i<5;++i) {char *p=strchr(parts[i-1],'\t');if(!p) {valid=0;break;}*p=0;parts[i]=p+1;}
            if(!valid)continue;
            char *end;long signal=strtol(parts[2],&end,10);if(*end || signal< -200 || signal>0)continue;
            unsigned char bytes[32];int n=scan_ssid(parts[4],bytes);if(n<=0)continue;
            const char *security=strstr(parts[3],"PSK")?"password":
                (strstr(parts[3],"WPA") || strstr(parts[3],"RSN") || strstr(parts[3],"WEP") || strstr(parts[3],"SAE") || strstr(parts[3],"OWE"))?"unsupported":"open";
            if(used+200>=sizeof json)break;
            used+=(size_t)snprintf(json+used,sizeof json-used,"%s{\"ssid_hex\":\"",count?",":"");
            for(int i=0;i<n;++i)used+=(size_t)snprintf(json+used,sizeof json-used,"%02x",bytes[i]);
            used+=(size_t)snprintf(json+used,sizeof json-used,"\",\"signal_dbm\":%ld,\"security\":\"%s\"}",signal,security);++count;
        }fclose(f);
    }
    snprintf(json+used,sizeof json-used,"]}\n");reply(fd,200,"application/json",json);
}
static void status_text(char *out,size_t n) {
    int fd=open("join-status",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);char text[64]={0};ssize_t count=0;
    if(fd>=0) {count=read(fd,text,sizeof text-1);close(fd);}
    const char *states[]={"pending","connecting","connected","failed","rollback_failed"};const char *value="idle";
    if(count>0) {text[strcspn(text,"\r\n")]=0;for(unsigned i=0;i<sizeof states/sizeof *states;++i)if(!strcmp(text,states[i]))value=states[i];}
    snprintf(out,n,"%s",value);
}
static void mode_value(const char *path,const char *const *allowed,size_t count,const char *fallback,char *out,size_t size) {
    char raw[64]={0};int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd>=0) {ssize_t n=read(fd,raw,sizeof raw-1);close(fd);if(n<0)raw[0]=0;}
    raw[strcspn(raw,"\r\n")]=0;const char *value=fallback;
    for(size_t i=0;i<count;++i)if(!strcmp(raw,allowed[i]))value=allowed[i];
    snprintf(out,size,"%s",value);
}
static int controller_available(void) {
    unsigned long pid;unsigned long long born;char extra;
    int fd=open("controller.pid",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);if(fd<0)return 0;
    FILE *f=fdopen(fd,"r");if(!f) {close(fd);return 0;}
    int valid=fscanf(f,"%lu %llu %c",&pid,&born,&extra)==2;fclose(f);
    if(!valid || pid<=1 || pid>INT_MAX || !born)return 0;
    char path[64],line[2048];snprintf(path,sizeof path,"/proc/%lu/stat",pid);
    f=fopen(path,"r");if(!f)return 0;valid=fgets(line,sizeof line,f)!=NULL;fclose(f);if(!valid)return 0;
    char *p=strrchr(line,')');if(!p || p[1]!=' ')return 0;p+=2;
    char *save=NULL,*part=strtok_r(p," ",&save);unsigned field=3;
    if(!part || *part=='Z')return 0;
    while(part && field<22) {part=strtok_r(NULL," ",&save);++field;}
    if(!part)return 0;
    char *end;errno=0;unsigned long long start=strtoull(part,&end,10);
    return !errno && end!=part && !*end && start==born;
}
static void network_detail(char out[96]) {
    strcpy(out,"none");
    int fd=open("network.error",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return;
    char raw[96]={0};ssize_t n=read(fd,raw,sizeof raw-1);close(fd);
    if(n<=0 || n==(ssize_t)sizeof raw-1)return;
    raw[strcspn(raw,"\r\n")]=0;
    if(!*raw)return;
    for(const char *p=raw;*p;++p)if(!((*p>='a' && *p<='z') || *p=='_'))return;
    strcpy(out,raw);
}
/* Management-service status: fixed keys, restricted value characters. Nothing
 * from configuration files, credentials or network settings is ever included. */
static const char *const diagnostic_keys[]={"firmware","detected","level","kit_baseline","release","bundle","compat",
    "alpaca_enabled","alpaca_allowed","hook","controller","owner","integrity","action","bilbo_md5","checked"};
#define DIAGNOSTIC_COUNT (sizeof diagnostic_keys/sizeof *diagnostic_keys)
static int diagnostic_value_ok(const char *v) {
    if(strlen(v)>64)return 0;
    for(const char *p=v;*p;++p)if(!((*p>='a' && *p<='z') || (*p>='A' && *p<='Z') || (*p>='0' && *p<='9') || strchr("._,:-",*p)))return 0;
    return 1;
}
/* Returns 1 when a well-formed status file was read. */
static int diagnostics_read(char values[][72]) {
    for(size_t i=0;i<DIAGNOSTIC_COUNT;++i)values[i][0]=0;
    int fd=open("diagnostics",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);if(fd<0)return 0;
    char text[2048];ssize_t n=read(fd,text,sizeof text-1);close(fd);
    if(n<=0 || n==(ssize_t)sizeof text-1)return 0;
    text[n]=0;int schema=0;char *save=NULL;
    for(char *line=strtok_r(text,"\n",&save);line;line=strtok_r(NULL,"\n",&save)) {
        char *eq=strchr(line,'=');if(!eq)continue;
        *eq=0;const char *value=eq+1;
        if(!strcmp(line,"schema")) {schema=!strcmp(value,"1");continue;}
        if(!diagnostic_value_ok(value))continue;
        for(size_t i=0;i<DIAGNOSTIC_COUNT;++i)if(!strcmp(line,diagnostic_keys[i]))snprintf(values[i],72,"%s",value);
    }
    return schema;
}
static const char *diagnostic(char values[][72],const char *key) {
    for(size_t i=0;i<DIAGNOSTIC_COUNT;++i)if(!strcmp(key,diagnostic_keys[i]))return values[i];
    return "";
}
/* Alpaca needs the controller's rendered permission and, when managed, the
 * management service's current compatibility verdict. Both must agree. */
static int alpaca_permitted(void) {
    const char *const booleans[]={"true","false"};char enabled[8];
    mode_value("alpaca.enabled",booleans,2,"false",enabled,sizeof enabled);
    if(strcmp(enabled,"true"))return 0;
    if(!managed)return 1;
    char values[DIAGNOSTIC_COUNT][72];
    return diagnostics_read(values) && !strcmp(diagnostic(values,"alpaca_allowed"),"yes");
}
static void diagnostics_reply(int fd) {
    char values[DIAGNOSTIC_COUNT][72],json[2048];
    int ok=diagnostics_read(values);
    size_t used=(size_t)snprintf(json,sizeof json,"{\"available\":%s,\"managed\":%s,\"controller_available\":%s",
        ok?"true":"false",managed?"true":"false",controller_available()?"true":"false");
    for(size_t i=0;i<DIAGNOSTIC_COUNT && used<sizeof json;++i)
        used+=(size_t)snprintf(json+used,sizeof json-used,",\"%s\":\"%s\"",diagnostic_keys[i],values[i]);
    if(used<sizeof json)snprintf(json+used,sizeof json-used,"}\n");
    reply(fd,200,"application/json",json);
}
static void mode_reply(int fd) {
    const char *const modes[]={"stock","alpaca","none","unknown"};
    const char *const states[]={"ready","switching","error","starting","stopped"};
    const char *const errors[]={"none","stop_failed","network_failed","start_failed","identity_failed","recovery_failed"};
    const char *const geometries[]={"altaz","eq-north","eq-south"},*const booleans[]={"true","false"};
    char actual[16],state[16],error[32],geometry[16],configured[8],detail[96],json[576];
    mode_value("mode.actual",modes,4,"unknown",actual,sizeof actual);
    mode_value("mode.state",states,5,"stopped",state,sizeof state);
    mode_value("mode.error",errors,6,"none",error,sizeof error);
    mode_value("mount.geometry",geometries,3,"altaz",geometry,sizeof geometry);
    mode_value("mount.available",booleans,2,"false",configured,sizeof configured);
    network_detail(detail);
    snprintf(json,sizeof json,"{\"available\":%s,\"pending\":%s,\"actual\":\"%s\",\"state\":\"%s\",\"error\":\"%s\",\"network_detail\":\"%s\",\"mount_geometry\":\"%s\",\"mount_configured\":%s,\"alpaca_allowed\":%s}\n",controller_available()?"true":"false",!access("mode.request",F_OK)?"true":"false",actual,state,error,detail,geometry,configured,alpaca_permitted()?"true":"false");
    reply(fd,200,"application/json",json);
}
/* Fixed read-only support data. Hex preserves exact bytes without JSON escaping;
 * configuration contents and daemon command lines are deliberately excluded. */
static void bytes_hex(char *out,const unsigned char *data,size_t n) {
    static const char digits[]="0123456789abcdef";
    for(size_t i=0;i<n;++i) {out[2*i]=digits[data[i]>>4];out[2*i+1]=digits[data[i]&15];}
    out[2*n]=0;
}
static void file_hex(const char *path,char out[1025]) {
    unsigned char data[512];out[0]=0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);if(fd<0)return;
    ssize_t n=read(fd,data,sizeof data);close(fd);
    if(n>0)bytes_hex(out,data,(size_t)n);
}
static void network_diagnostics(int fd) {
    char server[1025],record[1025],json[24576],boot[1025];
    file_hex("/tmp/openmini-network/server.pid",server);
    file_hex("/tmp/openmini-network/dhcp.pid",record);
    file_hex("/proc/sys/kernel/random/boot_id",boot);
    size_t used=(size_t)snprintf(json,sizeof json,"{\"boot_id_hex\":\"%s\",\"server_pid_hex\":\"%s\",\"dhcp_record_hex\":\"%s\",\"processes\":[",boot,server,record);
    DIR *dir=opendir("/proc");struct dirent *entry;unsigned count=0;
    while(dir && (entry=readdir(dir)) && count<16) {
        if(!*entry->d_name || strspn(entry->d_name,"0123456789")!=strlen(entry->d_name))continue;
        char path[320],name[32]={0};
        snprintf(path,sizeof path,"/proc/%s/comm",entry->d_name);
        int input=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);if(input<0)continue;
        ssize_t n=read(input,name,sizeof name-1);close(input);
        if(n<=0 || strcmp(name,"udhcpd\n"))continue;
        char stat[1025],exe[1025];unsigned char target[512];
        snprintf(path,sizeof path,"/proc/%s/stat",entry->d_name);file_hex(path,stat);
        snprintf(path,sizeof path,"/proc/%s/exe",entry->d_name);
        n=readlink(path,(char *)target,sizeof target);exe[0]=0;if(n>0)bytes_hex(exe,target,(size_t)n);
        if(used+2300>=sizeof json)break;
        used+=(size_t)snprintf(json+used,sizeof json-used,"%s{\"pid\":%lu,\"stat_hex\":\"%s\",\"exe_hex\":\"%s\"}",count?",":"",strtoul(entry->d_name,NULL,10),stat,exe);++count;
    }
    if(dir)closedir(dir);
    snprintf(json+used,sizeof json-used,"]}\n");reply(fd,200,"application/json",json);
}
static int queue_mode(const char *body,const char *token) {
    char supplied[65]="",mode[16]="",idle[8]="",geometry[16]="";unsigned seen=0;
    while(*body) {
        const char *end=strchr(body,'&');if(!end)end=body+strlen(body);
        const char *eq=memchr(body,'=',(size_t)(end-body));if(!eq)return 400;
        char key[16];if(decode(key,sizeof key,body,(size_t)(eq-body)))return 400;
        unsigned bit;char *out;size_t cap;
        if(!strcmp(key,"token")) {bit=1;out=supplied;cap=sizeof supplied;}
        else if(!strcmp(key,"mode")) {bit=2;out=mode;cap=sizeof mode;}
        else if(!strcmp(key,"idle")) {bit=4;out=idle;cap=sizeof idle;}
        else if(!strcmp(key,"geometry")) {bit=8;out=geometry;cap=sizeof geometry;}else return 400;
        if((seen&bit) || decode(out,cap,eq+1,(size_t)(end-eq-1)))return 400;
        seen|=bit;body=*end?end+1:end;
    }
    if(strcmp(supplied,token))return 403;
    if(strcmp(mode,"stock") && strcmp(mode,"alpaca"))return 400;
    if(*geometry && (strcmp(mode,"alpaca") || (strcmp(geometry,"altaz") && strcmp(geometry,"eq-north") && strcmp(geometry,"eq-south"))))return 400;
    if(*idle && strcmp(idle,"true"))return 400;
    if(!controller_available())return 503;
    if(!strcmp(mode,"alpaca") && !alpaca_permitted())return 409;
    const char *const modes[]={"stock","alpaca","none","unknown"};char actual[16];
    mode_value("mode.actual",modes,4,"unknown",actual,sizeof actual);
    if(*geometry) {
        const char *const booleans[]={"true","false"};char configured[8];
        mode_value("mount.available",booleans,2,"false",configured,sizeof configured);
        if(strcmp(actual,"stock") || strcmp(configured,"true"))return 409;
    }
    if(!strcmp(mode,"alpaca") && strcmp(actual,"alpaca") && strcmp(idle,"true"))return 409;
    const char *const states[]={"ready","switching","error","starting","stopped"};char state[16];
    mode_value("mode.state",states,5,"stopped",state,sizeof state);
    if(!strcmp(state,"switching") || !strcmp(state,"starting") || !access("mode.request",F_OK) || !access("trial.conf",F_OK) || !access("join.conf",F_OK))return 409;
    const char *const scan_states[]={"scanning","ready","failed"};char scan_state[16];
    mode_value("scan-status",scan_states,3,"failed",scan_state,sizeof scan_state);
    if(!access("scan.request",F_OK) || !strcmp(scan_state,"scanning"))return 409;
    int fd=open("mode.new",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return 409;
    char request[40];snprintf(request,sizeof request,"%s%s%s",mode,*geometry?":":"",geometry);
    size_t size=strlen(request);ssize_t n=write(fd,request,size);int failed=n!=(ssize_t)size || fsync(fd);if(close(fd))failed=1;
    if(failed || rename("mode.new","mode.request")) {unlink("mode.new");return 503;}
    return 202;
}
static int queue(const char *body,const char *token) {
    char ssid[33]="",password[65]="",supplied[65]="",open_network[8]="";unsigned seen=0;
    while(*body) {
        const char *end=strchr(body,'&');if(!end)end=body+strlen(body);const char *eq=memchr(body,'=',(size_t)(end-body));
        if(!eq)return 400;
        char key[24];if(decode(key,sizeof key,body,(size_t)(eq-body)))return 400;
        char *out=NULL;size_t cap=0;unsigned bit=0;
        if(!strcmp(key,"ssid")) {out=ssid;cap=sizeof ssid;bit=1;}
        else if(!strcmp(key,"password")) {out=password;cap=sizeof password;bit=2;}
        else if(!strcmp(key,"token")) {out=supplied;cap=sizeof supplied;bit=4;}
        else if(!strcmp(key,"open")) {out=open_network;cap=sizeof open_network;bit=8;}
        else return 400;
        if((seen&bit) || decode(out,cap,eq+1,(size_t)(end-eq-1)))return 400;
        seen|=bit;body=*end?end+1:end;
    }
    if(strcmp(supplied,token))return 403;
    if(managed && !controller_available())return 409;
    /* Legacy standalone provisioning still works. With a mode controller,
       only the ready Alpaca network owner may apply a station configuration. */
    if(!access("controller.pid",F_OK)) {
        const char *const modes[]={"stock","alpaca","none","unknown"};
        const char *const states[]={"ready","switching","error","starting","stopped"};
        char actual[16],mode_state[16];
        mode_value("mode.actual",modes,4,"unknown",actual,sizeof actual);
        mode_value("mode.state",states,5,"stopped",mode_state,sizeof mode_state);
        if(!controller_available() || strcmp(actual,"alpaca") || strcmp(mode_state,"ready") || !access("mode.request",F_OK))return 409;
    }
    if(!(seen&1) || !*ssid || (strcmp(open_network,"") && strcmp(open_network,"true")))return 400;
    size_t size=strlen(password);int is_open=!strcmp(open_network,"true"),psk=size==64;
    if(is_open && size)return 400;
    if(!is_open) {
        if(size<8 || size>64)return 400;
        for(size_t i=0;i<size;++i)if((psk && hex(password[i])<0) || (unsigned char)password[i]>126)return 400;
    }
    char state[32];status_text(state,sizeof state);
    if(!strcmp(state,"pending") || !strcmp(state,"connecting") || !strcmp(state,"rollback_failed") || !access("join.conf",F_OK) || !access("trial.conf",F_OK))return 409;
    int fd=open("join.new",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return 503;
    FILE *f=fdopen(fd,"w");if(!f) {close(fd);unlink("join.new");return 503;}
    fputs("ctrl_interface=/var/run/wpa_supplicant\nupdate_config=0\nnetwork={\n scan_ssid=1\n ssid=",f);
    for(const unsigned char *p=(unsigned char *)ssid;*p;++p)fprintf(f,"%02x",*p);
    if(is_open)fputs("\n key_mgmt=NONE\n",f);
    else if(psk)fprintf(f,"\n key_mgmt=WPA-PSK\n psk=%s\n",password);
    else {
        fputs("\n key_mgmt=WPA-PSK\n psk=\"",f);
        for(const char *p=password;*p;++p) {if(*p=='"' || *p=='\\')fputc('\\',f);fputc(*p,f);}
        fputs("\"\n",f);
    }
    fputs("}\n",f);int failed=fflush(f) || fsync(fd);if(fclose(f))failed=1;
    if(failed || rename("join.new","join.conf")) {unlink("join.new");return 503;}
    return 202;
}
static void page(int fd,const char *token) {
    char *html=malloc(DW_WIFI_PAGE_SIZE+64u);
    if(!html) {reply(fd,503,"text/plain","Setup page unavailable");return;}
    size_t used=0;
    for(unsigned i=0;i<sizeof dw_wifi_page_fragments/sizeof *dw_wifi_page_fragments;++i) {
        size_t n=strlen(dw_wifi_page_fragments[i]);memcpy(html+used,dw_wifi_page_fragments[i],n);used+=n;
    }
    html[used]=0;char *mark=strstr(html,"{{TOKEN}}");
    if(!mark) {free(html);reply(fd,503,"text/plain","Setup page unavailable");return;}
    const size_t placeholder=sizeof "{{TOKEN}}"-1;
    memmove(mark+64,mark+placeholder,strlen(mark+placeholder)+1);memcpy(mark,token,64);
    reply(fd,200,"text/html",html);free(html);
}
static void client(int fd,const char *token) {
    char header[4096],body[1025];size_t used=0;long long deadline=now()+5000;
    while(used<sizeof header-1) {if(transfer(fd,header+used,1,0,deadline) || !header[used])return;++used;if(used>=4 && !memcmp(header+used-4,"\r\n\r\n",4))break;}
    header[used]=0;if(used<4 || memcmp(header+used-4,"\r\n\r\n",4)) {reply(fd,400,"text/plain","Invalid request");return;}
    char method[8],path[128],version[16],extra,*save=NULL,*line=strtok_r(header,"\r\n",&save);
    if(!line || sscanf(line,"%7s %127s %15s %c",method,path,version,&extra)!=3 || strcmp(version,"HTTP/1.1"))return;
    size_t length=0;int host_seen=0,length_seen=0,type=0,bad=0,origin_seen=0;char host[128]="",origin[160]="";
    while((line=strtok_r(NULL,"\r\n",&save))) {
        char *colon=strchr(line,':');if(!colon) {bad=1;break;}*colon++=0;while(*colon==' ' || *colon=='\t')++colon;
        if(!strcasecmp(line,"Host")) {if(host_seen++ || strlen(colon)>=sizeof host)bad=1;else strcpy(host,colon);}
        else if(!strcasecmp(line,"Origin")) {if(origin_seen++ || strlen(colon)>=sizeof origin)bad=1;else strcpy(origin,colon);}
        else if(!strcasecmp(line,"Content-Length")) {
            if(length_seen++ || !*colon)bad=1;
            for(const char *p=colon;*p;++p)if(*p<'0' || *p>'9')bad=1;
            errno=0;unsigned long n=strtoul(colon,NULL,10);if(errno || n>1024)bad=1;else length=(size_t)n;
        } else if(!strcasecmp(line,"Content-Type"))type=!strcmp(colon,"application/x-www-form-urlencoded") || !strcmp(colon,"application/x-www-form-urlencoded;charset=UTF-8") || !strcmp(colon,"application/x-www-form-urlencoded; charset=UTF-8");
        else if(!strcasecmp(line,"Transfer-Encoding"))bad=1;
        else if(!strcasecmp(line,"Sec-Fetch-Site") && !strcmp(method,"POST") && !strcmp(colon,"cross-site"))bad=1;
    }
    if(!host_seen || bad) {reply(fd,400,"text/plain","Invalid request");return;}
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/")) {page(fd,token);return;}
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/status")) {
        char state[32],json[128],ip[32]="";status_text(state,sizeof state);if(!access("join.conf",F_OK))strcpy(state,"pending");
        FILE *f=fopen("station-address","r");if(f) {if(!fgets(ip,sizeof ip,f))*ip=0;fclose(f);}
        ip[strcspn(ip,"\r\n")]=0;struct in_addr address;if(inet_pton(AF_INET,ip,&address)!=1)*ip=0;
        snprintf(json,sizeof json,"{\"state\":\"%s\",\"address\":\"%s\"}\n",state,ip);reply(fd,200,"application/json",json);return;
    }
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/scan")) {scan_reply(fd);return;}
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/mode")) {mode_reply(fd);return;}
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/network-diagnostics")) {network_diagnostics(fd);return;}
    if(!strcmp(method,"GET") && !length && !strcmp(path,"/diagnostics")) {diagnostics_reply(fd);return;}
    if(strcmp(method,"POST") || (strcmp(path,"/join") && strcmp(path,"/scan") && strcmp(path,"/mode"))) {reply(fd,404,"text/plain","Not found");return;}
    char expected[160];snprintf(expected,sizeof expected,"http://%s",host);
    if((origin_seen && strcmp(origin,expected)) || !length_seen || !type || !length) {reply(fd,403,"text/plain","Invalid form origin or type");return;}
    if(transfer(fd,body,length,0,deadline) || memchr(body,0,length))return;
    body[length]=0;int result;
    if(!strcmp(path,"/mode"))result=queue_mode(body,token);
    else if(!strcmp(path,"/scan")) {
        char expected_token[80],state[32];snprintf(expected_token,sizeof expected_token,"token=%s",token);status_text(state,sizeof state);
        if(strcmp(body,expected_token))result=403;
        else if(managed && !controller_available())result=409;
        else if(!access("trial.conf",F_OK) || !access("join.conf",F_OK) || !access("scan.request",F_OK) || !strcmp(state,"connecting"))result=409;
        else {int request=open("scan.request",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);result=request<0?409:202;if(request>=0)close(request);}
    } else result=queue(body,token);
    reply(fd,result,"text/plain",result==202?"Request queued. Return to the setup page to check status.":"Request refused.");
    memset(body,0,sizeof body);
}
int main(int argc,char **argv) {
    if((argc!=3 && argc!=4) || (argc==4 && strcmp(argv[3],"--managed"))) {fputs("Usage: dwarf-wifi-setup STATE_DIRECTORY PORT [--managed]\n",stderr);return 2;}
    managed=argc==4;
    struct stat st;if(lstat(argv[1],&st) || !S_ISDIR(st.st_mode) || st.st_uid!=geteuid() || (st.st_mode&0077) || chdir(argv[1]))return 1;
    int lock=open("web.lock",O_WRONLY|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);if(lock<0)return 1;
    struct flock owner={.l_type=F_WRLCK,.l_whence=SEEK_SET};if(fcntl(lock,F_SETLK,&owner)) {close(lock);return 1;}
    unlink("join.new"); /* Unpublished input from a previous crashed web process. */
    unlink("mode.new");
    char *end;long port=strtol(argv[2],&end,10);if(!*argv[2] || *end || port<1 || port>65535)return 2;
    unsigned char random[32];int entropy=open("/dev/urandom",O_RDONLY|O_CLOEXEC);if(entropy<0)return 1;
    ssize_t n=read(entropy,random,sizeof random);close(entropy);if(n!=(ssize_t)sizeof random)return 1;
    char token[65];for(unsigned i=0;i<32;++i)snprintf(token+2*i,3,"%02x",random[i]);
    signal(SIGTERM,stop);signal(SIGINT,stop);signal(SIGPIPE,SIG_IGN);
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);if(fd<0)return 1;int yes=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons((unsigned short)port),.sin_addr={htonl(INADDR_ANY)}};
    if(bind(fd,(struct sockaddr *)&address,sizeof address) || listen(fd,8)) {close(fd);return 1;}
    while(!stopped) {struct pollfd event={fd,POLLIN,0};int ready=poll(&event,1,500);if(ready>0) {int c=accept(fd,NULL,NULL);if(c>=0) {fcntl(c,F_SETFD,FD_CLOEXEC);client(c,token);close(c);}}else if(ready<0 && errno!=EINTR)break;}
    close(fd);close(lock);return 0;
}
