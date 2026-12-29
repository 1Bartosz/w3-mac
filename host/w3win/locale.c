// Text by language and dates: one locale, US English, for every LCID and name (the game's own
// language is a setting of the game). Case and character classes are those of Unicode.
#include "w3win.h"
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <wctype.h>
#include <xlocale.h>

#define ERROR_INVALID_FLAGS 1004
#define EN_US 0x409

static u32 zero(u32 e) { w3_SetLastError(e); return 0; }

static locale_t utf8(void) {
    static locale_t l;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ l = newlocale(LC_CTYPE_MASK, "en_US.UTF-8", 0); });
    return l;
}

// s in out of size units, with the terminator: its length with it, or 0. size 0 only measures.
static s32 give(const char *s, WCHAR *out, s32 size) {
    size_t n = strlen(s) + 1;
    if (!size) return (s32)n;
    if (size < 0) return (s32)zero(ERROR_INVALID_PARAMETER);
    if (n > (size_t)size) return (s32)zero(ERROR_INSUFFICIENT_BUFFER);
    for (size_t i = 0; i < n; i++) out[i] = (u8)s[i];
    return (s32)n;
}

// ---- which locale
u32 w3_GetUserDefaultLCID(void) { return EN_US; }
s32 w3_GetUserDefaultLocaleName(WCHAR *out, s32 size) { return give("en-US", out, size); }
s32 w3_IsValidLocale(u32 lcid, u32 flags) { (void)flags; return lcid == EN_US || lcid == 0x400 || lcid == 0x800 || lcid == 0x7F; }
s32 w3_EnumSystemLocalesW(s32 (*fn)(WCHAR *), u32 flags) {  // the CRT's search for a locale by name
    (void)fn; (void)flags;
    w3win_red("EnumSystemLocalesW: no list of locales");
    return TRUE;
}

#define LOCALE_RETURN_NUMBER 0x20000000u
s32 w3_GetLocaleInfoEx(const WCHAR *name, u32 type, WCHAR *out, s32 size) {
    (void)name;
    u32 t = type & 0xFFFF, number = 0;
    const char *s = 0;
    switch (t) {
        case 0x0001: s = "0409"; number = 0x409; break;               // ILANGUAGE
        case 0x0002: s = "English (United States)"; break;            // SLOCALIZEDDISPLAYNAME
        case 0x0003: s = "ENU"; break;                                // SABBREVLANGNAME
        case 0x0007: s = "USA"; break;                                // SABBREVCTRYNAME
        case 0x000B: s = "65001"; number = 65001; break;              // IDEFAULTCODEPAGE: the pages of text.c
        case 0x1004: s = "65001"; number = 65001; break;              // IDEFAULTANSICODEPAGE
        case 0x000C: case 0x000F: s = ","; break;                     // SLIST, STHOUSAND
        case 0x000E: s = "."; break;                                  // SDECIMAL
        case 0x0010: s = "3;0"; break;                                // SGROUPING
        case 0x0014: s = "$"; break;                                  // SCURRENCY
        case 0x0059: s = "en"; break;                                 // SISO639LANGNAME
        case 0x005A: s = "US"; break;                                 // SISO3166CTRYNAME
        case 0x005C: s = "en-US"; break;                              // SNAME
        case 0x1001: s = "English"; break;                            // SENGLISHLANGUAGENAME
        case 0x1002: s = "United States"; break;                      // SENGLISHCOUNTRYNAME
        default: w3win_red("GetLocaleInfo: type 0x%x", t); return (s32)zero(ERROR_INVALID_FLAGS);
    }
    if (!(type & LOCALE_RETURN_NUMBER)) return give(s, out, size);
    if (!size) return 2;
    if (size < 2) return (s32)zero(ERROR_INSUFFICIENT_BUFFER);
    memcpy(out, &number, 4);
    return 2;
}
s32 w3_GetLocaleInfoW(u32 lcid, u32 type, WCHAR *out, s32 size) { (void)lcid; return w3_GetLocaleInfoEx(0, type, out, size); }

// ---- case
#define LCMAP_LOWERCASE 0x100u
#define LCMAP_UPPERCASE 0x200u
#define LCMAP_IGNORED 0x01000000u  // LCMAP_LINGUISTIC_CASING: differs for Turkish only

