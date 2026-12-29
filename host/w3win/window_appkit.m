// NSWindow and the AppKit event pump for w3win (window.c).
//
// AppKit runs on the process's main thread. The game runs on a thread of its own (runtime/main.c),
// so the main thread runs w3_appkit_run_main: a run loop that serves the main dispatch queue until
// the game ends. Calls from game threads go to it with dispatch_sync. Without that loop (a test
// harness with its own main) a window call from another thread says [RED] once and does nothing,
// rather than wait forever.
//
// window.c works in Windows pixels with y going down from the top of the screen; NSWindow takes
// points with y going up from the bottom. The conversion uses the primary screen and its scale.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>  // KBGetLayoutType
#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef unsigned short w3_wchar_t;
void w3_window_close_requested(void *hwnd);
void w3_window_frame_changed(void *hwnd, int x, int y, int cx, int cy);
void w3_window_active(void *hwnd, int on);
void w3_input_key(void *hwnd, unsigned code, int down);
void w3_input_move(void *hwnd, int dx, int dy, int x, int y);
void w3_input_button(void *hwnd, unsigned button, int down, int x, int y);
void w3_input_wheel(void *hwnd, int notches, int x, int y);

#define WS_CAPTION 0x00c00000u
#define WS_THICKFRAME 0x00040000u

static atomic_int main_running;   // w3_appkit_run_main serves the main queue
static int app_ready;              // NSApp made (main thread only)
static int input(NSEvent *ev);     // below
static void pointer_state(void);

// Runs the block on the main thread; 0 when it cannot.
static int on_main(void (^block)(void)) {
    if (pthread_main_np()) {
        block();
        return 1;
    }
    if (!atomic_load(&main_running)) {
        static atomic_int said;
        if (!atomic_exchange(&said, 1))
            fprintf(stderr, "[RED] w3win: a window call from a game thread, but the main thread runs no AppKit loop\n");
        return 0;
    }
    dispatch_sync(dispatch_get_main_queue(), block);
    return 1;
}

void w3_appkit_run_main(volatile int *done) {
    atomic_store(&main_running, 1);
    while (!*done) {
        @autoreleasepool {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
        }
    }
    atomic_store(&main_running, 0);
}

static void app_ensure(void) {   // main thread
    if (app_ready) return;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];
    // Quit in the Dock ends in exit(), whose handlers take the graphics library apart while the game's threads are in
    // it: end as ExitProcess does
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationWillTerminateNotification object:nil queue:nil
                                                usingBlock:^(NSNotification *n) { fflush(stdout); fflush(stderr); _exit(0); }];
    app_ready = 1;
}

void w3_appkit_pump(void) {
    static atomic_int any;          // no NSApp yet: nothing to pump, and no trip to the main thread
    if (!atomic_load(&any)) {
        if (!app_ready) return;
        atomic_store(&any, 1);
    }
    on_main(^{
        NSEvent *ev;
        while ((ev = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                           inMode:NSDefaultRunLoopMode dequeue:YES]))
            if (!input(ev)) [NSApp sendEvent:ev];
        pointer_state();  // becoming active comes after becoming key
    });
}

// Screen size in pixels. CoreGraphics may be asked from any thread.
void w3_appkit_screen(int *w, int *h) {
    static atomic_int cw, ch;
    if (!atomic_load(&cw)) {
        CGDisplayModeRef m = CGDisplayCopyDisplayMode(CGMainDisplayID());
        int pw = m ? (int)CGDisplayModeGetPixelWidth(m) : 0, ph = m ? (int)CGDisplayModeGetPixelHeight(m) : 0;
        if (m) CGDisplayModeRelease(m);
        if (pw <= 0 || ph <= 0) pw = 1920, ph = 1080;   // no display (a headless run)
        atomic_store(&ch, ph);
        atomic_store(&cw, pw);
    }
    *w = atomic_load(&cw);
    *h = atomic_load(&ch);
}

// The screen Cocoa's coordinates and CGMainDisplayID start from. +mainScreen is another one: that of the
// window with the keyboard focus.
static NSScreen *primary(void) { return NSScreen.screens.firstObject; }

