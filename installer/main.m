// The window of the installer: asks for the game's folder and shows how installer/install.py gets on.
//   installer --run <game> <application> [<folder to unpack to> <language>]   the same work without a window, for tests
// The game is its folder, or the offline installer from GOG (setup_….exe with its .bin files), which is unpacked first.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>

static NSString *say(NSString *en, NSString *pl) { return [NSLocale.preferredLanguages.firstObject hasPrefix:@"pl"] ? pl : en; }

// Why the game would not start on this Mac, or nil: Direct3D 12 as the game wants it needs Metal's placement sparse
// resources (NEEDS in recomp/build.py). Said here, before the long unpacking and building.
static NSString *unfit(void) {
    if (@available(macOS 26.4, *))
        return [MTLCreateSystemDefaultDevice() supportsPlacementSparse] ? nil :
            say(@"The game cannot run on this Mac: its GPU has no placement sparse resources, which Direct3D 12 needs.",
                @"Gra nie ruszy na tym Macu: jego układ graficzny nie ma funkcji Metala „placement sparse”, której wymaga Direct3D 12.");
    return say(@"The game needs macOS 26.4 or newer.", @"Gra wymaga macOS 26.4 lub nowszego.");
}

static NSTask *work(NSString *game, NSString *out, NSString *to, NSString *language) {
    NSString *r = NSBundle.mainBundle.resourcePath;
    NSDictionary *info = NSBundle.mainBundle.infoDictionary;
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:[r stringByAppendingPathComponent:@"python/bin/python3"]];
    // -I and -B: nothing of the user's own Python, and no files written into the application
    t.arguments = @[@"-I", @"-B", @"-u", [r stringByAppendingPathComponent:@"port/install.py"], @"--game", game, @"--out", out,
                    @"--exe", info[@"W3ExeSHA256"], @"--dll", info[@"W3DllSHA256"]];
    if (to) t.arguments = [t.arguments arrayByAddingObjectsFromArray:@[@"--to", to, @"--language", language]];
    t.environment = @{@"HOME": NSHomeDirectory(), @"PATH": @"/usr/bin:/bin:/usr/sbin:/sbin", @"TMPDIR": NSTemporaryDirectory(),
                      @"LANG": @"en_US.UTF-8", @"W3_LANG": say(@"en", @"pl")};
    return t;
}

// The folder of the game that <path> is, or nil.
static NSString *installed(NSString *path) {
    return [NSFileManager.defaultManager fileExistsAtPath:[path stringByAppendingPathComponent:@"bin/x64_dx12/witcher3.exe"]] ? path : nil;
}

// The offline installer from GOG that <path> is or has in it, or nil: an exe with its first .bin beside it.
static NSString *setup(NSString *path) {
    NSFileManager *m = NSFileManager.defaultManager;
    BOOL folder = NO;
    if (![m fileExistsAtPath:path isDirectory:&folder]) return nil;
    NSMutableArray *found = [NSMutableArray new];
    for (NSString *x in folder ? [m contentsOfDirectoryAtPath:path error:nil] : @[@""]) {
        NSString *exe = folder ? [path stringByAppendingPathComponent:x] : path;
        if ([exe.pathExtension.lowercaseString isEqual:@"exe"] && ![x hasPrefix:@"."] &&
            [m fileExistsAtPath:[exe.stringByDeletingPathExtension stringByAppendingString:@"-1.bin"]]) [found addObject:exe];
    }
    return found.count == 1 ? found[0] : nil;
}

@interface Installer : NSObject <NSApplicationDelegate, NSWindowDelegate, NSOpenSavePanelDelegate>
@end

