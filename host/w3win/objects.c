// Objects the game calls through a vtable, of libraries the port does not have: GOG Galaxy (always
// offline), DirectInput (no devices) and NVIDIA HBAO+. The game uses some of them without testing for 0, so there
// has to be an object; its methods do nothing and return 0.
//
// A vtable slot holds an address the recompiled code can call (w3_thunk_new), as in host/w3dx/objects.hpp.
#include "w3win.h"
#include <dispatch/dispatch.h>

#define SLOTS 64
typedef struct { u64 table; const char *name; int red; } Empty;  // the first word is the vtable, as C++ lays it out

static void nothing(Ctx *c, int slot) {
    Empty *o = (Empty *)G(cx);
    if (o->red) w3win_red("%s: method %d does nothing", o->name, slot);
    else if (w3_trace_imports) fprintf(stderr, "%s method %d\n", o->name, slot);
    G(ax) = 0;
    c->sp += 8;
}
#define S1(n) static void m##n(Ctx *c) { nothing(c, 0##n); }
#define ROW(X, a) X(a##0) X(a##1) X(a##2) X(a##3) X(a##4) X(a##5) X(a##6) X(a##7)
#define ALL(X) ROW(X, 0) ROW(X, 1) ROW(X, 2) ROW(X, 3) ROW(X, 4) ROW(X, 5) ROW(X, 6) ROW(X, 7)  // octal
ALL(S1)
#define S2(n) m##n,
static Fn *const empty_methods[SLOTS] = {ALL(S2)};

static u64 shared[SLOTS];   // the vtable of an object without any method of its own
static void make_table(u64 *table, int slot, Fn *fn, const char *name) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{ for (int i = 0; i < SLOTS; i++) shared[i] = w3_thunk_new(empty_methods[i], "empty method"); });
    if (table == shared) return;
    memcpy(table, shared, sizeof shared);
    table[slot] = w3_thunk_new(fn, name);
}

// ---- GOG Galaxy: not signed in, every call fails. Init fails too, and GetError always has an error,
// which is how the game learns that a request will get no answer from a listener.
#define GALAXY(symbol, what) \
    void *w3_x__3f##symbol(void) { \
        static Empty o = {0, what, 0}; \
        static dispatch_once_t once; \
        dispatch_once(&once, ^{ make_table(shared, 0, 0, 0); o.table = (u64)shared; }); \
        return &o; \
    }
GALAXY(CloudStorage_40api_40redgalaxy_40_40YAPEAVICloudStorage_4012_40XZ, "ICloudStorage")
GALAXY(Friends_40api_40redgalaxy_40_40YAPEAVIFriends_4012_40XZ, "IFriends")
GALAXY(ListenerRegistrar_40api_40redgalaxy_40_40YAPEAVIListenerRegistrar_4012_40XZ, "IListenerRegistrar")
GALAXY(Telemetry_40api_40redgalaxy_40_40YAPEAVITelemetry_4012_40XZ, "ITelemetry")
GALAXY(Utils_40api_40redgalaxy_40_40YAPEAVIUtils_4012_40XZ, "IUtils")

// IUser::GetGalaxyID returns a GalaxyID by value: the caller gives its place in rdx and reads it through
// rax at once (0x2405034 in PC 5.01), so 0 there would be a crash. No user is the id 0.
static void user_id(Ctx *c) {
    Q64(G(dx), 0);
    G(ax) = G(dx);
    c->sp += 8;
}
void *w3_x__3fUser_40api_40redgalaxy_40_40YAPEAVIUser_4012_40XZ(void) {
    static Empty o = {0, "IUser", 0};
    static u64 table[SLOTS];
    static dispatch_once_t once;
    dispatch_once(&once, ^{ make_table(table, 2, user_id, "IUser::GetGalaxyID"); o.table = (u64)table; });
    return &o;
}

// IError: the destructor, GetName, GetMsg, GetType
static void error_text(Ctx *c) {
    static const char text[] = "Galaxy is not available";
    G(ax) = (u64)text;
    c->sp += 8;
}
static void error_type(Ctx *c) { G(ax) = 2; c->sp += 8; }  // INVALID_STATE
const void *w3_x__3fGetError_40api_40redgalaxy_40_40YAPEBVIError_4012_40XZ(void) {
    static Empty o = {0, "IError", 0};
    static u64 table[SLOTS];
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        make_table(table, 1, error_text, "IError::GetName");
        table[2] = table[1];
        table[3] = w3_thunk_new(error_type, "IError::GetType");
        o.table = (u64)table;
    });
    return &o;
}
void w3_x__3fInit_40api_40redgalaxy_40_40YAXAEBUInitOptions_4012_40_40Z(const void *options) { (void)options; }
void w3_x__3fShutdown_40api_40redgalaxy_40_40YAXXZ(void) {}
void w3_x__3fProcessData_40api_40redgalaxy_40_40YAXXZ(void) {}

// ---- DirectInput 8: an interface that finds no devices. An error here would make the engine's input
// manager give up before it makes the keyboard and the mouse.
static void input_create(Ctx *c) {  // CreateDevice(this, guid, device **, outer)
    u64 out = c->r8;
    if (out) Q64(out, 0);
    G(ax) = 0x80040154;  // DIERR_DEVICENOTREG
    c->sp += 8;
}
s32 w3_DirectInput8Create(HMODULE m, u32 version, const GUID *iid, void **out, void *outer) {
    (void)m; (void)version; (void)iid; (void)outer;
    static Empty o = {0, "IDirectInput8", 0};
    static u64 table[SLOTS];
    static dispatch_once_t once;
    dispatch_once(&once, ^{ make_table(table, 3, input_create, "IDirectInput8::CreateDevice"); o.table = (u64)table; });
    *out = &o;  // never freed: AddRef and Release do nothing
    return S_OK;
}

// ---- NVIDIA HBAO+: the game does not look at the result and calls the context later, so there is one.
// With the ambient occlusion of the captures (SSAOEnabled 3) the game uses its
// own shader; any other setting calls the methods here, which draw nothing and say so.
s32 w3_GFSDK_SSAO_CreateContext_D3D12(void *device, u32 nodes, const void *heaps, void **out, const void *memory, const void *version) {
    (void)device; (void)nodes; (void)heaps; (void)memory; (void)version;
    static Empty o = {0, "GFSDK_SSAO_Context_D3D12", 1};
    static dispatch_once_t once;
    dispatch_once(&once, ^{ make_table(shared, 0, 0, 0); o.table = (u64)shared; });
    *out = &o;
    return 0;  // GFSDK_SSAO_OK
}
