// WASAPI for Wwise: MMDeviceEnumerator with one output, IAudioClient in shared mode and IAudioRenderClient over
// sound.c. Wwise (0x109b4a0-0x109d560 in PC 5.01) asks for the mix format, makes a buffer with an event and fills
// it each time the event comes. What it also asks for and can do without gets E_NOINTERFACE: ISpatialAudioClient
// (only when its setting wants 3D sound), IAudioSessionManager2 and IAudioClient2.
//
// The output is stereo; Wwise then mixes for two channels itself. Another default device in macOS needs nothing
// from the game, so no notification is ever sent.
#include "sound.h"
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

s32 w3_SetEvent(HANDLE h);
void *w3_CoTaskMemAlloc(u64 n);

#define E_OUTOFMEMORY ((s32)0x8007000E)
#define E_INVALIDARG ((s32)0x80070057)
#define E_POINTER ((s32)0x80004003)
#define ERROR_NOT_FOUND_HR ((s32)0x80070490)
enum { NOT_INITIALIZED = 0x88890001, ALREADY_INITIALIZED, DEVICE_INVALIDATED = 0x88890004, NOT_STOPPED, TOO_LARGE, OUT_OF_ORDER, UNSUPPORTED,
       BUFFER_PENDING = 0x8889000B, EXCLUSIVE_NOT_ALLOWED = 0x8889000E, NO_EVENT = 0x88890014 };  // AUDCLNT_E_...
#define EVENTCALLBACK 0x40000u
#define CONVERT 0x80000000u  // AUTOCONVERTPCM: another rate than the mix format's
#define RATE 48000
#define PERIOD 10            // ms, as on Windows
#define SLOTS 20

typedef struct { u64 table; } Plain;  // the enumerator, the device and its lists: one of each, never freed
typedef struct Client {
    u64 table, render_table;  // IAudioClient, IAudioRenderClient: one object, one count
    int refs, ready;
    SoundFormat f;
    u32 size, flags, asked;   // the buffer in frames; frames GetBuffer gave and ReleaseBuffer did not take
    u8 *ring, *part;          // part: what GetBuffer gives
    u64 written, read;        // frames; the game writes the first, the output the second
    HANDLE event;
    SoundOut *out;
    pthread_t ticker;
    int running;
} Client;

static void answer(Ctx *c, s32 hr) { G(ax) = (u32)hr; c->sp += 8; }
#define STACK(n) (*(u64 *)(c->sp + 8 * (n)))  // argument n from 1, after the return address; from the 5th on
#define THIS Client *o = (Client *)G(cx)

static void nothing(Ctx *c) { w3win_red("WASAPI: a method Wwise does not call in 5.01 fails"); answer(c, E_NOTIMPL); }
static void ok(Ctx *c) { answer(c, S_OK); }
static void one(Ctx *c) { answer(c, 1); }  // AddRef and Release of what is never freed

static int is(u64 guid, u32 first) { return guid && P32(guid) == first; }
static void query(Ctx *c, u32 own, u32 own2) {  // QueryInterface without a count
    if (!G(r8)) { answer(c, E_POINTER); return; }
    int yes = is(G(dx), 0) || is(G(dx), own) || (own2 && is(G(dx), own2));
    Q64(G(r8), yes ? G(cx) : 0);
    answer(c, yes ? S_OK : E_NOINTERFACE);
}

// ---- IAudioClient
static void pull(void *user, float *out, u32 frames) {
    Client *o = user;
    u64 r = o->read, have = __atomic_load_n(&o->written, __ATOMIC_ACQUIRE) - r;
    if (frames > have) frames = (u32)have;  // the rest stays silent
    u32 at = (u32)(r % o->size), n = frames < o->size - at ? frames : o->size - at;
    if (out) {
        w3win_sound_mix(out, o->ring + (u64)at * o->f.block, n, &o->f, 0);
        w3win_sound_mix(out + 2 * n, o->ring, frames - n, &o->f, 0);
    }
    __atomic_store_n(&o->read, r + frames, __ATOMIC_RELEASE);
}

// The event of each period. Not from the CoreAudio thread: SetEvent takes locks the game holds too, and a thread
// with a deadline must not wait for them. While no device takes the frames this thread drops them.
static void *tick(void *arg) {
    Client *o = arg;
    pthread_setname_np("w3 sound events");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    u64 t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (__atomic_load_n(&o->running, __ATOMIC_ACQUIRE)) {
        w3win_sound_catch_up(o->out);
        if (o->event) w3_SetEvent(o->event);
        u64 now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        t += PERIOD * 1000000;
        if (now > t) t = now;
        else { struct timespec s = {0, (long)(t - now)}; nanosleep(&s, 0); }
    }
    return 0;
}
static void stop(Client *o) {
    if (!o->running) return;
    w3win_sound_stop(o->out);
    __atomic_store_n(&o->running, 0, __ATOMIC_RELEASE);
    pthread_join(o->ticker, 0);
}

