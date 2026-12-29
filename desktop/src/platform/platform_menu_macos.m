/* macOS 应用菜单与菜单栏图标（022 T051b），接口见 platform_shell.h。
 *
 * - 应用菜单：替换 CUI 默认的英文最小菜单（CUI 只在没有主菜单时才建）。编辑菜单项被鼠标点中时，向主窗口当前第一响应者
 *   发同样的 Cmd 组合键（keyDown + keyUp），由 CUI 视图按快捷键交给界面；键盘按快捷键时 CUI 视图的 performKeyEquivalent
 *   先收到（除 Q / W / M / H），菜单不会重复触发。
 * - 菜单栏图标：NSStatusItem，单色模板图（对话气泡）；有未读时换成随菜单栏深浅取色的非模板图并加红点。
 *   单击弹出自绘菜单：无边框、不激活本程序的 NSPanel，内容视图按 plat_menu_measure 的几何与 plat_menu_colors_resolve 的
 *   配色绘制（圆角背景、悬停圆角高亮、分隔线），与 Windows 托盘菜单、应用内菜单一致。点外面、切到别的程序、Esc 关闭。
 * 测试：plat__mac_tray_set_offscreen(true) 后 plat_tray_set 不创建 NSStatusItem（不在用户菜单栏出现图标），
 * 绘制函数可渲染到 PNG 检查（platform_shell_probe nowindow）。 */
#import <Cocoa/Cocoa.h>
#include <string.h>

#include "platform.h"
#include "platform_shell_internal.h"

/* ---------------- 应用菜单 ---------------- */

enum { EDIT_UNDO = 1, EDIT_REDO, EDIT_CUT, EDIT_COPY, EDIT_PASTE, EDIT_SELECT_ALL };

static id g_key_target;   /* 测试替换编辑命令的接收者（NULL = 主窗口第一响应者） */
static long g_edit_sent;

static NSString *ns_or(const char *s, NSString *old) {
    if (!s || !*s) return old;
    NSString *v = [NSString stringWithUTF8String:s];
    return v ? v : old;
}

/* Cmd 组合键：keyCode 用 ANSI 键位（CUI 对字母按 charactersIgnoringModifiers 识别，keyCode 只是如实填写） */
static bool send_edit_key(int cmd) {
    NSString *ch;
    unsigned short code;
    NSEventModifierFlags flags = NSEventModifierFlagCommand;
    switch (cmd) {
    case EDIT_UNDO: ch = @"z"; code = 6; break;
    case EDIT_REDO: ch = @"z"; code = 6; flags |= NSEventModifierFlagShift; break;
    case EDIT_CUT: ch = @"x"; code = 7; break;
    case EDIT_COPY: ch = @"c"; code = 8; break;
    case EDIT_PASTE: ch = @"v"; code = 9; break;
    case EDIT_SELECT_ALL: ch = @"a"; code = 0; break;
    default: return false;
    }
    NSWindow *w = (__bridge NSWindow *)plat__mac_main_window();
    id target = g_key_target;
    if (!target) {
        if (!w || plat_window_hidden()) return false;
        target = w.firstResponder ? w.firstResponder : w.contentView;
    }
    if (!target) return false;
    NSString *shown = (flags & NSEventModifierFlagShift) ? ch.uppercaseString : ch;
    NSTimeInterval t = NSProcessInfo.processInfo.systemUptime;
    NSInteger num = w ? w.windowNumber : 0;
    NSEvent *down = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:flags timestamp:t
                                 windowNumber:num context:nil characters:shown charactersIgnoringModifiers:shown
                                    isARepeat:NO keyCode:code];
    NSEvent *up = [NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:flags timestamp:t
                               windowNumber:num context:nil characters:shown charactersIgnoringModifiers:shown
                                  isARepeat:NO keyCode:code];
    if (!down || !up) return false;
    [target keyDown:down];
    [target keyUp:up];
    g_edit_sent++;
    return true;
}

@interface ChatlyMenuTarget : NSObject <NSMenuItemValidation>
@end
@implementation ChatlyMenuTarget
- (void)about:(id)sender { (void)sender; plat_tray_post_command(PLAT_MENU_ABOUT); }
- (void)settings:(id)sender { (void)sender; plat_tray_post_command(PLAT_MENU_SETTINGS); }
- (void)quit:(id)sender { (void)sender; plat_quit(); }
- (void)edit:(NSMenuItem *)sender { send_edit_key((int)sender.tag); }
- (BOOL)validateMenuItem:(NSMenuItem *)item {
    if (item.action == @selector(edit:)) return g_key_target != nil || (plat__mac_main_window() && !plat_window_hidden());
    return YES;
}
@end

