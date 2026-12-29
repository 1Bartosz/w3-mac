// The stand-ins of native objects and the maps to find them, and the game's own objects in the library's hands (objects.hpp)
#include "objects.hpp"
#include <array>
#include <unordered_map>

namespace [[gnu::visibility("hidden")]] bridge {
u64 *tables, tables_end;
os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;

void stop(Ctx *c, const char *what) {
    static thread_local char text[512];
    snprintf(text, sizeof text, "w3dx: %s", what);
    w3_red(c, 0, text);
    __builtin_unreachable();
}
void failed(const char *what, HRESULT r) {
    if (w3_trace_imports) fprintf(stderr, "%s: %#x\n", what, (unsigned)r);
}

// ---- native -> game
namespace {
std::unordered_map<void *, StandIn *> &stand_ins = *new std::unordered_map<void *, StandIn *>;

bool derives(int i, int base) { for (; i >= 0; i = interfaces[i].base) if (i == base) return true; return false; }

// the one interface made from i, or -1 when there is none or several
int newer(int i) {
    static const auto next = [] {
        std::array<short, MOST_INTERFACES> a;
        a.fill(-1);
        for (int k = 0; k < interface_count; k++)
            if (int b = interfaces[k].base; b >= 0) a[b] = a[b] == -1 ? k : -2;
        return a;
    }();
    return next[i];
}

// The newest version of the interface that the object has at the same address. The game gets that table
// whatever it asked for: it creates an IDXGIFactory and calls IDXGIFactory1::EnumAdapters1 on it (0x1b78991),
// which on Windows works because an object has one table. Asked once for each interface: the library
// implements all its objects of one interface to the same version.
std::atomic<short> answered[MOST_INTERFACES];  // interface + 1, 0 not asked yet
int newest(void *native, int interface) {
    if (int a = answered[interface]) return a - 1;
    const int asked = interface;
    int chain[32], n = 0;
    for (int i = newer(interface); i >= 0 && n < 32; i = newer(i)) chain[n++] = i;
    while (n--) {
        void *p = nullptr;
        if (((IUnknown *)native)->QueryInterface(interfaces[chain[n]].iid, &p) < 0 || !p) continue;
        ((IUnknown *)p)->Release();
        if (p == native) { interface = chain[n]; break; }
    }
    answered[asked] = (short)(interface + 1);
    return interface;
}
} // namespace

u64 wrap(void *native, int interface) {
    if (!native) return 0;
    os_unfair_lock_lock(&lock);
    auto known = stand_ins.find(native);
    if (known != stand_ins.end() && derives(known->second->interface, interface)) {
        u64 r = (u64)known->second;
        os_unfair_lock_unlock(&lock);
        return r;
    }
    os_unfair_lock_unlock(&lock);
    interface = newest(native, interface);
    os_unfair_lock_lock(&lock);
    StandIn *&s = stand_ins[native];
    if (!s) s = new StandIn{0, native, -1};
    // a longer table, or another family: then this is another object at the address
    if (!derives(s->interface, interface)) {
        s->interface = interface;
        s->table.store((u64)&tables[interfaces[interface].start], std::memory_order_release);
    }
    u64 r = (u64)s;
    os_unfair_lock_unlock(&lock);
    return r;
}

// The interface of an IID, or -1 and nothing in *out. One the headers do not have is refused: its table is
// not known, so the game could not call it.
int interface_of(u64 iid, u64 out, const char *what) {
    const GUID &g = *(const GUID *)iid;
    for (int i = 0; i < interface_count; i++)
        if (same(interfaces[i].iid, g)) return i;
    if (out) Q64(out, 0);
    if (w3_trace_imports)
        fprintf(stderr, "%s: unknown interface {%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\n", what, (unsigned)g.Data1, g.Data2, g.Data3,
                g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return -1;
}

// ---- an object of the game in the library's hands: private data the library releases with its owner
static void on_game_thread() {
    if (w3_ctx()) return;  // a thread of the library: it becomes a thread of the game as well
    W3Thread *t = w3_thread_new(1 << 20);
    if (!t) w3_red(0, 0, "w3dx: no memory for a thread");
    w3_thread_attach(t, 2 /* DLL_THREAD_ATTACH */);
}
struct GameObject final : IUnknown {
    u64 game;
    std::atomic<ULONG> refs = 1;
    explicit GameObject(u64 p) : game(p) { call(1); }
    ULONG call(int method) {
        on_game_thread();
        Ctx *c = w3_ctx(), before = *c;  // a method of the game that calls the library reads its arguments again after this
        ULONG r = (ULONG)W3_CALL(P64(P64(game) + 8 * method), W3I(game));
        *c = before;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) final {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!same(iid, __uuidof(IUnknown))) return E_NOINTERFACE;
        AddRef();
        *out = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() final { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() final {
        ULONG n = --refs;
        if (!n) { call(2); forget(); }
        return n;
    }
    void forget();
};
static std::unordered_map<void *, GameObject *> &game_objects = *new std::unordered_map<void *, GameObject *>;
void GameObject::forget() {
    os_unfair_lock_lock(&lock);
    game_objects.erase(this);
    os_unfair_lock_unlock(&lock);
    delete this;
}

// GetPrivateData gives back the bytes of SetPrivateDataInterface: the native pointer, with a reference
void private_data(u64 size, u64 data) {
    if (!data || P32(size) != 8) return;
    void *p = (void *)P64(data);
    os_unfair_lock_lock(&lock);
    auto g = game_objects.find(p);
    auto s = stand_ins.find(p);
    GameObject *object = g == game_objects.end() ? nullptr : g->second;
    StandIn *known = s == stand_ins.end() ? nullptr : s->second;
    os_unfair_lock_unlock(&lock);
    if (object) {
        object->call(1);
        Q64(data, object->game);
        object->Release();
    } else if (known) Q64(data, (u64)known);
}

Unknown::Unknown(u64 g) {
    if (!g) p = nullptr;
    else if (is_stand_in(g)) p = (IUnknown *)((StandIn *)g)->native;
    else {
        p = own = new GameObject(g);
        os_unfair_lock_lock(&lock);
        game_objects[own] = own;
        os_unfair_lock_unlock(&lock);
    }
}
Unknown::~Unknown() { if (own) own->Release(); }
} // namespace bridge
