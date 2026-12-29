// Keyboard and mouse. window_appkit.m gives the events of the NSWindow with the keyboard focus; from each comes
// what Windows makes of it: first WM_INPUT, when the device is registered (the game reads keys, buttons, movement
// and the wheel only there), then the old message (WM_KEYDOWN, WM_LBUTTONDOWN...), which the game takes for "skip".
//
// Keys go by their place on the keyboard, under the names of the US layout (GetKeyboardLayoutNameA says so too).
// Command is Alt, as Option is: the thumb finds it, and the game dodges with Alt.
// WM_CHAR is not made. Movement has the acceleration of macOS in it, which raw input on Windows does not.
#include "w3win.h"
#include <pthread.h>
#include <string.h>

enum { WM_INPUT = 0xFF, WM_KEYDOWN = 0x100, WM_KEYUP, WM_SYSKEYDOWN = 0x104, WM_SYSKEYUP, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN, WM_LBUTTONUP,
       WM_RBUTTONDOWN = 0x204, WM_MBUTTONDOWN = 0x207, WM_MOUSEWHEEL = 0x20A, WM_XBUTTONDOWN = 0x20B };
enum { RIDEV_REMOVE = 1, RIDEV_NOLEGACY = 0x30, RID_INPUT = 0x10000003, RID_HEADER = 0x10000005, MOUSE = 2, KEYBOARD = 6 };
enum { E0 = 0x100 };  // of a scan code: the extended key

s32 w3_PostMessageW(void *hwnd, u32 msg, u64 wp, u64 lp);
s32 w3_ScreenToClient(void *hwnd, POINT *p);
s32 w3_GetClientRect(void *hwnd, RECT *rc);
void w3_appkit_pointer(int *x, int *y);
void w3_appkit_move_pointer(int x, int y);
void w3_appkit_show_pointer(int on);
void w3_appkit_clip(int on, int left, int top, int right, int bottom);

// RAWINPUT: the header, then RAWMOUSE or RAWKEYBOARD
typedef struct {
    u32 type, size; u64 device, wparam;
    union {
        struct { u16 flags, pad, buttons, data; u32 raw; s32 x, y; u32 extra; } mouse;
        struct { u16 make, flags, reserved, vkey; u32 message, extra; } key;
    };
} RawInput;
_Static_assert(sizeof(RawInput) == 48, "Win64 RAWINPUT");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;  // all below
typedef struct { u16 page, usage; u32 flags; u64 hwnd; } Device;  // RAWINPUTDEVICE
_Static_assert(sizeof(Device) == 16, "Win64 RAWINPUTDEVICE");
static Device devices[2];        // mouse, keyboard; page 0: not registered
#define RECORDS 16384            // Windows keeps at most 10,000 messages in a queue
static RawInput records[RECORDS];
static u32 made;
static u8 is_down[0x200];           // by scan code
static u8 held[256], pressed[256];  // by virtual key; pressed: since GetAsyncKeyState last looked
static void *capture;

#define HANDLE_BASE 0x10000000ull

s32 w3_RegisterRawInputDevices(const void *list, u32 n, u32 size) {
    const Device *d = list;
    if (!d || !n || size != sizeof *d) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    pthread_mutex_lock(&lock);
    for (u32 i = 0; i < n; i++) {
        if (d[i].page != 1 || (d[i].usage != MOUSE && d[i].usage != KEYBOARD)) {
            w3win_red("RegisterRawInputDevices: page %u usage %u has no events", d[i].page, d[i].usage);
            continue;
        }
        Device *to = &devices[d[i].usage == KEYBOARD];
        if (d[i].flags & RIDEV_REMOVE) memset(to, 0, sizeof *to); else *to = d[i];
    }
    pthread_mutex_unlock(&lock);
    return TRUE;
}

u32 w3_GetRawInputData(HANDLE h, u32 cmd, void *out, u32 *size, u32 header) {
    u32 want = cmd == RID_HEADER ? 24 : 0, got = (u32)-1;
    if (header != 24 || !size || (cmd != RID_INPUT && cmd != RID_HEADER)) { w3_SetLastError(ERROR_INVALID_PARAMETER); return got; }
    pthread_mutex_lock(&lock);
    u32 at = (u32)((u64)h - HANDLE_BASE);
    if ((u64)h - HANDLE_BASE >= made || made - at > RECORDS) w3_SetLastError(ERROR_INVALID_HANDLE);
    else {
        const RawInput *r = &records[at % RECORDS];
        if (!want) want = r->size;
        if (!out) { *size = want; got = 0; }
        else if (*size < want) { *size = want; w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); }
        else { memcpy(out, r, want); got = want; }
    }
    pthread_mutex_unlock(&lock);
    return got;
}