static ChatlyMenuTarget *g_menu_target;
enum { TXT_ABOUT, TXT_SETTINGS, TXT_HIDE, TXT_HIDE_OTHERS, TXT_SHOW_ALL, TXT_QUIT, TXT_EDIT, TXT_UNDO, TXT_REDO, TXT_CUT,
       TXT_COPY, TXT_PASTE, TXT_SELECT_ALL, TXT_WINDOW, TXT_MINIMIZE, TXT_ZOOM, TXT_CLOSE, TXT_N };
static NSString *g_txt[TXT_N];

static NSMenuItem *add(NSMenu *m, NSString *title, SEL action, NSString *key, NSEventModifierFlags mods, id target, NSInteger tag) {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key ? key : @""];
    if (key && key.length) it.keyEquivalentModifierMask = mods;
    it.target = target;
    it.tag = tag;
    [m addItem:it];
    return it;
}

bool plat_app_menu_set(const plat_app_menu_text *t) {
    if (!NSApp || !t) return false;
    @autoreleasepool {
        static NSString *const defaults[TXT_N] = { @"About", @"Settings…", @"Hide", @"Hide Others", @"Show All", @"Quit",
                                                   @"Edit", @"Undo", @"Redo", @"Cut", @"Copy", @"Paste", @"Select All",
                                                   @"Window", @"Minimize", @"Zoom", @"Close Window" };
        const char *in[TXT_N] = { t->about, t->settings, t->hide, t->hide_others, t->show_all, t->quit, t->edit, t->undo,
                                  t->redo, t->cut, t->copy, t->paste, t->select_all, t->window, t->minimize, t->zoom,
                                  t->close };
        for (int i = 0; i < TXT_N; i++) g_txt[i] = ns_or(in[i], g_txt[i] ? g_txt[i] : defaults[i]);
        if (!g_menu_target) g_menu_target = [ChatlyMenuTarget new];
        ChatlyMenuTarget *tg = g_menu_target;
        const NSEventModifierFlags cmd = NSEventModifierFlagCommand;

        NSMenu *bar = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        [bar addItem:appItem];
        NSMenu *app = [[NSMenu alloc] init];
        add(app, g_txt[TXT_ABOUT], @selector(about:), nil, 0, tg, 0);
        [app addItem:[NSMenuItem separatorItem]];
        add(app, g_txt[TXT_SETTINGS], @selector(settings:), @",", cmd, tg, 0);
        [app addItem:[NSMenuItem separatorItem]];
        add(app, g_txt[TXT_HIDE], @selector(hide:), @"h", cmd, NSApp, 0);
        add(app, g_txt[TXT_HIDE_OTHERS], @selector(hideOtherApplications:), @"h", cmd | NSEventModifierFlagOption, NSApp, 0);
        add(app, g_txt[TXT_SHOW_ALL], @selector(unhideAllApplications:), nil, 0, NSApp, 0);
        [app addItem:[NSMenuItem separatorItem]];
        add(app, g_txt[TXT_QUIT], @selector(quit:), @"q", cmd, tg, 0);
        appItem.submenu = app;

        NSMenuItem *editItem = [[NSMenuItem alloc] init];
        [bar addItem:editItem];
        NSMenu *edit = [[NSMenu alloc] initWithTitle:g_txt[TXT_EDIT]];
        add(edit, g_txt[TXT_UNDO], @selector(edit:), @"z", cmd, tg, EDIT_UNDO);
        add(edit, g_txt[TXT_REDO], @selector(edit:), @"z", cmd | NSEventModifierFlagShift, tg, EDIT_REDO);
        [edit addItem:[NSMenuItem separatorItem]];
        add(edit, g_txt[TXT_CUT], @selector(edit:), @"x", cmd, tg, EDIT_CUT);
        add(edit, g_txt[TXT_COPY], @selector(edit:), @"c", cmd, tg, EDIT_COPY);
        add(edit, g_txt[TXT_PASTE], @selector(edit:), @"v", cmd, tg, EDIT_PASTE);
        add(edit, g_txt[TXT_SELECT_ALL], @selector(edit:), @"a", cmd, tg, EDIT_SELECT_ALL);
        editItem.submenu = edit;

        NSMenuItem *winItem = [[NSMenuItem alloc] init];
        [bar addItem:winItem];
        NSMenu *win = [[NSMenu alloc] initWithTitle:g_txt[TXT_WINDOW]];
        add(win, g_txt[TXT_MINIMIZE], @selector(performMiniaturize:), @"m", cmd, nil, 0);
        add(win, g_txt[TXT_ZOOM], @selector(performZoom:), nil, 0, nil, 0);
        [win addItem:[NSMenuItem separatorItem]];
        add(win, g_txt[TXT_CLOSE], @selector(performClose:), @"w", cmd, nil, 0);   /* 经关窗钩子：驻留时只隐藏 */
        winItem.submenu = win;

        NSApp.mainMenu = bar;
        NSApp.windowsMenu = win;
    }
    return true;
}

