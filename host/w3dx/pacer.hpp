// The pace of frame generation (framegen.cpp): for how long each picture stays on the screen, so that the picture
// between two frames and the frame after it come at even times.
//
// Both are shown for the same time, one that the screen can keep (window_appkit.m: the built-in one 8.33 ms, a 100 Hz
// monitor 10 ms, and their multiples). It is half the usual time of the last frames rounded up to such a time. A frame
// then takes twice that: the game waits for the screen. So from its frames alone it cannot be seen whether a shorter
// time would do: that is tried now and then, more seldom while it fails.
//
// A frame that comes too late stays for one step of the screen more, and that is all: on a 100 Hz monitor 40 real frames
// make 80 pictures, not quite even, and without those between there would be 50 at best. So frames may be longer than
// their two pictures: to begin (EARLY), and once it goes on more so (LATE), or it would go on and off at the limit. Where
// that leaves fewer than 30 real frames, hardly at all (SPARE, SOME).
//
// No picture between, as with the option off,
// - under 30 real frames a second: there is nothing even and quick enough to show (100 Hz: a frame over 20 ms would
//   have to go at 25 FPS);
// - when it would take too many of the real frames: the built-in screen would make 30 of 60, or of 43 (worth()).
#pragma once
#include <algorithm>

struct Pacer {
    static constexpr int FRAMES = 24;
    static constexpr double LONGEST = 1 / 60., COST = 0.003;  // of a picture on the screen; of making one, on the GPU
    static constexpr double EARLY = 1.2, LATE = 1.35, SPARE = 1.03, SOME = 1.1, SELDOM = 20;  // the last: seconds between two tries, at most
    double shortest = 0.01, step = 0.01;                      // the screen's times, seconds
    double target = 0;                                        // 0: no pictures between

    // a frame is ready at `now`, in seconds; returns the target
    double frame(double now) {
        const double took = now - last;
        last = now;
        if (took > 0.25) return count = 0, target;  // a pause, not a frame
        if (settle) return settle--, target;
        times[count++ % FRAMES] = took;
        if (count < FRAMES) return target;
        double sorted[FRAMES];
        std::copy(times, times + FRAMES, sorted);
        std::sort(sorted, sorted + FRAMES);
        // The mean without the hitches. Not the median: the game's thread comes here up to 2 ms early or late, and of
        // eight frames at an even 20 ms the median was at times over 20.6 (Toussaint, 100 Hz)
        double sum = 0;
        int n = 0;
        while (n < FRAMES && sorted[n] < 1.6 * sorted[FRAMES / 2]) sum += sorted[n++];
        const double usual = sum / n;
        if (!target) {
            // without the cost too: a limit of the game's or the screen may be what takes the time, not the work
            base = usual;
            double t = fit(usual + COST);
            if (!worth(t)) t = fit(usual);
            if (worth(t) && now >= retry) change(t), retry = now + 4, trying = true;
        } else if (const double t = fit(usual, true); !t || t > target + step / 2) {
            // a few slow frames in a row are gone from the last ones after FRAMES more: it has to last longer. What is
            // only tried and is far off is given up sooner
            if (++over < (trying && usual > 2.2 * target ? FRAMES / 3 : FRAMES + 8)) return target;
            // what was tried did not hold, or the scene got heavier
            wait = trying ? std::min(wait * 4, SELDOM) : 4;
            change(worth(t) ? t : 0), retry = now + wait, trying = false;
        } else if (over = 0; now >= retry && target > shortest + step / 2) {
            change(target - step), retry = now + 4, trying = true;
        } else if (now >= retry) {
            trying = false;
        }
        return target;
    }
    void screen(double shortest_, double step_) {
        if (shortest_ == shortest && step_ == step) return;
        shortest = shortest_, step = step_;
        change(0), retry = 0, wait = 4, trying = false;
    }

private:
    double times[FRAMES]{}, last = 0, retry = 0, wait = 4, base = 0;  // base: the frame without a picture between
    int count = 0, settle = 0, over = 0;
    bool trying = false;

    static bool quick(double t) { return 2 * t < 1 / 39.; }
    // the shortest time of the screen's for frames of this length; 0: none. on: there are pictures between already
    double fit(double frame, bool on = false) const {
        for (double t = shortest; t < LONGEST + 0.0002; t += step)
            if (2 * t * (quick(t) ? on ? LATE : EARLY : on ? SOME : SPARE) >= frame) return t;
        return 0;
    }
    // Twice as many pictures for a quarter fewer real frames is a good exchange while 40 of them are left; below that
    // hardly any may go
    bool worth(double t) const { return t && 2 * t <= base * (quick(t) ? 1.35 : 1.15); }
    void change(double t) { target = t, count = 0, settle = 3, over = 0; }  // frames on their way have the old pace
};
