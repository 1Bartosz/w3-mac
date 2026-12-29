// The pads (host/w3win/pad.m) without a pad: controllers of the program's own stand in for real ones.
#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>
#import <objc/runtime.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;

u32 w3_XInputGetState(u32, void *);
u32 w3_XInputSetState(u32, void *);
u32 w3_XInputGetCapabilities(u32, u32, void *);
static int active = 1, failed, reds;
int w3_appkit_active(void) { return active; }
void w3win_red(const char *fmt, ...) { (void)fmt; reds++; }

typedef struct { u32 packet; u16 buttons; u8 lt, rt; s16 lx, ly, rx, ry; } State;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failed = 1; } } while (0)

static NSArray *plugged;
static NSArray *controllers(id self, SEL sel) { (void)self; (void)sel; return plugged; }
static void plug(NSArray *all, NSNotificationName n) {
    plugged = all;
    [NSNotificationCenter.defaultCenter postNotificationName:n object:nil];
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.02]];
}

// Motors that write down what they are told
static NSMutableString *told;
static NSSet *localities;
static CHHapticEngineStoppedHandler stopped;
@interface FakePlayer : NSObject
@property NSString *name;
@end
@implementation FakePlayer
- (BOOL)startAtTime:(NSTimeInterval)t error:(NSError **)e { (void)t; (void)e; [told appendFormat:@"%@+ ", self.name]; return YES; }
- (BOOL)stopAtTime:(NSTimeInterval)t error:(NSError **)e { (void)t; (void)e; [told appendFormat:@"%@- ", self.name]; return YES; }
- (BOOL)sendParameters:(NSArray<CHHapticDynamicParameter *> *)all atTime:(NSTimeInterval)t error:(NSError **)e {
    (void)t; (void)e; [told appendFormat:@"%@%.2f ", self.name, all[0].value]; return YES;
}
@end
@interface FakeEngine : FakePlayer
@property BOOL playsHapticsOnly;
@property (copy) CHHapticEngineStoppedHandler stoppedHandler;
@property (copy) dispatch_block_t resetHandler;
@end
@implementation FakeEngine
- (BOOL)startAndReturnError:(NSError **)e { (void)e; stopped = self.stoppedHandler; return YES; }
- (id)createAdvancedPlayerWithPattern:(CHHapticPattern *)p error:(NSError **)e {
    NSDictionary *d = [p exportDictionaryAndReturnError:e];
    for (NSDictionary *x in d[CHHapticPatternKeyPattern]) if (x[CHHapticPatternKeyParameter])
        [told appendFormat:@"%@=%.2f ", self.name, [x[CHHapticPatternKeyParameter][CHHapticPatternKeyParameterValue] floatValue]];
    FakePlayer *made = [FakePlayer new]; made.name = self.name; return made;
}
@end
@interface FakeHaptics : NSObject
@end
@implementation FakeHaptics
- (NSSet *)supportedLocalities { return localities; }
- (id)createEngineWithLocality:(NSString *)at {
    FakeEngine *e = [FakeEngine new];
    e.name = at == GCHapticsLocalityLeftHandle ? @"L" : at == GCHapticsLocalityRightHandle ? @"R" : @"D";
    [told appendFormat:@"new%@ ", e.name];
    return e;
}
@end
static id haptics(id self, SEL sel) { (void)self; (void)sel; return localities ? [FakeHaptics new] : nil; }
static int says(u32 user, u16 low, u16 high, NSString *expected) {
    [told setString:@""];
    u16 v[2] = {low, high};
    w3_XInputSetState(user, v);
    [NSThread sleepForTimeInterval:.03];
    if ([told isEqual:expected]) return 1;
    printf("told: %s, expected: %s\n", told.UTF8String, expected.UTF8String);
    return 0;
}