void plat__mac_menu_set_key_target(void *obj) { g_key_target = (__bridge id)obj; }
long plat__mac_menu_edit_sent(void) { return g_edit_sent; }
bool plat__mac_menu_perform(const char *path) {
    /* path：“顶层下标/项下标”，按菜单项本身的 target / action 触发（同鼠标点中） */
    int a = -1, b = -1;
    if (!path || sscanf(path, "%d/%d", &a, &b) != 2) return false;
    NSMenu *bar = NSApp.mainMenu;
    if (a < 0 || a >= bar.numberOfItems) return false;
    NSMenu *m = [bar itemAtIndex:a].submenu;
    if (!m || b < 0 || b >= m.numberOfItems) return false;
    NSMenuItem *it = [m itemAtIndex:b];
    if (it.isSeparatorItem || !it.action) return false;
    id target = it.target;
    if (!target || ![target respondsToSelector:it.action]) return false;
    ((void (*)(id, SEL, id))[target methodForSelector:it.action])(target, it.action, it);
    return true;
}
bool plat__mac_menu_item(int top, int index, char *title, size_t cap, char *key, size_t kcap, unsigned *mods) {
    NSMenu *bar = NSApp.mainMenu;
    if (top < 0 || top >= bar.numberOfItems) return false;
    NSMenu *m = [bar itemAtIndex:top].submenu;
    if (!m || index < 0 || index >= m.numberOfItems) return false;
    NSMenuItem *it = [m itemAtIndex:index];
    snprintf(title, cap, "%s", it.isSeparatorItem ? "-" : it.title.UTF8String);
    snprintf(key, kcap, "%s", it.keyEquivalent.UTF8String);
    *mods = (unsigned)it.keyEquivalentModifierMask;
    return true;
}

/* ---------------- 菜单栏图标 ---------------- */

static struct {
    bool offscreen;          /* 测试：不建 NSStatusItem */
    bool set;                /* plat_tray_set 成功过（有菜单内容） */
    NSStatusItem *item;
    NSPanel *panel;
    id global_mon, local_mon, resign_obs;
    plat_tray_item items[PLAT_TRAY_ITEMS_MAX];
    char labels[PLAT_TRAY_ITEMS_MAX][PLAT_TRAY_LABEL_MAX + 1];
    int n;
    bool unread, dark;
    plat_menu_colors colors;
    plat_menu_geom g;
    int hover;
} M = { .hover = -1 };

static NSColor *rgba(uint32_t c) {
    return [NSColor colorWithSRGBRed:((c >> 24) & 0xff) / 255.0 green:((c >> 16) & 0xff) / 255.0
                                blue:((c >> 8) & 0xff) / 255.0 alpha:1.0];
}

static NSFont *menu_font(void) { return [NSFont systemFontOfSize:15]; }   /* 同 Windows 托盘菜单 15 逻辑点 */

static NSString *label_ns(int i) { return [NSString stringWithUTF8String:M.labels[i]] ?: @""; }

static void measure(void) {
    int tw[PLAT_TRAY_ITEMS_MAX] = { 0 };
    NSDictionary *attrs = @{ NSFontAttributeName : menu_font() };
    for (int i = 0; i < M.n; i++)
        if (!M.items[i].separator) tw[i] = (int)ceil([label_ns(i) sizeWithAttributes:attrs].width);
    plat_menu_measure(M.items, M.n, tw, 1.0f, &M.g);
}

