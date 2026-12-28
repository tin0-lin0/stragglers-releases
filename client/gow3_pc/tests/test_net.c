/* Real localhost TCP server -> PS4 ABI client. No game files or external service needed. */
#undef NDEBUG
#include "../src/runtime_net.c"
#include <assert.h>
#include <stdio.h>

static __thread int32_t test_libc_errno;
int32_t *runtime_errno(void) { return &test_libc_errno; }

static const struct { const char *nid, *symbol; } imports[]={
#include "../src/import_names.inc"
};
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) {
    for (size_t i=0;i<sizeof(imports)/sizeof(*imports);++i)
        if (!strcmp(imports[i].nid,nid))
            for (size_t j=0;j<count;++j)
                if (!strcmp(table[j].name,imports[i].symbol)) return (uintptr_t)table[j].function;
    return 0;
}
static void set_enabled(int value) {
#ifdef _WIN32
    _putenv_s("GOW3_NET_ENABLE",value ? "1" : "");
#else
    if (value) setenv("GOW3_NET_ENABLE","1",1); else unsetenv("GOW3_NET_ENABLE");
#endif
}
static int32_t error_value(int error) { return (int32_t)(0x80410100u | (uint32_t)error); }
static void check_error(int32_t result,int error) {
    assert(result==error_value(error)); assert(*net_errno_loc()==error);
}
static HostSocket listener(uint16_t *port,int listening) {
    HostSocket s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    assert(s!=HOST_INVALID);
    struct sockaddr_in a={0}; a.sin_family=AF_INET; a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(bind(s,(struct sockaddr *)&a,sizeof(a))==0);
    HostSocklen n=sizeof(a);
    assert(getsockname(s,(struct sockaddr *)&a,&n)==0);
    *port=a.sin_port;
    if (listening) assert(listen(s,4)==0);
    return s;
}
static void guest_address(unsigned char out[16],uint16_t port,uint32_t address) {
    memset(out,0,16); out[0]=16; out[1]=2;
    memcpy(out+2,&port,2); memcpy(out+4,&address,4);
}
static unsigned char payload[32768];
typedef struct {
    HostSocket listener;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int accepted, go, done;
} Server;
static void *echo_server(void *arg) {
    Server *s=arg;
    HostSocket peer=accept(s->listener,NULL,NULL);
    assert(peer!=HOST_INVALID);
    pthread_mutex_lock(&s->lock);
    s->accepted=1; pthread_cond_broadcast(&s->cond);
    while (!s->go) pthread_cond_wait(&s->cond,&s->lock);
    pthread_mutex_unlock(&s->lock);
    unsigned char buffer[sizeof(payload)]; size_t total=0;
    while (total<sizeof(buffer)) {
        size_t chunk=sizeof(buffer)-total; if (chunk>37) chunk=37;
        int n=(int)recv(peer,(char *)buffer+total,(int)chunk,0);
        assert(n>0); total+=(size_t)n;
    }
    assert(!memcmp(buffer,payload,sizeof(buffer)));
    /* EOF after the client's send-half shutdown, while the return path stays usable. */
    char byte; assert(recv(peer,&byte,1,0)==0);
    total=0;
    while (total<sizeof(buffer)) {
        size_t chunk=sizeof(buffer)-total; if (chunk>71) chunk=71;
        int n=(int)send(peer,(char *)buffer+total,(int)chunk,0);
        assert(n>0); total+=(size_t)n;
    }
    assert(shutdown(peer,1)==0);
    host_close(peer);
    pthread_mutex_lock(&s->lock); s->done=1; pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->lock);
    return NULL;
}
static void *errno_thread(void *unused) {
    (void)unused;
    check_error(net_close(-123),NET_BADF);
    return NULL;
}
typedef struct { int32_t id, result; } Reader;
static void *blocked_reader(void *arg) {
    Reader *r=arg; char byte;
    r->result=net_recv(r->id,&byte,1,0);
    return NULL;
}
static void wait_for_reader(int32_t id) {
    for (int attempt=0;attempt<2000;++attempt) {
        int active=0;
        pthread_mutex_lock(&net_lock);
        for (int i=0;i<NET_OBJECTS;++i)
            if (objects[i].id==id && objects[i].refs) active=1;
        pthread_mutex_unlock(&net_lock);
        if (active) return;
#ifdef _WIN32
        Sleep(1);
#else
        struct timespec delay={0,1000000}; nanosleep(&delay,NULL);
#endif
    }
    assert(!"reader did not start");
}
typedef struct { int id, result; } EpollWait;
static void *epoll_wait_thread(void *arg) {
    EpollWait *w=arg; NetEpollEvent event;
    w->result=net_epoll_wait(w->id,&event,1,-1);
    return NULL;
}
static void test_epoll(void) {
    puts("net test: epoll readiness, timeout, control, abort and destruction");
    assert(runtime_net_resolve("ZVw46bsasAk#libSceNet")== (uintptr_t)net_epoll_control);
    assert(runtime_net_resolve("drjIbDbA7UQ#libSceNet")== (uintptr_t)net_epoll_wait);
    assert(runtime_net_resolve("w21YgGGNtBk#libSceNet")== (uintptr_t)net_epoll_abort);
    int ep=net_epoll_create("test",0); assert(ep>0);
    NetEpollEvent out[2], event={NET_EPOLLIN,0,0,UINT64_C(0x123456789abcdef0)};
    memset(out,0x55,sizeof(out));
    check_error(net_epoll_wait(-1,out,1,0),NET_BADF);
    check_error(net_epoll_wait(ep,NULL,1,0),NET_INVAL);
    check_error(net_epoll_wait(ep,out,0,0),NET_INVAL);
    assert(net_epoll_wait(ep,out,1,0)==0 && out[0].events==0x55555555);
    int64_t start=monotonic_us();
    assert(net_epoll_wait(ep,out,1,20000)==0 && monotonic_us()-start>=20000);
    check_error(net_epoll_abort(ep,0),15);
    assert(net_epoll_abort(ep,1)==0);
    check_error(net_epoll_wait(ep,out,1,0),4);
    assert(net_epoll_wait(ep,out,1,0)==0);

    uint16_t port; HostSocket listening=listener(&port,1);
    unsigned char addr[16]; guest_address(addr,port,htonl(INADDR_LOOPBACK));
    int client=net_socket("epoll",2,1,0); assert(client>0);
    int mode=1; assert(net_setsockopt(client,0xffff,0x1200,&mode,4)==0);
    event.events=NET_EPOLLOUT;
    assert(net_epoll_control(ep,1,client,&event)==0);
    check_error(net_epoll_control(ep,1,client,&event),17);
    check_error(net_epoll_control(ep,2,client,NULL),NET_INVAL);
    int r=net_connect(client,addr,16); assert(r==0 || r==error_value(NET_INPROGRESS));
    assert(net_epoll_wait(ep,out,1,2000000)==1);
    assert(out[0].events & NET_EPOLLOUT);
    assert(out[0].ident==(uint64_t)client && out[0].data==event.data && out[0].pad==0);
    int error=-1; uint32_t size=4;
    assert(net_getsockopt(client,0xffff,0x1007,&error,&size)==0 && error==0);
    HostSocket peer=accept(listening,NULL,NULL); assert(peer!=HOST_INVALID);
    event.events=NET_EPOLLIN; event.data=0xabcdef;
    assert(net_epoll_control(ep,2,client,&event)==0);
    assert(net_epoll_wait(ep,out,1,0)==0);
    assert(send(peer,"hello",5,0)==5);
    assert(net_epoll_wait(ep,out,1,2000000)==1 && out[0].events==NET_EPOLLIN && out[0].data==event.data);
    assert(net_epoll_wait(ep,out,1,0)==1); /* level triggered until drained */
    char data[8]; assert(net_recv(client,data,8,0)==5 && !memcmp(data,"hello",5));
    assert(net_epoll_wait(ep,out,1,0)==0);
    /* Factions leaves OUT registered while waiting for a reply. OUT must not hide IN. */
    event.events=NET_EPOLLIN|NET_EPOLLOUT|NET_EPOLLERR;
    assert(net_epoll_control(ep,2,client,&event)==0);
    assert(send(peer,"reply",5,0)==5);
    int64_t until=monotonic_us()+2000000;
    do {
        assert(net_epoll_wait(ep,out,1,2000000)==1);
    } while (!(out[0].events & NET_EPOLLIN) && monotonic_us()<until);
    assert((out[0].events & (NET_EPOLLIN|NET_EPOLLOUT))==(NET_EPOLLIN|NET_EPOLLOUT));
    assert(net_recv(client,data,8,0x80)==5 && !memcmp(data,"reply",5));
    event.events=NET_EPOLLIN;
    assert(net_epoll_control(ep,3,client,NULL)==0);
    check_error(net_epoll_control(ep,3,client,NULL),NET_BADF);
    /* MOD of a missing registration inserts it. */
    assert(net_epoll_control(ep,2,client,&event)==0);
    assert(shutdown(peer,1)==0);
    assert(net_epoll_wait(ep,out,1,2000000)==1 && (out[0].events & NET_EPOLLHUP));
    assert(net_recv(client,data,1,0)==0);
    assert(net_close(client)==0);
    assert(net_epoll_wait(ep,out,1,0)==1 && out[0].events==NET_EPOLLHUP);
    assert(net_epoll_wait(ep,out,1,0)==0);
    host_close(peer); host_close(listening);

    /* Refused asynchronous connects surface ERR; polling must not consume SO_ERROR. */
    HostSocket refused=listener(&port,0);
    guest_address(addr,port,htonl(INADDR_LOOPBACK));
    client=net_socket("epoll-refused",2,1,0); assert(client>0);
    assert(net_setsockopt(client,0xffff,0x1200,&mode,4)==0);
    event.events=NET_EPOLLIN|NET_EPOLLOUT;
    assert(net_epoll_control(ep,1,client,&event)==0);
    r=net_connect(client,addr,16); assert(r==error_value(NET_INPROGRESS) || r==error_value(NET_CONNREFUSED));
    assert(net_epoll_wait(ep,out,1,3000000)==1 && (out[0].events & NET_EPOLLERR));
    size=4; assert(net_getsockopt(client,0xffff,0x1007,&error,&size)==0);
    assert(error==NET_CONNREFUSED);
    assert(net_close(client)==0); host_close(refused);
    assert(net_epoll_wait(ep,out,1,0)==1);

    /* Truncation rotates among ready sockets rather than starving later registrations. */
    listening=listener(&port,1); guest_address(addr,port,htonl(INADDR_LOOPBACK));
    int clients[2]; HostSocket peers[2];
    for (int i=0;i<2;++i) {
        clients[i]=net_socket("fair",2,1,0); assert(clients[i]>0);
        assert(net_connect(clients[i],addr,16)==0);
        peers[i]=accept(listening,NULL,NULL); assert(peers[i]!=HOST_INVALID);
        event.events=NET_EPOLLOUT; event.data=(uint64_t)i;
        assert(net_epoll_control(ep,1,clients[i],&event)==0);
    }
    assert(net_epoll_wait(ep,out,1,2000000)==1); uint64_t first=out[0].ident;
    assert(net_epoll_wait(ep,out,1,2000000)==1 && out[0].ident!=first);
    assert(net_close(clients[1])==0);
    assert(net_epoll_wait(ep,out,1,0)==1 && out[0].ident==(uint64_t)clients[1] && out[0].events==NET_EPOLLHUP);
    assert(net_epoll_wait(ep,out,1,0)==1 && out[0].ident==(uint64_t)clients[0]);
    assert(net_epoll_control(ep,3,clients[0],NULL)==0); net_close(clients[0]);
    for (int i=0;i<2;++i) host_close(peers[i]);
    host_close(listening);

    /* Empty infinite waits release the lock and can be interrupted/destroyed. */
    for (int destroy=0;destroy<2;++destroy) {
        EpollWait wait={ep,123}; pthread_t thread;
        assert(pthread_create(&thread,NULL,epoll_wait_thread,&wait)==0);
        /* A held reference precedes registration, so check the actual waiter list. */
        for (;;) {
            pthread_mutex_lock(&net_lock);
            int waiting=0;
            for (int i=0;i<NET_OBJECTS;++i)
                if (objects[i].id==ep && objects[i].epoll && objects[i].epoll->waiters) waiting=1;
            pthread_mutex_unlock(&net_lock);
            if (waiting) break;
#ifdef _WIN32
            Sleep(1);
#else
            struct timespec pause={0,1000000}; nanosleep(&pause,NULL);
#endif
        }
        assert((destroy ? net_epoll_destroy(ep) : net_epoll_abort(ep,0))==0);
        assert(pthread_join(thread,NULL)==0 && wait.result==error_value(4));
    }
    check_error(net_epoll_wait(ep,out,1,0),NET_BADF);
}
static void *posix_option_error_thread(void *unused) {
    (void)unused; int value=1;
    assert(posix_net_setsockopt(-1,6,1,&value,4)==-1);
    assert(*runtime_errno()==NET_BADF && *net_errno_loc()==NET_BADF);
    return NULL;
}
static void test_socket_options(void) {
    puts("net test: POSIX socket options, native TCP_NODELAY and transfer deadlines");
    typedef int32_t (ABI *SetOption)(int32_t,int,int,const void *,uint32_t);
    typedef int32_t (ABI *GetOption)(int32_t,int,int,void *,uint32_t *);
    SetOption set=(SetOption)runtime_net_resolve("fFxGkxF2bVo#libkernel");
    GetOption get=(GetOption)runtime_net_resolve("6O8EwYOgH9Y#libkernel");
    assert(set==posix_net_setsockopt && get==posix_net_getsockopt);
    uint16_t port; HostSocket listening=listener(&port,1);
    unsigned char addr[16]; guest_address(addr,port,htonl(INADDR_LOOPBACK));
    int client=net_socket("options",2,1,0); assert(client>0);
    for (int value=0;value<=1;++value) {
        assert(set(client,6,1,&value,4)==0);
        int result=-1; uint32_t size=4;
        assert(get(client,6,1,&result,&size)==0 && result==value && size==4);
        NetObject *o=acquire(client,OBJECT_SOCKET); assert(o);
        HostSocklen length=sizeof(result); result=0;
        assert(getsockopt(o->socket,IPPROTO_TCP,TCP_NODELAY,(char *)&result,&length)==0);
        assert(result==value); release(o);
    }
    int value=40000; /* PS4 timeout unit is microseconds, including the POSIX alias. */
    assert(set(client,0xffff,0x1106,&value,4)==0);
    int result=-1; uint32_t size=8;
    struct { int32_t value; uint32_t guard; } output={-1,0xfeedface};
    assert(get(client,0xffff,0x1106,&output,&size)==0);
    assert(output.value==value && size==4 && output.guard==0xfeedface);
    size=3; result=-1;
    assert(get(client,0xffff,0x1106,&result,&size)==-1 && result==-1 && size==3);
    assert(*runtime_errno()==NET_INVAL && *net_errno_loc()==NET_INVAL);
    assert(set(client,6,1,&value,3)==-1 && *runtime_errno()==NET_INVAL);
    assert(set(client,6,1,NULL,4)==-1 && *runtime_errno()==NET_FAULT);
    assert(set(client,0xffff,0x1007,&value,4)==-1 && *runtime_errno()==NET_NOPROTOOPT);
    assert(set(client,0xffff,0x7fff,&value,4)==-1 && *runtime_errno()==NET_NOPROTOOPT);
    pthread_t thread;
    assert(pthread_create(&thread,NULL,posix_option_error_thread,NULL)==0);
    assert(pthread_join(thread,NULL)==0);
    assert(*runtime_errno()==NET_NOPROTOOPT && *net_errno_loc()==NET_NOPROTOOPT);
    assert(net_connect(client,addr,16)==0);
    HostSocket peer=accept(listening,NULL,NULL); assert(peer!=HOST_INVALID);
    char byte; int64_t start=monotonic_us();
    check_error(net_recv(client,&byte,1,0),NET_WOULDBLOCK);
    assert(monotonic_us()-start>=40000 && monotonic_us()-start<2000000);
    /* A timeout does not poison the socket, and a partial receive returns immediately. */
    assert(send(peer,"ok",2,0)==2);
    char buffer[8]; assert(net_recv(client,buffer,sizeof(buffer),0)==2 && !memcmp(buffer,"ok",2));
    value=1000000; assert(set(client,0xffff,0x1106,&value,4)==0);
    value=1; assert(set(client,0xffff,0x1200,&value,4)==0);
    start=monotonic_us(); check_error(net_recv(client,&byte,1,0),NET_WOULDBLOCK);
    assert(monotonic_us()-start<500000); /* nonblocking ignores the receive deadline */
    value=0; assert(set(client,0xffff,0x1200,&value,4)==0);
    /* MSG_DONTWAIT is per call, including PEEK, and must not wait for SO_RCVTIMEO. */
    start=monotonic_us(); check_error(net_recv(client,&byte,1,0x80),NET_WOULDBLOCK);
    assert(monotonic_us()-start<500000);
    start=monotonic_us(); check_error(net_recv(client,&byte,1,0x82),NET_WOULDBLOCK);
    assert(monotonic_us()-start<500000);
    size=4; assert(get(client,0xffff,0x1200,&result,&size)==0 && result==0);
    value=40000; assert(set(client,0xffff,0x1106,&value,4)==0);
    start=monotonic_us(); check_error(net_recv(client,&byte,1,0),NET_WOULDBLOCK);
    assert(monotonic_us()-start>=40000); /* the next ordinary call still blocks */
    assert(send(peer,"peek",4,0)==4);
    int ep=net_epoll_create("dontwait",0); assert(ep>0);
    NetEpollEvent event={NET_EPOLLIN,0,0,0}, ready;
    assert(net_epoll_control(ep,1,client,&event)==0);
    assert(net_epoll_wait(ep,&ready,1,2000000)==1);
    assert(net_recv(client,buffer,4,0x82)==4 && !memcmp(buffer,"peek",4));
    assert(net_recv(client,buffer,4,0x80)==4 && !memcmp(buffer,"peek",4));
    check_error(net_recv(client,&byte,1,0x80),NET_WOULDBLOCK);
    assert(net_epoll_destroy(ep)==0);
    assert(net_send(client,"out",3,0x80)==3);
    assert(recv(peer,buffer,3,MSG_WAITALL)==3 && !memcmp(buffer,"out",3));
    check_error(net_send(-1,&byte,1,0x80),NET_BADF);
    check_error(net_send(client,&byte,1,0x82),NET_OPNOTSUPP);
    check_error(net_recv(client,&byte,1,0x84),NET_OPNOTSUPP);
    /* Force send backpressure with a small host send buffer and a peer that never reads. */
    NetObject *o=acquire(client,OBJECT_SOCKET); assert(o);
    int small=4096;
    assert(setsockopt(o->socket,SOL_SOCKET,SO_SNDBUF,(const char *)&small,sizeof(small))==0);
    release(o);
    value=40000; assert(set(client,0xffff,0x1105,&value,4)==0);
    size=4; assert(get(client,0xffff,0x1105,&result,&size)==0 && result==value);
    unsigned char data[65536]={0}; int timed_out=0;
    int64_t limit=monotonic_us()+5000000;
    while (monotonic_us()<limit) {
        start=monotonic_us(); int sent=net_send(client,data,sizeof(data),0);
        if (sent==error_value(NET_WOULDBLOCK)) {
            assert(monotonic_us()-start>=40000); timed_out=1; break;
        }
        assert(sent>0);
    }
    assert(timed_out);
    value=1000000; assert(set(client,0xffff,0x1105,&value,4)==0);
    int would_block=0; limit=monotonic_us()+5000000;
    while (monotonic_us()<limit) {
        start=monotonic_us(); int sent=net_send(client,data,sizeof(data),0x80);
        assert(monotonic_us()-start<500000);
        if (sent==error_value(NET_WOULDBLOCK)) { would_block=1; break; }
        assert(sent>0);
    }
    assert(would_block);
    size=4; assert(get(client,0xffff,0x1200,&result,&size)==0 && result==0);
    for (int option=0x1105;option<=0x1106;++option) {
        value=-1; assert(set(client,0xffff,option,&value,4)==0);
        size=4; assert(get(client,0xffff,option,&result,&size)==0 && result==0);
        value=0; assert(set(client,0xffff,option,&value,4)==0);
    }
    /* A zero timeout waits until close, with no native handle reused under the reader. */
    Reader reader={client,0};
    assert(pthread_create(&thread,NULL,blocked_reader,&reader)==0);
    wait_for_reader(client); assert(net_close(client)==0);
    assert(pthread_join(thread,NULL)==0);
    assert(reader.result==0 || reader.result==error_value(NET_BADF) || reader.result==error_value(58) ||
           reader.result==error_value(NET_CONNRESET));
    assert(set(client,6,1,&value,4)==-1 && *runtime_errno()==NET_BADF);
    host_close(peer); host_close(listening);
}
static void test_datagrams(void) {
    puts("net test: UDP boundaries, address ABI, empty packets, epoll; P2P endpoint reservation");
    assert(runtime_net_resolve("bErx49PgxyY#libSceNet")== (uintptr_t)net_bind);
    assert(runtime_net_resolve("gvD1greCu0A#libSceNet")== (uintptr_t)net_sendto);
    assert(runtime_net_resolve("304ooNZxWDY#libSceNet")== (uintptr_t)net_recvfrom);
    assert(runtime_net_resolve("hoOAofhhRvE#libSceNet")== (uintptr_t)net_getsockname);
    assert(runtime_net_resolve("TCkRD0DWNLg#libSceNet")== (uintptr_t)net_getpeername);
    HostSocket peer=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP); assert(peer!=HOST_INVALID);
    struct sockaddr_in host={0}; host.sin_family=AF_INET; host.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(bind(peer,(struct sockaddr *)&host,sizeof(host))==0);
    HostSocklen host_size=sizeof(host); assert(getsockname(peer,(struct sockaddr *)&host,&host_size)==0);
    unsigned char remote[16], local[16]; guest_address(remote,host.sin_port,host.sin_addr.s_addr);
    int client=net_socket("udp",2,2,17); assert(client>0);
    guest_address(local,0,htonl(INADDR_LOOPBACK));
    assert(net_bind(client,local,16)==0);
    uint32_t size=16; assert(net_getsockname(client,local,&size)==0 && size==16 && local[0]==16 && local[1]==2);
    struct sockaddr_in target={0}; target.sin_family=AF_INET;
    memcpy(&target.sin_port,local+2,2); memcpy(&target.sin_addr,local+4,4);
    int value=1; assert(posix_net_setsockopt(client,0xffff,4,&value,4)==0);
    check_error(net_setsockopt(client,0xffff,0x20000,&value,4),NET_NOPROTOOPT);
    value=32768; assert(net_setsockopt(client,0xffff,0x1002,&value,4)==0);
    size=4; value=0; assert(net_getsockopt(client,0xffff,0x1002,&value,&size)==0 && value>=32768);
    unsigned char binary[]={0,1,255,3,4,0,6};
    assert(net_sendto(client,binary,sizeof(binary),0x80,remote,16)==sizeof(binary));
    fd_set readable; FD_ZERO(&readable); FD_SET(peer,&readable);
    struct timeval timeout={2,0}; assert(select((int)peer+1,&readable,NULL,NULL,&timeout)==1);
    char buffer[32]={0}; assert(recv(peer,buffer,sizeof(buffer),0)==sizeof(binary));
    assert(!memcmp(buffer,binary,sizeof(binary)));
    int ep=net_epoll_create("udp",0); assert(ep>0);
    NetEpollEvent event={NET_EPOLLIN,0,0,55}, out;
    assert(net_epoll_control(ep,1,client,&event)==0);
    /* Empty UDP packets are readable data, never stream EOF/HUP. */
    assert(sendto(peer,"",0,0,(struct sockaddr *)&target,sizeof(target))==0);
    assert(net_epoll_wait(ep,&out,1,2000000)==1 && out.events==NET_EPOLLIN);
    struct { unsigned char address[16]; uint32_t guard; } from={{0},0xdeadbeef};
    size=16; assert(net_recvfrom(client,buffer,sizeof(buffer),0x80,from.address,&size)==0);
    assert(size==16 && from.guard==0xdeadbeef && !memcmp(from.address+2,remote+2,6));
    assert(net_epoll_wait(ep,&out,1,0)==0);
    assert(sendto(peer,(char *)binary,sizeof(binary),0,(struct sockaddr *)&target,sizeof(target))==sizeof(binary));
    assert(net_epoll_wait(ep,&out,1,2000000)==1 && out.events==NET_EPOLLIN);
    size=4; memset(from.address,0xaa,16);
    assert(net_recvfrom(client,buffer,3,0x82,from.address,&size)==3 && !memcmp(buffer,binary,3));
    assert(size==16 && from.address[4]==0xaa && from.guard==0xdeadbeef);
    assert(net_recv(client,buffer,3,0x80)==3 && !memcmp(buffer,binary,3));
    check_error(net_recv(client,buffer,sizeof(buffer),0x80),NET_WOULDBLOCK); /* remainder discarded */
    value=20000; assert(net_setsockopt(client,0xffff,0x1106,&value,4)==0);
    int64_t start=monotonic_us(); check_error(net_recv(client,buffer,1,0),NET_WOULDBLOCK);
    assert(monotonic_us()-start>=20000);
    assert(net_connect(client,remote,16)==0);
    size=16; assert(net_getpeername(client,from.address,&size)==0 && !memcmp(from.address+2,remote+2,6));
    assert(net_send(client,NULL,0,0)==0); /* zero-byte send must emit a datagram */
    FD_ZERO(&readable); FD_SET(peer,&readable); timeout=(struct timeval){2,0};
    assert(select((int)peer+1,&readable,NULL,NULL,&timeout)==1 && recv(peer,buffer,sizeof(buffer),0)==0);
    assert(net_close(client)==0 && net_epoll_destroy(ep)==0);

    int p2p=net_socket("p2p",2,6,0), other=net_socket("other",2,6,0);
    assert(p2p>0 && other>0);
    value=1; assert(posix_net_setsockopt(p2p,0xffff,0x20000,&value,4)==0);
    assert(posix_net_setsockopt(p2p,0xffff,0x40000,&value,4)==0);
    size=4; value=0; assert(net_getsockopt(p2p,0xffff,0x20000,&value,&size)==0 && value==1);
    size=4; assert(net_getsockopt(p2p,0xffff,0x1008,&value,&size)==0 && value==6);
    guest_address(local,htons(3658),0); local[8]=0; local[9]=1;
    assert(net_bind(p2p,local,16)==0);
    check_error(net_bind(other,local,16),48);
    local[9]=2; assert(net_bind(other,local,16)==0); /* shared physical port, distinct virtual ports */
    size=16; assert(net_getsockname(p2p,from.address,&size)==0 && from.address[9]==1);
    check_error(net_sendto(p2p,binary,sizeof(binary),0,remote,16),NET_OPNOTSUPP);
    FD_ZERO(&readable); FD_SET(peer,&readable); timeout=(struct timeval){0,20000};
    assert(select((int)peer+1,&readable,NULL,NULL,&timeout)==0); /* no plaintext leaked */
    check_error(net_recv(p2p,buffer,1,0x80),NET_WOULDBLOCK);
    ep=net_epoll_create("p2p",0); assert(ep>0);
    assert(net_epoll_control(ep,1,p2p,&event)==0 && net_epoll_wait(ep,&out,1,0)==0);
    Reader reader={p2p,123}; pthread_t thread;
    assert(pthread_create(&thread,NULL,blocked_reader,&reader)==0); wait_for_reader(p2p);
    assert(net_close(p2p)==0 && pthread_join(thread,NULL)==0 && reader.result==error_value(NET_BADF));
    assert(net_epoll_wait(ep,&out,1,0)==1 && out.events==NET_EPOLLHUP);
    assert(net_epoll_destroy(ep)==0 && net_close(other)==0);
    p2p=net_socket("again",2,6,0); assert(p2p>0);
    local[9]=1; assert(net_bind(p2p,local,16)==0 && net_close(p2p)==0);
    host_close(peer);
}
static int test_local_peer_process(void) {
    LocalPeerConfig config; assert(local_peer_config(&config)==1);
    int s=net_socket("local-peer",2,6,0); assert(s>0);
    unsigned char address[16],remote[16],source[16],payload[512],received[512];
    for (int i=0;i<512;++i) payload[i]=(unsigned char)i;
    guest_address(address,htons(3658),0); address[9]=1;
    guest_address(remote,htons(3658),config.peer_ip); remote[9]=1;
    assert(net_bind(s,address,16)==0);
    int value=1; assert(net_setsockopt(s,0xffff,0x20000,&value,4)==0);
    assert(net_setsockopt(s,0xffff,0x40000,&value,4)==0);
    int ep=net_epoll_create("peer",0);
    NetEpollEvent event={.events=NET_EPOLLIN,.data=123},out;
    assert(net_epoll_control(ep,1,s,&event)==0);
    /* Noise from the expected IP still needs the correct session token/vport. */
    NetObject *native=acquire(s,OBJECT_SOCKET); assert(native);
    unsigned char noise[24]={0}; memcpy(noise,"TLP1",4);
    memcpy(noise+4,config.token,16); noise[4]^=1; noise[21]=noise[23]=1;
    struct sockaddr_in dest={0}; dest.sin_family=AF_INET;
    dest.sin_addr.s_addr=config.peer_ip; dest.sin_port=htons(3658);
    assert(sendto(native->socket,(char *)noise,24,0,(struct sockaddr *)&dest,sizeof(dest))==24);
    noise[4]^=1; noise[21]=2;
    assert(sendto(native->socket,(char *)noise,24,0,(struct sockaddr *)&dest,sizeof(dest))==24);
    release(native);
    int got=0, errors=0; int64_t end=monotonic_us()+5000000;
    while (monotonic_us()<end && !got) {
        assert(net_sendto(s,payload,sizeof(payload),0x300080,remote,16)==512);
        if (net_epoll_wait(ep,&out,1,10000)>0) {
            uint32_t n=16;
            int r=net_recvfrom(s,received,1,0x82,source,&n);
            if (r<0) { if (++errors<4) fprintf(stderr,"%s recv error %x, epoll %x\n",config.self,(unsigned)r,out.events); continue; }
            assert(r==1 && received[0]==payload[0] && n==16);
            assert(!memcmp(source+2,remote+2,8));
            r=net_recv(s,received,sizeof(received),0x80);
            assert(r==512 && !memcmp(received,payload,512)); got=1;
        }
    }
    assert(got);
    int empty=0; end=monotonic_us()+1000000;
    while (monotonic_us()<end) {
        /* Keep the binary phase available until both processes have received it;
         * process startup order and UDP loss must not turn into a test race. */
        assert(net_sendto(s,payload,sizeof(payload),0x80,remote,16)==512);
        assert(net_sendto(s,NULL,0,0x80,remote,16)==0);
        if (net_epoll_wait(ep,&out,1,10000)>0 && net_recv(s,received,sizeof(received),0x80)==0) empty=1;
    }
    assert(empty);
    remote[4]^=1; check_error(net_sendto(s,payload,1,0,remote,16),NET_INVAL);
    assert(net_close(s)==0 && net_epoll_destroy(ep)==0);
    puts("local P2P process: binary, source/vport, peek, empty datagrams and epoll passed");
    return 0;
}

