/* libSceNet IPv4 TCP transport for multiplayer research (GOW3_NET_ENABLE=1).
 * Guest ABI: OpenOrbis include/orbis/Net.h and _types/net.h; error/option values:
 * shadPS4 src/core/libraries/net/{net_error.h,net_types.h}. No PSN implementation.
 * The default remains offline. HTTP still uses runtime_http.c's local fixtures.
 *
 * Native handles never escape to the guest. References keep a handle alive across calls.
 * Native sockets are nonblocking; interruptible waits implement guest blocking behavior.
 * Close/term mark the object cancelled and defer handle destruction until its calls return.
 */
#define _GNU_SOURCE
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "runtime.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "local_peer.h"
#include "runtime_match_notes.h"
#ifdef _WIN32
typedef SOCKET HostSocket;
#define HOST_INVALID INVALID_SOCKET
#define host_close closesocket
#define HOST_ERR(name) WSA##name
typedef int HostSocklen;
#else
typedef int HostSocket;
#define HOST_INVALID (-1)
#define host_close close
#define HOST_ERR(name) name
typedef socklen_t HostSocklen;
#endif

enum { NET_BADF=9, NET_FAULT=14, NET_INVAL=22, NET_MFILE=24, NET_WOULDBLOCK=35,
       NET_INPROGRESS=36, NET_ALREADY=37, NET_NOTSOCK=38, NET_MSGSIZE=40,
       NET_NOPROTOOPT=42, NET_PROTONOSUPPORT=43, NET_OPNOTSUPP=45, NET_AFNOSUPPORT=47,
       NET_NETDOWN=50, NET_NETUNREACH=51, NET_CONNRESET=54, NET_NOBUFS=55,
       NET_ISCONN=56, NET_NOTCONN=57, NET_TIMEDOUT=60, NET_CONNREFUSED=61 };
static __thread int32_t net_errno;
static int32_t net_error(int error) {
    net_errno=error;
    return (int32_t)(0x80410100u | (uint32_t)error);
}
static int host_error_code(int error) {
    switch (error) {
    case 0: return 0;
    case HOST_ERR(EINTR): return 4;
    case HOST_ERR(EBADF): return NET_BADF;
    case HOST_ERR(EACCES): return 13;
    case HOST_ERR(EFAULT): return NET_FAULT;
    case HOST_ERR(EINVAL): return NET_INVAL;
    case HOST_ERR(EMFILE): return NET_MFILE;
    case HOST_ERR(EWOULDBLOCK): return NET_WOULDBLOCK;
#if !defined(_WIN32) && EAGAIN != EWOULDBLOCK
    case EAGAIN: return NET_WOULDBLOCK;
#endif
    case HOST_ERR(EINPROGRESS): return NET_INPROGRESS;
    case HOST_ERR(EALREADY): return NET_ALREADY;
    case HOST_ERR(ENOTSOCK): return NET_NOTSOCK;
    case HOST_ERR(EDESTADDRREQ): return 39;
    case HOST_ERR(EMSGSIZE): return NET_MSGSIZE;
    case HOST_ERR(EPROTOTYPE): return 41;
    case HOST_ERR(ENOPROTOOPT): return NET_NOPROTOOPT;
    case HOST_ERR(EPROTONOSUPPORT): return NET_PROTONOSUPPORT;
    case HOST_ERR(EOPNOTSUPP): return NET_OPNOTSUPP;
    case HOST_ERR(EAFNOSUPPORT): return NET_AFNOSUPPORT;
    case HOST_ERR(EADDRINUSE): return 48;
    case HOST_ERR(EADDRNOTAVAIL): return 49;
    case HOST_ERR(ENETDOWN): return NET_NETDOWN;
    case HOST_ERR(ENETUNREACH): return NET_NETUNREACH;
    case HOST_ERR(ENETRESET): return 52;
    case HOST_ERR(ECONNABORTED): return 53;
    case HOST_ERR(ECONNRESET): return NET_CONNRESET;
    case HOST_ERR(ENOBUFS): return NET_NOBUFS;
    case HOST_ERR(EISCONN): return NET_ISCONN;
    case HOST_ERR(ENOTCONN): return NET_NOTCONN;
    case HOST_ERR(ESHUTDOWN): return 58;
    case HOST_ERR(ETIMEDOUT): return NET_TIMEDOUT;
    case HOST_ERR(ECONNREFUSED): return NET_CONNREFUSED;
    case HOST_ERR(EHOSTUNREACH): return 65;
#ifndef _WIN32
    case EPIPE: return 32;
    case ENOMEM: return 12;
#endif
    default: return 5; /* EIO: never expose host-specific errno values. */
    }
}
static int last_host_error(void) {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}
static int enabled(void) {
    const char *e=getenv("GOW3_NET_ENABLE");
    return e && !strcmp(e,"1");
}
static pthread_once_t host_once=PTHREAD_ONCE_INIT;
static int host_init_error;
static void host_init(void) {
#ifdef _WIN32
    WSADATA data;
    host_init_error=WSAStartup(MAKEWORD(2,2),&data);
#endif
    /* Winsock belongs to the process, not one sceNetInit/Term cycle. */
}
static ABI int32_t net_init(void) {
    if (!enabled()) return 0;
    pthread_once(&host_once,host_init);
    return host_init_error ? net_error(NET_NETDOWN) : 0;
}
static ABI int32_t *net_errno_loc(void) { return &net_errno; }

enum { OBJECT_SOCKET=1, OBJECT_RESOLVER, OBJECT_POOL, OBJECT_EPOLL, NET_OBJECTS=128 };
enum { NET_EPOLLIN=1, NET_EPOLLOUT=2, NET_EPOLLERR=8, NET_EPOLLHUP=16,
       NET_EPOLLDESCID=0x10000 };
