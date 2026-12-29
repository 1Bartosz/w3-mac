// What the files of the windows share: window.c (classes, windows, the screen), messages.c (the queues and what goes
// through them) and window_info.c (what a window answers about itself). Only for these three: the names are hidden.
//
// THE LOCK. win_lock guards
//   - the list of the classes and the number of the last one,
//   - the list of the windows, and of each window: refs, dead, active, title, pw and ph, and the moment nswindow is set.
// The rest of a Window it does not guard: place and size, styles, procedure, user data, extra bytes. The game changes
// them on the thread that made the window; the main thread changes the place and size too, when the user moves or
// resizes the window (w3_window_frame_changed). The focus is an atomic of its own.
// A window found with win_get stays there until win_put, also after DestroyWindow took it off the list.
//
// ITS PLACE AMONG THE OTHERS. win_lock and the mutex of a queue are never held together, nor the mutexes of two queues:
// a message goes to the window (win_lock), then into the queue (its mutex). Neither is held while the game's code runs
// or AppKit is called: AppKit work waits for the main thread, and that one takes both (w3_window_active, _frame_changed,
// _close_requested). Under win_lock only w3win_red takes a lock, its own.
// The lock of input.c is the outer one: input is posted with it held. So w3_input_release is called with nothing held.
// The locks of the kernel objects (handles.c, sync.c with its lists of waiting threads) never meet these: no code there
// calls a window function with one held, and no code here waits on an object or touches a handle.
#pragma once
#include "w3win.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_SHOWWINDOW 0x0018
#define WM_ACTIVATEAPP 0x001C
#define WM_WINDOWPOSCHANGING 0x0046
#define WM_WINDOWPOSCHANGED 0x0047
#define WM_NCACTIVATE 0x0086
#define WM_SYSKEYDOWN 0x0104
#define WM_INITDIALOG 0x0110
#define WM_NCCREATE 0x0081
#define WM_NCDESTROY 0x0082
#define WM_DWMNCRENDERINGCHANGED 0x031f
#define WS_BORDER 0x00800000u
#define WS_DLGFRAME 0x00400000u
#define WS_CAPTION 0x00c00000u
#define WS_THICKFRAME 0x00040000u
#define WS_VISIBLE 0x10000000u
#define SW_HIDE 0
#define CW_USEDEFAULT ((s32)0x80000000)

void w3_appkit_show_window(void *nswindow, int show);
void *w3_appkit_create_window(void *hwnd, const WCHAR *title, int x, int y, int w, int h, u32 style);
void w3_appkit_close_window(void *nswindow);
void *w3_appkit_view(void *nswindow);
void w3_appkit_set_frame(void *nswindow, int x, int y, int w, int h, u32 style);
void w3_appkit_set_title(void *nswindow, const WCHAR *title);
void w3_appkit_keep_shape(void *nswindow);
void w3_appkit_pump(void);
void w3_appkit_screen(int *w, int *h);
void w3_input_release(void *hwnd);
LRESULT w3_DefWindowProcW(void *hwnd, u32 msg, u64 wp, u64 lp);
s32 w3_PostMessageW(void *hwnd, u32 msg, u64 wp, u64 lp);
u32 w3_GetCurrentProcessId(void);
s32 w3_DestroyWindow(void *hwnd);
s32 w3_ShowWindow(void *hwnd, s32 cmd);
void *w3_SetFocus(void *hwnd);
void *w3_GetDesktopWindow(void);

typedef struct WinClass {
    u16 atom;
    WCHAR *name;
    u64 wndproc;
    u32 style;
    int extra_cls, extra_wnd;
    HINSTANCE inst;
    struct WinClass *next;
} WinClass;

typedef struct Queue Queue;

typedef struct Window {
    void *hwnd;
    WinClass *cls;
    WCHAR *title;
    int x, y, w, h;                 // outer rectangle, screen pixels
    u32 style, exstyle;
    int menu;
    u64 wndproc;
    void *nswindow;
    Queue *owner;                    // the queue of the thread that created it
    u64 user, inst;                  // GWLP_USERDATA, GWLP_HINSTANCE
    u8 *extra;                       // cbWndExtra bytes
    int active;                      // WM_ACTIVATE said so last
    int dialog;                      // a dialog: wndproc is a DLGPROC, nothing is drawn
    s64 result;                      // DWLP_MSGRESULT
    int pw, ph;                      // the picture of its swap chain (w3win_picture); 0: it fills the client area
    int refs, dead;
    struct Window *next;
} Window;

// WINDOWPOS, 40 bytes
typedef struct { HWND hwnd, after; s32 x, y, cx, cy; u32 flags; } WindowPos;
_Static_assert(sizeof(WindowPos) == 40, "Win64 WINDOWPOS");
enum { SWP_NOSIZE = 1, SWP_NOMOVE = 2, SWP_NOZORDER = 4, SWP_NOACTIVATE = 0x10, SWP_FRAMECHANGED = 0x20, SWP_SHOWWINDOW = 0x40,
       SWP_HIDEWINDOW = 0x80, SWP_NOSENDCHANGING = 0x400 };

static inline u64 pair(int a, int b) { return (u16)a | (u64)(u16)b << 16; }  // MAKELPARAM

#pragma GCC visibility push(hidden)
// ---- window.c
extern pthread_mutex_t win_lock;
Window *win_get(void *hwnd);       // a reference to the live window with this handle, or 0
void win_put(Window *w);           // gives it back
void win_client_rect(const Window *w, int *x, int *y, int *cx, int *cy);
void win_drop_focus(void *hwnd);   // when it has the focus, nobody has

// ---- messages.c
Queue *queue_mine(void);           // of the calling thread
void queue_post(Queue *q, const MSG *m);
u64 win_proc(Window *w, u32 msg, u64 wp, u64 lp);  // calls the procedure here: only on the thread of the window
u64 win_send(Window *w, u32 msg, u64 wp, u64 lp);  // on the thread of the window, and waits; with no lock held
#pragma GCC visibility pop
