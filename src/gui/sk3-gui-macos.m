#import <Cocoa/Cocoa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "skred.h"
#include "sk3_gui_common.h"

#define DEFAULT_WIDTH  640
#define DEFAULT_HEIGHT 520
#define COLLAPSED_HEIGHT 84

@interface Sk3FlippedView : NSView
@end

@implementation Sk3FlippedView
- (BOOL)isFlipped {
    return YES;
}
@end

@interface Sk3AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTextFieldDelegate, NSDraggingDestination>
@property (strong, nonatomic) NSWindow *window;
@property (strong, nonatomic) NSTextField *statusLabel;
@property (strong, nonatomic) NSTextField *udpLbl;
@property (strong, nonatomic) NSTextField *tcpLbl;
@property (strong, nonatomic) NSTextField *udpField;
@property (strong, nonatomic) NSTextField *tcpField;
@property (strong, nonatomic) NSButton *restartBtn;
@property (strong, nonatomic) NSButton *exitBtn;
@property (strong, nonatomic) NSButton *toggleBtn;
@property (strong, nonatomic) NSButton *themeBtn;
@property (strong, nonatomic) NSButton *fontBtn;

@property (strong, nonatomic) NSTextField *cmdInput;
@property (strong, nonatomic) NSButton *sendBtn;
@property (strong, nonatomic) NSMutableArray<NSButton *> *macroBtns;
@property (strong, nonatomic) NSButton *silenceBtn;
@property (strong, nonatomic) NSButton *btnCopyLog;
@property (strong, nonatomic) NSButton *clearBtn;
@property (strong, nonatomic) NSScrollView *logScroll;
@property (strong, nonatomic) NSTextView *logView;

@property (strong, nonatomic) NSMutableArray<NSString *> *history;
@property (assign, nonatomic) NSInteger historyIdx;
@property (copy, nonatomic) NSString *currentDraft;

@property (assign, nonatomic) sk3_font_size_t curFontSize;
@property (assign, nonatomic) sk3_theme_t curTheme;
@property (assign, nonatomic) BOOL isCollapsed;
@property (assign, nonatomic) CGFloat prevExpandedH;
@end

@implementation Sk3AppDelegate

- (NSFont *)currentMonoFont {
    CGFloat pt = (self.curFontSize == SK3_FONT_SIZE_SMALL) ? 11.0 :
                 (self.curFontSize == SK3_FONT_SIZE_LARGE) ? 18.0 : 13.5;
    NSFont *font = [NSFont fontWithName:@"Menlo" size:pt];
    if (!font) font = [NSFont userFixedPitchFontOfSize:pt];
    if (!font) font = [NSFont monospacedSystemFontOfSize:pt weight:NSFontWeightRegular];
    return font;
}

