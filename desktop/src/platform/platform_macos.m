/* 平台最小层 macOS 实现（022 T093 / T009，macOS 13+，只用 AppKit / Foundation / UniformTypeIdentifiers）。用 ARC 编译。 */
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/xattr.h>
#include <time.h>
#include <string.h>

#include "platform_internal.h"
#include "wake.h"

static NSWindow *g_window;
static long g_wake_posts;       /* 实际投递次数（测试用） */
static int g_wake_pending;      /* 1 = 已投递唤醒事件、界面尚未 plat_poll */
static int g_theme_changed;     /* 1 = 收到外观变化通知、尚未 plat_poll */
static bool g_private_clipboard;

/* ---------------- 唤醒 ---------------- */

void plat_wake(void) {
    if (!NSApp) return;
    if (__atomic_exchange_n(&g_wake_pending, 1, __ATOMIC_SEQ_CST)) return;   /* 已有一次唤醒在路上 */
    /* postEvent:atStart: 可在任意线程调用；空的应用自定义事件只用于结束 CUI 在 nextEventMatchingMask 里的等待。 */
    __atomic_add_fetch(&g_wake_posts, 1, __ATOMIC_SEQ_CST);
    @autoreleasepool {   /* 调用方可能是没有自动释放池的核心线程 */
        NSEvent *e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                       timestamp:0 windowNumber:0 context:nil subtype:0x4348 data1:0 data2:0];
        [NSApp postEvent:e atStart:NO];
    }
}

long plat_test_wake_posts(void) { return __atomic_load_n(&g_wake_posts, __ATOMIC_SEQ_CST); }

void plat__wake_rearm(void) { __atomic_store_n(&g_wake_pending, 0, __ATOMIC_SEQ_CST); }

/* T006 原型接口（wake.h），保留给探针与核心文档 */
void chatly_wake_init(cui_app *app) { (void)app; }
void chatly_wake(void) { plat_wake(); }

/* ---------------- 深浅色 ---------------- */

@interface ChatlyAppearanceObserver : NSObject
@end
@implementation ChatlyAppearanceObserver
- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)keyPath; (void)object; (void)change; (void)context;
    __atomic_store_n(&g_theme_changed, 1, __ATOMIC_SEQ_CST);
    plat_wake();   /* 空闲时也要来一帧，让 plat_poll 发出回调 */
}
@end
static ChatlyAppearanceObserver *g_observer;

void plat_fatal_notice(const char *title, const char *message) { (void)title; (void)message; /* 只有 main 里的 stderr 输出；本机测试不弹窗 */ }