/* 在当前 NSGraphicsContext（翻转坐标，左上为原点，单位为点）里画整个菜单 */
static void draw_menu(int hover) {
    plat_menu_colors c = plat_menu_colors_resolve(&M.colors, M.dark);
    int w = M.g.w, h = M.g.h;
    [[NSColor clearColor] set];
    NSRectFill(NSMakeRect(0, 0, w, h));
    NSBezierPath *bgp = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(0.5, 0.5, w - 1, h - 1) xRadius:M.g.radius yRadius:M.g.radius];
    [rgba(c.bg) setFill];
    [bgp fill];
    [rgba(M.dark ? 0x4a4a4aff : 0xd9d9dcff) setStroke];
    bgp.lineWidth = 1;
    [bgp stroke];
    NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    for (int i = 0; i < M.g.n; i++) {
        if (M.items[i].separator) {
            [rgba(c.separator) setFill];
            NSRectFill(NSMakeRect(M.g.pad_x, M.g.top[i] + M.g.height[i] / 2, w - 2 * M.g.pad_x, 1));
            continue;
        }
        if (i == hover && !M.items[i].disabled) {
            [rgba(c.hover) setFill];
            [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(6, M.g.top[i], w - 12, M.g.height[i]) xRadius:8 yRadius:8] fill];
        }
        NSDictionary *attrs = @{ NSFontAttributeName : menu_font(),
                                 NSForegroundColorAttributeName : rgba(M.items[i].disabled ? c.text_disabled : c.text),
                                 NSParagraphStyleAttributeName : ps };
        NSString *s = label_ns(i);
        CGFloat th = [s sizeWithAttributes:attrs].height;
        [s drawInRect:NSMakeRect(M.g.pad_x, M.g.top[i] + (M.g.height[i] - th) / 2, w - 2 * M.g.pad_x, th) withAttributes:attrs];
    }
}

static void menu_close(void);

static void activate(int i) {
    if (i < 0 || i >= M.n || M.items[i].separator || M.items[i].disabled) return;
    int id = M.items[i].id;
    menu_close();
    plat_tray_post_command(id);
}

@interface ChatlyTrayMenuView : NSView
@end
@implementation ChatlyTrayMenuView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (void)drawRect:(NSRect)r { (void)r; draw_menu(M.hover); }
- (void)updateTrackingAreas {
    for (NSTrackingArea *a in self.trackingAreas) [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds
                                                       options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways
                                                         owner:self userInfo:nil]];
    [super updateTrackingAreas];
}
- (int)hitAt:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    return plat_menu_hit(&M.g, M.items, (int)p.x, (int)p.y);
}
- (void)mouseMoved:(NSEvent *)e {
    int h = [self hitAt:e];
    if (h != M.hover) { M.hover = h; self.needsDisplay = YES; }
}
- (void)mouseExited:(NSEvent *)e { (void)e; M.hover = -1; self.needsDisplay = YES; }
- (void)mouseDown:(NSEvent *)e { (void)e; }
- (void)mouseUp:(NSEvent *)e { activate([self hitAt:e]); }
- (void)rightMouseUp:(NSEvent *)e { activate([self hitAt:e]); }
- (void)keyDown:(NSEvent *)e {
    switch (e.keyCode) {
    case 125: M.hover = plat_menu_step(M.items, M.n, M.hover, 1); self.needsDisplay = YES; break;    /* ↓ */
    case 126: M.hover = plat_menu_step(M.items, M.n, M.hover, -1); self.needsDisplay = YES; break;   /* ↑ */
    case 36: case 76: case 49: activate(M.hover); break;                                              /* 回车 / 空格 */
    case 53: menu_close(); break;                                                                     /* Esc */
    default: break;
    }
}
@end

@interface ChatlyTrayPanel : NSPanel
@end
@implementation ChatlyTrayPanel
- (BOOL)canBecomeKeyWindow { return YES; }
@end

