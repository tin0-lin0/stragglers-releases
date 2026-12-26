/* The game's voice calls (src/runtime_voice.c) with a sound file as microphone and a silent
 * sound system: what is sent, and above all when nothing may be sent. Hearing runs for every
 * player, so also: a speaker that is missing, slow or hanging, and how loud others can get. */
#undef NDEBUG
#define _GNU_SOURCE
#define GOW3_VOICE_LAB /* a sound file as microphone */
#include <assert.h>
#include <SDL3/SDL.h>
#include <math.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#define VOICE_BLOCK_TEST 160 /* 10 ms */
/* The speaker. Everything else stays SDL's. */
static enum { REAL, NONE, SLOW, HANGS, HANGS_LATER } speaker_mode;
static int speaker_opens, speaker_calls, microphone_opens; static float heard_peak, heard_loudest; static double heard_sum; static long heard_count;
static bool speaker_waits(void) { __atomic_add_fetch(&speaker_calls,1,__ATOMIC_RELAXED); if (__atomic_load_n(&speaker_mode,__ATOMIC_RELAXED)==SLOW) SDL_DelayNS(300000000); while (__atomic_load_n(&speaker_mode,__ATOMIC_RELAXED)>=HANGS) SDL_DelayNS(1000000); return true; }
static SDL_AudioStream *fake_open(SDL_AudioDeviceID device,const SDL_AudioSpec *spec,SDL_AudioStreamCallback callback,void *user) {
    if (device==SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        __atomic_add_fetch(&speaker_opens,1,__ATOMIC_RELAXED);
        if (speaker_mode==NONE) return NULL;
        if (speaker_mode!=HANGS_LATER) speaker_waits();
    } else __atomic_add_fetch(&microphone_opens,1,__ATOMIC_RELAXED);
    return SDL_OpenAudioDeviceStream(device,spec,callback,user);
}
static bool fake_put(SDL_AudioStream *stream,const void *data,int bytes) {
    if (speaker_mode!=REAL) speaker_waits();
    const float *v=data; float e=0; const int n=bytes/(int)sizeof(float);
    for (int i=0;i<n;++i) { e+=v[i]*v[i]; if (fabsf(v[i])>heard_peak) heard_peak=fabsf(v[i]); }
    if (n==VOICE_BLOCK_TEST) { heard_sum+=e; heard_count+=n; if (e/n>heard_loudest*heard_loudest) heard_loudest=sqrtf(e/n); }
    return SDL_PutAudioStreamData(stream,data,bytes);
}
static const char *microphone_name; /* what the default microphone is called, NULL: its real name */
static const char *const *microphones; /* the names of all of them, NULL: the real list */
static const char *fake_name(SDL_AudioDeviceID device) {
    const char *n=__atomic_load_n(&microphone_name,__ATOMIC_RELAXED); if (n && device==SDL_AUDIO_DEVICE_DEFAULT_RECORDING) return n;
    const char *const *all=__atomic_load_n(&microphones,__ATOMIC_RELAXED); return all && device<10 ? all[device-1] : SDL_GetAudioDeviceName(device);
}
static SDL_AudioDeviceID *fake_list(int *count) {
    const char *const *all=__atomic_load_n(&microphones,__ATOMIC_RELAXED); if (!all) return SDL_GetAudioRecordingDevices(count);
    int n=0; while (all[n]) ++n;
    SDL_AudioDeviceID *list=SDL_malloc((size_t)(n+1)*sizeof(*list)); for (int i=0;i<n;++i) list[i]=(SDL_AudioDeviceID)(i+1);
    list[n]=0; *count=n; return list;
}
#define SDL_GetAudioDeviceName fake_name
#define SDL_GetAudioRecordingDevices fake_list
#define SDL_OpenAudioDeviceStream fake_open
#define SDL_PutAudioStreamData fake_put
#include "../src/runtime_voice.c"
#include "../src/voice_opus.c"
uintptr_t runtime_lookup(const RuntimeExport *t,size_t c,const char *n) { (void)t; (void)c; (void)n; return 0; }

