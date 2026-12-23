/* Explicit local-helper protocol, NOT Sony/RPCN wire format.
 * Payloads are plaintext on loopback. The per-run token separates test sessions;
 * it is not encryption or authentication against another local process.
 * RFC1918 addresses require the separate experimental LAN opt-in. */
#ifndef GOW3_LOCAL_PEER_H
#define GOW3_LOCAL_PEER_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <io.h>
#include <fcntl.h>
typedef SOCKET LocalPeerSocket;
#define LOCAL_PEER_INVALID INVALID_SOCKET
#define local_peer_close closesocket
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
typedef int LocalPeerSocket;
#define LOCAL_PEER_INVALID (-1)
#define local_peer_close close
#endif
#define LOCAL_PEER_SIGNAL_PORT 49000
#define LOCAL_PEER_MAX 32
typedef struct {
    char self[17], peer[17];
    uint32_t self_ip, peer_ip;
    unsigned char token[16];
    char roster[1024];
} LocalPeerConfig;
typedef struct { char name[17]; uint32_t ip; unsigned char token[16]; } LocalPeerEntry;
static int local_peer_identity(const char *text,char name[17],uint32_t *ip) {
    if (!text) return 0;
    const char *at=strchr(text,'@');
    if (!at || at==text || at-text>16) return 0;
    for (const char *p=text;p<at;++p)
        if (!((*p>='a' && *p<='z') || (*p>='A' && *p<='Z') ||
              (*p>='0' && *p<='9') || *p=='_' || *p=='-')) return 0;
    memcpy(name,text,(size_t)(at-text)); name[at-text]=0;
    if (inet_pton(AF_INET,at+1,ip)!=1) return 0;
    uint32_t host=ntohl(*ip);
    if ((host&0xffffff00u)==0x7f000000u && (host&255)>=2 && (host&255)<=254) return 1;
    const char *lan=getenv("GOW3_LOCAL_PEER_LAN");
    return lan && !strcmp(lan,"1") && ((host>>24)==10 ||
        (host&0xfff00000u)==0xac100000u || (host&0xffff0000u)==0xc0a80000u);
}
static int local_peer_token(const char *token,unsigned char out[16]) {
    if (!token || strlen(token)!=32) return 0;
    for (int i=0;i<16;++i) {
        unsigned value=0;
        for (int j=0;j<2;++j) {
            char ch=token[2*i+j];
            int v=ch>='0' && ch<='9' ? ch-'0' : ch>='a' && ch<='f' ? ch-'a'+10 : -1;
            if (v<0) return 0;
            value=(value<<4)|(unsigned)v;
        }
        out[i]=(unsigned char)value;
    }
    return 1;
}
static int local_peer_config(LocalPeerConfig *c) {
    const char *a=getenv("GOW3_LOCAL_PEER_SELF"), *b=getenv("GOW3_LOCAL_PEER_REMOTE");
    const char *token=getenv("GOW3_LOCAL_PEER_TOKEN"), *enabled=getenv("GOW3_NET_ENABLE");
    const char *roster=getenv("GOW3_LOCAL_PEER_ROSTER");
    memset(c,0,sizeof(*c));
#ifdef _WIN32
    /* Python launches with a Unicode environment. The CRT narrow getenv uses
     * the active code page, so preserve non-ASCII profile directories here. */
    const wchar_t *wide_roster=_wgetenv(L"GOW3_LOCAL_PEER_ROSTER");
    char utf8_roster[sizeof(c->roster)];
    if (wide_roster && *wide_roster) {
        if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide_roster,-1,
                                utf8_roster,sizeof(utf8_roster),NULL,NULL)) return -1;
        roster=utf8_roster;
    }
#endif
    if (!a && !b && !token && !roster) return 0;
    if (!enabled || strcmp(enabled,"1") || !local_peer_identity(a,c->self,&c->self_ip)) return -1;
    if (roster && *roster) {
        if (strlen(roster)>=sizeof(c->roster) || (ntohl(c->self_ip)&0xffffff00u)!=0x7f000000u) return -1;
        strcpy(c->roster,roster);
        return 1; /* No peer is necessary when a dynamic client starts. */
    }
    if (!local_peer_identity(b,c->peer,&c->peer_ip) || c->self_ip==c->peer_ip ||
        !strcmp(c->self,c->peer) || !local_peer_token(token,c->token)) return -1;
    return 1;
}
/* The authenticated helper atomically replaces this private local file. It is
 * not an Internet authentication mechanism. Fail closed on malformed/expired
 * snapshots; never retain a peer indefinitely after the helper stops. */
