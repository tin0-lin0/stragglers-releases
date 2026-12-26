/* How speech is packed for the game's voice chat. runtime_voice.c only uses this interface, so that
 * the format of the original consoles can come back for crossplay.
 *
 * Now: Opus, 16 kHz, 40 ms per block, 64 bytes. The game cuts its data at 384 bytes and buffers 768
 * per player, so the block size has to divide both. Byte 0 is a running number, byte 23 a mark. In the
 * consoles' 24-byte blocks the last six bits are always 0, in ours they never are: a later version can
 * tell both formats apart. PC clients only understand each other when they use the same format. */
#ifndef GOW3_VOICE_CODEC_H
#define GOW3_VOICE_CODEC_H
#include <stdint.h>
#define VOICE_RATE 16000
#define VOICE_SAMPLES 640
#define VOICE_BYTES 64
typedef struct VoiceEncoder VoiceEncoder;
typedef struct VoiceDecoder VoiceDecoder;
VoiceEncoder *voice_encoder_new(void);
void voice_encoder_free(VoiceEncoder *e);
/* VOICE_SAMPLES samples in the 16-bit range to one block. */
void voice_encode(VoiceEncoder *e,const float *pcm,uint8_t *block);
VoiceDecoder *voice_decoder_new(void);
void voice_decoder_free(VoiceDecoder *d);
/* block NULL or damaged: fills in for a lost one. */
void voice_decode(VoiceDecoder *d,const uint8_t *block,float *pcm);
int voice_block_valid(const uint8_t *block);
static inline uint8_t voice_block_number(const uint8_t *block) { return block[0]; }
#endif
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