static void pause_ms(int ms) { SDL_DelayNS((Uint64)ms*1000000u); }
static void set(const char *name,const char *value) {
#ifdef _WIN32
    _putenv_s(name,value);
#else
    setenv(name,value,1);
#endif
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(),name,value,true);
}
static uint32_t mic, headset, net, player[32];
static void open_ports(void) { /* as the game does it */
    PortParam p={IN_DEVICE,0,0,1,1,0,0}; uint32_t param=0;
    assert(!voice_init(&param,100)); assert(!voice_create(&mic,&p));
    p.type=OUT_DEVICE; p.device=2; assert(!voice_create(&headset,&p));
    p.type=OUT_VOICE; p.value=4650; assert(!voice_create(&net,&p));
    assert(!voice_start(NULL)); assert(!voice_connect(mic,net));
    p.type=IN_VOICE; p.threshold=100; p.mute=1;
    for (int i=0;i<32;++i) { assert(!voice_create(&player[i],&p)); assert(!voice_connect(player[i],headset)); assert(!voice_set_mute(player[i],0)); }
}
static int sent(int ms) { /* bytes the game gets in this time */
    int total=0; uint8_t b[384];
    for (int t=0;t<ms;t+=16) {
        PortInfo info; assert(!voice_info(net,&info)); assert(info.bytes%VOICE_BYTES==0 && info.bytes<=384);
        uint32_t n=sizeof(b); if (info.bytes) { assert(!voice_read(net,b,&n)); total+=(int)n; }
        pause_ms(16);
    }
    return total;
}
static void gone(void) { for (int i=0;i<200;++i) { pthread_mutex_lock(&lock); int a=alive; pthread_mutex_unlock(&lock); if (!a) return; pause_ms(10); } assert(!"thread still there"); }
static void quiet_when(const char *what) { sent(60); int n=sent(400); if (n) { printf("still sending: %s (%d bytes)\n",what,n); abort(); } PortInfo i; assert(!voice_info(net,&i) && i.state!=STATE_RUNNING); }
static int traced(const char *what) { /* how often this is in the log so far */
    int n=0; char line[256]; FILE *f=fopen("voice-test.log","r"); if (!f) return 0;
    while (fgets(line,sizeof(line),f)) n+=strstr(line,what)!=NULL;
    fclose(f); return n;
}
static void device(const char *name,const char *expected) { /* the silent sound system's own microphone */
    set("GOW3_VOICE_MIC",name); int opened=expected ? traced(expected) : 0, closed=traced("microphone closed"), all=traced("microphone d")+traced("microphone chosen");
    open_ports(); pause_ms(400);
    if (!expected) { assert(traced("microphone d")+traced("microphone chosen")==all); voice_end(); gone(); return; }
    assert(traced(expected)==opened+1 && traced("microphone closed")==closed);
    voice_set_mute(mic,1); pause_ms(300); assert(traced("microphone closed")==closed+1);           /* really closed, not only silent */
    voice_set_mute(mic,0); pause_ms(300); assert(traced(expected)==opened+2);
    voice_stop(); pause_ms(300); assert(traced("microphone closed")==closed+2); voice_start(NULL); pause_ms(300);
    voice_set_mute(mic,1); voice_set_mute(mic,0); pause_ms(300); /* too quick for the thread to see it muted */
    assert(traced("microphone closed")==closed+3 && traced(expected)==opened+4);
    voice_end(); gone(); assert(traced("microphone closed")==closed+4);
}
static void numbers(void) { /* lost, late, doubled and foreign blocks */
    Port p={0}; uint8_t b[VOICE_BYTES]={0}; b[23]=0x3d;
#define PUT(n) (b[0]=(uint8_t)(n),b[1]=(uint8_t)(n),take_block(&p,b))
#define IS(at,n) assert(!p.hole[(p.first+(at))%IN_FRAMES] && p.in[(p.first+(at))%IN_FRAMES][1]==(uint8_t)(n))
    PUT(254); PUT(255); PUT(2); assert(p.count==5); IS(0,254); IS(1,255); IS(4,2); assert(p.hole[2] && p.hole[3]);
    PUT(1); assert(p.count==5 && p.hole[2]); IS(3,1); PUT(1); PUT(254); assert(p.count==5); PUT(0); IS(2,0);   /* late, doubled */
    PUT(100); assert(p.count==6); IS(5,100); PUT(40); assert(p.count==7); IS(6,40);                                /* new start */
    for (int i=41;i<90;++i) PUT(i);
    assert(p.count==IN_FRAMES); IS(IN_FRAMES-1,89); IS(0,90-IN_FRAMES);
    p.count=0; p.playing=0; PUT(7); assert(p.count==1); IS(0,7);
    PUT(6); assert(p.count==2); IS(0,6); IS(1,7); PUT(6); PUT(4); assert(p.count==2); PUT(8); IS(2,8);           /* swapped at the start */
    p.count=0; p.playing=1; p.missing=2; PUT(12); assert(p.count==2 && p.hole[p.first]); IS(1,12);                /* 9 to 11 lost, two of them already filled in */
    p.count=0; p.missing=0; PUT(12); assert(!p.count); PUT(14); assert(p.count==2);
    assert(voice_block_valid(b)); b[23]=0x40; assert(!voice_block_valid(b)); /* the consoles' blocks end in six zero bits */
}
static volatile int hammering;
static void *hammer(void *seed) {
    unsigned x=(unsigned)(uintptr_t)seed*7919u+1;
    while (hammering) {
        x=x*1664525u+1013904223u; uint8_t b[768]; for (size_t i=0;i<sizeof(b);++i) b[i]=i%64==23 ? 0x3d : (uint8_t)(x>>(i%23));
        uint32_t id=x>>8&63, size=x>>16&1023; PortInfo info; uint8_t m; float v; PortParam p={IN_VOICE,100,0,1,4650,0,0};
        switch (x>>27&7) {
        case 0: case 1: case 2: if (size>768) size=768; voice_write(id,b,&size); break;
        case 3: size=384; voice_read(id,b,&size); break;
        case 4: voice_info(id,&info); voice_get_mute(id,&m); break;
        case 5: voice_set_volume(id,(float)(x>>20&7)); voice_get_volume(id,&v); break;
        case 6: voice_set_mute(id,x>>9&1); break;
        default: if (id>40) { voice_delete(id); voice_create(&id,&p); }
        }
    }
    return NULL;
}
static uint8_t talk[25][VOICE_BYTES]; /* a second of one player */
static void make_talk(float height,int kind) { /* 0 syllables, 1 noise, 2 a click in silence, 3 a steady tone, 4 quiet blocks and suddenly loud ones */
    VoiceEncoder *e=voice_encoder_new(); assert(e); unsigned x=1;
    for (int n=0;n<25;++n) {
        float v[VOICE_SAMPLES];
        for (int i=0;i<VOICE_SAMPLES;++i) {
            const int at=n*VOICE_SAMPLES+i; x=x*1664525u+1013904223u;
            v[i]=height*(kind==1 ? (float)(int32_t)x/2147483648.0f : kind==2 ? (float)(at%8000==4000) : kind==4 ? (n%4==3 ? 1 : 0.02f)*(float)cos(at*0.175) : (float)(sin(at*0.175)*(kind==3 ? 1 : (1+sin(at*0.002))/2)));
        }
        voice_encode(e,v,talk[n]);
    }
    voice_encoder_free(e);
}
static double slowest_call; /* ms, of the calls the game makes in every frame */
static void timed(uint64_t from) { double ms=(double)(now_ns()-from)/1e6; if (ms>slowest_call) slowest_call=ms; }
static void hear(int players,int ms) { /* what the game does while this many others talk */
    static uint8_t number[32]; static int block; const uint64_t start=now_ns(); uint64_t due=start; uint8_t b[384];
    while (now_ns()-start<(uint64_t)ms*1000000u) {
        for (;due<=now_ns();due+=40000000u) {
            for (int k=0;k<players;++k) {
                uint8_t one[VOICE_BYTES]; memcpy(one,talk[(block+k*3)%25],sizeof(one)); one[0]=number[k]++; uint32_t n=sizeof(one);
                const uint64_t t=now_ns(); assert(!voice_write(player[k],one,&n)); timed(t);
            }
            ++block;
        }
        PortInfo info; uint32_t n=sizeof(b); uint8_t m; const uint64_t t=now_ns();
        voice_info(net,&info); voice_read(net,b,&n); voice_info(player[0],&info); voice_get_mute(player[0],&m); timed(t);
        pause_ms(8);
    }
}
static double cpu_ms(void) {
#ifdef _WIN32
    FILETIME a,b,k,u; GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u);
    return ((double)(((uint64_t)k.dwHighDateTime<<32)+k.dwLowDateTime)+(double)(((uint64_t)u.dwHighDateTime<<32)+u.dwLowDateTime))/1e4;
