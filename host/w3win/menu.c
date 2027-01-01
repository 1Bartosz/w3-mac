// The game's graphics menu, made to say what works in the port: AMD's names stand for MetalFX, which is what runs
// behind them here (host/w3dx/upscale.cpp, framegen.cpp), and what needs another maker's graphics card, or ray tracing,
// is left out. HairWorks too: turned on, it hangs the port. One option and one preset are new, both "Smooth"
// (host/w3dx/sixty.hpp), and the display menu has the switches "HDR" (host/w3dx/hdr.hpp) and "FPS HUD" (hud.m).
// "Full screen" is the game's borderless window, one that fills the screen: in its own full screen it asks for a screen of its own, which macOS has
// not, and goes back to a window with a title. The files on the disk stay as they are: the game, when it opens one of them to read, gets a
// changed copy (file.c), a file without a name that is gone when it is closed.
//
//   bin/config/r4game/user_config_matrix/pc/graphics.xml   the options, their values and order
//   bin/config/r4game/user_config_matrix/pc/display.xml    the switches
//   Documents/The Witcher 3/dx12user.settings              a full screen chosen before
//   content/content0/<language>.w3strings                  the texts: Polish and English
//
// A file that does not look as expected is given as it is, with a line about it. W3_MENU=0: all of them.
#include "../off.h"
#include "w3win.h"
#include <fcntl.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

// ---- the options. From the element with `from` in it up to the next one with `to` in it, or without `to` the text
// `from` itself, becomes `with`. `from` must be there `times` times
#define SET(group, id, value) "<Entry overrideGroup=\"" group "\" varId=\"" id "\" value=\"" value "\"/>\n"
// DLSSGNumFramesToGenerate: only DLSS reads it, and 1 is what it is without us
#define SIXTY(value) "<Entry overrideGroup=\"PostProcess\" varId=\"DLSSGNumFramesToGenerate\" value=\"" value "\"/>\n"
struct change { const char *from, *to, *with; int times; };
static const struct change options[] = {
    {" displayName=\"btn_rt\"", "</PresetsArray>", "", 1},                          // RT, RT Ultra and Steam Deck
    {"</Preset>", 0, SET("Graphics", "Virtual_SixtyFPS", "0") "</Preset>", 4},        // the other presets turn it off
    // Both have the text of the consoles' "Performance Mode", which every language has: as "Smooth" below, or as it is.
    // The game finds a text by a hash of its name, and puts "preset_value_" before that of a preset: with it the last
    // letters here give the hash of panel_video_performance_mode. High, but for the shadows, the grass, how far plants
    // are seen, and what gives the frames their time
    {"</PresetsArray>", 0, "<Preset id=\"4\" displayName=\"smooth_fmasalx\">\n"
        SET("Graphics", "Virtual_TexturesOptionVar", "2") SET("Graphics", "Virtual_LevelOfDetailOptionVar", "2")
        SET("Graphics", "Virtual_WaterOptionVar", "2") SET("Graphics", "Virtual_TerrainOptionVar", "2")
        SET("Graphics", "Virtual_ShadowsOptionVar", "1") SET("Graphics", "Virtual_HairWorksLevel", "0")
        SET("Graphics", "Virtual_GrassOptionVar", "1") SET("Graphics", "Virtual_FoliageVisibility", "1")
        SET("Graphics", "Virtual_CommunitySpawnLimit", "2") SET("Rendering/RT", "EnableRT", "false")
        SET("Rendering", "Virtual_SSREnabled", "true") SET("PostProcess", "SSAOEnabled", "3")
        SET("PostProcess", "Virtual_GTAOQuality", "2") SET("Rendering/Shadows", "ScreenShadows", "true")
        SET("PostProcess", "SharpenStrength", "1") SET("Graphics", "AAMode", "2") SET("Graphics", "FSRQuality", "0")
        SET("PostProcess", "Virtual_DynamicResolutionScaling", "1") SET("Viewport", "VSync", "true")
        SET("Graphics", "Virtual_SixtyFPS", "1") "</Preset>\n</PresetsArray>", 1},
    {" id=\"EnableRT\"", " id=\"AAMode\"",                                         // ray tracing, and the line under it
        "<Var id=\"Virtual_SixtyFPS\" displayName=\"panel_video_performance_mode\" displayType=\"OPTIONS\" tags=\"customNames;customDisplayName;nonLocalizedExceptFirst\">\n<OptionsArray>\n"
        "<Option id=\"0\" displayName=\"panel_mainmenu_option_value_off\">\n" SIXTY("1") "</Option>\n"
        "<Option id=\"1\" displayName=\"60 FPS\">\n" SIXTY("2") "</Option>\n"
        // both are needed for an even pace, and the presets other than "Smooth" leave them as they are
        "<Option id=\"2\" displayName=\"40 FPS\">\n" SIXTY("3") SET("Rendering/DRS", "Enable", "true") SET("Viewport", "VSync", "true") "</Option>\n</OptionsArray>\n</Var>\n", 1},
    {"displayName=\"AMD FSR Upscaling\"", 0, "displayName=\"MetalFX\"", 1},
    {"displayName=\"XeSS\"", "</OptionsArray>", "", 1},                             // and DLSS, of the anti-aliasing
    {" id=\"DLSSQuality\"", " id=\"Virtual_DynamicResolutionScaling\"", "", 1},    // DLSS ray reconstruction, XeSS quality
    {" id=\"Virtual_DLSSG\"", " id=\"Virtual_FSRFramegen\"", "", 1},               // and its count, Reflex
    {" id=\"AMDAntiLag\"", " id=\"Separator\"", "", 1},                            // XeSS frame generation and low latency
    {" id=\"Virtual_HairWorksLevel\"", " displayName=\"allow_sharpen\"", "", 1},   // all of HairWorks, and the line under it
};
static const struct change display[] = {
    {" id=\"2\" displayName=\"fullscreen\"", "</OptionsArray>", "", 1},
    {"displayName=\"borderless\"", 0, "displayName=\"fullscreen\"", 1},
    {"<Var overrideGroup=\"Viewport\" id=\"VSync\"", 0, "<Var overrideGroup=\"Rendering\" id=\"AllowReflex\" displayName=\"HDR\" displayType=\"TOGGLE\""
        " tags=\"customNames;nonLocalizedName\"/>\n<Var overrideGroup=\"Rendering\" id=\"ShowStreamlineConsole\" displayName=\"FPS HUD\" displayType=\"TOGGLE\""
        " tags=\"customNames;nonLocalizedName\"/>\n<Var overrideGroup=\"Viewport\" id=\"VSync\"", 1},
};

