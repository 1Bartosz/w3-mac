// Files by name: attributes, the directory search, making, deleting, copying and moving.
#include "w3win.h"
#include <copyfile.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/attr.h>
#include <unistd.h>
#include <wctype.h>
#include <xlocale.h>

// Every function fails the same way: the error, then FALSE
static s32 no(u32 e) { w3_SetLastError(e); return FALSE; }
static s32 no_errno(const char *host) { return no(errno == ENOENT ? w3win_missing(host) : w3win_error_of(errno)); }

// ---- attributes: READONLY is the owner's write permission, HIDDEN the flag of macOS. ARCHIVE is
// set on every file (Windows sets it on each write; nothing here clears it).
u32 w3win_attributes(const struct stat *st) {
    u32 a = S_ISDIR(st->st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    if (S_ISLNK(st->st_mode)) a |= FILE_ATTRIBUTE_REPARSE_POINT;
    if (S_ISREG(st->st_mode) && !(st->st_mode & S_IWUSR)) a |= FILE_ATTRIBUTE_READONLY;
    if (st->st_flags & UF_HIDDEN) a |= FILE_ATTRIBUTE_HIDDEN;
    return a;
}

FILETIME w3win_filetime(struct timespec t) {
    u64 v = 116444736000000000ull + (u64)t.tv_sec * 10000000ull + (u64)t.tv_nsec / 100;
    return (FILETIME){(u32)v, (u32)(v >> 32)};
}

static int find(const WCHAR *path, char host[HPATH], struct stat *st) {
    if (!w3win_host_path(host, path)) return 0;
    return !stat(host, st) || no_errno(host);
}

u32 w3_GetFileAttributesW(const WCHAR *path) {
    char host[HPATH];
    struct stat st;
    return find(path, host, &st) ? w3win_attributes(&st) : 0xFFFFFFFF;
}

typedef struct { u32 attributes; FILETIME made, read, written; u32 size_high, size_low; } FileData;
_Static_assert(sizeof(FileData) == 36, "WIN32_FILE_ATTRIBUTE_DATA");

static FileData data_of(const struct stat *st) {
    u64 size = S_ISDIR(st->st_mode) ? 0 : (u64)st->st_size;
    return (FileData){w3win_attributes(st), w3win_filetime(st->st_birthtimespec), w3win_filetime(st->st_atimespec),
                      w3win_filetime(st->st_mtimespec), (u32)(size >> 32), (u32)size};
}

s32 w3_GetFileAttributesExW(const WCHAR *path, s32 level, void *out) {
    char host[HPATH];
    struct stat st;
    if (level) return no(ERROR_INVALID_PARAMETER);
    if (!find(path, host, &st)) return FALSE;
    FileData d = data_of(&st);
    memcpy(out, &d, sizeof d);
    return TRUE;
}

s32 w3_SetFileAttributesW(const WCHAR *path, u32 a) {
    char host[HPATH];
    struct stat st;
    if (!find(path, host, &st)) return FALSE;
    u32 flags = a & FILE_ATTRIBUTE_HIDDEN ? st.st_flags | UF_HIDDEN : st.st_flags & ~(u32)UF_HIDDEN;
    mode_t mode = a & FILE_ATTRIBUTE_READONLY ? st.st_mode & ~0222u : st.st_mode | S_IWUSR;
    if (flags != st.st_flags && chflags(host, flags)) return no_errno(host);
    if (S_ISREG(st.st_mode) && mode != st.st_mode && chmod(host, mode & 07777)) return no_errno(host);
    return TRUE;
}

// ---- the directory search
typedef struct {  // WIN32_FIND_DATAW; the A form has CHAR names
    FileData d;
    u32 reserved[2];
    WCHAR name[260], short_name[14];
} FindW;
typedef struct { FileData d; u32 reserved[2]; char name[260], short_name[14]; } FindA;
_Static_assert(sizeof(FindW) == 592 && sizeof(FindA) == 320, "WIN32_FIND_DATA");

typedef struct { WCHAR name[260]; u16 key[260]; } Entry;  // key: upper case, the order of NTFS
typedef struct {
    Object o;
    char dir[HPATH];
    size_t count, next;
    Entry *list;
} Search;

static void search_destroy(Object *o) { free(((Search *)o)->list); free(o); }

static locale_t unicode;
static pthread_once_t unicode_once = PTHREAD_ONCE_INIT;
static void make_unicode(void) { unicode = newlocale(LC_CTYPE_MASK, "en_US.UTF-8", 0); }

static u16 upper(u16 c) {
    if (c < 128) return c >= 'a' && c <= 'z' ? c - 32 : c;
    pthread_once(&unicode_once, make_unicode);
    wint_t u = towupper_l(c, unicode);
    return u < 0x10000 ? (u16)u : c;
}

static int by_key(const void *a, const void *b) {
    const u16 *x = ((const Entry *)a)->key, *y = ((const Entry *)b)->key;
    while (*x && *x == *y) x++, y++;
    return *x - *y;
}

// The wildcards as NTFS gets them from Win32: > is "?" (at a dot or the end it matches nothing), the
// character " is a dot before a wildcard (also matches the end), < is the "*" of a final "*." (no dot)
static int matches(const u16 *p, const u16 *s) {
    for (; *p; p++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            for (;; s++) { if (matches(p + 1, s)) return 1; if (!*s) return 0; }
        }
        if (*p == '<') { while (*s && *s != '.') s++; return !*s; }
        if (*p == '>') { if (*s && *s != '.') s++; continue; }
        if (*p == '"' && !*s) continue;
        if (*s != (*p == '"' ? '.' : *p)) return 0;
        s++;
    }
    return !*s;
}