static void client_query(Ctx *c) {
    THIS;
    query(c, 0x1CB9AD4C, 0);
    if (G(ax) == S_OK) __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
}
static void add(Ctx *c, Client *o) { answer(c, __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL)); }
static void drop(Ctx *c, Client *o) {
    int n = __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    if (!n) { stop(o); w3win_sound_close(o->out); free(o->ring); free(o->part); free(o); }
    answer(c, n);
}
static void client_ref(Ctx *c) { add(c, (Client *)G(cx)); }
static void client_release(Ctx *c) { drop(c, (Client *)G(cx)); }

static void mix_format(u64 p) {  // WAVEFORMATEXTENSIBLE: float, stereo
    static const u8 is_float[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    Q16(p, 0xFFFE); Q16(p + 2, 2); Q32(p + 4, RATE); Q32(p + 8, RATE * 8); Q16(p + 12, 8); Q16(p + 14, 32);
    Q16(p + 16, 22); Q16(p + 18, 32); Q32(p + 20, 3);  // front left and right
    memcpy((void *)(p + 24), is_float, 16);
}
static void client_initialize(Ctx *c) {  // (this, mode, flags, duration, periodicity, format, session)
    THIS;
    u64 duration = G(r9);
    u32 flags = (u32)G(r8);
    SoundFormat f;
    if (o->ready) { answer(c, (s32)ALREADY_INITIALIZED); return; }
    if ((u32)G(dx)) { answer(c, (s32)EXCLUSIVE_NOT_ALLOWED); return; }
    if (!w3win_sound_format((void *)STACK(6), &f) || (f.rate != RATE && !(flags & CONVERT))) { answer(c, (s32)UNSUPPORTED); return; }
    if ((s64)duration < 0 || duration > 20000000) duration = 20000000;  // hundreds of ns; Windows allows 2 s
    if (duration < 2 * PERIOD * 10000) duration = 2 * PERIOD * 10000;
    o->f = f;
    o->flags = flags;
    o->size = (u32)((duration * f.rate + 9999999) / 10000000);
    o->ring = calloc(o->size, f.block);
    o->part = calloc(o->size, f.block);
    if (o->ring && o->part) o->out = w3win_sound_open(f.rate, pull, o);
    if (!o->out) { free(o->ring); free(o->part); o->ring = o->part = 0; answer(c, E_OUTOFMEMORY); return; }
    o->ready = 1;
    answer(c, S_OK);
}
static int ready(Ctx *c, Client *o) {
    if (!o->ready) answer(c, (s32)NOT_INITIALIZED);
    return o->ready;
}
static u32 padding(Client *o) { return (u32)(o->written - __atomic_load_n(&o->read, __ATOMIC_ACQUIRE)); }
static void client_size(Ctx *c) { THIS; if (ready(c, o)) { Q32(G(dx), o->size); answer(c, S_OK); } }
static void client_latency(Ctx *c) { THIS; if (ready(c, o)) { Q64(G(dx), PERIOD * 10000); answer(c, S_OK); } }
static void client_padding(Ctx *c) { THIS; if (ready(c, o)) { Q32(G(dx), padding(o)); answer(c, S_OK); } }
static void client_supported(Ctx *c) {  // (this, mode, format, closest **)
    SoundFormat f;
    if ((u32)G(dx)) { answer(c, (s32)UNSUPPORTED); return; }
    int same = w3win_sound_format((void *)G(r8), &f) && f.rate == RATE && f.channels == 2 && f.floating;
    if (G(r9)) Q64(G(r9), 0);
    if (!same && G(r9)) {
        void *p = w3_CoTaskMemAlloc(40);
        if (!p) { answer(c, E_OUTOFMEMORY); return; }
        mix_format((u64)p);
        Q64(G(r9), (u64)p);
    }
    answer(c, same ? S_OK : 1);  // S_FALSE: there is a closest one
}
static void client_format(Ctx *c) {
    void *p = w3_CoTaskMemAlloc(40);
    if (p) mix_format((u64)p);
    Q64(G(dx), (u64)p);
    answer(c, p ? S_OK : E_OUTOFMEMORY);
}
static void client_period(Ctx *c) {  // (this, default, minimum)
    if (G(dx)) Q64(G(dx), PERIOD * 10000);
    if (G(r8)) Q64(G(r8), 30000);
    answer(c, S_OK);
}
static void client_start(Ctx *c) {
    THIS;
    if (!ready(c, o)) return;
    if (o->running) { answer(c, (s32)NOT_STOPPED); return; }
    if ((o->flags & EVENTCALLBACK) && !o->event) { answer(c, (s32)NO_EVENT); return; }
    w3win_sound_start(o->out);
    o->running = 1;
    if (pthread_create(&o->ticker, 0, tick, o)) {
        o->running = 0;
        w3win_sound_stop(o->out);
        answer(c, E_OUTOFMEMORY);
        return;
    }
    answer(c, S_OK);
}
static void client_stop(Ctx *c) {
    THIS;
    if (!ready(c, o)) return;
    int was = o->running;
    stop(o);
    answer(c, was ? S_OK : 1);  // S_FALSE: it was stopped
}
static void client_reset(Ctx *c) {
    THIS;
    if (!ready(c, o)) return;
    if (o->running) { answer(c, (s32)NOT_STOPPED); return; }
    if (o->asked) { answer(c, (s32)BUFFER_PENDING); return; }
    o->read = o->written = 0;
    answer(c, S_OK);
}
static void client_event(Ctx *c) {
    THIS;
    if (!ready(c, o)) return;
    if (!G(dx) || !(o->flags & EVENTCALLBACK)) { answer(c, E_INVALIDARG); return; }
    o->event = G(dx);
    answer(c, S_OK);
}
static void client_service(Ctx *c) {  // (this, iid, out)
    THIS;
    Q64(G(r8), 0);
    if (!ready(c, o)) return;
    if (!is(G(dx), 0xF294ACFC)) { answer(c, E_NOINTERFACE); return; }
    __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    Q64(G(r8), (u64)&o->render_table);
    answer(c, S_OK);
}

// ---- IAudioRenderClient
#define RENDER Client *o = (Client *)(G(cx) - offsetof(Client, render_table))
static void render_query(Ctx *c) {
    RENDER;
    query(c, 0xF294ACFC, 0);
    if (G(ax) == S_OK) __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
}
static void render_ref(Ctx *c) { RENDER; add(c, o); }
static void render_release(Ctx *c) { RENDER; drop(c, o); }
static void render_get(Ctx *c) {  // (this, frames, out)
    RENDER;
    u32 n = (u32)G(dx);
    Q64(G(r8), 0);
    if (o->asked) { answer(c, (s32)OUT_OF_ORDER); return; }
    if (n > o->size - padding(o)) { answer(c, (s32)TOO_LARGE); return; }
    if (n) { o->asked = n; Q64(G(r8), (u64)o->part); }
    answer(c, S_OK);
}
static void render_put(Ctx *c) {  // (this, frames, flags)
    RENDER;
    u32 n = (u32)G(dx), block = o->f.block;
    if (!n) { o->asked = 0; answer(c, S_OK); return; }
    if (!o->asked) { answer(c, (s32)OUT_OF_ORDER); return; }
    if (n > o->asked) { answer(c, (s32)0x88890018); return; }  // AUDCLNT_E_INVALID_SIZE
    u32 at = (u32)(o->written % o->size), first = n < o->size - at ? n : o->size - at;
    if (G(r8) & 2) memset(o->part, 0, (u64)n * block);        // AUDCLNT_BUFFERFLAGS_SILENT
    memcpy(o->ring + (u64)at * block, o->part, (u64)first * block);
    memcpy(o->ring, o->part + (u64)first * block, (u64)(n - first) * block);
    __atomic_store_n(&o->written, o->written + n, __ATOMIC_RELEASE);
    o->asked = 0;
    answer(c, S_OK);
}

// ---- IPropertyStore of the device, IMMDevice, IMMDeviceCollection, IMMDeviceEnumerator
static u64 client_table[SLOTS], render_table[SLOTS], store_table[SLOTS], device_table[SLOTS], list_table[SLOTS], enum_table[SLOTS];
static Plain store = {(u64)store_table}, device = {(u64)device_table}, outputs = {(u64)list_table}, inputs = {(u64)list_table}, enumerator = {(u64)enum_table};

static u64 text(const char *s) {
    size_t n = strlen(s) + 1;
    u16 *p = w3_CoTaskMemAlloc(2 * n);
    if (p) for (size_t i = 0; i < n; i++) p[i] = (u8)s[i];
    return (u64)p;
}
static void store_query(Ctx *c) { query(c, 0x886D8EEB, 0); }
static void store_value(Ctx *c) {  // GetValue(this, key, PROPVARIANT *)
    u64 key = G(dx), v = G(r8), p = 0;
    memset((void *)v, 0, 24);
    if (is(key, 0xA45C254E) && P32(key + 16) == 14) {         // PKEY_Device_FriendlyName
        if ((p = text("macOS"))) { Q16(v, 31); Q64(v + 8, p); }
    } else if (is(key, 0xF19F064D) && P32(key + 16) == 0) {   // PKEY_AudioEngine_DeviceFormat
        if ((p = (u64)w3_CoTaskMemAlloc(40))) { mix_format(p); Q16(v, 65); Q32(v + 8, 40); Q64(v + 16, p); }
    } else { answer(c, ERROR_NOT_FOUND_HR); return; }
    answer(c, p ? S_OK : E_OUTOFMEMORY);
}

static void device_query(Ctx *c) { query(c, 0xD666063F, 0); }
static void device_activate(Ctx *c) {  // (this, iid, context, parameters, out)
    u64 out = STACK(5);
    if (!out) { answer(c, E_POINTER); return; }
    Q64(out, 0);
    if (!is(G(dx), 0x1CB9AD4C)) { answer(c, E_NOINTERFACE); return; }
    Client *o = calloc(1, sizeof *o);
    if (!o) { answer(c, E_OUTOFMEMORY); return; }
    o->table = (u64)client_table;
    o->render_table = (u64)render_table;
    o->refs = 1;
    Q64(out, (u64)o);
    answer(c, S_OK);
}
static void device_store(Ctx *c) { Q64(G(r8), (u64)&store); answer(c, S_OK); }
static void device_id(Ctx *c) {
    u64 p = text("{0.0.0.00000000}.{7d3c1f0a-5b1e-4f0c-9a57-6d61634f5301}");  // ours; the game keeps a hash of it
    Q64(G(dx), p);
    answer(c, p ? S_OK : E_OUTOFMEMORY);
}
static void device_state(Ctx *c) { Q32(G(dx), 1); answer(c, S_OK); }  // DEVICE_STATE_ACTIVE

static void list_query(Ctx *c) { query(c, 0x0BD7A1BE, 0); }
static void list_count(Ctx *c) { Q32(G(dx), G(cx) == (u64)&outputs); answer(c, S_OK); }
static void list_item(Ctx *c) {
    int yes = G(cx) == (u64)&outputs && !(u32)G(dx);
    Q64(G(r8), yes ? (u64)&device : 0);
    answer(c, yes ? S_OK : E_INVALIDARG);
}

static void enum_query(Ctx *c) { query(c, 0xA95664D2, 0); }
static void enum_list(Ctx *c) {  // (this, flow, states, out): flow 1 is recording; state 1 is active
    Q64(G(r9), (u64)((u32)G(dx) != 1 && (G(r8) & 1) ? &outputs : &inputs));
    answer(c, S_OK);
}
static void enum_default(Ctx *c) {  // (this, flow, role, out)
    int yes = !(u32)G(dx);
    Q64(G(r9), yes ? (u64)&device : 0);
    answer(c, yes ? S_OK : ERROR_NOT_FOUND_HR);
}
static void enum_device(Ctx *c) { Q64(G(r8), (u64)&device); answer(c, S_OK); }

static void fill(u64 *table, const char *name, int n, Fn *const *fns) {
    for (int i = 0; i < SLOTS; i++) table[i] = w3_thunk_new(i < n && fns[i] ? fns[i] : nothing, name);
}
void *w3win_sound_devices(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        static Fn *const client[] = {client_query, client_ref, client_release, client_initialize, client_size, client_latency, client_padding, client_supported,
                                     client_format, client_period, client_start, client_stop, client_reset, client_event, client_service};
        static Fn *const render[] = {render_query, render_ref, render_release, render_get, render_put};
        static Fn *const properties[] = {store_query, one, one, 0, 0, store_value};
        static Fn *const dev[] = {device_query, one, one, device_activate, device_store, device_id, device_state};
        static Fn *const list[] = {list_query, one, one, list_count, list_item};
        static Fn *const all[] = {enum_query, one, one, enum_list, enum_default, enum_device, ok, ok};  // ok: notifications
        fill(client_table, "IAudioClient", 15, client);
        fill(render_table, "IAudioRenderClient", 5, render);
        fill(store_table, "IPropertyStore", 6, properties);
        fill(device_table, "IMMDevice", 7, dev);
        fill(list_table, "IMMDeviceCollection", 5, list);
        fill(enum_table, "IMMDeviceEnumerator", 8, all);
    });
    return &enumerator;
}