- (void)applyTheme {
    NSColor *bg, *panel, *text, *textDim, *statusOk;
    switch (self.curTheme) {
        case SK3_THEME_AMBER:
            bg = [NSColor colorWithCalibratedRed:0.07 green:0.05 blue:0.02 alpha:1.0];
            panel = [NSColor colorWithCalibratedRed:0.11 green:0.08 blue:0.04 alpha:1.0];
            text = [NSColor colorWithCalibratedRed:1.0 green:0.69 blue:0.0 alpha:1.0];
            textDim = [NSColor colorWithCalibratedRed:0.7 green:0.45 blue:0.0 alpha:1.0];
            statusOk = [NSColor colorWithCalibratedRed:1.0 green:0.75 blue:0.1 alpha:1.0];
            break;
        case SK3_THEME_GREEN:
            bg = [NSColor colorWithCalibratedRed:0.03 green:0.07 blue:0.03 alpha:1.0];
            panel = [NSColor colorWithCalibratedRed:0.05 green:0.12 blue:0.05 alpha:1.0];
            text = [NSColor colorWithCalibratedRed:0.22 green:1.0 blue:0.08 alpha:1.0];
            textDim = [NSColor colorWithCalibratedRed:0.11 green:0.55 blue:0.04 alpha:1.0];
            statusOk = [NSColor colorWithCalibratedRed:0.0 green:1.0 blue:0.4 alpha:1.0];
            break;
        case SK3_THEME_LIGHT:
            bg = [NSColor colorWithCalibratedRed:0.95 green:0.95 blue:0.96 alpha:1.0];
            panel = [NSColor whiteColor];
            text = [NSColor colorWithCalibratedRed:0.1 green:0.1 blue:0.1 alpha:1.0];
            textDim = [NSColor colorWithCalibratedRed:0.4 green:0.4 blue:0.4 alpha:1.0];
            statusOk = [NSColor colorWithCalibratedRed:0.0 green:0.55 blue:0.12 alpha:1.0];
            break;
        case SK3_THEME_DARK:
        default:
            bg = [NSColor colorWithCalibratedRed:0.10 green:0.10 blue:0.11 alpha:1.0];
            panel = [NSColor colorWithCalibratedRed:0.14 green:0.14 blue:0.16 alpha:1.0];
            text = [NSColor colorWithCalibratedRed:0.9 green:0.9 blue:0.9 alpha:1.0];
            textDim = [NSColor colorWithCalibratedRed:0.55 green:0.55 blue:0.58 alpha:1.0];
            statusOk = [NSColor colorWithCalibratedRed:0.22 green:1.0 blue:0.08 alpha:1.0];
            break;
    }

    if (self.curTheme == SK3_THEME_LIGHT) {
        self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    } else {
        self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }

    self.window.backgroundColor = bg;
    self.statusLabel.textColor = statusOk;

    self.udpLbl.textColor = textDim;
    self.tcpLbl.textColor = textDim;

    self.udpField.backgroundColor = panel;
    self.udpField.textColor = text;
    self.udpField.font = [self currentMonoFont];

    self.tcpField.backgroundColor = panel;
    self.tcpField.textColor = text;
    self.tcpField.font = [self currentMonoFont];

    self.cmdInput.backgroundColor = panel;
    self.cmdInput.textColor = text;
    self.cmdInput.font = [self currentMonoFont];

    self.logView.backgroundColor = panel;
    self.logView.textColor = text;
    self.logView.font = [self currentMonoFont];

    self.themeBtn.title = [NSString stringWithUTF8String:sk3_theme_name(self.curTheme)];
    self.fontBtn.title = [NSString stringWithUTF8String:sk3_font_size_name(self.curFontSize)];
}

- (void)appendLog:(NSString *)text {
    if (!text || text.length == 0) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:text attributes:@{
            NSFontAttributeName: [self currentMonoFont],
            NSForegroundColorAttributeName: self.logView.textColor ?: [NSColor labelColor]
        }];
        [[self.logView textStorage] appendAttributedString:attrStr];
        [self.logView scrollRangeToVisible:NSMakeRange(self.logView.string.length, 0)];
    });
}

static void macos_append_log(void *ctx, const char *text) {
    Sk3AppDelegate *c = (__bridge Sk3AppDelegate *)ctx;
    [c appendLog:[NSString stringWithUTF8String:text]];
}
static void macos_clear_log(void *ctx) {
    Sk3AppDelegate *c = (__bridge Sk3AppDelegate *)ctx;
    dispatch_async(dispatch_get_main_queue(), ^{
        c.logView.string = @"";
    });
}
static void macos_quit(void *ctx) {
    (void)ctx;
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp terminate:nil];
    });
}