static int wild(const WCHAR *p) { for (; *p; p++) if (*p == '*' || *p == '?') return 1; return 0; }

static int add(Search *s, size_t *cap, const char *name, const u16 *pattern) {
    if (s->count == *cap) s->list = realloc(s->list, (*cap = *cap ? 2 * *cap : 32) * sizeof *s->list);
    Entry *e = &s->list[s->count];
    size_t n = strlen(name);
    if (w3_utf8_to_utf16(0, 0, name, n) > 259) { w3win_red("a file name over 259 characters is left out of the search"); return 0; }
    n = w3_utf8_to_utf16(e->name, 260, name, n);
    for (size_t i = 0; i <= n; i++) e->key[i] = upper(e->name[i]);
    // "." and ".." are found where an empty name would be: by "*." and "???", not by "*.txt" (Windows 11 26H2)
    static const u16 empty[1];
    if (pattern && !matches(pattern, strcmp(name, ".") && strcmp(name, "..") ? e->key : empty)) return 0;
    s->count++;
    return 1;
}

static void fill(FindW *out, const WCHAR *name, const struct stat *st) {
    memset(out, 0, sizeof *out);
    out->d = data_of(st);
    memcpy(out->name, name, 2 * w3_wcslen(name));
}

static int next(Search *s, FindW *out) {
    while (s->next < s->count) {
        Entry *e = &s->list[s->next++];
        char path[HPATH];
        size_t d = strlcpy(path, s->dir, sizeof path), n = w3_wcslen(e->name);
        if (d + 3 * n + 2 > sizeof path) continue;
        path[d] = '/';
        w3_utf16_to_utf8(path + d + 1, sizeof path - d - 1, e->name, n);
        struct stat st;
        if (stat(path, &st) && lstat(path, &st)) continue;  // deleted since
        fill(out, e->name, &st);
        return 1;
    }
    return 0;
}

