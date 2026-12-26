/* libSceVoice for the game's own voice chat. TEST VERSION.
 *
 * The game decides who hears whom, sends the data and shows the speaker icons. It opens one
 * microphone port (type 0) feeding one port that hands out compressed speech (type 4), and one
 * port per possible player that takes compressed speech (type 2) feeding the headset (type 5).
 * All sound work happens on one thread here; the game's calls only copy bytes under a lock.
 *
 * voice_codec.h says how speech is packed.
 *
 * Everybody hears the others, as on the console. The microphone is a choice: without
 * GOW3_VOICE_MIC it is never opened and nothing is sent.
 *
 * GOW3_VOICE=0            no voice at all: nothing is recorded, sent or played.
 * GOW3_VOICE_MIC=default|none|<device name>  the microphone. Not set or none: only listen. While a
 *                         named one is missing nothing is sent: nobody said yes to another one.
 * Only in builds with GOW3_VOICE_LAB defined, a player's game neither sends files nor stores voices:
 * GOW3_VOICE_MIC_FILE=<raw s16 16 kHz mono>  test sound instead of a microphone, repeated.
 * GOW3_VOICE_OUT_FILE=<file>  also writes what is played (raw s16 16 kHz mono).
 * GOW3_VOICE_RADIO=1  radio voice.   GOW3_VOICE_TRACE=<file>  log of calls and frames. */
#define _GNU_SOURCE
#include "runtime.h"
#include "voice_codec.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PORTS 64
#define ERR_ARGUMENT ((int32_t)0x8029000b)
#define OUT_FRAMES 6       /* 240 ms. If the game pauses longer, older speech is dropped, not sent late */
#define IN_BYTES 768       /* the most the game ever hands over at once */
#define IN_FRAMES 25       /* 1 s per player */
#define START_FRAMES 3     /* 120 ms in hand before a player is played */
#define LATE_FRAMES 8      /* more than this waiting: skip ahead */
#define BLOCK (VOICE_RATE/100) /* 10 ms */
#define GAP_FRAMES 8       /* a jump in the numbers beyond this is a new start, not a loss */
/* The loudest a player can be (RMS of 40 ms): -20 dB, like the loud moments of the game's own sound (99.5% of
 * its frames are below -21 dB, its quiet surroundings at -36). Louder voices are turned down, others stay. */
#define LOUDEST 3277.0f
enum { IN_DEVICE=0, IN_VOICE=2, OUT_VOICE=4, OUT_DEVICE=5 };
enum { STATE_READY=1, STATE_BUFFERING=2, STATE_RUNNING=3 };
typedef struct { int32_t type; uint16_t threshold, mute; float volume; uint32_t value; uint32_t device, pad; } PortParam;
typedef struct { int32_t type, state; uint32_t *edges; uint32_t bytes, frame; uint16_t edge_count, pad[3]; } PortInfo;
_Static_assert(sizeof(PortParam)==24,"voice port parameter layout");
_Static_assert(sizeof(PortInfo)==32,"voice port info layout");
typedef struct {
    int used; int32_t type; uint8_t mute; float volume;
    uint8_t in[IN_FRAMES][VOICE_BYTES], hole[IN_FRAMES], next; int first, count, playing, missing, reset; uint64_t since;
    /* voice thread only */
    VoiceDecoder *decoder; float pcm[VOICE_SAMPLES], level, gain; int at;
} Port;
static Port ports[PORTS]; /* a port number is its index + 1 */
static uint8_t out[OUT_FRAMES][VOICE_BYTES];
static int out_first, out_count, talking, running, alive, enabled, started, linked, mute_all;
static int mic_stale; /* the game did not want the microphone for a moment: what it recorded then is discarded */
static uint64_t out_time;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static FILE *trace;

static uint64_t wall_ns(void) { struct timespec t; clock_gettime(CLOCK_REALTIME,&t); return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec; }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec; }
static Port *port_of(uint32_t id) { return id-1u<PORTS && ports[id-1].used ? &ports[id-1] : NULL; }
#define TRACE(...) do { if (trace) { fprintf(trace,"%.4f ",(double)wall_ns()/1e9); fprintf(trace,__VA_ARGS__); fputc('\n',trace); fflush(trace); } } while (0) /* with the lock held */

