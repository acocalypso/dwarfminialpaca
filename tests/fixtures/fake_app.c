/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test stand-in for an application owner. No arguments: behaves like stock
 * Bilbo (listens on TCP 9900). With arguments: behaves like the Alpaca
 * runtime (answers GET /management/apiversions on TCP 11111). Exits on TERM. */
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t stopped;
static void stop(int sig) {(void)sig;stopped=1;}

int main(int argc,char **argv) {
    (void)argv;
    signal(SIGTERM,stop);signal(SIGINT,stop);signal(SIGPIPE,SIG_IGN);
    int port=argc>1?11111:9900;
    int fd=socket(AF_INET,SOCK_STREAM,0),yes=1;
    if(fd<0)return 1;
    setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    struct sockaddr_in a;memset(&a,0,sizeof a);
    a.sin_family=AF_INET;a.sin_port=htons((unsigned short)port);a.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(fd,(struct sockaddr *)&a,sizeof a) || listen(fd,4))return 1;
    static const char body[]="HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"Value\":[1],\"ErrorNumber\":0}\n";
    while(!stopped) {
        struct pollfd p={fd,POLLIN,0};
        if(poll(&p,1,200)>0) {
            int c=accept(fd,NULL,NULL);
            if(c>=0) {char buffer[512];if(read(c,buffer,sizeof buffer)>=0 && port==11111) {ssize_t n=write(c,body,sizeof body-1);(void)n;}close(c);}
        }
    }
    close(fd);
    return 0;
}