// The screen the game's window is on, its largest visible one. That may be another than the primary: with a MacBook's lid
// opened during the game its own screen becomes the primary, and the window stays on the monitor.
static NSScreen *of_window(void) {  // main thread
    NSScreen *best = nil;
    CGFloat most = 0;
    for (NSWindow *w in NSApp.windows) {
        const CGFloat area = w.frame.size.width * w.frame.size.height;
        if (w.visible && w.screen && area > most) most = area, best = w.screen;
    }
    return best ? best : primary();
}

// For how long the screen of the game's window can show a picture evenly: at least, and in what steps, in seconds. The
// steps are the shortest time again: displayUpdateGranularity says 4.17 ms of the MacBook's own screen, but asked for
// 12.5 ms it shows 16.67. AppKit is asked on the main thread, now and then, as the user
// may change the screen or move the window: the answer is the one from before.
void w3win_screen(double *shortest, double *step) {
    static _Atomic double least = 1 / 60., more = 1 / 60.;
    static _Atomic unsigned calls;
    if (atomic_fetch_add(&calls, 1) % 64 == 0)
        dispatch_async(dispatch_get_main_queue(), ^{
            NSScreen *s = of_window();
            const double a = s.minimumRefreshInterval;
            if (a <= 0) return;  // no screen
            atomic_store(&least, a), atomic_store(&more, a);
        });
    *shortest = atomic_load(&least), *step = atomic_load(&more);
}

// How many pictures have come on the screen, or were dropped on the way: counted from the first call on. The graphics
// library does not tell, so each picture is asked as the layer gives it out.
static _Atomic long pictures;
static id<CAMetalDrawable> (*next_drawable)(id, SEL);
static id<CAMetalDrawable> counted_drawable(id layer, SEL sel) {
    id<CAMetalDrawable> d = next_drawable(layer, sel);
    [d addPresentedHandler:^(id<MTLDrawable> x) { (void)x; atomic_fetch_add(&pictures, 1); }];
    return d;
}
long w3win_pictures(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        Method m = class_getInstanceMethod(CAMetalLayer.class, @selector(nextDrawable));
        next_drawable = (void *)method_getImplementation(m);
        method_setImplementation(m, (IMP)counted_drawable);
    });
    return atomic_load(&pictures);
}

static int moving;   // main thread: a call of the game changes the window, the delegate has nothing to tell

@interface W3WindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) void *hwnd;
@end

@implementation W3WindowDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    w3_window_close_requested(self.hwnd);   // the game decides, through WM_CLOSE
    return NO;
}
static void tell_frame(W3WindowDelegate *d, NSNotification *n) {
    NSWindow *win = n.object;
    if (moving) return;                     // the game did it and knows
    NSRect c = [win contentRectForFrameRect:win.frame];
    CGFloat s = win.backingScaleFactor, top = NSMaxY(primary().frame);
    w3_window_frame_changed(d.hwnd, (int)lround(c.origin.x * s), (int)lround((top - NSMaxY(c)) * s), (int)lround(c.size.width * s),
                            (int)lround(c.size.height * s));
}
- (void)windowDidMove:(NSNotification *)n { tell_frame(self, n); }
- (void)windowDidResize:(NSNotification *)n { tell_frame(self, n); }
- (void)windowDidBecomeKey:(NSNotification *)n { (void)n; if (!moving) w3_window_active(self.hwnd, 1); pointer_state(); }
- (void)windowDidResignKey:(NSNotification *)n { (void)n; if (!moving) w3_window_active(self.hwnd, 0); pointer_state(); }
@end

@interface W3Window : NSWindow
@end
@implementation W3Window
- (BOOL)canBecomeKeyWindow { return YES; }    // also without a title bar (a full screen window)
- (BOOL)canBecomeMainWindow { return YES; }
- (NSRect)constrainFrameRect:(NSRect)r toScreen:(NSScreen *)s { (void)s; return r; }  // over the menu bar, as Windows allows
@end

static NSWindowStyleMask mask_of(unsigned style) {
    if ((style & WS_CAPTION) != WS_CAPTION) return NSWindowStyleMaskBorderless;
    return NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
         | (style & WS_THICKFRAME ? NSWindowStyleMaskResizable : 0);
}

