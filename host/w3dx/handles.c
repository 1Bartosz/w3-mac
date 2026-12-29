// Events and semaphores of the graphics library are the game's own (host/w3win): a fence sets the event the
// game gave it, and the game waits for the swap chain's semaphore. The fork of Mullion asks for them through
// this table (src/win32/host_handles.h there).
#include "../w3win/w3win.h"

typedef struct {
    u32 size;
    HANDLE (*create_event)(s32 manual, s32 set);
    HANDLE (*create_semaphore)(s32 count, s32 most);
    s32 (*set)(HANDLE);
    s32 (*reset)(HANDLE);
    s32 (*release)(HANDLE, s32 n, s32 *previous);
    u32 (*wait)(HANDLE, u32 ms);
    s32 (*close)(HANDLE);
    HANDLE (*duplicate)(HANDLE);
} HostHandles;
void w3win32_use_handles(const HostHandles *);

static HANDLE event(s32 manual, s32 set) { return w3_CreateEventW(0, manual, set, 0); }
static HANDLE semaphore(s32 count, s32 most) { return w3_CreateSemaphoreW(0, count, most, 0); }
static HANDLE duplicate(HANDLE h) {
    Object *o = w3h_get(h, H_NONE);
    if (!o) return 0;
    HANDLE copy = w3h_new(o);  // takes the reference of w3h_get
    if (!copy) w3h_put(o);
    return copy;
}

void w3dx_use_game_handles(void) {
    static const HostHandles h = {sizeof h, event, semaphore, w3_SetEvent, w3_ResetEvent, w3_ReleaseSemaphore,
                                  w3_WaitForSingleObject, w3_CloseHandle, duplicate};
    w3win32_use_handles(&h);
}
