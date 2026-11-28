#include "NativeMusic.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

/* Audio mixer and its music streams in Steam build 11004484. */
enum {
    AUDIO_MIXER_POINTER = 0x0dc13e8,
    GET_MUSIC_STREAM = 0x005b26e0,
    SET_STREAM_GAIN = 0x005b1e30,
    STREAM_GAINS = 0x7c,
    MUSIC_STREAMS = 4,
    CHANNELS = 4
};

typedef void *(*GetStream)(void *mixer, size_t slot);
typedef void (*SetStreamGain)(void *stream, unsigned channels, float gain);

typedef struct {
    void *stream;
    float gains[CHANNELS];
} StreamSnapshot;

static void *previous_mixer;
static StreamSnapshot snapshots[MUSIC_STREAMS];

void native_music_set_muted(uint8_t *game, bool muted) {
    void *mixer=*(void **)(game+AUDIO_MIXER_POINTER);
    if (mixer!=previous_mixer) {
        memset(snapshots,0,sizeof(snapshots));
        previous_mixer=mixer;
    }
    if (!mixer) return;

    GetStream get_stream=(GetStream)(game+GET_MUSIC_STREAM);
    SetStreamGain set_gain=(SetStreamGain)(game+SET_STREAM_GAIN);
    for (size_t slot=0;slot<MUSIC_STREAMS;slot++) {
        void *stream=get_stream(mixer,slot);
        StreamSnapshot *saved=&snapshots[slot];
        if (!stream) {
            saved->stream=NULL;
            continue;
        }
        const float *gains=(const float *)((const uint8_t *)stream+STREAM_GAINS);
        if (muted) {
            if (saved->stream!=stream) {
                saved->stream=stream;
                memcpy(saved->gains,gains,sizeof(saved->gains));
            }
            // If the game starts a new song in this slot, preserve its new gain as well.
            unsigned mask=0;
            for (unsigned ch=0;ch<CHANNELS;ch++) {
                if (gains[ch]==0.f) continue;
                if (isfinite(gains[ch])) saved->gains[ch]=gains[ch];
                mask|=1u<<ch;
            }
            if (mask) set_gain(stream,mask,0.f);
        } else if (saved->stream==stream) {
            for (unsigned ch=0;ch<CHANNELS;ch++) {
                float gain=saved->gains[ch];
                if (gains[ch]==0.f && gain!=0.f && isfinite(gain)) set_gain(stream,1u<<ch,gain);
            }
            saved->stream=NULL;
        } else {
            saved->stream=NULL;
        }
    }
}