int plat_system_dark(void) {
    @autoreleasepool {
        if (NSApp) {
            NSAppearanceName n = [NSApp.effectiveAppearance
                bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
            if (n) return [n isEqualToString:NSAppearanceNameDarkAqua] ? 1 : 0;
        }
        NSString *style = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleInterfaceStyle"];
        return style && [style caseInsensitiveCompare:@"Dark"] == NSOrderedSame ? 1 : 0;
    }
}

int plat__theme_poll(void) {
    if (!__atomic_exchange_n(&g_theme_changed, 0, __ATOMIC_SEQ_CST)) return -1;
    return plat_system_dark();
}

void plat_window_set_dark(cui_app *app, bool dark) {
    NSWindow *w = app ? (__bridge NSWindow *)cui_app_native_window(app) : g_window;
    w.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
}

/* ---------------- 窗口 ---------------- */

void plat__attach(cui_app *app) {
    g_window = (__bridge NSWindow *)cui_app_native_window(app);
    if (!g_observer) {
        g_observer = [ChatlyAppearanceObserver new];
        [NSApp addObserver:g_observer forKeyPath:@"effectiveAppearance" options:NSKeyValueObservingOptionNew context:NULL];
    }
}

void plat__detach(cui_app *app) {
    (void)app;
    if (g_observer) {
        [NSApp removeObserver:g_observer forKeyPath:@"effectiveAppearance"];
        g_observer = nil;
    }
    g_window = nil;
}

int plat__monitors(plat_monitor *out, int cap) {
    @autoreleasepool {
        NSArray<NSScreen *> *screens = NSScreen.screens;
        if (!screens.count) return 0;
        CGFloat top = screens[0].frame.size.height;   /* 位置以主屏顶边为 0、y 向下（同 CUI 的 placement） */
        int n = 0;
        for (NSScreen *s in screens) {
            if (n >= cap) break;
            NSRect v = s.visibleFrame;
            out[n].work = (plat_rect){ (int)lround(v.origin.x), (int)lround(top - NSMaxY(v)), (int)lround(v.size.width),
                                       (int)lround(v.size.height) };
            out[n].scale = 1.0f;
            n++;
        }
        return n;
    }
}

plat_insets plat__frame_insets(cui_app *app) {
    NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
    NSRect c = NSMakeRect(0, 0, 400, 300);
    NSRect f = [w frameRectForContentRect:c];
    return (plat_insets){ (int)lround(NSMinX(c) - NSMinX(f)), (int)lround(NSMaxY(f) - NSMaxY(c)),
                          (int)lround(NSMaxX(f) - NSMaxX(c)), (int)lround(NSMinY(c) - NSMinY(f)) };
}

void plat__set_size(cui_app *app, int width, int height) {
    /* setContentSize 不激活；但程序设置尺寸不受 contentMinSize 限制（它只约束用户拖动），这里自己夹 */
    @autoreleasepool {
        NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
        NSSize mn = w ? w.contentMinSize : NSZeroSize;
        if (width < (int)mn.width) width = (int)mn.width;
        if (height < (int)mn.height) height = (int)mn.height;
    }
    cui_app_set_size(app, width, height);
}

/* 无干扰窗口：换成不做屏幕约束的子类（运行时派生，同 KVO 换 isa），带标题栏的窗口排到屏幕上时
 * AppKit 会经 constrainFrameRect:toScreen: 把它拉回可见区域，屏幕外坐标就失效了 */
static NSRect chatly_no_constrain(id self, SEL cmd, NSRect frame, NSScreen *screen) {
    (void)self; (void)cmd; (void)screen;
    return frame;
}
static void install_no_constrain(NSWindow *w) {
    Class base = object_getClass(w);
    NSString *name = [NSString stringWithFormat:@"ChatlyNoConstrain_%s", class_getName(base)];
    if ([NSStringFromClass(base) hasPrefix:@"ChatlyNoConstrain_"]) return;
    Class sub = NSClassFromString(name);
    if (!sub) {
        sub = objc_allocateClassPair(base, name.UTF8String, 0);
        if (!sub) return;
        Method m = class_getInstanceMethod([NSWindow class], @selector(constrainFrameRect:toScreen:));
        class_addMethod(sub, @selector(constrainFrameRect:toScreen:), (IMP)chatly_no_constrain, method_getTypeEncoding(m));
        objc_registerClassPair(sub);
    }
    object_setClass(w, sub);
}

void plat__show_normal(cui_app *app, bool maximized) {
    NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
    [w makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (maximized && !w.isZoomed) [w zoom:nil];
}

extern bool cui_mac_start_accessory;   /* patches/cui-macos-start-accessory.patch */
void plat__before_create(bool no_disturb) { cui_mac_start_accessory = no_disturb; }

void plat__show_no_disturb(cui_app *app) {
    @autoreleasepool {
        NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
        /* 不进 Dock、不参与 Cmd-Tab；不调用 activate，也不 makeKey */
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        install_no_constrain(w);
        w.excludedFromWindowsMenu = YES;
        w.collectionBehavior |= NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle;
        /* 万一系统把窗口约束回屏幕内，也看不见、点不到 */
        w.alphaValue = 0.0;
        w.ignoresMouseEvents = YES;
        NSRect all = NSZeroRect;
        for (NSScreen *s in NSScreen.screens) all = NSUnionRect(all, s.frame);
        [w setFrameOrigin:NSMakePoint(NSMinX(all) - w.frame.size.width - 400, NSMinY(all))];
        [w orderBack:nil];
    }
}

/* ---------------- 链接 ---------------- */

bool plat__open_url_native(const char *url) {
    @autoreleasepool {
        NSString *s = [NSString stringWithUTF8String:url];
        if (!s) return false;
        NSURL *u = [NSURL URLWithString:s];
        if (!u) {   /* 含非 ASCII 字符时先按 RFC 3986 编码 */
            NSString *enc = [s stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLFragmentAllowedCharacterSet];
            u = enc ? [NSURL URLWithString:enc] : nil;
        }
        return u && [[NSWorkspace sharedWorkspace] openURL:u];
    }
}

/* ---------------- 剪贴板 ---------------- */

void plat_test_use_private_clipboard(bool on) {
    if (!on && g_private_clipboard) [[NSPasteboard pasteboardWithName:@"com.redcode.chatly.cui-test"] releaseGlobally];
    g_private_clipboard = on;
}

static NSPasteboard *pasteboard(void) {
    return g_private_clipboard ? [NSPasteboard pasteboardWithName:@"com.redcode.chatly.cui-test"] : NSPasteboard.generalPasteboard;
}

char *plat_clipboard_get_text(void) {
    @autoreleasepool {
        NSString *s = [pasteboard() stringForType:NSPasteboardTypeString];
        const char *u = s.UTF8String;
        if (!u) return NULL;
        char *out = strdup(u);
        if (!out) return NULL;   /* 内存不足：当作剪贴板里没有文本 */
        plat_text_crlf_to_lf(out);
        return out;
    }
}

bool plat_clipboard_set_text(const char *utf8) {
    @autoreleasepool {
        NSString *s = utf8 ? [NSString stringWithUTF8String:utf8] : nil;
        if (!s) return false;
        NSPasteboard *pb = pasteboard();
        [pb clearContents];
        return [pb setString:s forType:NSPasteboardTypeString];
    }
}

/* ---------------- 文件对话框 ---------------- */

static NSArray<UTType *> *content_types(const char *filter) {
    if (!filter || !*filter) return nil;
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (NSString *ext in [[NSString stringWithUTF8String:filter] componentsSeparatedByString:@";"]) {
        if (!ext.length) continue;
        UTType *t = [UTType typeWithFilenameExtension:ext];
        if (t) [types addObject:t];
    }
    return types.count ? types : nil;
}

bool plat__file_dialog(cui_app *app, bool save, const plat_file_dialog *d, char *out, size_t cap) {
    (void)app;
    @autoreleasepool {
        NSSavePanel *panel;
        if (save) {
            panel = [NSSavePanel savePanel];
            if (d->default_name) panel.nameFieldStringValue = [NSString stringWithUTF8String:d->default_name] ?: @"";
        } else {
            NSOpenPanel *open = [NSOpenPanel openPanel];
            open.canChooseFiles = YES;
            open.canChooseDirectories = NO;
            open.allowsMultipleSelection = NO;
            panel = open;
        }
        if (d->title) panel.message = [NSString stringWithUTF8String:d->title] ?: @"";
        NSArray<UTType *> *types = content_types(d->filter);
        if (types) panel.allowedContentTypes = types;
        if ([panel runModal] != NSModalResponseOK) return false;
        NSURL *u = save ? panel.URL : ((NSOpenPanel *)panel).URLs.firstObject;
        const char *p = u.fileSystemRepresentation;
        if (!p || strlen(p) + 1 > cap) {
            fprintf(stderr, "[platform] file dialog path invalid or too long (cap=%zu)\n", cap);
            return false;
        }
        memcpy(out, p, strlen(p) + 1);
        return true;
    }
}

bool plat__folder_dialog(cui_app *app, const char *title, char *out, size_t cap) {
    (void)app;
    @autoreleasepool {
        NSOpenPanel *open = [NSOpenPanel openPanel];
        open.canChooseFiles = NO;
        open.canChooseDirectories = YES;
        open.canCreateDirectories = YES;
        open.allowsMultipleSelection = NO;
        if (title) open.message = [NSString stringWithUTF8String:title] ?: @"";
        if ([open runModal] != NSModalResponseOK) return false;
        const char *p = open.URLs.firstObject.fileSystemRepresentation;
        if (!p || strlen(p) + 1 > cap) return false;
        memcpy(out, p, strlen(p) + 1);
        return true;
    }
}

bool plat_launch_installer(const char *path) {
    (void)path;
    return false;   /* macOS：在访达中显示安装包（plat_reveal_file），由用户拖进“应用程序” */
}

/* ---------------- 附件：多选、显示所在位置、文件与图片剪贴板（022 T032 / T094） ---------------- */

/* file URL 数组 → malloc 的 UTF-8 路径数组；返回个数，失败 -1。非文件 URL 跳过。 */
static int paths_from_urls(NSArray *urls, char ***out) {
    *out = NULL;
    NSMutableArray<NSURL *> *files = [NSMutableArray array];
    for (id o in urls)
        if ([o isKindOfClass:NSURL.class] && ((NSURL *)o).isFileURL && ((NSURL *)o).fileSystemRepresentation) [files addObject:o];
    if (!files.count) return 0;
    char **v = calloc(files.count, sizeof *v);
    if (!v) return -1;
    int n = 0;
    for (NSURL *u in files) {
        v[n] = strdup(u.fileSystemRepresentation);
        if (!v[n]) {
            plat_paths_free(v, n);
            return -1;
        }
        n++;
    }
    *out = v;
    return n;
}

int plat__file_dialog_multi(cui_app *app, const plat_file_dialog *d, char ***out) {
    (void)app;
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = YES;
        if (d->title) panel.message = [NSString stringWithUTF8String:d->title] ?: @"";
        NSArray<UTType *> *types = content_types(d->filter);
        if (types) panel.allowedContentTypes = types;
        if ([panel runModal] != NSModalResponseOK) {
            *out = NULL;
            return 0;
        }
        return paths_from_urls(panel.URLs, out);
    }
}

static NSURL *file_url(const char *path) {
    if (!path || !*path) return nil;
    NSString *s = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:path length:strlen(path)];
    return s.length ? [NSURL fileURLWithPath:s] : nil;
}

