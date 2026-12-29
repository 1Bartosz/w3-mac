// The option "60 FPS" of the graphics menu (host/w3win/menu.c). In the game's settings it is one that only DLSS reads,
// DLSSGNumFramesToGenerate = 2, so the game keeps it with the others. While it is on
// - four values that the game reads from rendering.ini alone, and looks at in every frame, are ours: the frame time
//   its dynamic resolution aims at, the older and cheaper reflections, and two passes less of their denoiser;
// - framegen.cpp shows each frame for 1/60 s, where frame generation gives it no other time.
// Turned off, the four are again what they were.
#pragma once
#include "settings.hpp"

struct Sixty {
    static constexpr double FRAME = 1 / 60.;
    bool found = false, on = false;

    bool find(const uint8_t *image, size_t size) {  // settings.hpp
        Name names[COUNT];
        uint8_t *values[COUNT];
        for (int i = 0; i < COUNT; i++) names[i] = settings[i].name;
        found = find_settings(image, size, names, values, COUNT);
        for (int i = 0; i < COUNT; i++) settings[i].value = (uint32_t *)values[i];
        return found;
    }
    // once a frame: is the option on. changed: since the last time
    bool frame(bool &changed) {
        const bool now = found && *settings[0].value == 2;
        if ((changed = now != on))
            for (int i = 1; i < COUNT; i++) {
                Setting &s = settings[i];
                uint32_t v = 0;
                memcpy(&v, s.value, s.bytes);
                if (now) s.before = v;
                memcpy(s.value, now ? &s.ours : &s.before, s.bytes);
            }
        return on = now;
    }

private:
    struct Setting { Name name; size_t bytes; uint32_t ours, before; uint32_t *value; };
    static constexpr int COUNT = 5;
    Setting settings[COUNT] = {
        {{"PostProcess", "DLSSGNumFramesToGenerate"}, 4, 2, 0, nullptr},
        {{"Rendering/DRS", "FixedTargetFrameTime"}, 4, 0x41800000, 0, nullptr},  // 16.0 ms
        {{"Rendering", "UseNewSSR"}, 1, 0, 0, nullptr},
        {{"Rendering/NRD/Specular", "NrdSpecularPrepassBlurRadius"}, 4, 0, 0, nullptr},  // 0.0
        {{"Rendering/NRD/Specular", "NrdMaxStabilizedFrameNum"}, 4, 0, 0, nullptr},
    };
};
