// The pace of frame generation (framegen.cpp): for how long each picture stays on the screen, so that the picture
// between two frames and the frame after it come at even times.
//
// Both are shown for the same time, one that the screen can keep (window_appkit.m: the built-in one 8.33 ms, a 100 Hz
// monitor 10 ms, and their multiples). It is half the usual time of the last frames rounded up to such a time. A frame
// then takes twice that: the game waits for the screen. So from its frames alone it cannot be seen whether a shorter
// time would do: that is tried now and then, more seldom while it fails.
//
// Once there are pictures between, a frame that comes too late stays for one step of the screen more, and that is all: a
// few of them are no reason to go back to half as many pictures. On a 100 Hz monitor "Smooth" with one between makes 48
// to 50 real frames and 96 to 100 pictures, and one frame in 15 is late. LATE is how much longer than the pictures the
// frames may be on average.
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
    static constexpr double SPARE = 1.03, LATE = 1.1, SELDOM = 20;  // to begin; to go on; seconds between two tries, at most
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
        } else if (const double t = fit(usual, LATE); !t || t > target + step / 2) {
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

    // the shortest time of the screen's that frames of this length keep; 0: none
    double fit(double frame, double spare = SPARE) const {
        for (double t = shortest; t < LONGEST + 0.0002; t += step)
            if (2 * t * spare >= frame) return t;
        return 0;
    }
    // Twice as many pictures for a quarter fewer real frames is a good exchange while 40 of them are left; below that
    // hardly any may go
    bool worth(double t) const { return t && 2 * t <= base * (2 * t < 1 / 39. ? 1.35 : 1.15); }
    void change(double t) { target = t, count = 0, settle = 3, over = 0; }  // frames on their way have the old pace
};
