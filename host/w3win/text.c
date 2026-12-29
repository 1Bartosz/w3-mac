// Text: UTF-16 and code pages.
//
// The ANSI code page is 65001 (UTF-8), which Windows 10 1903 and later allow per process: every
// narrow string converts without loss, and macOS paths are UTF-8 anyway. The OEM code page is the same.
#include "w3win.h"

#define CP_ACP 0
#define CP_OEMCP 1
#define CP_THREAD_ACP 3
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
#define WC_ERR_INVALID_CHARS 0x80

size_t w3_wcslen(const WCHAR *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

// One code point from UTF-16; *bad when it is a lone surrogate (it becomes U+FFFD)
static u32 next16(const WCHAR *s, size_t n, size_t *i, int *bad) {
    u32 c = s[(*i)++];
    if (c >= 0xD800 && c < 0xDC00 && *i < n && s[*i] >= 0xDC00 && s[*i] < 0xE000)
        return 0x10000 + ((c - 0xD800) << 10) + (s[(*i)++] - 0xDC00u);
    if (c >= 0xD800 && c < 0xE000) { *bad = 1; return 0xFFFD; }
    return c;
}

// One code point from UTF-8; *bad when the bytes are not UTF-8 (each such byte becomes U+FFFD)
static u32 next8(const u8 *s, size_t n, size_t *i, int *bad) {
    u32 c = s[(*i)++];
    if (c < 0x80) return c;
    int k = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
    if (c >= 0xF5) k = 0;
    if (!k || *i + (size_t)k > n) { *bad = 1; return 0xFFFD; }
    u32 v = c & (0x3F >> k);
    for (int j = 0; j < k; j++) {
        u8 b = s[*i + (size_t)j];
        if ((b & 0xC0) != 0x80) { *bad = 1; return 0xFFFD; }
        v = v << 6 | (b & 0x3F);
    }
    if ((k == 2 && v < 0x800) || (k == 3 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v < 0xE000)) { *bad = 1; return 0xFFFD; }
    *i += (size_t)k;
    return v;
}

static size_t put8(u8 *out, u32 c) {
    if (c < 0x80) { out[0] = (u8)c; return 1; }
    if (c < 0x800) { out[0] = (u8)(0xC0 | c >> 6); out[1] = (u8)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) { out[0] = (u8)(0xE0 | c >> 12); out[1] = (u8)(0x80 | (c >> 6 & 0x3F)); out[2] = (u8)(0x80 | (c & 0x3F)); return 3; }
    out[0] = (u8)(0xF0 | c >> 18); out[1] = (u8)(0x80 | (c >> 12 & 0x3F)); out[2] = (u8)(0x80 | (c >> 6 & 0x3F)); out[3] = (u8)(0x80 | (c & 0x3F));
    return 4;
}

// Lengths without the terminator; out (if given) gets at most size units. -1 when it does not fit.
static s64 to8(u8 *out, size_t size, const WCHAR *in, size_t n, int *bad) {
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        u8 b[4];
        size_t m = put8(b, next16(in, n, &i, bad));
        if (out) { if (k + m > size) return -1; memcpy(out + k, b, m); }
        k += m;
    }
    return (s64)k;
}

static s64 to16(WCHAR *out, size_t size, const u8 *in, size_t n, int *bad) {
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        u32 c = next8(in, n, &i, bad);
        size_t m = c >= 0x10000 ? 2 : 1;
        if (out) {
            if (k + m > size) return -1;
            if (m == 2) { out[k] = (WCHAR)(0xD800 + ((c - 0x10000) >> 10)); out[k + 1] = (WCHAR)(0xDC00 + (c & 0x3FF)); }
            else out[k] = (WCHAR)c;
        }
        k += m;
    }
    return (s64)k;
}

size_t w3_utf16_to_utf8(char *out, size_t size, const WCHAR *in, size_t n) {
    int bad = 0;
    s64 k = to8((u8 *)out, size ? size - 1 : 0, in, n, &bad);
    if (k < 0) k = 0;
    if (size) out[k] = 0;
    return (size_t)k;
}

size_t w3_utf8_to_utf16(WCHAR *out, size_t size, const char *in, size_t n) {
    int bad = 0;
    s64 k = to16(out, size ? size - 1 : 0, (const u8 *)in, n, &bad);
    if (k < 0) k = 0;
    if (size) out[k] = 0;
    return (size_t)k;
}

static int utf8_page(u32 cp) { return cp == CP_ACP || cp == CP_OEMCP || cp == CP_THREAD_ACP || cp == CP_UTF8; }

u32 w3_GetACP(void) { return CP_UTF8; }
u32 w3_GetOEMCP(void) { return CP_UTF8; }
u32 w3_GetConsoleOutputCP(void) { return CP_UTF8; }
s32 w3_IsValidCodePage(u32 cp) { return cp == CP_UTF8 || cp == 1252 || cp == 20127; }

// CPINFO: MaxCharSize, DefaultChar[2], LeadByte[12]
s32 w3_GetCPInfo(u32 cp, u8 *info) {
    if (!utf8_page(cp)) { w3win_red("GetCPInfo(%u): only UTF-8", cp); w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    memset(info, 0, 20);
    Q32((u64)info, 4);
    info[4] = '?';
    return TRUE;
}

s32 w3_MultiByteToWideChar(u32 cp, u32 flags, const char *in, s32 n, WCHAR *out, s32 size) {
    if (!utf8_page(cp)) w3win_red("MultiByteToWideChar(%u): read as UTF-8", cp);
    if (!in || size < 0 || (out && (const void *)out == (const void *)in)) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    size_t len = n < 0 ? strlen(in) + 1 : (size_t)n;  // -1: with the terminator
    int bad = 0;
    s64 k = to16(size ? out : 0, (size_t)size, (const u8 *)in, len, &bad);
    if (bad && flags & MB_ERR_INVALID_CHARS) { w3_SetLastError(ERROR_NO_UNICODE_TRANSLATION); return 0; }
    if (k < 0) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!k && len) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    return (s32)k;
}

s32 w3_WideCharToMultiByte(u32 cp, u32 flags, const WCHAR *in, s32 n, char *out, s32 size, const char *def, s32 *used) {
    if (!utf8_page(cp)) w3win_red("WideCharToMultiByte(%u): written as UTF-8", cp);
    if (!in || size < 0) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    if (def) {  // not allowed with CP_UTF8; lpUsedDefaultChar is, and stays as it is (Windows 11 26H2)
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    size_t len = n < 0 ? w3_wcslen(in) + 1 : (size_t)n;
    int bad = 0;
    s64 k = to8(size ? (u8 *)out : 0, (size_t)size, in, len, &bad);
    if (bad && flags & WC_ERR_INVALID_CHARS) { w3_SetLastError(ERROR_NO_UNICODE_TRANSLATION); return 0; }
    if (k < 0) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    return (s32)k;
}