typedef struct { uint32_t events, pad; uint64_t ident, data; } NetEpollEvent;
_Static_assert(sizeof(NetEpollEvent)==24, "PS4 epoll event ABI");
typedef struct { int32_t id; uint32_t events; uint64_t data; int closed; } NetRegistration;
typedef struct NetWaiter { int aborted; struct NetWaiter *next; } NetWaiter;
typedef struct {
    NetRegistration regs[NET_OBJECTS];
    NetWaiter *waiters;
    int pending_abort, cursor;
} NetEpoll;
typedef struct {
    int32_t id;
    int kind, refs, closing, nonblock;
    int32_t recv_timeout_us, send_timeout_us;
    int socket_type, reuseaddr, crypto, signature, bound;
    int send_buffer, recv_buffer, p2p_send_reported;
    unsigned char local_address[16];
    LocalPeerConfig local_peer;
    int local_transport;
    HostSocket socket;
    NetEpoll *epoll;
    int64_t connected_us;
} NetObject;
static NetObject objects[NET_OBJECTS];
static pthread_mutex_t net_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t net_changed=PTHREAD_COND_INITIALIZER;
static int32_t next_id=RUNTIME_NET_FD_BASE;
static int32_t object_new(int kind,HostSocket socket) {
    pthread_mutex_lock(&net_lock);
    int32_t id=0;
    for (int i=0;i<NET_OBJECTS && next_id<INT32_MAX;++i) {
        if (objects[i].kind) continue;
        objects[i]=(NetObject){.id=next_id++,.kind=kind,.socket=socket};
        if (kind==OBJECT_EPOLL && !(objects[i].epoll=calloc(1,sizeof(NetEpoll)))) {
            memset(&objects[i],0,sizeof(objects[i]));
            pthread_mutex_unlock(&net_lock); return net_error(NET_NOBUFS);
        }
        id=objects[i].id; break;
    }
    pthread_mutex_unlock(&net_lock);
    return id ? id : net_error(NET_MFILE);
}
static NetObject *acquire(int32_t id,int kind) {
    pthread_mutex_lock(&net_lock);
    NetObject *o=NULL;
    for (int i=0;i<NET_OBJECTS;++i)
        if (objects[i].id==id && objects[i].kind==kind && !objects[i].closing) {
            o=&objects[i]; ++o->refs; break;
        }
    pthread_mutex_unlock(&net_lock);
    if (!o) net_error(NET_BADF);
    return o;
}
/* Called only with net_lock held. */
static void dispose(NetObject *o) {
    if (o->kind==OBJECT_SOCKET && o->socket!=HOST_INVALID) host_close(o->socket);
    free(o->epoll);
    memset(o,0,sizeof(*o));
}
static void release(NetObject *o) {
    pthread_mutex_lock(&net_lock);
    if (!--o->refs && o->closing) dispose(o);
    pthread_mutex_unlock(&net_lock);
}
static int object_state(NetObject *o,int *nonblock) {
    pthread_mutex_lock(&net_lock);
    int closing=o->closing;
    if (nonblock) *nonblock=o->nonblock;
    pthread_mutex_unlock(&net_lock);
    return closing;
}
/* Bounded host waits let close/term interrupt a blocking guest call on Windows too.
 * No registry lock is held while waiting, and the reference prevents handle reuse. */
static int64_t monotonic_us(void);
static int wait_socket(NetObject *o,int writing,int64_t deadline) {
    for (;;) {
        if (object_state(o,NULL)) return NET_BADF;
        int64_t left=deadline-monotonic_us();
        if (left<=0) return NET_WOULDBLOCK;
        if (left>50000) left=50000;
#ifdef _WIN32
        if (o->socket==HOST_INVALID) { Sleep((DWORD)((left+999)/1000)); continue; }
        fd_set ready, errors;
        FD_ZERO(&ready); FD_ZERO(&errors);
        FD_SET(o->socket,&ready); FD_SET(o->socket,&errors);
        struct timeval timeout={0,(long)left};
        int r=select(0,writing ? NULL : &ready,writing ? &ready : NULL,&errors,&timeout);
#else
        if (o->socket==HOST_INVALID) {
            struct timespec delay={0,(long)(left*1000)}; nanosleep(&delay,NULL); continue;
        }
        struct pollfd fd={o->socket,writing ? POLLOUT : POLLIN,0};
        int r=poll(&fd,1,(int)((left+999)/1000));
#endif
        int error=r<0 ? host_error_code(last_host_error()) : 0;
        if (object_state(o,NULL)) return NET_BADF;
        if (error) return error;
        if (r>0) return 0;
    }
}
static void mark_closed(NetObject *o) {
    o->closing=1;
    if (o->kind==OBJECT_SOCKET) {
        if (o->socket!=HOST_INVALID) shutdown(o->socket,2);
        for (int i=0;i<NET_OBJECTS;++i) {
            NetEpoll *ep=objects[i].epoll;
            if (!ep) continue;
            for (int j=0;j<NET_OBJECTS;++j)
                if (ep->regs[j].id==o->id) ep->regs[j].closed=1;
        }
    }
    if (o->epoll)
        for (NetWaiter *w=o->epoll->waiters;w;w=w->next) w->aborted=1;
    pthread_cond_broadcast(&net_changed);
    if (!o->refs) dispose(o);
}
static int32_t object_close(int32_t id,int kind) {
    int found=0;
    pthread_mutex_lock(&net_lock);
    for (int i=0;i<NET_OBJECTS;++i)
        if (objects[i].id==id && objects[i].kind==kind && !objects[i].closing) {
            mark_closed(&objects[i]); found=1; break;
        }
    pthread_mutex_unlock(&net_lock);
    return found ? 0 : net_error(NET_BADF);
}
static ABI int32_t net_term(void) {
    pthread_mutex_lock(&net_lock);
    for (int i=0;i<NET_OBJECTS;++i)
        if (objects[i].kind && !objects[i].closing) mark_closed(&objects[i]);
    pthread_mutex_unlock(&net_lock);
    return 0;
}
static ABI int32_t net_pool_create(const char *name,int size,int flags) {
    (void)name;
    if (size<=0 || flags) return net_error(NET_INVAL);
    return object_new(OBJECT_POOL,HOST_INVALID);
}
static ABI int32_t net_pool_destroy(int id) { return object_close(id,OBJECT_POOL); }
static ABI int32_t net_resolver_create(const char *name,int pool,int flags) {
    (void)name;
    if (flags) return net_error(NET_INVAL);
    NetObject *p=acquire(pool,OBJECT_POOL);
    if (!p) return net_error(NET_BADF);
    int32_t id=object_new(OBJECT_RESOLVER,HOST_INVALID);
    release(p); return id;
}
static ABI int32_t net_resolver_destroy(int id) { return object_close(id,OBJECT_RESOLVER); }
static ABI int32_t net_epoll_create(const char *name,int flags) {
    (void)name;
    if (flags) return net_error(NET_INVAL);
    return object_new(OBJECT_EPOLL,HOST_INVALID);
}
static ABI int32_t net_epoll_destroy(int id) { return object_close(id,OBJECT_EPOLL); }
/* All epoll state and registrations use net_lock. Host polling is nonblocking while that
 * lock is held; the condition wait releases it. No native descriptor survives outside the
 * lock, so deletion/modification/close cannot report a stale or recycled descriptor. */