s32 w3_LCMapStringEx(const WCHAR *name, u32 flags, const WCHAR *in, s32 n, WCHAR *out, s32 size, void *version, void *reserved, s64 param) {
    (void)name; (void)version; (void)reserved; (void)param;
    if (!in || !n || size < 0) return (s32)zero(ERROR_INVALID_PARAMETER);
    size_t k = n < 0 ? w3_wcslen(in) + 1 : (size_t)n;
    u32 f = flags & ~LCMAP_IGNORED;
    if (f != LCMAP_LOWERCASE && f != LCMAP_UPPERCASE) { w3win_red("LCMapString: flags 0x%x", flags); return (s32)zero(ERROR_INVALID_FLAGS); }
    if (!size) return (s32)k;
    if (k > (size_t)size) return (s32)zero(ERROR_INSUFFICIENT_BUFFER);
    for (size_t i = 0; i < k; i++) {
        WCHAR c = in[i];
        wint_t m = c >= 0xD800 && c < 0xE000 ? c : f == LCMAP_LOWERCASE ? towlower_l(c, utf8()) : towupper_l(c, utf8());
        out[i] = m < 0x10000 ? (WCHAR)m : c;
    }
    return (s32)k;
}
s32 w3_LCMapStringW(u32 lcid, u32 flags, const WCHAR *in, s32 n, WCHAR *out, s32 size) {
    (void)lcid;
    return w3_LCMapStringEx(0, flags, in, n, out, size, 0, 0, 0);
}

// ---- comparison: 1 less, 2 equal, 3 greater
s32 w3_CompareStringEx(const WCHAR *name, u32 flags, const WCHAR *a, s32 na, const WCHAR *b, s32 nb, void *version, void *reserved, s64 param) {
    (void)name; (void)version; (void)reserved; (void)param;
    if (!a || !b) return (s32)zero(ERROR_INVALID_PARAMETER);
    if (flags & ~0x1000u & ~0x8000011u) w3win_red("CompareString: flags 0x%x", flags);  // STRINGSORT; IGNORECASE, LINGUISTIC_IGNORECASE, LINGUISTIC_CASING
    CFStringRef x = CFStringCreateWithCharacters(0, a, na < 0 ? (CFIndex)w3_wcslen(a) : na);
    CFStringRef y = CFStringCreateWithCharacters(0, b, nb < 0 ? (CFIndex)w3_wcslen(b) : nb);
    CFLocaleRef l = CFLocaleCreate(0, CFSTR("en_US"));
    CFComparisonResult r = CFStringCompareWithOptionsAndLocale(x, y, CFRangeMake(0, CFStringGetLength(x)),
        kCFCompareLocalized | (flags & 0x11 ? kCFCompareCaseInsensitive : 0), l);
    CFRelease(x); CFRelease(y); CFRelease(l);
    return r < 0 ? 1 : r ? 3 : 2;
}
s32 w3_CompareStringW(u32 lcid, u32 flags, const WCHAR *a, s32 na, const WCHAR *b, s32 nb) {
    (void)lcid;
    return w3_CompareStringEx(0, flags, a, na, b, nb, 0, 0, 0);
}

s32 w3_lstrlenA(const char *s) { return s ? (s32)strlen(s) : 0; }
s32 w3_lstrcmpA(const char *a, const char *b) {  // by the locale, as CompareString
    if (!a || !b) return (a != 0) - (b != 0);
    WCHAR *x = w3win_wide(a), *y = w3win_wide(b);
    s32 r = w3_CompareStringEx(0, 0, x, -1, y, -1, 0, 0, 0) - 2;
    free(x); free(y);
    return r;
}

