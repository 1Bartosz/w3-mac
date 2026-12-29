// For tests/test_com.py, loaded into w3run: each time the layer of a swap chain is told to keep the shape of its picture,
// prints how much of the window's height the picture takes: 500 pixels of the game, in pixels of the screen.
// And of each picture shown: its layer, its width and when it came on the screen, in ms (0: it did not).
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <dlfcn.h>

static void (*set)(id, SEL, NSString *);
static BOOL holds(NSView *v, CALayer *l) {
    if (v.layer == l) return YES;
    for (NSView *s in v.subviews) if (holds(s, l)) return YES;
    return NO;
}
static void told(CALayer *layer, SEL sel, NSString *gravity) {
    set(layer, sel, gravity);
    void (*place)(int *, int *) = (void (*)(int *, int *))dlsym(RTLD_DEFAULT, "w3win_pointer_from_game");
    if (![layer isKindOfClass:CAMetalLayer.class] || !place) return;
    for (NSWindow *w in NSApp.windows) {
        if (!holds(w.contentView, layer)) continue;
        NSRect c = [w contentRectForFrameRect:w.frame];
        CGFloat s = w.backingScaleFactor, top = NSMaxY(NSScreen.screens.firstObject.frame);
        int x = (int)(NSMidX(c) * s), y = (int)((top - NSMaxY(c)) * s) + 10, x2 = x, y2 = y + 500;
        place(&x, &y);
        place(&x2, &y2);
        fprintf(stderr, "SHAPE %s %d\n", layer.contentsGravity.UTF8String, y2 - y);
    }
}
static id<CAMetalDrawable> (*next)(id, SEL);
static id<CAMetalDrawable> drawable(CAMetalLayer *layer, SEL sel) {
    id<CAMetalDrawable> d = next(layer, sel);
    const void *of = (__bridge void *)layer;
    const unsigned long width = d.texture.width;
    [d addPresentedHandler:^(id<MTLDrawable> x) { fprintf(stderr, "SHOWN %p %lu %.3f\n", of, width, x.presentedTime * 1000); }];
    return d;
}
__attribute__((constructor)) static void start(void) {
    Method n = class_getInstanceMethod(CAMetalLayer.class, @selector(nextDrawable));
    next = (void *)method_setImplementation(n, (IMP)drawable);
    // on the class itself: CAMetalLayer may have none of its own
    Method m = class_getInstanceMethod(CAMetalLayer.class, @selector(setContentsGravity:));
    set = (void *)method_getImplementation(m);
    if (!class_addMethod(CAMetalLayer.class, @selector(setContentsGravity:), (IMP)told, method_getTypeEncoding(m))) method_setImplementation(m, (IMP)told);
}