static ABI int32_t net_epoll_control(int eid,int operation,int id,const NetEpollEvent *event) {
    if (operation<1 || operation>3 || ((operation==3)!=(event==NULL))) return net_error(NET_INVAL);
    NetEpollEvent input={0};
    if (event) {
        memcpy(&input,event,sizeof(input));
        if (!input.events || (input.events & ~(NET_EPOLLIN|NET_EPOLLOUT|NET_EPOLLERR|NET_EPOLLHUP|NET_EPOLLDESCID)))
            return net_error(NET_INVAL);
    }
    NetObject *o=acquire(eid,OBJECT_EPOLL);
    if (!o) return net_error(NET_BADF);
    pthread_mutex_lock(&net_lock);
    NetRegistration *found=NULL, *empty=NULL;
    NetObject *socket=NULL;
    for (int i=0;i<NET_OBJECTS;++i) {
        if (objects[i].id==id && !objects[i].closing && objects[i].kind==OBJECT_SOCKET) socket=&objects[i];
        if (o->epoll->regs[i].id==id) found=&o->epoll->regs[i];
        if (!o->epoll->regs[i].id && !empty) empty=&o->epoll->regs[i];
    }
    int error=0;
    if (o->closing || (!socket && !(operation==3 && found))) error=NET_BADF;
    else if (operation==3) {
        if (!found) error=NET_BADF;
        else memset(found,0,sizeof(*found));
    } else if (operation==1 && found) error=17; /* EEXIST */
    else {
        /* PS4 MOD inserts a missing registration, as shadPS4's libSceNet adapter does. */
        if (!found) found=empty;
        if (!found) error=NET_NOBUFS;
        else *found=(NetRegistration){.id=id,.events=input.events,.data=input.data};
    }
    pthread_cond_broadcast(&net_changed);
    pthread_mutex_unlock(&net_lock);
    release(o); return error ? net_error(error) : 0;
}
static ABI int32_t net_epoll_abort(int eid,int flags) {
    if (flags & ~1) return net_error(NET_INVAL);
    NetObject *o=acquire(eid,OBJECT_EPOLL);
    if (!o) return net_error(NET_BADF);
    pthread_mutex_lock(&net_lock);
    int error=o->closing ? NET_BADF : 0;
    if (!error) {
        if (o->epoll->waiters)
            for (NetWaiter *w=o->epoll->waiters;w;w=w->next) w->aborted=1;
        else if (flags & 1) o->epoll->pending_abort=1;
        else error=15; /* ENOTBLK: no waiter, and no preserve flag */
    }
    pthread_cond_broadcast(&net_changed);
    pthread_mutex_unlock(&net_lock);
    release(o); return error ? net_error(error) : 0;
}
static int64_t monotonic_us(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000000+t.tv_nsec/1000;
}
/* Caller holds net_lock. Native POLLOUT is 4 on Linux, but PS4 EPOLLOUT is 2. */
static int epoll_ready(NetEpoll *ep,NetEpollEvent *out,int max) {
    /* Deliver local close once, before continuously writable sockets can fill the output. */
    int nout=0;
    for (int i=0;i<NET_OBJECTS && nout<max;++i) {
        NetRegistration *r=&ep->regs[i];
        if (!r->id || !r->closed) continue;
        NetEpollEvent event={NET_EPOLLHUP,0,(uint64_t)r->id,r->data};
        memcpy(out+nout++,&event,sizeof(event)); memset(r,0,sizeof(*r));
    }
    if (nout==max) return nout;
#ifdef _WIN32
    WSAPOLLFD fds[NET_OBJECTS];
#else
    struct pollfd fds[NET_OBJECTS];
#endif
    NetRegistration *regs[NET_OBJECTS];
    int streams[NET_OBJECTS];
    int count=0;
    for (int n=0;n<NET_OBJECTS;++n) {
        int index=(ep->cursor+n)%NET_OBJECTS;
        NetRegistration *r=&ep->regs[index];
        if (!r->id || r->closed) continue;
        for (int i=0;i<NET_OBJECTS;++i) {
            NetObject *s=&objects[i];
            if (s->id!=r->id || s->kind!=OBJECT_SOCKET || s->closing) continue;
            /* A reserved P2P endpoint has no peer transport/receive queue yet.
             * Keep it off host poll; writes report the explicit unsupported error. */
            if (s->socket==HOST_INVALID) continue;
            fds[count].fd=s->socket;
            fds[count].events=(short)(((r->events & NET_EPOLLIN) ? POLLIN : 0) |
                                     ((r->events & NET_EPOLLOUT) ? POLLOUT : 0));
            fds[count].revents=0; streams[count]=s->socket_type==1; regs[count++]=r; break;
        }
    }
    if (count) {
#ifdef _WIN32
        int result=WSAPoll(fds,(ULONG)count,0);
#else
        int result=poll(fds,(nfds_t)count,0);
#endif
        if (result<0) return net_error(host_error_code(last_host_error()));
    }
    for (int i=0;i<count && nout<max;++i) {
        short ready=fds[i].revents;
        uint32_t bits=0;
        if (ready & POLLIN) bits|=NET_EPOLLIN;
        if (ready & POLLOUT) bits|=NET_EPOLLOUT;
        if (ready & (POLLERR|POLLNVAL)) bits|=NET_EPOLLERR;
        if (ready & POLLHUP) bits|=NET_EPOLLHUP;
        /* recv(MSG_PEEK) can consume a pending connection error on Linux. Leave ERR/HUP
         * sockets untouched so the guest can still retrieve the cause with SO_ERROR. */
        if (streams[i] && (ready & POLLIN) && !(ready & (POLLERR|POLLNVAL|POLLHUP))) {
            char byte;
            int peek=(int)recv(fds[i].fd,&byte,1,MSG_PEEK);
            if (!peek) bits|=NET_EPOLLHUP;
            else if (peek<0 && host_error_code(last_host_error())!=NET_WOULDBLOCK)
                bits|=NET_EPOLLERR;
        }
        bits &= (regs[i]->events | NET_EPOLLERR | NET_EPOLLHUP) & ~NET_EPOLLDESCID;
        if (!bits) continue;
        NetEpollEvent event={bits,0,(uint64_t)regs[i]->id,regs[i]->data};
        memcpy(out+nout++,&event,sizeof(event));
        ep->cursor=(int)(regs[i]-ep->regs+1)%NET_OBJECTS;
    }
    return nout;
}
static ABI int32_t net_epoll_wait(int eid,NetEpollEvent *events,int max,int timeout_us) {
    if (!events || max<=0) return net_error(NET_INVAL);
    NetObject *o=acquire(eid,OBJECT_EPOLL);
    if (!o) return net_error(NET_BADF);
    int64_t deadline=timeout_us<0 ? INT64_MAX : monotonic_us()+timeout_us;
    pthread_mutex_lock(&net_lock);
    NetEpoll *ep=o->epoll;
    NetWaiter me={.next=ep->waiters}; ep->waiters=&me;
    if (ep->pending_abort) { me.aborted=1; ep->pending_abort=0; }
    int result;
    for (;;) {
        if (me.aborted || o->closing) { result=net_error(4); break; } /* EINTR */
        result=epoll_ready(ep,events,max);
        if (result) break;
        int64_t left=deadline-monotonic_us();
        if (left<=0) break;
        if (left>10000) left=10000;
        struct timespec until; clock_gettime(CLOCK_REALTIME,&until);
        until.tv_nsec+=(long)(left*1000);
        if (until.tv_nsec>=1000000000) { ++until.tv_sec; until.tv_nsec-=1000000000; }
        pthread_cond_timedwait(&net_changed,&net_lock,&until);
    }
    NetWaiter **link=&ep->waiters;
    while (*link!=&me) link=&(*link)->next;
    *link=me.next;
    pthread_mutex_unlock(&net_lock);
    release(o); return result;
}
static ABI int32_t net_unsupported(void) {
    return net_error(enabled() ? NET_OPNOTSUPP : NET_NETUNREACH);
}

