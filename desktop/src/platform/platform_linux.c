/* 平台最小层 Linux 桩（022 T093）：只保证可编译。窗口与位置记忆走公共流程（显示器未知，交给窗口管理器摆放）；
 * 唤醒为空实现（界面按 cui_request_wakeup 轮询）；链接、剪贴板、文件对话框、深浅色都报告“不可用”。 */
#include "platform_internal.h"
#include "wake.h"

void plat_wake(void) {}
long plat_test_wake_posts(void) { return 0; }
void plat__wake_rearm(void) {}
void chatly_wake_init(cui_app *app) { (void)app; }
void chatly_wake(void) {}

void plat_fatal_notice(const char *title, const char *message) { (void)title; (void)message; /* 只有 main 里的 stderr 输出 */ }
int plat_system_dark(void) { return -1; }
int plat__theme_poll(void) { return -1; }
void plat_window_set_dark(cui_app *app, bool dark) { (void)app; (void)dark; }

void plat__attach(cui_app *app) { (void)app; }
void plat__detach(cui_app *app) { (void)app; }
int plat__monitors(plat_monitor *out, int cap) { (void)out; (void)cap; return 0; }
plat_insets plat__frame_insets(cui_app *app) { (void)app; return (plat_insets){ 0, 0, 0, 0 }; }
void plat__set_size(cui_app *app, int width, int height) { cui_app_set_size(app, width, height); }
void plat__show_normal(cui_app *app, bool maximized) {
    /* 窗口在创建时已显示（PLAT_HIDDEN_CREATE 为 0）；最大化交给 CUI X11 后端 */
    if (maximized) cui_app_maximize(app);
}
void plat__show_no_disturb(cui_app *app) { (void)app; }
void plat__before_create(bool no_disturb) { (void)no_disturb; }

bool plat__open_url_native(const char *url) { (void)url; return false; }

void plat_test_use_private_clipboard(bool on) { (void)on; }
char *plat_clipboard_get_text(void) { return 0; }
bool plat_clipboard_set_text(const char *utf8) { (void)utf8; return false; }

bool plat__file_dialog(cui_app *app, bool save, const plat_file_dialog *d, char *out, size_t cap) {
    (void)app; (void)save; (void)d; (void)out; (void)cap;
    return false;
}

int plat__file_dialog_multi(cui_app *app, const plat_file_dialog *d, char ***out) {
    (void)app; (void)d;
    *out = 0;
    return 0;
}

bool plat_reveal_file(const char *path) { (void)path; return false; }
bool plat_open_file(const char *path) { (void)path; return false; }
bool plat_mark_downloaded(const char *path) { (void)path; return true; }
bool plat__folder_dialog(cui_app *app, const char *title, char *out, size_t cap) {
    (void)app; (void)title; (void)out; (void)cap;
    return false;
}
bool plat_launch_installer(const char *path) { (void)path; return false; }
int plat_clipboard_get_files(char ***out) {
    if (out) *out = 0;
    return 0;
}
bool plat_clipboard_has_image(void) { return false; }
bool plat_clipboard_save_image(const char *dest_path) { (void)dest_path; return false; }
bool plat_clipboard_set_files(const char *const *paths, int n) { (void)paths; (void)n; return false; }
bool plat_clipboard_set_image(const char *path) { (void)path; return false; }

void plat_test_post_theme_notification(void) {}
void plat_test_window_info_get(cui_app *app, plat_test_window_info *out) {
    (void)app;
    *out = (plat_test_window_info){ 0 };
}
