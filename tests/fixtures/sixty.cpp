// host/w3dx/sixty.hpp on settings laid out as the game's, with one of the same name in another group before each.
#include "../../host/w3dx/sixty.hpp"
#include <cstdio>

struct Record { const void *next, *type; const char *group, *name; uint64_t flags; const void *where; uint64_t usual, value; };
static struct Image { char text[512]; Record records[10]; } image;
static size_t used;
static const char *text(const char *s) { char *at = image.text + used; strcpy(at, s); used += strlen(s) + 1; return at; }

int main() {
    const struct { const char *group, *name; uint64_t value; } all[] = {
        {"PostProcess", "DLSSGNumFramesToGenerate", 1}, {"Rendering/DRS", "FixedTargetFrameTime", 0xbf800000}, {"Rendering", "UseNewSSR", 0x7701},
        {"Rendering/NRD/Specular", "NrdSpecularPrepassBlurRadius", 0x42480000}, {"Rendering/NRD/Specular", "NrdMaxStabilizedFrameNum", 63}};
    for (int i = 0; i < 10; i++) {
        Record &r = image.records[i];
        const auto &s = all[i / 2];
        r = {nullptr, nullptr, i % 2 ? text(s.group) : text("Other"), text(s.name), 0x201, &r.value, s.value, s.value};
    }
    int bad = 0;
    auto check = [&](const char *what, bool ok) { printf("%s Smooth: %s\n", ok ? "PASS" : "FAIL", what); bad += !ok; };
    auto values = [&](uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
        const uint64_t want[] = {a, b, c, d};
        bool ok = true;
        for (int i = 0; i < 4; i++) ok &= image.records[2 * i + 3].value == want[i] && image.records[2 * i + 2].value == all[i + 1].value;
        return ok;
    };
    auto near = [](double a, double b) { return a - b < 1e-6 && b - a < 1e-6; };
    constexpr double H = 1 / 120.;
    bool changed;
    Sixty s, none;
    check("found by their names", s.find((const uint8_t *)&image, sizeof image));
    check("off as the game starts", !s.frame(changed, false, H, H) && !changed && values(0xbf800000, 0x7701, 0x42480000, 63));
    image.records[1].value = 2;
    check("on: our values, and no byte more", s.frame(changed, false, H, H) == 1 / 60. && changed && values(0x41800000, 0x7700, 0, 0) && s.frame(changed, false, H, H) && !changed);
    check("a lower aim while it is on", s.frame(changed, true, 0.01, 0.01) && !changed && values(0x41700000, 0x7700, 0, 0));
    image.records[1].value = 3;
    check("40 FPS after it: 25 ms, the aim 24, the other three as they were", near(s.frame(changed, false, H, H), 0.025) && changed && values(0x41c00000, 0x7701, 0x42480000, 63));
    check("40 FPS at 100 Hz: 30 ms, at 60 Hz 33", near(s.frame(changed, false, 0.01, 0.01), 0.03) && !changed && near(s.frame(changed, true, 1 / 60., 1 / 60.), 1 / 30.));
    image.records[1].value = 2;
    check("and back to 60", s.frame(changed, false, H, H) == 1 / 60. && changed && values(0x41800000, 0x7700, 0, 0));
    image.records[1].value = 1;
    check("off again: what was there", !s.frame(changed, false, H, H) && changed && values(0xbf800000, 0x7701, 0x42480000, 63));
    image.records[7].where = nullptr, image.records[1].value = 2;
    check("one is missing: never on", !none.find((const uint8_t *)&image, sizeof image) && !none.frame(changed, false, H, H) && !changed);
    auto aim = [](double hz) { return Sixty::aim(true, 1 / hz, 1 / hz); };
    check("the aim: 15 ms with frame generation at 100 Hz, else 16", aim(100) > 14.99f && aim(100) < 15.01f && aim(60) == 16 && aim(120) == 16 && aim(144) == 16 && Sixty::aim(false, 0.01, 0.01) == 16);
    return bad;
}