/* The game's own statistics: at every Factions start it reports "netinit" to Naughty Dog's old Google Analytics
 * account (eboot 0x3bb183 to 0x3bb2f8). That tells Google the player's address and that they play, for nothing. So the
 * name does not exist here: the game skips the report and goes on, as without internet (0x9a84a3, 0x3bb19e). */
static int statistics_host(const char *name) {
    static const char blocked[]="google-analytics.com";
    size_t length=strlen(name), size=sizeof(blocked)-1;
    if (length && name[length-1]=='.') --length;
    if (length<size) return 0;
    const char *tail=name+length-size;
    for (size_t i=0;i<size;++i) {
        char c=tail[i];
        if (c>='A' && c<='Z') c=(char)(c+('a'-'A'));
        if (c!=blocked[i]) return 0;
    }
    return length==size || tail[-1]=='.';
}

/* Synchronous IPv4 resolver. Timeout/retry are currently governed by the host resolver;
 * asynchronous flags are explicitly rejected. Output stays untouched on failure. */
static ABI int32_t net_resolve(int32_t id,const char *name,void *address,int timeout,int retry,int flags) {
    if (!enabled()) return net_error(NET_NETUNREACH);
    if (net_init()<0) return net_error(NET_NETDOWN);
    if (!name || !address) return net_error(NET_FAULT);
    if (!*name || timeout<0 || retry<0) return net_error(NET_INVAL);
    if (flags) return net_error(227); /* RESOLVER_ENOSUPPORT */
    NetObject *o=acquire(id,OBJECT_RESOLVER);
    if (!o) return net_error(NET_BADF);
    if (statistics_host(name)) {
        printf("Runtime: no request to %s, the game's old statistics\n",name); fflush(stdout);
        release(o); return net_error(230); /* ENOHOST */
    }
    struct addrinfo hints={0}, *result=NULL;
    hints.ai_family=AF_INET; hints.ai_socktype=SOCK_STREAM; hints.ai_protocol=IPPROTO_TCP;
    int error=getaddrinfo(name,NULL,&hints,&result);
    int32_t r=0;
    if (error) {
        int guest=220; /* RESOLVER_EINTERNAL */
        if (error==EAI_NONAME) guest=230; /* ENOHOST */
        else if (error==EAI_AGAIN) guest=226; /* ETIMEDOUT */
        else if (error==EAI_FAIL) guest=229; /* ESERVERFAILURE */
        r=net_error(guest);
    } else if (!result) r=net_error(233); /* ENORECORD */
    else memcpy(address,&((struct sockaddr_in *)result->ai_addr)->sin_addr,4);
    if (result) freeaddrinfo(result);
    release(o); return r;
}
static ABI int32_t net_socket(const char *name,int family,int type,int protocol) {
    (void)name;
    if (!enabled()) return net_error(NET_NETUNREACH);
    if (family!=2) return net_error(NET_AFNOSUPPORT);
    if ((type!=1 && type!=2 && type!=6) ||
        (protocol!=0 && protocol!=(type==1 ? 6 : 17))) return net_error(NET_PROTONOSUPPORT);
    if (net_init()<0) return net_error(NET_NETDOWN);
    /* P2P setup reserves virtual endpoints, not ordinary UDP sockets. Until peer
     * signaling and protection are implemented, no P2P payload is sent in clear. */
    if (type==6) {
        LocalPeerConfig config;
        int local=local_peer_config(&config);
        if (local<0) return net_error(NET_INVAL);
        int32_t id=object_new(OBJECT_SOCKET,HOST_INVALID);
        if (id<0) return id;
        NetObject *o=acquire(id,OBJECT_SOCKET);
        if (!o) return net_error(NET_BADF);
        pthread_mutex_lock(&net_lock);
        o->socket_type=6; o->send_buffer=o->recv_buffer=65536;
        o->local_transport=local; o->local_peer=config;
        pthread_mutex_unlock(&net_lock);
        release(o); return id;
    }
    HostSocket s=socket(AF_INET,type==1 ? SOCK_STREAM : SOCK_DGRAM,type==1 ? IPPROTO_TCP : IPPROTO_UDP);
    if (s==HOST_INVALID) return net_error(host_error_code(last_host_error()));
#ifdef _WIN32
    u_long mode=1;
    int result=ioctlsocket(s,FIONBIO,&mode);
#else
    int old=fcntl(s,F_GETFL,0);
    int result=old<0 ? -1 : fcntl(s,F_SETFL,old|O_NONBLOCK);
#endif
    if (result<0) {
        int error=host_error_code(last_host_error()); host_close(s); return net_error(error);
    }
    int32_t id=object_new(OBJECT_SOCKET,s);
    if (id<0) host_close(s);
    else {
        NetObject *o=acquire(id,OBJECT_SOCKET);
        if (!o) return net_error(NET_BADF);
        pthread_mutex_lock(&net_lock); o->socket_type=type; pthread_mutex_unlock(&net_lock);
        release(o);
    }
    return id;
}
static int address_to_host(const unsigned char *address,uint32_t length,struct sockaddr_in *host) {
    if (!address) return NET_FAULT;
    if (length<16) return NET_INVAL;
    if (address[1]!=2) return NET_AFNOSUPPORT;
    memset(host,0,sizeof(*host)); host->sin_family=AF_INET;
    memcpy(&host->sin_port,address+2,2); memcpy(&host->sin_addr,address+4,4);
    return 0;
}
static void address_from_host(const struct sockaddr_in *host,unsigned char *address,uint32_t *length) {
    unsigned char guest[16]={16,2};
    memcpy(guest+2,&host->sin_port,2); memcpy(guest+4,&host->sin_addr,4);
    memcpy(address,guest,*length<16 ? *length : 16); *length=16;
}
static ABI int32_t net_bind(int32_t id,const unsigned char *address,uint32_t length) {
    if (!enabled()) return net_error(NET_NETUNREACH);
    struct sockaddr_in host; int error=address_to_host(address,length,&host);
    if (error) return net_error(error);
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    if (o->socket_type==6) {
        pthread_mutex_lock(&net_lock);
        uint16_t vport; memcpy(&vport,address+8,2); vport=ntohs(vport);
        if (o->closing) error=NET_BADF;
        else if (o->bound) error=NET_INVAL;
        else if (!host.sin_port || (ntohl(host.sin_addr.s_addr)&0xf0000000u)==0xe0000000u) error=49;
        else {
            /* Allocate/reserve a virtual port, independently of the physical UDP port. */
            uint32_t candidate=vport ? vport : 1024;
            for (;candidate<=65535;++candidate) {
                int used=0;
                for (int i=0;i<NET_OBJECTS;++i) {
                    uint16_t existing; memcpy(&existing,objects[i].local_address+8,2);
                    if (objects[i].kind==OBJECT_SOCKET && objects[i].socket_type==6 &&
                        !objects[i].closing && objects[i].bound && ntohs(existing)==candidate) used=1;
                }
                if (!used) break;
                if (vport) { candidate=65536; break; }
            }
            if (candidate>65535) error=48; /* EADDRINUSE */
            else {
                if (o->local_transport) {
                    /* Native port multiplexing is private to this loopback adapter.
                     * Guest addresses retain the physical port plus virtual port. */
                    if (candidate>1024 || ntohs(host.sin_port)>48000 ||
                        (host.sin_addr.s_addr && host.sin_addr.s_addr!=o->local_peer.self_ip)) error=NET_INVAL;
                    else {
                        o->socket=local_peer_open(o->local_peer.self_ip,
                            (uint16_t)(ntohs(host.sin_port)+candidate-1));
                        if (o->socket==HOST_INVALID) error=host_error_code(last_host_error());
                    }
                }
                if (!error) {
                memcpy(o->local_address,address,16); o->local_address[0]=16;
                if (o->local_transport) memcpy(o->local_address+4,&o->local_peer.self_ip,4);
                uint16_t chosen=htons((uint16_t)candidate); memcpy(o->local_address+8,&chosen,2);
                o->bound=1;
                }
            }
        }
        pthread_mutex_unlock(&net_lock);
    } else if (bind(o->socket,(struct sockaddr *)&host,sizeof(host))<0) error=host_error_code(last_host_error());
    release(o); return error ? net_error(error) : 0;
}
static int32_t socket_name(int32_t id,unsigned char *address,uint32_t *length,int peer) {
    if (!address || !length) return net_error(NET_FAULT);
    NetObject *o=acquire(id,OBJECT_SOCKET); if (!o) return net_error(NET_BADF);
    int error=0;
    if (o->socket_type==6) {
        pthread_mutex_lock(&net_lock);
        if (o->closing) error=NET_BADF;
        else if (peer || !o->bound) error=NET_NOTCONN;
        else { memcpy(address,o->local_address,*length<16 ? *length : 16); *length=16; }
        pthread_mutex_unlock(&net_lock);
    } else {
        struct sockaddr_in host={0}; HostSocklen size=sizeof(host);
        int result=peer ? getpeername(o->socket,(struct sockaddr *)&host,&size) :
                          getsockname(o->socket,(struct sockaddr *)&host,&size);
        if (result<0) error=host_error_code(last_host_error());
        else address_from_host(&host,address,length);
    }
    release(o); return error ? net_error(error) : 0;
}
static ABI int32_t net_getsockname(int32_t id,unsigned char *address,uint32_t *length) {
    return socket_name(id,address,length,0);
}
static ABI int32_t net_getpeername(int32_t id,unsigned char *address,uint32_t *length) {
    return socket_name(id,address,length,1);
}
/* When a stream that stood for half a minute was ended by the other side or an error: the connection to our server. The
 * short ones (tickets, web) end all the time. */
