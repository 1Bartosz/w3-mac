// The message queues of user32 and what goes through them.
//
// Each thread has its own queue, as on Windows: a window belongs to the thread that created it, and
// PostMessageW puts the message in that thread's queue. WM_QUIT is a flag of the queue, returned when
// no posted message matches, through a window filter but not through a range that excludes it.
// After CreateWindowExW a captioned window has WM_DWMNCRENDERINGCHANGED waiting, as on Windows 11.
// GetMessageW sleeps on the queue's condition.
#include "window.h"
#include <stdatomic.h>
#include <time.h>

#define PM_REMOVE 1
#define VK_F4 0x73

typedef struct QueuedMsg {
    MSG msg;
    struct QueuedMsg *next;
} QueuedMsg;

typedef struct Sent {                // SendMessage from another thread, on the sender's stack
    Window *w;
    u32 msg;
    u64 wp, lp, result;
    int done;
    Queue *sender;
    struct Sent *next;
} Sent;

struct Queue {
    pthread_mutex_t m;
    pthread_cond_t cv;
    QueuedMsg *head, *tail;
    Sent *sent, *sent_tail;
    u32 tid;
    int quit, quit_code;
    int ended;                       // its thread is gone: nobody runs what is sent
};

// ---- queues
static pthread_key_t queue_key;
static pthread_once_t queue_once = PTHREAD_ONCE_INIT;

static void sent_done(Sent *s, u64 result) {
    Queue *back = s->sender;
    pthread_mutex_lock(&back->m);
    s->result = result;
    s->done = 1;                                   // s is the sender's: not touched after the unlock
    pthread_cond_broadcast(&back->cv);
    pthread_mutex_unlock(&back->m);
}

static void queue_free(void *p) {
    // A thread that ends keeps its queue: a window it owned may still be posted to. Only empty it.
    Queue *q = p;
    pthread_mutex_lock(&q->m);
    q->ended = 1;
    Sent *s = q->sent;
    q->sent = q->sent_tail = 0;
    pthread_mutex_unlock(&q->m);
    for (Sent *n; s; s = n) n = s->next, sent_done(s, 0);  // who waits for an answer gets 0, as on Windows
    pthread_mutex_lock(&q->m);
    for (QueuedMsg *x = q->head, *n; x; x = n) n = x->next, free(x);
    q->head = q->tail = 0;
    pthread_mutex_unlock(&q->m);
}

static void queue_key_make(void) { pthread_key_create(&queue_key, queue_free); }

Queue *queue_mine(void) {
    pthread_once(&queue_once, queue_key_make);
    Queue *q = pthread_getspecific(queue_key);
    if (!q) {
        q = calloc(1, sizeof *q);
        q->tid = w3_thread_id();
        pthread_mutex_init(&q->m, 0);
        pthread_cond_init(&q->cv, 0);
        pthread_setspecific(queue_key, q);
    }
    return q;
}

void queue_post(Queue *q, const MSG *m) {
    QueuedMsg *x = malloc(sizeof *x);
    x->msg = *m;
    x->next = 0;
    pthread_mutex_lock(&q->m);
    if (q->tail) q->tail->next = x;
    else q->head = x;
    q->tail = x;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->m);
}

// hwnd filter: 0 any message of the thread, (HWND)-1 only thread messages (hwnd 0), else that window.
static int matches(const MSG *m, void *filter, u32 min, u32 max) {
    if ((ULONG_PTR)filter == (ULONG_PTR)-1) { if (m->hwnd) return 0; }
    else if (filter && (HWND)(ULONG_PTR)filter != m->hwnd) return 0;
    if (min || max) return m->message >= min && m->message <= max;
    return 1;
}

// With q->m held: the first matching message, then WM_QUIT. As on Windows 11 (win.exe in
// tests/fixtures/rt): WM_QUIT passes a window filter, but not a range that leaves 0x12 out.
static int take(Queue *q, MSG *out, void *filter, u32 min, u32 max, int remove) {
    QueuedMsg *prev = 0;
    for (QueuedMsg *x = q->head; x; prev = x, x = x->next) {
        if (!matches(&x->msg, filter, min, max)) continue;
        *out = x->msg;
        if (remove) {
            if (prev) prev->next = x->next;
            else q->head = x->next;
            if (q->tail == x) q->tail = prev;
            free(x);
        }
        return 1;
    }
    if (q->quit && (!(min || max) || (WM_QUIT >= min && WM_QUIT <= max))) {
        memset(out, 0, sizeof *out);
        out->message = WM_QUIT;
        out->wParam = (WPARAM)(s64)q->quit_code;
        if (remove) q->quit = 0;
        return 1;
    }
    return 0;
}

