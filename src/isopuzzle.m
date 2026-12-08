/*
 * IsoPuzzle for the Mac. One source for both builds: the regular universal app (10.9 and later)
 * and the legacy one (Mac OS X 10.3 on PowerPC, 10.4 on Intel, up to 10.8). It is therefore
 * written for the oldest AppKit: manual retain/release, no blocks, no properties, no Auto Layout.
 * The recovery itself is app_core.c / rescue.c.
 */
#import <Cocoa/Cocoa.h>
#include "app_core.h"
#include "dd.h"
#include "dvdtools.h"
#include "updater.h"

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

/* a row of the disc browser: one node of the dd_* tree, its children wrapped on first use */
@interface DDItem : NSObject {
@public
    dd_node *n;
    NSMutableArray *kids;
}
@end
@implementation DDItem
- (void)dealloc { [kids release]; [super dealloc]; }
@end
static struct { volatile u64 done, total; char what[200]; volatile int cancel; } prog;
static int progress_cb(void *ud, u64 done, u64 total, const char *what) {
    (void)ud;
    prog.done = done; prog.total = total;
    snprintf(prog.what, sizeof prog.what, "%s", what ? what : "");
    return prog.cancel;
}
static dt_job tjob;
static void tools_log(void *ctx, const char *line) {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    [(id)ctx performSelectorOnMainThread:@selector(toolsLine:) withObject:[NSString stringWithUTF8String:line] waitUntilDone:NO];
    [p release];
}
static void on_update(void *ctx) {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    [(id)ctx performSelectorOnMainThread:@selector(updateEvent) withObject:nil waitUntilDone:NO];
    [p release];
}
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
    NSTabView *tabs;
    /* browse tab */
    NSComboBox *bsrc;
    NSOutlineView *ov;
    NSTextField *bstat;
    NSProgressIndicator *bbar;
    NSButton *bExtract, *bImage, *bCarve, *bCancel;
    dd_ctx *ddctx;
    NSMutableArray *topItems;
    volatile int bbusy;
    int jobOp, jobResult;
    dd_node *jobNode;
    NSString *jobDst;
    NSTimer *btimer;
    /* disc tools tab */
    NSComboBox *tSrc;
    NSTextField *tImage, *tOpts, *tDirL, *tTitle, *tDrive, *tStat;
    NSButton *tSplit, *tCss, *tSkip, *tBtn[7], *tCancel;
    NSProgressIndicator *tBar;
    NSTextView *tOut;
    NSString *tDir;
    NSTimer *ttimer;
    volatile int tbusy;
    /* updates */
    upd_t upd;
    int updManual, updAsked;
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

    win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 510, 456)
                                      styleMask:NSTitledWindowMask | NSClosableWindowMask | NSMiniaturizableWindowMask
                                        backing:NSBackingStoreBuffered defer:NO];
    [win setTitle:@"IsoPuzzle " @APP_VERSION];
    root = [[[FlipView alloc] initWithFrame:NSMakeRect(0, 0, 480, 400)] autorelease];
    tabs = [[[NSTabView alloc] initWithFrame:NSMakeRect(0, 0, 510, 456)] autorelease];
    { NSTabViewItem *ti = [[[NSTabViewItem alloc] initWithIdentifier:@"rescue"] autorelease];
      [ti setLabel:@"Rescue"]; [ti setView:root]; [tabs addTabViewItem:ti]; }
    [win setContentView:tabs];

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

    [self buildBrowseTab];
    [self buildToolsTab];
    NSMenu *mm = [[[NSMenu alloc] init] autorelease];
    NSMenuItem *it = [[[NSMenuItem alloc] init] autorelease];
    NSMenu *sub = [[[NSMenu alloc] initWithTitle:@"IsoPuzzle"] autorelease];
    [mm addItem:it];
    { NSMenuItem *ui = [sub addItemWithTitle:@"Check for Updates..." action:@selector(checkUpdates:) keyEquivalent:@""]; [ui setTarget:self]; }
    [sub addItemWithTitle:@"Quit IsoPuzzle" action:@selector(terminate:) keyEquivalent:@"q"];
    [it setSubmenu:sub]; [NSApp setMainMenu:mm];

    [win center]; [win makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
    [self refreshDrives];
    [self startUpdateCheck:NO];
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

/* ---- the Browse tab: look inside a disc, image or device, pull files out, image it, scan for lost files ---- */
- (void)buildBrowseTab {
    FlipView *saved = root;
    FlipView *br = [[[FlipView alloc] initWithFrame:NSMakeRect(0, 0, 480, 400)] autorelease];
    NSTabViewItem *ti = [[[NSTabViewItem alloc] initWithIdentifier:@"browse"] autorelease];
    root = br;
    [ti setLabel:@"Browse"]; [ti setView:br]; [tabs addTabViewItem:ti];
    bsrc = [[[NSComboBox alloc] initWithFrame:NSMakeRect(10, 8, 290, 24)] autorelease]; [br addSubview:bsrc];
    [self button:@"Open" x:306 y:9 w:52 action:@selector(browseOpen:)];
    [self button:@"File..." x:362 y:9 w:60 action:@selector(browseFile:)];
    NSScrollView *sc = [[[NSScrollView alloc] initWithFrame:NSMakeRect(10, 40, 460, 290)] autorelease];
    [sc setHasVerticalScroller:YES]; [sc setBorderType:NSBezelBorder];
    ov = [[[NSOutlineView alloc] initWithFrame:NSMakeRect(0, 0, 440, 290)] autorelease];
    NSString *ids[3] = { @"name", @"size", @"kind" }, *titles[3] = { @"Name", @"Size", @"Kind" };
    int widths[3] = { 270, 80, 70 };
    for (int i = 0; i < 3; i++) {
        NSTableColumn *tc = [[[NSTableColumn alloc] initWithIdentifier:ids[i]] autorelease];
        [[tc headerCell] setStringValue:titles[i]]; [tc setWidth:widths[i]]; [tc setEditable:NO];
        [ov addTableColumn:tc];
        if (i == 0) [ov setOutlineTableColumn:tc];
    }
    [ov setDataSource:(id)self]; [ov setAllowsMultipleSelection:NO];
    [sc setDocumentView:ov]; [br addSubview:sc];
    bExtract = [self button:@"Extract..." x:10 y:338 w:78 action:@selector(browseExtract:)];
    bImage = [self button:@"Save Image..." x:92 y:338 w:96 action:@selector(browseImage:)];
    bCarve = [self button:@"Scan Lost Files..." x:192 y:338 w:118 action:@selector(browseCarve:)];
    bCancel = [self button:@"Cancel" x:410 y:338 w:60 action:@selector(browseCancel:)];
    [bExtract setEnabled:NO]; [bImage setEnabled:NO]; [bCarve setEnabled:NO]; [bCancel setEnabled:NO];
    bbar = [[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(10, 368, 460, 10)] autorelease];
    [bbar setIndeterminate:NO]; [bbar setMinValue:0]; [bbar setMaxValue:100]; [br addSubview:bbar];
    bstat = [self label:@"Open a disc image, a drive or a device to look inside." x:10 y:380 w:460];
    [[bstat cell] setControlSize:NSSmallControlSize]; [bstat setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    root = saved;
}
- (NSArray *)kidsOf:(DDItem *)it {
    dd_node *p = it ? it->n : &ddctx->root;
    NSMutableArray **slot = it ? &it->kids : &topItems;
    if (!*slot) {
        if (it) dd_expand(p);
        *slot = [[NSMutableArray alloc] init];
        for (dd_node *k = p->child; k; k = k->next) {
            DDItem *i = [[[DDItem alloc] init] autorelease]; i->n = k; [*slot addObject:i];
        }
    }
    return *slot;
}
- (int)outlineView:(NSOutlineView *)v numberOfChildrenOfItem:(id)item { return ddctx ? (int)[[self kidsOf:item] count] : 0; }
- (id)outlineView:(NSOutlineView *)v child:(int)i ofItem:(id)item { return [[self kidsOf:item] objectAtIndex:i]; }
- (BOOL)outlineView:(NSOutlineView *)v isItemExpandable:(id)item { return ((DDItem *)item)->n->isdir != 0; }
- (BOOL)outlineView:(NSOutlineView *)v shouldExpandItem:(id)item { return !bbusy; }
- (id)outlineView:(NSOutlineView *)v objectValueForTableColumn:(NSTableColumn *)c byItem:(id)item {
    dd_node *n = ((DDItem *)item)->n; char h[32];
    if ([[c identifier] isEqual:@"name"]) return [NSString stringWithUTF8String:n->name];
    if ([[c identifier] isEqual:@"size"]) return n->isdir ? @"" : [NSString stringWithUTF8String:dd_human(n->size, h)];
    return n->isdir ? (n->parent && n->parent->parent ? @"Folder" : @"Volume") : @"File";
}
- (void)browseEnable {
    BOOL on = ddctx && !bbusy;
    [bExtract setEnabled:on]; [bImage setEnabled:on]; [bCarve setEnabled:on]; [bCancel setEnabled:bbusy != 0];
}
- (void)browsePath:(NSString *)path {
    char err[256];
    if (bbusy) return;
    dd_ctx *c = dd_open([path fileSystemRepresentation], err, sizeof err);
    if (!c) { NSRunAlertPanel(@"Cannot open", @"%@", @"OK", nil, nil, [NSString stringWithUTF8String:err]); return; }
    [ov reloadData];                         /* drop the old rows before their nodes go */
    [topItems release]; topItems = nil;
    dd_close(ddctx); ddctx = c;
    [bsrc setStringValue:path];
    [bstat setStringValue:[NSString stringWithUTF8String:c->info]];
    [ov reloadData];
    for (unsigned i = 0; i < [[self kidsOf:nil] count]; i++) [ov expandItem:[[self kidsOf:nil] objectAtIndex:i]];
    [self browseEnable];
}
- (void)browseOpen:(id)s { if ([[bsrc stringValue] length]) [self browsePath:[bsrc stringValue]]; }
- (NSString *)pickFile:(NSString *)suggest save:(BOOL)save dirs:(BOOL)dirs {
    if (save) {
        NSSavePanel *p = [NSSavePanel savePanel];
#ifdef LEGACY_MAC
        if ([p runModalForDirectory:nil file:suggest] != NSOKButton) return nil;
        return [p filename];
#else
        [p setNameFieldStringValue:suggest];
        if ([p runModal] != NSModalResponseOK) return nil;
        return [[p URL] path];
#endif
    }
    NSOpenPanel *p = [NSOpenPanel openPanel];
    [p setCanChooseDirectories:dirs]; [p setCanChooseFiles:!dirs]; [p setCanCreateDirectories:dirs];
#ifdef LEGACY_MAC
    if ([p runModalForDirectory:nil file:nil types:nil] != NSOKButton) return nil;
    return [p filename];
#else
    if ([p runModal] != NSModalResponseOK) return nil;
    return [[p URL] path];
#endif
}
- (void)browseFile:(id)s { NSString *f = [self pickFile:nil save:NO dirs:NO]; if (f) [self browsePath:f]; }
- (void)runJob:(int)op node:(dd_node *)n dst:(NSString *)dst {
    [jobDst release]; jobDst = [dst copy];
    jobOp = op; jobNode = n; jobResult = -1;
    memset((void *)&prog, 0, sizeof prog);
    bbusy = 1; [self browseEnable];
    [bbar setIndeterminate:YES]; [bbar startAnimation:nil];
    btimer = [[NSTimer scheduledTimerWithTimeInterval:0.2 target:self selector:@selector(browseTick) userInfo:nil repeats:YES] retain];
    [NSThread detachNewThreadSelector:@selector(jobMain:) toTarget:self withObject:nil];
}
- (void)jobMain:(id)o {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    const char *d = [jobDst fileSystemRepresentation]; int r = -1;
    if (jobOp == 0) r = dd_extract(jobNode, d, progress_cb, NULL);
    else if (jobOp == 1) r = dd_image(ddctx, d, progress_cb, NULL);
    else { r = dd_carve(ddctx, d, progress_cb, NULL); if (r >= 0) r = 0; }
    jobResult = r;
    [self performSelectorOnMainThread:@selector(jobDone) withObject:nil waitUntilDone:NO];
    [p release];
}
- (void)browseTick {
    if (prog.total) { [bbar setIndeterminate:NO]; [bbar setDoubleValue:(double)prog.done * 100.0 / (double)prog.total]; }
    if (prog.what[0]) [bstat setStringValue:[NSString stringWithUTF8String:prog.what]];
}
- (void)jobDone {
    [btimer invalidate]; [btimer release]; btimer = nil;
    bbusy = 0; prog.cancel = 0;
    [bbar stopAnimation:nil]; [bbar setIndeterminate:NO]; [bbar setDoubleValue:0];
    [bstat setStringValue:jobResult < 0 ? @"Cancelled or failed" : jobResult > 0 ? @"Finished (some sectors could not be read and were zero-filled)" : @"Finished"];
    [self browseEnable];
}
- (void)browseExtract:(id)s {
    int row = (int)[ov selectedRow];
    dd_node *n = row >= 0 ? ((DDItem *)[ov itemAtRow:row])->n : &ddctx->root;
    NSString *dst = [self pickFile:nil save:NO dirs:YES];
    if (dst) [self runJob:0 node:n dst:dst];
}
- (void)browseImage:(id)s { NSString *dst = [self pickFile:@"disc.iso" save:YES dirs:NO]; if (dst) [self runJob:1 node:NULL dst:dst]; }
- (void)browseCarve:(id)s { NSString *dst = [self pickFile:nil save:NO dirs:YES]; if (dst) [self runJob:2 node:NULL dst:dst]; }
- (void)browseCancel:(id)s { prog.cancel = 1; }

/* ---- the Disc Tools tab: disc info, verify, DVD-Video titles, title / file copy, burn an image ---- */
- (NSTextField *)field:(int)x y:(int)y w:(int)w {
    NSTextField *f = [[[NSTextField alloc] initWithFrame:NSMakeRect(x, y, w, 22)] autorelease];
    [[f cell] setControlSize:NSSmallControlSize]; [f setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    [root addSubview:f]; return f;
}
- (void)buildToolsTab {
    FlipView *saved = root;
    FlipView *tr = [[[FlipView alloc] initWithFrame:NSMakeRect(0, 0, 480, 400)] autorelease];
    NSTabViewItem *ti = [[[NSTabViewItem alloc] initWithIdentifier:@"tools"] autorelease];
    root = tr;
    [ti setLabel:@"Disc Tools"]; [ti setView:tr]; [tabs addTabViewItem:ti];
    [self label:@"Source" x:10 y:12 w:50];
    tSrc = [[[NSComboBox alloc] initWithFrame:NSMakeRect(64, 8, 296, 24)] autorelease]; [tr addSubview:tSrc];
    [self button:@"File..." x:366 y:9 w:60 action:@selector(toolsSrcFile:)];
    [self label:@"Image" x:10 y:40 w:50];
    tImage = [self field:64 y:37 w:296];
    [self button:@"File..." x:366 y:37 w:60 action:@selector(toolsImageFile:)];
    [self label:@"Folder" x:10 y:68 w:50];
    tDir = [[NSString stringWithUTF8String:core.outdir] retain];
    tDirL = [self label:tDir x:64 y:68 w:296]; [[tDirL cell] setLineBreakMode:NSLineBreakByTruncatingMiddle];
    [self button:@"Change..." x:366 y:65 w:72 action:@selector(toolsDir:)];
    [self label:@"Title" x:10 y:96 w:34];
    tTitle = [self field:44 y:93 w:36]; [tTitle setStringValue:@"1"];
    [self label:@"Burn drive" x:92 y:96 w:64];
    tDrive = [self field:158 y:93 w:90];
    tSplit = [self check:@"Split files over 4 GB" x:264 y:95]; [tSplit setFrame:NSMakeRect(264, 95, 200, 18)];
    NSString *names[6] = { @"Disc Info", @"Verify", @"List Titles", @"Rip Title", @"Copy Files", @"Burn Image" };
    int xs[6] = { 10, 92, 160, 248, 322, 10 }, ws[6] = { 78, 64, 84, 70, 80, 84 }, ys[6] = { 124, 124, 124, 124, 124, 152 };
    for (int i = 0; i < 6; i++) tBtn[i] = [self button:names[i] x:xs[i] y:ys[i] w:ws[i] action:@selector(toolsGo:)];
    for (int i = 0; i < 6; i++) [tBtn[i] setTag:i + 1];   /* DT_INFO.. in the same order */
    tCancel = [self button:@"Cancel" x:98 y:152 w:62 action:@selector(toolsCancel:)]; [tCancel setEnabled:NO];
    tCss = [self check:@"Decrypt (libdvdcss)" x:170 y:154]; [tCss setFrame:NSMakeRect(170, 154, 140, 18)]; [tCss setState:NSOnState];
    tSkip = [self check:@"Skip ARccOS sectors" x:312 y:154]; [tSkip setFrame:NSMakeRect(312, 154, 160, 18)]; [tSkip setState:NSOnState];
    [self label:@"Options" x:10 y:184 w:50];
    tOpts = [self field:64 y:181 w:296]; [tOpts setStringValue:@"mds retries=3 verify"];
    tBtn[6] = [self button:@"Read to ISO" x:366 y:181 w:100 action:@selector(toolsGo:)]; [tBtn[6] setTag:DT_READ];
    tBar = [[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(10, 212, 460, 10)] autorelease];
    [tBar setIndeterminate:NO]; [tBar setMinValue:0]; [tBar setMaxValue:100]; [tr addSubview:tBar];
    tStat = [self label:@"" x:10 y:224 w:460];
    [[tStat cell] setControlSize:NSSmallControlSize]; [tStat setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    NSScrollView *sv = [[[NSScrollView alloc] initWithFrame:NSMakeRect(10, 244, 460, 146)] autorelease];
    [sv setHasVerticalScroller:YES]; [sv setBorderType:NSBezelBorder];
    tOut = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 440, 146)] autorelease];
    [tOut setEditable:NO]; [tOut setVerticallyResizable:YES]; [tOut setAutoresizingMask:NSViewWidthSizable];
    [tOut setMaxSize:NSMakeSize(1e7, 1e7)]; [[tOut textContainer] setWidthTracksTextView:YES];
    [tOut setFont:[NSFont userFixedPitchFontOfSize:10]]; [tOut setBackgroundColor:[NSColor whiteColor]];
    [sv setDocumentView:tOut]; [tr addSubview:sv];
    root = saved;
}
- (void)toolsLine:(NSString *)s {
    NSDictionary *a = [NSDictionary dictionaryWithObjectsAndKeys:[NSFont userFixedPitchFontOfSize:10], NSFontAttributeName, nil];
    [[tOut textStorage] appendAttributedString:[[[NSAttributedString alloc] initWithString:[s stringByAppendingString:@"\n"] attributes:a] autorelease]];
    [tOut scrollRangeToVisible:NSMakeRange([[tOut string] length], 0)];
}
- (void)toolsSrcFile:(id)s { NSString *f = [self pickFile:nil save:NO dirs:NO]; if (f) [tSrc setStringValue:f]; }
- (void)toolsImageFile:(id)s { NSString *f = [self pickFile:nil save:NO dirs:NO]; if (f) [tImage setStringValue:f]; }
- (void)toolsDir:(id)s {
    NSString *f = [self pickFile:nil save:NO dirs:YES];
    if (f) { [tDir release]; tDir = [f retain]; [tDirL setStringValue:f]; }
}
- (void)toolsEnable {
    for (int i = 0; i < 7; i++) [tBtn[i] setEnabled:!tbusy];
    [tCancel setEnabled:tbusy != 0];
}
- (void)toolsGo:(id)sender {
    int op = (int)[sender tag];
    if (tbusy || bbusy || core.busy) { [self toolsLine:@"Another job is running: wait for it to finish."]; return; }
    memset(&tjob, 0, sizeof tjob);
    tjob.op = op; tjob.log = tools_log; tjob.ctx = self;
    snprintf(tjob.src, sizeof tjob.src, "%s", [[tSrc stringValue] UTF8String]);
    snprintf(tjob.image, sizeof tjob.image, "%s", [[tImage stringValue] UTF8String]);
    snprintf(tjob.dir, sizeof tjob.dir, "%s", [tDir UTF8String]);
    snprintf(tjob.drive, sizeof tjob.drive, "%s", [[tDrive stringValue] UTF8String]);
    snprintf(tjob.opts, sizeof tjob.opts, "%s", [[tOpts stringValue] UTF8String]);
    tjob.title = [tTitle intValue]; tjob.split = [tSplit state] == NSOnState; tjob.decrypt = [tCss state] == NSOnState; tjob.skipbad = [tSkip state] == NSOnState;
    if (op == DT_BURN) {
        if (NSRunAlertPanel(@"Burn image?", @"Write %@ to the disc in %@? A recordable disc cannot be erased afterwards.", @"Burn", @"Cancel", nil,
                            [[tImage stringValue] lastPathComponent], [[tDrive stringValue] length] ? [tDrive stringValue] : @"the drive you choose") != NSAlertDefaultReturn) return;
    }
    tbusy = 1; [self toolsEnable];
    [tBar setDoubleValue:0]; [tStat setStringValue:@""];
    ttimer = [[NSTimer scheduledTimerWithTimeInterval:0.2 target:self selector:@selector(toolsTick) userInfo:nil repeats:YES] retain];
    [NSThread detachNewThreadSelector:@selector(toolsMain:) toTarget:self withObject:nil];
}
- (void)toolsMain:(id)o {
    NSAutoreleasePool *p = [[NSAutoreleasePool alloc] init];
    dt_run(&tjob);
    [self performSelectorOnMainThread:@selector(toolsDone) withObject:nil waitUntilDone:NO];
    [p release];
}
- (void)toolsTick {
    if (tjob.total) [tBar setDoubleValue:(double)tjob.done * 100.0 / (double)tjob.total];
    if (tjob.what[0]) [tStat setStringValue:[NSString stringWithUTF8String:tjob.what]];
}
- (void)toolsDone {
    [ttimer invalidate]; [ttimer release]; ttimer = nil;
    tbusy = 0; [tBar setDoubleValue:0]; [tStat setStringValue:@""];
    [self toolsEnable];
    if (tjob.result >= 0 && tjob.beep) NSBeep();
    if (tjob.result >= 0 && tjob.eject && tjob.op != DT_INFO && tjob.op != DT_TITLES) app_tray(tjob.src, 1);
}
- (void)toolsCancel:(id)s { tjob.cancel = 1; }

/* ---- updates ---- */
- (void)startUpdateCheck:(BOOL)manual {
    if (upd.state == UPD_CHECKING || upd.state == UPD_INSTALLING) return;
    updManual = manual;
    upd_check_async(&upd, on_update, self);
    if (upd.state == UPD_NONE && manual) [self updateEvent];   /* a development build checks nothing */
}
- (void)checkUpdates:(id)s { updAsked = 0; [self startUpdateCheck:YES]; }
- (void)offerUpdate {
    if (updAsked) return;
    if (core.busy || bbusy || tbusy) { [self performSelector:@selector(offerUpdate) withObject:nil afterDelay:5.0]; return; }   /* never in the middle of a job */
    updAsked = 1;
    NSString *head = [NSString stringWithFormat:@"IsoPuzzle %s is out (you have v%s).", upd.tag, APP_VERSION];
    if (upd_can_install(&upd)) {
        if (NSRunAlertPanel(@"Update available", @"%@\n\nUpdate now? IsoPuzzle restarts when it is done.", @"Update", @"Later", nil, head) == NSAlertDefaultReturn) {
            [self appendLog:[NSString stringWithFormat:@"Downloading IsoPuzzle %s...", upd.tag]];
            upd_install_async(&upd, on_update, self);
        }
    } else if (NSRunAlertPanel(@"Update available", @"%@\n\nOpen the download page?", @"Open", @"Later", nil, head) == NSAlertDefaultReturn) {
        upd_open_page(upd.page);
    }
}
- (void)updateEvent {
    switch (upd.state) {
    case UPD_FOUND: [self offerUpdate]; break;
    case UPD_NONE:
        if (updManual) NSRunAlertPanel(@"IsoPuzzle", @"%@", @"OK", nil, nil, strstr(APP_VERSION, "dev") ? @"This is a development build; it does not check for updates." : @"You have the newest version.");
        break;
    case UPD_READY: [NSApp terminate:nil]; break;   /* the helper swaps the app in once we are gone, then starts it */
    case UPD_FAILED:
        if (NSRunAlertPanel(@"Update failed", @"Could not update IsoPuzzle: %@\n\nOpen the download page instead?", @"Open", @"Cancel", nil, [NSString stringWithUTF8String:upd.err]) == NSAlertDefaultReturn)
            upd_open_page(upd.page);
        break;
    }
}
- (void)refreshDrives {
    char d[8][64]; int n = app_drives(d, 8);
    [src removeAllItems];
    for (int i = 0; i < n; i++) [src addItemWithObjectValue:[NSString stringWithUTF8String:d[i]]];
    if (n && ![[src stringValue] length]) [src selectItemAtIndex:0];
    [tSrc removeAllItems];
    for (int i = 0; i < n; i++) [tSrc addItemWithObjectValue:[NSString stringWithUTF8String:d[i]]];
    if (n && ![[tSrc stringValue] length]) [tSrc selectItemAtIndex:0];
    [bsrc removeAllItems];
    for (int i = 0; i < n; i++) [bsrc addItemWithObjectValue:[NSString stringWithUTF8String:d[i]]];
    if (n && ![[bsrc stringValue] length]) [bsrc selectItemAtIndex:0];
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
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    prog.cancel = 1; tjob.cancel = 1; app_quit(&core);
    return NSTerminateNow;
}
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
