// host/w3dx/hdr.hpp on two settings laid out as the game's.
#include "../../host/w3dx/hdr.hpp"
#include <cstdio>

struct Record { const char *group, *name; uint64_t flags; const void *where; uint64_t usual, value; };
static struct Image { char text[4][16]; Record records[2]; } image = {{"Rendering", "AllowReflex", "Visuals", "HdrEnabled"}, {}};

int main() {
    for (int i = 0; i < 2; i++) image.records[i] = {image.text[2 * i], image.text[2 * i + 1], 0x100, &image.records[i].value, 1, 0x7701};
    uint64_t &wanted = image.records[0].value, &enabled = image.records[1].value;
    int bad = 0;
    auto check = [&](const char *what, bool ok) { printf("%s HDR: %s\n", ok ? "PASS" : "FAIL", what); bad += !ok; };
    Hdr h, none;
    check("found by their names", h.find((const uint8_t *)&image, sizeof image));
    check("on: the game's own", !h.frame() && enabled == 0x7701);
    enabled = 0x7700;
    check("on, a screen without HDR: left off", !h.frame() && enabled == 0x7700);
    enabled = 0x7701, wanted = 0x7700;
    check("off: turned off once, and no byte more", h.frame() && enabled == 0x7700 && !h.frame() && enabled == 0x7700);
    enabled = 0x7701;
    check("off: the game turns it on, a start or another screen", h.frame() && enabled == 0x7700);
    wanted = 0x7701;
    check("on again", h.frame() && enabled == 0x7701 && !h.frame());
    enabled = 0x7700;
    check("the game takes it back on a screen without HDR", !h.frame() && enabled == 0x7700);
    image.records[1].where = nullptr;
    wanted = 0x7700, enabled = 0x7701;
    check("one is missing: nothing done", !none.find((const uint8_t *)&image, sizeof image) && !none.frame() && enabled == 0x7701);
    return bad;
}
