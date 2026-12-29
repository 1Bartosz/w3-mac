// The switch "FPS HUD" of the display menu (menu.c): a line over the game's picture, new twice a second. It is in the
// middle of the upper edge, where the game has nothing: its corners have the health, the map, the quick items and the keys.
//   FPS       pictures on the screen in a second, with those that frame generation makes; "game" is without them
//   ms        a frame of the game on average, and the longest
//   the size in which the game draws, before MetalFX makes the whole picture of it
//   generated   how many pictures a second it adds; "too slow": it is on, but the game's frames take too long for it
//   CPU, GPU  how busy they are, with every program; RAM: of the game
//   the hottest place of the chip, which has the CPU and the GPU in it, or how macOS judges the heat
// framegen.cpp says at each frame whether it is on. Off, there is no view: a window that is nothing but the game's
// picture is the cheapest for macOS to show. (Apple's own panel comes only with MTL_HUD_ENABLED=1 from the start.)
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <mach/mach.h>

long w3win_pictures(void);  // window_appkit.m; w3win.h has a BOOL of its own

static NSTextField *label;  // main thread

static long gpu_busy(void) {  // percent, or -1
    long busy = -1;
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOAccelerator"));
    if (!s) return busy;
    NSDictionary *d = CFBridgingRelease(IORegistryEntryCreateCFProperty(s, CFSTR("PerformanceStatistics"), kCFAllocatorDefault, 0));
    NSNumber *n = d[@"Device Utilization %"];
    if (n) busy = n.longValue;
    IOObjectRelease(s);
    return busy;
}
static double cpu_busy(void) {  // percent of all cores since the last call
    static unsigned long long all, idle;
    host_cpu_load_info_data_t i;
    mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT;
    static mach_port_t host;
    if (!host) host = mach_host_self();
    if (host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&i, &n)) return 0;
    unsigned long long a = 0, before = all, rest = idle;
    for (int k = 0; k < CPU_STATE_MAX; k++) a += i.cpu_ticks[k];
    all = a, idle = i.cpu_ticks[CPU_STATE_IDLE];
    return a > before ? 100. * (1 - (double)(idle - rest) / (a - before)) : 0;
}
static double memory(void) {  // GB, as the Activity Monitor counts
    task_vm_info_data_t i;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n) ? 0 : i.phys_footprint / 1e9;
}

