/* Three actual UDP endpoints, isolated from playtest loopback addresses. */
static inline void dynamic_env(const char *key,const char *value) {
#ifdef _WIN32
    _putenv_s(key,value);
#else
    if (*value) setenv(key,value,1); else unsetenv(key);
#endif
}
static inline void dynamic_pause(void) {
    struct timespec pause={0,150000000}; nanosleep(&pause,NULL);
}
static inline void dynamic_roster(const char *path,int mode) {
    FILE *f=fopen(path,"wb"); assert(f);
    fprintf(f,"TLP2 %llu\n",(unsigned long long)time(NULL)+(mode<0 ? -1 : 30));
    if (mode>0) fprintf(f,"PeerA 127.0.0.61 %s\n",mode==2 ? "33333333333333333333333333333333" : "11111111111111111111111111111111");
    if (mode==1 || mode==2) fprintf(f,"PeerB 127.0.0.62 22222222222222222222222222222222\n");
    fclose(f); dynamic_pause();
}
static inline void dynamic_setup(char path[1024]) {
#ifdef _WIN32
    snprintf(path,1024,"%s/stragglers-native-%lu.roster",getenv("TEMP"),(unsigned long)GetCurrentProcessId());
#else
    snprintf(path,1024,"/tmp/stragglers-native-%lu.roster",(unsigned long)getpid());
#endif
    dynamic_roster(path,0);
    dynamic_env("GOW3_NET_ENABLE","1"); dynamic_env("GOW3_NP_SIGNED_IN","1");
    dynamic_env("GOW3_LOCAL_PEER_SELF","Self@127.0.0.60");
    dynamic_env("GOW3_LOCAL_PEER_REMOTE",""); dynamic_env("GOW3_LOCAL_PEER_TOKEN","");
    dynamic_env("GOW3_LOCAL_PEER_ROSTER",path);
}
static inline void dynamic_cleanup(const char *path) {
    remove(path); dynamic_env("GOW3_LOCAL_PEER_SELF",""); dynamic_env("GOW3_LOCAL_PEER_ROSTER","");
}
static inline uint32_t dynamic_ip(int last) { return htonl(0x7f000000u+(unsigned)last); }
static inline int dynamic_receive(LocalPeerSocket s,unsigned char *data,int capacity) {
    fd_set read; FD_ZERO(&read); FD_SET(s,&read); struct timeval wait={1,0};
    assert(select((int)s+1,&read,NULL,NULL,&wait)==1);
    return (int)recv(s,(char *)data,capacity,0);
}
static inline void dynamic_send(LocalPeerSocket s,const unsigned char *data,int size,int port) {
    struct sockaddr_in to={0}; to.sin_family=AF_INET;
    to.sin_addr.s_addr=dynamic_ip(60); to.sin_port=htons((uint16_t)port);
    assert(sendto(s,(const char *)data,size,0,(struct sockaddr *)&to,sizeof(to))==size);
}
// Stragglers Online changes on 2026-11-16. See CHANGES.md.