bool plat_reveal_file(const char *path) {
    @autoreleasepool {
        NSURL *u = file_url(path);
        if (!u || ![u checkResourceIsReachableAndReturnError:nil]) return false;
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ u ]];
        return true;
    }
}

bool plat_mark_downloaded(const char *path) {
    if (!path || !*path) return false;
    if (getxattr(path, "com.apple.quarantine", NULL, 0, 0, XATTR_NOFOLLOW) >= 0) return true;   /* 已经有了（系统或别的进程设过） */
    char val[96];
    snprintf(val, sizeof val, "0081;%lx;RedCode IM;", (unsigned long)time(NULL));
    return setxattr(path, "com.apple.quarantine", val, strlen(val), 0, XATTR_NOFOLLOW) == 0;
}

bool plat_open_file(const char *path) {
    @autoreleasepool {
        NSURL *u = file_url(path);
        if (!u || ![u checkResourceIsReachableAndReturnError:nil]) return false;
        return [[NSWorkspace sharedWorkspace] openURL:u];
    }
}

int plat_clipboard_get_files(char ***out) {
    if (!out) return 0;
    *out = NULL;
    @autoreleasepool {
        NSArray *urls = [pasteboard() readObjectsForClasses:@[ NSURL.class ]
                                                    options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }];
        int n = urls ? paths_from_urls(urls, out) : 0;
        return n < 0 ? 0 : n;
    }
}