/* ---- radio voice: narrow band, even loudness, distortion, static, click at the end ---- */
typedef struct { float b0,b1,b2,a1,a2,x1,x2,y1,y2; } Biquad;
typedef struct { Biquad band[4], after, hiss[2]; float level; uint32_t seed; } Radio;
static void biquad(Biquad *q,int high,float f) {
    float w=2*(float)M_PI*f/VOICE_RATE, c=cosf(w), al=sinf(w)/1.4142f, a0=1+al;
    memset(q,0,sizeof(*q)); q->b1=(high ? -(1+c) : 1-c)/a0; q->b0=q->b2=(high ? 1+c : 1-c)/2/a0; q->a1=-2*c/a0; q->a2=(1-al)/a0;
}
static float pass(Biquad *q,float x) { float y=q->b0*x+q->b1*q->x1+q->b2*q->x2-q->a1*q->y1-q->a2*q->y2; q->x2=q->x1; q->x1=x; q->y2=q->y1; q->y1=y; return y; }
static void radio_init(Radio *r) {
    memset(r,0,sizeof(*r)); r->seed=1; r->level=1000;
    for (int i=0;i<4;++i) biquad(&r->band[i],i<2,i<2 ? 450.0f : 2700.0f);
    biquad(&r->after,0,2900); biquad(&r->hiss[0],1,600); biquad(&r->hiss[1],0,2800);
}
static float noise(Radio *r) { r->seed=r->seed*1664525u+1013904223u; return (float)(int32_t)r->seed/2147483648.0f; }
static void radio(Radio *r,float *x,int closing) {
    for (int i=0;i<VOICE_SAMPLES;++i) {
        float v=x[i]; for (int k=0;k<4;++k) v=pass(&r->band[k],v);
        float a=fabsf(v); r->level+=(a-r->level)*(a>r->level ? 0.01f : 0.0003f);
        v=pass(&r->after,tanhf(v/fmaxf(r->level*1.6f,500.0f))*9000);
        float h=noise(r); if (noise(r)>0.999f) h*=17;
        h=pass(&r->hiss[1],pass(&r->hiss[0],h))*1000;
        if (closing) { float t=(float)i/VOICE_SAMPLES; v=t<0.5f ? h*9*(1-t) : 0; h=0; }
        x[i]=v+h;
    }
}

/* ---- speech detection: louder than the quiet background, held for 400 ms ---- */
typedef struct { float floor; int hold; } Gate;
static int gate(Gate *g,const float *x) {
    float e=0; for (int i=0;i<VOICE_SAMPLES;++i) e+=x[i]*x[i];
    e=sqrtf(e/VOICE_SAMPLES);
    if (g->floor<=0) g->floor=fmaxf(e,20);
    g->floor=e<g->floor ? 0.7f*g->floor+0.3f*e : g->floor*1.01f;
    g->floor=fminf(fmaxf(g->floor,20),1500);
    if (e>fmaxf(g->floor*3,120)) g->hold=10; else if (g->hold) --g->hold;
    return g->hold>0;
}

/* ---- microphone side ---- */
typedef struct {
    SDL_AudioStream *stream; SDL_AudioDeviceID device; const char *name; uint64_t check, watch; int recording, missing;
    int16_t *file; size_t length, at; uint64_t due;
    float hold[VOICE_SAMPLES]; int held, open, radio_on; Gate gate; Radio radio; VoiceEncoder *encoder;
} Mic;
/* The settings as UTF-8: getenv would lose letters of device names on Windows. */
static const char *setting(const char *name) { const char *v=SDL_GetEnvironmentVariable(SDL_GetEnvironment(),name); return v ? v : ""; }
/* With the lock held: the microphone may be open only while the game wants to hear it. */
static int mic_wanted(void) {
    int in=0, to=0;
    for (int i=0;i<PORTS;++i) if (ports[i].used && !ports[i].mute) { in|=ports[i].type==IN_DEVICE; to|=ports[i].type==OUT_VOICE; }
    return started && linked && !mute_all && in && to;
}
static void mic_close(Mic *m) {
    int was=m->stream!=NULL;
    if (was) SDL_DestroyAudioStream(m->stream);
    m->stream=NULL; m->device=0; m->open=m->held=0; m->check=0;
    pthread_mutex_lock(&lock); talking=0; if (was) TRACE("microphone closed"); pthread_mutex_unlock(&lock);
}
/* Linux offers what the speakers play as a recording device, also to Wine, and without a microphone it is even the
 * default one. It would send the PC's own sound to everybody. PulseAudio, PipeWire and Wine never translate the name.
 * Wine puts it in brackets: "Microphone (Monitor of ...)". A real microphone may have "Monitor" elsewhere in its name. */