#include "dynamic_peer_fixture.h"
static int test_dynamic_peers(void) {
    char path[1024]; dynamic_setup(path); assert(net_init()==0);
    int s=net_socket("dynamic",2,6,0); assert(s>0);
    unsigned char addr[16],remote[16],wire[128],from[16],received[16];
    guest_address(addr,htons(3658),0); addr[9]=1; assert(net_bind(s,addr,16)==0);
    LocalPeerSocket a=local_peer_open(dynamic_ip(61),3658),b=local_peer_open(dynamic_ip(62),3658);
    assert(a!=LOCAL_PEER_INVALID && b!=LOCAL_PEER_INVALID);
    guest_address(remote,htons(3658),dynamic_ip(61)); remote[9]=1;
    check_error(net_sendto(s,"abc",3,0x80,remote,16),NET_INVAL); /* solo launch */
    dynamic_roster(path,1);
    for (int i=0;i<2;++i) {
        guest_address(remote,htons(3658),dynamic_ip(61+i)); remote[9]=1;
        assert(net_sendto(s,"abc",3,0x80,remote,16)==3);
        assert(dynamic_receive(i ? b : a,wire,sizeof(wire))==27);
        assert(!memcmp(wire,"TLP1",4) && wire[4]==(i ? 0x22 : 0x11));
        assert(!memcmp(wire+24,"abc",3));
        dynamic_send(i ? b : a,wire,27,3658);
        dynamic_pause(); uint32_t size=16;
        assert(net_recvfrom(s,received,sizeof(received),0x80,from,&size)==3);
        assert(!memcmp(from+4,remote+4,4) && !memcmp(received,"abc",3));
    }
    /* Rotation rejects previous session traffic, without disrupting the other peer. */
    dynamic_roster(path,2);
    memset(wire+4,0x11,16); dynamic_send(a,wire,27,3658); dynamic_pause();
    check_error(net_recv(s,received,sizeof(received),0x80),NET_WOULDBLOCK);
    memset(wire+4,0x33,16); dynamic_send(a,wire,27,3658); dynamic_pause();
    assert(net_recv(s,received,sizeof(received),0x80)==3);
    dynamic_roster(path,3); /* remove B */
    memset(wire+4,0x22,16); dynamic_send(b,wire,27,3658); dynamic_pause();
    check_error(net_recv(s,received,sizeof(received),0x80),NET_WOULDBLOCK);
    check_error(net_sendto(s,"abc",3,0x80,remote,16),NET_INVAL);
    dynamic_roster(path,-1);
    guest_address(remote,htons(3658),dynamic_ip(61)); remote[9]=1;
    check_error(net_sendto(s,"abc",3,0x80,remote,16),NET_INVAL);
    LocalPeerConfig config; LocalPeerEntry entries[LOCAL_PEER_MAX];
    assert(local_peer_config(&config)==1);
    const char *bad_rows[]={
        "PeerA 127.0.0.61 11111111111111111111111111111111\nPeerA 127.0.0.62 22222222222222222222222222222222\n",
        "PeerA 127.0.0.61 11111111111111111111111111111111\nPeerB 127.0.0.61 22222222222222222222222222222222\n",
        "PeerA 192.168.1.5 11111111111111111111111111111111\n",
        "PeerA 127.0.0.61 not-a-token\n"
    };
    for (size_t i=0;i<sizeof(bad_rows)/sizeof(*bad_rows);++i) {
        FILE *f=fopen(path,"wb"); assert(f);
        fprintf(f,"TLP2 %llu\n%s",(unsigned long long)time(NULL)+30,bad_rows[i]); fclose(f);
        dynamic_pause(); assert(local_peer_roster(&config,entries)==0);
    }
    dynamic_roster(path,1); assert(local_peer_roster(&config,entries)==2);
    remove(path); dynamic_pause(); assert(local_peer_roster(&config,entries)==0);
#ifdef _WIN32
    wchar_t unicode_path[1024];
    assert(MultiByteToWideChar(CP_UTF8,0,path,-1,unicode_path,1000));
    wcscat(unicode_path,L"-\u00e9\u4e2d");
    FILE *unicode_file=_wfopen(unicode_path,L"wb"); assert(unicode_file);
    fprintf(unicode_file,"TLP2 %llu\nPeerA 127.0.0.61 11111111111111111111111111111111\n",
            (unsigned long long)time(NULL)+30); fclose(unicode_file);
    assert(_wputenv_s(L"GOW3_LOCAL_PEER_ROSTER",unicode_path)==0);
    assert(local_peer_config(&config)==1 && strstr(config.roster,"-\xc3\xa9\xe4\xb8\xad"));
    assert(local_peer_roster(&config,entries)==1 && !strcmp(entries[0].name,"PeerA"));
    _wremove(unicode_path);
#endif
    assert(net_close(s)==0); local_peer_close(a); local_peer_close(b); dynamic_cleanup(path);
    puts("dynamic P2P: solo launch, three endpoints, pair tokens, rotation, leave and expiry passed");
    return 0;
}
int main(int argc,char **argv) {
    if (argc==2 && !strcmp(argv[1],"--local-peer")) return test_local_peer_process();
    if (argc==2 && !strcmp(argv[1],"--dynamic-peer")) return test_dynamic_peers();
    setbuf(stdout,NULL);
    /* Verify the import NIDs route to the new ABI functions, not the old stubs. */
    assert(runtime_net_resolve("Q4qBuN-c0ZM#libSceNet")== (uintptr_t)net_socket);
    assert(runtime_net_resolve("Nd91WaWmG2w#libSceNet")== (uintptr_t)net_resolve);
    assert(runtime_net_resolve("OXXX4mUk3uk#libSceNet")== (uintptr_t)net_connect);
    assert(runtime_net_resolve("beRjXBn-z+o#libSceNet")== (uintptr_t)net_send);
    assert(runtime_net_resolve("9wO9XrMsNhc#libSceNet")== (uintptr_t)net_recv);
    set_enabled(0);
    assert(net_init()==0);
    check_error(net_socket("offline",2,1,0),NET_NETUNREACH);
    uint32_t address=0xfeedface;
    check_error(net_resolve(1,"localhost",&address,0,0,0),NET_NETUNREACH);
    assert(address==0xfeedface);
    set_enabled(1); assert(net_init()==0);
    int pool=net_pool_create("test",4096,0); assert(pool>0);
    int resolver=net_resolver_create("test",pool,0); assert(resolver>0);
    check_error(net_resolve(-1,"localhost",&address,0,0,0),NET_BADF);
    check_error(net_resolve(resolver,NULL,&address,0,0,0),NET_FAULT);
    check_error(net_resolve(resolver,"localhost",&address,0,0,1),227);
    assert(net_resolve(resolver,"127.0.0.1",&address,0,0,0)==0);
    assert(address==htonl(INADDR_LOOPBACK));
    assert(net_resolve(resolver,"localhost",&address,0,0,0)==0);
    assert((ntohl(address)>>24)==127);
    uint32_t previous=address;
    assert(net_resolve(resolver,"bad host/name",&address,0,0,0)<0 && address==previous);
    /* The game's old statistics: no such host, whatever the PC's own resolver says. */
    check_error(net_resolve(resolver,"www.google-analytics.com",&address,0,0,0),230);
    check_error(net_resolve(resolver,"WWW.Google-Analytics.com.",&address,0,0,0),230);
    check_error(net_resolve(resolver,"google-analytics.com",&address,0,0,0),230);
    assert(address==previous);
    assert(statistics_host("ssl.google-analytics.com") && !statistics_host("notgoogle-analytics.com") &&
           !statistics_host("google-analytics.com.example") && !statistics_host("127.0.0.1") && !statistics_host("."));
    assert(net_resolver_destroy(resolver)==0);
    check_error(net_resolve(resolver,"localhost",&address,0,0,0),NET_BADF);
    assert(net_pool_destroy(pool)==0);
    check_error(net_socket("ipv6",28,1,0),NET_AFNOSUPPORT);
    check_error(net_socket("udp-wrong-protocol",2,2,6),NET_PROTONOSUPPORT);
    /* Guest errno must not be overwritten by another game thread. */
    pthread_t thread; net_error(NET_INVAL);
    assert(pthread_create(&thread,NULL,errno_thread,NULL)==0);
    assert(pthread_join(thread,NULL)==0 && *net_errno_loc()==NET_INVAL);

    uint16_t port;
    Server server={.lock=PTHREAD_MUTEX_INITIALIZER,.cond=PTHREAD_COND_INITIALIZER};
    for (size_t i=0;i<sizeof(payload);++i) payload[i]=(unsigned char)(i*17);
    server.listener=listener(&port,1);
    assert(pthread_create(&thread,NULL,echo_server,&server)==0);
    int client=net_socket("client",2,1,6); assert(client>0);
    unsigned char addr[16]; guest_address(addr,port,htonl(INADDR_LOOPBACK));
    check_error(net_connect(client,NULL,16),NET_FAULT);
    check_error(net_connect(client,addr,15),NET_INVAL);
    addr[1]=28; check_error(net_connect(client,addr,16),NET_AFNOSUPPORT); addr[1]=2;
    /* Exercise the actual exported SysV ABI entry point. */
    typedef int32_t (ABI *Connect)(int32_t,const unsigned char *,uint32_t);
    Connect connect_guest=(Connect)runtime_net_resolve("OXXX4mUk3uk#libSceNet");
    assert(connect_guest(client,addr,16)==0);
    pthread_mutex_lock(&server.lock);
    while (!server.accepted) pthread_cond_wait(&server.cond,&server.lock);
    pthread_mutex_unlock(&server.lock);
    int32_t mode=1, read_mode=-1; uint32_t size=4;
    assert(net_setsockopt(client,0xffff,0x1200,&mode,4)==0);
    assert(net_getsockopt(client,0xffff,0x1200,&read_mode,&size)==0 && read_mode==1);
    char byte=0;
    check_error(net_recv(client,&byte,1,0),NET_WOULDBLOCK); /* server waits on a condition */
    check_error(net_send(client,NULL,1,0),NET_FAULT);
    check_error(net_send(client,&byte,UINT64_MAX,0),NET_MSGSIZE);
    check_error(net_recv(client,&byte,1,0x40000000),NET_OPNOTSUPP);
    check_error(net_setsockopt(client,0xffff,0x7fff,&mode,4),NET_NOPROTOOPT);
    assert(net_getsockopt(client,0xffff,0x1007,&read_mode,&size)==0 && read_mode==0);
    mode=0; assert(net_setsockopt(client,0xffff,0x1200,&mode,4)==0);
    pthread_mutex_lock(&server.lock); server.go=1; pthread_cond_broadcast(&server.cond);
    pthread_mutex_unlock(&server.lock);
    size_t total=0;
    while (total<sizeof(payload)) {
        int n=net_send(client,payload+total,sizeof(payload)-total,0);
        assert(n>0); total+=(size_t)n;
    }
    assert(net_shutdown(client,1)==0);
    assert(net_recv(client,&byte,1,2)==1 && (unsigned char)byte==payload[0]); /* peek */
    unsigned char reply[sizeof(payload)]; total=0;
    while (total<sizeof(reply)) {
        size_t chunk=sizeof(reply)-total; if (chunk>113) chunk=113;
        int n=net_recv(client,reply+total,chunk,0);
        assert(n>0); total+=(size_t)n;
    }
    assert(!memcmp(reply,payload,sizeof(payload)) && net_recv(client,&byte,1,0)==0);
    assert(net_close(client)==0);
    check_error(net_close(client),NET_BADF);
    check_error(net_send(client,&byte,1,0),NET_BADF);
    assert(pthread_join(thread,NULL)==0 && server.done);
    host_close(server.listener);
    pthread_cond_destroy(&server.cond); pthread_mutex_destroy(&server.lock);

    /* A bound but non-listening local port deterministically refuses the connection. */
    HostSocket refused=listener(&port,0);
    client=net_socket("refused",2,1,0); assert(client>0);
    guest_address(addr,port,htonl(INADDR_LOOPBACK));
    check_error(net_connect(client,addr,16),NET_CONNREFUSED);
    assert(net_close(client)==0); host_close(refused);

    /* Nonblocking connect returns either success or the PS4 EINPROGRESS value. */
    puts("net test: nonblocking connect");
    HostSocket accepting=listener(&port,1);
    client=net_socket("nonblock",2,1,0); assert(client>0);
    mode=1; assert(net_setsockopt(client,0xffff,0x1200,&mode,4)==0);
    guest_address(addr,port,htonl(INADDR_LOOPBACK));
    int32_t result=net_connect(client,addr,16);
    assert(result==0 || result==error_value(NET_INPROGRESS));
    NetObject *pending=acquire(client,OBJECT_SOCKET); assert(pending);
    fd_set writable; FD_ZERO(&writable); FD_SET(pending->socket,&writable);
    struct timeval timeout={2,0};
    assert(select((int)pending->socket+1,NULL,&writable,NULL,&timeout)==1);
    release(pending);
    size=4; assert(net_getsockopt(client,0xffff,0x1007,&read_mode,&size)==0 && read_mode==0);
    HostSocket peer=accept(accepting,NULL,NULL); assert(peer!=HOST_INVALID);
    assert(net_close(client)==0); host_close(peer); host_close(accepting);

    /* Blocking receive must not hold the registry lock: close/term must wake it. */
    for (int terminate=0;terminate<2;++terminate) {
        puts(terminate ? "net test: term during receive" : "net test: close during receive");
        accepting=listener(&port,1);
        client=net_socket("blocking",2,1,0); assert(client>0);
        guest_address(addr,port,htonl(INADDR_LOOPBACK));
        assert(net_connect(client,addr,16)==0);
        peer=accept(accepting,NULL,NULL); assert(peer!=HOST_INVALID);
        Reader reader={client,123};
        assert(pthread_create(&thread,NULL,blocked_reader,&reader)==0);
        wait_for_reader(client);
        assert((terminate ? net_term() : net_close(client))==0);
        assert(pthread_join(thread,NULL)==0);
        assert(reader.result==0 || reader.result==error_value(NET_BADF) || reader.result==error_value(58) ||
               reader.result==error_value(NET_CONNRESET));
        host_close(peer); host_close(accepting);
    }

    /* Close cannot recycle a native handle while another call still holds a reference. */
    client=net_socket("held",2,1,0); assert(client>0);
    NetObject *held=acquire(client,OBJECT_SOCKET); assert(held);
    assert(net_close(client)==0 && held->closing && held->kind==OBJECT_SOCKET);
    int newer=net_socket("new",2,1,0); assert(newer>0 && newer!=client);
    release(held); assert(held->kind==0);
    assert(net_term()==0);
    check_error(net_close(newer),NET_BADF);
    /* Term/init cycles do not tear down the process-owned Winsock startup. */
    assert(net_init()==0);
    client=net_socket("again",2,1,0); assert(client>0);
    assert(net_close(client)==0 && net_term()==0);
    test_epoll(); assert(net_term()==0);
    test_socket_options(); assert(net_term()==0);
    test_datagrams(); assert(net_term()==0);
    set_enabled(0);
    puts("net test: ok (localhost TCP, binary round trip, EOF, DNS, errors, lifecycle)");
    return 0;
}
// Stragglers Online changes on 2026-11-16, 2026-12-28. See CHANGES.md.
