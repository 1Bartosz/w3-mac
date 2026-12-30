// The option "Smooth" of the graphics menu (host/w3win/menu.c). In the game's settings it is one that only DLSS reads,
// DLSSGNumFramesToGenerate = 2, so the game keeps it with the others. While it is on
// - four values that the game reads from rendering.ini alone, and looks at in every frame, are ours: the frame time
//   its dynamic resolution aims at, the older and cheaper reflections, and two passes less of their denoiser;
// - framegen.cpp shows each frame for 1/60 s, where frame generation gives it no other time.
//   With frame generation on as well, the resolution aims lower where the screen can show two pictures in little more
//   than 1/60 s: on a 100 Hz monitor both have 20 ms, and the game does not count the one between among its work.
// Turned off, the four are again what they were.
#pragma once
#include "settings.hpp"
#include <algorithm>

struct Sixty {
    static constexpr double FRAME = 1 / 60., BETWEEN = 0.005;  // what a picture between leaves the game less
    bool found = false, on = false;

    bool find(const uint8_t *image, size_t size) {  // settings.hpp
        Name names[COUNT];
        uint8_t *values[COUNT];
        for (int i = 0; i < COUNT; i++) names[i] = settings[i].name;
        found = find_settings(image, size, names, values, COUNT);
        for (int i = 0; i < COUNT; i++) settings[i].value = (uint32_t *)values[i];
        return found;
    }
    // the frame time to aim at, in ms. generation: it is on; the screen's times in seconds, as in pacer.hpp
    static float aim(bool generation, double shortest, double step) {
        double t = shortest;
        while (2 * t < 1.05 * FRAME) t += step;
        return generation ? (float)std::min(16., (2 * t - BETWEEN) * 1000) : 16;
    }
    // once a frame: is the option on. changed: since the last time
    bool frame(bool &changed, float ms) {
        const bool now = found && *settings[0].value == 2;
        if ((changed = now != on))
            for (int i = 1; i < COUNT; i++) {
                Setting &s = settings[i];
                uint32_t v = 0;
                memcpy(&v, s.value, s.bytes);
                if (now) s.before = v;
                memcpy(s.value, now ? &s.ours : &s.before, s.bytes);
            }
        if (now) memcpy(settings[1].value, &ms, sizeof ms);
        return on = now;
    }

private:
    struct Setting { Name name; size_t bytes; uint32_t ours, before; uint32_t *value; };
    static constexpr int COUNT = 5;
    Setting settings[COUNT] = {
        {{"PostProcess", "DLSSGNumFramesToGenerate"}, 4, 2, 0, nullptr},
        {{"Rendering/DRS", "FixedTargetFrameTime"}, 4, 0x41800000, 0, nullptr},  // 16.0 ms, then aim()
        {{"Rendering", "UseNewSSR"}, 1, 0, 0, nullptr},
        {{"Rendering/NRD/Specular", "NrdSpecularPrepassBlurRadius"}, 4, 0, 0, nullptr},  // 0.0
        {{"Rendering/NRD/Specular", "NrdMaxStabilizedFrameNum"}, 4, 0, 0, nullptr},
    };
};