static int is_monitor(const char *name) {
    return name && (!strncmp(name,"Monitor of ",11) || !strncmp(name,"Monitor Source of ",18) || strstr(name,"(Monitor of ") || strstr(name,"(Monitor Source of "));
}
/* Wine's own default entry, "Microphone (PulseAudio Input)", hides what is behind it. When every other device is a
 * monitor, this one is too. Without any other entry nothing is known, and nothing is refused. */
static int is_speakers(const char *name) {
    if (is_monitor(name)) return 1;
    if (!name || !strstr(name,"PulseAudio Input")) return 0;
    int count=0, monitors=0, others=0; SDL_AudioDeviceID *list=SDL_GetAudioRecordingDevices(&count);
    for (int i=0;list && i<count;++i) {
        const char *n=SDL_GetAudioDeviceName(list[i]);
        if (n && !strstr(n,"PulseAudio Input")) { ++others; monitors+=is_monitor(n); }
    }
    SDL_free(list);
    return others && others==monitors;
}
static int default_is_speakers(void) { return is_speakers(SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_RECORDING)); }
/* Opens the chosen microphone, and again after it was unplugged or came back. */
static void mic_device(Mic *m) {
    uint64_t now=now_ns();
    if (!m->recording || now<m->check || !SDL_WasInit(SDL_INIT_AUDIO)) return;
    m->check=now+2000000000u;
    int count=0, there=0; SDL_AudioDeviceID want=0, *list=SDL_GetAudioRecordingDevices(&count);
    for (int i=0;list && i<count;++i) {
        const char *n=SDL_GetAudioDeviceName(list[i]);
        if (!want && n && !strcmp(n,m->name) && !is_speakers(n)) want=list[i];
        if (list[i]==m->device) there=1;
    }
    SDL_free(list);
    if (!want && !strcmp(m->name,"default") && !default_is_speakers()) want=SDL_AUDIO_DEVICE_DEFAULT_RECORDING;   /* follows the system's choice by itself */
    if (m->device==SDL_AUDIO_DEVICE_DEFAULT_RECORDING) there=count>0;
    if (m->stream && there && want==m->device) return;
    mic_close(m); m->check=now+2000000000u;
    if (!want && !m->missing) puts("Runtime: the microphone is not connected, nothing is sent");
    m->missing=!want;
    if (!count || !want) return;
    SDL_AudioSpec spec={SDL_AUDIO_F32,1,VOICE_RATE};
    m->stream=SDL_OpenAudioDeviceStream(want,&spec,NULL,NULL);
    if (m->stream && !SDL_ResumeAudioStreamDevice(m->stream)) { SDL_DestroyAudioStream(m->stream); m->stream=NULL; }
    if (m->stream) m->device=want;
    pthread_mutex_lock(&lock); TRACE("microphone %s",!m->stream ? "not available" : want==SDL_AUDIO_DEVICE_DEFAULT_RECORDING ? "default" : "chosen"); pthread_mutex_unlock(&lock);
}
static void mic_open(Mic *m) {
    const char *name=setting("GOW3_VOICE_MIC"), *file=NULL, *radio_env=getenv("GOW3_VOICE_RADIO");
#ifdef GOW3_VOICE_LAB
    file=getenv("GOW3_VOICE_MIC_FILE");
#endif
    memset(m,0,sizeof(*m)); m->radio_on=radio_env && radio_env[0]=='1'; radio_init(&m->radio);
    if (file && *file) {
        FILE *f=fopen(file,"rb");
        if (f) {
            fseek(f,0,SEEK_END); long size=ftell(f); rewind(f);
            if (size>=2*VOICE_SAMPLES && size<100000000 && (m->file=malloc((size_t)size))) m->length=fread(m->file,2,(size_t)size/2,f);
            fclose(f);
        }
        m->due=now_ns();
    } else if (*name && strcmp(name,"none")) { m->name=name; m->recording=1; }
    if (m->recording || m->file) m->encoder=voice_encoder_new();
}
static int mic_frame(Mic *m,float *x) {
    if (m->file) {
        if (now_ns()<m->due) return 0;
        m->due+=40000000u;
        for (int i=0;i<VOICE_SAMPLES;++i) { x[i]=m->file[m->at]; m->at=(m->at+1)%m->length; }
        return 1;
    }
    if (!m->stream || SDL_GetAudioStreamAvailable(m->stream)<(int)(VOICE_SAMPLES*sizeof(float))) return 0;
    if (SDL_GetAudioStreamData(m->stream,x,VOICE_SAMPLES*sizeof(float))!=(int)(VOICE_SAMPLES*sizeof(float))) return 0;
    for (int i=0;i<VOICE_SAMPLES;++i) x[i]=isfinite(x[i]) ? fminf(fmaxf(x[i],-1),1)*32767 : 0;
    return 1;
}
static void send_frame(Mic *m,float *x,int closing) {
    uint8_t b[VOICE_BYTES];
    if (m->radio_on) radio(&m->radio,x,closing);
    voice_encode(m->encoder,x,b);
    pthread_mutex_lock(&lock);
    if (mic_stale || !mic_wanted()) { pthread_mutex_unlock(&lock); return; } /* muted while this was being encoded */
    if (out_count==OUT_FRAMES) { out_first=(out_first+1)%OUT_FRAMES; --out_count; } /* the game is not taking it: newest wins */
    memcpy(out[(out_first+out_count++)%OUT_FRAMES],b,sizeof(b)); out_time=now_ns();
    TRACE("mic frame at=%zu waiting=%d",m->at,out_count);
    pthread_mutex_unlock(&lock);
}
static void mic_step(Mic *m) {
    float x[VOICE_SAMPLES];
    if (!m->encoder) return;
    pthread_mutex_lock(&lock); int stale=mic_stale, wanted=mic_wanted(); mic_stale=0; if (!wanted || stale) out_count=0; pthread_mutex_unlock(&lock);
    if (stale) mic_close(m);
    if (!wanted) { if (m->stream || m->open || m->held) mic_close(m); m->due=now_ns(); return; }
    if (m->device==SDL_AUDIO_DEVICE_DEFAULT_RECORDING && now_ns()>=m->watch) { /* has the system just switched to the speakers? */
        m->watch=now_ns()+200000000u; if (default_is_speakers()) mic_close(m);
    }
    mic_device(m);
    for (int n=0;n<4 && mic_frame(m,x);++n) {
        int open=gate(&m->gate,x);
        if (open && !m->open && m->held) send_frame(m,m->hold,0);     /* the frame before: soft beginnings */
        if (open) { memcpy(m->hold,x,sizeof(x)); send_frame(m,x,0); }
        else if (m->open && m->radio_on) { float quiet[VOICE_SAMPLES]={0}; send_frame(m,quiet,1); }
        if (!open) memcpy(m->hold,x,sizeof(x));
        m->held=!open; m->open=open;
        pthread_mutex_lock(&lock); talking=open; pthread_mutex_unlock(&lock);
    }
}