static int64_t server_lost_us;
static void note_stream_end(const NetObject *o,int result,int error) {
    if (o->socket_type!=1 || !o->connected_us || (error ? error==NET_WOULDBLOCK || error==NET_BADF : result!=0)) return;
    const int64_t now=monotonic_us();
    if (now-o->connected_us>30000000) __atomic_store_n(&server_lost_us,now,__ATOMIC_RELAXED);
}
uint64_t runtime_net_server_lost_ms(void) {
    const int64_t at=__atomic_load_n(&server_lost_us,__ATOMIC_RELAXED);
    return at ? (uint64_t)(monotonic_us()-at)/1000 : UINT64_MAX;
}
static ABI int32_t net_connect(int32_t id,const unsigned char *address,uint32_t length) {
    if (!enabled()) return net_error(NET_NETUNREACH);
    if (!address) return net_error(NET_FAULT);
    if (length<16) return net_error(NET_INVAL);
    if (address[1]!=2) return net_error(NET_AFNOSUPPORT);
    /* PS4 sockaddr_in: u8 length, u8 family, u16 port, u32 address, 8 bytes padding.
     * Both port and address already have network byte order. Some games leave length=0. */
    struct sockaddr_in host={0}; host.sin_family=AF_INET;
    memcpy(&host.sin_port,address+2,2); memcpy(&host.sin_addr,address+4,4);
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    if (o->socket_type==6) { release(o); return net_error(NET_OPNOTSUPP); }
    int nonblock; object_state(o,&nonblock);
    int result=connect(o->socket,(struct sockaddr *)&host,sizeof(host));
    int error=result<0 ? host_error_code(last_host_error()) : 0;
    /* Winsock spells a pending nonblocking connect WSAEWOULDBLOCK. */
    if (error==NET_WOULDBLOCK) error=NET_INPROGRESS;
    if (error==NET_INPROGRESS && !nonblock) {
        error=wait_socket(o,1,INT64_MAX);
        if (!error) {
            int pending=0; HostSocklen n=sizeof(pending);
            if (getsockopt(o->socket,SOL_SOCKET,SO_ERROR,(char *)&pending,&n)<0)
                error=host_error_code(last_host_error());
            else error=host_error_code(pending);
        }
        result=0;
    }
    if (!error || error==NET_INPROGRESS) o->connected_us=monotonic_us();
    release(o); return error ? net_error(error) : result;
}
/* Framed, token-scoped loopback packets. Guest crypto/signature options describe
 * the console endpoint; this test adapter does not implement console protection. */
