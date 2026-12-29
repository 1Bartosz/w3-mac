// XAudio2 2.9 for the sound of the films (Scaleform video over CRI), each source voice over its own output
// (sound.c). The picture keeps its own time while the sound stops, so the voice takes the buffers at the speed
// they play at also without a device.
//
// An error here is not "a film without sound": the player needs the engine, a mastering voice and a source
// voice (0x253b5a0 in PC 5.01), otherwise such a film ends at once with "Failed create SoundOutput" and the
// menu starts it again and again over a black picture.
//
// Only the methods 0xa2fa50-0xa2fe9d and 0x253b5a0-0x253c2b5 call are here; another one logs [RED] and does nothing.
#include "sound.h"
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define E_OUTOFMEMORY ((s32)0x8007000E)
#define E_INVALIDARG ((s32)0x80070057)
#define XAUDIO2_E_INVALID_CALL ((s32)0x88960001)
#define QUEUE 64  // XAUDIO2_MAX_QUEUED_BUFFERS
#define SLOTS 32

typedef struct { u64 table; int refs, masters; } Engine;
typedef struct {
    u64 table;
    Engine *engine;               // of a mastering voice
    pthread_mutex_t lock;         // the rest is a source voice's
    SoundFormat f;
    SoundOut *out;
    int started;                  // out runs; it stays so until the voice goes, silent while that is stopped
    float volume[8];
    int playing, first, count;
    struct { u64 context; const u8 *data; u32 frames; } queue[QUEUE];
    u32 done;                     // frames of the first buffer that have played
    u64 played;                   // all frames
} Voice;

// With the lock held: the next frames, also into out when there is one. Without buffers there is silence, not a debt
static void play(Voice *v, u64 left, float *out) {
    while (v->playing && left && v->count) {
        u32 rest = v->queue[v->first].frames - v->done, n = left < rest ? (u32)left : rest;
        if (out) {
            w3win_sound_mix(out, v->queue[v->first].data + (u64)v->done * v->f.block, n, &v->f, v->volume);
            out += 2 * n;
        }
        v->done += n; v->played += n; left -= n;
        if (n == rest) { v->first = (v->first + 1) % QUEUE; v->count--; v->done = 0; }
    }
}
static void pull(void *user, float *out, u32 frames) {
    Voice *v = user;
    pthread_mutex_lock(&v->lock);  // the methods hold it for some instructions only
    play(v, frames, out);
    pthread_mutex_unlock(&v->lock);
}

static void answer(Ctx *c, s32 hr) { G(ax) = (u32)hr; c->sp += 8; }
#define THIS(T) T *o = (T *)G(cx)
#define STACK(n) (*(u64 *)(c->sp + 8 * (n)))  // argument n from 1, after the return address; from the 5th on

static void nothing(Ctx *c) {
    w3win_red("XAudio2: a method the films do not call in 5.01 does nothing");
    answer(c, S_OK);
}
static void ok(Ctx *c) { answer(c, S_OK); }  // filters: the films leave them open

// ---- IXAudio2MasteringVoice
static u64 master_table[SLOTS], source_table[SLOTS], engine_table[SLOTS];
static void master_destroy(Ctx *c) {
    THIS(Voice);
    __atomic_sub_fetch(&o->engine->masters, 1, __ATOMIC_ACQ_REL);
    free(o);
    c->sp += 8;
}

// ---- IXAudio2SourceVoice
static void source_destroy(Ctx *c) {
    THIS(Voice);
    w3win_sound_close(o->out);
    pthread_mutex_destroy(&o->lock);
    free(o);
    c->sp += 8;
}
static void source_start(Ctx *c) {
    THIS(Voice);
    w3win_sound_catch_up(o->out);  // before the lock: it calls pull
    pthread_mutex_lock(&o->lock);
    o->playing = 1;
    int first = !o->started;
    o->started = 1;
    pthread_mutex_unlock(&o->lock);
    if (first) w3win_sound_start(o->out);  // outside the lock: it can wait for a pull that runs
    answer(c, S_OK);
}
static void source_stop(Ctx *c) {
    THIS(Voice);
    w3win_sound_catch_up(o->out);  // before the lock: it calls pull
    pthread_mutex_lock(&o->lock);
    o->playing = 0;
    pthread_mutex_unlock(&o->lock);
    answer(c, S_OK);
}
static void source_submit(Ctx *c) {  // SubmitSourceBuffer(this, const XAUDIO2_BUFFER *, wma)
    THIS(Voice);
    const struct __attribute__((packed)) {
        u32 flags, bytes; u64 data; u32 begin, length, loop_begin, loop_length, loops; u64 context;
    } *b = (void *)G(dx);
    u32 frames = b->bytes / o->f.block;
    if (!b->data || !frames || b->bytes % o->f.block || b->begin >= frames || b->length > frames - b->begin) { answer(c, E_INVALIDARG); return; }
    if (b->loops) w3win_red("XAudio2: a buffer that repeats plays once");
    w3win_sound_catch_up(o->out);  // before the lock: it calls pull
    pthread_mutex_lock(&o->lock);
    s32 hr = XAUDIO2_E_INVALID_CALL;
    if (o->count < QUEUE) {
        int k = (o->first + o->count++) % QUEUE;
        o->queue[k].context = b->context;
        o->queue[k].data = (const u8 *)b->data + (u64)b->begin * o->f.block;
        o->queue[k].frames = b->length ? b->length : frames - b->begin;
        hr = S_OK;
    }
    pthread_mutex_unlock(&o->lock);
    answer(c, hr);
}
static void source_volumes(Ctx *c) {  // SetChannelVolumes(this, channels, const float *, set)
    THIS(Voice);
    const float *v = (const float *)G(r8);
    if (!v || (u32)G(dx) != o->f.channels) { answer(c, E_INVALIDARG); return; }
    pthread_mutex_lock(&o->lock);
    memcpy(o->volume, v, o->f.channels * sizeof *v);
    pthread_mutex_unlock(&o->lock);
    answer(c, S_OK);
}
static void source_flush(Ctx *c) {  // a voice that plays keeps the buffer it is in
    THIS(Voice);
    w3win_sound_catch_up(o->out);  // before the lock: it calls pull
    pthread_mutex_lock(&o->lock);
    o->count = o->playing && o->count;
    if (!o->count) o->done = 0;
    pthread_mutex_unlock(&o->lock);
    answer(c, S_OK);
}
static void source_state(Ctx *c) {  // GetState(this, XAUDIO2_VOICE_STATE *, flags)
    THIS(Voice);
    struct __attribute__((packed)) { u64 context; u32 queued; u64 played; } *s = (void *)G(dx);
    w3win_sound_catch_up(o->out);  // before the lock: it calls pull
    pthread_mutex_lock(&o->lock);
    s->context = o->count ? o->queue[o->first].context : 0;
    s->queued = (u32)o->count;
    s->played = o->played;
    pthread_mutex_unlock(&o->lock);
    c->sp += 8;
}

