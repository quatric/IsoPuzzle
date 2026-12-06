/*
 * IsoPuzzle for the Mac. One source for both builds: the regular universal app (10.9 and later)
 * and the legacy one (Mac OS X 10.3 on PowerPC, 10.4 on Intel, up to 10.8). It is therefore
 * written for the oldest AppKit: manual retain/release, no blocks, no properties, no Auto Layout.
 * The recovery itself is app_core.c / rescue.c.
 */
#import <Cocoa/Cocoa.h>
#include "app_core.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

@interface FlipView : NSView
@end
@implementation FlipView
- (BOOL)isFlipped { return YES; }
@end

/* the sector map: green good, red unreadable, yellow partly read, grey not tried */
@interface MapView : FlipView {
@public
    rescue_t *r;
}
@end
@implementation MapView
- (void)drawRect:(NSRect)dirty {
    [[NSColor whiteColor] set]; NSRectFill([self bounds]);
    if (!r || !r->map || r->total <= 0) return;
    long total = r->total; unsigned char *m = r->map;
    int cell = 5, cols = (int)([self bounds].size.width / cell), n = cols * (int)([self bounds].size.height / cell);
    for (int c = 0; c < n; c++) {
        long a = (long)((double)c * total / n), b = (long)((double)(c + 1) * total / n), g = 0, bad = 0;
        if (b <= a) b = a + 1;
        if (b > total) b = total;
        if (a >= total) break;
        for (long i = a; i < b; i++) { g += m[i] == 1; bad += m[i] == 2; }
        if (bad) [[NSColor redColor] set];
        else if (g == b - a) [[NSColor colorWithCalibratedRed:0.1 green:0.7 blue:0.2 alpha:1] set];
        else if (g) [[NSColor yellowColor] set];
        else [[NSColor lightGrayColor] set];
        NSRectFill(NSMakeRect((c % cols) * cell, (c / cols) * cell, cell - 1, cell - 1));
    }
}
@end

@interface IsoApp : NSObject {
    app_t core;
    NSWindow *win;
    FlipView *root;
    NSComboBox *src;
    NSTextField *dirLabel, *logLbl, *giveLbl, *statLbl;
    NSTextView *logView;
    NSProgressIndicator *bar;
    MapView *grid;
    NSButton *startB, *pauseB, *finishB, *ejectC, *downC, *rawC;
    NSStepper *logStep, *giveStep;
    NSTimer *timer;
}
@end

static void on_log(void *ctx, const char *m) {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    [(id)ctx performSelectorOnMainThread:@selector(appendLog:) withObject:[NSString stringWithUTF8String:m] waitUntilDone:NO];
    [p release];
}
static void on_done(void *ctx) {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    [(id)ctx performSelectorOnMainThread:@selector(finished) withObject:nil waitUntilDone:NO];
    [p release];
}

@implementation IsoApp