static u64 call_wndproc(u64 proc, void *hwnd, u32 msg, u64 wp, u64 lp) {
    W3Arg a[] = {{.i = (u64)hwnd}, {.i = msg}, {.i = wp}, {.i = lp}};
    return w3_game_call(proc, a, 4);
}

u64 win_proc(Window *w, u32 msg, u64 wp, u64 lp) {
    if (w->dialog) {  // a DLGPROC answers "handled"; the result of the message is elsewhere
        w->result = 0;
        if (w->wndproc && (s32)call_wndproc(w->wndproc, w->hwnd, msg, wp, lp)) return (u64)w->result;
        return (u64)w3_DefWindowProcW(w->hwnd, msg, wp, lp);
    }
    if (w->wndproc) return call_wndproc(w->wndproc, w->hwnd, msg, wp, lp);
    return (u64)w3_DefWindowProcW(w->hwnd, msg, wp, lp);
}

// Runs what other threads sent to this one. Windows does it inside every call that waits for messages.
static void run_sent(Queue *q) {
    for (;;) {
        pthread_mutex_lock(&q->m);
        Sent *s = q->sent;
        if (s && !(q->sent = s->next)) q->sent_tail = 0;
        pthread_mutex_unlock(&q->m);
        if (!s) return;
        sent_done(s, win_proc(s->w, s->msg, s->wp, s->lp));
    }
}

// A window's procedure runs on the thread that made the window: a call from another thread waits for it,
// and runs what is sent to its own windows meanwhile.
u64 win_send(Window *w, u32 msg, u64 wp, u64 lp) {
    Queue *me = queue_mine(), *q = w->owner;
    if (q == me) return win_proc(w, msg, wp, lp);
    Sent s = {.w = w, .msg = msg, .wp = wp, .lp = lp, .sender = me};
    pthread_mutex_lock(&q->m);
    if (q->ended) { pthread_mutex_unlock(&q->m); return 0; }
    if (q->sent_tail) q->sent_tail->next = &s; else q->sent = &s;
    q->sent_tail = &s;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->m);
    pthread_mutex_lock(&me->m);
    while (!s.done) {
        if (me->sent) {
            pthread_mutex_unlock(&me->m);
            run_sent(me);
            pthread_mutex_lock(&me->m);
        } else pthread_cond_wait(&me->cv, &me->m);
    }
    pthread_mutex_unlock(&me->m);
    return s.result;
}

LRESULT w3_DefWindowProcW(void *hwnd, u32 msg, u64 wp, u64 lp) {
    switch (msg) {
    case WM_WINDOWPOSCHANGED: {               // tells the old way, with WM_MOVE and WM_SIZE
        const WindowPos *p = (const WindowPos *)lp;
        Window *w = win_get(hwnd);
        if (!w) return 0;
        int x, y, cx, cy;
        win_client_rect(w, &x, &y, &cx, &cy);
        if (!(p->flags & SWP_NOMOVE)) win_proc(w, WM_MOVE, 0, pair(x, y));
        if (!(p->flags & SWP_NOSIZE)) win_proc(w, WM_SIZE, 0, pair(cx, cy));
        win_put(w);
        return 0;
    }
    case WM_ACTIVATE: if (wp & 0xFFFF) w3_SetFocus(hwnd); return 0;
    case WM_NCACTIVATE: return TRUE;
    case WM_NCCREATE: return TRUE;            // FALSE would end CreateWindowExW
    case WM_CLOSE: w3_DestroyWindow(hwnd); return 0;
    case WM_SYSKEYDOWN: if (wp == VK_F4 && lp >> 29 & 1) w3_PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
    default: return 0;
    }
}

// The events of macOS become messages of these queues. That is a trip to the main thread, 0.3 ms with the game at work,
// so at most one in a millisecond. The game reads messages until there are none, before each frame: with a trip for
// every message a mouse that reports 1000 times a second had the next event there each time, and over a quarter of the
// game's thread went on it.
static void pump(void) {
    static _Atomic u64 last;
    if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - atomic_load(&last) < 1000000) return;
    w3_appkit_pump();
    atomic_store(&last, clock_gettime_nsec_np(CLOCK_UPTIME_RAW));  // its end: a long one is not at once due again
}

