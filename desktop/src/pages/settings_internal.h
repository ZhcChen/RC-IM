/* 设置弹窗内部（settings.c 框架与首页、settings_pages.c 各本机子页共用的行、分节与提示；022 T050）。 */
#pragma once
#include "pages.h"

/* 设置行（.set-row.dp-row：高 48，有副标题 60；左 22 图标 24，文字从 68 起；右侧值为主色 13） */
typedef struct {
    const char *icon;       /* NULL：没有图标，文字从 22 起 */
    const char *label, *sub, *value;
    bool danger, accent, disabled, chevron;
} set_row_opts;
bool set_row(cui_ctx *ui, const char *id, const set_row_opts *o);
void set_sec(cui_ctx *ui, const char *t);          /* .dp-sec：主色 13/600，上 12 下 6 */
void set_hint(cui_ctx *ui, const char *t);         /* .dp-hint：--text-secondary 13，行高 1.45 */
void set_gap(cui_ctx *ui);                         /* 分组之间 8 高的次背景条 */
bool set_btn(cui_ctx *ui, const char *id, const char *label, const char *icon, int kind, bool disabled);
void set_dbg_put(const char *name, cui_rect r);
const settings_ops *set_ops(void);
const char *set_platform(void);

/* settings_pages.c：各本机子页 */
void set_build_appearance(cui_ctx *ui);
void set_build_chat(cui_ctx *ui);
void set_build_language(cui_ctx *ui);
void set_build_notify(cui_ctx *ui, settings_build_fn server_part);
void set_build_data(cui_ctx *ui);
void set_build_proxy(cui_ctx *ui);
void set_build_about(cui_ctx *ui);
void set_build_logs(cui_ctx *ui);
/* settings_server.c：服务端保存的设置页（022 T050）。SET_NOTIFY_SERVER 嵌在通知页里，SET_PRIVACY / SET_TRANSLATE / SET_PRIVACY_POLICY /
 * SET_PRIVACY_EXC / SET_PRIVACY_PICK 是内置页（来源支持且服务端不是老版本时才有入口）。 */
bool set_server_ok(void);
void set_server_poll(void);                 /* 设置打开时每帧：拉取设置、取走命令结果给提示 */
void set_server_enter(int page);
void set_server_reset(void);
const char *set_server_title(int page);
void set_build_notify_server(cui_ctx *ui);
void set_build_privacy(cui_ctx *ui);
void set_build_privacy_exc(cui_ctx *ui);
void set_build_privacy_pick(cui_ctx *ui);
void set_build_translate(cui_ctx *ui);
void set_build_policy(cui_ctx *ui);
/* settings_account.c：账号页（022 T050 账号部分）；来源支持（bridge_source.account）时内置，替代 page_settings_register 的入口位 */
bool set_acct_ok(void);
bool set_acct_page(int page);
void set_acct_poll(void);
void set_acct_gc(cui_ctx *ui);   /* 每帧：释放不再显示的头像裁剪预览纹理 */
void set_acct_enter(int page);
void set_acct_reset(void);
const char *set_acct_title(int page);
void set_build_account(cui_ctx *ui);
void set_build_profile(cui_ctx *ui);
void set_build_password(cui_ctx *ui);
void set_build_devices(cui_ctx *ui);
void set_build_history(cui_ctx *ui);
void set_build_deactivate(cui_ctx *ui);
void set_build_feedback(cui_ctx *ui);
void set_build_agreement(cui_ctx *ui);
void set_text_paragraphs(cui_ctx *ui, const char *text);   /* settings_server.c */
/* settings_subscription.c（023）：订阅与兑换页；来源支持（bridge_source.subscription）时内置入口 */
bool set_sub_ok(void);
void set_sub_enter(int page);
void set_sub_reset(void);
const char *set_sub_title(void);
void set_build_subscription(cui_ctx *ui);
/* settings_storage.c（022 T050）：存储空间、自动下载；links 是“数据与存储”页底部的两个入口 */
void set_build_storage(cui_ctx *ui);
void set_build_autodl(cui_ctx *ui);
void set_build_storage_links(cui_ctx *ui);
void settings_storage_register(void);
/* 进入子页时的草稿初始化（代理输入、日志天数） */
void set_pages_enter(int page);
void set_pages_reset(void);
void set_pages_text(const char *proxy, const char *log_days);
void set_pages_errors(bool *proxy, bool *days);
/* 当前语言在列表里的显示名（首页“语言”行的值） */
const char *set_lang_value(void);
const char *set_theme_value(void);