- (NSTextField *)label:(NSString *)t x:(int)x y:(int)y w:(int)w {
    NSTextField *l = [[[NSTextField alloc] initWithFrame:NSMakeRect(x, y, w, 17)] autorelease];
    [l setStringValue:t]; [l setBezeled:NO]; [l setDrawsBackground:NO]; [l setEditable:NO]; [l setSelectable:NO];
    [root addSubview:l]; return l;
}
- (NSButton *)button:(NSString *)t x:(int)x y:(int)y w:(int)w action:(SEL)a {
    NSButton *b = [[[NSButton alloc] initWithFrame:NSMakeRect(x, y, w, 22)] autorelease];
    [[b cell] setControlSize:NSSmallControlSize]; [b setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];   /* regular size cuts the labels off on 10.9 and older */
    [b setTitle:t]; [b setBezelStyle:NSRoundedBezelStyle]; [b setTarget:self]; [b setAction:a];
    [root addSubview:b]; return b;
}
- (NSButton *)check:(NSString *)t x:(int)x y:(int)y {
    NSButton *b = [[[NSButton alloc] initWithFrame:NSMakeRect(x, y, 130, 18)] autorelease];
    [[b cell] setControlSize:NSSmallControlSize]; [b setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    [b setButtonType:NSSwitchButton]; [b setTitle:t]; [root addSubview:b]; return b;
}
- (void)box:(NSString *)t x:(int)x y:(int)y w:(int)w h:(int)h {
    NSBox *b = [[[NSBox alloc] initWithFrame:NSMakeRect(x, y, w, h)] autorelease];
    [b setTitle:t]; [b setContentViewMargins:NSMakeSize(0, 0)]; [root addSubview:b];
}
- (NSStepper *)stepper:(int)x y:(int)y max:(int)max {
    NSStepper *s = [[[NSStepper alloc] initWithFrame:NSMakeRect(x, y, 16, 22)] autorelease];
    [s setMinValue:0]; [s setMaxValue:max]; [s setValueWraps:NO]; [s setTarget:self]; [s setAction:@selector(steppers:)];
    [root addSubview:s]; return s;
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    app_init(&core, on_log, on_done, self);
    snprintf(core.outdir, sizeof core.outdir, "%s", [[NSHomeDirectory() stringByAppendingPathComponent:@"Desktop"] UTF8String]);

    win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 480, 400)
                                      styleMask:NSTitledWindowMask | NSClosableWindowMask | NSMiniaturizableWindowMask
                                        backing:NSBackingStoreBuffered defer:NO];
    [win setTitle:@"IsoPuzzle " @APP_VERSION];
    root = [[[FlipView alloc] initWithFrame:NSMakeRect(0, 0, 480, 400)] autorelease];
    [win setContentView:root];

    [self box:@"Source" x:10 y:6 w:290 h:96];
    [self box:@"" x:10 y:108 w:290 h:52];
    [self box:@"Progress" x:315 y:6 w:155 h:180];
    [self box:@"Log Window" x:315 y:192 w:155 h:58];
    [self box:@"Give Up On Failure" x:315 y:256 w:155 h:58];
    [self box:@"On Completion" x:315 y:320 w:155 h:70];

    src = [[[NSComboBox alloc] initWithFrame:NSMakeRect(22, 34, 266, 24)] autorelease];
    [root addSubview:src];
    [self button:@"Ld" x:22 y:68 w:40 action:@selector(load:)];
    [self button:@"Ej" x:66 y:68 w:40 action:@selector(eject:)];
    [self button:@"Import File" x:196 y:68 w:96 action:@selector(importFile:)];
    dirLabel = [self label:[NSString stringWithUTF8String:core.outdir] x:22 y:118 w:196];
    [[dirLabel cell] setLineBreakMode:NSLineBreakByTruncatingMiddle];
    [self button:@"Change" x:224 y:114 w:68 action:@selector(changeDir:)];
    rawC = [self check:@"Audio / VCD / SVCD (raw 2352)" x:22 y:138]; [rawC setFrame:NSMakeRect(22, 138, 270, 18)];
    startB = [self button:@"Start" x:22 y:172 w:56 action:@selector(start:)];
    pauseB = [self button:@"Pause" x:82 y:172 w:62 action:@selector(pause:)]; [pauseB setEnabled:NO];
    finishB = [self button:@"Finish Now" x:148 y:172 w:84 action:@selector(finishNow:)]; [finishB setEnabled:NO];
    [self button:@"Exit" x:236 y:172 w:64 action:@selector(exit:)];

    bar = [[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(10, 203, 290, 10)] autorelease];
    [bar setIndeterminate:NO]; [bar setMinValue:0]; [bar setMaxValue:100]; [root addSubview:bar];

    statLbl = [self label:@"" x:10 y:213 w:290]; [statLbl setFrame:NSMakeRect(10, 213, 290, 30)];   /* two lines: one line was wider than the box */
    [[statLbl cell] setControlSize:NSSmallControlSize]; [statLbl setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    NSScrollView *sv = [[[NSScrollView alloc] initWithFrame:NSMakeRect(10, 246, 290, 144)] autorelease];
    [sv setHasVerticalScroller:YES]; [sv setBorderType:NSBezelBorder];
    logView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 270, 162)] autorelease];
    [logView setEditable:NO]; [logView setVerticallyResizable:YES]; [logView setAutoresizingMask:NSViewWidthSizable];
    [logView setMaxSize:NSMakeSize(1e7, 1e7)]; [[logView textContainer] setWidthTracksTextView:YES];
    [logView setFont:[NSFont userFixedPitchFontOfSize:10]]; [logView setBackgroundColor:[NSColor whiteColor]];
    [sv setDocumentView:logView]; [root addSubview:sv];

    grid = [[[MapView alloc] initWithFrame:NSMakeRect(323, 26, 139, 154)] autorelease];
    grid->r = &core.r; [root addSubview:grid];

    logStep = [self stepper:325 y:214 max:1];
    logLbl = [self label:@"Normal" x:348 y:217 w:60];
    [self button:@"Clear" x:402 y:212 w:62 action:@selector(clearLog:)];
    giveStep = [self stepper:325 y:278 max:20];
    giveLbl = [self label:@"Never" x:348 y:281 w:112];
    ejectC = [self check:@"Eject" x:325 y:340];
    downC = [self check:@"Shutdown" x:325 y:362];

    NSMenu *mm = [[[NSMenu alloc] init] autorelease];
    NSMenuItem *it = [[[NSMenuItem alloc] init] autorelease];
    NSMenu *sub = [[[NSMenu alloc] initWithTitle:@"IsoPuzzle"] autorelease];
    [mm addItem:it];
    [sub addItemWithTitle:@"Quit IsoPuzzle" action:@selector(terminate:) keyEquivalent:@"q"];
    [it setSubmenu:sub]; [NSApp setMainMenu:mm];

    [win center]; [win makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
    [self refreshDrives];
    { char d[64]; app_disc_event(&core, d); }   /* learn which discs are in already */
    [NSTimer scheduledTimerWithTimeInterval:2.0 target:self selector:@selector(pollDisc) userInfo:nil repeats:YES];

    /* IsoPuzzle <source> [folder] starts reading at once */
    NSArray *args = [[NSProcessInfo processInfo] arguments];
    if ([args count] > 1 && ![[args objectAtIndex:1] hasPrefix:@"-"]) {
        [src setStringValue:[args objectAtIndex:1]];
        if ([args count] > 2) { snprintf(core.outdir, sizeof core.outdir, "%s", [[args objectAtIndex:2] UTF8String]); [dirLabel setStringValue:[args objectAtIndex:2]]; }
        [self start:nil];
    }
}

