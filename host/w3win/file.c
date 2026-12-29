// File objects: the standard handles, on the host's descriptors 0, 1 and 2 (as for a program started
// from a console with its output redirected; a GUI program started by Explorer has none, and the CRT
// handles both), and files opened by name (paths: path.c; searches, attributes, copies: names.c).
//
// Every transfer is done before the call returns, also on a handle opened with FILE_FLAG_OVERLAPPED,
// which Windows allows. The engine reads that way anyway (SetFilePointerEx, then ReadFile without an
// OVERLAPPED, on its own IO thread). mod.io passes an OVERLAPPED and polls its Internal, so the
// result goes there: status, byte count and the event.
#include "w3win.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct File File;
struct File {
    Object o;
    int fd;
    u32 access, share;       // SHARE_READ | SHARE_WRITE | SHARE_DELETE: what the handle may do, what it lets others do
    u8 overlapped, append, regular, delete_on_close;
    dev_t dev;
    ino_t ino;               // 0 when it is not in the list
    File *next, *prev;       // the open files, for the sharing rules
};

static File *open_files;
static pthread_mutex_t open_lock = PTHREAD_MUTEX_INITIALIZER;

static void file_destroy(Object *o) {
    File *f = (File *)o;
    if (f->ino) {
        pthread_mutex_lock(&open_lock);
        if (f->next) f->next->prev = f->prev;
        if (f->prev) f->prev->next = f->next; else open_files = f->next;
        pthread_mutex_unlock(&open_lock);
    }
    if (f->delete_on_close) {
        char path[HPATH];
        struct stat st;
        if (fcntl(f->fd, F_GETPATH, path) >= 0 && !lstat(path, &st) && st.st_ino == f->ino && st.st_dev == f->dev) {
            if (S_ISDIR(st.st_mode)) rmdir(path); else unlink(path);
        }
    }
    if (f->fd > 2) close(f->fd);
    free(f);
}

static HANDLE std_handle[3];  // input, output, error
static pthread_once_t std_once = PTHREAD_ONCE_INIT;

static void make_std(void) {
    for (int i = 0; i < 3; i++) {
        File *f = calloc(1, sizeof *f);
        struct stat st;
        f->o.type = H_FILE; f->o.refs = 1; f->o.destroy = file_destroy; f->fd = i;
        f->access = f->share = SHARE_READ | SHARE_WRITE | SHARE_DELETE;
        f->regular = !fstat(i, &st) && S_ISREG(st.st_mode);
        std_handle[i] = w3h_new(&f->o);
    }
}

#define STD_INPUT_HANDLE ((u32)-10)
#define STD_ERROR_HANDLE ((u32)-12)

HANDLE w3_GetStdHandle(u32 n) {
    pthread_once(&std_once, make_std);
    if (n < STD_ERROR_HANDLE || n > STD_INPUT_HANDLE) { w3_SetLastError(ERROR_INVALID_HANDLE); return INVALID_HANDLE_VALUE; }
    return std_handle[STD_INPUT_HANDLE - n];
}

s32 w3_SetStdHandle(u32 n, HANDLE h) {
    pthread_once(&std_once, make_std);
    if (n < STD_ERROR_HANDLE || n > STD_INPUT_HANDLE) { w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    std_handle[STD_INPUT_HANDLE - n] = h;
    return TRUE;
}

#define FILE_TYPE_UNKNOWN 0
#define FILE_TYPE_DISK 1
#define FILE_TYPE_CHAR 2
#define FILE_TYPE_PIPE 3

u32 w3_GetFileType(HANDLE h) {
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return FILE_TYPE_UNKNOWN;
    struct stat st;
    u32 t = fstat(f->fd, &st) ? FILE_TYPE_UNKNOWN : S_ISREG(st.st_mode) ? FILE_TYPE_DISK : S_ISCHR(st.st_mode) ? FILE_TYPE_CHAR
          : S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode) ? FILE_TYPE_PIPE : FILE_TYPE_UNKNOWN;
    w3h_put(&f->o);
    w3_SetLastError(ERROR_SUCCESS);
    return t;
}

// ---- opening
enum { CREATE_NEW = 1, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING };
#define FILE_FLAG_OVERLAPPED 0x40000000u
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000u
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u
#define FILE_FLAG_OPEN_REPARSE_POINT 0x00200000u

