/* 验证 patches/cui-macos-start-accessory.patch：无干扰模式在 cui_app_create 时就以 Accessory 启动
 * （不进 Dock、不参与 Cmd-Tab、不被 finishLaunching 激活），而不是先 Regular 再改。
 * 隐藏创建，不显示窗口；退出码 0 = 通过。 */
#import <Cocoa/Cocoa.h>
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>

extern bool cui_mac_start_accessory;

int main(void) {
    @autoreleasepool {
        cui_mac_start_accessory = true;
        cui_app *app = cui_app_create(&(cui_app_desc){ .title = "accessory-probe", .width = 200, .height = 120, .hidden = true });
        if (!app) { fprintf(stderr, "无法创建 CUI 应用\n"); return 2; }
        int fails = 0;
        if (NSApp.activationPolicy != NSApplicationActivationPolicyAccessory) {
            fprintf(stderr, "失败：激活策略 = %ld，期望 Accessory\n", (long)NSApp.activationPolicy);
            fails++;
        }
        cui_app_destroy(app);
        printf("start_accessory_probe：%s\n", fails ? "失败" : "通过");
        return fails ? 1 : 0;
    }
}