bool plat_clipboard_has_image(void) {
    @autoreleasepool {
        return [pasteboard() availableTypeFromArray:@[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ]] != nil;
    }
}

/* 任意系统能解的图片数据 → PNG 数据（取第一个位图表示） */
static NSData *png_from_image_data(NSData *data) {
    if (!data.length) return nil;
    NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:data];
    if (!rep) {   /* NSBitmapImageRep 不认的格式（例如 PDF 剪贴）：经 NSImage 转一次 TIFF */
        NSImage *img = [[NSImage alloc] initWithData:data];
        NSData *tiff = img.TIFFRepresentation;
        rep = tiff ? [NSBitmapImageRep imageRepWithData:tiff] : nil;
    }
    return rep ? [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] : nil;
}

bool plat_clipboard_save_image(const char *dest_path) {
    @autoreleasepool {
        NSURL *dest = file_url(dest_path);
        if (!dest) return false;
        NSPasteboard *pb = pasteboard();
        NSData *png = [pb dataForType:NSPasteboardTypePNG];
        if (png.length && ![NSBitmapImageRep imageRepWithData:png]) png = nil;   /* 声称是 PNG 但解不出：再试 TIFF */
        if (!png.length) png = png_from_image_data([pb dataForType:NSPasteboardTypeTIFF]);
        if (!png.length) return false;
        return [png writeToURL:dest options:NSDataWritingAtomic error:nil];
    }
}

