// The option "FPS HUD" of the display menu (host/w3win/menu.c, hud.m). The choice is kept in a setting that the game
// saves with the others and only looks at when it loads NVIDIA's Streamline, ShowStreamlineConsole: false at first.
#pragma once
#include "settings.hpp"

struct Hud {
    bool found = false;
    bool find(const uint8_t *image, size_t size) { return found = find_settings(image, size, NAMES, values, 1); }
    bool on() const { return found && *values[0]; }

private:
    static constexpr Name NAMES[1] = {{"Rendering", "ShowStreamlineConsole"}};
    uint8_t *values[1]{};
};