static u32 rights(u32 a) {
    return (a & (0x80000000u | 0x20000000u | 0x10000000u | 0x02000000u | 0x21) ? SHARE_READ : 0)  // GENERIC_READ, _EXECUTE, _ALL, MAXIMUM_ALLOWED, FILE_READ_DATA, _EXECUTE
         | (a & (0x40000000u | 0x10000000u | 6) ? SHARE_WRITE : 0)                                // GENERIC_WRITE, _ALL, FILE_WRITE_DATA, _APPEND_DATA
         | (a & (0x10000000u | 0x10000u) ? SHARE_DELETE : 0);                                    // GENERIC_ALL, DELETE
}

// The sharing rules hold between the handles of this process. Handles without access do not count.
static int may_share(const struct stat *st, u32 access, u32 share) {
    if (!access) return 1;
    for (File *f = open_files; f; f = f->next)
        if (f->ino == st->st_ino && f->dev == st->st_dev && f->access && ((access & ~f->share) || (f->access & ~share))) return 0;
    return 1;
}

int w3win_shared(const struct stat *st, u32 want) {
    pthread_mutex_lock(&open_lock);
    int ok = may_share(st, want, SHARE_READ | SHARE_WRITE | SHARE_DELETE);
    pthread_mutex_unlock(&open_lock);
    return ok;
}

static HANDLE fail(u32 e) { w3_SetLastError(e); return INVALID_HANDLE_VALUE; }

