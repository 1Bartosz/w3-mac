#include "sound.h"
#include <AudioToolbox/AudioToolbox.h>
#include <mach/mach_time.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int w3win_sound_off;
u64 w3win_sound_clock;
struct SoundOut {
    AudioUnit unit;       // 0: no device
    SoundPull *pull;
    void *user;
    u32 rate;
    int on, busy;         // busy: a thread is in take or drops frames; only that one writes the rest and calls pull
    _Atomic int fresh;    // started, and no request yet
    _Atomic int late;     // no device asks for frames
    _Atomic u64 due;      // ns: when the next frame should sound
};

int w3win_sound_format(const void *wfx, SoundFormat *f) {
    u64 p = (u64)wfx;
    if (!p) return 0;
    u16 tag = P16(p), bits = P16(p + 14);
    if (tag == 0xFFFE) tag = P16(p + 16) >= 22 ? P16(p + 24) : 0;  // WAVE_FORMAT_EXTENSIBLE: the sub-format
    f->channels = P16(p + 2);
    f->rate = P32(p + 4);
    f->block = P16(p + 12);
    f->floating = tag == 3;
    return ((tag == 3 && bits == 32) || (tag == 1 && bits == 16)) && f->channels >= 1 && f->channels <= 8
        && f->rate >= 8000 && f->rate <= 384000 && f->block == f->channels * bits / 8;
}

// Left and right share of each channel, in the order of Windows: front, centre, LFE (left out), back, side
void w3win_sound_mix(float *out, const void *from, u32 frames, const SoundFormat *f, const float *volume) {
    static const float half = 0.70710678f;
    float l[8] = {0}, r[8] = {0};
    u32 n = f->channels, surround = n >= 6 ? 4 : n >= 4 ? 2 : 8;
    for (u32 i = 0; i < n; i++) {
        float v = volume ? volume[i] : 1;
        if (n == 1) l[i] = r[i] = v;
        else if (i < 2) (i ? r : l)[i] = v;
        else if (i >= surround) ((i - surround) % 2 ? r : l)[i] = v * half;
        else if (i == 2) l[i] = r[i] = v * half;                    // 3 is the LFE
    }
    const float *fp = from;
    const s16 *ip = from;
    for (u32 k = 0; k < frames; k++)
        for (u32 i = 0; i < n; i++) {
            float s = f->floating ? *fp++ : (float)*ip++ / 32768;
            out[2 * k] += s * l[i];
            out[2 * k + 1] += s * r[i];
        }
}

static u64 now(void) { return w3win_sound_clock ? w3win_sound_clock : clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int enter(SoundOut *o) { return !__atomic_exchange_n(&o->busy, 1, __ATOMIC_ACQUIRE); }
static void leave(SoundOut *o) { __atomic_store_n(&o->busy, 0, __ATOMIC_RELEASE); }

static void drop(SoundOut *o, u64 t) {  // the frames up to t
    if (t <= o->due) return;
    u64 frames = (u64)((unsigned __int128)(t - o->due) * o->rate / 1000000000);
    if (frames > 1u << 30) frames = 1u << 30;
    if (frames) o->pull(o->user, 0, (u32)frames);
    o->due = frames == 1u << 30 ? t : o->due + frames * 1000000000 / o->rate;
}
// A request comes before its frames are due; one that is 20 ms past that does not come. A start takes longer
static int behind(SoundOut *o, u64 t) { return o->late || t > o->due + (o->fresh ? 500000000 : 20000000); }
void w3win_sound_catch_up(SoundOut *o) {
    // First without busy: a thread that lost the CPU with it would cost the device a block of silence
    if (!__atomic_load_n(&o->on, __ATOMIC_ACQUIRE) || !behind(o, now()) || !enter(o)) return;
    u64 t = now();
    if (behind(o, t)) {
        o->late = 1;
        o->fresh = 0;
        drop(o, t);
    }
    leave(o);
}
// The times of CoreAudio are exact to some 0.02 ms, and each request is measured against the one before: the clock of
// the device can drift from ours without being taken for a gap, and gaps too short to notice do not add up
void w3win_sound_take(SoundOut *o, float *stereo, u32 frames, u64 at) {
    if (!enter(o)) return;  // catch_up is dropping frames: silence, and no wait on this thread
    if (!o->fresh && (o->late || at > o->due + 2000000)) drop(o, at);
    o->fresh = o->late = 0;
    o->pull(o->user, stereo, frames);
    o->due = at + (u64)frames * 1000000000 / o->rate;
    leave(o);
}

static mach_timebase_info_data_t base;  // of mach_absolute_time, the clock of now() in other units
static OSStatus render(void *user, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *at, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    (void)flags; (void)bus;
    memset(data->mBuffers[0].mData, 0, data->mBuffers[0].mDataByteSize);
    w3win_sound_take(user, data->mBuffers[0].mData, frames, at->mFlags & kAudioTimeStampHostTimeValid ? at->mHostTime * base.numer / base.denom : now());
    return 0;
}

SoundOut *w3win_sound_open(u32 rate, SoundPull *pull, void *user) {
    AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioStreamBasicDescription s = {rate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0};
    SoundOut *o = calloc(1, sizeof *o);
    if (!o) return 0;
    o->pull = pull;
    o->user = user;
    o->rate = rate;
    if (w3win_sound_off) return o;
    mach_timebase_info(&base);
    AudioComponent c = AudioComponentFindNext(0, &d);
    AURenderCallbackStruct cb = {render, o};
    OSStatus e = c ? AudioComponentInstanceNew(c, &o->unit) : -1;
    if (!e) e = AudioUnitSetProperty(o->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &s, sizeof s);
    if (!e) e = AudioUnitSetProperty(o->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    if (!e) e = AudioUnitInitialize(o->unit);
    if (!e) return o;
    w3win_red("sound: no output device (CoreAudio %d), silence in time", (int)e);
    if (o->unit) AudioComponentInstanceDispose(o->unit);
    o->unit = 0;
    return o;
}

void w3win_sound_start(SoundOut *o) {
    o->late = !o->unit;
    o->fresh = !!o->unit;
    o->due = now();
    __atomic_store_n(&o->on, 1, __ATOMIC_RELEASE);
    OSStatus e = o->unit ? AudioOutputUnitStart(o->unit) : 0;
    if (e) w3win_red("sound: the output does not start (CoreAudio %d), silence in time", (int)e);
}
void w3win_sound_stop(SoundOut *o) {
    __atomic_store_n(&o->on, 0, __ATOMIC_RELEASE);
    if (o->unit) AudioOutputUnitStop(o->unit);
}
void w3win_sound_close(SoundOut *o) {
    if (!o) return;
    if (o->unit) {
        AudioOutputUnitStop(o->unit);
        AudioUnitUninitialize(o->unit);
        AudioComponentInstanceDispose(o->unit);
    }
    free(o);
}