- (void)startEngine {
    skred_host_staging_init();
    int udpPort = [self.udpField.stringValue intValue];
    int tcpPort = [self.tcpField.stringValue intValue];
    if (udpPort < 0) udpPort = 0;
    if (tcpPort < 0) tcpPort = 0;

    skred_stop();
    skred_set_audio_device(-1, -1);
    int r = skred_start(128, 256, udpPort);
    int hp = 0;
    if (tcpPort > 0) {
        hp = skred_http_start(tcpPort);
    }
    skred_logger(1);

    int activeUdp = (r == 0 && udpPort > 0) ? skred_udp_info() : 0;
    int activeTcp = (hp > 0) ? hp : 0;

    char statusBuf[256];
    if (r == 0) {
        sk3_gui_format_status(1, udpPort, activeUdp, tcpPort, activeTcp, skred_version(), statusBuf, sizeof(statusBuf));
        self.statusLabel.stringValue = [NSString stringWithUTF8String:statusBuf];

        char bUdp[96] = "UDP Port: (disabled)\n";
        char bTcp[96] = "TCP Port: (disabled)\n";
        if (udpPort > 0) {
            if (activeUdp > 0) snprintf(bUdp, sizeof(bUdp), "UDP Port: %d (Opcode dispatch & datagrams)\n", activeUdp);
            else snprintf(bUdp, sizeof(bUdp), "UDP Port: FAILED to bind %d (already in use or permission denied)\n", udpPort);
        }
        if (tcpPort > 0) {
            if (activeTcp > 0) snprintf(bTcp, sizeof(bTcp), "TCP Port: %d (Raw TCP, HTTP/1.1, WebSocket)\n", activeTcp);
            else snprintf(bTcp, sizeof(bTcp), "TCP Port: FAILED to bind %d (already in use or permission denied)\n", tcpPort);
        }

        NSString *banner = [NSString stringWithFormat:
            @"=== sk3 v%s Audio Engine ===\n"
            "Status: Active (256 voices, 48kHz audio)\n"
            "%s%s"
            "Engine ready for Skode commands.\n",
            skred_version(), bUdp, bTcp];
        [self appendLog:banner];
    } else {
        sk3_gui_format_status(0, 0, 0, 0, 0, skred_version(), statusBuf, sizeof(statusBuf));
        self.statusLabel.stringValue = [NSString stringWithUTF8String:statusBuf];
        self.statusLabel.textColor = [NSColor systemRedColor];
        [self appendLog:@"Error: Failed to initialize audio output device.\n"];
    }
}

- (void)executeCommand:(NSString *)rawCmd {
    if (!rawCmd) return;
    NSString *trimmed = [rawCmd stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmed.length == 0) return;

    if (self.history.count == 0 || ![self.history.lastObject isEqualToString:trimmed]) {
        [self.history addObject:trimmed];
        if (self.history.count > 128) {
            [self.history removeObjectAtIndex:0];
        }
    }
    self.historyIdx = -1;
    self.currentDraft = @"";

    [self appendLog:[NSString stringWithFormat:@"\n> %@\n", trimmed]];

    sk3_gui_host_bridge_t bridge = {
        .append_log = macos_append_log,
        .clear_log = macos_clear_log,
        .on_quit = macos_quit,
        .ctx = (__bridge void *)self
    };
    sk3_gui_dispatch_command([trimmed UTF8String], &bridge);

    self.cmdInput.stringValue = @"";
}

- (void)saveConfig {
    sk3_gui_config_t cfg;
    cfg.theme = (int)self.curTheme;
    cfg.font_size = (int)self.curFontSize;
    NSRect r = self.window.frame;
    cfg.window_width = (int)r.size.width;
    cfg.window_height = self.isCollapsed ? (int)self.prevExpandedH : (int)r.size.height;
    cfg.prev_expanded_h = (int)self.prevExpandedH;
    cfg.console_collapsed = self.isCollapsed ? 1 : 0;
    sk3_gui_config_save(&cfg);
}