bool plat_clipboard_set_files(const char *const *paths, int n) {
    if (!paths || n <= 0) return false;
    @autoreleasepool {
        NSMutableArray<NSURL *> *urls = [NSMutableArray arrayWithCapacity:(NSUInteger)n];
        for (int i = 0; i < n; i++) {
            NSURL *u = file_url(paths[i]);
            if (!u) return false;
            [urls addObject:u];
        }
        NSPasteboard *pb = pasteboard();
        [pb clearContents];
        return [pb writeObjects:urls];
    }
}

bool plat_clipboard_set_image(const char *path) {
    @autoreleasepool {
        NSURL *u = file_url(path);
        NSData *data = u ? [NSData dataWithContentsOfURL:u] : nil;
        if (!data.length) return false;
        static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
        bool is_png = data.length > 8 && memcmp(data.bytes, sig, 8) == 0;
        NSImage *img = [[NSImage alloc] initWithData:data];   /* 不需要窗口或 NSApp */
        NSData *tiff = img.TIFFRepresentation;
        if (!tiff.length) return false;
        NSData *png = is_png ? data : png_from_image_data(tiff);
        NSPasteboardItem *item = [NSPasteboardItem new];
        bool ok = [item setData:tiff forType:NSPasteboardTypeTIFF];
        if (png.length) ok = [item setData:png forType:NSPasteboardTypePNG] && ok;
        ok = [item setString:u.absoluteString forType:NSPasteboardTypeFileURL] && ok;
        if (!ok) return false;
        NSPasteboard *pb = pasteboard();
        [pb clearContents];
        return [pb writeObjects:@[ item ]];
    }
}

/* ---------------- 探针用 ---------------- */

void plat_test_post_theme_notification(void) {
    __atomic_store_n(&g_theme_changed, 1, __ATOMIC_SEQ_CST);
    plat_wake();
}

void plat_test_window_info_get(cui_app *app, plat_test_window_info *out) {
    @autoreleasepool {
        NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
        memset(out, 0, sizeof *out);
        out->visible = w.isVisible;
        out->focused = NSApp.isActive || w.isKeyWindow || w.isMainWindow;
        bool hit = false;
        for (NSScreen *s in NSScreen.screens)
            if (NSIntersectsRect(s.frame, w.frame)) hit = true;
        out->offscreen = !hit;
        out->no_activate = NSApp.activationPolicy == NSApplicationActivationPolicyAccessory && w.alphaValue == 0.0 &&
                           w.ignoresMouseEvents;
        out->in_taskbar = NSApp.activationPolicy == NSApplicationActivationPolicyRegular;
    }
}
