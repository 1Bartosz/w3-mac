// Draws the installer's icon: a sword that points down into a tray, like the arrow of a download. Our own drawing, with
// nothing from the game. tools/installer.py runs it:   icon <folder.iconset>
#import <AppKit/AppKit.h>

static NSColor *grey(CGFloat w, CGFloat blue) { return [NSColor colorWithSRGBRed:w green:w * (1 + blue / 2) blue:w * (1 + blue) alpha:1]; }

static NSBezierPath *shape(const CGFloat (*p)[2], int n) {
    NSBezierPath *b = [NSBezierPath bezierPath];
    [b moveToPoint:NSMakePoint(p[0][0], p[0][1])];
    for (int i = 1; i < n; i++) [b lineToPoint:NSMakePoint(p[i][0], p[i][1])];
    [b closePath];
    return b;
}
#define SHAPE(...) ({ const CGFloat p[][2] = {__VA_ARGS__}; shape(p, sizeof p / sizeof *p); })

static void fill(NSBezierPath *b, NSColor *from, NSColor *to, CGFloat angle) {
    [[[NSGradient alloc] initWithStartingColor:from endingColor:to] drawInBezierPath:b angle:angle];
}

static void draw(void) {  // in 1024 x 1024, y up; Apple's grid leaves 100 around
    NSBezierPath *plate = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(100, 100, 824, 824) xRadius:186 yRadius:186];
    fill(plate, grey(0.07, 0.25), grey(0.24, 0.3), 90);
    [NSGraphicsContext saveGraphicsState];
    [plate addClip];
    [[[NSGradient alloc] initWithStartingColor:[NSColor colorWithSRGBRed:0.75 green:0.12 blue:0.1 alpha:0.55] endingColor:[NSColor colorWithSRGBRed:0.75 green:0.12 blue:0.1 alpha:0]]
        drawFromCenter:NSMakePoint(512, 300) radius:0 toCenter:NSMakePoint(512, 300) radius:430 options:0];
    [NSGraphicsContext restoreGraphicsState];

    NSBezierPath *tray = [NSBezierPath bezierPath];
    [tray moveToPoint:NSMakePoint(292, 400)];
    [tray lineToPoint:NSMakePoint(292, 262)];
    [tray appendBezierPathWithArcFromPoint:NSMakePoint(292, 222) toPoint:NSMakePoint(332, 222) radius:40];
    [tray lineToPoint:NSMakePoint(692, 222)];
    [tray appendBezierPathWithArcFromPoint:NSMakePoint(732, 222) toPoint:NSMakePoint(732, 262) radius:40];
    [tray lineToPoint:NSMakePoint(732, 400)];
    tray.lineWidth = 46;
    tray.lineCapStyle = NSLineCapStyleRound;
    [grey(0.86, 0.04) setStroke];
    [tray stroke];

    [NSGraphicsContext saveGraphicsState];
    NSShadow *s = [NSShadow new];
    s.shadowColor = [NSColor colorWithWhite:0 alpha:0.55];
    CGFloat k = CGContextGetCTM(NSGraphicsContext.currentContext.CGContext).a;  // a shadow is in pixels
    s.shadowBlurRadius = 30 * k;
    s.shadowOffset = NSMakeSize(0, -10 * k);
    [s set];
    [grey(0.6, 0.05) setFill];
    [SHAPE({466, 664}, {466, 372}, {512, 292}, {558, 372}, {558, 664}) fill];
    [NSGraphicsContext restoreGraphicsState];
    fill(SHAPE({466, 664}, {466, 372}, {512, 292}, {512, 664}), grey(0.97, 0.02), grey(0.82, 0.05), -90);  // the two sides of the blade
    fill(SHAPE({512, 664}, {512, 292}, {558, 372}, {558, 664}), grey(0.7, 0.07), grey(0.5, 0.1), -90);

    NSColor *light = [NSColor colorWithSRGBRed:0.93 green:0.76 blue:0.42 alpha:1], *dark = [NSColor colorWithSRGBRed:0.6 green:0.4 blue:0.15 alpha:1];
    fill([NSBezierPath bezierPathWithRoundedRect:NSMakeRect(484, 700, 56, 112) xRadius:10 yRadius:10], grey(0.32, 0.1), grey(0.16, 0.1), 0);  // the grip
    fill(SHAPE({356, 706}, {372, 646}, {470, 660}, {554, 660}, {652, 646}, {668, 706}, {554, 714}, {470, 714}), light, dark, -90);
    fill([NSBezierPath bezierPathWithOvalInRect:NSMakeRect(470, 792, 84, 84)], light, dark, -90);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 2) return 2;
        for (int size = 16; size <= 512; size *= 2) for (int scale = 1; scale <= 2; scale++) {
            if (size == 64) continue;  // no such one in an iconset
            int px = size * scale;
            NSBitmapImageRep *r = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:px pixelsHigh:px bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                                     colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            r = [r bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace];
            NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:r];
            CGContextScaleCTM(NSGraphicsContext.currentContext.CGContext, px / 1024.0, px / 1024.0);
            draw();
            [NSGraphicsContext.currentContext flushGraphics];
            NSString *f = [NSString stringWithFormat:@"%s/icon_%dx%d%s.png", argv[1], size, size, scale == 2 ? "@2x" : ""];
            if (![[r representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:f atomically:YES]) return 1;
        }
    }
    return 0;
}
