/* 验证 patches/cui-macos-ime-key-order.patch：输入法组字期间的按键不再转给界面。
 * 直接对窗口的内容视图调用 NSTextInputClient 方法与 keyDown:，不模拟系统键盘鼠标；窗口隐藏创建、以 Accessory 启动（不激活、不进 Dock）。
 * 注意：CUI 在 cui_end_frame 清空本帧按键，探针在帧内注入，所以注入后立即检查。
 * 用例：1) 组字中按回车 → 界面收不到 Enter；2) 组字结束（insertText）后按回车 → 界面收到 Enter 且文字已上屏；
 *       3) 组字中按退格 → 界面收不到 Backspace；4) 未组字时按退格 → 界面收到。退出码 0 = 全部通过。 */
#import <Cocoa/Cocoa.h>
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <unistd.h>

extern bool cui_mac_start_accessory;   /* patches/cui-macos-start-accessory.patch：不进 Dock、不激活 */

static int enter_count, backspace_count;

static NSEvent *key_event(unsigned short code, NSString *chars, NSWindow *w) {
    return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0
                        windowNumber:w.windowNumber context:nil characters:chars charactersIgnoringModifiers:chars
                           isARepeat:NO keyCode:code];
}

static void frame(cui_app *app) {
    cui_ctx *ui = cui_app_ui(app);
    if (cui_key_pressed(ui, CUI_KEY_ENTER)) enter_count++;
    if (cui_key_pressed(ui, CUI_KEY_BACKSPACE)) backspace_count++;
}

static bool pump(cui_app *app, int n) {
    for (int i = 0; i < n; i++) {
        cui_request_redraw(cui_app_ui(app));   /* 事件驱动：没有输入时 cui_app_frame 会一直等，探针要连续出帧 */
        if (!cui_app_frame(app)) return false;
        frame(app);
    }
    return true;
}

int main(void) {
    @autoreleasepool {
        alarm(30);   /* 保护：任何原因卡住都在 30 秒后退出 */
        cui_mac_start_accessory = true;
        cui_app *app = cui_app_create(&(cui_app_desc){ .title = "ime-probe", .width = 320, .height = 200, .hidden = true });
        if (!app) { fprintf(stderr, "无法创建窗口\n"); return 2; }
        NSWindow *w = (__bridge NSWindow *)cui_app_native_window(app);
        NSView<NSTextInputClient> *v = (NSView<NSTextInputClient> *)w.contentView;
        pump(app, 3);
        int fails = 0;
        NSString *ret = [NSString stringWithFormat:@"%C", (unichar)'\r'];
        NSString *bs = [NSString stringWithFormat:@"%C", (unichar)0x7f];

        [v setMarkedText:@"ni" selectedRange:NSMakeRange(2, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
        if (![v hasMarkedText]) { puts("FAIL hasMarkedText 应为 YES"); fails++; }
        [v keyDown:key_event(0x24, ret, w)]; frame(app); pump(app, 2);
        printf("1 组字中回车：enter=%d（期望 0）\n", enter_count); if (enter_count != 0) fails++;

        [v keyDown:key_event(0x33, bs, w)]; frame(app); pump(app, 2);
        printf("3 组字中退格：backspace=%d（期望 0）\n", backspace_count); if (backspace_count != 0) fails++;

        [v insertText:@"你" replacementRange:NSMakeRange(NSNotFound, 0)];
        if ([v hasMarkedText]) { puts("FAIL 上屏后 hasMarkedText 应为 NO"); fails++; }
        [v keyDown:key_event(0x24, ret, w)]; frame(app); pump(app, 2);
        printf("2 上屏后回车：enter=%d（期望 1）\n", enter_count); if (enter_count != 1) fails++;

        [v keyDown:key_event(0x33, bs, w)]; frame(app); pump(app, 2);
        printf("4 未组字退格：backspace=%d（期望 1）\n", backspace_count); if (backspace_count != 1) fails++;

        cui_app_destroy(app);
        printf(fails ? "失败 %d 项\n" : "全部通过\n", fails);
        return fails ? 1 : 0;
    }
}