// ---- IXAudio2
static void engine_query(Ctx *c) {
    if (G(r8)) Q64(G(r8), 0);
    answer(c, E_NOINTERFACE);
}
static void engine_ref(Ctx *c) { THIS(Engine); answer(c, __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL)); }
static void engine_release(Ctx *c) {
    THIS(Engine);
    int n = __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    if (!n) free(o);
    answer(c, n);
}
static void engine_master(Ctx *c) {  // CreateMasteringVoice(this, voice **, channels, rate, ...)
    THIS(Engine);
    Voice *v = calloc(1, sizeof *v);
    if (v) { v->table = (u64)master_table; v->engine = o; __atomic_add_fetch(&o->masters, 1, __ATOMIC_ACQ_REL); }
    Q64(G(dx), (u64)v);
    answer(c, v ? S_OK : E_OUTOFMEMORY);
}
static void engine_source(Ctx *c) {  // CreateSourceVoice(this, voice **, const WAVEFORMATEX *, flags, ratio, callback, sends, effects)
    THIS(Engine);
    SoundFormat f;
    Q64(G(dx), 0);
    if (!__atomic_load_n(&o->masters, __ATOMIC_ACQUIRE)) { answer(c, XAUDIO2_E_INVALID_CALL); return; }
    if (!w3win_sound_format((void *)G(r8), &f)) { answer(c, E_INVALIDARG); return; }
    if (STACK(6)) w3win_red("XAudio2: the callback of a source voice is never called");
    Voice *v = calloc(1, sizeof *v);
    if (!v) { answer(c, E_OUTOFMEMORY); return; }
    v->table = (u64)source_table;
    v->f = f;
    for (int i = 0; i < 8; i++) v->volume[i] = 1;
    pthread_mutex_init(&v->lock, 0);
    if (!(v->out = w3win_sound_open(f.rate, pull, v))) { pthread_mutex_destroy(&v->lock); free(v); answer(c, E_OUTOFMEMORY); return; }
    Q64(G(dx), (u64)v);
    answer(c, S_OK);
}

static void set(u64 *table, int slot, Fn *fn, const char *name) { table[slot] = w3_thunk_new(fn, name); }
s32 w3_XAudio2Create(void **out, u32 flags, u32 processor) {
    (void)flags; (void)processor;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        u64 none = w3_thunk_new(nothing, "XAudio2 method");
        for (int i = 0; i < SLOTS; i++) master_table[i] = source_table[i] = engine_table[i] = none;
        set(engine_table, 0, engine_query, "IXAudio2::QueryInterface");
        set(engine_table, 1, engine_ref, "IXAudio2::AddRef");
        set(engine_table, 2, engine_release, "IXAudio2::Release");
        set(engine_table, 3, ok, "IXAudio2::RegisterForCallbacks");    // only errors of the device, which has none
        set(engine_table, 4, ok, "IXAudio2::UnregisterForCallbacks");
        set(engine_table, 5, engine_source, "IXAudio2::CreateSourceVoice");
        set(engine_table, 7, engine_master, "IXAudio2::CreateMasteringVoice");
        set(engine_table, 9, ok, "IXAudio2::StopEngine");              // only before the last Release
        set(master_table, 18, master_destroy, "IXAudio2MasteringVoice::DestroyVoice");
        set(source_table, 8, ok, "IXAudio2SourceVoice::SetFilterParameters");
        set(source_table, 14, source_volumes, "IXAudio2SourceVoice::SetChannelVolumes");
        set(source_table, 18, source_destroy, "IXAudio2SourceVoice::DestroyVoice");
        set(source_table, 19, source_start, "IXAudio2SourceVoice::Start");
        set(source_table, 20, source_stop, "IXAudio2SourceVoice::Stop");
        set(source_table, 21, source_submit, "IXAudio2SourceVoice::SubmitSourceBuffer");
        set(source_table, 22, source_flush, "IXAudio2SourceVoice::FlushSourceBuffers");
        set(source_table, 25, source_state, "IXAudio2SourceVoice::GetState");
    });
    Engine *e = calloc(1, sizeof *e);
    *out = e;
    if (!e) return E_OUTOFMEMORY;
    e->table = (u64)engine_table;
    e->refs = 1;
    return S_OK;
}
