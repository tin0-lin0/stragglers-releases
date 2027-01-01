/* System services contracts: dialogs (progress bars run until closed), PlayGo, trophies. */
#undef NDEBUG /* the checks are asserts; release builds define NDEBUG */
#include "../src/runtime_services.c"
#include <assert.h>

static __thread int32_t test_libc_errno;
int32_t *runtime_errno(void) { return &test_libc_errno; }

static const struct { const char *nid, *symbol; } test_imports[]={
#include "../src/import_names.inc"
};
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) {
    for (size_t i=0;i<sizeof(test_imports)/sizeof(*test_imports);++i)
        if (!strcmp(test_imports[i].nid,nid))
            for (size_t j=0;j<count;++j)
                if (!strcmp(table[j].name,test_imports[i].symbol)) return (uintptr_t)table[j].function;
    return 0;
}
/* For runtime_friends.c, which answers sceNpWebApi* and sceInvitationDialog*. */
void gow3gpu_note(const char *text) { (void)text; }
void gow3gpu_invites(const Gow3Invites *view) { (void)view; }
void runtime_match_notes_text(const char *name, const char *english, char *out, size_t size) { (void)name; snprintf(out,size,"%s",english); }
int runtime_match_notes_showing(void) { return 0; }
int gow3gpu_text_input_begin(const char *text, const char *prompt) { (void)text; (void)prompt; return 0; }
int gow3gpu_text_input_poll(char *text, uint64_t size) { (void)text; (void)size; return 0; }
/* A playgo-chunk.dat with three chunks (core, english-sp, german-sp) when test_playgo_dat is set;
 * of the speech files only english-sp.psarc exists. */
static unsigned char test_playgo[0x200];
static int test_playgo_dat;
int64_t runtime_file_open(const char *path, int flags, int mode) {
    (void)flags; (void)mode;
    return test_playgo_dat && !strcmp(path,"/app0/sce_sys/playgo-chunk.dat") ? 3 : -1;
}
int64_t runtime_file_read(int fd, void *buffer, uint64_t size) {
    if (fd!=3) return -1;
    uint64_t n=size<sizeof(test_playgo) ? size : sizeof(test_playgo);
    memcpy(buffer,test_playgo,n); return (int64_t)n;
}
int64_t runtime_file_close(int fd) { (void)fd; return 0; }
int64_t runtime_file_stat(const char *path, void *guest_stat) {
    (void)guest_stat;
    return !strcmp(path,"/app0/build/ps4/main/sound1/streams/speech/english-sp.psarc") ? 0 : -2;
}
static void set_env(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}
static void test_playgo_build(void) {
    static const char labels[]="core\0english-sp\0german-sp\0";
    uint32_t attrs=0x100, at_labels=0x180, labels_size=sizeof(labels), offsets[3]={0,5,16};
    test_playgo[10]=3;
    memcpy(test_playgo+0xc0,&attrs,4); memcpy(test_playgo+0xd0,&at_labels,4); memcpy(test_playgo+0xd4,&labels_size,4);
    for (int i=0;i<3;++i) memcpy(test_playgo+attrs+32*i+28,&offsets[i],4);
    memcpy(test_playgo+at_labels,labels,sizeof(labels));
    test_playgo_dat=1;
}
static int choice_next=-1;
int gow3gpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus) { (void)title; (void)items; (void)images; (void)focus; return count>0; }
int gow3gpu_choice_poll(void) { return choice_next; }
int runtime_savedata_param(int32_t user, const char *dir, void *param) { (void)user; (void)dir; (void)param; return -1; }
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size) { (void)user; (void)dir; (void)out; (void)size; return -1; }
static int trophy_lists_shown, trophies_shown, trophy_last_shown=-1;
void gow3gpu_trophy_list(const char *pack, int list, const uint32_t earned[4]) { (void)pack; (void)list; (void)earned; ++trophy_lists_shown; }
void gow3gpu_trophy_earned(int id) { ++trophies_shown; trophy_last_shown=id; }
static char test_user[64];
const char *runtime_file_user_dir(void) { return test_user; }
int runtime_file_translate(const char *guest, char *out, size_t size) { snprintf(out,size,"%s",guest); return 0; }