static int local_transfer(NetObject *o,void *data,uint64_t length,int flags,int receiving,
                          const unsigned char *to,unsigned char *from,uint32_t *from_length) {
    if (!o->bound) return net_error(NET_NOTCONN);
    if (length>65000) return net_error(NET_MSGSIZE);
    unsigned char *packet=malloc(65536);
    if (!packet) return net_error(NET_NOBUFS);
    int result=-1,error=0, attempts=0;
    uint16_t own_vport; memcpy(&own_vport,o->local_address+8,2);
    struct sockaddr_in destination={0}; destination.sin_family=AF_INET;
    LocalPeerEntry destination_peer={0};
    if (!receiving) {
        uint16_t port=0,vport=0;
        if (to) { memcpy(&port,to+2,2); memcpy(&vport,to+8,2); }
        uint32_t peer_ip=0; if (to) memcpy(&peer_ip,to+4,4);
        if (!to || !local_peer_lookup(&o->local_peer,NULL,peer_ip,&destination_peer) || !port ||
            !vport || ntohs(vport)>1024 || ntohs(port)>48000) { free(packet); return net_error(NET_INVAL); }
        destination.sin_addr.s_addr=destination_peer.ip;
        destination.sin_port=htons((uint16_t)(ntohs(port)+ntohs(vport)-1));
        memcpy(packet,"TLP1",4); memcpy(packet+4,destination_peer.token,16);
        memcpy(packet+20,&vport,2); memcpy(packet+22,&own_vport,2);
        if (length) memcpy(packet+24,data,(size_t)length);
    }
    pthread_mutex_lock(&net_lock);
    int timeout=receiving ? o->recv_timeout_us : o->send_timeout_us;
    pthread_mutex_unlock(&net_lock);
    int64_t deadline=timeout>0 ? monotonic_us()+timeout : INT64_MAX;
    for (;;) {
        int nonblock;
        if (object_state(o,&nonblock)) { error=NET_BADF; break; }
        if (receiving) {
            struct sockaddr_in source={0}; HostSocklen n=sizeof(source);
            result=(int)recvfrom(o->socket,(char *)packet,65536,flags&2 ? MSG_PEEK : 0,
                                (struct sockaddr *)&source,&n);
            if (result>=0) {
                uint16_t source_vport=0; if (result>=24) memcpy(&source_vport,packet+22,2);
                LocalPeerEntry remote;
                int valid=result>=24 && !memcmp(packet,"TLP1",4) &&
                    local_peer_lookup(&o->local_peer,NULL,source.sin_addr.s_addr,&remote) &&
                    !memcmp(packet+4,remote.token,16) && !memcmp(packet+20,&own_vport,2) && ntohs(source_vport)>0 &&
                    ntohs(source_vport)<=1024 && ntohs(source.sin_port)>=ntohs(source_vport);
                if (!valid) {
                    if (flags&2) recvfrom(o->socket,(char *)packet,65536,0,NULL,NULL);
                    if (++attempts<64) continue;
                    error=NET_WOULDBLOCK; break;
                }
                source.sin_port=htons((uint16_t)(ntohs(source.sin_port)-ntohs(source_vport)+1));
                result-=24; if ((uint64_t)result>length) result=(int)length;
                if (result) memcpy(data,packet+24,(size_t)result);
                if (from) {
                    unsigned char address[16]={16,2};
                    memcpy(address+2,&source.sin_port,2); memcpy(address+4,&source.sin_addr,4);
                    memcpy(address+8,&source_vport,2);
                    memcpy(from,address,*from_length<16 ? *from_length : 16); *from_length=16;
                }
                break;
            }
        } else {
            LocalPeerEntry current;
            if (!local_peer_lookup(&o->local_peer,NULL,destination_peer.ip,&current) ||
                memcmp(current.token,destination_peer.token,16)) { error=NET_NOTCONN; break; }
            result=(int)sendto(o->socket,(char *)packet,(int)length+24,0,
                              (struct sockaddr *)&destination,sizeof(destination));
            if (result>=0) { result=(int)length; break; }
        }
        error=host_error_code(last_host_error());
        if (error!=NET_WOULDBLOCK || nonblock || (flags&0x80)) break;
        error=wait_socket(o,!receiving,deadline); if (error) break;
    }
    free(packet); return error ? net_error(error) : result;
}
static int32_t transfer(int32_t id,void *data,uint64_t length,int flags,int receiving,
                        const unsigned char *to,uint32_t to_length,unsigned char *from,uint32_t *from_length) {
    if (!enabled()) return net_error(NET_NETUNREACH);
    if (length && !data) return net_error(NET_FAULT);
    if (length>INT_MAX) return net_error(NET_MSGSIZE);
    /* PS4 MSG_DONTWAIT is 0x80 (not the host value). Native sockets are already
     * nonblocking: suppress the guest wait for this call without changing SO_NBIO. */
    if (flags & ~(0x300000 | 0x80 | (receiving ? 2 : 0))) return net_error(NET_OPNOTSUPP);
    if (from && !from_length) return net_error(NET_FAULT);
    struct sockaddr_in destination={0};
    if (to) {
        int error=address_to_host(to,to_length,&destination);
        if (error) return net_error(error);
    }
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    if (o->socket_type==6 && o->local_transport) {
        int32_t r=local_transfer(o,data,length,flags,receiving,to,from,from_length);
        release(o); return r;
    }
    if (flags&0x300000) { release(o); return net_error(NET_OPNOTSUPP); }
    if (o->socket_type==6 && !receiving) {
        pthread_mutex_lock(&net_lock);
        if (!o->p2p_send_reported) {
            fprintf(stderr,"Runtime: P2P socket 0x%x cannot send: peer signaling/framing/protection unavailable\n",id);
            o->p2p_send_reported=1;
        }
        pthread_mutex_unlock(&net_lock);
        release(o); return net_error(NET_OPNOTSUPP);
    }
    if (o->socket_type!=1 && !receiving && length>65507) { release(o); return net_error(NET_MSGSIZE); }
    if (!length && o->socket_type==1) { release(o); return 0; }
    /* Receive a complete native datagram so Windows WSAEMSGSIZE and POSIX truncation
     * have the same guest result: copied bytes, discarding the rest (unless PEEK). */
    unsigned char *packet=NULL;
    if (receiving && o->socket_type==2 && !(packet=malloc(65536))) {
        release(o); return net_error(NET_NOBUFS);
    }
    int host_flags=flags & 2 ? MSG_PEEK : 0;
#ifdef MSG_NOSIGNAL
    if (!receiving) host_flags|=MSG_NOSIGNAL;
#endif
    int result=0, error=0;
    pthread_mutex_lock(&net_lock);
    int timeout=receiving ? o->recv_timeout_us : o->send_timeout_us;
    pthread_mutex_unlock(&net_lock);
    int64_t deadline=timeout>0 ? monotonic_us()+timeout : INT64_MAX;
    for (;;) {
        int nonblock;
        if (object_state(o,&nonblock)) { error=NET_BADF; break; }
        struct sockaddr_in source={0}; HostSocklen source_size=sizeof(source);
        char empty=0;
        if (o->socket_type==6) { result=-1; error=NET_WOULDBLOCK; }
        else {
            if (receiving) result=(int)recvfrom(o->socket,packet ? (char *)packet : data,
                    packet ? 65536 : (int)length,host_flags,(struct sockaddr *)&source,&source_size);
            else if (to) result=(int)sendto(o->socket,data ? data : &empty,(int)length,host_flags,
                                           (struct sockaddr *)&destination,sizeof(destination));
            else result=(int)send(o->socket,data ? data : &empty,(int)length,host_flags);
            error=result<0 ? host_error_code(last_host_error()) : 0;
        }
        if (!error && receiving) {
            if (packet) {
                if ((uint64_t)result>length) result=(int)length;
                if (result) memcpy(data,packet,(size_t)result);
            }
            if (from) address_from_host(&source,from,from_length);
        }
        if (error!=NET_WOULDBLOCK || nonblock || (flags & 0x80)) break;
        error=wait_socket(o,!receiving,deadline);
        if (error) break;
    }
    if (receiving && length) note_stream_end(o,result,error);
    free(packet); release(o); return error ? net_error(error) : result;
}
static ABI int32_t net_send(int32_t id,const void *data,uint64_t length,int flags) {
    return transfer(id,(void *)data,length,flags,0,NULL,0,NULL,NULL);
}
static ABI int32_t net_recv(int32_t id,void *data,uint64_t length,int flags) {
    return transfer(id,data,length,flags,1,NULL,0,NULL,NULL);
}
static ABI int32_t net_sendto(int32_t id,const void *data,uint64_t length,int flags,
                             const unsigned char *address,uint32_t address_length) {
    return transfer(id,(void *)data,length,flags,0,address,address_length,NULL,NULL);
}
static ABI int32_t net_recvfrom(int32_t id,void *data,uint64_t length,int flags,
                               unsigned char *address,uint32_t *address_length) {
    return transfer(id,data,length,flags,1,NULL,0,address,address_length);
}
static ABI int32_t net_close(int32_t id) { return object_close(id,OBJECT_SOCKET); }
int64_t runtime_net_close_descriptor(int fd) {
    return object_close(fd,OBJECT_SOCKET)==0 ? 0 : -EBADF;
}
static ABI int32_t net_shutdown(int32_t id,int how) {
    if (how<0 || how>2) return net_error(NET_INVAL);
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    if (o->socket_type==6) { release(o); return net_error(NET_NOTCONN); }
    int result=shutdown(o->socket,how);
    int error=result<0 ? host_error_code(last_host_error()) : 0;
    release(o); return error ? net_error(error) : result;
}
/* PS4 integer socket options. 0x1105/0x1106 are signed microseconds (<=0 disables),
 * not the host's timeval or Windows milliseconds. The sockets stay nonblocking;
 * transfer() enforces these deadlines without preventing close/term cancellation.
 * See shadPS4 src/core/libraries/net/net.cpp's sceNetSetsockopt translation. */