- (void)refreshDrives {
    char d[8][64]; int n = app_drives(d, 8);
    [src removeAllItems];
    for (int i = 0; i < n; i++) [src addItemWithObjectValue:[NSString stringWithUTF8String:d[i]]];
    if (n && ![[src stringValue] length]) [src selectItemAtIndex:0];
}
- (void)pollDisc {   /* a disc was put in or taken out */
    char d[64];
    if (core.busy) return;
    int e = app_disc_event(&core, d);
    if (e > 0) {
        [self refreshDrives]; [src setStringValue:[NSString stringWithUTF8String:d]];
        [self appendLog:[NSString stringWithFormat:@"Disc inserted: %s", d]];
    } else if (e < 0) { [self refreshDrives]; [self appendLog:@"Disc removed"]; }
}
- (void)load:(id)s { app_tray("", 0); [self refreshDrives]; }
- (void)eject:(id)s { app_tray("", 1); }

- (void)appendLog:(NSString *)s {
    NSDictionary *a = [NSDictionary dictionaryWithObjectsAndKeys:[NSFont userFixedPitchFontOfSize:10], NSFontAttributeName, [NSColor blackColor], NSForegroundColorAttributeName, nil];
    [[logView textStorage] appendAttributedString:[[[NSAttributedString alloc] initWithString:[s stringByAppendingString:@"\n"] attributes:a] autorelease]];
    if ([[logView textStorage] length] > 120000) [[logView textStorage] deleteCharactersInRange:NSMakeRange(0, 60000)];   /* verbose mode writes a line per sector */
    [logView scrollRangeToVisible:NSMakeRange([[logView string] length], 0)];
}
- (void)clearLog:(id)s { [logView setString:@""]; }
- (void)steppers:(id)s {
    [logLbl setStringValue:[logStep intValue] ? @"Verbose" : @"Normal"];
    [giveLbl setStringValue:[giveStep intValue] ? [NSString stringWithFormat:@"After %d passes", [giveStep intValue]] : @"Never"];
}

