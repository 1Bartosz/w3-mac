// The window of the installer: asks for the game's folder and shows how installer/install.py gets on.
//   installer --run <game> <application>   the same work without a window, for tests
#import <AppKit/AppKit.h>

static NSString *say(NSString *en, NSString *pl) { return [NSLocale.preferredLanguages.firstObject hasPrefix:@"pl"] ? pl : en; }

static NSTask *work(NSString *game, NSString *out) {
    NSString *r = NSBundle.mainBundle.resourcePath;
    NSDictionary *info = NSBundle.mainBundle.infoDictionary;
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:[r stringByAppendingPathComponent:@"python/bin/python3"]];
    // -I and -B: nothing of the user's own Python, and no files written into the application
    t.arguments = @[@"-I", @"-B", @"-u", [r stringByAppendingPathComponent:@"port/install.py"], @"--game", game, @"--out", out,
                    @"--exe", info[@"W3ExeSHA256"], @"--dll", info[@"W3DllSHA256"]];
    t.environment = @{@"HOME": NSHomeDirectory(), @"PATH": @"/usr/bin:/bin:/usr/sbin:/sbin", @"TMPDIR": NSTemporaryDirectory(),
                      @"LANG": @"en_US.UTF-8", @"W3_LANG": say(@"en", @"pl")};
    return t;
}

@interface Installer : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end

@implementation Installer {
    NSWindow *window;
    NSTextField *folder, *status;
    NSProgressIndicator *bar;
    NSButton *choose, *go;
    NSString *game, *out, *wrong;
    NSTask *task;
    NSMutableData *rest;
    NSFileHandle *log;
    id<NSObject> awake;
    BOOL done;
}