HANDLE w3_CreateFileW(const WCHAR *name, u32 access, u32 share, void *security, u32 how, u32 flags, HANDLE template_file) {
    (void)security; (void)template_file;
    char path[HPATH];
    u32 may = rights(access);
    if (how < CREATE_NEW || how > TRUNCATE_EXISTING || (how == TRUNCATE_EXISTING && !(may & SHARE_WRITE))) return fail(ERROR_INVALID_PARAMETER);
    if (!w3win_host_path(path, name)) return INVALID_HANDLE_VALUE;
    if (flags & FILE_FLAG_DELETE_ON_CLOSE) may |= SHARE_DELETE;
    size_t n = w3_wcslen(name);
    if (how != OPEN_EXISTING && how != TRUNCATE_EXISTING && n && (name[n - 1] == '\\' || name[n - 1] == '/')) return fail(ERROR_DIRECTORY);  // makes a file, not a folder
    int append = (access & 4) && !(access & (0x40000000u | 0x10000000u | 2));  // FILE_APPEND_DATA alone
    int mode = may & SHARE_WRITE ? may & SHARE_READ ? O_RDWR : O_WRONLY : O_RDONLY;
    mode |= O_CLOEXEC | O_NONBLOCK | (append ? O_APPEND : 0) | (flags & FILE_FLAG_OPEN_REPARSE_POINT ? O_SYMLINK : 0);
    int fd = -1, made = 0, e;
    struct stat st;
    for (int i = 0; i < 4 && fd < 0; i++) {  // again when another thread makes or deletes the file in between
        if (how == CREATE_NEW || ((how == CREATE_ALWAYS || how == OPEN_ALWAYS) && stat(path, &st) && errno == ENOENT)) {
            fd = open(path, mode | O_CREAT | O_EXCL, flags & FILE_ATTRIBUTE_READONLY ? 0444 : 0644);
            if (fd >= 0) { made = 1; break; }
            e = errno;
            if (how == CREATE_NEW || e != EEXIST) return fail(e == ENOENT ? ERROR_PATH_NOT_FOUND : e != EEXIST ? w3win_error_of(e)
                                                 : !stat(path, &st) && S_ISDIR(st.st_mode) ? ERROR_ACCESS_DENIED : ERROR_FILE_EXISTS);
        } else {
            if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
                if (!(flags & FILE_FLAG_BACKUP_SEMANTICS) || how == CREATE_ALWAYS || how == TRUNCATE_EXISTING) return fail(ERROR_ACCESS_DENIED);
                mode = (mode & ~O_ACCMODE) | O_RDONLY;
            }
            fd = open(path, mode);
            e = errno;
            if (fd < 0 && (e != ENOENT || how == OPEN_EXISTING || how == TRUNCATE_EXISTING)) return fail(e == ENOENT ? w3win_missing(path) : w3win_error_of(e));
        }
    }
    if (fd < 0) return fail(ERROR_FILE_NOT_FOUND);
    if (fstat(fd, &st)) { e = errno; close(fd); return fail(w3win_error_of(e)); }
    if (how == CREATE_ALWAYS && !made && (w3win_attributes(&st) & FILE_ATTRIBUTE_HIDDEN) && !(flags & FILE_ATTRIBUTE_HIDDEN)) { close(fd); return fail(ERROR_ACCESS_DENIED); }
    if (fcntl(fd, F_SETFL, append ? O_APPEND : 0) < 0) { e = errno; close(fd); return fail(w3win_error_of(e)); }  // O_NONBLOCK was for the open only

    File *f = calloc(1, sizeof *f);
    f->o.type = H_FILE; f->o.destroy = file_destroy; f->o.refs = 1;
    f->fd = fd; f->access = may; f->share = share; f->append = (u8)append;
    f->overlapped = !!(flags & FILE_FLAG_OVERLAPPED);
    f->regular = S_ISREG(st.st_mode);
    int listed = f->regular || S_ISDIR(st.st_mode);  // NUL has no sharing rules
    if (listed) { f->dev = st.st_dev; f->ino = st.st_ino; }
    const int menu = f->regular && how == OPEN_EXISTING && may == SHARE_READ ? w3win_menu_file(path, fd) : -1;
    if (menu >= 0) { close(fd); fd = f->fd = menu; }
    pthread_mutex_lock(&open_lock);
    int ok = !listed || may_share(&st, may, share);
    if (ok && listed) { f->next = open_files; if (open_files) open_files->prev = f; open_files = f; }
    pthread_mutex_unlock(&open_lock);
    if (!ok) { close(fd); free(f); return fail(ERROR_SHARING_VIOLATION); }
    f->delete_on_close = !!(flags & FILE_FLAG_DELETE_ON_CLOSE);
    if ((how == CREATE_ALWAYS || how == TRUNCATE_EXISTING) && !made && f->regular && ftruncate(fd, 0)) {
        e = errno;
        w3h_put(&f->o);
        return fail(w3win_error_of(e));
    }
    if ((made || how == CREATE_ALWAYS) && flags & FILE_ATTRIBUTE_HIDDEN) fchflags(fd, st.st_flags | UF_HIDDEN);
    HANDLE h = w3h_new(&f->o);
    if (!h) { w3h_put(&f->o); return INVALID_HANDLE_VALUE; }
    w3_SetLastError(!made && (how == CREATE_ALWAYS || how == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return h;
}

HANDLE w3_CreateFileA(const char *name, u32 access, u32 share, void *security, u32 how, u32 flags, HANDLE template_file) {
    WCHAR *w = w3win_wide(name);
    HANDLE h = w3_CreateFileW(w, access, share, security, how, flags, template_file);
    free(w);
    return h;
}

// CREATEFILE2_EXTENDED_PARAMETERS: size, attributes, flags, security flags, security, template
HANDLE w3_CreateFile2(const WCHAR *name, u32 access, u32 share, u32 how, const void *extended) {
    u64 x = (u64)extended;
    return w3_CreateFileW(name, access, share, 0, how, x ? P32(x + 4) | P32(x + 8) : 0, 0);
}

// ---- transfers
typedef struct { u64 status, count; u32 offset, offset_high; HANDLE event; } Overlapped;
_Static_assert(sizeof(Overlapped) == 32, "Win64 OVERLAPPED");
#define STATUS_PENDING 0x103u
#define STATUS_UNSUCCESSFUL 0xC0000001u
#define STATUS_END_OF_FILE 0xC0000011u
#define MAX_IO (1u << 30)  // one read or write of macOS takes less than 2 GB

static void start(Overlapped *o) {
    o->status = STATUS_PENDING;
    o->count = 0;
    if (o->event & ~1ull) w3_ResetEvent(o->event & ~1ull);  // bit 0: no completion packet wanted
}

// Another thread may poll status and then reuse or free the OVERLAPPED: nothing of it is touched after
static void finish(Overlapped *o, u32 status, u32 n) {
    HANDLE event = o->event & ~1ull;
    o->count = n;
    __atomic_store_n(&o->status, status, __ATOMIC_RELEASE);
    if (event) w3_SetEvent(event);
}

static File *transfer(HANDLE h, u32 need, u32 *count, const Overlapped *o) {
    if (count) *count = 0;
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return 0;
    u32 e = !(f->access & need) ? ERROR_ACCESS_DENIED : f->overlapped && !o ? ERROR_INVALID_PARAMETER : 0;
    if (!e) return f;
    w3h_put(&f->o);
    w3_SetLastError(e);
    return 0;
}

s32 w3_WriteFile(HANDLE h, const void *buf, u32 n, u32 *written, void *overlapped) {
    Overlapped *o = overlapped;
    File *f = transfer(h, SHARE_WRITE, written, o);
    if (!f) return FALSE;
    u64 at = o ? o->offset | (u64)o->offset_high << 32 : 0;
    int positioned = o && f->regular && !f->append && at != ~0ull;  // offset -1: at the end
    if (o) start(o);
    if (o && f->regular && at == ~0ull) lseek(f->fd, 0, SEEK_END);
    u32 done = 0;
    int e = 0;
    while (done < n) {
        size_t k = n - done < MAX_IO ? n - done : MAX_IO;
        ssize_t r = positioned ? pwrite(f->fd, (const u8 *)buf + done, k, (off_t)(at + done)) : write(f->fd, (const u8 *)buf + done, k);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { e = r ? errno : ENOSPC; break; }
        done += (u32)r;
    }
    if (positioned && !f->overlapped) lseek(f->fd, (off_t)(at + done), SEEK_SET);
    w3h_put(&f->o);
    if (written) *written = done;
    if (o) finish(o, e ? STATUS_UNSUCCESSFUL : 0, done);
    if (e) { w3_SetLastError(w3win_error_of(e)); return FALSE; }
    return TRUE;
}

s32 w3_ReadFile(HANDLE h, void *buf, u32 n, u32 *got, void *overlapped) {
    Overlapped *o = overlapped;
    File *f = transfer(h, SHARE_READ, got, o);
    if (!f) return FALSE;
    u64 at = o ? o->offset | (u64)o->offset_high << 32 : 0;
    int positioned = o && f->regular;
    if (o) start(o);
    u32 done = 0;
    int e = 0;
    while (done < n) {
        size_t k = n - done < MAX_IO ? n - done : MAX_IO;
        ssize_t r = positioned ? pread(f->fd, (u8 *)buf + done, k, (off_t)(at + done)) : read(f->fd, (u8 *)buf + done, k);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) e = errno;
        if (r <= 0) break;
        done += (u32)r;
        if (!f->regular) break;  // a pipe or a terminal gives what it has
    }
    if (positioned && !f->overlapped) lseek(f->fd, (off_t)(at + done), SEEK_SET);
    w3h_put(&f->o);
    if (got) *got = done;
    int end = positioned && n && !done && !e;  // only a read with an OVERLAPPED fails at the end of the file
    if (o) finish(o, e ? STATUS_UNSUCCESSFUL : end ? STATUS_END_OF_FILE : 0, done);
    if (e || end) { w3_SetLastError(e ? w3win_error_of(e) : ERROR_HANDLE_EOF); return FALSE; }
    return TRUE;
}