static int signaling_callbacks;
static void ABI signaling_callback(uint32_t context,uint32_t connection,int32_t event,int32_t error,void *arg) {
    (void)context; (void)connection; (void)event; (void)error; (void)arg;
    ++signaling_callbacks;
}
static void test_signaling(void) {
    typedef int32_t (ABI *CreateContext)(const unsigned char *,NpSignalingCallback,void *,int32_t *);
    CreateContext create=(CreateContext)runtime_services_resolve("5yYjEdd4t8Y#libSceNpSignaling");
    assert(create==np_signaling_create);
    assert(runtime_services_resolve("3KOuC4RmZZU#libSceNpSignaling")== (uintptr_t)np_signaling_init);
    assert(runtime_services_resolve("hx+LIg-1koI#libSceNpSignaling")== (uintptr_t)np_signaling_delete);
    assert(runtime_services_resolve("NPhw0UXaNrk#libSceNpSignaling")== (uintptr_t)np_signaling_term);
    unsigned char owner[36]={0}, peer[36]={0};
    memcpy(owner,"LocalFactionsTes",16); memcpy(peer,"SecondPlayer",12);
    struct { uint32_t before; int32_t id; uint32_t after; } out={0x12345678,-99,0xfedcba98};
    assert(create(owner,signaling_callback,&out,&out.id)==NP_SIG_NOT_INITIALIZED && out.id==-99);
    assert(np_signaling_term()==NP_SIG_NOT_INITIALIZED);
    assert(np_signaling_init(-1,700,0x3f,0x6000)==NP_SIG_INVALID_ARGUMENT);
    assert(np_signaling_init(0x20000,700,0x3f,0x6000)==0);
    assert(np_signaling_init(0,0,0,0)==NP_SIG_ALREADY_INITIALIZED);
    np_signed_in_mode=0;
    assert(create(owner,NULL,NULL,&out.id)==NP_SIGNED_OUT && out.id==-99);
    np_signed_in_mode=1;
    assert(create(NULL,NULL,NULL,&out.id)==NP_SIG_INVALID_ARGUMENT && out.id==-99);
    assert(create(owner,NULL,NULL,NULL)==NP_SIG_INVALID_ARGUMENT);
    unsigned char invalid[36]={0};
    assert(create(invalid,NULL,NULL,&out.id)==NP_SIG_INVALID_ARGUMENT);
    assert(create(owner,signaling_callback,&out,&out.id)==0 && out.id>0);
    assert(out.before==0x12345678 && out.after==0xfedcba98);
    int32_t first=out.id, connection=-123;
    NpSignalingContext *ctx=np_signaling_find(first);
    assert(ctx && !memcmp(ctx->owner,owner,36) && ctx->callback==signaling_callback && ctx->arg==&out);
    assert(np_signaling_activate(first,owner,&connection)==NP_SIG_OWN_ID && connection==-123);
    assert(np_signaling_activate(first,peer,&connection)==NP_SIG_PEER_UNREACHABLE && connection==-123);
    assert(np_signaling_activate(first,NULL,&connection)==NP_SIG_INVALID_ARGUMENT);
    assert(np_signaling_info(first,999,3,owner)==NP_SIG_CONNECTION_NOT_FOUND);
    assert(np_signaling_no_netinfo(first)==NP_SIG_NETINFO_UNAVAILABLE);
    assert(np_signaling_delete(first)==0 && np_signaling_delete(first)==NP_SIG_CONTEXT_NOT_FOUND);
    assert(np_signaling_activate(first,peer,&connection)==NP_SIG_CONTEXT_NOT_FOUND);
    assert(create(owner,NULL,NULL,&out.id)==0 && out.id!=first);
    int32_t second=out.id;
    /* Capacity failure preserves the output; deleting a context makes room again. */
    for (int i=1;i<16;++i) assert(create(owner,NULL,NULL,&out.id)==0);
    int32_t last=out.id;
    assert(create(owner,NULL,NULL,&out.id)==NP_SIG_NO_CONTEXT_ID && out.id==last);
    assert(np_signaling_delete(last)==0);
    assert(create(owner,NULL,NULL,&out.id)==0 && out.id!=last);
    assert(np_signaling_term()==0);
    assert(np_signaling_delete(second)==NP_SIG_NOT_INITIALIZED);
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_delete(second)==NP_SIG_CONTEXT_NOT_FOUND);
    assert(create(owner,NULL,NULL,&out.id)==0 && out.id!=second);
    assert(np_signaling_term()==0 && signaling_callbacks==0);
    np_signed_in_mode=0;
    puts("services test: signaling lifecycle, output ABI, stale IDs and no fabricated peer connections: ok");
}

