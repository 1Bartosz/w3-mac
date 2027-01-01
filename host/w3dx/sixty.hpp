// The option "Smooth" of the graphics menu (host/w3win/menu.c). In the game's settings it is one that only DLSS reads,
// DLSSGNumFramesToGenerate = 2 or 3, so the game keeps it with the others. At 2, "60 FPS",
// - four values that the game reads from rendering.ini alone, and looks at in every frame, are ours: the frame time
//   its dynamic resolution aims at, the older and cheaper reflections, and two passes less of their denoiser;
// - framegen.cpp shows each frame for 1/60 s, where frame generation gives it no other time.
//   With frame generation on as well, the resolution aims lower where the screen can show two pictures in little more
//   than 1/60 s: on a 100 Hz monitor both have 20 ms, and the game does not count the one between among its work.
// At 3, "40 FPS", the picture is that of the other options: only the frame time is ours, and each frame is shown for the
// shortest even time of the screen that is not under 1/40 s: 25 ms on the built-in one, 30 on a 100 Hz monitor.
// Turned off, the four are again what they were.
#pragma once
#include "settings.hpp"
#include <algorithm>

struct Sixty {
    static constexpr double FRAME = 1 / 60., BETWEEN = 0.005;  // what a picture between leaves the game less
    static constexpr double SPARE = 0.001;                     // of a frame at "40 FPS", that the screen need not wait
    bool found = false;
    int on = 0;  // 60, 40 or 0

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
    // for how long a frame is shown at "40 FPS", seconds
    static double forty(double shortest, double step) {
        double t = shortest;
        while (t < 0.98 / 40) t += step;
        return t;
    }
    // once a frame: for how long it is to be shown, 0 with the option off. changed: the option, since the last time
    double frame(bool &changed, bool generation, double shortest, double step) {
        const uint32_t chosen = found ? *settings[0].value : 0;
        const int now = chosen == 2 ? 60 : chosen == 3 ? 40 : 0;
        if ((changed = now != on))
            for (int i = 1; i < COUNT; i++) {
                Setting &s = settings[i];
                const bool was = i < ours(on), is = i < ours(now);
                if (is && !was) s.before = 0, memcpy(&s.before, s.value, s.bytes);
                if (is != was) memcpy(s.value, is ? &s.ours : &s.before, s.bytes);
            }
        on = now;
        if (!on) return 0;
        const double shown = on == 60 ? FRAME : forty(shortest, step);
        const float ms = on == 60 ? aim(generation, shortest, step) : (float)((shown - SPARE) * 1000);
        memcpy(settings[1].value, &ms, sizeof ms);
        return shown;
    }

private:
    static int ours(int mode) { return mode == 60 ? COUNT : mode == 40 ? 2 : 1; }  // the settings before this one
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