s32 w3_FlushFileBuffers(HANDLE h) {
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return FALSE;
    int ok = f->access & SHARE_WRITE;
    if (ok && f->fd > 2) fsync(f->fd);
    w3h_put(&f->o);
    if (!ok) w3_SetLastError(ERROR_ACCESS_DENIED);
    return !!ok;
}

// ---- position and size
static s32 done_(File *f, int failed) {  // the result of one host call on f, which it lets go
    int e = errno;
    w3h_put(&f->o);
    if (failed) w3_SetLastError(w3win_error_of(e));
    return !failed;
}

static s32 seek(HANDLE h, s64 by, u32 from, s64 *now) {
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return FALSE;
    struct stat st;
    s64 base = from == 0 ? 0 : from == 1 ? lseek(f->fd, 0, SEEK_CUR) : from == 2 ? (fstat(f->fd, &st) ? -1 : st.st_size) : -2, at = 0;
    u32 e = base == -2 ? ERROR_INVALID_PARAMETER : base < 0 ? w3win_error_of(errno)
          : __builtin_add_overflow(base, by, &at) ? ERROR_INVALID_PARAMETER : at < 0 ? ERROR_NEGATIVE_SEEK : 0;
    if (!e && lseek(f->fd, at, SEEK_SET) < 0) e = w3win_error_of(errno);
    w3h_put(&f->o);
    if (e) { w3_SetLastError(e); return FALSE; }
    *now = at;
    return TRUE;
}

s32 w3_SetFilePointerEx(HANDLE h, s64 by, LARGE_INTEGER *now, u32 from) {
    s64 at;
    if (!seek(h, by, from, &at)) return FALSE;
    if (now) now->QuadPart = at;
    return TRUE;
}

u32 w3_SetFilePointer(HANDLE h, s32 by, s32 *high, u32 from) {
    s64 at;
    if (!seek(h, high ? (s64)((u64)(u32)*high << 32 | (u32)by) : by, from, &at)) return 0xFFFFFFFF;
    if (!high && at >> 32) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0xFFFFFFFF; }
    if (high) *high = (s32)(at >> 32);
    if ((u32)at == 0xFFFFFFFF) w3_SetLastError(ERROR_SUCCESS);
    return (u32)at;
}

