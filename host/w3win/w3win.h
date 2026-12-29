// w3win: the Win32 functions of the game on macOS.
//
// Each import is a native w3_<name> with the signature recomp/thunks.py gives it from
// host/win32.sigs: integers by class (u32, s32, u64), pointers as void * or the Windows types of
// host/win.h. Game and host share one address space, so a game pointer is a host pointer.
//
// Only what the game imports or asks for goes here.
// A case the game takes and this code does not handle logs a line that starts with "[RED] ".
#pragma once
#include "../win.h"
#include "w3rt.h"
#include <stdio.h>

// ---- errors (the TEB field: runtime/teb.c)
void w3_SetLastError(u32);
u32 w3_GetLastError(void);
enum {
    ERROR_SUCCESS = 0, ERROR_FILE_NOT_FOUND = 2, ERROR_PATH_NOT_FOUND = 3, ERROR_TOO_MANY_OPEN_FILES = 4, ERROR_ACCESS_DENIED = 5,
    ERROR_INVALID_HANDLE = 6, ERROR_NOT_ENOUGH_MEMORY = 8, ERROR_INVALID_DATA = 13, ERROR_OUTOFMEMORY = 14, ERROR_NOT_SAME_DEVICE = 17,
    ERROR_NO_MORE_FILES = 18, ERROR_WRITE_PROTECT = 19, ERROR_SHARING_VIOLATION = 32, ERROR_HANDLE_EOF = 38, ERROR_NOT_SUPPORTED = 50,
    ERROR_BAD_NETPATH = 53, ERROR_FILE_EXISTS = 80, ERROR_INVALID_PARAMETER = 87, ERROR_BROKEN_PIPE = 109, ERROR_DISK_FULL = 112,
    ERROR_CALL_NOT_IMPLEMENTED = 120, ERROR_INSUFFICIENT_BUFFER = 122, ERROR_INVALID_NAME = 123, ERROR_NEGATIVE_SEEK = 131,
    ERROR_DIR_NOT_EMPTY = 145, ERROR_ALREADY_EXISTS = 183, ERROR_ENVVAR_NOT_FOUND = 203, ERROR_FILENAME_EXCED_RANGE = 206,
    ERROR_DIRECTORY = 267, ERROR_NOACCESS = 998, ERROR_IO_DEVICE = 1117, ERROR_NO_UNICODE_TRANSLATION = 1113, ERROR_TIMEOUT = 1460,
    ERROR_INVALID_WINDOW_HANDLE = 1400, ERROR_CLASS_ALREADY_EXISTS = 1410, ERROR_CLASS_DOES_NOT_EXIST = 1411,
};