- (void)repositionViews {
    NSRect b = self.window.contentView.bounds;
    CGFloat w = b.size.width;
    CGFloat h = b.size.height;

    // Row 1
    self.statusLabel.frame = NSMakeRect(16, 12, MAX(100, w - 170), 22);
    self.themeBtn.frame = NSMakeRect(w - 146, 10, 78, 26);
    self.fontBtn.frame = NSMakeRect(w - 64, 10, 48, 26);

    // Row 2
    self.udpLbl.frame = NSMakeRect(16, 46, 36, 20);
    self.udpField.frame = NSMakeRect(54, 44, 58, 22);
    self.tcpLbl.frame = NSMakeRect(120, 46, 36, 20);
    self.tcpField.frame = NSMakeRect(158, 44, 58, 22);
    self.restartBtn.frame = NSMakeRect(226, 42, 70, 26);
    self.exitBtn.frame = NSMakeRect(300, 42, 56, 26);
    self.toggleBtn.frame = NSMakeRect(360, 42, 62, 26);

    if (!self.isCollapsed) {
        // Row 3
        self.cmdInput.frame = NSMakeRect(16, 78, MAX(100, w - 100), 24);
        self.sendBtn.frame = NSMakeRect(w - 80, 76, 64, 26);

        // Row 4
        for (int i = 0; i < 10 && i < (int)self.macroBtns.count; i++) {
            self.macroBtns[i].frame = NSMakeRect(16 + i * 32, 108, 30, 24);
        }
        self.silenceBtn.frame = NSMakeRect(MAX(340, w - 212), 108, 64, 24);
        self.btnCopyLog.frame = NSMakeRect(MAX(408, w - 144), 108, 68, 24);
        self.clearBtn.frame = NSMakeRect(MAX(480, w - 72), 108, 56, 24);

        // Row 5
        CGFloat logH = MAX(50, h - 146);
        self.logScroll.frame = NSMakeRect(16, 138, MAX(100, w - 32), logH);
    }
}

- (void)windowDidResize:(NSNotification *)notification {
    [self repositionViews];
}

- (void)toggleConsole:(id)sender {
    self.isCollapsed = !self.isCollapsed;
    NSRect frame = self.window.frame;
    if (self.isCollapsed) {
        self.prevExpandedH = frame.size.height;
        CGFloat diff = frame.size.height - COLLAPSED_HEIGHT;
        frame.origin.y += diff;
        frame.size.height = COLLAPSED_HEIGHT;
        self.toggleBtn.title = @"Show";
        self.cmdInput.hidden = YES;
        self.sendBtn.hidden = YES;
        for (NSButton *b in self.macroBtns) b.hidden = YES;
        self.silenceBtn.hidden = YES;
        self.btnCopyLog.hidden = YES;
        self.clearBtn.hidden = YES;
        self.logScroll.hidden = YES;
    } else {
        CGFloat targetH = (self.prevExpandedH > COLLAPSED_HEIGHT + 100) ? self.prevExpandedH : DEFAULT_HEIGHT;
        CGFloat diff = targetH - frame.size.height;
        frame.origin.y -= diff;
        frame.size.height = targetH;
        self.toggleBtn.title = @"Hide";
        self.cmdInput.hidden = NO;
        self.sendBtn.hidden = NO;
        for (NSButton *b in self.macroBtns) b.hidden = NO;
        self.silenceBtn.hidden = NO;
        self.btnCopyLog.hidden = NO;
        self.clearBtn.hidden = NO;
        self.logScroll.hidden = NO;
        [self.window makeFirstResponder:self.cmdInput];
    }
    [self.window setFrame:frame display:YES animate:YES];
    [self repositionViews];
}

- (void)cycleTheme:(id)sender {
    self.curTheme = (self.curTheme + 1) % SK3_THEME_COUNT;
    [self applyTheme];
}

- (void)cycleFontSize:(id)sender {
    self.curFontSize = (self.curFontSize + 1) % SK3_FONT_SIZE_COUNT;
    [self applyTheme];
}

- (void)copyLog:(id)sender {
    NSString *logStr = self.logView.string;
    if (logStr && logStr.length > 0) {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        [pb setString:logStr forType:NSPasteboardTypeString];
    }
}

- (void)sendClicked:(id)sender {
    [self executeCommand:self.cmdInput.stringValue];
    [self.window makeFirstResponder:self.cmdInput];
}

- (void)restartClicked:(id)sender {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Restart Audio Engine";
    alert.informativeText = @"Do you really want to do this?";
    [alert addButtonWithTitle:@"Restart"];
    [alert addButtonWithTitle:@"Cancel"];
    if ([alert runModal] == NSAlertFirstButtonReturn) {
        [self startEngine];
    }
    [self.window makeFirstResponder:self.cmdInput];
}

