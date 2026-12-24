#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "../src/persistent_protocol.h"
#include "../src/gpu_memory.h"

int main(void)
{
    int fd[2];
    assert(socketpair(AF_UNIX,SOCK_SEQPACKET,0,fd)==0);
    char b[IDR_PERSISTENT_PACKET],*f[4];
    assert(idr_packet_recv(fd[0],b,1)==-2);
    assert(idr_packet_send(fd[1],"DONE_V1|7|2|0"));
    assert(idr_packet_recv(fd[0],b,1)>0);
    assert(idr_packet_fields(b,f,4) && !strcmp(f[2],"2"));
    strcpy(b,"DONE_V1|7||0"); assert(!idr_packet_fields(b,f,4));
    strcpy(b,"DONE_V1|7|2|0|x"); assert(!idr_packet_fields(b,f,4));
    assert(send(fd[1],"A\0B",3,0)==3);
    assert(idr_packet_recv(fd[0],b,0)==-1);
    memset(b,'x',sizeof b);
    assert(send(fd[1],b,sizeof b,0)==sizeof b);
    assert(idr_packet_recv(fd[0],b,0)==-1);
    close(fd[1]); assert(idr_packet_recv(fd[0],b,0)==0);
    assert(!idr_packet_send(fd[0],"DONE")); close(fd[0]);
    puts("PASS: bounded datagrams, strict fields, EOF, nonblocking receive, SIGPIPE suppression");
}