static void menu_close(void) {
    if (M.global_mon) [NSEvent removeMonitor:M.global_mon];
    if (M.local_mon) [NSEvent removeMonitor:M.local_mon];
    if (M.resign_obs) [NSNotificationCenter.defaultCenter removeObserver:M.resign_obs];
    M.global_mon = M.local_mon = M.resign_obs = nil;
    NSPanel *p = M.panel;
    M.panel = nil;
    M.hover = -1;
    if (p) {
        [p orderOut:nil];
        /* 常从菜单视图自己的 mouseUp / keyDown 里关：面板（连同视图）留到下一轮运行循环再释放，不在它的方法里被释放 */
        dispatch_async(dispatch_get_main_queue(), ^{ (void)p; });
    }
}

static void menu_open(void) {
    if (!M.item || M.n == 0) return;
    measure();
    NSWindow *bw = M.item.button.window;
    NSRect anchor = bw ? bw.frame : NSZeroRect;
    NSScreen *scr = bw.screen ? bw.screen : NSScreen.mainScreen;
    NSRect vis = scr.visibleFrame;
    CGFloat w = M.g.w, h = M.g.h;
    CGFloat x = NSMinX(anchor), y = NSMinY(anchor) - h - 4;   /* 图标正下方、左边对齐 */
    if (x + w > NSMaxX(vis) - 4) x = NSMaxX(vis) - 4 - w;
    if (x < NSMinX(vis) + 4) x = NSMinX(vis) + 4;
    if (y < NSMinY(vis) + 4) y = NSMinY(vis) + 4;
    ChatlyTrayPanel *p = [[ChatlyTrayPanel alloc] initWithContentRect:NSMakeRect(x, y, w, h)
                                                            styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                              backing:NSBackingStoreBuffered defer:NO];
    p.opaque = NO;
    p.backgroundColor = NSColor.clearColor;
    p.hasShadow = YES;
    p.level = NSPopUpMenuWindowLevel;
    p.releasedWhenClosed = NO;
    p.hidesOnDeactivate = NO;
    p.becomesKeyOnlyIfNeeded = NO;
    ChatlyTrayMenuView *v = [[ChatlyTrayMenuView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    p.contentView = v;
    M.panel = p;
    M.hover = -1;
    [p makeKeyAndOrderFront:nil];
    [p makeFirstResponder:v];
    /* 点别的程序（全局）或本程序其他窗口（本地，不含状态图标：交给按钮切换）时关闭；面板失去键盘焦点时关闭 */
    M.global_mon = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                                                          handler:^(NSEvent *e) { (void)e; menu_close(); }];
    M.local_mon = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                                                         handler:^NSEvent *(NSEvent *e) {
                                                             if (e.window != M.panel && e.window != M.item.button.window) menu_close();
                                                             return e;
                                                         }];
    M.resign_obs = [NSNotificationCenter.defaultCenter addObserverForName:NSWindowDidResignKeyNotification object:p queue:nil
                                                                   usingBlock:^(NSNotification *n) { (void)n; menu_close(); }];
}

@interface ChatlyTrayButtonTarget : NSObject
@end
@implementation ChatlyTrayButtonTarget
- (void)click:(id)sender {
    (void)sender;
    if (M.panel) menu_close();
    else menu_open();
}
@end
static ChatlyTrayButtonTarget *g_button_target;

/* 对话气泡（18×18 点）：圆角矩形 + 左下小尾巴 */
static void draw_bubble(NSColor *color) {
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(2, 5, 14, 10.5) xRadius:4 yRadius:4];
    [p moveToPoint:NSMakePoint(5, 6)];
    [p lineToPoint:NSMakePoint(4, 2.5)];
    [p lineToPoint:NSMakePoint(9, 5.5)];
    [p closePath];
    [color setFill];
    [p fill];
}

