// For tests/test_com.py: host/w3dx/pacer.hpp with a made-up game. A frame takes the game some time, 3 ms more with a
// picture between, and never less than twice the time of a picture on the screen; without one, than the limit. One in
// a hundred takes 30 ms more, and four in a row now and then 7 ms.
#include "../../host/w3dx/pacer.hpp"
#include <cstdio>
#include <cstdlib>

static double now = 100;
struct Ran { double target, share; int changes; };  // the last one, how much of the time it was that, how often it changed
static Ran run(Pacer &p, double ms, double spread, double seconds, double limit = 0) {
    const double end = now + seconds;
    double at[4096], before = p.target;
    int n = 0, changes = 0, same = 0;
    while (now < end && n < 4096) {
        const double work = (n % 100 == 99) * 0.03 + (n % 300 >= 250 && n % 300 < 254) * 0.007 + (ms + (2 * drand48() - 1) * spread) / 1000 + (p.target ? 0.003 : 0);
        const double least = p.target ? 2 * p.target : limit / 1000;
        now += work > least ? work : least;
        at[n++] = p.frame(now + (2 * drand48() - 1) * 0.002);  // the game is not told of a frame as evenly as the screen shows it
        changes += p.target != before, before = p.target;
    }
    for (int i = 0; i < n; i++) same += at[i] == p.target;
    return {p.target * 1000, (double)same / n, changes};
}
int main() {
    int bad = 0;
    auto check = [&](const char *what, Ran r, double target, double share, int most) {
        const bool ok = r.target > target - 0.01 && r.target < target + 0.01 && r.share >= share && r.changes <= most;
        printf("%s %s: %.2f ms for %.1f%%, %d changes\n", ok ? "PASS" : "FAIL", what, r.target, 100 * r.share, r.changes);
        bad += !ok;
    };
    // the built-in screen: 8.33 ms and its multiples. Real frames are not given away for shown ones: 60 are not made 30
    { Pacer p; p.screen(1 / 120., 1 / 120.); check("120 Hz, 15.5 ms, limited to 60: 54 with one between", run(p, 15.5, 0.7, 80, 1000 / 60.), 8.33, 0.96, 1);
      check("then 12 ms", run(p, 12, 0.7, 80, 1000 / 60.), 8.33, 0.2, 1);
      check("then 23 ms: 43 frames are not made 30", run(p, 23, 1, 60), 0, 0.96, 3);
      check("then 29.5 ms", run(p, 29.5, 1, 60), 16.67, 0.85, 7);
      check("then 40 ms: too slow", run(p, 40, 1, 20), 0, 0.9, 1); }
    { Pacer p; p.screen(0.01, 0.01); check("100 Hz, 16 ms", run(p, 16, 1, 80), 10, 0.98, 1);
      check("then 23 ms: 38 with one between", run(p, 23, 2, 60), 10, 0.98, 1);
      check("then 27 ms: too slow", run(p, 27, 2, 60), 0, 0.95, 1); }
    { Pacer p; p.screen(0.01, 0.01); check("100 Hz, 14 ms, shown every 20", run(p, 14, 1, 30, 20), 10, 0.98, 1);
      check("then 18.5 ms: 46 with one between are better than 50", run(p, 18.5, 0.5, 80, 20), 10, 0.98, 1);
      check("then 20 ms: 43 with one between", run(p, 20, 0.5, 80, 20), 10, 0.98, 1);
      check("begins in a place of 21 ms", (p = Pacer(), p.screen(0.01, 0.01), run(p, 21, 0.5, 60, 20)), 10, 0.95, 1); }
    { Pacer p; p.screen(1 / 60., 1 / 60.); check("60 Hz, 20 ms: 50 are not made 30", run(p, 20, 1, 30), 0, 1, 0);
      check("then 29.5 ms", run(p, 29.5, 1, 60), 16.67, 0.85, 5); }
    return bad;
}
