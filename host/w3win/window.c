// user32 windowing: the classes, the windows and their place on the screen. The messages are in messages.c,
// what a window answers about itself in window_info.c, the lock that guards it all is described in window.h.
//
// Sizes are in pixels and follow Windows 10/11 at 96 DPI: WS_THICKFRAME has an 8 px frame
// (SM_CXSIZEFRAME 4 + SM_CXPADDEDBORDER 4), a fixed frame 3 px, a thin border 1 px, the caption
// 23 px and a menu bar 20 px. GetWindowRect is the outer rectangle, GetClientRect the inside of it.
// window_appkit.m turns the client rectangle into an NSWindow content rectangle.
//
// A window is kept alive by references while a call into it runs; DestroyWindow takes it off the
// list, sends WM_DESTROY and WM_NCDESTROY, closes its NSWindow, and the last reference frees it.
#include "window.h"
#include <math.h>

pthread_mutex_t win_lock = PTHREAD_MUTEX_INITIALIZER;   // window.h says what it guards
static WinClass *classes;
static Window *windows;
static u16 next_atom = 0xc000;

// ---- classes and windows
static int wcscmp16(const WCHAR *a, const WCHAR *b) {
    while (*a == *b && *a) a++, b++;
    return *a < *b ? -1 : *a > *b;
}

static WCHAR *wcopy(const WCHAR *s) {
    if (!s) return 0;
    size_t n = w3_wcslen(s);
    WCHAR *o = malloc((n + 1) * sizeof(WCHAR));
    memcpy(o, s, (n + 1) * sizeof(WCHAR));
    return o;
}

static WinClass *class_by_name(const WCHAR *name) {
    for (WinClass *c = classes; c; c = c->next)
        if (!wcscmp16(c->name, name)) return c;
    return 0;
}

static WinClass *class_by_atom(u16 atom) {
    for (WinClass *c = classes; c; c = c->next)
        if (c->atom == atom) return c;
    return 0;
}

// A reference to the live window with this handle, or 0; give it back with win_put.
Window *win_get(void *h) {
    pthread_mutex_lock(&win_lock);
    Window *w = windows;
    while (w && w->hwnd != h) w = w->next;
    if (w) w->refs++;
    pthread_mutex_unlock(&win_lock);
    return w;
}

void win_put(Window *w) {
    pthread_mutex_lock(&win_lock);
    int last = --w->refs == 0;
    pthread_mutex_unlock(&win_lock);
    if (!last) return;
    free(w->title);
    free(w->extra);
    free(w);
}

// Frame widths around the client area, as AdjustWindowRect gives them on Windows 10/11 at 96 DPI.
static void frame(u32 style, int menu, int *l, int *t, int *r, int *b) {
    int side = style & WS_THICKFRAME ? 8 : (style & WS_CAPTION) == WS_CAPTION || style & WS_DLGFRAME ? 3 : style & WS_BORDER ? 1 : 0;
    *l = *r = *b = side;
    *t = side + ((style & WS_CAPTION) == WS_CAPTION ? 23 : 0) + (menu ? 20 : 0);
}

void win_client_rect(const Window *w, int *x, int *y, int *cx, int *cy) {
    int l, t, r, b;
    frame(w->style, w->menu, &l, &t, &r, &b);
    *x = w->x + l;
    *y = w->y + t;
    *cx = w->w - l - r > 0 ? w->w - l - r : 0;
    *cy = w->h - t - b > 0 ? w->h - t - b : 0;
}

static void *focus;  // the window with the keyboard focus
void win_drop_focus(void *hwnd) { __atomic_compare_exchange_n(&focus, &hwnd, (void *)0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); }