// With the lock held: WM_INPUT for a registered device. 1 when the old messages are wanted too.
static int raw(void *hwnd, RawInput *r) {
    const Device *d = &devices[r->type];
    if (!d->page) return 1;
    r->size = r->type ? 40 : 48;
    r->device = 0x10400 + r->type;
    records[made % RECORDS] = *r;
    w3_PostMessageW(d->hwnd ? (void *)d->hwnd : hwnd, WM_INPUT, 0, HANDLE_BASE + made++);
    return (d->flags & RIDEV_NOLEGACY) != RIDEV_NOLEGACY;
}

static void hold(u32 vk, int down) {
    held[vk] = (u8)down;
    if (down) pressed[vk] = 1;
}

s16 w3_GetAsyncKeyState(s32 key) {
    if (key < 0 || key > 255) return 0;
    pthread_mutex_lock(&lock);
    s16 r = (s16)((held[key] ? 0x8000 : 0) | pressed[key]);
    pressed[key] = 0;
    pthread_mutex_unlock(&lock);
    return r;
}

// ---- the keyboard. Scan code of each key code of macOS (kVK_...); 0: no such key on a PC
static const u16 scan_of[128] = {
    0x1E, 0x1F, 0x20, 0x21, 0x23, 0x22, 0x2C, 0x2D, 0x2E, 0x2F, 0x56, 0x30, 0x10, 0x11, 0x12, 0x13,  // A S D F H G Z X C V § B Q W E R
    0x15, 0x14, 0x02, 0x03, 0x04, 0x05, 0x07, 0x06, 0x0D, 0x0A, 0x08, 0x0C, 0x09, 0x0B, 0x1B, 0x18,  // Y T 1 2 3 4 6 5 = 9 7 - 8 0 ] O
    0x16, 0x1A, 0x17, 0x19, 0x1C, 0x26, 0x24, 0x28, 0x25, 0x27, 0x2B, 0x33, 0x35, 0x31, 0x32, 0x34,  // U [ I P return L J ' K ; \ , / N M .
    0x0F, 0x39, 0x29, 0x0E, 0, 0x01, E0 | 0x38, 0x38, 0x2A, 0x3A, 0x38, 0x1D, 0x36, E0 | 0x38, E0 | 0x1D, 0,  // tab space ` backspace - esc, modifiers
    [0x41] = 0x53, [0x43] = 0x37, [0x45] = 0x4E, [0x47] = 0x45, [0x4B] = E0 | 0x35, [0x4C] = E0 | 0x1C, [0x4E] = 0x4A,
    [0x52] = 0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, [0x5B] = 0x48, 0x49,                      // the digits of the keypad
    [0x60] = 0x3F, 0x40, 0x41, 0x3D, 0x42, 0x43, [0x67] = 0x57, [0x69] = E0 | 0x37, [0x6B] = 0x46, [0x6D] = 0x44, [0x6F] = 0x58,
    [0x72] = E0 | 0x52, E0 | 0x47, E0 | 0x49, E0 | 0x53, 0x3E, E0 | 0x4F, 0x3C, E0 | 0x51, 0x3B, E0 | 0x4B, E0 | 0x4D, E0 | 0x50, E0 | 0x48};

// The US layout: virtual key of each scan code
static const u8 keys[0x59] = {0, 0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, 8, 9,
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, 0x0D, 0x11, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0,
    0x10, 0xDC, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', 0xBC, 0xBE, 0xBF, 0x10, 0x6A, 0x12, 0x20, 0x14,
    0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x24, 0x26, 0x21, 0x6D, 0x25, 0x0C, 0x27, 0x6B, 0x23, 0x28, 0x22, 0x2D, 0x2E,
    0x2C, 0, 0xE2, 0x7A, 0x7B};

static u32 key_of(u32 scan) {
    switch (scan) {
    case E0 | 0x5B: return 0x5B;  // the Windows keys
    case E0 | 0x5C: return 0x5C;
    case E0 | 0x35: return 0x6F;  // keypad /
    case E0 | 0x37: return 0x2C;  // print screen
    }
    static const u8 pad[] = {0x67, 0x68, 0x69, 0, 0x64, 0x65, 0x66, 0, 0x61, 0x62, 0x63, 0x60, 0x6E};
    if (scan >= 0x47 && scan <= 0x53 && pad[scan - 0x47]) return pad[scan - 0x47];  // Num Lock is on: a Mac has none
    return keys[scan & 0xFF];
}

