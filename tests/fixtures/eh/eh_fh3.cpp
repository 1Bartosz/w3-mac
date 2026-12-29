// eh_fh3.cpp: C++ exceptions under __CxxFrameHandler3. build.cmd compiles this file with
// /d2FH4-, so its functions get the FH3 tables (unwind map, try map) that 78 functions of
// witcher3.exe still have; MSVC 19.52 gives everything else FH4. The functions have C++ linkage:
// /EHsc assumes extern "C" never throws and would drop their tables.
extern "C" void eh_say(const char *s);   // eh.cpp: one line of output

struct Noisy3 {
    const char *drop;
    Noisy3(const char *make, const char *d) : drop(d) { eh_say(make); }
    ~Noisy3() { eh_say(drop); }
};

__declspec(noinline) static void fh3_throw(int code) {
    Noisy3 n("  make fh3 thrower", "  drop fh3 thrower");
    throw code;
}

// Destructor states only, no try: the shape of the game's FH3 functions.
__declspec(noinline) int fh3_frames(int code) {
    Noisy3 n("  make fh3 frame", "  drop fh3 frame");
    fh3_throw(code);
    return 0;
}

__declspec(noinline) int fh3_catch(int code) {
    try {
        Noisy3 n("  make fh3 in try", "  drop fh3 in try");
        return fh3_frames(code);
    } catch (int v) {
        return v + 1;
    }
}