static int local_peer_roster(const LocalPeerConfig *c,LocalPeerEntry out[LOCAL_PEER_MAX]) {
    if (!c->roster[0]) {
        memset(out,0,sizeof(*out)); strcpy(out[0].name,c->peer);
        out[0].ip=c->peer_ip; memcpy(out[0].token,c->token,16);
        return c->peer[0] ? 1 : 0;
    }
    static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
    static char path[1024],self_name[17]; static uint32_t self_ip;
    static int64_t checked_ms; static unsigned long long expires;
    static LocalPeerEntry cached[LOCAL_PEER_MAX]; static int count;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
    int64_t now_ms=(int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
    unsigned long long now=(unsigned long long)time(NULL);
    pthread_mutex_lock(&lock);
    if (strcmp(path,c->roster) || strcmp(self_name,c->self) || self_ip!=c->self_ip || now_ms-checked_ms>=100 || !checked_ms) {
        strcpy(path,c->roster); strcpy(self_name,c->self); self_ip=c->self_ip; checked_ms=now_ms; count=0; expires=0;
        FILE *f=NULL;
#ifdef _WIN32
        wchar_t wide_path[1024];
        if (MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,c->roster,-1,wide_path,1024)) {
            /* The helper replaces snapshots atomically while both native
             * subsystems read them. Share-delete keeps replacement race-free. */
            HANDLE file=CreateFileW(wide_path,GENERIC_READ,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
            if (file!=INVALID_HANDLE_VALUE) {
                int fd=_open_osfhandle((intptr_t)file,_O_RDONLY|_O_BINARY);
                if (fd<0) CloseHandle(file);
                else { f=_fdopen(fd,"rb"); if (!f) _close(fd); }
            }
        }
#else
        f=fopen(c->roster,"rb");
#endif
        if (f) {
            char line[160], magic[8], extra[2]; unsigned long long expiry=0;
            LocalPeerEntry entries[LOCAL_PEER_MAX]; int n=0,valid=1;
            if (!fgets(line,sizeof(line),f) || sscanf(line,"%7s %llu %1s",magic,&expiry,extra)!=2 ||
                strcmp(magic,"TLP2") || expiry<=now || expiry>now+60) valid=0;
            while (valid && fgets(line,sizeof(line),f)) {
                char name[17],ip[16],token[33],identity[40];
                if (n==LOCAL_PEER_MAX || sscanf(line,"%16s %15s %32s %1s",name,ip,token,extra)!=3) { valid=0; break; }
                snprintf(identity,sizeof(identity),"%s@%s",name,ip);
                memset(&entries[n],0,sizeof(entries[n]));
                if (!local_peer_identity(identity,entries[n].name,&entries[n].ip) ||
                    (ntohl(entries[n].ip)&0xffffff00u)!=0x7f000000u || entries[n].ip==c->self_ip ||
                    !strcmp(entries[n].name,c->self) || !local_peer_token(token,entries[n].token)) { valid=0; break; }
                for (int j=0;j<n;++j) if (!strcmp(entries[j].name,entries[n].name) || entries[j].ip==entries[n].ip) valid=0;
                if (valid) ++n;
            }
            if (ferror(f)) valid=0;
            fclose(f);
            if (valid) { memcpy(cached,entries,(size_t)n*sizeof(*entries)); count=n; expires=expiry; }
        }
    }
    int result=expires>now ? count : 0;
    memcpy(out,cached,(size_t)result*sizeof(*out));
    pthread_mutex_unlock(&lock);
    return result;
}
static int local_peer_lookup(const LocalPeerConfig *c,const char *name,uint32_t ip,LocalPeerEntry *out) {
    LocalPeerEntry entries[LOCAL_PEER_MAX]; int count=local_peer_roster(c,entries);
    for (int i=0;i<count;++i) if ((name && !strcmp(name,entries[i].name)) || (!name && ip==entries[i].ip)) {
        *out=entries[i]; return 1;
    }
    return 0;
}
#ifdef _WIN32
static pthread_once_t local_peer_once=PTHREAD_ONCE_INIT;
static int local_peer_init_error;
static void local_peer_init(void) {
    WSADATA data; local_peer_init_error=WSAStartup(MAKEWORD(2,2),&data);
}
#endif
static LocalPeerSocket local_peer_open(uint32_t ip,uint16_t port) {
#ifdef _WIN32
    pthread_once(&local_peer_once,local_peer_init);
    if (local_peer_init_error) return LOCAL_PEER_INVALID;
#endif
    LocalPeerSocket s=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if (s==LOCAL_PEER_INVALID) return s;
#ifdef _WIN32
    u_long mode=1; int exclusive=1;
    if (ioctlsocket(s,FIONBIO,&mode) ||
        setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,(char *)&exclusive,sizeof(exclusive))) {
        local_peer_close(s); return LOCAL_PEER_INVALID;
    }
    /* The other test process may not have bound yet. Windows otherwise turns
     * an ICMP port-unreachable into persistent recv(MSG_PEEK) ECONNRESET.
     * Connection health belongs to the signaling handshake/timeout. */
    BOOL udp_reset=FALSE; DWORD returned=0;
    if (WSAIoctl(s,SIO_UDP_CONNRESET,&udp_reset,sizeof(udp_reset),NULL,0,&returned,NULL,NULL)) {
        local_peer_close(s); return LOCAL_PEER_INVALID;
    }
#else
    if (fcntl(s,F_SETFL,O_NONBLOCK)<0) { local_peer_close(s); return LOCAL_PEER_INVALID; }
#endif
    struct sockaddr_in addr={0}; addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=ip; addr.sin_port=htons(port);
    if (bind(s,(struct sockaddr *)&addr,sizeof(addr))) { local_peer_close(s); return LOCAL_PEER_INVALID; }
    return s;
}
#endif
// Stragglers Online changes on 2026-11-16. See CHANGES.md.