static unsigned local_events;
static int32_t local_dead_error;
static pthread_t local_callback_thread;
static int local_dead_count, local_terminate_on_dead;
static void ABI local_callback(uint32_t context,uint32_t connection,int32_t event,int32_t error,void *arg) {
    (void)arg; unsigned char peer[36];
    assert(pthread_equal(pthread_self(),local_callback_thread));
    /* Reentrant API use verifies callbacks happen without the signaling lock. */
    assert(np_signaling_info((int)context,(int)connection,3,peer)==0 && peer[0]);
    local_events|=1u<<event;
    if (event==0) {
        local_dead_error=error; ++local_dead_count;
        if (local_terminate_on_dead)
            assert(np_signaling_terminate_connection((int)context,(int)connection)==0);
    }
}
static int test_local_signaling_process(int timeout_test) {
    local_callback_thread=pthread_self();
    LocalPeerConfig config; assert(local_peer_config(&config)==1);
    unsigned char owner[36]={0},peer[36]={0};
    memcpy(owner,config.self,strlen(config.self)); memcpy(peer,config.peer,strlen(config.peer));
    int context=-1,connection=-1; uint32_t status=99,ip=0; uint16_t port=0;
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_create(owner,local_callback,NULL,&context)==0);
    assert(np_signaling_activate(context,peer,&connection)==0);
    assert(np_signaling_status(context,connection,&status,&ip,&port)==0 && status==1);
    uint32_t quality[3]={0x12345678,0xdeadbeef,0xfedcba98};
    assert(np_signaling_info(context,connection,1,&quality[1])==NP_SIG_NETINFO_UNAVAILABLE);
    assert(quality[1]==0xdeadbeef);
    int64_t until=np_signaling_ms()+5000;
    while (np_signaling_ms()<until && !(local_events&(1u<<12))) {
        np_check_callback();
        struct timespec pause={0,10000000}; nanosleep(&pause,NULL);
    }
    assert((local_events&(1u<<1)) && (local_events&(1u<<12)));
    assert(np_signaling_status(context,connection,&status,&ip,&port)==0 && status==2);
    assert(ip==config.peer_ip && port==htons(3658));
    assert(np_signaling_info(context,connection,1,&quality[1])==0);
    assert(quality[1]>0 && quality[1]<5000000);
    assert(quality[0]==0x12345678 && quality[2]==0xfedcba98);
    assert(np_signaling_info(context,connection,2,&quality[1])==0 && quality[1]==0);
    assert(quality[0]==0x12345678 && quality[2]==0xfedcba98);
    unsigned char guarded[38]; memset(guarded,0xa5,sizeof(guarded));
    assert(np_signaling_info(context,connection,3,guarded+1)==0);
    assert(guarded[0]==0xa5 && guarded[37]==0xa5 && !memcmp(guarded+1,peer,36));
    int found=-1; assert(np_signaling_from_id(context,peer,&found)==0 && found==connection);
    /* Simulate map loading: no guest callbacks for longer than the peer timeout.
     * The native worker must keep both connections alive independently. */
    unsigned events_before=local_events;
    struct timespec loading_pause={7,0}; nanosleep(&loading_pause,NULL);
    assert(local_events==events_before); /* worker never invokes the guest */
    if (np_signaling_status(context,connection,&status,&ip,&port)!=0 || status!=2)
        fprintf(stderr,"%s signaling after loading: status=%u events=%x error=%x\n",
                config.self,status,np_signaling_contexts[0].peers[0].events,(unsigned)np_signaling_contexts[0].peers[0].event_error);
    assert(np_signaling_status(context,connection,&status,&ip,&port)==0 && status==2);
    np_check_callback(); assert(!(local_events&1));
    /* Both peers must finish the loading assertion before either sends BYE.
     * Otherwise small startup/relay jitter makes this test race its own teardown. */
    const char *barrier=getenv("GOW3_TEST_SIGNAL_BARRIER");
    if (barrier) {
        char path[1024];
        assert(snprintf(path,sizeof(path),"%s/%s.ready",barrier,config.self)<(int)sizeof(path));
        FILE *ready=fopen(path,"wb"); assert(ready); fclose(ready);
        assert(snprintf(path,sizeof(path),"%s/%s.ready",barrier,config.peer)<(int)sizeof(path));
        int64_t deadline=np_signaling_ms()+5000;
        while (!(ready=fopen(path,"rb")) && np_signaling_ms()<deadline) {
            struct timespec pause={0,10000000}; nanosleep(&pause,NULL);
        }
        assert(ready); fclose(ready);
    }
    /* Both processes release and recreate the peer: model a return to matchmaking. */
    int previous_connection=connection;
    assert(np_signaling_terminate_connection(context,connection)==0);
    assert(np_signaling_from_id(context,peer,&found)==NP_SIG_CONNECTION_NOT_FOUND);
    struct timespec disconnect_pause={0,500000000}; nanosleep(&disconnect_pause,NULL);
    local_events=0;
    assert(np_signaling_activate(context,peer,&connection)==0 && connection!=previous_connection);
    until=np_signaling_ms()+5000;
    while (np_signaling_ms()<until && !(local_events&(1u<<12))) {
        np_check_callback(); struct timespec pause={0,10000000}; nanosleep(&pause,NULL);
    }
    assert((local_events&(1u<<1)) && (local_events&(1u<<12)) && !(local_events&1));
    assert(np_signaling_status(context,connection,&status,NULL,NULL)==0 && status==2);
    local_terminate_on_dead=timeout_test;
    until=np_signaling_ms()+(timeout_test ? 8000 : 1500);
    while (np_signaling_ms()<until && !(local_events&1)) {
        np_check_callback(); struct timespec pause={0,10000000}; nanosleep(&pause,NULL);
    }
    if (!timeout_test) { puts("local signaling: established; simulating process loss"); fflush(stdout); _Exit(0); }
    assert((local_events&1) && local_dead_error==(int32_t)0x80552710);
    assert(local_dead_count==1);
    assert(np_signaling_status(context,connection,&status,NULL,NULL)==NP_SIG_CONNECTION_NOT_FOUND);
    quality[1]=0xdeadbeef;
    assert(np_signaling_info(context,connection,1,&quality[1])==NP_SIG_CONNECTION_NOT_FOUND);
    assert(np_signaling_info(context,connection,2,&quality[1])==NP_SIG_CONNECTION_NOT_FOUND);
    assert(quality[1]==0xdeadbeef);
    for (int i=0;i<20;++i) np_check_callback();
    assert(local_dead_count==1);
    int old_connection=connection;
    assert(np_signaling_activate(context,peer,&connection)==0 && connection!=old_connection);
    assert(np_signaling_terminate_connection(context,connection)==0);
    assert(np_signaling_term()==0);
    assert(!np_signaling_worker_running);
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_create(owner,local_callback,NULL,&context)==0);
    assert(np_signaling_term()==0 && !np_signaling_worker_running);
    puts("local signaling: loading pause, callback thread, timeout cleanup and reactivation passed");
    return 0;
}