int main(void) {
    @autoreleasepool {
        plugged = @[];
        method_setImplementation(class_getClassMethod(GCController.class, @selector(controllers)), (IMP)controllers);
        State s, t;
        CHECK(w3_XInputGetState(4, &s) == 87);
        for (u32 i = 0; i < 4; i++) CHECK(w3_XInputGetState(i, &s) == 1167);
        [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.05]];

        GCController *a = GCController.controllerWithExtendedGamepad, *b = GCController.controllerWithExtendedGamepad;
        plug(@[a, b], GCControllerDidConnectNotification);
        CHECK(!w3_XInputGetState(0, &s) && !w3_XInputGetState(1, &t) && w3_XInputGetState(2, &t) == 1167);
        CHECK(s.packet && !s.buttons && !s.lt && !s.lx);
        CHECK(!w3_XInputGetState(0, &t) && t.packet == s.packet);         // nothing moved: the same number

        // each button has its own bit, and changes the number
        GCExtendedGamepad *p = a.extendedGamepad;
        struct { __unsafe_unretained GCControllerButtonInput *b; u16 bit; } map[] = {{p.buttonMenu, 0x10}, {p.buttonOptions, 0x20}, {p.leftThumbstickButton, 0x40},
            {p.rightThumbstickButton, 0x80}, {p.leftShoulder, 0x100}, {p.rightShoulder, 0x200}, {p.buttonA, 0x1000}, {p.buttonB, 0x2000}, {p.buttonX, 0x4000}, {p.buttonY, 0x8000}};
        for (size_t i = 0; i < sizeof map / sizeof *map; i++) {
            w3_XInputGetState(0, &s);
            [map[i].b setValue:1];
            CHECK(!w3_XInputGetState(0, &t) && t.buttons == map[i].bit && t.packet != s.packet);
            [map[i].b setValue:0];
        }
        struct { float x, y; u16 bits; } ways[] = {{0, 1, 1}, {0, -1, 2}, {-1, 0, 4}, {1, 0, 8}, {1, 1, 9}};
        for (int i = 0; i < 5; i++) { [p.dpad setValueForXAxis:ways[i].x yAxis:ways[i].y]; w3_XInputGetState(0, &t); CHECK(t.buttons == ways[i].bits); }
        [p.dpad setValueForXAxis:0 yAxis:0];

        [p.leftThumbstick setValueForXAxis:-1 yAxis:1];
        [p.rightThumbstick setValueForXAxis:.5f yAxis:-.25f];
        [p.leftTrigger setValue:1];
        [p.rightTrigger setValue:.5f];
        w3_XInputGetState(0, &t);
        CHECK(t.lx == -32767 && t.ly == 32767 && abs(t.rx - 16384) < 2 && abs(t.ry + 8192) < 2 && t.lt == 255 && abs(t.rt - 128) < 2);
        CHECK(!w3_XInputGetState(1, &s) && !s.lx && !s.lt);               // the other pad is still

        // in the background nothing is held; back in front it is again
        active = 0; w3_XInputGetState(0, &s); CHECK(!s.lx && !s.lt && s.packet != t.packet);
        active = 1; w3_XInputGetState(0, &s); CHECK(s.lx == -32767);

        // the first one goes: the second keeps its place, and a new one takes the free place
        plug(@[b], GCControllerDidDisconnectNotification);
        CHECK(!w3_XInputGetState(0, &t) && !t.lx && !t.lt && t.packet != s.packet);  // it had the stick held: once more, at rest
        CHECK(w3_XInputGetState(0, &t) == 1167 && w3_XInputGetState(0, &t) == 1167 && !w3_XInputGetState(1, &t));
        GCController *c = GCController.controllerWithExtendedGamepad;
        plug(@[b, c], GCControllerDidConnectNotification);
        CHECK(!w3_XInputGetState(0, &t) && t.packet != s.packet && !t.lx);

        u8 caps[20];
        CHECK(!w3_XInputGetCapabilities(0, 1, caps) && caps[0] == 1 && caps[1] == 1 && w3_XInputGetCapabilities(3, 0, caps) == 1167);
        u16 still[2] = {0}, strong[2] = {65535, 0};
        CHECK(!w3_XInputSetState(0, still) && !reds && w3_XInputSetState(3, still) == 1167);
        for (int i = 0; i < 3; i++) CHECK(!w3_XInputSetState(0, strong));         // no motors here: nothing to turn, nothing to say
        [NSThread sleepForTimeInterval:.05];
        CHECK(!reds);

        // two motors: each its own strength, in the pattern at the start and as a parameter later
        told = [NSMutableString new];
        method_setImplementation(class_getInstanceMethod(GCController.class, @selector(haptics)), (IMP)haptics);
        localities = [NSSet setWithObjects:GCHapticsLocalityLeftHandle, GCHapticsLocalityRightHandle, nil];
        GCController *d = GCController.controllerWithExtendedGamepad;
        plug(@[d], GCControllerDidConnectNotification);
        CHECK(says(0, 65535, 0, @"newL newR L=1.00 L+ "));
        CHECK(says(0, 65535, 0, @""));
        CHECK(says(0, 32768, 65535, @"L0.50 R=1.00 R+ "));
        CHECK(says(0, 0, 65535, @"L- R1.00 "));
        CHECK(says(0, 0, 0, @"R- "));
        CHECK(says(0, 16384, 0, @"L=0.25 L+ "));
        // the system stops the motor: the same strength starts it again
        stopped(CHHapticEngineStoppedReasonSystemError);
        CHECK(says(0, 16384, 0, @"L=0.25 L+ "));
        // the same pad gone and back: new engines. One motor takes the stronger of the two
        plug(@[], GCControllerDidDisconnectNotification);
        CHECK(says(0, 16384, 0, @""));
        localities = [NSSet setWithObject:GCHapticsLocalityDefault];
        plug(@[d], GCControllerDidConnectNotification);
        CHECK(says(0, 16384, 49151, @"newD D=0.75 D+ "));
        CHECK(!reds);
    }
    if (!failed) puts("ok");
    return failed;
}