- (void)exitClicked:(id)sender {
    [self.window performClose:sender];
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Exit sk3";
    alert.informativeText = @"Do you really want to do this?";
    [alert addButtonWithTitle:@"Exit"];
    [alert addButtonWithTitle:@"Cancel"];
    if ([alert runModal] == NSAlertFirstButtonReturn) {
        [self saveConfig];
        return YES;
    }
    return NO;
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    [self saveConfig];
    skred_stop();
    skred_host_staging_cleanup();
}

- (void)macroClicked:(id)sender {
    NSInteger slot = [sender tag];
    [self executeCommand:[NSString stringWithFormat:@"e!%ld;", (long)slot]];
    [self.window makeFirstResponder:self.cmdInput];
}

- (void)silenceClicked:(id)sender {
    [self executeCommand:@"O Z0;"];
    [self.window makeFirstResponder:self.cmdInput];
}

- (void)clearClicked:(id)sender {
    self.logView.string = @"";
    [self.window makeFirstResponder:self.cmdInput];
}

#pragma mark - NSDraggingDestination (File Drop)

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    NSPasteboard *pb = [sender draggingPasteboard];
    if ([pb canReadObjectForClasses:@[[NSURL class]] options:nil]) {
        return NSDragOperationCopy;
    }
    return NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSPasteboard *pb = [sender draggingPasteboard];
    NSArray *urls = [pb readObjectsForClasses:@[[NSURL class]] options:nil];
    if (urls.count > 0) {
        NSURL *url = urls[0];
        NSString *path = [url path];
        if (path) {
            skred_set_string([path UTF8String]);
            return YES;
        }
    }
    return NO;
}

#pragma mark - NSTextFieldDelegate (Enter & History)

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)commandSelector {
    if (control == self.cmdInput) {
        if (commandSelector == @selector(insertNewline:)) {
            [self executeCommand:self.cmdInput.stringValue];
            return YES;
        } else if (commandSelector == @selector(moveUp:)) {
            if (self.history.count > 0) {
                if (self.historyIdx == -1) {
                    self.currentDraft = self.cmdInput.stringValue;
                    self.historyIdx = (NSInteger)self.history.count - 1;
                } else if (self.historyIdx > 0) {
                    self.historyIdx--;
                }
                self.cmdInput.stringValue = self.history[self.historyIdx];
            }
            return YES;
        } else if (commandSelector == @selector(moveDown:)) {
            if (self.historyIdx != -1) {
                self.historyIdx++;
                if (self.historyIdx < (NSInteger)self.history.count) {
                    self.cmdInput.stringValue = self.history[self.historyIdx];
                } else {
                    self.historyIdx = -1;
                    self.cmdInput.stringValue = self.currentDraft ?: @"";
                }
            }
            return YES;
        }
    }
    return NO;
}

