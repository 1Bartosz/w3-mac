// Sound output (sound.c): one AudioUnit per client; CoreAudio adds them up and follows the default device
#pragma once
#include "w3win.h"

typedef struct { u32 rate, channels, block; int floating; } SoundFormat;  // block: bytes per frame
int w3win_sound_format(const void *waveformatex, SoundFormat *f);         // 0: a format that cannot be played

// Adds frames to stereo; volume: one factor per channel, or 0
void w3win_sound_mix(float *stereo, const void *from, u32 frames, const SoundFormat *f, const float *volume);

// pull writes the next frames (stereo is zeroed before) on the real-time thread of CoreAudio; without stereo it
// drops them. An output that has started takes its frames in time, also when no device asks for them: while macOS
// moves to another one (0.03-0.3 s) or when there is none. The frames of such a gap are dropped, or the sound of a
// film would stay behind the picture to the end.
typedef void SoundPull(void *user, float *stereo, u32 frames);
typedef struct SoundOut SoundOut;
SoundOut *w3win_sound_open(u32 rate, SoundPull *pull, void *user);        // 0: no memory
void w3win_sound_start(SoundOut *o);
void w3win_sound_stop(SoundOut *o);                                       // after it pull runs only in a catch_up that has begun
void w3win_sound_close(SoundOut *o);
void w3win_sound_catch_up(SoundOut *o);                                   // drops what no device took; may call pull on this thread
extern int w3win_sound_off;                                               // for tests: no device
extern u64 w3win_sound_clock;                                             // for tests: the time (ns) when it is not 0
void w3win_sound_take(SoundOut *o, float *stereo, u32 frames, u64 at);    // for tests: what the device calls; at: when they sound (ns)