#include "dynamic_peer_fixture.h"
static void dynamic_ack(LocalPeerSocket socket,unsigned char token) {
    unsigned char wire[64];
    int n=dynamic_receive(socket,wire,sizeof(wire));
    assert(n==28 && !memcmp(wire,"TLS1",4) && wire[4]==token);
    uint32_t op; memcpy(&op,wire+20,4); assert(ntohl(op)==1);
    op=htonl(2); memcpy(wire+20,&op,4); dynamic_send(socket,wire,28,49000);
}
static int test_dynamic_signaling(void) {
    char path[1024]; dynamic_setup(path); local_callback_thread=pthread_self();
    unsigned char self[36]="Self",a_name[36]="PeerA",b_name[36]="PeerB";
    int ctx=-1,a=-1,b=-1; uint32_t status=99,ip; uint16_t port;
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_create(self,local_callback,NULL,&ctx)==0);
    assert(np_signaling_activate(ctx,a_name,&a)==NP_SIG_PEER_UNREACHABLE && a==-1);
    LocalPeerSocket sa=local_peer_open(dynamic_ip(61),49000),sb=local_peer_open(dynamic_ip(62),49000);
    assert(sa!=LOCAL_PEER_INVALID && sb!=LOCAL_PEER_INVALID);
    dynamic_roster(path,1);
    assert(np_signaling_activate(ctx,a_name,&a)==0 && np_signaling_activate(ctx,b_name,&b)==0 && a!=b);
    /* Exercise the real pump with aged timestamps, without a slow 12s sleep:
     * discovery at the first heartbeat must not kill an initial connection. */
    pthread_mutex_lock(&np_signaling_lock);
    np_signaling_peer_id(np_signaling_find(ctx),a)->last_rx=np_signaling_ms()-6000;
    pthread_mutex_unlock(&np_signaling_lock);
    np_signaling_pump();
    assert(np_signaling_status(ctx,a,&status,&ip,&port)==0 && status==1);
    pthread_mutex_lock(&np_signaling_lock);
    np_signaling_peer_id(np_signaling_find(ctx),a)->last_rx=np_signaling_ms()-13000;
    pthread_mutex_unlock(&np_signaling_lock);
    np_signaling_pump(); np_check_callback();
    assert(np_signaling_status(ctx,a,&status,&ip,&port)==0 && status==0 && local_dead_count==1);
    char old_probe[64]; while (recv(sa,old_probe,sizeof(old_probe),0)>=0) {}
    assert(np_signaling_activate(ctx,a_name,&a)==0);
    dynamic_ack(sa,0x11); dynamic_ack(sb,0x22); dynamic_pause(); np_check_callback();
    assert(np_signaling_status(ctx,a,&status,&ip,&port)==0 && status==2 && ip==dynamic_ip(61));
    assert(np_signaling_status(ctx,b,&status,&ip,&port)==0 && status==2 && ip==dynamic_ip(62));
    dynamic_roster(path,2); np_check_callback();
    assert(np_signaling_status(ctx,a,&status,&ip,&port)==0 && status==0);
    assert(np_signaling_status(ctx,b,&status,&ip,&port)==0 && status==2);
    assert(local_dead_count==2);
    /* Discard old probes before responding using the new token/connection. */
    char discard[64]; while (recv(sa,discard,sizeof(discard),0)>=0) {}
    int fresh=-1; assert(np_signaling_activate(ctx,a_name,&fresh)==0 && fresh!=a);
    dynamic_ack(sa,0x33); dynamic_pause(); np_check_callback();
    assert(np_signaling_status(ctx,fresh,&status,&ip,&port)==0 && status==2);
    dynamic_roster(path,0); np_check_callback();
    assert(np_signaling_status(ctx,fresh,&status,&ip,&port)==0 && status==0);
    assert(np_signaling_status(ctx,b,&status,&ip,&port)==0 && status==0);
    assert(local_dead_count==4);
    int found=-1; assert(np_signaling_from_id(ctx,a_name,&found)==NP_SIG_CONNECTION_NOT_FOUND);
    assert(np_signaling_delete(ctx)==0 && np_signaling_term()==0);
    local_peer_close(sa); local_peer_close(sb); dynamic_cleanup(path);
    puts("dynamic signaling: solo launch, three endpoints, independent connections, rotation and leave passed");
    return 0;
}
static void delayed_echo(LocalPeerSocket socket,unsigned char wire[28]) {
    uint32_t op=htonl(2); memcpy(wire+20,&op,4);
    dynamic_send(socket,wire,28,49000);
}
static int test_delayed_signaling(void) {
    char path[1024]; dynamic_setup(path); local_callback_thread=pthread_self();
    dynamic_roster(path,1);
    unsigned char self[36]="Self",name[36]="PeerA",first[28],second[28],third[28];
    int ctx=-1,connection=-1; uint32_t status=99;
    LocalPeerSocket remote=local_peer_open(dynamic_ip(61),49000);
    assert(remote!=LOCAL_PEER_INVALID);
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_create(self,local_callback,NULL,&ctx)==0);
    assert(np_signaling_activate(ctx,name,&connection)==0);
    assert(dynamic_receive(remote,first,sizeof(first))==28);
    /* Reply to the first probe only AFTER the next probe was sent. The old
     * latest-nonce-only implementation silently drops this valid reply. */
    assert(dynamic_receive(remote,second,sizeof(second))==28);
    dynamic_pause(); delayed_echo(remote,first); dynamic_pause();
    assert(np_signaling_status(ctx,connection,&status,NULL,NULL)==0 && status==2);
    uint32_t rtt=0; assert(np_signaling_info(ctx,connection,1,&rtt)==0 && rtt>=250000);
    assert(dynamic_receive(remote,third,sizeof(third))==28);
    delayed_echo(remote,third); dynamic_pause();
    delayed_echo(remote,second); dynamic_pause(); /* out of order is valid */
    pthread_mutex_lock(&np_signaling_lock);
    NpSignalingPeer *peer=np_signaling_peer_id(np_signaling_find(ctx),connection);
    assert(peer->rtt_count==3); int64_t last_rx=peer->last_rx;
    pthread_mutex_unlock(&np_signaling_lock);
    delayed_echo(remote,first); /* replay must not extend connection life */
    uint32_t unknown=htonl(0xfedcba98); memcpy(first+24,&unknown,4);
    delayed_echo(remote,first); dynamic_pause();
    pthread_mutex_lock(&np_signaling_lock);
    assert(peer->rtt_count==3 && peer->last_rx==last_rx);
    pthread_mutex_unlock(&np_signaling_lock);
    unsigned char expired[28]; assert(dynamic_receive(remote,expired,sizeof(expired))==28);
    uint32_t expired_nonce; memcpy(&expired_nonce,expired+24,4); expired_nonce=ntohl(expired_nonce);
    pthread_mutex_lock(&np_signaling_lock);
    for (int i=0;i<NP_SIG_PENDING_PROBES;++i)
        if (peer->probes[i].nonce==expired_nonce)
            peer->probes[i].sent_us=np_signaling_us()-NP_SIG_REPLY_MAX_US-1;
    pthread_mutex_unlock(&np_signaling_lock);
    delayed_echo(remote,expired); dynamic_pause();
    pthread_mutex_lock(&np_signaling_lock);
    assert(peer->rtt_count==3 && peer->last_rx==last_rx);
    peer->last_rx=np_signaling_ms()-6000;
    pthread_mutex_unlock(&np_signaling_lock);
    np_signaling_pump(); np_check_callback();
    assert(np_signaling_status(ctx,connection,&status,NULL,NULL)==0 && status==0);
    char discard[64]; while (recv(remote,discard,sizeof(discard),0)>=0) {}
    assert(np_signaling_activate(ctx,name,&connection)==0);
    delayed_echo(remote,second); dynamic_pause();
    assert(np_signaling_status(ctx,connection,&status,NULL,NULL)==0 && status==1);
    dynamic_ack(remote,0x11); dynamic_pause();
    assert(np_signaling_status(ctx,connection,&status,NULL,NULL)==0 && status==2);
    assert(np_signaling_delete(ctx)==0 && np_signaling_term()==0);
    local_peer_close(remote); dynamic_cleanup(path);
    puts("delayed signaling: >250ms RTT, reordered replies, replay rejection, timeout and reset passed");
    return 0;
}
/* The other player's request is reported (event 10). While the game handles that, their answer arrives on
 * the network thread and sets events 1 and 12 together. The game must hear 1 before 12. */