// ---- character classes
s32 w3_GetStringTypeW(u32 type, const WCHAR *s, s32 n, u16 *out) {
    if (!s || !out || !n) return (s32)zero(ERROR_INVALID_PARAMETER);
    if (type != 1) { w3win_red("GetStringTypeW: type %u", type); return (s32)zero(ERROR_INVALID_FLAGS); }
    size_t k = n < 0 ? w3_wcslen(s) + 1 : (size_t)n;
    locale_t l = utf8();
    for (size_t i = 0; i < k; i++) {
        wint_t c = s[i];
        out[i] = (u16)((iswupper_l(c, l) ? 1 : 0) | (iswlower_l(c, l) ? 2 : 0) | (c >= '0' && c <= '9' ? 4 : 0) | (iswspace_l(c, l) || c == 0xA0 ? 8 : 0)
            | (iswpunct_l(c, l) ? 0x10 : 0) | (iswcntrl_l(c, l) ? 0x20 : 0) | (c == ' ' || c == '\t' || c == 0xA0 ? 0x40 : 0)
            | ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f') ? 0x80 : 0) | (iswalpha_l(c, l) ? 0x100 : 0) | 0x200);
    }
    return TRUE;
}

// ---- dates and times
static const char *const months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static const char *const days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

// A format of GetDateFormat or GetTimeFormat: letters repeated, 'quoted text', the rest as it is
static s32 format(const WCHAR *f, const SYSTEMTIME *t, int date, WCHAR *out, s32 size) {
    char s[256];
    size_t n = 0;
    while (*f && n < sizeof s - 32) {
        WCHAR c = *f;
        if (c == '\'') {
            for (f++; *f && n < sizeof s - 32; f++) {
                if (*f == '\'') { if (f[1] != '\'') break; f++; }
                s[n++] = (char)*f;
            }
            if (*f) f++;
            continue;
        }
        int k = 1;
        while (f[k] == c) k++;
        int v = -1, w = k > 1 ? 2 : 1;
        const char *word = 0;
        if (date) {
            if (c == 'd') { if (k > 2) word = days[t->wDayOfWeek % 7]; else v = t->wDay; }
            else if (c == 'M') { if (k > 2) word = months[(t->wMonth + 11) % 12]; else v = t->wMonth; }
            else if (c == 'y') { v = k > 2 ? t->wYear : t->wYear % 100; w = k > 2 ? 4 : w; }
        } else {
            if (c == 'H') v = t->wHour;
            else if (c == 'h') v = (t->wHour + 11) % 12 + 1;
            else if (c == 'm') v = t->wMinute;
            else if (c == 's') v = t->wSecond;
            else if (c == 't') { n += (size_t)snprintf(s + n, sizeof s - n, "%.*s", k > 1 ? 2 : 1, t->wHour < 12 ? "AM" : "PM"); f += k; continue; }
        }
        if (word) n += (size_t)snprintf(s + n, sizeof s - n, "%.*s", k == 3 ? 3 : 32, word);
        else if (v >= 0) n += (size_t)snprintf(s + n, sizeof s - n, "%0*d", w, v);
        else { s[n++] = (char)c; k = 1; }
        f += k;
    }
    s[n] = 0;
    return give(s, out, size);
}

void w3_GetLocalTime(SYSTEMTIME *);
s32 w3_GetDateFormatEx(const WCHAR *name, u32 flags, const SYSTEMTIME *t, const WCHAR *f, WCHAR *out, s32 size, const WCHAR *calendar) {
    (void)name; (void)calendar;
    SYSTEMTIME now;
    if (!t) { w3_GetLocalTime(&now); t = &now; }
    return format(f ? f : flags & 2 ? u"dddd, MMMM d, yyyy" : u"M/d/yyyy", t, 1, out, size);  // DATE_LONGDATE
}
s32 w3_GetDateFormatW(u32 lcid, u32 flags, const SYSTEMTIME *t, const WCHAR *f, WCHAR *out, s32 size) {
    (void)lcid;
    return w3_GetDateFormatEx(0, flags, t, f, out, size, 0);
}
s32 w3_GetTimeFormatEx(const WCHAR *name, u32 flags, const SYSTEMTIME *t, const WCHAR *f, WCHAR *out, s32 size) {
    (void)name;
    SYSTEMTIME now;
    if (!t) { w3_GetLocalTime(&now); t = &now; }
    // TIME_NOMINUTESORSECONDS 1, TIME_NOSECONDS 2, TIME_FORCE24HOURFORMAT 8
    const WCHAR *d = flags & 8 ? (flags & 1 ? u"HH" : flags & 2 ? u"HH:mm" : u"HH:mm:ss") : flags & 1 ? u"h tt" : flags & 2 ? u"h:mm tt" : u"h:mm:ss tt";
    return format(f ? f : d, t, 0, out, size);
}
s32 w3_GetTimeFormatW(u32 lcid, u32 flags, const SYSTEMTIME *t, const WCHAR *f, WCHAR *out, s32 size) {
    (void)lcid;
    return w3_GetTimeFormatEx(0, flags, t, f, out, size);
}
