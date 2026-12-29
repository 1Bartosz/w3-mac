// host/w3win/app.m outside of an application, and its check of a game folder made here.
#include "../../host/w3win/app.m"
#include <sys/stat.h>

void w3win_red(const char *fmt, ...) { (void)fmt; }
static int bad;
#define EXPECT(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad = 1; } } while (0)

int main(int argc, char **argv) {
    char p[HPATH];
    const char *abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";  // SHA-256 of "abc" (FIPS 180-2)
    if (argc != 2) return 2;
    EXPECT(!w3win_app() && !w3win_app_exe());
    w3win_app_failed("no window outside of an application");
    EXPECT(w3win_app_check(argv[1], abc));  // no exe
    snprintf(p, sizeof p, "%s/bin", argv[1]); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/bin/x64_dx12", argv[1]); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/bin/x64_dx12/witcher3.exe", argv[1]);
    FILE *f = fopen(p, "w"); fputs("abc", f); fclose(f);
    EXPECT(!w3win_app_check(argv[1], abc));
    f = fopen(p, "w"); fputs("abd", f); fclose(f);
    EXPECT(w3win_app_check(argv[1], abc));  // another version
    if (!bad) puts("ok");
    return bad;
}
