// The port as an application (tools/app.py): what a start from the Finder has no command line for.
//
// The user's own copy of the game stays where it is. The first start asks for its folder and remembers it (defaults
// key "game"); W3_GAME names another. The exe in it must be the one that the code was made from: its SHA-256 is in the
// Info.plist (W3ExeSHA256), and with another build nothing would fit. The log goes to ~/Library/Logs/<name>.log, the one
// before it to <name>.old.log, and Mullion's own files next to them. Outside of an application nothing here does
// anything.
#import <AppKit/AppKit.h>
#import <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <unistd.h>
// not w3win.h: its Windows types have the names of Objective-C ones
void w3win_red(const char *fmt, ...);
#define HPATH 4096

#define EXE @"bin/x64_dx12/witcher3.exe"

static NSString *say(NSString *en, NSString *pl) { return [NSLocale.preferredLanguages.firstObject hasPrefix:@"pl"] ? pl : en; }

static NSString *name(void) { return [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"] ?: @"w3"; }

static void front(void) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp activateIgnoringOtherApps:YES];
}

int w3win_app(void) { return [NSBundle.mainBundle objectForInfoDictionaryKey:@"W3ExeSHA256"] != nil; }

void w3win_app_failed(const char *what) {
    if (!w3win_app()) return;
    @autoreleasepool {
        front();
        NSAlert *a = [NSAlert new];
        a.messageText = say(@"The game did not start", @"Gra się nie uruchomiła");
        a.informativeText = @(what) ?: @"";
        [a runModal];
    }
}

static void log_to_file(void) {
    if (isatty(2)) return;  // started in a terminal: the text is for it
    NSString *logs = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs"];
    [NSFileManager.defaultManager createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
    NSString *log = [logs stringByAppendingPathComponent:[name() stringByAppendingString:@".log"]];
    rename(log.fileSystemRepresentation, [logs stringByAppendingPathComponent:[name() stringByAppendingString:@".old.log"]].fileSystemRepresentation);
    int f = open(log.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (f < 0) return;
    dup2(f, 1); dup2(f, 2); close(f);
    setenv("MULLION_LOG_PATH", logs.fileSystemRepresentation, 0);
}

// 0: the exe that the code was made from; else what is wrong with the folder
const char *w3win_app_check(const char *folder, const char *sha256) {
    @autoreleasepool {
        NSData *d = [NSData dataWithContentsOfFile:[@(folder) stringByAppendingPathComponent:EXE] options:NSDataReadingMappedIfSafe error:nil];
        if (!d) return say(@"There is no bin/x64_dx12/witcher3.exe in this folder.", @"W tym folderze nie ma pliku bin/x64_dx12/witcher3.exe.").UTF8String;
        unsigned char h[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256(d.bytes, (CC_LONG)d.length, h);
        char hex[2 * sizeof h + 1];
        for (size_t i = 0; i < sizeof h; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
        return strcasecmp(hex, sha256) ? say(@"This is another version of the game than the one this application was built from.",
                                             @"To inna wersja gry niż ta, z której zbudowano tę aplikację.").UTF8String : 0;
    }
}

// The exe to start, or 0: not an application, or the user gave no folder.
const char *w3win_app_exe(void) {
    if (!w3win_app()) return 0;
    static char exe[HPATH];
    @autoreleasepool {
        log_to_file();
        NSUserDefaults *d = NSUserDefaults.standardUserDefaults;
        const char *sha = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"W3ExeSHA256"] UTF8String];
        const char *given = getenv("W3_GAME");
        NSString *folder = given ? @(given) : [d stringForKey:@"game"];
        const char *wrong = folder ? w3win_app_check(folder.fileSystemRepresentation, sha) : 0;
        if (given && wrong) { w3win_red("W3_GAME: %s", wrong); return 0; }
        while (!folder || wrong) {
            front();
            NSOpenPanel *p = [NSOpenPanel openPanel];
            p.canChooseDirectories = YES;
            p.canChooseFiles = NO;
            p.prompt = say(@"Choose", @"Wybierz");
            NSString *ask = say(@"Choose the folder of The Witcher 3 (the one with \"bin\" and \"content\").",
                                @"Wskaż folder z grą Wiedźmin 3 (ten, w którym są „bin” i „content”).");
            p.message = wrong ? [NSString stringWithFormat:@"%@\n%@", @(wrong), ask] : ask;
            if (folder) p.directoryURL = [NSURL fileURLWithPath:folder];
            if ([p runModal] != NSModalResponseOK) return 0;
            folder = p.URL.path;
            wrong = w3win_app_check(folder.fileSystemRepresentation, sha);
            if (!wrong) [d setObject:folder forKey:@"game"];
        }
        fprintf(stderr, "%s %s, the game in %s\n", name().UTF8String,
                [[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"] UTF8String] ?: "", folder.fileSystemRepresentation);
        snprintf(exe, sizeof exe, "%s/" "bin/x64_dx12/witcher3.exe", folder.fileSystemRepresentation);
    }
    return exe;
}
