/* Reproduce TLOU's sceNetSocket -> libc close path with real TCP connections.
 * Link both production descriptor implementations, rather than mocking close. */
#define _GNU_SOURCE
#undef NDEBUG
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <process.h>
typedef SOCKET TestSocket;
#define TEST_INVALID INVALID_SOCKET
#define test_close closesocket
#define test_pid _getpid
typedef int TestSocklen;
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int TestSocket;
#define TEST_INVALID (-1)
#define test_close close
#define test_pid getpid
typedef socklen_t TestSocklen;
#endif
#include "runtime.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static __thread int32_t guest_errno;
int32_t *runtime_errno(void) { return &guest_errno; }
int32_t runtime_guest_errno(int e) { assert(e==EBADF); return 9; }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) {
    for (size_t i=0;i<count;++i)
        if (!strcmp(table[i].name,name)) return (uintptr_t)table[i].function;
    return 0;
}

int main(void) {
#ifdef _WIN32
    _putenv_s("GOW3_NET_ENABLE","1");
#else
    setenv("GOW3_NET_ENABLE","1",1);
#endif
    int32_t (ABI *init)(void)=(void *)runtime_net_resolve("sceNetInit");
    int32_t (ABI *term)(void)=(void *)runtime_net_resolve("sceNetTerm");
    int32_t (ABI *create)(const char *,int,int,int)=(void *)runtime_net_resolve("sceNetSocket");
    int32_t (ABI *connect_guest)(int,const void *,int)=(void *)runtime_net_resolve("sceNetConnect");
    int32_t (ABI *close_net)(int)=(void *)runtime_net_resolve("sceNetSocketClose");
    int32_t (ABI *pool_create)(const char *,int,int)=(void *)runtime_net_resolve("sceNetPoolCreate");
    int32_t (ABI *pool_destroy)(int)=(void *)runtime_net_resolve("sceNetPoolDestroy");
    int64_t (ABI *closers[3])(int);
    const char *names[]={"close","_close","sceKernelClose"};
    for (int i=0;i<3;++i) { closers[i]=(void *)runtime_file_resolve(names[i]); assert(closers[i]); }
    assert(init && term && create && connect_guest && close_net && pool_create && pool_destroy);
    assert(init()==0);
    TestSocket server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP); assert(server!=TEST_INVALID);
    struct sockaddr_in address={0}; address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(bind(server,(struct sockaddr *)&address,sizeof(address))==0);
    TestSocklen size=sizeof(address);
    assert(getsockname(server,(struct sockaddr *)&address,&size)==0 && listen(server,4)==0);
    unsigned char guest_address[16]={16,2};
    memcpy(guest_address+2,&address.sin_port,2);
    memcpy(guest_address+4,&address.sin_addr.s_addr,4);

    char root[80]; snprintf(root,sizeof(root),"net-close-test-%d",(int)test_pid());
    assert(mkdir(root,0700)==0);
    runtime_file_configure(root,root);
    int file=(int)runtime_file_open("/data/retained",0x202,0600); assert(file>=3);
    int pool=pool_create("retained",4096,0); assert(pool>=RUNTIME_NET_FD_BASE);
    for (int i=0;i<1024;++i) {
        int fd=create("short-lived location query",2,1,0); assert(fd>=RUNTIME_NET_FD_BASE);
        assert(connect_guest(fd,guest_address,sizeof(guest_address))==0);
        TestSocket peer=accept(server,NULL,NULL); assert(peer!=TEST_INVALID);
#ifdef _WIN32
        DWORD timeout=2000;
#else
        struct timeval timeout={2,0};
#endif
        assert(setsockopt(peer,SOL_SOCKET,SO_RCVTIMEO,(const char *)&timeout,sizeof(timeout))==0);
        assert(closers[i%3](fd)==0);
        char byte;
        assert(recv(peer,&byte,1,0)==0); /* Native handle really closed: peer sees EOF. */
        test_close(peer);
        assert(close_net(fd)==(int32_t)0x80410109u);
        assert(closers[0](fd)==-1 && guest_errno==9);
        assert(closers[2](fd)==(int32_t)0x80020009u);
        assert(runtime_file_write(file,"x",1)==1); /* File descriptor not confused with socket. */
    }
    assert(closers[0](pool)==-1 && guest_errno==9); /* Do not close another object kind. */
    assert(pool_destroy(pool)==0);
    assert(closers[2](file)==0 && closers[0](file)==-1 && guest_errno==9);
    for (int i=0;i<3;++i) assert(closers[0](i)==0); /* Existing stdio semantics. */
    assert(closers[0](-1)==-1 && guest_errno==9);
    test_close(server); assert(term()==0);
    char path[128]; snprintf(path,sizeof(path),"%s/data/retained",root); assert(remove(path)==0);
    const char *dirs[]={"temp0","download0","data"};
    for (int i=0;i<3;++i) { snprintf(path,sizeof(path),"%s/%s",root,dirs[i]); assert(rmdir(path)==0); }
    assert(rmdir(root)==0);
    puts("Socket/file close: 1024 real TCP lifecycles, EOF, stale handles, errno and file isolation PASS");
    return 0;
}
// Stragglers Online changes on 2026-11-17. See CHANGES.md.