static int integer_option(int level,int option,int setting) {
    if (level==6) return option==1; /* TCP_NODELAY */
    return level==0xffff && (option==0x1200 || option==0x1105 || option==0x1106 ||
                             option==4 || option==0x20 || option==0x1001 || option==0x1002 ||
                             option==0x20000 || option==0x40000 ||
                             (!setting && (option==0x1007 || option==0x1008)));
}
static int native_integer_option(int option) {
    switch (option) {
    case 4: return SO_REUSEADDR;
    case 0x20: return SO_BROADCAST;
    case 0x1001: return SO_SNDBUF;
    case 0x1002: return SO_RCVBUF;
    default: return SO_ERROR;
    }
}
static ABI int32_t net_setsockopt(int32_t id,int level,int option,const void *value,uint32_t size) {
    if (!value) return net_error(NET_FAULT);
    if (!integer_option(level,option,1)) return net_error(NET_NOPROTOOPT);
    if (size!=4) return net_error(NET_INVAL);
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    int32_t v; memcpy(&v,value,4);
    int error=0;
    pthread_mutex_lock(&net_lock);
    if (o->closing) error=NET_BADF;
    else if (level==6) {
        int host=v!=0;
        if (o->socket_type!=1) error=NET_NOPROTOOPT;
        else if (setsockopt(o->socket,IPPROTO_TCP,TCP_NODELAY,(const char *)&host,sizeof(host))<0)
            error=host_error_code(last_host_error());
    } else if (option==0x1200) o->nonblock=v!=0;
    else if (option==0x1105) o->send_timeout_us=v>0 ? v : 0;
    else if (option==0x1106) o->recv_timeout_us=v>0 ? v : 0;
    else if (option==0x20000 || option==0x40000) {
        if (o->socket_type!=6) error=NET_NOPROTOOPT;
        else if (option==0x20000) o->crypto=v!=0;
        else o->signature=v!=0;
    } else if ((option==0x1001 || option==0x1002) && v<=0) error=NET_INVAL;
    else if (o->socket_type==6) {
        if (option==4) o->reuseaddr=v!=0;
        else if (option==0x1001) o->send_buffer=v;
        else if (option==0x1002) o->recv_buffer=v;
        else error=NET_NOPROTOOPT;
    } else {
        int host=(option==4 || option==0x20) ? v!=0 : v;
        if (setsockopt(o->socket,SOL_SOCKET,native_integer_option(option),(const char *)&host,sizeof(host))<0)
            error=host_error_code(last_host_error());
    }
    pthread_mutex_unlock(&net_lock);
    release(o); return error ? net_error(error) : 0;
}
static ABI int32_t net_getsockopt(int32_t id,int level,int option,void *value,uint32_t *size) {
    if (!value || !size) return net_error(NET_FAULT);
    if (!integer_option(level,option,0)) return net_error(NET_NOPROTOOPT);
    if (*size<4) return net_error(NET_INVAL);
    NetObject *o=acquire(id,OBJECT_SOCKET);
    if (!o) return net_error(NET_BADF);
    int v=0, error=0;
    pthread_mutex_lock(&net_lock);
    if (o->closing) error=NET_BADF;
    else if (level==0xffff && option==0x1200) v=o->nonblock;
    else if (level==0xffff && option==0x1105) v=o->send_timeout_us;
    else if (level==0xffff && option==0x1106) v=o->recv_timeout_us;
    else if (level==0xffff && option==0x1008) v=o->socket_type;
    else if (level==0xffff && (option==0x20000 || option==0x40000)) {
        if (o->socket_type!=6) error=NET_NOPROTOOPT;
        else v=option==0x20000 ? o->crypto : o->signature;
    } else if (level==0xffff && o->socket_type==6) {
        if (option==4) v=o->reuseaddr;
        else if (option==0x1001) v=o->send_buffer;
        else if (option==0x1002) v=o->recv_buffer;
        else if (option==0x1007) v=0;
        else error=NET_NOPROTOOPT;
    } else if (level==6 && o->socket_type!=1) error=NET_NOPROTOOPT;
    else {
        HostSocklen n=sizeof(v);
        if (getsockopt(o->socket,level==6 ? IPPROTO_TCP : SOL_SOCKET,
                       level==6 ? TCP_NODELAY : native_integer_option(option),(char *)&v,&n)<0)
            error=host_error_code(last_host_error());
        else if (level==0xffff && option==0x1007) v=host_error_code(v);
    }
    pthread_mutex_unlock(&net_lock);
    if (!error) { int32_t guest=v; memcpy(value,&guest,4); *size=4; }
    release(o); return error ? net_error(error) : 0;
}
/* libkernel uses the same guest socket IDs and option ABI, but returns -1 and
 * sets libc errno. Keep sceNetErrnoLoc in sync too: the game uses both APIs. */
