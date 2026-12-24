#ifndef IDR_PERSISTENT_PROTOCOL_H
#define IDR_PERSISTENT_PROTOCOL_H
/* Private Linux SOCK_SEQPACKET channel; no coordinator wire changes.
 * A packet is bounded ASCII, without a trailing NUL or newline. */
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#define IDR_PERSISTENT_ENV "IDR_CUDA_PERSISTENT"
#define IDR_PERSISTENT_PACKET 256

static inline int idr_packet_send(int fd,const char *s)
{
    size_t n=strlen(s);
    if (!n || n>=IDR_PERSISTENT_PACKET) return 0;
    ssize_t r;
    do { r=send(fd,s,n,MSG_NOSIGNAL); } while (r<0 && errno==EINTR);
    return r==(ssize_t)n;
}

/* -2: not ready; -1: error/malformed; 0: peer closed; >0: bytes. */
static inline int idr_packet_recv(int fd,char b[IDR_PERSISTENT_PACKET],int nonblocking)
{
    ssize_t n;
    do { n=recv(fd,b,IDR_PERSISTENT_PACKET,MSG_TRUNC|(nonblocking?MSG_DONTWAIT:0)); }
    while (n<0 && errno==EINTR);
    if (n<0) return (errno==EAGAIN || errno==EWOULDBLOCK)?-2:-1;
    if (!n) return 0;
    if (n>=IDR_PERSISTENT_PACKET || memchr(b,0,(size_t)n)) return -1;
    b[n]=0;
    return (int)n;
}

static inline int idr_packet_fields(char *b,char **fields,unsigned count)
{
    for (unsigned i=0;i<count;i++) {
        if (!*b) return 0;
        fields[i]=b;
        char *next=strchr(b,'|');
        if (i+1==count) return next==NULL;
        if (!next || next==b) return 0;
        *next=0;
        b=next+1;
    }
    return 0;
}
#endif
