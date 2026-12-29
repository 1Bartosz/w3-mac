// Pads: XInput over GameController.framework, which knows the pads of Xbox, PlayStation and Nintendo and gives
// all of them the layout of an Xbox pad (by place, so a PlayStation cross is A). The game asks for all four places
// once a frame. The HID library of Sony in the exe finds no devices (absent.c), so there are never two ways to a pad.
#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>
#include <os/lock.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

typedef uint8_t u8;  // not w3win.h: its BOOL is not the one of Objective-C
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
int w3_appkit_active(void);
void w3win_red(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

enum { ERROR_SUCCESS = 0, ERROR_INVALID_PARAMETER = 87, ERROR_DEVICE_NOT_CONNECTED = 1167, PLACES = 4 };
typedef struct { u16 buttons; u8 lt, rt; s16 lx, ly, rx, ry; } Gamepad;        // XINPUT_GAMEPAD
typedef struct { u32 packet; Gamepad pad; } State;                             // XINPUT_STATE
typedef struct { u8 type, subtype; u16 flags; Gamepad pad; u16 low, high; } Capabilities;  // XINPUT_CAPABILITIES
_Static_assert(sizeof(State) == 16 && sizeof(Capabilities) == 20, "xinput.h");

static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;  // the four below
static GCController *places[PLACES];               // a pad keeps its place until it is gone
static State last[PLACES];
static u32 comings[PLACES];                        // pads this place has had: the same pad back again counts too
static int leaving[PLACES];                        // gone with something held: see w3_XInputGetState

// Main thread. A new pad takes the first free place, as on Windows
static void refresh(void) {
    NSArray<GCController *> *all = GCController.controllers;
    os_unfair_lock_lock(&lock);
    for (int i = 0; i < PLACES; i++) if (places[i] && ![all containsObject:places[i]]) { places[i] = nil; leaving[i] = 1; }
    for (GCController *c in all) {
        int at = -1, known = 0;
        for (int i = PLACES - 1; i >= 0; i--) { if (!places[i]) at = i; known |= places[i] == c; }
        if (known || at < 0 || !c.extendedGamepad) continue;
        places[at] = c;
        comings[at]++;
        last[at].packet++;  // the game skips a state whose number it has seen
        // macOS keeps these two for itself otherwise: a long press starts a recording of the screen
        c.extendedGamepad.buttonMenu.preferredSystemGestureState = GCSystemGestureStateDisabled;
        c.extendedGamepad.buttonOptions.preferredSystemGestureState = GCSystemGestureStateDisabled;
    }
    os_unfair_lock_unlock(&lock);
}

// From the start of the program, not from the first question: macOS names the pads some time after it is asked
static u64 began;
__attribute__((constructor)) static void look_for_pads(void) {
    began = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSNotificationName n in @[GCControllerDidConnectNotification, GCControllerDidDisconnectNotification])
            [NSNotificationCenter.defaultCenter addObserverForName:n object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *x) { (void)x; refresh(); }];
        refresh();
    });
}

static GCController *pad_at(u32 user) {
    os_unfair_lock_lock(&lock);
    GCController *c = places[user];
    os_unfair_lock_unlock(&lock);
    return c;
}

static s16 axis(float v) { return (s16)lroundf(fmaxf(-1, fminf(1, v)) * 32767); }
static u8 trigger(float v) { return (u8)lroundf(fmaxf(0, fminf(1, v)) * 255); }

static Gamepad read_pad(GCExtendedGamepad *p) {
    GCControllerButtonInput *const by_bit[16] = {p.dpad.up, p.dpad.down, p.dpad.left, p.dpad.right, p.buttonMenu, p.buttonOptions,
        p.leftThumbstickButton, p.rightThumbstickButton, p.leftShoulder, p.rightShoulder, nil, nil, p.buttonA, p.buttonB, p.buttonX, p.buttonY};
    Gamepad g = {.lt = trigger(p.leftTrigger.value), .rt = trigger(p.rightTrigger.value),
                 .lx = axis(p.leftThumbstick.xAxis.value), .ly = axis(p.leftThumbstick.yAxis.value),
                 .rx = axis(p.rightThumbstick.xAxis.value), .ry = axis(p.rightThumbstick.yAxis.value)};
    for (int i = 0; i < 16; i++) if (by_bit[i].pressed) g.buttons |= (u16)(1 << i);
    return g;
}

u32 w3_XInputGetState(u32 user, void *state) {
    if (user >= PLACES || !state) return ERROR_INVALID_PARAMETER;
    @autoreleasepool {
        GCController *c = pad_at(user);
        if (!c) {
            // The game forgets to let go of the sticks of a pad that is gone (0x1e6bdb0 of 5.01 steps over them), and
            // Geralt walks on. So a pad with something held is first seen once more, at rest
            os_unfair_lock_lock(&lock);
            const Gamepad rest = {0};
            const int once_more = leaving[user] && memcmp(&rest, &last[user].pad, sizeof rest);
            leaving[user] = 0;
            if (once_more) { last[user].pad = rest; last[user].packet++; memcpy(state, &last[user], sizeof(State)); }
            os_unfair_lock_unlock(&lock);
            return once_more ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
        }
        // In the background macOS stops sending: what was held would stay held
        Gamepad g = w3_appkit_active() ? read_pad(c.extendedGamepad) : (Gamepad){0};
        os_unfair_lock_lock(&lock);
        if (memcmp(&g, &last[user].pad, sizeof g)) { last[user].pad = g; last[user].packet++; }
        memcpy(state, &last[user], sizeof(State));
        os_unfair_lock_unlock(&lock);
        return ERROR_SUCCESS;
    }
}

