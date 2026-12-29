// Windows paths on the host's disk.
//
// Drive C: is a folder of the port (data_dir/drive_c), and the game's folder is laid over it: every
// path the game can name lies under one of the two, so it cannot reach the rest of the Mac. There
// is no other drive. The user's folder is C:\Users\w3 (the saves go under it).
//
// Win32 rules: "/" is "\", "." and ".." are resolved in the text, dots and spaces at the end go.
// A path that starts with exactly \\?\ skips all that; //?/ (what mod.io makes of it) does not.
#include "w3win.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/resource.h>
#include <unistd.h>

#define EXE_TAIL "\\bin\\x64_dx12\\"  // the exe's folder inside the installation

static char drive_c[HPATH], game_host[HPATH], exe_host[HPATH];
static char game_win[WPATH];         // the folder laid over C:, "C:\witcher3", in UTF-8
static int drive_cased, game_cased;  // the volume tells case apart
static WCHAR cwd[WPATH];             // without the last "\", except "C:\"
static pthread_mutex_t cwd_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static int make_dirs(const char *path) {
    char p[HPATH];
    if (strlcpy(p, path, sizeof p) >= sizeof p) return -1;
    for (char *s = p + 1;; s++) {
        if (*s != '/' && *s) continue;
        char c = *s;
        *s = 0;
        if (mkdir(p, 0755) && errno != EEXIST) return -1;
        if (!c) return 0;
        *s = c;
    }
}

void w3win_game_files(const char **folder, const char **exe) { *folder = game_host; *exe = exe_host; }

const char *w3win_files_init(const WCHAR *image, const char *host_image, const char *game_dir, const char *data_dir) {
    char win[WPATH], host[HPATH], data[HPATH];
    w3_utf16_to_utf8(win, sizeof win, image, w3_wcslen(image));
    if (strncasecmp(win, "C:\\", 3)) return "the exe's Windows path must start with C:\\";
    if (!realpath(host_image, host)) return "cannot resolve the exe's path";
    strlcpy(exe_host, host, sizeof exe_host);
    char *wt = strrchr(win, '\\') + 1, *ht = strrchr(host, '/') + 1;
    *wt = *ht = 0;  // the folders, with the separator at the end
    size_t tail = strlen(EXE_TAIL), n = strlen(win), h = strlen(host);
    int installed = n > tail && !strcasecmp(win + n - tail, EXE_TAIL);
    if (installed && (game_dir || (h > tail && !strcasecmp(host + h - tail, "/bin/x64_dx12/")))) {
        win[n - tail] = 0;                  // C:\witcher3
        host[h > tail ? h - tail : 0] = 0;  // replaced below when game_dir is given
    } else {
        if (n > 3) win[n - 1] = 0;
        host[h - 1] = 0;
    }
    if (game_dir && !realpath(game_dir, host)) return "cannot resolve the game's folder";
    strlcpy(game_win, strlen(win) > 3 ? win : "", sizeof game_win);  // an exe in C:\ itself: no folder to lay over
    strlcpy(game_host, host, sizeof game_host);

    if (data_dir) strlcpy(data, data_dir, sizeof data);
    else {
        const char *home = getenv("HOME");
        if (!home) return "HOME is not set: give the data folder";
        snprintf(data, sizeof data, "%s/Library/Application Support/w3", home);
    }
    char temp[HPATH];
    snprintf(temp, sizeof temp, "%s/drive_c/Users/w3/AppData/Local/Temp", data);
    if (make_dirs(temp)) return "cannot make the data folder";
    strlcat(data, "/drive_c", sizeof data);
    if (!realpath(data, drive_c)) return "cannot resolve the data folder";
    drive_cased = pathconf(drive_c, _PC_CASE_SENSITIVE) == 1;
    game_cased = pathconf(game_host, _PC_CASE_SENSITIVE) == 1;

    n = w3_wcslen(image);
    while (n && image[n - 1] != '\\') n--;
    if (n > 3) n--;
    memcpy(cwd, image, 2 * n);
    cwd[n] = 0;
    // macOS starts a program with 256 descriptors; the game keeps its bundles open
    struct rlimit r;
    if (!getrlimit(RLIMIT_NOFILE, &r) && r.rlim_cur < 10240) {
        r.rlim_cur = r.rlim_max < 10240 ? r.rlim_max : 10240;
        setrlimit(RLIMIT_NOFILE, &r);
    }
    return 0;
}

static void check_init(void) {
    if (!drive_c[0]) w3_red(0, 0, "a file function before w3win_files_init");
}