u16 w3_RegisterClassExW(WNDCLASSEXW *wc) {
    if (!wc || wc->cbSize != sizeof(WNDCLASSEXW) || !wc->lpszClassName) {
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if ((ULONG_PTR)wc->lpszClassName <= 0xffff) {
        w3win_red("RegisterClassExW with an atom for a name");
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    pthread_mutex_lock(&win_lock);
    if (class_by_name(wc->lpszClassName)) {
        pthread_mutex_unlock(&win_lock);
        w3_SetLastError(ERROR_CLASS_ALREADY_EXISTS);
        return 0;
    }
    WinClass *c = calloc(1, sizeof *c);
    c->atom = ++next_atom;
    c->name = wcopy(wc->lpszClassName);
    c->wndproc = (u64)wc->lpfnWndProc;
    c->style = wc->style;
    c->extra_cls = wc->cbClsExtra;
    c->extra_wnd = wc->cbWndExtra;
    c->inst = wc->hInstance;
    c->next = classes;
    classes = c;
    u16 atom = c->atom;
    pthread_mutex_unlock(&win_lock);
    return atom;
}

u16 w3_RegisterClassW(WNDCLASSW *wc) {
    if (!wc || !wc->lpszClassName) {
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WNDCLASSEXW ex = {0};
    ex.cbSize = sizeof ex;
    ex.style = wc->style;
    ex.lpfnWndProc = wc->lpfnWndProc;
    ex.cbClsExtra = wc->cbClsExtra;
    ex.cbWndExtra = wc->cbWndExtra;
    ex.hInstance = wc->hInstance;
    ex.hIcon = wc->hIcon;
    ex.hCursor = wc->hCursor;
    ex.hbrBackground = wc->hbrBackground;
    ex.lpszMenuName = wc->lpszMenuName;
    ex.lpszClassName = wc->lpszClassName;
    return w3_RegisterClassExW(&ex);
}

// Takes the window off the list and sends the last messages; the caller holds a reference.
// A window whose WM_NCCREATE failed gets only WM_NCDESTROY, as on Windows.
static void destroy(Window *w, int created) {
    pthread_mutex_lock(&win_lock);
    int first = !w->dead;
    if (first) {
        w->dead = 1;
        for (Window **pp = &windows; *pp; pp = &(*pp)->next)
            if (*pp == w) { *pp = w->next; break; }
    }
    pthread_mutex_unlock(&win_lock);
    if (!first) return;
    win_drop_focus(w->hwnd);
    if (created) win_proc(w, WM_DESTROY, 0, 0);
    win_proc(w, WM_NCDESTROY, 0, 0);
    if (w->nswindow) w3_appkit_close_window(w->nswindow);
    w->nswindow = 0;
    win_put(w);   // the list's reference
}

void *w3_CreateWindowExW(u32 exstyle, void *class_name, void *window_name, u32 style, s32 x, s32 y, s32 cx, s32 cy, void *parent,
                        void *menu, void *inst, void *param) {
    pthread_mutex_lock(&win_lock);
    WinClass *cls = (ULONG_PTR)class_name <= 0xffff ? class_by_atom((u16)(ULONG_PTR)class_name) : class_by_name(class_name);
    pthread_mutex_unlock(&win_lock);
    if (!cls) {
        w3_SetLastError(ERROR_CLASS_DOES_NOT_EXIST);
        return 0;
    }
    if (parent && parent != (void *)-3) w3win_red("CreateWindowExW with a parent window: child windows are not done");
    int sw, sh;
    w3_appkit_screen(&sw, &sh);
    // CW_USEDEFAULT: in x it makes Windows ignore y; in cx it ignores cy. The default places and
    // sizes the window inside the screen, as the cascading position of Windows does.
    if (x == CW_USEDEFAULT) x = y = 26;
    if (cx == CW_USEDEFAULT) { cx = sw * 3 / 4; cy = sh * 3 / 4; }
    Window *w = calloc(1, sizeof *w);
    w->hwnd = w;
    w->cls = cls;
    w->title = wcopy((const WCHAR *)window_name);
    w->x = x;
    w->y = y;
    w->w = cx > 0 ? cx : 0;
    w->h = cy > 0 ? cy : 0;
    w->style = style;
    w->exstyle = exstyle;
    w->menu = menu != 0;
    w->wndproc = cls->wndproc;
    w->inst = inst ? (u64)inst : cls->inst;
    if (cls->extra_wnd > 0) w->extra = calloc(1, (size_t)cls->extra_wnd);
    w->owner = queue_mine();
    w->refs = 2;                                   // the list's and this call's
    pthread_mutex_lock(&win_lock);
    w->next = windows;
    windows = w;
    pthread_mutex_unlock(&win_lock);

    // CREATESTRUCTW, readable by the game: its address is a host address like any other
    CREATESTRUCTW cs = {.lpCreateParams = param, .hInstance = (HINSTANCE)inst, .hMenu = (HMENU)menu, .hwndParent = (HWND)parent,
                        .cy = w->h, .cx = w->w, .y = w->y, .x = w->x, .style = (LONG)style,
                        .lpszName = window_name, .lpszClass = class_name, .dwExStyle = exstyle};
    void *ok = w->hwnd;
    if (!win_proc(w, WM_NCCREATE, 0, (u64)&cs)) {
        destroy(w, 0);
        ok = 0;
    } else if ((s64)win_proc(w, WM_CREATE, 0, (u64)&cs) == -1) {
        destroy(w, 1);
        ok = 0;
    } else {
        if ((style & WS_CAPTION) == WS_CAPTION) {   // DWM draws its frame
            MSG m = {.hwnd = (HWND)(ULONG_PTR)w->hwnd, .message = WM_DWMNCRENDERINGCHANGED, .wParam = 1};
            queue_post(w->owner, &m);
        }
        if (style & WS_VISIBLE) w3_ShowWindow(w->hwnd, 1);
    }
    win_put(w);
    w3_SetLastError(0);
    return ok;
}

s32 w3_DestroyWindow(void *hwnd) {
    Window *w = win_get(hwnd);
    if (!w) {
        w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    destroy(w, 1);
    win_put(w);
    return TRUE;
}

static void make_nswindow(Window *w) {
    if (w->nswindow || w->dialog) return;
    int x, y, cx, cy;
    win_client_rect(w, &x, &y, &cx, &cy);
    pthread_mutex_lock(&win_lock);
    WCHAR *title = wcopy(w->title);
    pthread_mutex_unlock(&win_lock);
    void *made = w3_appkit_create_window(w->hwnd, title, x, y, cx, cy, w->style);
    free(title);
    pthread_mutex_lock(&win_lock);
    if (!w->nswindow && !w->dead) { w->nswindow = made; made = 0; }
    pthread_mutex_unlock(&win_lock);
    if (made) w3_appkit_close_window(made);  // another thread was first, or the window is gone
}

// The NSView a swap chain draws in, made now when the window was not shown yet. It is never freed: the
// Metal layer in it may outlive the window.
void *w3win_view(void *hwnd) {
    Window *w = win_get(hwnd);
    if (!w) return 0;
    make_nswindow(w);
    void *view = w->nswindow ? w3_appkit_view(w->nswindow) : 0;
    win_put(w);
    return view;
}

// ---- a picture of another shape than its window. The borderless mode of the game is a window over the whole screen
// with a swap chain of the chosen resolution, and DXGI_SCALING_STRETCH: on Windows 1920x1080 is stretched over a 16:10
// screen. Here it keeps its shape, with black bars. The game goes on thinking that the picture fills the window, so
// the pointer is moved between the two: its place in the picture is what the game takes for its place in the window.
void w3win_picture(void *hwnd, int w, int h) {
    Window *win = win_get(hwnd);
    if (!win) return;
    pthread_mutex_lock(&win_lock);
    win->pw = w;
    win->ph = h;
    pthread_mutex_unlock(&win_lock);
    if (win->nswindow) w3_appkit_keep_shape(win->nswindow);
    win_put(win);
}

// With the lock held: where the picture of w is on the screen, or 0 when it has the shape of the client area c
static int bars(const Window *w, int c[4], int p[4]) {
    win_client_rect(w, &c[0], &c[1], &c[2], &c[3]);
    if (w->pw <= 0 || w->ph <= 0 || c[2] <= 0 || c[3] <= 0) return 0;
    s64 a = (s64)c[2] * w->ph, b = (s64)c[3] * w->pw;
    p[2] = a > b ? (int)(b / w->ph) : c[2];
    p[3] = a < b ? (int)(a / w->pw) : c[3];
    p[0] = c[0] + (c[2] - p[2]) / 2;
    p[1] = c[1] + (c[3] - p[3]) / 2;
    return p[2] > 0 && p[3] > 0 && (p[2] != c[2] || p[3] != c[3]);
}
static int rescale(int at, int from, int from_size, int to, int to_size) {
    double x = round((at - from) * (double)to_size / from_size);
    return to + (int)(x < 0 ? 0 : x > to_size ? to_size : x);  // to_size: the right and bottom edge of a rectangle
}
// A place on the screen, in pixels: to what the game takes it for, and back. Outside of the window nothing changes.
static void convert(int *x, int *y, int back) {
    int c[4], p[4];
    pthread_mutex_lock(&win_lock);
    for (Window *w = windows; w; w = w->next) {
        if (!(w->style & WS_VISIBLE) || !bars(w, c, p) || *x < c[0] || *y < c[1] || *x > c[0] + c[2] || *y > c[1] + c[3]) continue;
        const int *from = back ? c : p, *to = back ? p : c;
        int inside = *x < c[0] + c[2] && *y < c[1] + c[3];
        *x = rescale(*x, from[0], from[2], to[0], to[2]);
        *y = rescale(*y, from[1], from[3], to[1], to[3]);
        if (inside && !back) {  // on a bar: the last pixel of the picture, still in the window
            if (*x >= c[0] + c[2]) *x = c[0] + c[2] - 1;
            if (*y >= c[1] + c[3]) *y = c[1] + c[3] - 1;
        }
        break;
    }
    pthread_mutex_unlock(&win_lock);
}
void w3win_pointer_to_game(int *x, int *y) { convert(x, y, 0); }
void w3win_pointer_from_game(int *x, int *y) { convert(x, y, 1); }

// The messages a window gets when it becomes the active one or stops being it
static void activate(Window *w, int on) {
    pthread_mutex_lock(&win_lock);
    int change = w->active != on;
    w->active = on;
    pthread_mutex_unlock(&win_lock);
    if (!change) return;
    win_send(w, WM_ACTIVATEAPP, (u64)on, 0);
    win_send(w, WM_NCACTIVATE, (u64)on, 0);
    win_send(w, WM_ACTIVATE, on ? 1 : 0, 0);  // WA_ACTIVE; DefWindowProc then sets the focus
    if (!on) { win_drop_focus(w->hwnd); win_send(w, WM_KILLFOCUS, 0, 0); }
}

s32 w3_ShowWindow(void *hwnd, s32 cmd) {
    Window *w = win_get(hwnd);
    if (!w) return FALSE;
    int was = (w->style & WS_VISIBLE) != 0, show = cmd != SW_HIDE;
    if (show) make_nswindow(w);
    if (was != show) win_send(w, WM_SHOWWINDOW, (u64)show, 0);
    if (show) w->style |= WS_VISIBLE; else w->style &= ~WS_VISIBLE;
    if (w->nswindow) w3_appkit_show_window(w->nswindow, show);
    if (!w->dialog) {
        if (show && cmd != 4 && cmd != 7 && cmd != 8) activate(w, 1);  // SHOWNOACTIVATE, SHOWMINNOACTIVE, SHOWNA
        if (!show) activate(w, 0);
        if (was != show && show) {
            int x, y, cx, cy;
            win_client_rect(w, &x, &y, &cx, &cy);
            win_send(w, WM_SIZE, 0, pair(cx, cy));  // the first time Windows tells the size that CREATESTRUCT had
            win_send(w, WM_MOVE, 0, pair(x, y));
        }
    }
    win_put(w);
    return was;                                    // the previous visibility, as on Windows
}

s32 w3_SetWindowPos(void *hwnd, void *after, s32 x, s32 y, s32 cx, s32 cy, u32 flags) {
    Window *w = win_get(hwnd);
    if (!w) {
        w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    WindowPos p = {(HWND)(ULONG_PTR)hwnd, (HWND)(ULONG_PTR)after, x, y, cx, cy, flags};
    if (flags & SWP_NOMOVE) { p.x = w->x; p.y = w->y; }
    if (flags & SWP_NOSIZE) { p.cx = w->w; p.cy = w->h; }
    if (!(flags & SWP_NOSENDCHANGING)) win_send(w, WM_WINDOWPOSCHANGING, 0, (u64)&p);  // the window may change it
    int moved = p.x != w->x || p.y != w->y, sized = p.cx != w->w || p.cy != w->h, frame_ = (p.flags & SWP_FRAMECHANGED) != 0;
    w->x = p.x;
    w->y = p.y;
    w->w = p.cx > 0 ? p.cx : 0;
    w->h = p.cy > 0 ? p.cy : 0;
    if (w->nswindow && (moved || sized || frame_)) {
        int ax, ay, acx, acy;
        win_client_rect(w, &ax, &ay, &acx, &acy);
        w3_appkit_set_frame(w->nswindow, ax, ay, acx, acy, w->style);
    }
    if (moved || sized || frame_) {
        p.flags = (p.flags & ~(u32)(SWP_NOMOVE | SWP_NOSIZE)) | (moved ? 0 : SWP_NOMOVE) | (sized || frame_ ? 0 : SWP_NOSIZE);
        win_send(w, WM_WINDOWPOSCHANGED, 0, (u64)&p);
    }
    if (flags & SWP_SHOWWINDOW) w3_ShowWindow(hwnd, flags & SWP_NOACTIVATE ? 8 : 5);
    if (flags & SWP_HIDEWINDOW) w3_ShowWindow(hwnd, SW_HIDE);
    win_put(w);
    return TRUE;
}

s32 w3_AdjustWindowRect(RECT *rc, u32 style, s32 menu) {
    if (!rc) return FALSE;
    int l, t, r, b;
    frame(style, menu, &l, &t, &r, &b);
    rc->left -= l;
    rc->top -= t;
    rc->right += r;
    rc->bottom += b;
    return TRUE;
}

// From window_appkit.m on the main thread: the user moved or resized the NSWindow, or the application
// became active or stopped being it. The messages are posted: the window's own thread is at work.
void w3_window_frame_changed(void *hwnd, int x, int y, int cx, int cy) {  // the client rectangle
    Window *w = win_get(hwnd);
    if (!w) return;
    int ox, oy, ocx, ocy;
    win_client_rect(w, &ox, &oy, &ocx, &ocy);
    w->x += x - ox; w->y += y - oy; w->w += cx - ocx; w->h += cy - ocy;
    if (x != ox || y != oy) w3_PostMessageW(hwnd, WM_MOVE, 0, pair(x, y));
    if (cx != ocx || cy != ocy) w3_PostMessageW(hwnd, WM_SIZE, 0, pair(cx, cy));
    win_put(w);
}

void w3_window_active(void *hwnd, int on) {
    Window *w = win_get(hwnd);
    if (!w) return;
    pthread_mutex_lock(&win_lock);
    int change = w->active != on;
    w->active = on;
    pthread_mutex_unlock(&win_lock);
    if (!on) w3_input_release(hwnd);  // first, while the game still takes input; also when ShowWindow did the rest
    if (change) {
        w3_PostMessageW(hwnd, WM_ACTIVATEAPP, (u64)on, 0);
        w3_PostMessageW(hwnd, WM_ACTIVATE, on ? 1 : 0, 0);
        if (!on) w3_PostMessageW(hwnd, WM_KILLFOCUS, 0, 0);
    }
    win_put(w);
}

void *w3_GetForegroundWindow(void) {
    pthread_mutex_lock(&win_lock);
    Window *w = windows;
    while (w && (!(w->style & WS_VISIBLE) || w->dialog || !w->active)) w = w->next;
    void *h = w ? w->hwnd : 0;
    pthread_mutex_unlock(&win_lock);
    return h;
}

// ---- the ANSI functions: window text is UTF-16 here, ANSI is UTF-8 (text.c)
u16 w3_RegisterClassExA(WNDCLASSEXW *wc) {  // WNDCLASSEXA has the same layout, with char * names
    if (!wc || !wc->lpszClassName || (ULONG_PTR)wc->lpszClassName <= 0xffff) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    WNDCLASSEXW ex = *wc;
    WCHAR *name = w3win_wide((const char *)wc->lpszClassName);
    ex.lpszClassName = name;
    u16 atom = w3_RegisterClassExW(&ex);
    free(name);
    return atom;
}

u16 w3_RegisterClassA(WNDCLASSW *wc) {
    if (!wc || !wc->lpszClassName || (ULONG_PTR)wc->lpszClassName <= 0xffff) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    WNDCLASSW c = *wc;
    WCHAR *name = w3win_wide((const char *)wc->lpszClassName);
    c.lpszClassName = name;
    u16 atom = w3_RegisterClassW(&c);
    free(name);
    return atom;
}

s32 w3_UnregisterClassA(const char *name, HINSTANCE inst) {  // the class stays: nothing registers its name again
    (void)inst;
    WCHAR *n = (ULONG_PTR)name <= 0xffff ? 0 : w3win_wide(name);
    pthread_mutex_lock(&win_lock);
    WinClass *c = n ? class_by_name(n) : class_by_atom((u16)(ULONG_PTR)name);
    pthread_mutex_unlock(&win_lock);
    free(n);
    if (!c) w3_SetLastError(ERROR_CLASS_DOES_NOT_EXIST);
    return c != 0;
}

// The names in the CREATESTRUCT are the wide ones; the game reads only lpCreateParams (0x1c67763)
void *w3_CreateWindowExA(u32 exstyle, void *class_name, void *window_name, u32 style, s32 x, s32 y, s32 cx, s32 cy, void *parent,
                         void *menu, void *inst, void *param) {
    WCHAR *c = (ULONG_PTR)class_name <= 0xffff ? 0 : w3win_wide(class_name), *t = w3win_wide(window_name);
    void *h = w3_CreateWindowExW(exstyle, c ? (void *)c : class_name, t, style, x, y, cx, cy, parent, menu, inst, param);
    free(c);
    free(t);
    return h;
}

// The windows of the desktop are those of the list, the newest on top
void *w3_GetTopWindow(void *parent) {
    if (parent && parent != w3_GetDesktopWindow()) return 0;  // no child windows
    pthread_mutex_lock(&win_lock);
    void *h = windows ? windows->hwnd : 0;
    pthread_mutex_unlock(&win_lock);
    return h;
}
void *w3_GetWindow(void *hwnd, u32 cmd) {
    void *h = 0;
    pthread_mutex_lock(&win_lock);
    if (cmd == 0) h = windows ? windows->hwnd : 0;             // GW_HWNDFIRST
    else if (cmd == 2) {                                       // GW_HWNDNEXT
        for (Window *w = windows; w; w = w->next) if (w->hwnd == hwnd) { h = w->next ? w->next->hwnd : 0; break; }
    } else if (cmd == 1 || cmd == 3) w3win_red("GetWindow: command %u", cmd);
    pthread_mutex_unlock(&win_lock);
    return h;
}

// ---- focus: one window has it
void *w3_SetFocus(void *hwnd) {
    void *old = __atomic_exchange_n(&focus, hwnd, __ATOMIC_ACQ_REL);
    if (old == hwnd) return old;
    Window *a = old ? win_get(old) : 0, *b = hwnd ? win_get(hwnd) : 0;
    if (a) { win_send(a, WM_KILLFOCUS, (u64)hwnd, 0); win_put(a); } else old = 0;
    if (b) { win_send(b, WM_SETFOCUS, (u64)old, 0); win_put(b); }
    return old;
}
s32 w3_SetForegroundWindow(void *hwnd) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return FALSE; }
    if (w->nswindow && w->style & WS_VISIBLE) w3_appkit_show_window(w->nswindow, 1);
    if (!w->dialog) activate(w, 1);
    win_put(w);
    return TRUE;
}

// ---- dialogs from the resources: nothing is shown. The splash screen (0x31f0d6) runs a message loop of
// its own on the dialog, so the window exists and takes messages; its controls do not (GetDlgItem 0).
void *w3_CreateDialogParamA(HINSTANCE inst, const char *name, void *parent, void *proc, s64 param) {
    (void)name; (void)parent;
    Window *w = calloc(1, sizeof *w);
    w->hwnd = w;
    w->inst = inst;
    w->dialog = 1;
    w->wndproc = (u64)proc;
    w->owner = queue_mine();
    w->refs = 2;
    pthread_mutex_lock(&win_lock);
    w->next = windows;
    windows = w;
    pthread_mutex_unlock(&win_lock);
    win_proc(w, WM_INITDIALOG, 0, (u64)param);
    void *h = w->dead ? 0 : w->hwnd;  // the procedure may have ended the dialog already
    win_put(w);
    return h;
}
s64 w3_DialogBoxParamA(HINSTANCE inst, const char *name, void *parent, void *proc, s64 param) {
    (void)inst; (void)parent; (void)proc; (void)param;
    w3win_red("DialogBoxParamA: dialog %lld not shown", (long long)(ULONG_PTR)name);
    return 0;
}
s32 w3_EndDialog(void *hwnd, s64 result) { (void)result; return w3_DestroyWindow(hwnd); }
void *w3_GetDlgItem(void *hwnd, s32 id) { (void)hwnd; (void)id; return 0; }