/* ---- headset side ---- */
/* Nobody chose to hear this player, so no microphone may be able to startle: a loud voice is turned down before it
 * is played, and comes back slowly. A single click counts like a voice of a fifth of its height. */
static void turn_down(Port *p) {
    float e=0, top=0; for (int i=0;i<VOICE_SAMPLES;++i) { e+=p->pcm[i]*p->pcm[i]; top=fmaxf(top,fabsf(p->pcm[i])); }
    const int first=p->level<=0;
    p->level=fmaxf(fmaxf(sqrtf(e/VOICE_SAMPLES),top/5),fmaxf(p->level*0.97f,1));   /* back by 6.6 dB per second */
    const float to=p->level>LOUDEST ? LOUDEST/p->level : 1, from=first ? to : p->gain;
    const float ramp=to<from ? 40 : VOICE_SAMPLES;             /* down within 2.5 ms, up within the block */
    for (int i=0;i<VOICE_SAMPLES;++i) {
        const float gain=from+(to-from)*fminf((float)i/ramp,1), most=5*LOUDEST/fmaxf(fabsf(p->pcm[i]),1);
        p->pcm[i]*=fminf(gain,most);                            /* also on the way down */
    }
    p->gain=to;
}
/* Many voices at once: up to half of full scale as they are, above that bent softly, never beyond 0.8. */
static float bend(float v) {
    float a=fabsf(v);
    return a<=0.5f ? v : copysignf(0.5f+0.3f*tanhf((a-0.5f)/0.3f),v);
}
/* The next 10 ms of one player, added to the mix. Returns whether there was any. */
static int play_port(Port *p,uint32_t id,float *mix,float volume) {
    pthread_mutex_lock(&lock); int reset=p->reset; p->reset=0; pthread_mutex_unlock(&lock);
    if (reset) { voice_decoder_free(p->decoder); p->decoder=NULL; p->at=VOICE_SAMPLES; p->level=0; p->gain=1; } /* a new player on this port */
    if (p->at>=VOICE_SAMPLES || !p->decoder) {
        uint8_t b[VOICE_BYTES]; int have=0, go=0;
        pthread_mutex_lock(&lock);
        if (!p->playing && p->count && (p->count>=START_FRAMES || now_ns()-p->since>START_FRAMES*40000000ull)) { p->playing=1; p->missing=0; p->level=0; /* judged anew after a pause */ TRACE("play %u start waiting=%d",id,p->count); }
        if (p->playing) {
            int skipped=0; while (p->count>LATE_FRAMES) { p->first=(p->first+1)%IN_FRAMES; --p->count; ++skipped; }
            if (skipped) TRACE("play %u skipped %d",id,skipped);
            if (p->count) { memcpy(b,p->in[p->first],sizeof(b)); have=!p->hole[p->first]; p->first=(p->first+1)%IN_FRAMES; --p->count; p->missing=0; go=1; }
            else if (++p->missing<=4) { go=1; TRACE("play %u conceal %d",id,p->missing); }
            else { p->playing=0; TRACE("play %u stop",id); }
        }
        pthread_mutex_unlock(&lock);
        if (!go) return 0;
        if (!p->decoder && !(p->decoder=voice_decoder_new())) return 0;
        voice_decode(p->decoder,have ? b : NULL,p->pcm); turn_down(p); p->at=0;
    }
    for (int i=0;i<BLOCK;++i) mix[i]+=p->pcm[p->at+i]*volume;
    p->at+=BLOCK;
    return 1;
}
/* From init to end. The game never waits for this thread, however long a sound driver takes. */
static void voice_session(void) {
    static Mic mic; memset(&mic,0,sizeof(mic)); SDL_AudioStream *speaker=NULL; uint64_t speaker_check=0; const char *none=getenv("GOW3_AUDIO"), *file=NULL;
#ifdef GOW3_VOICE_LAB
    file=getenv("GOW3_VOICE_OUT_FILE");
#endif
    /* The game's own sound (runtime_audio.c) has started SDL's audio long before, or there is none. Not started or
     * ended here: SDL allows that on the main thread only. */
    const int wanted=!none || strcmp(none,"none"); int sound=wanted && SDL_WasInit(SDL_INIT_AUDIO); uint64_t sound_check=0;
    FILE *record=file && *file ? fopen(file,"wb") : NULL;
    if (wanted) mic_open(&mic);
    pthread_mutex_lock(&lock); TRACE("thread mic=%s radio=%d",mic.file ? "file" : mic.recording ? "device" : "none",mic.radio_on); pthread_mutex_unlock(&lock);
    uint64_t due=now_ns(); size_t blocks=0; int idle=1; unsigned dry=0;
    for (;;) {
        pthread_mutex_lock(&lock); int go=running; pthread_mutex_unlock(&lock);
        if (!go) break;
        mic_step(&mic);
        pthread_mutex_lock(&lock); go=running; pthread_mutex_unlock(&lock);
        if (!go) break;            /* opening a microphone can take a while */
        uint64_t now=now_ns(); if (now>due+200000000u) due=now; /* the PC stalled: do not catch up */
        if (!sound && wanted && now>=sound_check) { sound_check=now+2000000000u; sound=SDL_WasInit(SDL_INIT_AUDIO)!=0; }
        for (;due<=now;due+=10000000u) {
            float mix[BLOCK]={0}; int active=0;
            for (uint32_t i=0;i<PORTS;++i) {
                pthread_mutex_lock(&lock);
                Port *p=&ports[i]; int use=p->used && p->type==IN_VOICE && (p->playing || p->count || p->reset || p->at<VOICE_SAMPLES); float volume=p->mute || mute_all ? 0 : p->volume;
                for (int k=0;k<PORTS;++k) if (ports[k].used && ports[k].type==OUT_DEVICE) volume*=ports[k].mute ? 0 : ports[k].volume;
                volume=fminf(volume,1);                          /* never above LOUDEST */
                pthread_mutex_unlock(&lock);
                if (use && play_port(p,i+1,mix,volume)) active=1;
            }
            if (record) {
                int16_t s[BLOCK]; for (int i=0;i<BLOCK;++i) s[i]=(int16_t)fminf(fmaxf(mix[i],-32768),32767);
                fwrite(s,2,BLOCK,record); if (++blocks%100==1) { fflush(record); pthread_mutex_lock(&lock); TRACE("out sample %zu",(blocks-1)*BLOCK); pthread_mutex_unlock(&lock); }
            }
            if (sound && active && !speaker && now>=speaker_check) { /* opened with the first voice, so that silent players cost nothing */
                speaker_check=now+2000000000u;
                SDL_AudioSpec spec={SDL_AUDIO_F32,1,VOICE_RATE};
                speaker=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,NULL,NULL);
                if (speaker) SDL_ResumeAudioStreamDevice(speaker);
            }
            if (speaker && active) {
                float s[BLOCK]; for (int i=0;i<BLOCK;++i) s[i]=bend(mix[i]/32768);
                int queued=SDL_GetAudioStreamQueued(speaker); static const float silence[3*BLOCK];
                if (!idle && !queued) ++dry;
                if (idle || !queued) SDL_PutAudioStreamData(speaker,silence,sizeof(silence));
                if (queued<(int)(12*sizeof(s))) SDL_PutAudioStreamData(speaker,s,sizeof(s)); /* the device clock is slower: drop 10 ms */
            }
            idle=!active;
        }
        SDL_DelayNS(mic.encoder ? 3000000 : 5000000);
    }
    if (dry) printf("Runtime: voice ran out of sound %u times\n",dry);
    mic_close(&mic);
    if (speaker) SDL_DestroyAudioStream(speaker);
    if (record) fclose(record);
    free(mic.file); voice_encoder_free(mic.encoder);
    for (int i=0;i<PORTS;++i) { voice_decoder_free(ports[i].decoder); ports[i].decoder=NULL; ports[i].at=VOICE_SAMPLES; } /* only this thread uses them */
}
static void *voice_thread(void *unused) {
    (void)unused;
    for (;;) {
        voice_session();
        pthread_mutex_lock(&lock);
        TRACE("thread closed");
        int again=running; if (!again) alive=0;    /* the game may have come back meanwhile */
        pthread_mutex_unlock(&lock);
        if (!again) return NULL;
    }
}