static char *element(char *text, char *at) {
    while (at > text && *at != '<') at--;
    return at;
}

static char *changed_xml(const struct change *changes, size_t count, const char *file, size_t n, size_t *size) {
    size_t room = n + 1;
    for (size_t i = 0; i < count; i++) room += strlen(changes[i].with) * changes[i].times;
    char *s = malloc(room);
    memcpy(s, file, n);
    s[n] = 0;
    for (size_t i = 0; i < count; i++) {
        const size_t k = strlen(changes[i].from), w = strlen(changes[i].with);
        int left = changes[i].times;
        char *at = s, *end;
        for (; (at = strstr(at, changes[i].from)); at += w) {
            if (!left--) goto bad;
            end = at + k;
            if (changes[i].to) {
                if (strstr(end, changes[i].from) || !(end = strstr(end, changes[i].to))) goto bad;
                at = element(s, at);
                end = element(s, end);
            }
            memmove(at + w, end, strlen(end) + 1);
            memcpy(at, changes[i].with, w);
        }
        if (left) goto bad;
    }
    *size = strlen(s);
    return s;
bad:
    free(s);
    return 0;
}
// all three: malloc'd, or 0 when the file is not as expected
char *w3win_menu_options(const char *file, size_t n, size_t *size) { return changed_xml(options, sizeof options / sizeof *options, file, n, size); }
char *w3win_menu_display(const char *file, size_t n, size_t *size) { return changed_xml(display, sizeof display / sizeof *display, file, n, size); }

// the game's settings with the borderless window for its full screen; 0: they have no such line
char *w3win_menu_settings(const char *file, size_t n, size_t *size) {
    static const char line[] = "\nFullScreenMode=2";
    const char *at = memmem(file, n, line, sizeof line - 1), *end = at ? at + sizeof line - 1 : 0;
    if (!at || (end < file + n && *end != '\r' && *end != '\n')) return 0;
    char *s = malloc(n);
    memcpy(s, file, n);
    s[end - 1 - file] = '1';
    *size = n;
    return s;
}

// ---- the texts, by their number
enum { PL, EN };
static const struct { u32 id; const char *text[2]; } texts[] = {
    {1227599, {"Jakość MetalFX", "MetalFX Quality"}},                        // Jakość FSR
    {1482470, {"Generowanie klatek MetalFX", "MetalFX Frame Generation"}},   // Generowanie klatek AMD FSR
    {1223528, {"Płynność", "Smooth"}},                                       // Wydajność: our option and preset
};

// 6 bits, then 7 at a time: bit 6 of the first byte and bit 7 of the others say that more follow
static u32 count(const u8 *d, size_t n, size_t *p) {
    u32 v = 0;
    for (u32 shift = 0; *p < n && shift < 28; ) {
        const u8 b = d[(*p)++], bits = shift ? 7 : 6;
        v |= (u32)(b & ((1u << bits) - 1)) << shift;
        shift += bits;
        if (!(b >> bits & 1)) return v;
    }
    *p = n;
    return 0;
}