static int order_context, order_connection, order_count, order_seen[8], order_drop;
static const unsigned char *order_activate; /* player to activate when a connection is reported dead */
static int order_restart; /* the new connection is complete before the callback returns */
static int order_nested; /* while "established" is handled: 1 = another thread checks too, 2 = the game itself */
static void *order_other_thread(void *unused) { (void)unused; np_check_callback(); return NULL; }
static void ABI order_callback(uint32_t context,uint32_t connection,int32_t event,int32_t error,void *arg) {
    (void)error; (void)arg;
    if (order_count<8) order_seen[order_count++]=event;
    if (event==10) {
        pthread_mutex_lock(&np_signaling_lock);
        NpSignalingPeer *peer=np_signaling_peer_id(np_signaling_find((int)context),(int)connection);
        peer->status=2; peer->events|=(1u<<1)|(1u<<12);
        pthread_mutex_unlock(&np_signaling_lock);
    }
    if (event==0 && order_activate) {
        int next=-1; assert(np_signaling_activate((int)context,order_activate,&next)==0);
        assert((next==(int)connection)==!strcmp((const char *)order_activate,"PeerA"));
        if (order_restart) {
            pthread_mutex_lock(&np_signaling_lock);
            NpSignalingPeer *peer=np_signaling_peer_id(np_signaling_find((int)context),next);
            peer->status=2; peer->remote_active=1; peer->events|=(1u<<1)|(1u<<12);
            pthread_mutex_unlock(&np_signaling_lock);
        }
    }
    if (event==1 && order_nested) {
        int before=order_count; pthread_t other;
        if (order_nested==1) {
            assert(pthread_create(&other,NULL,order_other_thread,NULL)==0 && pthread_join(other,NULL)==0);
            assert(order_count==before); /* "both sides active" waits until this returns */
        } else {
            np_check_callback(); assert(order_count==before+1 && order_seen[before]==12);
        }
    }
    if (event==order_drop) assert(np_signaling_terminate_connection((int)context,(int)connection)==0);
}
static int test_event_order(void) {
    char path[1024]; dynamic_setup(path); dynamic_roster(path,1);
    unsigned char self[36]="Self",name[36]="PeerA",other[36]="PeerB";
    LocalPeerSocket remote=local_peer_open(dynamic_ip(61),49000); assert(remote!=LOCAL_PEER_INVALID);
    /* The other player left: dead (0) and peer deactivated (11) wait together. */
    for (int round=0;round<2;++round) {
        order_count=0; order_drop=-1; order_activate=round ? other : name;
        assert(np_signaling_init(0,0,0,0)==0);
        assert(np_signaling_create(self,order_callback,NULL,&order_context)==0);
        assert(np_signaling_activate(order_context,name,&order_connection)==0);
        pthread_mutex_lock(&np_signaling_lock);
        NpSignalingPeer *peer=np_signaling_peer_id(np_signaling_find(order_context),order_connection);
        peer->desired=0; peer->status=0; peer->remote_active=0; peer->events=(1u<<11)|1u;
        pthread_mutex_unlock(&np_signaling_lock);
        np_check_callback();
        assert(order_seen[0]==0);
        /* The same player again: the old goodbye must not hit the new attempt.
         * Somebody else: the goodbye must still arrive, so its place is not free yet. */
        assert(round ? order_count>=2 && order_seen[1]==11 : order_count==1);
        assert(np_signaling_delete(order_context)==0 && np_signaling_term()==0);
    }
    order_activate=NULL;
    for (int round=0;round<2;++round) {
        order_count=0; order_drop=round ? 1 : -1;
        assert(np_signaling_init(0,0,0,0)==0);
        assert(np_signaling_create(self,order_callback,NULL,&order_context)==0);
        assert(np_signaling_activate(order_context,name,&order_connection)==0);
        pthread_mutex_lock(&np_signaling_lock);
        np_signaling_peer_id(np_signaling_find(order_context),order_connection)->events|=1u<<10;
        pthread_mutex_unlock(&np_signaling_lock);
        for (int i=0;i<3;++i) np_check_callback();
        assert(order_seen[0]==10 && order_seen[1]==1);
        /* A connection that the game ends while handling an event reports nothing more. */
        assert(round ? order_count==2 : order_count==3 && order_seen[2]==12);
        assert(np_signaling_delete(order_context)==0 && np_signaling_term()==0);
    }
    order_drop=-1;
    for (order_nested=1;order_nested<=2;++order_nested) {
        order_count=0;
        assert(np_signaling_init(0,0,0,0)==0);
        assert(np_signaling_create(self,order_callback,NULL,&order_context)==0);
        assert(np_signaling_activate(order_context,name,&order_connection)==0);
        pthread_mutex_lock(&np_signaling_lock);
        NpSignalingPeer *peer=np_signaling_peer_id(np_signaling_find(order_context),order_connection);
        peer->status=2; peer->remote_active=1; peer->events|=(1u<<1)|(1u<<12);
        pthread_mutex_unlock(&np_signaling_lock);
        for (int i=0;i<2;++i) np_check_callback();
        assert(order_count==2 && order_seen[0]==1 && order_seen[1]==12); /* each exactly once */
        assert(np_signaling_delete(order_context)==0 && np_signaling_term()==0);
    }
    order_nested=0;
    /* While "dead" is handled, the game reconnects and the new 1 and 12 arrive at once. An old 12 also waited. */
    order_count=0; order_activate=name; order_restart=1;
    assert(np_signaling_init(0,0,0,0)==0);
    assert(np_signaling_create(self,order_callback,NULL,&order_context)==0);
    assert(np_signaling_activate(order_context,name,&order_connection)==0);
    pthread_mutex_lock(&np_signaling_lock);
    NpSignalingPeer *again=np_signaling_peer_id(np_signaling_find(order_context),order_connection);
    again->desired=0; again->status=0; again->remote_active=0; again->events=(1u<<12)|1u;
    pthread_mutex_unlock(&np_signaling_lock);
    for (int i=0;i<2;++i) np_check_callback();
    assert(order_count==3 && order_seen[0]==0 && order_seen[1]==1 && order_seen[2]==12);
    assert(np_signaling_delete(order_context)==0 && np_signaling_term()==0);
    order_activate=NULL; order_restart=0;
    local_peer_close(remote); dynamic_cleanup(path);
    puts("event order: established before both sides active, nothing after termination, reset, reuse and two threads: passed");
    return 0;
}
int main(int argc,char **argv) {
    if (argc==2 && !strcmp(argv[1],"--event-order")) return test_event_order();
    if (argc==2 && !strcmp(argv[1],"--local-peer")) return test_local_signaling_process(0);
    if (argc==2 && !strcmp(argv[1],"--dynamic-peer")) return test_dynamic_signaling();
    if (argc==2 && !strcmp(argv[1],"--delayed-peer")) return test_delayed_signaling();
    if (argc==2 && !strcmp(argv[1],"--local-peer-timeout")) return test_local_signaling_process(1);
    unsigned char param[128]={0}, result[64]={0}; /* the game zeroes the pointers it does not want */
    uint32_t value;

    /* MsgDialog: a user message finishes with OK; a progress bar runs until closed. */
    assert(msg_init()==0);
    memset(param+56,0,4); param[56]=1;
    assert(msg_open(param)==0 && msg_status()==DIALOG_FINISHED);
    assert(msg_result(result)==0);
    memcpy(&value,result+4,4); assert(value==1);
    param[56]=2;
    assert(msg_open(param)==0 && msg_status()==DIALOG_RUNNING);
    assert(msg_result(result)==DIALOG_NOT_FINISHED);
    assert(msg_progress(0,50)==0 && msg_progress(1,50)==DIALOG_PARAM_INVALID);
    assert(msg_close()==0 && msg_status()==DIALOG_FINISHED && msg_close()==DIALOG_NOT_RUNNING);
    assert(msg_progress(0,100)==DIALOG_NOT_RUNNING);
    assert(msg_result(NULL)==DIALOG_ARG_NULL);
    assert(msg_term()==0 && msg_open(NULL)==DIALOG_ARG_NULL);

    /* SaveDataDialog: mode at offset 52 (5 = progress bar); result after the mode field. */
    assert(save_init()==0 && save_ready()==1);
    param[52]=5;
    assert(save_open(param)==0 && save_status()==DIALOG_RUNNING && save_progress(0,10)==0);
    assert(save_close()==0 && save_result(result)==0);
    memcpy(&value,result+8,4); assert(value==0); /* closed by the game: no button */
    param[52]=2;
    assert(save_open(param)==0 && save_status()==DIALOG_FINISHED && save_result(result)==0);
    memcpy(&value,result+8,4); assert(value==1);
    assert(save_term()==0);

    /* Save list: the player's choice comes back as the save directory. */
    char names[2][32]={"SAVE0001","SAVE0002"}, chosen[32];
    unsigned char items[64]={0}, list[128]={0}, out[64]={0};
    const char *names_ptr=names[0]; uint32_t name_count=2; const char *new_title="New";
    memcpy(items+16,&names_ptr,8); memcpy(items+24,&name_count,4); memcpy(items+32,&new_title,8);
    unsigned char *items_ptr=items; char *chosen_ptr=chosen;
    list[52]=1; list[56]=2; memcpy(list+72,&items_ptr,8);
    memcpy(out+16,&chosen_ptr,8);
    assert(save_init()==0 && save_open(list)==0 && save_status()==DIALOG_RUNNING);
    choice_next=2; /* entries: New save, SAVE0001, SAVE0002 */
    assert(save_status()==DIALOG_FINISHED && save_result(out)==0 && !strcmp(chosen,"SAVE0002"));
    memcpy(&value,out+4,4); assert(value==0);
    memcpy(&value,out+8,4); assert(value==1);
    assert(save_open(list)==0);
    choice_next=0;
    assert(save_status()==DIALOG_FINISHED && save_result(out)==0 && chosen[0]==0); /* new save */
    assert(save_open(list)==0);
    choice_next=-2;
    assert(save_status()==DIALOG_FINISHED && save_result(out)==0);
    memcpy(&value,out+4,4); assert(value==SAVE_RESULT_CANCELED);
    assert(save_term()==0);

    /* PlayGo: installed, full speed, progress never divides by zero. */
    int32_t handle=0; uint64_t progress[2]; int32_t speed; uint16_t chunk=0;
    assert(playgo_init(NULL)==0 && playgo_open(&handle,NULL)==0);
    /* No playgo-chunk.dat: TLOU's 64 chunks (a dump without it stopped at the first save load). */
    {
        uint32_t chunks=0; uint16_t last=63;
        assert(playgo_chunk_ids(handle,NULL,0,&chunks)==0 && chunks==64);
        assert(playgo_prefetch(handle,&last,1,3)==0);
    }
    assert(playgo_get_speed(handle,&speed)==0 && speed==2);
    assert(playgo_progress(handle,&chunk,1,progress)==0 && progress[0]==progress[1] && progress[1]);
    assert(playgo_progress(handle,&chunk,0,progress)==PLAYGO_BAD_SIZE);
    assert(playgo_todo(handle,&chunk,1)==0 && playgo_todo(handle,NULL,1)==PLAYGO_BAD_POINTER);
    uint64_t mask=0;
    assert(playgo_get_language(handle,&mask)==0 && mask==(UINT64_C(1)<<62));
    assert(playgo_set_language(handle,UINT64_C(1)<<55)==0);
    assert(playgo_get_language(handle,&mask)==0 && mask==(UINT64_C(1)<<55));
    assert(playgo_get_language(handle,NULL)==PLAYGO_BAD_POINTER);
    int64_t eta=-1;
    assert(playgo_eta(handle,&chunk,1,&eta)==0 && eta==0);
    uint16_t invalid_chunk=100;
    eta=42;
    assert(playgo_eta(handle,&invalid_chunk,1,&eta)==PLAYGO_BAD_CHUNK && eta==42);
    assert(playgo_prefetch(handle,&chunk,1,3)==0);
    assert(playgo_prefetch(handle,&invalid_chunk,1,3)==PLAYGO_BAD_CHUNK);
    uint32_t pending=7; unsigned char untouched[4]={1,2,3,4};
    assert(playgo_get_todo(handle,untouched,1,&pending)==0 && pending==0 && untouched[0]==1);
    assert(playgo_get_todo(handle,untouched,0,&pending)==PLAYGO_BAD_SIZE);
    assert(playgo_close(handle)==0 && playgo_close(handle)==PLAYGO_BAD_HANDLE && playgo_terminate()==0);

    /* PlayGo: a dub whose speech file is missing is not downloaded; the game then takes English. */
    test_playgo_build();
    int8_t loci[3]={-1,-1,-1}; uint16_t three[3]={0,1,2};
    assert(playgo_init(NULL)==0 && playgo_open(&handle,NULL)==0);
    assert(playgo_chunk_ids(handle,NULL,0,&pending)==0 && pending==3);
    assert(playgo_locus(handle,three,3,loci)==0 && loci[0]==3 && loci[1]==3 && loci[2]==0);
    set_env("GOW3_PLAYGO_ALL_LOCAL","1");
    assert(playgo_init(NULL)==0 && playgo_locus(handle,three,3,loci)==0 && loci[2]==3);
    set_env("GOW3_PLAYGO_ALL_LOCAL",NULL);
    assert(playgo_close(handle)==0 && playgo_terminate()==0);

    /* Trophies: none until earned; an earned one is saved, reported back and shown once. */
    snprintf(test_user,sizeof(test_user),"services-test-user-%d",(int)getpid());
    mkdir(test_user,0755);
    uint32_t flags[4]={~0u,~0u,~0u,~0u}, count=7;
    assert(trophy_unlock_state(1,1,flags,&count)==0 && !flags[0] && !flags[3] && count==0);
    assert(trophy_unlock_state(1,1,NULL,&count)==TROPHY_INVALID && trophy_release(0)==TROPHY_INVALID);
    int32_t trophy_ctx=0, trophy_hd=0, platinum=0;
    /* A label without a list keeps nothing. */
    int32_t no_list_ctx=0;
    assert(trophy_context(&no_list_ctx,1,9,0)==0 && trophy_unlock(no_list_ctx,1,3,&platinum)==0 && trophies_shown==0);
    /* The Last of Us Remastered: service label 0, trophy00.trp. */
    assert(trophy_context(&trophy_ctx,1,0,0)==0 && trophy_handle(&trophy_hd)==0);
    assert(trophy_register(trophy_ctx,trophy_hd,0)==0);
    assert(trophy_unlock(trophy_ctx,trophy_hd,7,&platinum)==0 && trophies_shown==1 && trophy_last_shown==7);
    assert(trophy_unlock_state(trophy_ctx,trophy_hd,flags,&count)==0 && flags[0]==1u<<7 && count==1);
    trophies_shown=0;
    { char p0[128]; trophy_file(0,p0,sizeof(p0)); remove(p0); }
    assert(trophy_context(&trophy_ctx,1,2,0)==0 && trophy_handle(&trophy_hd)==0);
    trophy_lists_shown=0;
    assert(trophy_register(trophy_ctx,trophy_hd,0)==0 && trophy_lists_shown==1);
    assert(trophy_unlock(trophy_ctx,trophy_hd,5,&platinum)==0 && platinum==-1 && trophies_shown==1 && trophy_last_shown==5);
    assert(trophy_unlock(trophy_ctx,trophy_hd,5,&platinum)==0 && trophies_shown==1);
    assert(trophy_unlock(trophy_ctx,trophy_hd,128,&platinum)==TROPHY_INVALID);
    assert(trophy_unlock_state(trophy_ctx,trophy_hd,flags,&count)==0 && flags[0]==1u<<5 && !flags[1] && count==1);
    /* The next start reads it back. */
    memset(trophy_flags,0,sizeof(trophy_flags)); memset(trophy_loaded,0,sizeof(trophy_loaded));
    memset(trophy_contexts,0,sizeof(trophy_contexts));
    assert(trophy_context(&trophy_ctx,1,2,0)==0);
    assert(trophy_unlock_state(trophy_ctx,trophy_hd,flags,&count)==0 && flags[0]==1u<<5 && count==1);
    char trophy_path[128];
    trophy_file(2,trophy_path,sizeof(trophy_path)); remove(trophy_path);
    snprintf(trophy_path,sizeof(trophy_path),"%s/trophy",test_user); rmdir(trophy_path); rmdir(test_user);

    /* PSN: signed out by default; GOW3_NP_SIGNED_IN pretends a sign-in, with no transfers. */
    int32_t state=-1, polled=-1; unsigned char npid[36]; uint64_t account=0;
    np_signed_in_mode=0;
    assert(np_state(1,&state)==0 && state==1 && np_get_np_id(1,npid)==NP_SIGNED_OUT);
    assert(netctl_state(&state)==0 && state==0 && netctl_info(14,npid)==NET_CTL_NOT_CONNECTED);
    assert(np_poll(1,&polled)==0 && polled==NP_SIGNED_OUT);
    np_signed_in_mode=1;
    assert(np_state(1,&state)==0 && state==2 && netctl_state(&state)==0 && state==3);
    memset(npid,0xff,sizeof(npid));
    assert(np_get_np_id(1,npid)==0 && !strcmp((char *)npid,"Hunter") && npid[16]==0 && npid[35]==0);
    assert(np_get_account_id(1,&account)==0 && account!=0);
    assert(netctl_info(14,npid)==0 && !strcmp((char *)npid,"10.0.0.2"));
    assert(np_poll(1,&polled)==0 && polled==0);
    /* Socket contracts are exercised separately in test_net.c. */
    np_signed_in_mode=0;
    test_signaling();

    /* URI parsing (no network): size query first, then the parts copied into the pool. */
    uint64_t need=0; unsigned char element[80]; char uri_pool[256]; char *part;
    const char *uri="http://t1.campaign.config.s3.amazonaws.com/campaign3.config.txt.crypt";
    assert(http_uri_parse(element,uri,NULL,&need,0)==0 && need>strlen(uri));
    assert(http_uri_parse(element,uri,uri_pool,&need,need-1)==HTTP_OUT_OF_MEMORY);
    assert(http_uri_parse(element,uri,uri_pool,&need,need)==0);
    memcpy(&part,element+8,8); assert(!strcmp(part,"http"));
    memcpy(&part,element+32,8); assert(!strcmp(part,"t1.campaign.config.s3.amazonaws.com"));
    memcpy(&part,element+40,8); assert(!strcmp(part,"/campaign3.config.txt.crypt"));
    memcpy(&part,element+48,8); assert(!strcmp(part,""));
    uint16_t port; memcpy(&port,element+64,2); assert(port==80);
    assert(http_uri_parse(element,"https://user:pw@host:8443/a/b?x=1#f",uri_pool,&need,sizeof(uri_pool))==0);
    memcpy(&part,element+16,8); assert(!strcmp(part,"user"));
    memcpy(&part,element+24,8); assert(!strcmp(part,"pw"));
    memcpy(&part,element+32,8); assert(!strcmp(part,"host"));
    memcpy(&part,element+48,8); assert(!strcmp(part,"?x=1"));
    memcpy(&part,element+56,8); assert(!strcmp(part,"#f"));
    memcpy(&port,element+64,2); assert(port==8443);
    char built[128]; uint64_t built_need=0;
    assert(http_uri_build(built,&built_need,sizeof(built),element,0xffff)==0);
    assert(!strcmp(built,"https://user:pw@host:8443/a/b?x=1#f") && built_need==strlen(built)+1);
    assert(http_uri_build(built,NULL,4,element,0xffff)==HTTP_OUT_OF_MEMORY);
    assert(http_uri_parse(element,uri,uri_pool,&need,sizeof(uri_pool))==0);
    assert(http_uri_build(built,NULL,sizeof(built),element,0xffff)==0 && !strcmp(built,uri)); /* port 80 left out */

    float ratio=0; assert(safe_area(&ratio)==0 && ratio==1.0f && safe_area(NULL)==SYSTEM_PARAMETER);
    puts("services test: ok");
    return 0;
}
// Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-12-26, 2026-12-29, 2027-01-01. See CHANGES.md.