/* ---- the game's calls ---- */
static ABI int32_t voice_init(const uint32_t *param,uint32_t version) {
    const char *file=getenv("GOW3_VOICE_TRACE");
    pthread_mutex_lock(&lock);
    if (!trace && file) trace=fopen(file,"w");
    TRACE("init app=%#x version=%#x",param ? param[0] : 0,version);
    const char *off=getenv("GOW3_VOICE"), *mic=setting("GOW3_VOICE_MIC");
    enabled=!(off && !strcmp(off,"0"));
    printf("Runtime: voice chat %s\n",!enabled ? "off" : *mic && strcmp(mic,"none") ? "on, with microphone" : "on, without microphone");
    if (enabled) {
        running=1; pthread_t thread;
        if (!alive) { if (pthread_create(&thread,NULL,voice_thread,NULL)) running=0; else { alive=1; pthread_detach(thread); } }
    }
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t voice_end(void) {
    pthread_mutex_lock(&lock);
    TRACE("end");
    for (int i=0;i<PORTS;++i) ports[i].used=ports[i].count=ports[i].playing=0;
    running=out_count=talking=started=linked=mute_all=0; mic_stale=1;
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t voice_start(const void *param) { (void)param; pthread_mutex_lock(&lock); started=1; pthread_mutex_unlock(&lock); return 0; }
static ABI int32_t voice_stop(void) { pthread_mutex_lock(&lock); started=0; mic_stale=1; pthread_mutex_unlock(&lock); return 0; }
static ABI int32_t voice_create(uint32_t *id,const PortParam *param) {
    if (!id || !param) return ERR_ARGUMENT;
    int32_t result=ERR_ARGUMENT;
    pthread_mutex_lock(&lock);
    for (uint32_t i=0;i<PORTS;++i) if (!ports[i].used) {
        Port *p=&ports[i]; /* the decoder belongs to the voice thread, which starts it anew */
        p->type=param->type; p->mute=param->mute!=0; p->volume=param->volume>=0 ? fminf(param->volume,4) : 0; p->first=p->count=p->playing=0; p->reset=1; p->used=1;
        *id=i+1; result=0; break;
    }
    TRACE("create %u type=%d threshold=%u mute=%u volume=%g value=%#x",result ? 0 : *id,param->type,param->threshold,param->mute,param->volume,param->value);
    pthread_mutex_unlock(&lock);
    return result;
}
static ABI int32_t voice_delete(uint32_t id) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id); TRACE("delete %u",id); 
    if (p && (p->type==IN_DEVICE || p->type==OUT_VOICE)) { linked=0; mic_stale=1; }
    if (p) p->used=p->count=p->playing=0;
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
/* The game connects the microphone to the network port once, and every player to the headset. */
static int32_t voice_link(uint32_t in,uint32_t to,int on) {
    pthread_mutex_lock(&lock);
    Port *a=port_of(in), *b=port_of(to);
    if (a && b && a->type==IN_DEVICE && b->type==OUT_VOICE) { linked=on; if (!on) mic_stale=1; }
    pthread_mutex_unlock(&lock);
    return a && b ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_connect(uint32_t in,uint32_t to) { return voice_link(in,to,1); }
static ABI int32_t voice_disconnect(uint32_t in,uint32_t to) { return voice_link(in,to,0); }
/* With the lock held: speech the game did not fetch in time is never sent later. */
static void drop_old(void) { if (out_count && now_ns()-out_time>240000000u) out_count=0; }
static ABI int32_t voice_info(uint32_t id,PortInfo *info) {
    if (!info) return ERR_ARGUMENT;
    memset(info,0,sizeof(*info));
    pthread_mutex_lock(&lock);
    drop_old();
    Port *p=port_of(id);
    if (p) {
        info->type=p->type; info->state=STATE_READY;
        if (p->type==OUT_VOICE) { info->state=talking || out_count ? STATE_RUNNING : STATE_READY; info->bytes=(uint32_t)out_count*VOICE_BYTES; info->frame=VOICE_BYTES; }
        if (p->type==IN_VOICE) { info->state=p->playing ? STATE_RUNNING : p->count ? STATE_BUFFERING : STATE_READY; info->bytes=(uint32_t)(IN_FRAMES-p->count)*VOICE_BYTES; info->frame=VOICE_BYTES; }
    }
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_read(uint32_t id,uint8_t *data,uint32_t *size) {
    if (!data || !size) return ERR_ARGUMENT;
    pthread_mutex_lock(&lock);
    drop_old();
    uint32_t done=0; Port *p=port_of(id);
    for (;p && p->type==OUT_VOICE && out_count && done+VOICE_BYTES<=*size;done+=VOICE_BYTES) { memcpy(data+done,out[out_first],VOICE_BYTES); out_first=(out_first+1)%OUT_FRAMES; --out_count; }
    *size=done;
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
/* With the lock held: one block from another player, in its place. Missing ones leave a hole that is
 * filled in, a late one still closes its hole if that was not played yet. */
static void take_block(Port *p,const uint8_t *block) {
    uint8_t number=voice_block_number(block);
    if (!p->count && !p->playing) { p->since=now_ns(); p->next=number; }   /* first of a sentence */
    int ahead=(int8_t)(uint8_t)(number-p->next);
    if (ahead<0 && ahead>=-GAP_FRAMES) {
        int at=p->count+ahead, slot=(p->first+at+IN_FRAMES)%IN_FRAMES;
        if (at>=0 && p->hole[slot]) { memcpy(p->in[slot],block,VOICE_BYTES); p->hole[slot]=0; }
        else if (at==-1 && !p->playing && p->count<IN_FRAMES) { p->first=slot; ++p->count; p->hole[slot]=0; memcpy(p->in[slot],block,VOICE_BYTES); } /* swapped at the start */
        return;
    }
    if (ahead<0 || ahead>GAP_FRAMES) ahead=0;
    if (p->playing && !p->count) ahead-=ahead<p->missing ? ahead : p->missing; /* already filled in while waiting */
    for (int i=ahead;i>=0;--i) {
        if (p->count==IN_FRAMES) { p->first=(p->first+1)%IN_FRAMES; --p->count; }
        int slot=(p->first+p->count++)%IN_FRAMES;
        p->hole[slot]=i>0;
        if (!i) memcpy(p->in[slot],block,VOICE_BYTES);
    }
    p->next=(uint8_t)(number+1);
}
static ABI int32_t voice_write(uint32_t id,const uint8_t *data,uint32_t *size) {
    if (!data || !size) return ERR_ARGUMENT;
    const uint32_t bytes=*size<IN_BYTES ? *size : IN_BYTES;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    if (p && p->type==IN_VOICE && enabled) {
        for (uint32_t at=0;at+VOICE_BYTES<=bytes && voice_block_valid(data+at);at+=VOICE_BYTES) take_block(p,data+at); /* another format: ignored */
        TRACE("write %u size=%u waiting=%d",id,*size,p->count);
    }
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_set_mute(uint32_t id,uint32_t mute) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id); if (p) { if (p->mute!=(mute&1)) TRACE("mute %u = %u",id,mute&1); p->mute=(uint8_t)(mute&1); if (p->mute && (p->type==IN_DEVICE || p->type==OUT_VOICE)) mic_stale=1; }
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_set_mute_all(uint32_t mute) { pthread_mutex_lock(&lock); mute_all=mute&1; if (mute_all) mic_stale=1; pthread_mutex_unlock(&lock); return 0; }
/* The game passes the address of a single byte. */
static ABI int32_t voice_get_mute(uint32_t id,uint8_t *mute) {
    if (!mute) return ERR_ARGUMENT;
    pthread_mutex_lock(&lock); Port *p=port_of(id); *mute=p ? p->mute : 0; pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_set_volume(uint32_t id,float volume) {
    if (!(volume>=0)) volume=0;
    if (volume>4) volume=4;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id); if (p) { if (p->volume!=volume) TRACE("volume %u = %g",id,volume); p->volume=volume; }
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static ABI int32_t voice_get_volume(uint32_t id,float *volume) {
    if (!volume) return ERR_ARGUMENT;
    pthread_mutex_lock(&lock); Port *p=port_of(id); *volume=p ? p->volume : 0; pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_ARGUMENT;
}
static const RuntimeExport exports[]={
    {"sceVoiceInit",voice_init}, {"sceVoiceEnd",voice_end}, {"sceVoiceStart",voice_start}, {"sceVoiceStop",voice_stop},
    {"sceVoiceCreatePort",voice_create}, {"sceVoiceDeletePort",voice_delete},
    {"sceVoiceConnectIPortToOPort",voice_connect}, {"sceVoiceDisconnectIPortFromOPort",voice_disconnect},
    {"sceVoiceGetPortInfo",voice_info}, {"sceVoiceReadFromOPort",voice_read}, {"sceVoiceWriteToIPort",voice_write},
    {"sceVoiceSetMuteFlag",voice_set_mute}, {"sceVoiceSetMuteFlagAll",voice_set_mute_all}, {"sceVoiceGetMuteFlag",voice_get_mute},
    {"sceVoiceSetVolume",voice_set_volume}, {"sceVoiceGetVolume",voice_get_volume},
};
uintptr_t runtime_voice_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
