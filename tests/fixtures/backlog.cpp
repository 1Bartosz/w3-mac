// host/w3dx/backlog.hpp on a clock of its own: a game that presents a frame of two pictures every 20 ms or as soon as
// it is let, and a screen that shows a picture every 10 ms, or loses some.
#include "../../host/w3dx/backlog.hpp"
#include <cstdio>

struct Ran { double age, held; int frames; };  // ms from Present to the frame's own picture; longest wait; frames in 10 s
static Ran run(int most, int lost_every, bool hidden = false, bool late = false) {
    Backlog b(most);
    double t = 0, screen = 0, age = 0, held = 0;
    long queued = 0, shown = 0, made = 0;
    int frames = 0;
    auto advance = [&] {  // the screen up to t
        for (; screen + 0.01 <= t; screen += 0.01)
            if (queued && !hidden) queued--, shown++;
    };
    while (t < 10) {
        const double from = t;
        b.wait([&] { advance(); return late && t < 5 ? 0 : shown; }, [&] { return t; }, [&] { t += 0.0003; });
        held = std::max(held, t - from);
        b.add(2);
        for (int i = 0; i < 2; i++)
            if (made++; !lost_every || made % lost_every) queued++;
        age += queued * 10, frames++;
        // the game's own limit: its buffers, eight pictures ahead; a window nobody sees does not hold it
        for (t += 0.012;; t += 0.0003) {
            advance();
            if (queued <= 6 || hidden) break;
        }
        if (hidden) t += 0.008;
    }
    return {age / frames, held * 1000, frames};
}
int main() {
    int bad = 0;
    auto check = [&](const char *what, Ran r, double age, double held, int frames) {
        const bool ok = r.age <= age && r.held <= held && r.frames >= frames;
        printf("%s %s: %.0f ms to the screen, held for %.0f ms at most, %d frames in 10 s\n", ok ? "PASS" : "FAIL", what, r.age, r.held, r.frames);
        bad += !ok;
    };
    const Ran free = run(0, 0);
    check("no limit", free, 90, 0, 495);
    check("three pictures", run(3, 0), 52, 21, 495);
    printf("%s the limit is what makes it shorter\n", free.age > 70 ? "PASS" : "FAIL"), bad += free.age <= 70;
    check("one of 50 pictures lost", run(3, 50), 90, 101, 440);
    check("a window nobody sees", run(3, 0, true), 1e9, 101, 460);
    check("none counted for 5 s, then all", run(3, 0, false, true), 90, 101, 470);
    return bad;
}