static NSImage *icon_image(bool unread) {
    NSImage *img = [NSImage imageWithSize:NSMakeSize(18, 18) flipped:NO drawingHandler:^BOOL(NSRect r) {
        (void)r;
        bool dark = false;
        if (@available(macOS 11.0, *)) {
            NSAppearanceName n = [NSAppearance.currentDrawingAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
            dark = [n isEqualToString:NSAppearanceNameDarkAqua];
        }
        draw_bubble(unread ? (dark ? NSColor.whiteColor : NSColor.blackColor) : NSColor.blackColor);
        if (unread) {
            NSRect dot = NSMakeRect(11.5, 11.5, 6.5, 6.5);
            [[NSColor colorWithSRGBRed:1.0 green:0.23 blue:0.19 alpha:1] setFill];   /* systemRed */
            [[NSBezierPath bezierPathWithOvalInRect:dot] fill];
        }
        return YES;
    }];
    img.template = !unread;   /* 没未读：模板图，系统按菜单栏深浅与高亮着色 */
    return img;
}

int plat_tray_set(const plat_tray_desc *d) {
    int v = plat_tray_validate(d);
    if (v != PLAT_TRAY_OK) return v;
    if (!NSApp) return PLAT_TRAY_UNAVAILABLE;
    @autoreleasepool {
        M.n = d->n_items;
        for (int i = 0; i < M.n; i++) {
            M.items[i] = d->items[i];
            snprintf(M.labels[i], sizeof M.labels[i], "%s", d->items[i].separator || !d->items[i].label ? "" : d->items[i].label);
            M.items[i].label = M.labels[i];
        }
        M.unread = d->unread;
        M.dark = d->dark;
        M.colors = d->colors;
        M.set = true;
        measure();
        if (M.panel) M.panel.contentView.needsDisplay = YES;   /* 菜单开着时语言 / 深浅色变了：重画 */
        if (M.offscreen) return PLAT_TRAY_OK;
        if (!M.item) {
            M.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
            if (!M.item) return PLAT_TRAY_FAILED;
            if (!g_button_target) g_button_target = [ChatlyTrayButtonTarget new];
            M.item.button.target = g_button_target;
            M.item.button.action = @selector(click:);
            [M.item.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
        }
        M.item.button.image = icon_image(d->unread);
        NSString *tip = d->tooltip ? [NSString stringWithUTF8String:d->tooltip] : nil;
        M.item.button.toolTip = tip;
        M.item.button.accessibilityLabel = tip;
    }
    return PLAT_TRAY_OK;
}

void plat_tray_remove(void) {
    @autoreleasepool {
        menu_close();
        if (M.item) [NSStatusBar.systemStatusBar removeStatusItem:M.item];
        M.item = nil;
        M.set = false;
    }
}

bool plat_tray_shown(void) { return M.offscreen ? M.set : M.item != nil && M.item.isVisible; }

/* ---------------- 测试 ---------------- */

void plat__mac_tray_set_offscreen(bool on) { M.offscreen = on; }

static bool write_png(NSBitmapImageRep *rep, const char *path) {
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return png && [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
}

static NSBitmapImageRep *rep_for(int w, int h, int scale) {
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w * scale pixelsHigh:h * scale
                                                                 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    rep = [rep bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace];   /* 与 v4 令牌同色彩空间，不做转换 */
    rep.size = NSMakeSize(w, h);
    return rep;
}

bool plat__mac_tray_menu_png(const char *path, int hover, int *w, int *h) {
    if (!M.set || !path) return false;
    @autoreleasepool {
        measure();
        if (w) *w = M.g.w;
        if (h) *h = M.g.h;
        NSBitmapImageRep *rep = rep_for(M.g.w, M.g.h, 2);
        if (!rep) return false;
        NSGraphicsContext *base = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        if (!base) return false;
        /* 翻转成左上原点（同菜单视图 isFlipped）：坐标变换 + 标成翻转上下文，文字才不会倒过来 */
        CGContextRef cg = base.CGContext;
        CGContextTranslateCTM(cg, 0, M.g.h);   /* 位图上下文已按 rep.size 换算成点（2x） */
        CGContextScaleCTM(cg, 1, -1);
        NSGraphicsContext *ctx = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:YES];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = ctx;
        draw_menu(hover);
        [NSGraphicsContext restoreGraphicsState];
        return write_png(rep, path);
    }
}

bool plat__mac_tray_icon_png(const char *path, bool unread, bool dark, bool *is_template) {
    @autoreleasepool {
        NSImage *img = icon_image(unread);
        if (is_template) *is_template = img.isTemplate;
        NSBitmapImageRep *rep = rep_for(18, 18, 2);
        if (!rep) return false;
        NSGraphicsContext *ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = ctx;
        NSAppearance *ap = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        if (@available(macOS 11.0, *)) {
            [ap performAsCurrentDrawingAppearance:^{ [img drawInRect:NSMakeRect(0, 0, 18, 18)]; }];
        } else {
            [img drawInRect:NSMakeRect(0, 0, 18, 18)];
        }
        [NSGraphicsContext restoreGraphicsState];
        return write_png(rep, path);
    }
}

int plat__mac_tray_menu_hover(void) { return M.hover; }
