// What a window answers about itself: its rectangles, text, class and the words the game keeps in it; and the numbers of
// the desktop it stands on.
#include "window.h"

s32 w3_GetClientRect(void *hwnd, RECT *rc) {
    Window *w = win_get(hwnd);
    if (!w) {
        w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    int x, y, cx, cy;
    win_client_rect(w, &x, &y, &cx, &cy);
    win_put(w);
    if (!rc) return FALSE;
    rc->left = rc->top = 0;
    rc->right = cx;
    rc->bottom = cy;
    return TRUE;
}

s32 w3_GetWindowRect(void *hwnd, RECT *rc) {
    Window *w = win_get(hwnd);
    if (!w) {
        w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    if (rc) {
        rc->left = w->x;
        rc->top = w->y;
        rc->right = w->x + w->w;
        rc->bottom = w->y + w->h;
    }
    win_put(w);
    return rc != 0;
}

s32 w3_ClientToScreen(void *hwnd, POINT *p) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return FALSE; }
    int x, y, cx, cy;
    win_client_rect(w, &x, &y, &cx, &cy);
    p->x += x; p->y += y;
    win_put(w);
    return TRUE;
}
s32 w3_ScreenToClient(void *hwnd, POINT *p) {
    POINT o = {0, 0};
    if (!w3_ClientToScreen(hwnd, &o)) return FALSE;
    p->x -= o.x; p->y -= o.y;
    return TRUE;
}
s32 w3_IsIconic(void *hwnd) { (void)hwnd; return FALSE; }

void *w3_GetDesktopWindow(void) {
    return (void *)(ULONG_PTR)0x10010;              // a constant that is no window of ours
}

s32 w3_GetSystemMetrics(s32 idx) {
    int sw, sh;
    switch (idx) {
    case 0: w3_appkit_screen(&sw, &sh); return sw;   // SM_CXSCREEN
    case 1: w3_appkit_screen(&sw, &sh); return sh;   // SM_CYSCREEN
    case 4: return 23;                                // SM_CYCAPTION
    case 5: case 6: return 1;                         // SM_CXBORDER, SM_CYBORDER
    case 7: case 8: return 3;                         // SM_CXFIXEDFRAME, SM_CYFIXEDFRAME
    case 15: return 20;                               // SM_CYMENU
    case 23: return 0;                                // SM_SWAPBUTTON: buttons not swapped
    case 32: case 33: return 4;                       // SM_CXSIZEFRAME, SM_CYSIZEFRAME
    case 76: case 77: return 0;                       // SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN
    case 78: w3_appkit_screen(&sw, &sh); return sw;  // SM_CXVIRTUALSCREEN: one display
    case 79: w3_appkit_screen(&sw, &sh); return sh;  // SM_CYVIRTUALSCREEN
    case 80: return 1;                                // SM_CMONITORS
    case 81: return 1;                                // SM_SAMEDISPLAYFORMAT
    case 92: return 4;                                // SM_CXPADDEDBORDER
    case 0x1000: return 0;                            // SM_REMOTESESSION
    default: w3win_red("GetSystemMetrics index %d", idx); return 0;
    }
}

// ---- what a window knows
static s64 window_long(void *hwnd, s32 index, int set, s64 value) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    s64 old = 0;
    w3_SetLastError(0);
    switch (index) {
    case -4: old = (s64)w->wndproc; if (set) w->wndproc = (u64)value; break;       // GWLP_WNDPROC
    case -6: old = (s64)w->inst; if (set) w->inst = (u64)value; break;             // GWLP_HINSTANCE
    case -8: case -12: break;                                                       // GWLP_HWNDPARENT, GWLP_ID
    case -16: old = (s64)w->style; if (set) w->style = (u32)value; break;          // GWL_STYLE: drawn at SWP_FRAMECHANGED
    case -20: old = (s64)w->exstyle; if (set) w->exstyle = (u32)value; break;      // GWL_EXSTYLE
    case -21: old = (s64)w->user; if (set) w->user = (u64)value; break;            // GWLP_USERDATA
    default:
        if (w->dialog && !index) { old = w->result; if (set) w->result = value; }  // DWLP_MSGRESULT
        else if (index >= 0 && w->extra && index + 8 <= w->cls->extra_wnd) {
            memcpy(&old, w->extra + index, 8);
            if (set) memcpy(w->extra + index, &value, 8);
        } else w3_SetLastError(1413);                                               // ERROR_INVALID_INDEX
    }
    win_put(w);
    return old;
}
s64 w3_GetWindowLongPtrA(void *h, s32 i) { return window_long(h, i, 0, 0); }
s64 w3_GetWindowLongPtrW(void *h, s32 i) { return window_long(h, i, 0, 0); }
s64 w3_SetWindowLongPtrA(void *h, s32 i, s64 v) { return window_long(h, i, 1, v); }
s64 w3_SetWindowLongPtrW(void *h, s32 i, s64 v) { return window_long(h, i, 1, v); }

s32 w3_SetWindowTextA(void *hwnd, const char *text) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return FALSE; }
    WCHAR *t = w3win_wide(text ? text : "");
    if (w->nswindow) w3_appkit_set_title(w->nswindow, t);  // before another thread can replace t and free it
    pthread_mutex_lock(&win_lock);
    WCHAR *old = w->title;
    w->title = t;
    pthread_mutex_unlock(&win_lock);
    free(old);
    win_put(w);
    return TRUE;
}
static s32 text_of(const WCHAR *t, char *out, s32 size) {
    if (size <= 0) return 0;
    return (s32)w3_utf16_to_utf8(out, (size_t)size, t ? t : u"", t ? w3_wcslen(t) : 0);
}
s32 w3_GetWindowTextA(void *hwnd, char *out, s32 size) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    pthread_mutex_lock(&win_lock);
    s32 n = text_of(w->title, out, size);
    pthread_mutex_unlock(&win_lock);
    win_put(w);
    return n;
}
s32 w3_GetWindowTextLengthA(void *hwnd) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    pthread_mutex_lock(&win_lock);
    s32 n = w->title ? (s32)w3_utf16_to_utf8(0, 0, w->title, w3_wcslen(w->title)) : 0;
    pthread_mutex_unlock(&win_lock);
    win_put(w);
    return n;
}
s32 w3_GetClassNameA(void *hwnd, char *out, s32 size) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    s32 n = text_of(w->cls ? w->cls->name : u"#32770", out, size);
    win_put(w);
    return n;
}
s32 w3_EnableWindow(void *hwnd, s32 on) { (void)hwnd; (void)on; return FALSE; }