// Wwise asks here once, at the start of the game, and a pad it does not see then never shakes. So an early question
// waits until a pad is there or the program is two seconds old
static void wait_for_pads(void) {
    while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - began < 2000000000ull) {
        os_unfair_lock_lock(&lock);
        int any = 0;
        for (int i = 0; i < PLACES; i++) any |= places[i] != nil;
        os_unfair_lock_unlock(&lock);
        if (any) return;
        usleep(10000);
    }
}

u32 w3_XInputGetCapabilities(u32 user, u32 flags, void *caps) {
    if (user >= PLACES || flags > 1 || !caps) return ERROR_INVALID_PARAMETER;
    if (!NSThread.isMainThread) wait_for_pads();  // the main thread is the one that finds them
    @autoreleasepool {
        if (!pad_at(user)) return ERROR_DEVICE_NOT_CONNECTED;
        const Capabilities all = {.type = 1, .subtype = 1, .pad = {0xF3FF, 255, 255, -64, -64, -64, -64}, .low = 255, .high = 255};
        memcpy(caps, &all, sizeof all);
        return ERROR_SUCCESS;
    }
}

// ---- vibration. The motors of XInput: left, heavy and low; right, light and high. The game sets them from the
// thread of the sound (Wwise), which must not wait, so the work is done on a queue of its own.
@interface W3Motor : NSObject
@property CHHapticEngine *engine;
@property id<CHHapticAdvancedPatternPlayer> player;  // while it shakes
@end
@implementation W3Motor
@end

static _Atomic u64 sent[PLACES];  // the coming and the speeds its motors were given: the same again costs nothing

static W3Motor *motor_of(GCController *c, u32 user, int side) {
    GCDeviceHaptics *h = c.haptics;
    if (!h) return nil;
    GCHapticsLocality at = side ? GCHapticsLocalityRightHandle : GCHapticsLocalityLeftHandle;
    if (![h.supportedLocalities containsObject:at]) { if (side) return nil; at = GCHapticsLocalityDefault; }  // one motor
    W3Motor *m = [W3Motor new];
    m.engine = [h createEngineWithLocality:at];
    m.engine.playsHapticsOnly = YES;
    __weak W3Motor *weak = m;
    dispatch_block_t stopped = ^{ weak.player = nil; atomic_store(&sent[user], 0); };  // the next call starts it again
    m.engine.stoppedHandler = ^(CHHapticEngineStoppedReason why) { (void)why; stopped(); };
    m.engine.resetHandler = stopped;
    return m;
}

static void turn(W3Motor *m, float strength) {
    id<CHHapticAdvancedPatternPlayer> player = m.player;  // the system may take it away meanwhile
    if (!m || (!strength && !player)) return;
    NSError *e = nil;
    if (!strength) { [player stopAtTime:0 error:&e]; m.player = nil; return; }
    CHHapticDynamicParameter *now = [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:strength relativeTime:0];
    if (player) { [player sendParameters:@[now] atTime:0 error:&e]; return; }
    // The first strength goes in with the pattern: a player that does not play yet need not take parameters
    CHHapticEventParameter *full = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1];
    CHHapticEvent *hum = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:@[full] relativeTime:0 duration:GCHapticDurationInfinite];
    CHHapticPattern *p = [[CHHapticPattern alloc] initWithEvents:@[hum] parameters:@[now] error:&e];
    if (p && [m.engine startAndReturnError:&e] && (player = [m.engine createAdvancedPlayerWithPattern:p error:&e]) && [player startAtTime:0 error:&e]) m.player = player;
    else w3win_red("vibration: %s", e ? e.localizedDescription.UTF8String : "no engine for the motor");
}

u32 w3_XInputSetState(u32 user, void *vibration) {
    if (user >= PLACES || !vibration) return ERROR_INVALID_PARAMETER;
    @autoreleasepool {
        os_unfair_lock_lock(&lock);
        GCController *c = places[user];
        const u32 coming = comings[user];
        os_unfair_lock_unlock(&lock);
        if (!c) return ERROR_DEVICE_NOT_CONNECTED;
        static dispatch_queue_t queue;
        static dispatch_once_t once;
        dispatch_once(&once, ^{ queue = dispatch_queue_create("w3.vibration", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0)); });
        u16 speed[2];
        memcpy(speed, vibration, sizeof speed);
        const u32 want = speed[0] | (u32)speed[1] << 16;
        const u64 key = (u64)coming << 32 | want;
        if (atomic_exchange(&sent[user], key) == key) return ERROR_SUCCESS;
        dispatch_async(queue, ^{
            static u32 whose[PLACES];
            static W3Motor *motors[PLACES][2];
            if (whose[user] != coming) { whose[user] = coming; for (int i = 0; i < 2; i++) motors[user][i] = motor_of(c, user, i); }
            const float left = (want & 0xFFFF) / 65535.f, right = (want >> 16) / 65535.f;
            turn(motors[user][0], motors[user][1] ? left : fmaxf(left, right));
            turn(motors[user][1], right);
        });
        return ERROR_SUCCESS;
    }
}
