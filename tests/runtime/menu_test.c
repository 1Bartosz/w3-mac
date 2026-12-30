// host/w3win/menu.c on small files of the same form as the game's, made here; or on one file:
//   menu_test options|display|texts <file> <changed copy>
#include "../../host/w3win/menu.c"
#include <stdarg.h>
#include <stdio.h>

static const char *folder;
static int reds;
void w3win_game_files(const char **f, const char **e) { *f = folder; *e = 0; }
void w3win_red(const char *fmt, ...) { (void)fmt; reds++; }

static int bad;
#define EXPECT(x) do { if (!(x)) { printf("menu_test.c:%d: %s\n", __LINE__, #x); bad = 1; } } while (0)

static char *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    char *b = malloc(1 << 28);
    *n = fread(b, 1, 1 << 28, f);
    fclose(f);
    return b;
}
static void write_all(const char *path, const char *b, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(b, 1, n, f) != n || fclose(f)) { perror(path); exit(2); }
}

#define VAR(x) "<Var id=\"" x "\" tags=\"a\"/>\n"
#define SHARPEN "<Var id=\"SharpenStrength\" displayName=\"allow_sharpen\"/>\n"
#define FOUR(x) "<Preset id=\"0\">" x "</Preset><Preset id=\"1\">" x "</Preset><Preset id=\"2\">" x "</Preset><Preset id=\"3\">" x "</Preset>"
static const char xml[] =
    "<PresetsArray>" FOUR("") "<Preset id=\"4\" displayName=\"btn_rt\"><Entry/></Preset><Preset id=\"5\" displayName=\"btn_rt_ultra\"></Preset></PresetsArray>\n"
    "<Entry varId=\"EnableRT\"/>\n<!-- rt --><Var overrideGroup=\"R\" id=\"EnableRT\"/>\n" VAR("PTEnable") VAR("Separator")
    "<Var id=\"AAMode\"><OptionsArray><Option id=\"2\" displayName=\"AMD FSR Upscaling\"></Option><Option id=\"3\" displayName=\"XeSS\"></Option>"
    "<Option id=\"4\" displayName=\"DLSS\"></Option></OptionsArray></Var>\n"
    VAR("FSRQuality") VAR("DLSSQuality") VAR("XESSQuality") VAR("Virtual_DynamicResolutionScaling") VAR("Separator") VAR("Virtual_DLSSG") VAR("Virtual_Reflex")
    VAR("Virtual_FSRFramegen") VAR("AMDAntiLag") VAR("XeLowLatency") VAR("Separator") VAR("Virtual_HairWorksLevel") VAR("PTHairQualityMode") VAR("Separator") SHARPEN;
// what is put in is the program's own; %s: the preset and the option
static const char wanted[] =
    "<PresetsArray>" FOUR(SET("Graphics", "Virtual_SixtyFPS", "0")) "%s\n"
    "<Entry varId=\"EnableRT\"/>\n<!-- rt -->%s<Var id=\"AAMode\"><OptionsArray><Option id=\"2\" displayName=\"MetalFX\"></Option></OptionsArray></Var>\n"
    VAR("FSRQuality") VAR("Virtual_DynamicResolutionScaling") VAR("Separator") VAR("Virtual_FSRFramegen") VAR("Separator") SHARPEN;

