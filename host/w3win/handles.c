// The handle table: kernel objects of the game behind values that look like Windows handles.
#include "w3win.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HANDLES 65536
static Object *table[MAX_HANDLES];  // index i is handle 4 * (i + 1)
static u32 next_free;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

HANDLE w3h_new(Object *o) {
    pthread_mutex_lock(&lock);
    u32 i = next_free;
    while (i < MAX_HANDLES && table[i]) i++;
    if (i == MAX_HANDLES) {
        pthread_mutex_unlock(&lock);
        w3win_red("the handle table is full");
        w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    table[i] = o;
    next_free = i + 1;
    pthread_mutex_unlock(&lock);
    return 4 * ((HANDLE)i + 1);
}

static Object *slot(HANDLE h, u32 *index) {
    if (!h || h & 3 || h > 4ull * MAX_HANDLES) return 0;
    *index = (u32)(h / 4 - 1);
    return table[*index];
}

Object *w3h_get(HANDLE h, HandleType type) {
    u32 i;
    pthread_mutex_lock(&lock);
    Object *o = slot(h, &i);
    if (o && (type == H_NONE || o->type == type)) __atomic_fetch_add(&o->refs, 1, __ATOMIC_RELAXED);
    else o = 0;
    pthread_mutex_unlock(&lock);
    if (!o) w3_SetLastError(ERROR_INVALID_HANDLE);
    return o;
}

void w3h_put(Object *o) {
    if (o && __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL) == 0 && o->destroy) o->destroy(o);
}

s32 w3_CloseHandle(HANDLE h) {
    if (h == PSEUDO_PROCESS || h == PSEUDO_THREAD) return TRUE;
    u32 i;
    pthread_mutex_lock(&lock);
    Object *o = slot(h, &i);
    if (o) { table[i] = 0; if (i < next_free) next_free = i; }
    pthread_mutex_unlock(&lock);
    if (!o) { w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    w3h_put(o);
    return TRUE;
}

// ---- logs
void w3win_red(const char *fmt, ...) {
    char text[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(text, sizeof text, fmt, a);
    va_end(a);
    // the same message once: the game repeats calls in loops
    static char seen[256][96];
    static int count;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    int known = 0;
    for (int i = 0; i < count && !known; i++) known = !strncmp(seen[i], text, sizeof seen[i] - 1);
    if (!known && count < 256) snprintf(seen[count++], sizeof seen[0], "%s", text);
    pthread_mutex_unlock(&m);
    if (!known) fprintf(stderr, "[RED] w3win: %s\n", text);
}
