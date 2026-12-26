#include "voice_codec.h"
#include <math.h>
#include <opus.h>
#include <stdlib.h>
#include <string.h>

#define PAYLOAD (VOICE_BYTES-2)
#define MARK_AT 23
#define MARK 0x3d
struct VoiceEncoder { OpusEncoder *opus; uint8_t number; };
struct VoiceDecoder { OpusDecoder *opus; };

/* number, 22 bytes, mark, 40 bytes */
static void wrap(uint8_t *block,uint8_t number,const uint8_t *data) { block[0]=number; memcpy(block+1,data,MARK_AT-1); block[MARK_AT]=MARK; memcpy(block+MARK_AT+1,data+MARK_AT-1,PAYLOAD-(MARK_AT-1)); }
static void unwrap(const uint8_t *block,uint8_t *data) { memcpy(data,block+1,MARK_AT-1); memcpy(data+MARK_AT-1,block+MARK_AT+1,PAYLOAD-(MARK_AT-1)); }
int voice_block_valid(const uint8_t *block) { return block[MARK_AT]==MARK; }

VoiceEncoder *voice_encoder_new(void) {
    VoiceEncoder *e=calloc(1,sizeof(*e)); int error=OPUS_OK;
    if (!e) return NULL;
    e->opus=opus_encoder_create(VOICE_RATE,1,OPUS_APPLICATION_VOIP,&error);
    if (!e->opus || error!=OPUS_OK) { voice_encoder_free(e); return NULL; }
    /* Always the same size. A spare copy of the block before (in-band FEC) did not help at this size. */
    opus_encoder_ctl(e->opus,OPUS_SET_VBR(0));
    opus_encoder_ctl(e->opus,OPUS_SET_BITRATE(PAYLOAD*8*VOICE_RATE/VOICE_SAMPLES));
    opus_encoder_ctl(e->opus,OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(e->opus,OPUS_SET_COMPLEXITY(8));
    return e;
}
void voice_encoder_free(VoiceEncoder *e) { if (e) { if (e->opus) opus_encoder_destroy(e->opus); free(e); } }
void voice_encode(VoiceEncoder *e,const float *pcm,uint8_t *block) {
    float x[VOICE_SAMPLES]; uint8_t data[PAYLOAD]={0};
    for (int i=0;i<VOICE_SAMPLES;++i) x[i]=pcm[i]/32768;
    opus_int32 n=opus_encode_float(e->opus,x,VOICE_SAMPLES,data,PAYLOAD);
    if (n>0 && n<PAYLOAD && opus_packet_pad(data,n,PAYLOAD)!=OPUS_OK) n=0;
    if (n<=0) memset(data,0xff,sizeof(data));      /* not a valid packet: the receiver fills in */
    wrap(block,e->number++,data);
}
VoiceDecoder *voice_decoder_new(void) {
    VoiceDecoder *d=calloc(1,sizeof(*d)); int error=OPUS_OK;
    if (!d) return NULL;
    d->opus=opus_decoder_create(VOICE_RATE,1,&error);
    if (!d->opus || error!=OPUS_OK) { voice_decoder_free(d); return NULL; }
    return d;
}
void voice_decoder_free(VoiceDecoder *d) { if (d) { if (d->opus) opus_decoder_destroy(d->opus); free(d); } }
void voice_decode(VoiceDecoder *d,const uint8_t *block,float *pcm) {
    uint8_t data[PAYLOAD]; int n=-1;
    if (block && voice_block_valid(block)) { unwrap(block,data); n=opus_decode_float(d->opus,data,PAYLOAD,pcm,VOICE_SAMPLES,0); }
    if (n<0) n=opus_decode_float(d->opus,NULL,0,pcm,VOICE_SAMPLES,0);
    if (n<0) n=0;
    for (int i=0;i<VOICE_SAMPLES;++i) pcm[i]=i<n && isfinite(pcm[i]) ? fminf(fmaxf(pcm[i],-1),1)*32767 : 0;
}
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