s32 w3_PeekMessageW(MSG *msg, void *hwnd, u32 min, u32 max, u32 remove) {
    if (!msg) return FALSE;
    pump();
    Queue *q = queue_mine();
    run_sent(q);
    pthread_mutex_lock(&q->m);
    int got = take(q, msg, hwnd, min, max, remove & PM_REMOVE);
    pthread_mutex_unlock(&q->m);
    return got;
}

s32 w3_GetMessageW(MSG *msg, void *hwnd, u32 min, u32 max) {
    if (!msg) return -1;
    Queue *q = queue_mine();
    for (;;) {
        pump();
        run_sent(q);
        pthread_mutex_lock(&q->m);
        if (q->sent) { pthread_mutex_unlock(&q->m); continue; }
        if (take(q, msg, hwnd, min, max, 1)) {
            pthread_mutex_unlock(&q->m);
            return msg->message != WM_QUIT;
        }
        // asleep until a message is posted; every 10 ms the AppKit events get a turn
        pthread_cond_timedwait_relative_np(&q->cv, &q->m, &(struct timespec){0, 10000000});
        pthread_mutex_unlock(&q->m);
    }
}

s32 w3_TranslateMessage(MSG *msg) {
    (void)msg;
    return FALSE;
}

LRESULT w3_DispatchMessageW(MSG *msg) {
    if (!msg) return 0;
    Window *w = win_get((void *)(uintptr_t)msg->hwnd);
    if (!w) return 0;                              // a thread message or a window already gone
    if (msg->message == WM_KILLFOCUS) win_drop_focus(w->hwnd);  // posted by w3_window_active
    LRESULT r = (LRESULT)win_proc(w, msg->message, msg->wParam, msg->lParam);
    win_put(w);
    return r;
}

s32 w3_PostMessageW(void *hwnd, u32 msg, u64 wp, u64 lp) {
    MSG m = {.hwnd = (HWND)(ULONG_PTR)hwnd, .message = msg, .wParam = wp, .lParam = lp};
    if (!hwnd) {                                   // a thread message to the calling thread
        queue_post(queue_mine(), &m);
        return TRUE;
    }
    if ((ULONG_PTR)hwnd == 0xffff) {
        w3win_red("PostMessageW to HWND_BROADCAST");
        return FALSE;
    }
    Window *w = win_get(hwnd);
    if (!w) {
        w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    queue_post(w->owner, &m);
    win_put(w);
    return TRUE;
}

void w3_PostQuitMessage(s32 code) {
    Queue *q = queue_mine();
    pthread_mutex_lock(&q->m);
    q->quit = 1;
    q->quit_code = code;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->m);
}

// From window_appkit.m on the main thread: the close button of the NSWindow. Windows sends
// WM_CLOSE from the window's own thread (SC_CLOSE); here it is posted to that thread's queue.
void w3_window_close_requested(void *hwnd) {
    w3_PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

// ---- the ANSI message functions of PC 5.01. TranslateMessage makes no WM_CHAR, so no message in
// these queues carries text and the A forms are the W forms.
s32 w3_PeekMessageA(MSG *msg, void *hwnd, u32 min, u32 max, u32 remove) { return w3_PeekMessageW(msg, hwnd, min, max, remove); }
s32 w3_GetMessageA(MSG *msg, void *hwnd, u32 min, u32 max) { return w3_GetMessageW(msg, hwnd, min, max); }
LRESULT w3_DispatchMessageA(MSG *msg) { return w3_DispatchMessageW(msg); }
s32 w3_PostMessageA(void *hwnd, u32 msg, u64 wp, u64 lp) { return w3_PostMessageW(hwnd, msg, wp, lp); }

LRESULT w3_DefWindowProcA(void *hwnd, u32 msg, u64 wp, u64 lp) { return w3_DefWindowProcW(hwnd, msg, wp, lp); }
s64 w3_SendMessageA(void *hwnd, u32 msg, u64 wp, u64 lp) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    s64 r = (s64)win_send(w, msg, wp, lp);
    win_put(w);
    return r;
}
s64 w3_CallWindowProcW(void *proc, void *hwnd, u32 msg, u64 wp, u64 lp) { return (s64)call_wndproc((u64)proc, hwnd, msg, wp, lp); }

u32 w3_GetWindowThreadProcessId(void *hwnd, u32 *pid) {
    Window *w = win_get(hwnd);
    if (!w) { w3_SetLastError(ERROR_INVALID_WINDOW_HANDLE); return 0; }
    if (pid) *pid = w3_GetCurrentProcessId();
    u32 tid = w->owner->tid;
    win_put(w);
    return tid;
}