// down: 1, 0 up, 2 an automatic repeat
static void key(void *hwnd, u32 scan, int down, int old) {
    u32 vk = key_of(scan), side = scan == 0x2A ? 0xA0 : scan == 0x36 ? 0xA1 : scan == 0x1D ? 0xA2 : scan == (E0 | 0x1D) ? 0xA3
        : scan == 0x38 ? 0xA4 : scan == (E0 | 0x38) ? 0xA5 : vk, pair = side ^ 1;
    if (!down && !is_down[scan]) return;      // pressed before this window had the focus
    int was = is_down[scan], alt = held[0x12] && !held[0x11];
    if (down != 2) {
        is_down[scan] = (u8)down;
        hold(side, down);
        if (side != vk) hold(vk, down || held[pair]);
    }
    if (vk == 0x12) alt = !held[0x11];        // its own messages are WM_SYSKEY too
    u32 msg = (alt || vk == 0x79 ? WM_SYSKEYDOWN : WM_KEYDOWN) + !down;
    RawInput r = {.type = 1, .key = {.make = (u16)(scan & 0xFF), .flags = (u16)(!down | (scan & E0 ? 2 : 0)), .vkey = (u16)vk, .message = msg}};
    if (raw(hwnd, &r) && old)
        w3_PostMessageW(hwnd, msg, vk, 1 | (scan & 0x1FF) << 16 | (u64)(alt && held[0x12]) << 29 | (u64)(was != 0) << 30 | (u64)!down << 31);
}

void w3_input_key(void *hwnd, u32 code, int down) {
    u32 scan = code < 128 ? scan_of[code] : 0;
    if (!scan) return;
    pthread_mutex_lock(&lock);
    key(hwnd, scan, down, 1);
    pthread_mutex_unlock(&lock);
}

// ---- the mouse. x, y: pixels of the screen
static const struct { u8 vk; u16 flag, msg, x; } buttons[5] = {
    {1, 0x01, WM_LBUTTONDOWN, 0}, {2, 0x04, WM_RBUTTONDOWN, 0}, {4, 0x10, WM_MBUTTONDOWN, 0}, {5, 0x40, WM_XBUTTONDOWN, 1}, {6, 0x100, WM_XBUTTONDOWN, 2}};

static u64 mouse_keys(void) {  // MK_...
    return held[1] | held[2] << 1 | held[0x10] << 2 | held[0x11] << 3 | held[4] << 4 | held[5] << 5 | held[6] << 6;
}
static u64 pair(int a, int b) { return (u16)a | (u64)(u16)b << 16; }

// The window an event of the pointer is for, with the place in it: the one with the capture, or hwnd when the
// pointer is in its client area. 0: on the title bar or outside, which is the system's.
static void *under(void *hwnd, int x, int y, u64 *place) {
    void *c = __atomic_load_n(&capture, __ATOMIC_RELAXED), *w = c ? c : hwnd;
    POINT p = {x, y};
    RECT rc;
    if (!w3_ScreenToClient(w, &p) || !w3_GetClientRect(w, &rc)) return 0;
    *place = pair(p.x, p.y);
    return c || (p.x >= 0 && p.y >= 0 && p.x < rc.right && p.y < rc.bottom) ? w : 0;
}

void w3_input_move(void *hwnd, int dx, int dy, int x, int y) {
    u64 place;
    w3win_pointer_to_game(&x, &y);
    void *w = under(hwnd, x, y, &place);
    pthread_mutex_lock(&lock);
    RawInput r = {.mouse = {.x = dx, .y = dy}};
    if (((dx | dy) == 0 || raw(hwnd, &r)) && w) w3_PostMessageW(w, WM_MOUSEMOVE, mouse_keys(), place);
    pthread_mutex_unlock(&lock);
}

void w3_input_button(void *hwnd, u32 button, int down, int x, int y) {
    if (button >= 5) return;
    u64 place = 0;
    w3win_pointer_to_game(&x, &y);
    void *w = under(hwnd, x, y, &place);
    pthread_mutex_lock(&lock);
    u32 vk = buttons[button].vk;
    if (down ? w != 0 : held[vk]) {           // up: also outside, when it went down inside
        hold(vk, down);
        RawInput r = {.mouse = {.buttons = (u16)(buttons[button].flag << !down)}};
        if (raw(hwnd, &r) && w) w3_PostMessageW(w, buttons[button].msg + !down, mouse_keys() | (u64)buttons[button].x << 16, place);
    }
    pthread_mutex_unlock(&lock);
}