#pragma mark - App Lifecycle

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    self.history = [NSMutableArray array];
    self.historyIdx = -1;
    self.currentDraft = @"";

    // Load saved configuration from system appropriate config text file
    sk3_gui_config_t cfg;
    sk3_gui_config_init_defaults(&cfg);
    if (sk3_gui_config_load(&cfg) == 0) {
        self.curTheme = (sk3_theme_t)cfg.theme;
        self.curFontSize = (sk3_font_size_t)cfg.font_size;
        self.isCollapsed = cfg.console_collapsed ? YES : NO;
        self.prevExpandedH = cfg.prev_expanded_h;
    } else {
        self.curFontSize = SK3_FONT_SIZE_MEDIUM;
        self.curTheme = SK3_THEME_DARK;
        self.isCollapsed = NO; // Start expanded by default
        self.prevExpandedH = DEFAULT_HEIGHT;
    }

    if (getenv("SK3_GUI_EXPANDED") || getenv("SKRED_GUI_EXPANDED")) {
        self.isCollapsed = NO;
    }
    self.curTheme = (sk3_theme_t)sk3_gui_theme_from_env((int)self.curTheme);

    CGFloat initW = cfg.window_width > 0 ? (CGFloat)cfg.window_width : DEFAULT_WIDTH;
    CGFloat initH = self.isCollapsed ? COLLAPSED_HEIGHT : (cfg.window_height > 0 ? (CGFloat)cfg.window_height : DEFAULT_HEIGHT);

    // Create Main Window
    NSRect frame = NSMakeRect(0, 0, initW, initH);
    NSUInteger styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:styleMask
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = [NSString stringWithFormat:@"sk3 v%s - Audio Engine & Control Server", skred_version()];
    self.window.minSize = NSMakeSize(560, COLLAPSED_HEIGHT);
    [self.window center];
    self.window.delegate = self;

    [self.window registerForDraggedTypes:@[NSPasteboardTypeFileURL]];

    Sk3FlippedView *content = [[Sk3FlippedView alloc] initWithFrame:frame];
    self.window.contentView = content;

    // Status Label
    self.statusLabel = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.statusLabel.editable = NO;
    self.statusLabel.bezeled = NO;
    self.statusLabel.drawsBackground = NO;
    self.statusLabel.font = [NSFont boldSystemFontOfSize:14.0];
    self.statusLabel.stringValue = @"Starting audio engine...";
    [content addSubview:self.statusLabel];

    // Theme Button (Row 1, right-aligned)
    self.themeBtn = [NSButton buttonWithTitle:[NSString stringWithUTF8String:sk3_theme_name(self.curTheme)] target:self action:@selector(cycleTheme:)];
    self.themeBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.themeBtn];

    // Font Button (Row 1, right-aligned)
    self.fontBtn = [NSButton buttonWithTitle:[NSString stringWithUTF8String:sk3_font_size_name(self.curFontSize)] target:self action:@selector(cycleFontSize:)];
    self.fontBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.fontBtn];

    // Ports Row: UDP
    self.udpLbl = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.udpLbl.editable = NO;
    self.udpLbl.bezeled = NO;
    self.udpLbl.drawsBackground = NO;
    self.udpLbl.stringValue = @"UDP:";
    self.udpLbl.font = [NSFont systemFontOfSize:13.0];
    [content addSubview:self.udpLbl];

    self.udpField = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.udpField.stringValue = @"60440";
    self.udpField.font = [self currentMonoFont];
    [content addSubview:self.udpField];

    // TCP
    self.tcpLbl = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.tcpLbl.editable = NO;
    self.tcpLbl.bezeled = NO;
    self.tcpLbl.drawsBackground = NO;
    self.tcpLbl.stringValue = @"TCP:";
    self.tcpLbl.font = [NSFont systemFontOfSize:13.0];
    [content addSubview:self.tcpLbl];

    self.tcpField = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.tcpField.stringValue = @"60440";
    self.tcpField.font = [self currentMonoFont];
    [content addSubview:self.tcpField];

    // Restart Button
    self.restartBtn = [NSButton buttonWithTitle:@"Restart" target:self action:@selector(restartClicked:)];
    self.restartBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.restartBtn];

    // Exit Button
    self.exitBtn = [NSButton buttonWithTitle:@"Exit" target:self action:@selector(exitClicked:)];
    self.exitBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.exitBtn];

    // Console Toggle Button
    self.toggleBtn = [NSButton buttonWithTitle:self.isCollapsed ? @"Show" : @"Hide" target:self action:@selector(toggleConsole:)];
    self.toggleBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.toggleBtn];

    // Command Input Field (Monospaced! No label above it taking up space)
    self.cmdInput = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.cmdInput.placeholderString = @"e.g. v0 w1 f440 a-6 l1; or (120 4 (b-1 c0))";
    self.cmdInput.font = [self currentMonoFont];
    self.cmdInput.delegate = self;
    [content addSubview:self.cmdInput];

    // Send Button
    self.sendBtn = [NSButton buttonWithTitle:@"Send" target:self action:@selector(sendClicked:)];
    self.sendBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.sendBtn];

    // Action Buttons: Macros 0..9, Silence, Copy Log, Clear Log
    self.macroBtns = [NSMutableArray array];
    for (int i = 0; i < 10; i++) {
        NSString *title = [NSString stringWithFormat:@"%d", i];
        NSButton *mBtn = [NSButton buttonWithTitle:title target:self action:@selector(macroClicked:)];
        mBtn.tag = i;
        mBtn.bezelStyle = NSBezelStyleRounded;
        [content addSubview:mBtn];
        [self.macroBtns addObject:mBtn];
    }

    self.silenceBtn = [NSButton buttonWithTitle:@"Silence" target:self action:@selector(silenceClicked:)];
    self.silenceBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.silenceBtn];

    self.btnCopyLog = [NSButton buttonWithTitle:@"Copy Log" target:self action:@selector(copyLog:)];
    self.btnCopyLog.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.btnCopyLog];

    self.clearBtn = [NSButton buttonWithTitle:@"Clear Log" target:self action:@selector(clearClicked:)];
    self.clearBtn.bezelStyle = NSBezelStyleRounded;
    [content addSubview:self.clearBtn];

    // Log ScrollView & TextView (Monospaced!)
    self.logScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    self.logScroll.hasVerticalScroller = YES;
    self.logScroll.hasHorizontalScroller = NO;
    self.logScroll.borderType = NSBezelBorder;

    NSSize contentSize = NSMakeSize(500, 300);
    self.logView = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, contentSize.width, contentSize.height)];
    self.logView.minSize = NSMakeSize(0.0, contentSize.height);
    self.logView.maxSize = NSMakeSize(FLT_MAX, FLT_MAX);
    self.logView.verticallyResizable = YES;
    self.logView.horizontallyResizable = NO;
    self.logView.textContainer.containerSize = NSMakeSize(contentSize.width, FLT_MAX);
    self.logView.textContainer.widthTracksTextView = YES;
    self.logView.editable = NO;
    self.logView.selectable = YES;
    self.logView.font = [self currentMonoFont];

    self.logScroll.documentView = self.logView;
    [content addSubview:self.logScroll];

    // Hide console elements initially if collapsed
    if (self.isCollapsed) {
        self.cmdInput.hidden = YES;
        self.sendBtn.hidden = YES;
        for (NSButton *b in self.macroBtns) b.hidden = YES;
        self.silenceBtn.hidden = YES;
        self.btnCopyLog.hidden = YES;
        self.clearBtn.hidden = YES;
        self.logScroll.hidden = YES;
    }

    [self repositionViews];
    [self applyTheme];

    // Set dock icon
    NSString *iconPath = [[NSBundle mainBundle] pathForResource:@"osko" ofType:@"icns"];
    if (iconPath) {
        NSImage *icon = [[NSImage alloc] initWithContentsOfFile:iconPath];
        if (icon) [NSApp setApplicationIconImage:icon];
    }

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeFirstResponder:self.cmdInput];

    [self startEngine];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    return YES;
}

@end

static void setupMainMenu(void) {
    NSMenu *mainMenu = [[NSMenu alloc] init];

    // App menu
    NSMenuItem *appMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:appMenuItem];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"sk3"];
    [appMenu addItemWithTitle:@"About sk3" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Hide sk3" action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem *hideOthers = [appMenu addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    [hideOthers setKeyEquivalentModifierMask:(NSEventModifierFlagOption | NSEventModifierFlagCommand)];
    [appMenu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit sk3" action:@selector(terminate:) keyEquivalent:@"q"];
    [appMenuItem setSubmenu:appMenu];

    // Edit menu
    NSMenuItem *editMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:editMenuItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [editMenu addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [editMenuItem setSubmenu:editMenu];

    // Window menu
    NSMenuItem *windowMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:windowMenuItem];
    NSMenu *windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [windowMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windowMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [windowMenuItem setSubmenu:windowMenu];

    [NSApp setMainMenu:mainMenu];
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        setupMainMenu();

        Sk3AppDelegate *delegate = [[Sk3AppDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