// The sensors of the chip, "PMU tdie...". macOS has no public functions for them: these are looked up, and without
// them, or without such sensors, it is 0. It takes 45 ms.
static double hottest(void) {
    static CFTypeRef (*event)(CFTypeRef, int64_t, int32_t, int64_t);
    static double (*value)(CFTypeRef, int32_t);
    static NSMutableArray *sensors;
    static CFTypeRef client;
    if (!sensors) {
        sensors = [NSMutableArray new];
        CFTypeRef (*create)(CFAllocatorRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientCreate");
        int (*match)(CFTypeRef, CFDictionaryRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientSetMatching");
        CFArrayRef (*services)(CFTypeRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientCopyServices");
        CFTypeRef (*property)(CFTypeRef, CFStringRef) = dlsym(RTLD_DEFAULT, "IOHIDServiceClientCopyProperty");
        event = dlsym(RTLD_DEFAULT, "IOHIDServiceClientCopyEvent"), value = dlsym(RTLD_DEFAULT, "IOHIDEventGetFloatValue");
        if (!create || !match || !services || !property || !event || !value || !(client = create(kCFAllocatorDefault))) return 0;
        match(client, (__bridge CFDictionaryRef)@{@"PrimaryUsagePage": @0xff00, @"PrimaryUsage": @5});  // Apple's, a temperature
        CFArrayRef found = services(client);
        for (id s in (__bridge NSArray *)found) {
            id name = CFBridgingRelease(property((__bridge CFTypeRef)s, CFSTR("Product")));
            if ([name isKindOfClass:NSString.class] && [name containsString:@"tdie"]) [sensors addObject:s];
        }
        if (found) CFRelease(found);
    }
    double most = 0;
    for (id s in sensors) {
        CFTypeRef e = event((__bridge CFTypeRef)s, 15, 0, 0);  // kIOHIDEventTypeTemperature
        if (!e) continue;
        const double t = value(e, 15 << 16);
        if (t > most && t < 150) most = t;
        CFRelease(e);
    }
    return most;
}

static void show(NSString *text) {
    dispatch_async(dispatch_get_main_queue(), ^{
        NSView *in = nil;  // the largest window: the game's
        CGFloat most = 0;
        for (NSWindow *w in NSApp.windows)
            if (w.visible && w.frame.size.width * w.frame.size.height > most) most = w.frame.size.width * w.frame.size.height, in = w.contentView;
        if (!text || !in) {
            [label removeFromSuperview];
            label = nil;
            return;
        }
        if (!label) {
            label = [NSTextField labelWithString:@""];
            label.drawsBackground = YES;
            label.backgroundColor = [NSColor colorWithWhite:0 alpha:0.55];
            label.textColor = NSColor.whiteColor;
        }
        label.font = [NSFont monospacedDigitSystemFontOfSize:fmax(11, in.bounds.size.height / 72) weight:NSFontWeightMedium];
        label.stringValue = text;
        [label sizeToFit];
        const NSSize s = label.frame.size;
        const CGFloat top = in.window.styleMask == NSWindowStyleMaskBorderless ? in.window.screen.safeAreaInsets.top : 0;  // the notch
        label.frameOrigin = NSMakePoint(round((in.bounds.size.width - s.width) / 2), in.flipped ? top : in.bounds.size.height - s.height - top);
        if (label.superview != in || in.subviews.lastObject != label) [in addSubview:label positioned:NSWindowAbove relativeTo:nil];
    });
}

// Once for each frame of the game, one thread at a time. w, h: what the game draws, 0 when it does not upscale;
// generation: 0 off, 1 on, 2 on and there was a picture between
void w3win_hud(int on, double now, int w, int h, int generation) {
    static double start, last, longest;
    static long frames, pictures, between;
    static int shown;
    static dispatch_queue_t queue;  // the sensors are too slow for the game's thread
    if (!queue) queue = dispatch_queue_create("w3.hud", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    if (!on) {
        if (shown) dispatch_async(queue, ^{ show(nil); });
        shown = 0, start = 0;
        return;
    }
    const long p = w3win_pictures();
    if (!start) {
        start = last = now, longest = 0, frames = between = 0, pictures = p;
        return;
    }
    frames++;
    between += generation == 2;
    longest = fmax(longest, now - last);
    last = now;
    const double t = now - start;
    if (t < 0.5) return;
    const double fps = (p - pictures) / t, game = frames / t, added = between / t, each = t * 1000 / frames, most = longest * 1000;
    dispatch_async(queue, ^{
        static double heat;
        static unsigned turn;
        if (turn++ % 4 == 0) heat = hottest();
        NSMutableString *s = [NSMutableString stringWithFormat:@" FPS %.0f   game %.0f   %.1f ms   max %.1f", fps, game, each, most];
        if (w > 0 && h > 0) [s appendFormat:@"   %d×%d", w, h];
        [s appendString:!generation ? @"   generated: off" : added < 0.5 ? @"   generated: 0, too slow" : [NSString stringWithFormat:@"   generated: +%.0f", added]];
        [s appendFormat:@"   CPU %.0f%%", cpu_busy()];
        const long busy = gpu_busy();
        if (busy >= 0) [s appendFormat:@"   GPU %ld%%", busy];
        [s appendFormat:@"   RAM %.1f GB", memory()];
        static NSString *const judged[] = {@"normal", @"fair", @"hot", @"too hot"};
        if (heat > 0) [s appendFormat:@"   %.0f °C ", heat];
        else [s appendFormat:@"   heat: %@ ", judged[NSProcessInfo.processInfo.thermalState & 3]];
        show(s);
    });
    shown = 1, start = now, longest = 0, frames = between = 0, pictures = p;
}