// The game's full screen is a window without a title over the whole screen. macOS draws the menu bar and the Dock over
// it, as over any window, unless the application asks to hide them; it does so only while that one is active.
static void screen_state(void) {  // main thread
    if (!app_ready) return;
    BOOL full = NO;
    for (NSWindow *w in NSApp.windows)
        full |= [w isKindOfClass:W3Window.class] && w.visible && w.styleMask == NSWindowStyleMaskBorderless && w.screen && NSContainsRect(w.frame, w.screen.frame);
    const NSApplicationPresentationOptions want = full ? NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar : NSApplicationPresentationDefault;
    if (NSApp.presentationOptions != want) NSApp.presentationOptions = want;
}

int w3_appkit_active(void) { return NSApp.active; }  // any thread: a flag of its own

// The client rectangle, in Windows pixels, and the frame of the style
void w3_appkit_set_frame(void *nswindow, int x, int y, int w, int h, unsigned style) {
    on_main(^{
        NSWindow *win = (__bridge NSWindow *)nswindow;
        CGFloat s = win.backingScaleFactor, top = NSMaxY(primary().frame);
        moving++;
        if (win.styleMask != mask_of(style)) win.styleMask = mask_of(style);
        [win setFrame:[win frameRectForContentRect:NSMakeRect(x / s, top - (y + h) / s, w / s, h / s)] display:YES];
        moving--;
        screen_state();
    });
}

static NSString *string16(const w3_wchar_t *t) {
    size_t n = 0;
    while (t && t[n]) n++;
    return n ? [[NSString alloc] initWithBytes:t length:n * 2 encoding:NSUTF16LittleEndianStringEncoding] : @"";
}
void w3_appkit_set_title(void *nswindow, const w3_wchar_t *title) {
    NSString *s = string16(title);
    on_main(^{ [(__bridge NSWindow *)nswindow setTitle:s]; });
}

// ---- the pointer, in Windows pixels of the main screen
static double scale(void) {  // pixels per point of CoreGraphics
    int w, h;
    w3_appkit_screen(&w, &h);
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    return b.size.width > 0 ? w / b.size.width : 1;
}
static CGPoint pointer(void) {
    CGEventRef e = CGEventCreate(0);
    CGPoint p = e ? CGEventGetLocation(e) : CGPointZero;
    if (e) CFRelease(e);
    return p;
}
void w3_appkit_pointer(int *x, int *y) {
    CGPoint p = pointer();
    double k = scale();
    *x = (int)(p.x * k);
    *y = (int)(p.y * k);
}

// main thread only
static int hidden, clipped, is_hidden, is_held;
static CGRect clip;                    // in points
static CGPoint jump;                   // what the last warp adds to the movement of the next event

static void warp(CGPoint to) {
    CGPoint from = pointer();
    jump.x += to.x - from.x;
    jump.y += to.y - from.y;
    CGWarpMouseCursorPosition(to);
    if (!is_held) CGAssociateMouseAndMouseCursorPosition(true);  // without it macOS drops the events of the next 0.25 s
}

// Into the rectangle of ClipCursor, as Windows does: a click outside would go to another program
static void confine(CGPoint p) {
    CGPoint in = {fmax(fmin(p.x, CGRectGetMaxX(clip) - 1), CGRectGetMinX(clip)), fmax(fmin(p.y, CGRectGetMaxY(clip) - 1), CGRectGetMinY(clip))};
    if (in.x != p.x || in.y != p.y) warp(in);
}