// ---- errors
u32 w3win_error_of(int e) {
    switch (e) {
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EMFILE: case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case EACCES: case EPERM: case EISDIR: return ERROR_ACCESS_DENIED;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EXDEV: return ERROR_NOT_SAME_DEVICE;
    case EROFS: return ERROR_WRITE_PROTECT;
    case EPIPE: return ERROR_BROKEN_PIPE;
    case ENOSPC: case EDQUOT: return ERROR_DISK_FULL;
    case ENAMETOOLONG: return ERROR_INVALID_NAME;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case EFAULT: return ERROR_NOACCESS;
    case EIO: return ERROR_IO_DEVICE;
    default: return ERROR_INVALID_PARAMETER;
    }
}

u32 w3win_missing(const char *host) {
    char p[HPATH];
    strlcpy(p, host, sizeof p);
    char *s = strrchr(p, '/');
    struct stat st;
    if (!s || s == p) return ERROR_FILE_NOT_FOUND;
    *s = 0;
    return !stat(p, &st) && S_ISDIR(st.st_mode) ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND;
}

// ---- the absolute form
static int sep(WCHAR c) { return c == '\\' || c == '/'; }
static int letter(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int drive_is_c(WCHAR c) { return c == 'c' || c == 'C'; }
static int verbatim(const WCHAR *p) { return p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\'; }

static int same_word(const WCHAR *p, const char *word) {
    for (; *word; p++, word++) if ((*p | 0x20) != (*word | 0x20)) return 0;
    return !*p;
}

// Appends the components of in to out, whose first root units stay. 0 when it does not fit.
static int append(WCHAR *out, size_t *n, size_t root, const WCHAR *in) {
    while (*in) {
        while (sep(*in)) in++;
        const WCHAR *s = in;
        while (*in && !sep(*in)) in++;
        size_t k = (size_t)(in - s);
        int last = !*in;
        if (!k) break;
        if (k == 1 && s[0] == '.') continue;
        if (k == 2 && s[0] == '.' && s[1] == '.') {
            if (*n > root) (*n)--;  // the separator at the end
            while (*n > root && out[*n - 1] != '\\') (*n)--;
            continue;
        }
        if (last) while (k && (s[k - 1] == '.' || s[k - 1] == ' ')) k--;
        else if (k > 1 && s[k - 1] == '.' && s[k - 2] != '.') k--;
        if (*n + k + 2 > WPATH) return 0;
        memcpy(out + *n, s, 2 * k);
        *n += k;
        if (!last) out[(*n)++] = '\\';
    }
    return 1;
}

size_t w3win_full_path(WCHAR out[WPATH], const WCHAR *p) {
    pthread_once(&once, check_init);
    size_t n = 0, root;
    const WCHAR *end = p ? p + w3_wcslen(p) : 0;
    while (end && end > p && end[-1] == ' ') end--;
    if (!p || end == p) { w3_SetLastError(p ? ERROR_INVALID_NAME : ERROR_INVALID_PARAMETER); return 0; }
    if (same_word(p, "nul") || same_word(p, "nul:")) {
        static const WCHAR nul[] = {'\\', '\\', '.', '\\', 0};
        memcpy(out, nul, 8);
        memcpy(out + 4, p, 6);
        out[7] = 0;
        return 7;
    }
    int relative = 0, up = 0;
    if (sep(p[0]) && sep(p[1]) && (p[2] == '?' || p[2] == '.') && sep(p[3])) {
        out[0] = out[1] = out[3] = '\\';
        out[2] = p[2];
        n = 4;
        p += 4;
        if (letter(p[0]) && p[1] == ':' && sep(p[2])) { out[n++] = p[0]; out[n++] = ':'; out[n++] = '\\'; p += 3; }
        root = n;
    } else if (sep(p[0]) && sep(p[1])) {  // \\server\share
        out[0] = out[1] = '\\';
        n = root = 2;
        p += 2;
    } else if (letter(p[0]) && p[1] == ':' && sep(p[2])) {
        out[0] = p[0]; out[1] = ':'; out[2] = '\\';
        n = root = 3;
        p += 3;
    } else if (letter(p[0]) && p[1] == ':' && !drive_is_c(p[0])) {  // D:name: its current folder is the root
        out[0] = p[0]; out[1] = ':'; out[2] = '\\';
        n = root = 3;
        p += 2;
    } else {
        if (letter(p[0]) && p[1] == ':') p += 2;
        relative = 1;
        up = sep(p[0]);
        pthread_mutex_lock(&cwd_lock);
        n = up ? 3 : w3_wcslen(cwd);
        memcpy(out, cwd, 2 * n);
        pthread_mutex_unlock(&cwd_lock);
        root = 3;
        if (n > root) out[n++] = '\\';
    }
    size_t base = n;
    if (!append(out, &n, root, p)) { w3_SetLastError(ERROR_FILENAME_EXCED_RANGE); return 0; }
    // "." and ".." at the end, and the current folder itself, lose the separator; "dir\" keeps it
    if (n > root && out[n - 1] == '\\') {
        const WCHAR *e = p + w3_wcslen(p);
        if (!(e > p && sep(e[-1])) || (relative && !up && n == base && e == p)) n--;
    }
    out[n] = 0;
    return n;
}

// ---- the host file
// Rewrites the components of path after root with the names on the disk, ignoring case (ASCII and
// what the locale-free strcasecmp covers); stops at the first one that is missing. Returns path.
char *w3win_match_case(char *path, size_t root) {
    char *s = path + root;
    while (*s == '/') s++;
    while (*s) {
        char *e = s + strcspn(s, "/"), keep = *e;
        struct stat st;
        *e = 0;
        if (lstat(path, &st)) {
            char c = s[-1];
            s[-1] = 0;
            DIR *d = opendir(*path ? path : "/");
            s[-1] = c;
            int found = 0;
            for (struct dirent *x; d && !found && (x = readdir(d));)
                if (strlen(x->d_name) == (size_t)(e - s) && !strcasecmp(x->d_name, s)) { memcpy(s, x->d_name, (size_t)(e - s)); found = 1; }
            if (d) closedir(d);
            if (!found) { *e = keep; return path; }
        }
        *e = keep;
        s = e;
        while (*s == '/') s++;
    }
    return path;
}

static int bad_char(WCHAR c) { return c < 32 || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' || c == ':'; }

int w3win_host_path(char out[HPATH], const WCHAR *path) {
    WCHAR full[WPATH], *p = full;
    pthread_once(&once, check_init);
    if (path && verbatim(path)) {  // taken as it is: "/", "." and ".." are no more than bad names
        size_t n = w3_wcslen(path);
        if (n >= WPATH) { w3_SetLastError(ERROR_FILENAME_EXCED_RANGE); return 0; }
        memcpy(full, path, 2 * (n + 1));
        for (WCHAR *s = full + 4; *s; s++) {
            int dots = s[0] == '.' && s[-1] == '\\' ? 1 + (s[1] == '.') : 0;
            if (*s == '/' || (dots && (!s[dots] || s[dots] == '\\')) || (*s == '\\' && s[1] == '\\')) { w3_SetLastError(ERROR_INVALID_NAME); return 0; }
        }
    } else if (!w3win_full_path(full, path)) {
        if (w3_GetLastError() == ERROR_INVALID_NAME) w3_SetLastError(ERROR_PATH_NOT_FOUND);  // "" names nothing to open
        return 0;
    }
    if (p[0] == '\\' && p[1] == '\\') {
        if (p[2] != '?' && p[2] != '.') {
            w3win_red("a network path: there is no network");
            w3_SetLastError(ERROR_BAD_NETPATH);
            return 0;
        }
        p += 4;
        if (same_word(p, "nul")) { strlcpy(out, "/dev/null", HPATH); return 1; }
    }
    if (!letter(p[0]) || p[1] != ':' || p[2] != '\\') { w3_SetLastError(ERROR_FILE_NOT_FOUND); return 0; }  // \\.\PhysicalDrive0
    if (!drive_is_c(p[0])) { w3_SetLastError(ERROR_PATH_NOT_FOUND); return 0; }
    for (const WCHAR *s = p + 2; *s; s++) if (bad_char(*s)) { w3_SetLastError(ERROR_INVALID_NAME); return 0; }

    char u[3 * WPATH];
    size_t n = w3_utf16_to_utf8(u, sizeof u, p, w3_wcslen(p)), g = strlen(game_win);
    int slash = n > 3 && u[n - 1] == '\\';
    while (n > 3 && u[n - 1] == '\\') u[--n] = 0;
    int game = g && !strncasecmp(u, game_win, g) && (!u[g] || u[g] == '\\');
    const char *base = game ? game_host : drive_c, *rest = u + (game ? g : 2);
    size_t b = strlen(base);
    if ((size_t)snprintf(out, HPATH, "%s%s", base, strcmp(rest, "\\") ? rest : "") >= HPATH) { w3_SetLastError(ERROR_FILENAME_EXCED_RANGE); return 0; }
    for (char *s = out + b; *s; s++) if (*s == '\\') *s = '/';
    if (game ? game_cased : drive_cased) w3win_match_case(out, b);
    struct stat st;
    if (slash && !stat(out, &st) && !S_ISDIR(st.st_mode)) { w3_SetLastError(ERROR_DIRECTORY); return 0; }  // "file.txt\\"
    return 1;
}

WCHAR *w3win_wide(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s);
    WCHAR *w = malloc(2 * (n + 1));
    w3_utf8_to_utf16(w, n + 1, s, n);
    return w;
}

// ---- the functions. Lengths: without the terminator when it fits, with it when it does not.
static u32 give_w(const WCHAR *s, size_t n, u32 size, WCHAR *out) {
    if (n >= size) return (u32)n + 1;
    memcpy(out, s, 2 * n);
    out[n] = 0;
    return (u32)n;
}

static u32 give_a(const WCHAR *s, size_t n, u32 size, char *out) {
    char u[3 * WPATH];
    size_t k = w3_utf16_to_utf8(u, sizeof u, s, n);
    if (k >= size) return (u32)k + 1;
    memcpy(out, u, k + 1);
    return (u32)k;
}

static int device(WCHAR third, size_t n) { return third == '.' && n == 7; }  // \\.\nul has no file part

u32 w3_GetFullPathNameW(const WCHAR *path, u32 size, WCHAR *out, WCHAR **part) {
    WCHAR f[WPATH];
    if (part) *part = 0;
    size_t n = w3win_full_path(f, path);
    if (!n) return 0;
    u32 r = give_w(f, n, size, out);
    if (part && r < size && out[n - 1] != '\\' && !device(out[2], n)) {
        while (n && out[n - 1] != '\\') n--;
        *part = out + n;
    }
    return r;
}

u32 w3_GetFullPathNameA(const char *path, u32 size, char *out, char **part) {
    WCHAR f[WPATH], *w = w3win_wide(path);
    if (part) *part = 0;
    size_t n = w3win_full_path(f, w);
    free(w);
    if (!n) return 0;
    u32 r = give_a(f, n, size, out);
    if (part && r < size && out[r - 1] != '\\' && !device((u8)out[2], n)) *part = strrchr(out, '\\') + 1;
    return r;
}

static size_t get_cwd(WCHAR out[WPATH]) {
    pthread_once(&once, check_init);
    pthread_mutex_lock(&cwd_lock);
    size_t n = w3_wcslen(cwd);
    memcpy(out, cwd, 2 * (n + 1));
    pthread_mutex_unlock(&cwd_lock);
    return n;
}

u32 w3_GetCurrentDirectoryW(u32 size, WCHAR *out) { WCHAR d[WPATH]; size_t n = get_cwd(d); return give_w(d, n, size, out); }
u32 w3_GetCurrentDirectoryA(u32 size, char *out) { WCHAR d[WPATH]; size_t n = get_cwd(d); return give_a(d, n, size, out); }

s32 w3_SetCurrentDirectoryW(const WCHAR *path) {
    WCHAR f[WPATH];
    char host[HPATH];
    struct stat st;
    if (!w3win_host_path(host, path)) return FALSE;
    size_t n = w3win_full_path(f, path);
    if (!n) return FALSE;
    if (stat(host, &st)) { w3_SetLastError(errno == ENOENT ? w3win_missing(host) : w3win_error_of(errno)); return FALSE; }
    if (!S_ISDIR(st.st_mode)) { w3_SetLastError(ERROR_DIRECTORY); return FALSE; }
    const WCHAR *d = f[0] == '\\' ? f + 4 : f;  // \\?\C:\x: the folder is the same
    n = w3_wcslen(d);
    while (n > 3 && d[n - 1] == '\\') n--;
    pthread_mutex_lock(&cwd_lock);
    memcpy(cwd, d, 2 * n);
    cwd[n] = 0;
    pthread_mutex_unlock(&cwd_lock);
    return TRUE;
}

s32 w3_SetCurrentDirectoryA(const char *path) {
    WCHAR *w = w3win_wide(path);
    s32 r = w3_SetCurrentDirectoryW(w);
    free(w);
    return r;
}

u32 w3_GetTempPathW(u32 size, WCHAR *out) {
    WCHAR t[64];
    size_t n = w3_utf8_to_utf16(t, 64, TEMP_DIR, strlen(TEMP_DIR));
    return give_w(t, n, size, out);
}

u32 w3_GetTempPathA(u32 size, char *out) {
    size_t n = strlen(TEMP_DIR);
    if (n >= size) return (u32)n + 1;
    memcpy(out, TEMP_DIR, n + 1);
    return (u32)n;
}