// notches: of the wheel, positive away from the user
void w3_input_wheel(void *hwnd, int notches, int x, int y) {
    u64 place;
    w3win_pointer_to_game(&x, &y);
    void *w = under(hwnd, x, y, &place);
    if (!w || !notches) return;
    pthread_mutex_lock(&lock);
    RawInput r = {.mouse = {.buttons = 0x400, .data = (u16)(120 * notches)}};
    if (raw(hwnd, &r)) w3_PostMessageW(w, WM_MOUSEWHEEL, mouse_keys() | (u64)(u16)(120 * notches) << 16, pair(x, y));
    pthread_mutex_unlock(&lock);
}

// The window loses the keyboard: what is held goes up, or the game would walk on until the key is pressed again.
// Windows sends nothing here, but macOS switches programs with a key that is held.
void w3_input_release(void *hwnd) {
    pthread_mutex_lock(&lock);
    for (u32 s = 1; s < 0x200; s++) if (is_down[s]) key(hwnd, s, 0, 0);
    for (u32 b = 0; b < 5; b++) {
        if (!held[buttons[b].vk]) continue;
        hold(buttons[b].vk, 0);
        RawInput r = {.mouse = {.buttons = (u16)(buttons[b].flag << 1)}};
        raw(hwnd, &r);
    }
    memset(held, 0, sizeof held);
    pthread_mutex_unlock(&lock);
}

// ---- the pointer
s32 w3_GetCursorPos(POINT *p) { int x, y; w3_appkit_pointer(&x, &y); w3win_pointer_to_game(&x, &y); p->x = x; p->y = y; return TRUE; }
s32 w3_SetCursorPos(s32 x, s32 y) { w3win_pointer_from_game(&x, &y); w3_appkit_move_pointer(x, y); return TRUE; }
s32 w3_ClipCursor(const RECT *r) {
    if (!r) { w3_appkit_clip(0, 0, 0, 0, 0); return TRUE; }
    int left = r->left, top = r->top, right = r->right, bottom = r->bottom;
    w3win_pointer_from_game(&left, &top);
    w3win_pointer_from_game(&right, &bottom);
    w3_appkit_clip(1, left, top, right, bottom);
    return TRUE;
}
s32 w3_ShowCursor(s32 show) {
    static s32 count;
    s32 now = __atomic_add_fetch(&count, show ? 1 : -1, __ATOMIC_RELAXED);
    if (now == (show ? 0 : -1)) w3_appkit_show_pointer(show != 0);
    return now;
}
void *w3_SetCapture(void *hwnd) { return __atomic_exchange_n(&capture, hwnd, __ATOMIC_RELAXED); }
s32 w3_ReleaseCapture(void) { __atomic_store_n(&capture, (void *)0, __ATOMIC_RELAXED); return TRUE; }
s32 w3_TrackMouseEvent(void *t) { (void)t; return TRUE; }
s32 w3_GetPointerType(u32 id, u32 *type) { (void)id; (void)type; w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
s32 w3_GetPointerInfo(u32 id, void *info) { (void)id; (void)info; w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }

s32 w3_GetKeyboardLayoutNameA(char *out) { strcpy(out, "00000409"); return TRUE; }  // US
u32 w3_MapVirtualKeyA(u32 code, u32 how) {
    if (how == 1 || how == 3) {  // scan code -> key; 3 tells left from right
        if (how == 3) switch (code) { case 0x2A: return 0xA0; case 0x36: return 0xA1; case 0x1D: return 0xA2; case 0x38: return 0xA4; }
        return code < sizeof keys ? keys[code] : 0;
    }
    if (how == 2) return code >= 'A' && code <= 'Z' ? code : code >= '0' && code <= '9' ? code : code == 0x20 ? ' ' : 0;
    u32 k = code == 0xA0 || code == 0xA1 ? 0x10 : code == 0xA2 || code == 0xA3 ? 0x11 : code == 0xA4 || code == 0xA5 ? 0x12 : code;
    if (code == 0xA1) return 0x36;
    if (k >= 0x60 && k <= 0x69) { static const u8 pad[] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49}; return pad[k - 0x60]; }
    if (k == 0x6E) return 0x53;
    if (k == 0x6F) return 0x35;
    if (k) for (u32 i = 0; i < sizeof keys; i++) if (keys[i] == k) return i;
    return 0;
}