- (NSTextField *)text:(NSString *)s size:(CGFloat)size {
    NSTextField *t = [NSTextField wrappingLabelWithString:s];
    t.font = [NSFont systemFontOfSize:size];
    t.selectable = NO;
    [t.widthAnchor constraintEqualToConstant:480].active = YES;
    return t;
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    NSMenu *bars = [NSMenu new], *own = [NSMenu new];
    [bars addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = own;
    [own addItemWithTitle:say(@"Quit", @"Zakończ") action:@selector(terminate:) keyEquivalent:@"q"];
    NSApp.mainMenu = bars;

    BOOL all = access("/Applications", W_OK) == 0;
    out = [all ? @"/Applications" : [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"] stringByAppendingPathComponent:@"Witcher 3.app"];
    NSTextField *title = [self text:say(@"Mac port of The Witcher 3", @"Port Wiedźmina 3 na Maca") size:22];
    title.font = [NSFont boldSystemFontOfSize:22];
    NSTextField *about = [self text:[NSString stringWithFormat:say(
        @"An unofficial project, not connected with CD PROJEKT RED.\n\nThe installer makes the game's application from your own copy of version 5.02 from GOG. It takes a few minutes and up to 4 GB of space, most "
        "of which is free again at the end. The game's files stay where they are and are not changed.\n\nThe application goes to %@.",
        @"Projekt nieoficjalny, niezwiązany z CD PROJEKT RED.\n\nInstalator zbuduje aplikację z Twojej kopii gry w wersji 5.02 z GOG. Zajmie to kilka minut i do 4 GB miejsca, które potem w większości się "
        "zwolni. Pliki gry zostają tam, gdzie są, i nie są zmieniane.\n\nAplikacja trafi do %@."), out.stringByDeletingLastPathComponent] size:13];
    folder = [self text:say(@"Choose the folder of the game: the one with \"bin\" and \"content\".", @"Wskaż folder gry: ten, w którym są „bin” i „content”.") size:13];
    status = [self text:@"" size:12];
    status.textColor = NSColor.secondaryLabelColor;
    bar = [NSProgressIndicator new];
    bar.indeterminate = NO;
    bar.maxValue = 1;
    bar.hidden = YES;
    [bar.widthAnchor constraintEqualToConstant:480].active = YES;
    choose = [NSButton buttonWithTitle:say(@"Choose…", @"Wybierz…") target:self action:@selector(choose:)];
    go = [NSButton buttonWithTitle:say(@"Install", @"Zainstaluj") target:self action:@selector(go:)];
    go.keyEquivalent = @"\r";
    go.enabled = NO;
    NSStackView *buttons = [NSStackView stackViewWithViews:@[choose, go]];
    NSStackView *v = [NSStackView stackViewWithViews:@[title, about, folder, bar, status, buttons]];
    v.orientation = NSUserInterfaceLayoutOrientationVertical;
    v.alignment = NSLayoutAttributeLeading;
    v.spacing = 14;
    v.edgeInsets = NSEdgeInsetsMake(24, 24, 24, 24);
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 528, 360) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                           backing:NSBackingStoreBuffered defer:NO];
    window.title = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"];
    window.contentView = v;
    window.delegate = self;
    window.releasedWhenClosed = NO;
    [window center];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    if (!task) return NSTerminateNow;
    NSAlert *q = [NSAlert new];
    q.messageText = say(@"Stop the installation?", @"Przerwać instalację?");
    q.informativeText = say(@"The next one goes on from the same place.", @"Następna ruszy od tego samego miejsca.");
    [q addButtonWithTitle:say(@"Go on", @"Kontynuuj")];
    [q addButtonWithTitle:say(@"Stop", @"Przerwij")];
    if ([q runModal] == NSAlertFirstButtonReturn) return NSTerminateCancel;
    if (task) kill(-task.processIdentifier, SIGTERM), [task terminate];
    return NSTerminateNow;
}

- (BOOL)windowShouldClose:(NSWindow *)w { if (task) { [NSApp terminate:nil]; return NO; } return YES; }

- (void)choose:(id)sender {
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseDirectories = YES;
    p.canChooseFiles = NO;
    if ([p runModal] != NSModalResponseOK) return;
    game = p.URL.path;
    BOOL ok = [NSFileManager.defaultManager fileExistsAtPath:[game stringByAppendingPathComponent:@"bin/x64_dx12/witcher3.exe"]];
    folder.stringValue = game;
    status.stringValue = ok ? @"" : say(@"There is no bin/x64_dx12/witcher3.exe in this folder.", @"W tym folderze nie ma pliku bin/x64_dx12/witcher3.exe.");
    go.enabled = ok;
}

- (void)line:(NSString *)s {
    if ([s hasPrefix:@"@"]) {
        NSRange gap = [s rangeOfString:@" "];
        if (gap.location == NSNotFound) return;
        bar.doubleValue = [s substringWithRange:NSMakeRange(1, gap.location - 1)].doubleValue;
        status.stringValue = [s substringFromIndex:gap.location + 1];
    } else if ([s hasPrefix:@"!"]) wrong = [s substringFromIndex:1];
}

- (void)go:(id)sender {
    if (done) {
        [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:out]];
        [NSApp terminate:nil];
        return;
    }
    NSString *path = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/Witcher 3 Installer.log"];
    [NSFileManager.defaultManager createFileAtPath:path contents:nil attributes:nil];
    log = [NSFileHandle fileHandleForWritingAtPath:path];
    wrong = nil;
    rest = [NSMutableData new];
    choose.enabled = go.enabled = NO;
    bar.hidden = NO;
    awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated reason:@"building"];
    task = work(game, out);
    NSPipe *pipe = [NSPipe pipe];
    task.standardOutput = task.standardError = pipe;
    dispatch_queue_t main = dispatch_get_main_queue();
    pipe.fileHandleForReading.readabilityHandler = ^(NSFileHandle *h) {
        NSData *d = h.availableData;
        if (!d.length) {  // the end: every line was seen
            h.readabilityHandler = nil;
            dispatch_async(main, ^{ [self ended:path]; });
            return;
        }
        dispatch_async(main, ^{
            [self->log writeData:d];
            [self->rest appendData:d];
            for (NSRange r; (r = [self->rest rangeOfData:[NSData dataWithBytes:"\n" length:1] options:0 range:NSMakeRange(0, self->rest.length)]).location != NSNotFound;) {
                NSString *s = [[NSString alloc] initWithData:[self->rest subdataWithRange:NSMakeRange(0, r.location)] encoding:NSUTF8StringEncoding];
                [self->rest replaceBytesInRange:NSMakeRange(0, r.location + 1) withBytes:NULL length:0];
                if (s) [self line:s];
            }
        });
    };
    NSError *e = nil;
    if (![task launchAndReturnError:&e]) { wrong = e.localizedDescription; pipe.fileHandleForReading.readabilityHandler = nil; [self ended:path]; }
}

- (void)ended:(NSString *)path {
    if (task.processIdentifier) [task waitUntilExit];
    done = !wrong && task.processIdentifier && task.terminationStatus == 0;
    task = nil;
    [NSProcessInfo.processInfo endActivity:awake];
    go.enabled = YES;
    if (done) {
        status.stringValue = say(@"Done. You can delete the installer.", @"Gotowe. Instalator możesz usunąć.");
        go.title = say(@"Start the game", @"Uruchom grę");
        return;
    }
    choose.enabled = YES;
    go.title = say(@"Try again", @"Spróbuj ponownie");
    status.stringValue = [NSString stringWithFormat:@"%@\n%@ %@", wrong ?: say(@"The installation stopped.", @"Instalacja się przerwała."), say(@"Log:", @"Log:"), path];
}
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 4 && !strcmp(argv[1], "--run")) {
            NSString *game = [NSURL fileURLWithPath:@(argv[2])].path, *out = [NSURL fileURLWithPath:@(argv[3])].path;
            chdir("/");
            NSTask *t = work(game, out);
            NSError *e = nil;
            if (![t launchAndReturnError:&e]) { fprintf(stderr, "!%s\n", e.localizedDescription.UTF8String); return 1; }
            [t waitUntilExit];
            return t.terminationStatus;
        }
        chdir("/");  // in a folder that this process may not read, NSTask loses the output of what it starts
        Installer *i = [Installer new];
        [NSApplication sharedApplication].delegate = i;
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp run];
    }
    return 0;
}