// What the game asked for holds only while its window has the keyboard. A pointer that is hidden and confined
// (the camera) stays where it is: the movement still arrives, and it cannot leave the window or click the Dock.
static void pointer_state(void) {
    int on = app_ready && NSApp.active && [NSApp.keyWindow isKindOfClass:W3Window.class];
    int hide = on && hidden, hold = hide && clipped;
    if (hide != is_hidden) { if (hide) [NSCursor hide]; else [NSCursor unhide]; is_hidden = hide; }
    if (hold && !is_held) confine(pointer());
    if (hold != is_held) { CGAssociateMouseAndMouseCursorPosition(!hold); is_held = hold; }
}
void w3_appkit_show_pointer(int on) { on_main(^{ hidden = !on; pointer_state(); }); }
void w3_appkit_clip(int on, int left, int top, int right, int bottom) {
    on_main(^{
        double k = scale();
        clipped = on;
        clip = CGRectMake(left / k, top / k, (right - left) / k, (bottom - top) / k);
        pointer_state();
    });
}
// Only while the game is the active application: otherwise the pointer belongs to another program
void w3_appkit_move_pointer(int x, int y) {
    on_main(^{
        if (!app_ready || !NSApp.active) return;
        double k = scale();
        warp(CGPointMake(x / k, y / k));
    });
}

// Keyboards with the ISO layout give the key left of 1 and the key left of Z each other's codes
static unsigned code_of(NSEvent *ev) {
    unsigned c = ev.keyCode;
    return (c == 10 || c == 50) && KBGetLayoutType(LMGetKbdType()) == kKeyboardISO ? 60 - c : c;
}

// ---- keyboard and mouse: an event of the window with the keyboard goes to input.c. 1: AppKit must not see it
static int input(NSEvent *ev) {
    W3WindowDelegate *d = (W3WindowDelegate *)NSApp.keyWindow.delegate;
    if (![d isKindOfClass:W3WindowDelegate.class]) return 0;
    NSEventType t = ev.type;
    switch (t) {
    case NSEventTypeKeyDown:
        if (ev.modifierFlags & NSEventModifierFlagCommand) {  // shortcuts of macOS; there is no menu to take Cmd-Q
            if (ev.keyCode != 12) return 0;
            if (!ev.ARepeat) w3_window_close_requested(d.hwnd);
            return 1;
        }
        w3_input_key(d.hwnd, code_of(ev), ev.ARepeat ? 2 : 1);
        return 1;
    case NSEventTypeKeyUp: w3_input_key(d.hwnd, code_of(ev), 0); return 1;
    case NSEventTypeFlagsChanged: {
        // the bit of each key (NX_DEVICE...KEYMASK of IOLLEvent.h): the common flags do not tell left from right
        static const struct { unsigned short code; unsigned bit; } bits[] = {{54, 0x10}, {55, 0x08}, {56, 0x02}, {58, 0x20}, {59, 0x01}, {60, 0x04}, {61, 0x40}, {62, 0x2000}};
        for (unsigned i = 0; i < sizeof bits / sizeof *bits; i++)
            if (bits[i].code == ev.keyCode) w3_input_key(d.hwnd, ev.keyCode, (ev.modifierFlags & bits[i].bit) != 0);
        if (ev.keyCode == 57) w3_input_key(d.hwnd, 57, 1), w3_input_key(d.hwnd, 57, 0);  // Caps Lock: one event per press
        return 0;
    }
    case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged:
    case NSEventTypeLeftMouseDown: case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseDown: case NSEventTypeRightMouseUp:
    case NSEventTypeOtherMouseDown: case NSEventTypeOtherMouseUp: case NSEventTypeScrollWheel: break;
    default: return 0;
    }
    if (!ev.CGEvent) return 0;
    CGPoint p = CGEventGetLocation(ev.CGEvent);
    double k = scale();
    int x = (int)(p.x * k), y = (int)(p.y * k);
    static double restx, resty, wheel;  // parts of a whole step, kept for the next event
    if (t == NSEventTypeScrollWheel) {
        double s = ev.scrollingDeltaY * (ev.directionInvertedFromDevice ? -1 : 1);
        if (ev.momentumPhase != NSEventPhaseNone) return 0;                 // the fingers are gone
        if (ev.hasPreciseScrollingDeltas) wheel += s / 40;                   // a trackpad: 40 points are a notch
        else if (s) wheel = s > 0 ? fmax(1, round(s)) : fmin(-1, round(s));  // a wheel: every event at least one
        int n = (int)wheel;
        wheel -= n;
        w3_input_wheel(d.hwnd, n, x, y);
        return 0;
    }
    if (t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged || t == NSEventTypeRightMouseDragged || t == NSEventTypeOtherMouseDragged) {
        restx += ev.deltaX - jump.x;
        resty += ev.deltaY - jump.y;
        jump = CGPointZero;
        int dx = (int)restx, dy = (int)resty;
        restx -= dx;
        resty -= dy;
        w3_input_move(d.hwnd, dx, dy, x, y);
        if (clipped && !is_held) confine(p);
        return 0;
    }
    int down = t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown || t == NSEventTypeOtherMouseDown;
    w3_input_button(d.hwnd, (unsigned)ev.buttonNumber, down, x, y);
    return 0;
}
int w3_appkit_refresh(void) {
    CGDisplayModeRef m = CGDisplayCopyDisplayMode(CGMainDisplayID());
    double r = m ? CGDisplayModeGetRefreshRate(m) : 0;
    if (m) CGDisplayModeRelease(m);
    return r >= 1 ? (int)lround(r) : 60;
}

