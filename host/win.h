// Windows types for host code that implements imports (w3_<name> of recomp/thunks.py).
//
// Sizes are those of Win64 (LLP64), not of macOS (LP64): LONG and ULONG are 32 bits, while long
// on macOS is 64, so never write long for a Windows type. WCHAR is UTF-16. Handles are opaque
// 64-bit values; pointers are the same in both worlds (one address space), so a game pointer is
// used as a host pointer directly.
//
// Structures here are only those whose layout the host reads or writes; each has its Win64 size
// checked. Their fields are naturally aligned the same way on both sides.
#pragma once
#include "../runtime/ctx.h"

typedef u8 BYTE, BOOLEAN, UCHAR;
typedef char CHAR;
typedef u16 WORD, USHORT, WCHAR, ATOM, LANGID;
typedef s16 SHORT;
typedef u32 DWORD, ULONG, UINT, LCID;
typedef s32 LONG, INT, BOOL, HRESULT, NTSTATUS;
typedef u64 ULONGLONG, DWORD64, QWORD, SIZE_T, ULONG_PTR, UINT_PTR, DWORD_PTR, WPARAM;
typedef s64 LONGLONG, LONG64, SSIZE_T, LONG_PTR, INT_PTR, LPARAM, LRESULT;
typedef f32 FLOAT;

typedef u64 HANDLE, HMODULE, HINSTANCE, HWND, HDC, HICON, HCURSOR, HBRUSH, HMENU, HGDIOBJ, HKEY, HLOCAL, HGLOBAL,
    HMONITOR, HDEVNOTIFY, SOCKET;
typedef void *LPVOID, *PVOID;
typedef const void *LPCVOID;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef u16 *LPWSTR;
typedef const u16 *LPCWSTR;
typedef DWORD *LPDWORD;
typedef BOOL *LPBOOL;

#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)-1)
#define S_OK ((HRESULT)0)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_FAIL ((HRESULT)0x80004005)

typedef union {
    struct { DWORD LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER;
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct { DWORD Data1; WORD Data2, Data3; BYTE Data4[8]; } GUID;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;

typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct {
    HWND hwnd;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD time;
    POINT pt;
    DWORD lPrivate;
} MSG;

typedef struct {
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra;
    int cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    LPCWSTR lpszMenuName;
    LPCWSTR lpszClassName;
} WNDCLASSW;

typedef struct {
    UINT cbSize;
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra;
    int cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    LPCWSTR lpszMenuName;
    LPCWSTR lpszClassName;
    HICON hIconSm;
} WNDCLASSEXW;

typedef struct {
    LPVOID lpCreateParams;
    HINSTANCE hInstance;
    HMENU hMenu;
    HWND hwndParent;
    int cy, cx, y, x;
    LONG style;
    LPCWSTR lpszName;
    LPCWSTR lpszClass;
    DWORD dwExStyle;
} CREATESTRUCTW;

_Static_assert(sizeof(LONG) == 4 && sizeof(DWORD) == 4 && sizeof(WCHAR) == 2 && sizeof(BOOL) == 4, "LLP64 sizes");
_Static_assert(sizeof(HANDLE) == 8 && sizeof(SIZE_T) == 8 && sizeof(LPARAM) == 8, "LLP64 sizes");
_Static_assert(sizeof(LARGE_INTEGER) == 8 && sizeof(FILETIME) == 8 && sizeof(GUID) == 16, "Win64 layout");
_Static_assert(sizeof(RECT) == 16 && sizeof(POINT) == 8 && sizeof(SYSTEMTIME) == 16, "Win64 layout");
_Static_assert(sizeof(MSG) == 48, "Win64 MSG");
_Static_assert(sizeof(CREATESTRUCTW) == 80 && __builtin_offsetof(CREATESTRUCTW, style) == 48 &&
               __builtin_offsetof(CREATESTRUCTW, lpszName) == 56 && __builtin_offsetof(CREATESTRUCTW, dwExStyle) == 72, "Win64 CREATESTRUCTW");
