// The messages of host/w3win/messages.c with a mouse that never stops: each time macOS is asked there is one more event.
// A program that reads until there are none, as the game does before each frame, has to come to an end. Built and run by
// tests/test_runtime.py with the other objects of the host; MESSAGES is the source, its own or a faulty one. Prints "ok".
#define w3_appkit_pump mouse_pump
#include MESSAGES
#include <stdio.h>

// what the generated code has
void w3_red(Ctx *c, u64 rva, const char *what) { (void)c; fprintf(stderr, "[RED] %#llx %s\n", rva, what); _Exit(3); }
const W3Function w3_functions[] = {{0x1000, 0}};
const u32 w3_function_count = 0;
const W3TryScope w3_try_scopes[1] = {{0, 0, 0}};
const u32 w3_try_scope_count = 0;
const W3Import w3_imports[] = {{"test.dll", "none", 0, 0}};
const u32 w3_import_count = 1;

static int trips;
void mouse_pump(void) {
    trips++;
    w3_PostMessageW(0, 0x400, 0, 0);
    nanosleep(&(struct timespec){0, 300000}, 0);  // as long as the trip to the main thread
}

int main(void) {
    MSG m;
    for (int frame = 0; frame < 20; frame++) {
        nanosleep(&(struct timespec){0, 5000000}, 0);
        const int before = trips;
        int n = 0;
        while (n < 1000 && w3_PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) n++;
        if (n == 1000) return printf("the messages have no end\n"), 1;
        if (trips == before || !n) return printf("frame %d: macOS was not asked\n", frame), 1;
    }
    if (!w3_GetMessageW(&m, 0, 0, 0) || m.message != 0x400) return printf("GetMessageW\n"), 1;
    puts("ok");
    return 0;
}