// x, y, w, h: the client rectangle in Windows pixels.
void *w3_appkit_create_window(void *hwnd, const w3_wchar_t *title, int x, int y, int w, int h, unsigned style) {
    __block NSWindow *win = nil;
    on_main(^{
        app_ensure();
        NSString *name = string16(title);
        NSScreen *screen = primary();
        CGFloat s = screen ? screen.backingScaleFactor : 1, top = screen ? NSMaxY(screen.frame) : 0;
        NSRect content = NSMakeRect(x / s, top - (y + h) / s, w / s, h / s);
        win = [[W3Window alloc] initWithContentRect:content styleMask:mask_of(style) backing:NSBackingStoreBuffered defer:NO];
        [win setTitle:name];
        [win setReleasedWhenClosed:NO];
        win.acceptsMouseMovedEvents = YES;
        W3WindowDelegate *d = [W3WindowDelegate new];
        d.hwnd = hwnd;
        win.delegate = d;
        objc_setAssociatedObject(win, "w3.delegate", d, OBJC_ASSOCIATION_RETAIN);   // the delegate is weak
    });
    return win ? (__bridge_retained void *)win : 0;
}

void w3_appkit_show_window(void *nswindow, int show) {
    if (!nswindow) return;
    on_main(^{
        NSWindow *win = (__bridge NSWindow *)nswindow;
        moving++;
        if (show) {
            [win makeKeyAndOrderFront:nil];
            [NSApp activateIgnoringOtherApps:YES];
        } else {
            [win orderOut:nil];
        }
        moving--;
        screen_state();
    });
}

void w3_appkit_close_window(void *nswindow) {
    if (!nswindow) return;
    if (!on_main(^{
            NSWindow *win = (__bridge NSWindow *)nswindow;
            win.delegate = nil;
            [win close];
            screen_state();
        }))
        return;   // no main loop: leave it, closing it from here would break AppKit
    CFBridgingRelease(nswindow);
}

// The Metal layers in the window show their picture in its own shape, on black. The library's view fills the window
// and gets its layer on the main thread, in the queue before this.
static void keep_shape(NSView *v) {
    if ([v.layer isKindOfClass:CAMetalLayer.class]) {
        v.layer.contentsGravity = kCAGravityResizeAspect;
        v.layer.backgroundColor = NSColor.blackColor.CGColor;
    }
    for (NSView *s in v.subviews) keep_shape(s);
}
void w3_appkit_keep_shape(void *nswindow) {
    on_main(^{
        NSWindow *win = (__bridge NSWindow *)nswindow;
        win.backgroundColor = NSColor.blackColor;
        keep_shape(win.contentView);
    });
}

void *w3_appkit_view(void *nswindow) {
    __block void *view = 0;
    on_main(^{
        NSView *v = ((__bridge NSWindow *)nswindow).contentView;
        if (!objc_getAssociatedObject(v, "w3.kept")) {   // one reference that nobody gives back
            objc_setAssociatedObject(v, "w3.kept", @YES, OBJC_ASSOCIATION_RETAIN);
            CFBridgingRetain(v);
        }
        view = (__bridge void *)v;
    });
    return view;
}