// "[RED] w3win: ..." once per call site of the host (the same text is not repeated)
void w3win_red(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// ---- handles (handles.c)
// A kernel object: thread, event, mutex, semaphore, file, search. Handles are multiples of 4, as on
// Windows; the pseudo-handles of GetCurrentProcess (-1) and GetCurrentThread (-2) are not in the table.
typedef enum { H_NONE, H_THREAD, H_EVENT, H_MUTEX, H_SEMAPHORE, H_FILE, H_FIND, H_MAPPING } HandleType;
typedef struct Object Object;
typedef struct { struct Waiting *first, *last; } Waiters;  // sync.c: the waits for an object, the oldest first
struct Object {
    HandleType type;
    int refs;                       // handles to it, and the runtime's own references
    void (*destroy)(Object *);      // when the last reference goes
    Waiters waiters;
};
HANDLE w3h_new(Object *);           // a new handle to o (takes one reference)
Object *w3h_get(HANDLE, HandleType); // with a reference (w3h_put it), or 0 with ERROR_INVALID_HANDLE
void w3h_put(Object *);
s32 w3_CloseHandle(HANDLE);
#define PSEUDO_PROCESS ((HANDLE)-1)
#define PSEUDO_THREAD ((HANDLE)-2)

// ---- waits (sync.c): what WaitForSingleObject and WaitForMultipleObjects can wait for
enum { WAIT_OBJECT_0 = 0, WAIT_ABANDONED_0 = 0x80, WAIT_TIMEOUT_ = 0x102, WAIT_FAILED = 0xFFFFFFFF };
#define INFINITE 0xFFFFFFFFu
s32 w3_SetEvent(HANDLE);
s32 w3_ResetEvent(HANDLE);
HANDLE w3_CreateEventW(void *attr, s32 manual, s32 initial, const WCHAR *name);
HANDLE w3_CreateSemaphoreW(void *attr, s32 initial, s32 max, const WCHAR *name);
s32 w3_ReleaseSemaphore(HANDLE, s32 n, s32 *previous);
u32 w3_WaitForSingleObject(HANDLE, u32 ms);
void *w3win_view(void *hwnd);  // window.c: the NSView of a window, for the graphics library
void w3win_screen(double *shortest, double *step);  // window_appkit.m: for how long the screen can show a picture
void w3win_hud(int on, double now, int w, int h, int generation);  // hud.m: the numbers over the picture
long w3win_pictures(void);  // window_appkit.m: how many pictures have come on the screen, or were dropped on the way
void w3win_picture(void *hwnd, int w, int h);  // the size of the picture in it, which keeps its shape there; 0: it fills the window
void w3win_pointer_to_game(int *x, int *y);    // a place on the screen: to what the game takes it for, and back
void w3win_pointer_from_game(int *x, int *y);

// ---- text (text.c)
size_t w3_wcslen(const WCHAR *);
// UTF-16 <-> UTF-8 for host paths and logs; out always ends in 0 when size > 0; returns the length
size_t w3_utf16_to_utf8(char *out, size_t size, const WCHAR *in, size_t n);
size_t w3_utf8_to_utf16(WCHAR *out, size_t size, const char *in, size_t n);

// ---- paths (path.c): the Windows paths of the game on the host's disk
#define WPATH 4096                  // longest Windows path handled, in UTF-16 units with the terminator
#define HPATH 4096                  // longest host path, in bytes
#define TEMP_DIR "C:\\Users\\w3\\AppData\\Local\\Temp\\"
// Where the game and its data are: image is the exe's Windows path, host_image its file; game_dir
// (or 0) holds the whole installation; data_dir (or 0: ~/Library/Application Support/w3) holds drive C:.
// Called once before the game starts; 0, or what is wrong.
const char *w3win_files_init(const WCHAR *image, const char *host_image, const char *game_dir, const char *data_dir);
// The absolute form GetFullPathNameW gives, without the terminator in the length; 0 with the error set.
size_t w3win_full_path(WCHAR out[WPATH], const WCHAR *path);
// The host file of a Windows path, for a function that opens or names it: 1, or 0 with the error set.
// An existing file comes with the case it has on the disk, a missing one with the case given.
int w3win_host_path(char out[HPATH], const WCHAR *path);
void w3win_game_files(const char **folder, const char **exe);  // the installation and the exe, for the graphics library
char *w3win_match_case(char *path, size_t root);  // path[root..] as the disk spells it (case-sensitive volumes)
u32 w3win_error_of(int e);                       // errno -> a Windows error
u32 w3win_missing(const char *host);             // ENOENT: ERROR_PATH_NOT_FOUND when its folder is missing too, or ERROR_FILE_NOT_FOUND
WCHAR *w3win_wide(const char *s);                // for the A functions: malloc'd UTF-16, 0 for 0

// ---- files (file.c)
#include <sys/stat.h>
enum { FILE_ATTRIBUTE_READONLY = 1, FILE_ATTRIBUTE_HIDDEN = 2, FILE_ATTRIBUTE_DIRECTORY = 0x10, FILE_ATTRIBUTE_ARCHIVE = 0x20,
       FILE_ATTRIBUTE_NORMAL = 0x80, FILE_ATTRIBUTE_REPARSE_POINT = 0x400 };
u32 w3win_attributes(const struct stat *);
FILETIME w3win_filetime(struct timespec);
enum { SHARE_READ = 1, SHARE_WRITE = 2, SHARE_DELETE = 4 };  // FILE_SHARE_*, and the access they are about
int w3win_shared(const struct stat *, u32 want);  // 1 when every open handle of that file shares that access
int w3win_menu_file(const char *path, int fd);  // menu.c: a changed copy to read in its place, or -1
