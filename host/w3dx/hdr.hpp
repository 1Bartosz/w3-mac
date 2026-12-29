// The option "HDR" of the display menu (host/w3win/menu.c). The game has none: it turns HDR on at every start when the
// screen does it, over what its settings say. It does follow its HdrEnabled at once when that changes. So the choice is
// kept in a setting that the game saves with the others and only looks at when it loads NVIDIA's Streamline,
// AllowReflex: false is "HDR off". While it is false, HdrEnabled is held at false too.
#pragma once
#include "settings.hpp"

struct Hdr {
    bool found = false;

    bool find(const uint8_t *image, size_t size) { return found = find_settings(image, size, NAMES, values, 2); }
    // once a frame; true: HDR was turned off or on again. On a screen without HDR the game takes "on" back itself
    bool frame() {
        if (!found) return false;
        const bool wanted = *values[0];
        if (wanted ? !ours : !*values[1]) return false;  // the game's own affair, or off already
        ours = !wanted;
        *values[1] = wanted;
        return true;
    }

private:
    static constexpr Name NAMES[2] = {{"Rendering", "AllowReflex"}, {"Visuals", "HdrEnabled"}};
    uint8_t *values[2]{};
    bool ours = false;  // it is off because of us
};
