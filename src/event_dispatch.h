#ifndef IDR_EVENT_DISPATCH_H
#define IDR_EVENT_DISPATCH_H

/* A random request ID is inside the existing V1 HMAC-protected payload.
 * Echoing it in the signed response binds the response to this request,
 * including across reconnects and same-second identical messages. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <stdint.h>
#include <time.h>

#define IDR_EVENT_ENV "IDR_AGENT_EVENT_DISPATCH"
#define IDR_EVENT_NONCE_LEN 32
#define IDR_EVENT_SUFFIX "|@IDR4G:"
#define IDR_EVENT_WAIT_MS 1000
#define IDR_EVENT_IO_SECONDS 4

static inline int idr_event_nonce(char out[IDR_EVENT_NONCE_LEN+1])
{
    unsigned char random[IDR_EVENT_NONCE_LEN/2];
    size_t done=0;
    while (done<sizeof random) {
        ssize_t n=getrandom(random+done,sizeof random-done,0);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return 0;
        done+=(size_t)n;
    }
    static const char hex[]="0123456789abcdef";
    for (size_t i=0;i<sizeof random;i++) {
        out[i*2]=hex[random[i]>>4];
        out[i*2+1]=hex[random[i]&15];
    }
    out[IDR_EVENT_NONCE_LEN]='\0';
    return 1;
}

/* Only call strip on authenticated plaintext, never on raw wire bytes.
 * 0 = legacy, 1 = correlated, -1 = invalid reserved suffix. */
static inline int idr_event_strip(char *msg,char nonce[IDR_EVENT_NONCE_LEN+1])
{
    char *last=strrchr(msg,'|');
    nonce[0]='\0';
    if (!last || strncmp(last,IDR_EVENT_SUFFIX,sizeof IDR_EVENT_SUFFIX-1)) return 0;
    const char *p=last+sizeof IDR_EVENT_SUFFIX-1;
    if (strlen(p)!=IDR_EVENT_NONCE_LEN) return -1;
    for (size_t i=0;i<IDR_EVENT_NONCE_LEN;i++)
        if (!((p[i]>='0' && p[i]<='9') || (p[i]>='a' && p[i]<='f'))) return -1;
    memcpy(nonce,p,IDR_EVENT_NONCE_LEN+1);
    *last='\0';
    return 1;
}

static inline int idr_event_wrap(const char *msg,const char *nonce,char *out,size_t size)
{
    int n=snprintf(out,size,"%s%s%s",msg,IDR_EVENT_SUFFIX,nonce);
    return n>0 && (size_t)n<size;
}

static inline uint64_t idr_event_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC,&ts)!=0) return 0;
    return (uint64_t)ts.tv_sec*1000+(uint64_t)ts.tv_nsec/1000000;
}
#endif