@implementation Installer {
    NSWindow *window;
    NSTextField *folder, *status;
    NSProgressIndicator *bar;
    NSButton *choose, *go;
    NSString *game, *out, *to, *language, *wrong;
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
        "of which is free again at the end.\n\nThe files downloaded from GOG (setup_….exe and .bin) are unpacked first; that takes 65 to 100 GB more. Your files are not changed.\n\nThe application goes to %@.",
        @"Projekt nieoficjalny, niezwiązany z CD PROJEKT RED.\n\nInstalator zbuduje aplikację z Twojej kopii gry w wersji 5.02 z GOG. Zajmie to kilka minut i do 4 GB miejsca, które potem w większości się "
        "zwolni.\n\nPliki pobrane z GOG (setup_….exe i .bin) najpierw rozpakuje, na co potrzeba jeszcze od 65 do 100 GB. Twoje pliki nie są zmieniane.\n\nAplikacja trafi do %@."), out.stringByDeletingLastPathComponent] size:13];
    folder = [self text:say(@"Choose the folder with the files downloaded from GOG, or the folder of an installed game.", @"Wskaż folder z plikami pobranymi z GOG albo folder zainstalowanej gry.") size:13];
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
    NSString *no = unfit();
    if (no) {
        choose.enabled = NO;
        folder.stringValue = no;
    }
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
    p.canChooseFiles = YES;
    p.delegate = self;
    p.message = say(@"The folder with setup_….exe and the .bin files from GOG, or the folder of the game with \"bin\" and \"content\"",
                    @"Folder z plikami setup_….exe i .bin z GOG albo folder gry, w którym są „bin” i „content”");
    if ([p runModal] != NSModalResponseOK) return;
    NSString *path = p.URL.path, *exe = nil;
    game = installed(path);
    to = language = nil;
    if (!game && (exe = setup(path)) && [self place]) game = exe;
    folder.stringValue = !game ? path : to ? [NSString stringWithFormat:@"%@\n→ %@", game.lastPathComponent, to] : game;
    status.stringValue = game || exe ? @"" : say(@"There is neither the game (bin/x64_dx12/witcher3.exe) nor one setup_….exe with its .bin files here. All files from GOG have to be in one folder, with their names unchanged.",
                                                @"Nie ma tu ani gry (bin/x64_dx12/witcher3.exe), ani jednego setup_….exe z plikami .bin. Wszystkie pliki z GOG muszą być w jednym folderze i mieć niezmienione nazwy.");
    go.enabled = game != nil;
}

- (BOOL)panel:(id)p shouldEnableURL:(NSURL *)u { return u.hasDirectoryPath || [u.pathExtension.lowercaseString isEqual:@"exe"]; }

// Asks where to unpack the game and in which languages.
- (BOOL)place {
    NSArray *tags = @[@"en-US", @"de-DE", @"fr-FR", @"ja-JP", @"ko-KR", @"pl-PL", @"pt-BR", @"ru-RU", @"zh-Hans", @"all"];
    NSPopUpButton *list = [NSPopUpButton new];
    for (NSString *t in tags) {
        NSString *name = [NSLocale.currentLocale localizedStringForLocaleIdentifier:t];
        [list addItemWithTitle:[t isEqual:@"en-US"] ? say(@"English only (65 GB)", @"Tylko angielski (65 GB)") : [t isEqual:@"all"] ? say(@"All languages (100 GB)", @"Wszystkie języki (100 GB)")
                               : [NSString stringWithFormat:say(@"English and %@ (69 GB)", @"Angielski i %@ (69 GB)"), name]];
        if ([NSLocale.preferredLanguages.firstObject hasPrefix:[t componentsSeparatedByString:@"-"][0]]) [list selectItemAtIndex:list.numberOfItems - 1];
    }
    NSStackView *row = [NSStackView stackViewWithViews:@[[NSTextField labelWithString:say(@"Languages of the game:", @"Języki gry:")], list]];
    row.edgeInsets = NSEdgeInsetsMake(10, 20, 10, 20);
    row.frame = (NSRect){.size = row.fittingSize};
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseDirectories = p.canCreateDirectories = YES;
    p.canChooseFiles = NO;
    p.directoryURL = [NSURL fileURLWithPath:NSHomeDirectory()];
    p.message = say(@"Where to unpack the game? It gets a folder \"The Witcher 3\" there, which has to stay.", @"Gdzie rozpakować grę? Powstanie tam folder „The Witcher 3”, który musi zostać na miejscu.");
    p.prompt = say(@"Unpack here", @"Rozpakuj tutaj");
    p.accessoryView = row;
    p.accessoryViewDisclosed = YES;
    if ([p runModal] != NSModalResponseOK) return NO;
    to = [p.URL.path stringByAppendingPathComponent:@"The Witcher 3"];
    language = tags[list.indexOfSelectedItem];
    return YES;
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
    task = work(game, out, to, language);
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
        status.stringValue = to ? say(@"Done. You can delete the installer and the files downloaded from GOG.", @"Gotowe. Możesz usunąć instalator i pliki pobrane z GOG.")
                                : say(@"Done. You can delete the installer.", @"Gotowe. Instalator możesz usunąć.");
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
        if ((argc == 4 || argc == 6) && !strcmp(argv[1], "--run")) {
            NSString *game = [NSURL fileURLWithPath:@(argv[2])].path, *out = [NSURL fileURLWithPath:@(argv[3])].path;
            NSString *no = unfit();
            if (no) { fprintf(stderr, "!%s\n", no.UTF8String); return 1; }
            chdir("/");
            NSTask *t = work(game, out, argc == 6 ? [NSURL fileURLWithPath:@(argv[4])].path : nil, argc == 6 ? @(argv[5]) : nil);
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
