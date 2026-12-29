// How many pictures may wait for the screen when the game presents (framegen.cpp). The game presents as soon as it can
// and then waits for its buffers, so what it draws grew old in that queue: 127 ms from the mouse to the screen at 100
// pictures a second, 89 with this limit. It waits in Present, before the next frame reads the mouse.
//
// A picture may never come on the screen (a covered window, another size): one that is waited for too long is taken as
// lost, and for a while, ever longer, there is no limit, so that the game is not held up.
#pragma once
#include <algorithm>

struct Backlog {
    static constexpr double PATIENCE = 0.1;  // seconds; longer than any screen shows pictures of a running game
    const int most;                          // 0: no limit
    explicit Backlog(int most_) : most(most_) {}

    // before the game's picture is sent: waits until no more than `most` are on their way.
    // shown(): how many have come on the screen or were dropped; now(): seconds; rest(): sleeps a little
    template <class Shown, class Now, class Rest> void wait(Shown shown, Now now, Rest rest) {
        if (!most) return;
        const double from = now();
        for (bool waited = false;; waited = true) {
            const long n = shown();
            sent = std::max(sent, n);  // some taken as lost came after all
            if (from < again) return;
            if (sent - n <= most) {
                if (waited) pause = 1;
                return;
            }
            if (now() - from > PATIENCE) {
                sent = n, again = now() + pause, pause = std::min(2 * pause, 60.);
                return;
            }
            rest();
        }
    }
    void add(int pictures) { sent += pictures; }

private:
    long sent = 0;
    double again = 0, pause = 1;
};