- (void)changeDir:(id)s {
    NSOpenPanel *p = [NSOpenPanel openPanel];
    [p setCanChooseDirectories:YES]; [p setCanChooseFiles:NO]; [p setCanCreateDirectories:YES];
#ifdef LEGACY_MAC
    if ([p runModalForDirectory:nil file:nil types:nil] != NSOKButton) return;
    NSString *path = [p filename];
#else
    if ([p runModal] != NSModalResponseOK) return;
    NSString *path = [[p URL] path];
#endif
    snprintf(core.outdir, sizeof core.outdir, "%s", [path UTF8String]);
    [dirLabel setStringValue:path];
}

- (void)take {   /* GUI settings into the core */
    snprintf(core.source, sizeof core.source, "%s", [[src stringValue] UTF8String]);
    core.give_up = [giveStep intValue]; core.verbose = [logStep intValue];
    core.eject = [ejectC state] == NSOnState; core.shutdown = [downC state] == NSOnState;
    core.raw = [rawC state] == NSOnState;
}
- (void)begin:(int)rc {
    if (rc) return;
    [startB setEnabled:NO]; [pauseB setEnabled:YES]; [finishB setEnabled:YES];
    if (!timer) timer = [[NSTimer scheduledTimerWithTimeInterval:0.25 target:self selector:@selector(refresh) userInfo:nil repeats:YES] retain];
}
- (void)start:(id)s { [self take]; [self begin:app_start(&core)]; }
- (void)importFile:(id)s {
    NSOpenPanel *p = [NSOpenPanel openPanel];
#ifdef LEGACY_MAC
    if ([p runModalForDirectory:nil file:nil types:nil] != NSOKButton) return;
    NSString *path = [p filename];
#else
    if ([p runModal] != NSModalResponseOK) return;
    NSString *path = [[p URL] path];
#endif
    [self take]; [self begin:app_import(&core, [path UTF8String])];
}
- (void)pause:(id)s { app_pause(&core); }
- (void)finishNow:(id)s { app_finish(&core); }
- (void)exit:(id)s { [NSApp terminate:nil]; }

- (void)refresh {
    double pct = core.r.total ? 100.0 * core.r.good / core.r.total : 0;
    [bar setDoubleValue:pct]; [grid setNeedsDisplay:YES];
    [statLbl setStringValue:core.r.total ? [NSString stringWithFormat:@"Remaining: %ld of %ld sectors\nUnreadable: %ld", core.r.total - core.r.good, core.r.total, core.r.bad] : @""];
    [win setTitle:[NSString stringWithFormat:@"IsoPuzzle - %.1f%% (%ld unreadable)", pct, core.r.bad]];
}
- (void)finished {
    [timer invalidate]; [timer release]; timer = nil;
    [self refresh]; [startB setEnabled:YES]; [pauseB setEnabled:NO]; [finishB setEnabled:NO];
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a { app_quit(&core); return NSTerminateNow; }
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }
- (void)idle { }
@end

int main(int argc, char **argv) {
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    [NSApplication sharedApplication];
    IsoApp *d = [[IsoApp alloc] init];
    /* Mac OS X 10.3 and 10.4 only allow other threads to call into Cocoa once one NSThread exists */
    [NSThread detachNewThreadSelector:@selector(idle) toTarget:d withObject:nil];
    [NSApp setDelegate:(id)d];
    [NSApp run];
    [pool release];
    (void)argc; (void)argv;
    return 0;
}