// Polish, four texts; bytes counted in two digits
static size_t strings(u8 *b, u32 second) {
    const u32 magic = 0x73946816, ids[4] = {7, 1227599, second, 1223528};
    const char *t[4] = {"Baba wodna, i to niejedna, tylko od razu trzy", "stara jakość", "stare klatki", "Wydajność"};
    size_t p = 0, at = 0;
#define PUT(x) do { __typeof__(x) v_ = (x); memcpy(b + p, &v_, sizeof v_); p += sizeof v_; } while (0)
    memcpy(b, "RTSW\xa4\0\0", 8); p = 8;
    PUT((u16)0x8349); PUT((u8)4);
    for (int i = 0; i < 4; i++) { PUT(ids[i] ^ magic); PUT((u32)at); PUT((u32)strlen(t[i])); at += strlen(t[i]) + 1; }
    PUT((u8)1); PUT((u32)5); PUT(7u ^ magic);
    PUT((u8)((at & 63) | 64)); PUT((u8)(at >> 6));
    for (int i = 0; i < 4; i++) {
        u16 k = (u16)(magic >> 8);
        const u32 n = (u32)strlen(t[i]);
        for (u32 j = 0; j < n; j++, k = (u16)(k << 1 | k >> 15)) PUT((u8)(t[i][j] ^ (n + 1) * k));
        PUT((u8)0);
    }
    PUT((u16)0x6237);
    return p;
}
static int holds(const u8 *b, size_t n, int i, const char *text) {  // as the game would read text i
    u32 e[3];
    memcpy(e, b + 11 + 12 * i, 12);
    const size_t data = 11 + 48 + 9 + 2, length = strlen(text);
    u16 k = 0x9468;
    if (e[2] != length || data + e[1] + length + 1 > n - 2 || b[data + e[1] + length]) return 0;
    for (size_t j = 0; j < length; j++, k = (u16)(k << 1 | k >> 15)) if ((u8)(b[data + e[1] + j] ^ (length + 1) * k) != (u8)text[j]) return 0;
    return 1;
}

static u32 hash(const char *s) { u32 h = 0; while (*s) h = h * 31 + (u8)*s++; return h; }  // the game's, of a text's name

