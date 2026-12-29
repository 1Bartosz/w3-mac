// The rest of user32 and gdi32: message boxes, the display mode, icons and cursors, the clipboard, and
// what comes with a desktop and changes nothing here.
#include "w3win.h"

void w3_appkit_screen(int *w, int *h);
int w3_appkit_refresh(void);

// ---- message boxes: the text goes to the log, the answer is the default button
static s32 box(const char *text, const char *caption, u32 type) {
    static const u8 buttons[7][3] = {{1}, {1, 2}, {3, 4, 5}, {6, 7, 2}, {6, 7}, {4, 2}, {2, 10, 11}};  // MB_OK .. MB_CANCELTRYCONTINUE
    u32 kind = type & 0xF, k = type >> 8 & 3;
    s32 r = kind < 7 ? buttons[kind][k < 3 ? k : 0] : 1;
    if (!r) r = 1;
    fprintf(stderr, "[RED] message box \"%s\": %s (answered %d)\n", caption ? caption : "", text ? text : "", r);
    return r;
}
s32 w3_MessageBoxA(HWND w, const char *text, const char *caption, u32 type) { (void)w; return box(text, caption, type); }
s32 w3_MessageBoxW(HWND w, const WCHAR *text, const WCHAR *caption, u32 type) {
    (void)w;
    char t[2048] = "", c[256] = "";
    if (text) w3_utf16_to_utf8(t, sizeof t, text, w3_wcslen(text));
    if (caption) w3_utf16_to_utf8(c, sizeof c, caption, w3_wcslen(caption));
    return box(t, c, type);
}

// ---- the display: one, in the mode it has. The modes to choose from come from DXGI.
s32 w3_EnumDisplaySettingsA(const char *device, u32 mode, void *out) {
    (void)device;
    if (mode != 0 && mode < 0xFFFFFFFEu) return FALSE;  // ENUM_CURRENT_SETTINGS -1, ENUM_REGISTRY_SETTINGS -2
    u64 p = (u64)out;  // DEVMODEA, 156 bytes
    int w, h;
    w3_appkit_screen(&w, &h);
    memset(out, 0, 156);
    strcpy((char *)out, "cdd");
    Q16(p + 32, 0x401); Q16(p + 34, 0x401); Q16(p + 36, 156);
    Q32(p + 40, 0x20 | 0x80 | 0x40000 | 0x80000 | 0x100000 | 0x400000);  // POSITION, ORIENTATION, BITSPERPEL, PELSWIDTH, PELSHEIGHT, FREQUENCY
    Q32(p + 104, 32); Q32(p + 108, (u32)w); Q32(p + 112, (u32)h);
    Q32(p + 120, (u32)w3_appkit_refresh());
    return TRUE;
}
void w3_DisableProcessWindowsGhosting(void) {}
s32 w3_SetProcessDPIAware(void) { return TRUE; }
s32 w3_IsProcessDPIAware(void) { return TRUE; }  // sizes are pixels everywhere in w3win

// ---- painting: the swap chain draws the whole window
s32 w3_GetClientRect(void *hwnd, RECT *);
HDC w3_BeginPaint(void *hwnd, void *paint) {  // PAINTSTRUCT, 72 bytes: hdc, erase, rcPaint
    memset(paint, 0, 72);
    Q64((u64)paint, 0x10021);
    w3_GetClientRect(hwnd, (RECT *)((u8 *)paint + 12));
    return 0x10021;
}
s32 w3_EndPaint(void *hwnd, const void *paint) { (void)hwnd; (void)paint; return TRUE; }
s32 w3_FillRect(HDC dc, const RECT *r, HBRUSH b) { (void)dc; (void)r; (void)b; return 1; }
s32 w3_InvalidateRect(void *hwnd, const RECT *r, s32 erase) { (void)hwnd; (void)r; (void)erase; return TRUE; }
s32 w3_ValidateRect(void *hwnd, const RECT *r) { (void)hwnd; (void)r; return TRUE; }
s32 w3_UpdateWindow(void *hwnd) { (void)hwnd; return TRUE; }
HGDIOBJ w3_GetStockObject(s32 i) { return 0x10100 + (u64)(i & 0xFF); }
s32 w3_SetBkMode(HDC dc, s32 mode) { (void)dc; (void)mode; return 2; }  // OPAQUE, the mode before
u32 w3_SetTextColor(HDC dc, u32 color) { (void)dc; (void)color; return 0; }

// ---- icons and cursors: handles that are not 0; the cursor is the arrow of the system
#define AN_IMAGE 0x10200
HICON w3_LoadIconA(HINSTANCE m, const char *name) { (void)m; (void)name; return AN_IMAGE; }
HCURSOR w3_LoadCursorA(HINSTANCE m, const char *name) { (void)m; (void)name; return AN_IMAGE + 1; }
HANDLE w3_LoadImageA(HINSTANCE m, const char *name, u32 type, s32 cx, s32 cy, u32 flags) { (void)m; (void)name; (void)type; (void)cx; (void)cy; (void)flags; return AN_IMAGE + 2; }
static HCURSOR cursor = AN_IMAGE + 1;
HCURSOR w3_SetCursor(HCURSOR c) { return __atomic_exchange_n(&cursor, c, __ATOMIC_RELAXED); }

// ---- the clipboard: empty
s32 w3_OpenClipboard(void *hwnd) { (void)hwnd; return TRUE; }
s32 w3_CloseClipboard(void) { return TRUE; }
s32 w3_EmptyClipboard(void) { return TRUE; }
s32 w3_IsClipboardFormatAvailable(u32 f) { (void)f; return FALSE; }
HANDLE w3_GetClipboardData(u32 f) { (void)f; w3_SetLastError(ERROR_INVALID_HANDLE); return 0; }
HANDLE w3_SetClipboardData(u32 f, HANDLE h) { (void)f; return h; }
u32 w3_RegisterClipboardFormatA(const char *name) {  // the same number for the same name, 0xC000..0xFFFF
    u32 h = 2166136261u;
    for (; *name; name++) h = (h ^ (u8)(*name >= 'A' && *name <= 'Z' ? *name | 32 : *name)) * 16777619u;
    return 0xC000 | (h & 0x3FFF);
}

HANDLE w3_RegisterDeviceNotificationW(HANDLE to, void *filter, u32 flags) { (void)to; (void)filter; (void)flags; return 0x10300; }
s32 w3_UnregisterDeviceNotification(HANDLE h) { (void)h; return TRUE; }