static HANDLE find_first(const WCHAR *path, FindW *out) {
    WCHAR full[WPATH];
    size_t n;
    if (path && path[0] == '\\' && path[1] == '\\' && path[2] == '?' && path[3] == '\\') {
        n = w3_wcslen(path);
        if (n >= WPATH) { no(ERROR_FILENAME_EXCED_RANGE); return INVALID_HANDLE_VALUE; }
        memcpy(full, path, 2 * (n + 1));
    } else if (!(n = w3win_full_path(full, path))) {
        if (path && w3_GetLastError() == ERROR_INVALID_NAME) w3_SetLastError(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    size_t cut = n;
    while (cut && full[cut - 1] != '\\') cut--;
    if (cut == n) { no(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }  // "dir\"
    u16 pattern[WPATH];
    const WCHAR *p = full + cut;
    size_t k = n - cut, len = w3_wcslen(path);
    for (size_t i = 0; i <= k; i++)
        pattern[i] = p[i] == '?' ? '>' : p[i] == '.' && (p[i + 1] == '?' || p[i + 1] == '*') ? '"' : upper(p[i]);
    if (len > 1 && path[len - 1] == '.' && path[len - 2] == '*') {  // the dot went with the absolute form
        while (k && pattern[k - 1] == '.') k--;
        pattern[k] = 0;
        if (k) pattern[k - 1] = '<';
    }
    if (k == 3 && pattern[0] == '*' && pattern[1] == '"' && pattern[2] == '*') pattern[1] = 0;  // "*.*" is "*"

    Search *s = calloc(1, sizeof *s);
    s->o.type = H_FIND; s->o.refs = 1; s->o.destroy = search_destroy;
    size_t cap = 0;
    u32 e = 0;
    struct stat st;
    if (!wild(p)) {
        char host[HPATH];
        struct { u32 size; attrreference_t name; char text[1024]; } __attribute__((packed, aligned(4))) a;
        struct attrlist l = {.bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_NAME};
        if (!w3win_host_path(host, full)) e = w3_GetLastError();
        else if (stat(host, &st)) e = errno == ENOENT ? w3win_missing(host) : w3win_error_of(errno);
        else {
            char *slash = strrchr(host, '/');
            int named = !getattrlist(host, &l, &a, sizeof a, FSOPT_NOFOLLOW);  // the name as the disk has it
            if (add(s, &cap, named ? (char *)&a.name + a.name.attr_dataoffset : slash + 1, 0)) {
                // another name than the one asked for: the game's folder, laid over C: under its Windows name
                int same = !memcmp(s->list[0].key, pattern, 2 * (k + 1));
                fill(out, same || k > 259 ? s->list[0].name : p, &st);
                s->next = 1;  // nothing more to find
            } else e = ERROR_FILE_NOT_FOUND;
        }
    } else {
        full[cut] = 0;
        size_t drive = full[0] == '\\' ? 4 : 0;
        DIR *d = 0;
        if (!w3win_host_path(s->dir, full)) e = w3_GetLastError();
        else if (!(d = opendir(s->dir))) e = errno == ENOENT ? ERROR_PATH_NOT_FOUND : errno == ENOTDIR ? ERROR_DIRECTORY : w3win_error_of(errno);
        else {
            size_t dots = 0;
            if (cut > drive + 3) { dots = (size_t)add(s, &cap, ".", pattern); dots += (size_t)add(s, &cap, "..", pattern); }
            for (struct dirent *x; (x = readdir(d));) {
                // files macOS makes on its own: attributes beside a file on exFAT and SMB ("._a.bundle"), Finder's
                if (!strncmp(x->d_name, "._", 2) || !strcmp(x->d_name, ".DS_Store")) continue;
                if (strcmp(x->d_name, ".") && strcmp(x->d_name, "..")) add(s, &cap, x->d_name, pattern);
            }
            closedir(d);
            if (s->count > dots) qsort(s->list + dots, s->count - dots, sizeof *s->list, by_key);
        }
    }
    if (!e && !s->next && !next(s, out)) e = ERROR_FILE_NOT_FOUND;
    HANDLE h = e ? 0 : w3h_new(&s->o);
    if (h) return h;
    w3h_put(&s->o);
    if (e) w3_SetLastError(e);
    return INVALID_HANDLE_VALUE;
}

static int find_next(HANDLE h, FindW *out) {
    Search *s = (Search *)w3h_get(h, H_FIND);
    if (!s) return 0;
    int ok = next(s, out);
    w3h_put(&s->o);
    return ok || no(ERROR_NO_MORE_FILES);
}

static void narrow(FindA *a, const FindW *w) {
    memset(a, 0, sizeof *a);
    a->d = w->d;
    if (w3_utf16_to_utf8(0, 0, w->name, w3_wcslen(w->name)) > 259) w3win_red("a file name over 259 bytes in an A search");
    w3_utf16_to_utf8(a->name, sizeof a->name, w->name, w3_wcslen(w->name));
}

HANDLE w3_FindFirstFileW(const WCHAR *path, void *out) { return find_first(path, out); }

HANDLE w3_FindFirstFileExW(const WCHAR *path, s32 level, void *out, s32 op, void *filter, u32 flags) {
    if (level < 0 || level > 1 || op < 0 || op > 1 || filter) { no(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    if (flags & ~2u) w3win_red("FindFirstFileExW: flags %#x", flags);  // 2: a larger buffer
    return find_first(path, out);  // op 1 (folders only) is a hint, which a file system may ignore; the game gives 0
}

HANDLE w3_FindFirstFileA(const char *path, void *out) {
    FindW f;
    WCHAR *w = w3win_wide(path);
    HANDLE h = find_first(w, &f);
    free(w);
    if (h != INVALID_HANDLE_VALUE) narrow(out, &f);
    return h;
}

s32 w3_FindNextFileW(HANDLE h, void *out) { return find_next(h, out); }

s32 w3_FindNextFileA(HANDLE h, void *out) {
    FindW f;
    if (!find_next(h, &f)) return FALSE;
    narrow(out, &f);
    return TRUE;
}

s32 w3_FindClose(HANDLE h) {
    Object *o = w3h_get(h, H_FIND);
    if (!o) return FALSE;
    w3h_put(o);
    return w3_CloseHandle(h);
}

// ---- directories
s32 w3_CreateDirectoryW(const WCHAR *path, void *security) {
    (void)security;
    char host[HPATH];
    if (!w3win_host_path(host, path)) return FALSE;
    if (!mkdir(host, 0755)) return TRUE;
    return no(errno == ENOENT ? ERROR_PATH_NOT_FOUND : w3win_error_of(errno));
}

s32 w3_CreateDirectoryExW(const WCHAR *like, const WCHAR *path, void *security) {
    char host[HPATH];
    struct stat st;
    if (!find(like, host, &st)) return FALSE;
    return S_ISDIR(st.st_mode) ? w3_CreateDirectoryW(path, security) : no(ERROR_DIRECTORY);
}

s32 w3_RemoveDirectoryW(const WCHAR *path) {
    char host[HPATH];
    struct stat st;
    if (!find(path, host, &st)) return FALSE;
    if (!S_ISDIR(st.st_mode)) return no(ERROR_DIRECTORY);
    return !rmdir(host) || no_errno(host);
}

// ---- deleting, copying, moving
s32 w3_DeleteFileW(const WCHAR *path) {
    char host[HPATH];
    struct stat st;
    if (!find(path, host, &st)) return FALSE;
    if (w3win_attributes(&st) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) return no(ERROR_ACCESS_DENIED);
    if (!w3win_shared(&st, SHARE_DELETE)) return no(ERROR_SHARING_VIOLATION);
    return !unlink(host) || no_errno(host);
}

// Contents, attributes and the time of the last write, as CopyFile does
static int copy(const char *from, const char *to, int exclusive) {
    return !copyfile(from, to, 0, COPYFILE_DATA | COPYFILE_STAT | COPYFILE_XATTR | (exclusive ? COPYFILE_EXCL : 0));
}

s32 w3_CopyFileW(const WCHAR *from, const WCHAR *to, s32 fail_if_exists) {
    char a[HPATH], b[HPATH];
    struct stat s, t;
    if (!find(from, a, &s)) return FALSE;
    if (S_ISDIR(s.st_mode)) return no(ERROR_ACCESS_DENIED);
    if (!w3win_shared(&s, SHARE_READ)) return no(ERROR_SHARING_VIOLATION);
    if (!w3win_host_path(b, to)) return FALSE;
    if (!stat(b, &t)) {
        if (S_ISDIR(t.st_mode)) return no(ERROR_ACCESS_DENIED);
        if (fail_if_exists) return no(ERROR_FILE_EXISTS);
        if (t.st_ino == s.st_ino && t.st_dev == s.st_dev) return no(ERROR_SHARING_VIOLATION);
        if (w3win_attributes(&t) & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN)) return no(ERROR_ACCESS_DENIED);
        if (!w3win_shared(&t, SHARE_WRITE)) return no(ERROR_SHARING_VIOLATION);
    }
    if (copy(a, b, fail_if_exists)) return TRUE;
    return no(errno == ENOENT ? ERROR_PATH_NOT_FOUND : errno == EEXIST ? ERROR_FILE_EXISTS : w3win_error_of(errno));
}

s32 w3_CopyFileA(const char *from, const char *to, s32 fail_if_exists) {
    WCHAR *a = w3win_wide(from), *b = w3win_wide(to);
    s32 r = w3_CopyFileW(a, b, fail_if_exists);
    free(a);
    free(b);
    return r;
}

#define MOVEFILE_REPLACE_EXISTING 1u
#define MOVEFILE_COPY_ALLOWED 2u
#define MOVEFILE_WRITE_THROUGH 8u

s32 w3_MoveFileExW(const WCHAR *from, const WCHAR *to, u32 flags) {
    char a[HPATH], b[HPATH];
    struct stat s, t;
    if (flags & ~(MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH) || !to) {
        w3win_red("MoveFileExW: flags %#x%s", flags, to ? "" : ", no new name");
        return no(ERROR_NOT_SUPPORTED);
    }
    if (!find(from, a, &s)) return FALSE;
    if (!w3win_shared(&s, SHARE_DELETE)) return no(ERROR_SHARING_VIOLATION);
    if (!w3win_host_path(b, to)) return FALSE;
    int replace = !!(flags & MOVEFILE_REPLACE_EXISTING);
    if (!stat(b, &t)) {
        if (t.st_ino == s.st_ino && t.st_dev == s.st_dev) replace = 1;  // the same file: a change of case
        else if (!replace) return no(ERROR_ALREADY_EXISTS);
        else if (w3win_attributes(&t) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY) || !w3win_shared(&t, SHARE_DELETE)) return no(ERROR_ACCESS_DENIED);
    }
    int r = replace ? rename(a, b) : renamex_np(a, b, RENAME_EXCL);
    if (r && !replace && errno == ENOTSUP) r = rename(a, b);  // a file system without RENAME_EXCL; b was checked above
    if (!r) return TRUE;
    if (errno == EXDEV && flags & MOVEFILE_COPY_ALLOWED && S_ISREG(s.st_mode)) {
        if (copy(a, b, !replace) && !unlink(a)) return TRUE;
    }
    return no(errno == ENOENT ? ERROR_PATH_NOT_FOUND : w3win_error_of(errno));
}

s32 w3_ReplaceFileW(const WCHAR *old, const WCHAR *new_, const WCHAR *backup, u32 flags, void *exclude, void *reserved) {
    (void)flags; (void)exclude; (void)reserved;
    char o[HPATH], n[HPATH], b[HPATH];
    struct stat s, t;
    if (!find(old, o, &s) || !find(new_, n, &t)) return FALSE;
    if (w3win_attributes(&s) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) return no(ERROR_ACCESS_DENIED);
    if (!w3win_shared(&s, SHARE_DELETE) || !w3win_shared(&t, SHARE_DELETE)) return no(ERROR_SHARING_VIOLATION);
    if (backup) {
        if (!w3win_host_path(b, backup)) return FALSE;
        if (rename(o, b)) return no_errno(o);
    }
    if (!rename(n, o)) return TRUE;
    int e = errno;
    if (backup) rename(b, o);
    errno = e;
    return no_errno(n);
}