// "RTSW", version, half of the language's key; counted: numbers (id, offset, length), names (hash, id), bytes of the
// texts (UTF-8, each with a 0 after it); the other half of the key. The ids and the texts are scrambled by the language
char *w3win_menu_texts(const char *file, size_t n, size_t *size) {
    const u8 *d = (const u8 *)file;
    if (n < 32 || memcmp(d, "RTSW\xa4\0\0", 8)) return 0;
    const u32 key = (u32)*(u16 *)(d + 8) << 16 | *(u16 *)(d + n - 2);
    const int language = key == 0x83496237 ? PL : EN;
    const u32 magic = key == 0x83496237 ? 0x73946816 : key == 0x43975139 ? 0x79321793 : 0;
    if (!magic) return 0;
    size_t p = 10;
    const u32 ids = count(d, n, &p);
    const size_t table = p;
    p += 12 * (size_t)ids;
    p += p < n ? 8 * (size_t)count(d, n, &p) : 0;
    const size_t counted = p;
    const u32 bytes = p < n ? count(d, n, &p) : 0;
    if (p + bytes + 2 != n) return 0;

    size_t more = 0;
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) more += strlen(texts[i].text[language]) + 1;
    // the new texts go behind the others, and the count keeps its length
    size_t digits = p - counted;
    if ((bytes + more) >> (7 * digits - 1)) return 0;
    u8 *out = malloc(n + more);
    memcpy(out, d, n - 2);
    memcpy(out + n - 2 + more, d + n - 2, 2);
    for (size_t i = 0, v = bytes + more; i < digits; i++) {
        const int bits = i ? 7 : 6;
        out[counted + i] = (u8)((v & ((1u << bits) - 1)) | (i + 1 < digits ? 1u << bits : 0));
        v >>= bits;
    }
    u32 at = bytes;
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
        const char *t = texts[i].text[language];
        const u32 length = (u32)strlen(t);
        u32 *entry = 0;
        for (u32 k = 0; k < ids && !entry; k++) if ((*(u32 *)(out + table + 12 * k) ^ magic) == texts[i].id) entry = (u32 *)(out + table + 12 * k);
        if (!entry) { free(out); return 0; }
        const u32 new[2] = {at, length};
        memcpy(entry + 1, new, 8);
        u16 k = (u16)(magic >> 8);
        for (u32 j = 0; j < length; j++, k = (u16)(k << 1 | k >> 15)) out[p + at + j] = (u8)(t[j] ^ (length + 1) * k);
        out[p + at + length] = 0;
        at += length + 1;
    }
    *size = n + more;
    return (char *)out;
}

// ---- a file the game opened to read: the changed copy's descriptor, or -1 when it is to have the file itself
int w3win_menu_file(const char *path, int fd) {
    const char *folder, *exe, *rest;
    w3win_game_files(&folder, &exe);
    const size_t f = folder ? strlen(folder) : 0;
    const char *last = strrchr(path, '/');
    const int settings = last && !strcasecmp(last, "/dx12user.settings");
    if (!settings && (!f || strncasecmp(path, folder, f))) return -1;
    rest = settings ? last : path + f;
    char *(*change)(const char *, size_t, size_t *) =
        settings ? w3win_menu_settings
        : !strcasecmp(rest, "/bin/config/r4game/user_config_matrix/pc/graphics.xml") ? w3win_menu_options
        : !strcasecmp(rest, "/bin/config/r4game/user_config_matrix/pc/display.xml") ? w3win_menu_display
        : !strcasecmp(rest, "/content/content0/pl.w3strings") || !strcasecmp(rest, "/content/content0/en.w3strings") ? w3win_menu_texts : 0;
    if (!change || w3_off("W3_MENU")) return -1;

    struct stat st;
    if (fstat(fd, &st) || st.st_size > 1 << 28) return -1;
    const size_t n = (size_t)st.st_size;
    size_t size = 0;
    char *file = malloc(n + 1), *changed = pread(fd, file, n, 0) == (ssize_t)n ? change(file, n, &size) : 0;
    free(file);
    if (settings && !changed) return -1;  // nothing to change
    char name[HPATH];
    size_t k = confstr(_CS_DARWIN_USER_TEMP_DIR, name, sizeof name - 16);
    if (!k || k > sizeof name - 16) strcpy(name, "/tmp/");
    strcat(name, "w3menuXXXXXX");
    int copy = changed ? mkstemp(name) : -1;
    if (copy >= 0) {
        unlink(name);
        fcntl(copy, F_SETFD, FD_CLOEXEC);
        const struct timespec times[2] = {st.st_atimespec, st.st_mtimespec};
        if (write(copy, changed, size) != (ssize_t)size || lseek(copy, 0, SEEK_SET) || futimens(copy, times)) { close(copy); copy = -1; }
    }
    free(changed);
    if (copy < 0) w3win_red("the menu of the port: %s stays as it is", rest + 1);
    return copy;
}