int main(int argc, char **argv) {
    size_t n, size = 0;
    if (argc == 4) {
        char *b = read_all(argv[2], &n), *c = (!strcmp(argv[1], "options") ? w3win_menu_options : !strcmp(argv[1], "display") ? w3win_menu_display : w3win_menu_texts)(b, n, &size);
        if (!c) { printf("not as expected\n"); return 1; }
        write_all(argv[3], c, size);
        return 0;
    }
    char want[8192];
    snprintf(want, sizeof want, wanted, options[2].with, options[3].with);
    char *s = w3win_menu_options(xml, sizeof xml - 1, &size);
    EXPECT(s && size == strlen(want) && !memcmp(s, want, size));
    EXPECT(s && strstr(s, "displayName=\"smooth_fmasalx\"") && strstr(s, "displayName=\"panel_video_performance_mode\"") && hash("preset_value_smooth_fmasalx") == hash("panel_video_performance_mode"));
    EXPECT(!w3win_menu_options(want, strlen(want), &size));  // changed already: not the game's
    char five[sizeof xml + 16];
    snprintf(five, sizeof five, "<Preset></Preset>%s", xml);
    EXPECT(!w3win_menu_options(five, strlen(five), &size));  // a preset more

#define MODE(id, name) "<Option id=\"" id "\" displayName=\"" name "\"><Entry varId=\"FullScreenMode\" value=\"" id "\"/></Option>\n"
#define VSYNC "<Var overrideGroup=\"Viewport\" id=\"VSync\" displayType=\"TOGGLE\"/>\n"
    static const char shown[] = "<Var><OptionsArray>\n" MODE("0", "windowed") MODE("1", "borderless") MODE("2", "fullscreen") "</OptionsArray></Var>\n" VSYNC;
    static const char left[] = "<Var><OptionsArray>\n" MODE("0", "windowed") MODE("1", "fullscreen") "</OptionsArray></Var>\n";
    char *with = w3win_menu_display(shown, sizeof shown - 1, &size);
    EXPECT(with && size == strlen(with) && !strncmp(with, left, sizeof left - 1) && !strcmp(with + size - (sizeof VSYNC - 1), VSYNC));
    EXPECT(with && strstr(with, " id=\"AllowReflex\" displayName=\"HDR\"") == strstr(with, " id=\"AllowReflex\""));
    EXPECT(with && strstr(with, " id=\"ShowStreamlineConsole\" displayName=\"FPS HUD\""));
    EXPECT(!w3win_menu_display(xml, sizeof xml - 1, &size));
#define SETTINGS(mode) "[Viewport]\r\nVSync=false\r\nFullScreenMode=" mode "\r\nOther=2\r\n"
    char *one = w3win_menu_settings(SETTINGS("2"), sizeof SETTINGS("2") - 1, &size);
    EXPECT(one && size == sizeof SETTINGS("1") - 1 && !memcmp(one, SETTINGS("1"), size));
    one = w3win_menu_settings("a\nFullScreenMode=2\nb", 20, &size);  // the ends of the lines that an editor leaves
    EXPECT(one && size == 20 && !memcmp(one, "a\nFullScreenMode=1\nb", 20));
    one = w3win_menu_settings("a\nFullScreenMode=2", 18, &size);
    EXPECT(one && size == 18 && !memcmp(one, "a\nFullScreenMode=1", 18));
    EXPECT(!w3win_menu_settings("a\nFullScreenMode=20\n", 20, &size));
    EXPECT(!w3win_menu_settings(SETTINGS("1"), sizeof SETTINGS("1") - 1, &size) && !w3win_menu_settings(SETTINGS("0"), sizeof SETTINGS("0") - 1, &size));

    static u8 b[1024];
    n = strings(b, 1482470);
    const u8 *t = (const u8 *)w3win_menu_texts((char *)b, n, &size);
    EXPECT(t && size > n && !memcmp(t + size - 2, "\x37\x62", 2));
    if (t) {
        const size_t counted = 11 + 48 + 9;
        EXPECT((size_t)((t[counted] & 63) | t[counted + 1] << 6) == size - counted - 2 - 2 && t[counted] & 64);
        EXPECT(holds(t, size, 0, "Baba wodna, i to niejedna, tylko od razu trzy"));
        EXPECT(holds(t, size, 1, "Jakość MetalFX"));
        EXPECT(holds(t, size, 2, "Generowanie klatek MetalFX"));
        EXPECT(holds(t, size, 3, "Płynność"));
    }
    EXPECT(!w3win_menu_texts((char *)b, n - 1, &size));
    n = strings(b, 8);  // one of the texts is missing
    EXPECT(!w3win_menu_texts((char *)b, n, &size));

    // through the file: the game reads the copy, the disk keeps its own
    char dir[] = "/tmp/w3menuXXXXXX", path[256], other[256], got[8192];
    folder = mkdtemp(dir);
    snprintf(path, sizeof path, "mkdir -p %s/bin/config/r4game/user_config_matrix/pc", dir);
    EXPECT(!system(path));
    snprintf(path, sizeof path, "%s/bin/config/r4game/user_config_matrix/pc/graphics.xml", dir);
    snprintf(other, sizeof other, "%s/bin/config/r4game/user_config_matrix/pc/hud.xml", dir);
    write_all(path, xml, sizeof xml - 1);
    write_all(other, xml, sizeof xml - 1);
    int fd = open(path, O_RDONLY), of = open(other, O_RDONLY), copy = w3win_menu_file(path, fd);
    EXPECT(copy >= 0 && read(copy, got, sizeof got) == (ssize_t)strlen(want) && !memcmp(got, want, strlen(want)) && !reds);
    EXPECT(read(fd, got, sizeof got) == sizeof xml - 1 && !memcmp(got, xml, sizeof xml - 1));
    EXPECT(w3win_menu_file(other, of) == -1 && !reds);
    setenv("W3_MENU", "0", 1);
    EXPECT(w3win_menu_file(path, fd) == -1 && !reds);
    unsetenv("W3_MENU");
    write_all(path, want, strlen(want));
    EXPECT(w3win_menu_file(path, fd) == -1 && reds == 1);
    unlink(path); unlink(other);
    // the settings, which are not in the game's folder; without a full screen the game has its own file, and no line
    snprintf(path, sizeof path, "%s/dx12user.settings", dir);
    folder = "/elsewhere";
    write_all(path, SETTINGS("2"), sizeof SETTINGS("2") - 1);
    fd = open(path, O_RDONLY), copy = w3win_menu_file(path, fd);
    EXPECT(copy >= 0 && read(copy, got, sizeof got) == sizeof SETTINGS("1") - 1 && !memcmp(got, SETTINGS("1"), sizeof SETTINGS("1") - 1));
    write_all(path, SETTINGS("1"), sizeof SETTINGS("1") - 1);
    EXPECT(w3win_menu_file(path, fd) == -1 && reds == 1);
    unlink(path);
    snprintf(path, sizeof path, "cd %s && rmdir -p bin/config/r4game/user_config_matrix/pc && rmdir %s", dir, dir);
    EXPECT(!system(path));
    if (!bad) printf("ok\n");
    return bad;
}