#else
    return 1000.0*clock()/CLOCKS_PER_SEC;
#endif
}
static void heard_reset(void) { heard_peak=heard_loudest=0; heard_sum=0; heard_count=0; speaker_opens=speaker_calls=0; slowest_call=0; }
static void listeners(void) { /* nobody has set anything up */
    set("GOW3_VOICE_MIC_FILE",""); const int opened=microphone_opens;
    for (int none=0;none<2;++none) {
        set("GOW3_VOICE_MIC",none ? "none" : ""); make_talk(8000,0); heard_reset(); open_ports(); hear(1,1500);
        assert(speaker_opens==1 && heard_loudest>0.05f); quiet_when("only listening"); voice_end(); gone();
    }
    assert(microphone_opens==opened);

    /* How loud: one player as loud as possible, a normal one, a click, everybody at once. The limit counts 40 ms, a
     * quarter of that can be up to twice as loud. */
    static const struct { float height; int kind, players; const char *name; float least, most, peak; } cases[]={
        {32767,0,1,"shouting",0.05f,0.102f,0.51f}, {32767,1,1,"noise",0.05f,0.102f,0.51f}, {32767,3,1,"tone",0.05f,0.102f,0.51f},
        {4000,3,1,"normal voice, not changed",0.075f,0.096f,0.2f}, {32767,2,1,"click",0,0.102f,0.51f}, {32767,4,1,"suddenly loud",0.05f,0.102f,0.51f}, {32767,3,7,"seven tones",0.05f,0.4f,0.8f}, {32767,1,31,"31 times noise",0.05f,0.3f,0.8f}};
    for (size_t i=0;i<sizeof(cases)/sizeof(*cases);++i) {
        make_talk(cases[i].height,cases[i].kind); heard_reset(); open_ports(); hear(cases[i].players,2500); voice_end(); gone();
        printf("%-26s loudest 10 ms %.3f, average %.3f, peak %.3f\n",cases[i].name,heard_loudest,sqrt(heard_sum/(heard_count ? heard_count : 1)),heard_peak);
        assert(heard_loudest>=cases[i].least && heard_loudest<=cases[i].most*1.9f && heard_peak<=cases[i].peak);
        if (cases[i].players==1) assert(sqrt(heard_sum/heard_count)<=cases[i].most);
    }

    { /* quiet, then as loud as possible from the very first sample */
        Port p={0}; for (int i=0;i<VOICE_SAMPLES;++i) p.pcm[i]=100;
        turn_down(&p); assert(p.gain==1 && p.pcm[0]==100);
        for (int i=0;i<VOICE_SAMPLES;++i) p.pcm[i]=i&1 ? -32767 : 32767;
        turn_down(&p); for (int i=0;i<VOICE_SAMPLES;++i) assert(fabsf(p.pcm[i])<=5*LOUDEST+1 && (i<40 || fabsf(p.pcm[i])<=LOUDEST+1));
    }
    /* a shout, a pause, then a normal voice: heard at once, not after seconds */
    make_talk(32767,3); open_ports(); hear(1,1500); hear(0,1500); make_talk(4000,3); heard_reset(); hear(1,600);
    printf("%-26s loudest 10 ms %.3f\n","normal after a shout",heard_loudest); assert(heard_loudest>0.075f); voice_end(); gone();

    /* the game's own calls never wait, whatever the speaker does */
    make_talk(8000,0);
    static const char *const names[]={"works","is missing","is slow","hangs when opened","hangs later"};
    for (int mode=REAL;mode<=HANGS_LATER;++mode) {
        heard_reset(); open_ports(); if (mode!=HANGS_LATER) speaker_mode=mode;
        hear(7,1000); __atomic_store_n(&speaker_mode,mode,__ATOMIC_RELAXED); hear(7,mode==NONE ? 5000 : 2000);
        uint64_t t=now_ns(); voice_set_mute_all(1); voice_set_mute_all(0); voice_stop(); voice_end(); timed(t);
        t=now_ns(); open_ports(); timed(t); hear(7,500);                       /* into the next match, still stuck */
        printf("speaker %-18s slowest call %.2f ms, opened %d times\n",names[mode],slowest_call,speaker_opens);
        assert(slowest_call<20); if (mode==NONE) assert(speaker_opens>=2 && speaker_opens<=5);
        __atomic_store_n(&speaker_mode,REAL,__ATOMIC_RELAXED); heard_reset(); hear(1,mode==NONE ? 3000 : 1500);
        assert(heard_loudest>0.05f);                                               /* back again: heard again */
        voice_end(); gone();
    }

    /* what it costs */
    for (int players=0;players<=7;players+=players<1 ? 1 : 3) {
        open_ports(); hear(players,500); const double cpu=cpu_ms(); const uint64_t t=now_ns(); hear(players,4000);
        const double part=100*(cpu_ms()-cpu)/((double)(now_ns()-t)/1e6); printf("%d talking: %.2f%% of one core\n",players,part); assert(part<15);
        voice_end(); gone();
    }

    /* sound switched off, and no sound system at all */
    set("GOW3_AUDIO","none"); heard_reset(); open_ports(); hear(7,800); assert(!speaker_opens); voice_end(); gone();
    set("GOW3_VOICE_MIC","default"); open_ports(); hear(1,800); voice_end(); gone(); assert(microphone_opens==opened);
    set("GOW3_AUDIO",""); SDL_QuitSubSystem(SDL_INIT_AUDIO); assert(!SDL_WasInit(SDL_INIT_AUDIO));
    open_ports(); hear(7,800); assert(!speaker_opens && microphone_opens==opened); quiet_when("no sound system");
    assert(SDL_InitSubSystem(SDL_INIT_AUDIO)); hear(1,5000); assert(speaker_opens==1 && microphone_opens==opened+1); /* it comes later: both work */
    voice_end(); gone(); set("GOW3_VOICE_MIC","default");
}
int main(void) {
    setvbuf(stdout,NULL,_IONBF,0);
    set("SDL_AUDIO_DRIVER","dummy"); set("SDL_AUDIO_DUMMY_TIMESCALE","1"); assert(SDL_InitSubSystem(SDL_INIT_AUDIO)); /* as the game's sound does */
    FILE *f=fopen("voice-test.raw","wb"); assert(f);
    for (int i=0;i<32000;++i) { int16_t s=(int16_t)(i%4800<3200 ? 8000*sin(i*0.175)*(1+sin(i*0.04))/2 : 0); /* syllables */ fwrite(&s,2,1,f); }
    fclose(f); set("GOW3_VOICE_TRACE","voice-test.log"); set("GOW3_VOICE_MIC_FILE","voice-test.raw"); set("GOW3_VOICE_MIC","default");

    numbers();
    set("GOW3_VOICE","0"); open_ports(); quiet_when("voice is off"); assert(!running && !alive); voice_end();
    set("GOW3_VOICE",""); listeners();

    set("GOW3_VOICE_MIC_FILE","voice-test.raw"); set("GOW3_VOICE","1"); open_ports();
    sent(300); int n=sent(1000); printf("sent in 1 s: %d bytes\n",n); assert(n>=22*VOICE_BYTES && n<=30*VOICE_BYTES);
    voice_set_mute(mic,1); quiet_when("microphone port muted"); voice_set_mute(mic,0); assert(sent(500)>0);
    voice_set_mute(net,1); quiet_when("network port muted"); voice_set_mute(net,0); assert(sent(500)>0);
    voice_set_mute_all(1); quiet_when("all muted"); voice_set_mute_all(0); assert(sent(500)>0);
    voice_disconnect(mic,net); quiet_when("disconnected"); voice_connect(mic,net); assert(sent(500)>0);
    voice_stop(); quiet_when("stopped"); voice_start(NULL); assert(sent(500)>0);
    pause_ms(1500); { PortInfo i; voice_info(net,&i); assert(i.bytes<=OUT_FRAMES*VOICE_BYTES); }
    { /* somebody stops speaking while the game is busy: that speech is not sent later */
        pthread_mutex_lock(&lock); out_count=3; out_time=now_ns()-300000000u; pthread_mutex_unlock(&lock);
        PortInfo i; voice_set_mute(mic,1); pause_ms(50); pthread_mutex_lock(&lock); out_count=3; pthread_mutex_unlock(&lock);
        voice_info(net,&i); assert(i.bytes==0); voice_set_mute(mic,0); assert(sent(500)>0);
    }
    voice_delete(mic); { PortParam p={IN_DEVICE,0,0,1,1,0,0}; voice_create(&mic,&p); } quiet_when("new microphone port not connected yet");
    voice_connect(mic,net); assert(sent(500)>0); voice_delete(mic); quiet_when("microphone port deleted");
    voice_end(); assert(!running && !talking && !out_count); gone();

    { /* refused sizes and addresses */
        open_ports(); uint8_t b[768]={0}; uint32_t size=0xffffffffu; assert(!voice_write(player[0],b,&size)); size=5; assert(!voice_write(player[0],b,&size));
        assert(voice_write(999,b,&size)==ERR_ARGUMENT); assert(voice_read(net,NULL,&size)==ERR_ARGUMENT); assert(voice_info(0,&(PortInfo){0})==ERR_ARGUMENT); voice_end();
    }
    for (int i=0;i<12;++i) { open_ports(); if (i%3) pause_ms(30); voice_stop(); voice_end(); }
    open_ports(); hammering=1; pthread_t t[6]; for (uintptr_t i=0;i<6;++i) pthread_create(&t[i],NULL,hammer,(void *)(i+1));
    pause_ms(6000); hammering=0; for (int i=0;i<6;++i) pthread_join(t[i],NULL);
    voice_end(); gone();
    { /* damaged and lost data straight into the decoder, which keeps its state */
        VoiceDecoder *d=voice_decoder_new(); unsigned x=1; float pcm[VOICE_SAMPLES]; const int frames=60000;
        for (int n=0;n<frames;++n) {
            uint8_t b[VOICE_BYTES]; for (int i=0;i<VOICE_BYTES;++i) { x^=x<<13; x^=x>>17; x^=x<<5; b[i]=n%7==0 ? 0xff : n%11==0 ? 0 : (uint8_t)(x>>9); }
            if (n%5) b[23]=0x3d;
            voice_decode(d,x%9==0 ? NULL : b,pcm); for (int i=0;i<VOICE_SAMPLES;++i) assert(isfinite(pcm[i]) && fabsf(pcm[i])<=32767);
        }
        voice_decoder_free(d);
    }
    set("GOW3_VOICE_MIC_FILE",""); device("default","microphone default");
    { int n=0; SDL_AudioDeviceID *l=SDL_GetAudioRecordingDevices(&n); assert(n>0); char name[200]; snprintf(name,sizeof(name),"%s",SDL_GetAudioDeviceName(l[0])); SDL_free(l); device(name,"microphone chosen"); }
    { const int opened=microphone_opens; device("a microphone that is not here",NULL); device("none",NULL); device("",NULL); assert(microphone_opens==opened); }
    { /* Linux: the speakers' own sound as "microphone" */
        assert(is_monitor("Monitor of Built-in Audio") && is_monitor("Monitor Source of x") && is_monitor("Microphone (Monitor of LabSpeaker)") && !is_monitor("Microphone (Yeti Monitor Edition)") && !is_monitor("Monitor microphone") && !is_monitor("") && !is_monitor(NULL));
        const int opened=microphone_opens; microphone_name="Monitor of Built-in Audio"; device("default",NULL); device("Monitor of Built-in Audio",NULL); microphone_name="Microphone (Monitor of LabSpeaker)"; device("default",NULL); device(microphone_name,NULL); assert(microphone_opens==opened);
        microphone_name=NULL; set("GOW3_VOICE_MIC","default"); open_ports(); pause_ms(400); assert(microphone_opens==opened+1);
        const int closed=traced("microphone closed"); __atomic_store_n(&microphone_name,"Monitor of HDMI",__ATOMIC_RELAXED); pause_ms(400); /* unplugged: the default changes */
        assert(traced("microphone closed")==closed+1); pause_ms(2500); assert(microphone_opens==opened+1);
        __atomic_store_n(&microphone_name,NULL,__ATOMIC_RELAXED); pause_ms(2500); assert(microphone_opens==opened+2);                         /* and back */
        voice_end(); gone();
        /* Proton: the default entry hides what is behind it */
        static const char *const deck[]={"Microphone (PulseAudio Input)","Microphone (Monitor of Speaker)","Microphone (Internal Microphone)",NULL};
        static const char *const none[]={"Microphone (PulseAudio Input)","Microphone (Monitor of Speaker)","Microphone (Monitor of Headphones)",NULL};
        static const char *const alone[]={"Microphone (PulseAudio Input)",NULL};
        microphone_name=deck[0]; const int before=microphone_opens;
        microphones=none; assert(default_is_speakers()); device("default",NULL); device(none[0],NULL); assert(microphone_opens==before);
        microphones=alone; assert(!default_is_speakers()); microphones=deck; assert(!default_is_speakers()); device("default","microphone default");
        microphones=NULL; microphone_name=NULL;
    }
    remove("voice-test.raw"); puts("voice tests passed"); return 0;
}
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