static int32_t posix_net_result(int32_t result) {
    if (result>=0) return result;
    *runtime_errno()=net_errno;
    return -1;
}
static ABI int32_t posix_net_setsockopt(int32_t id,int level,int option,const void *value,uint32_t size) {
    return posix_net_result(net_setsockopt(id,level,option,value,size));
}
static ABI int32_t posix_net_getsockopt(int32_t id,int level,int option,void *value,uint32_t *size) {
    return posix_net_result(net_getsockopt(id,level,option,value,size));
}
static ABI uint16_t net_htons(uint16_t v) { return htons(v); }
static ABI uint16_t net_ntohs(uint16_t v) { return ntohs(v); }
static ABI uint32_t net_htonl(uint32_t v) { return htonl(v); }
static ABI uint32_t net_ntohl(uint32_t v) { return ntohl(v); }
static ABI uint64_t net_htonll(uint64_t v) { return __builtin_bswap64(v); }
static ABI int32_t net_pton(int af,const char *src,void *dst) {
    if (af!=2) return net_error(NET_AFNOSUPPORT);
    if (!src || !dst) return net_error(NET_FAULT);
    return inet_pton(AF_INET,src,dst);
}
static ABI const char *net_ntop(int af,const void *src,char *dst,uint32_t size) {
    if (af!=2) { net_error(NET_AFNOSUPPORT); return NULL; }
    if (!src || !dst) { net_error(NET_FAULT); return NULL; }
    const char *result=inet_ntop(AF_INET,src,dst,size);
    if (!result) net_error(host_error_code(last_host_error()));
    return result;
}
static const RuntimeExport exports[]={
    {"sceNetInit",net_init}, {"sceNetTerm",net_term}, {"sceNetErrnoLoc",net_errno_loc},
    {"sceNetPoolCreate",net_pool_create}, {"sceNetPoolDestroy",net_pool_destroy},
    {"sceNetResolverCreate",net_resolver_create}, {"sceNetResolverDestroy",net_resolver_destroy},
    {"sceNetResolverStartNtoa",net_resolve}, {"sceNetResolverStartAton",net_unsupported},
    {"sceNetSocket",net_socket}, {"sceNetSocketClose",net_close},
    {"sceNetConnect",net_connect}, {"sceNetSend",net_send}, {"sceNetRecv",net_recv},
    {"sceNetShutdown",net_shutdown}, {"sceNetSocketAbort",net_unsupported},
    {"sceNetSetsockopt",net_setsockopt}, {"sceNetGetsockopt",net_getsockopt},
    {"setsockopt",posix_net_setsockopt}, {"getsockopt",posix_net_getsockopt},
    {"sceNetBind",net_bind}, {"sceNetListen",net_unsupported}, {"sceNetAccept",net_unsupported},
    {"sceNetSendto",net_sendto}, {"sceNetRecvfrom",net_recvfrom},
    {"sceNetGetsockname",net_getsockname}, {"sceNetGetpeername",net_getpeername},
    {"sceNetEpollCreate",net_epoll_create}, {"sceNetEpollDestroy",net_epoll_destroy},
    {"sceNetEpollControl",net_epoll_control}, {"sceNetEpollWait",net_epoll_wait}, {"sceNetEpollAbort",net_epoll_abort},
    {"sceNetHtons",net_htons}, {"sceNetNtohs",net_ntohs}, {"sceNetHtonl",net_htonl}, {"sceNetNtohl",net_ntohl},
    {"sceNetHtonll",net_htonll}, {"sceNetNtohll",net_htonll},
    {"sceNetInetPton",net_pton}, {"sceNetInetNtop",net_ntop},
};
uintptr_t runtime_net_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
// Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-12-28, 2026-12-29. See CHANGES.md.