s32 w3_SetEndOfFile(HANDLE h) {
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return FALSE;
    if (!(f->access & SHARE_WRITE)) errno = EACCES;
    return done_(f, !(f->access & SHARE_WRITE) || ftruncate(f->fd, lseek(f->fd, 0, SEEK_CUR)));
}

static int stat_of(HANDLE h, struct stat *st) {
    File *f = (File *)w3h_get(h, H_FILE);
    return f && done_(f, fstat(f->fd, st));
}

s32 w3_GetFileSizeEx(HANDLE h, LARGE_INTEGER *size) {
    struct stat st;
    if (!stat_of(h, &st)) return FALSE;
    size->QuadPart = st.st_size;
    return TRUE;
}

u32 w3_GetFileSize(HANDLE h, u32 *high) {
    struct stat st;
    if (!stat_of(h, &st)) return 0xFFFFFFFF;
    if (high) *high = (u32)((u64)st.st_size >> 32);
    if ((u32)st.st_size == 0xFFFFFFFF) w3_SetLastError(ERROR_SUCCESS);
    return (u32)st.st_size;
}

// ---- times and attributes of an open file
s32 w3_GetFileTime(HANDLE h, FILETIME *made, FILETIME *read_, FILETIME *written) {
    struct stat st;
    if (!stat_of(h, &st)) return FALSE;
    if (made) *made = w3win_filetime(st.st_birthtimespec);
    if (read_) *read_ = w3win_filetime(st.st_atimespec);
    if (written) *written = w3win_filetime(st.st_mtimespec);
    return TRUE;
}

typedef struct {
    u32 attributes;
    FILETIME made, read, written;
    u32 volume, size_high, size_low, links, index_high, index_low;
} ByHandle;
_Static_assert(sizeof(ByHandle) == 52, "BY_HANDLE_FILE_INFORMATION");

s32 w3_GetFileInformationByHandle(HANDLE h, void *info) {
    struct stat st;
    if (!stat_of(h, &st)) return FALSE;
    u64 size = S_ISDIR(st.st_mode) ? 0 : (u64)st.st_size;
    ByHandle b = {w3win_attributes(&st), w3win_filetime(st.st_birthtimespec), w3win_filetime(st.st_atimespec), w3win_filetime(st.st_mtimespec),
                  (u32)st.st_dev, (u32)(size >> 32), (u32)size, S_ISDIR(st.st_mode) ? 1 : st.st_nlink, (u32)(st.st_ino >> 32), (u32)st.st_ino};
    memcpy(info, &b, sizeof b);
    return TRUE;
}

// The classes the game uses: FileDispositionInfo (4) and FileEndOfFileInfo (6)
s32 w3_SetFileInformationByHandle(HANDLE h, s32 class_, void *info, u32 size) {
    if (class_ != 4 && class_ != 6) {
        w3win_red("SetFileInformationByHandle(%d)", class_);
        w3_SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    if (size < (class_ == 4 ? 1 : 8)) { w3_SetLastError(24); return FALSE; }  // ERROR_BAD_LENGTH
    File *f = (File *)w3h_get(h, H_FILE);
    if (!f) return FALSE;
    struct stat st;
    if (class_ == 4) {
        int no = !(f->access & SHARE_DELETE) || fstat(f->fd, &st) || w3win_attributes(&st) & FILE_ATTRIBUTE_READONLY;
        if (no) errno = EACCES; else f->delete_on_close = !!*(u8 *)info;
        return done_(f, no);
    }
    int no = !(f->access & SHARE_WRITE);
    if (no) errno = EACCES;
    return done_(f, no || ftruncate(f->fd, *(s64 *)info));
}

// ---- consoles: a terminal is not a Windows console; GetConsoleMode fails as for a redirected handle
s32 w3_GetConsoleMode(HANDLE h, u32 *mode) {
    (void)h;
    if (mode) *mode = 0;
    w3_SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

s32 w3_WriteConsoleW(HANDLE h, const WCHAR *s, u32 n, u32 *written, void *reserved) {
    (void)h; (void)s; (void)n; (void)reserved;
    if (written) *written = 0;
    w3_SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

void w3_OutputDebugStringA(const char *s) { if (s) fprintf(stderr, "debug: %s", s); }

void w3_OutputDebugStringW(const WCHAR *s) {
    if (!s) return;
    size_t n = w3_wcslen(s);
    char *b = malloc(3 * n + 1);
    w3_utf16_to_utf8(b, 3 * n + 1, s, n);
    fprintf(stderr, "debug: %s", b);
    free(b);
}
