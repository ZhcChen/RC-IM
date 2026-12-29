/* 页面层（022 T087）：主界面 shell（分组栏 + 会话列 + 聊天区 + 资料面板）。
 * 页面只读 bridge 的视图模型、只经 bridge 发命令；这里的 ui_state 只放纯界面状态（选中分组、草稿、面板开关……）。
 * 后续页面（auth、contacts、groups、settings、viewer …）按同样方式加在本目录。只在界面线程使用。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

#include "bridge.h"
#include "router.h"
#include "shell_layout.h"
#include "ui/overlay.h"

enum { F_ALL, F_PRIVATE, F_GROUP, F_UNREAD, F_CUSTOMER, F_ARCHIVE, F_COUNT };
/* 服务端自定义分组：分组栏绘制时按槽位编号 F_CUSTOM0 + 下标；选中后记为 F_CUSTOM + folder_id（按 id，
 * 服务端增删 / 重排分组时选中项不漂到别的分组；T022/T023 复核 L2） */
enum { F_CUSTOM = 99, F_CUSTOM0 = 100 };

/* 有未读打开会话、等服务端页定第一条未读：最多转圈这么久（秒），同 Android 首屏门禁 3 秒 */
#define ANCHOR_WAIT_MAX_S 3.0

typedef struct {
    bridge *b;
    int folder;
    char folder_id[128];  /* folder 为 F_CUSTOM 时选中的自定义分组 id */
    bool info_open;
    int info_tab;
    char search[128];
    bool search_focus;
    bool esc_used;        /* 本帧的 Esc 已被处理（退出多选 / 关 @ 提示 / 取消编辑），别处不再用同一次 Esc（复核 L12） */
    int scroll_req;       /* >0：接下来几帧把消息区滚到底 */
    int unread_from;      /* 本帧“未读消息”分隔位置（消息下标，由 unread_id 每帧换算），-1 没有 */
    char unread_id[257];  /* 打开会话时的首条未读消息 id（翻页往前插入后下标会变，按 id 记；022 T023），空串没有 */
    bool scroll_unread;   /* 打开会话后落在首条未读（而不是底部），用一次 */
    int pending_unread;   /* 打开时时间线还没到：到了之后按这个未读数定分隔位置，0 没有 */
    bool anchor_wait;     /* 有未读、时间线还只是本地缓存：等服务端页再定首条未读（期间不贴底、不上报已读；复核 H1） */
    double anchor_reveal_at; /* anchor_wait 期间到这个时刻之前消息区只转圈（不先闪缓存底部再跳）；过了先显示缓存底部 */
    bool anchor_shown;    /* anchor_wait 超时或预览缓存后已显示底部：服务端页到时仅当用户主动滚离底部才不拉走 */
    bool anchor_user_scrolled; /* anchor_wait 预览缓存期间用户确实通过滚轮 / 拖动滚动条离开了底部 */
    bool need_initial_jump;    /* 切换会话或空时间线首次到达后，等待首次 n > 0 瞬移到底（与 conv_changed 解耦） */
    bool await_latest;    /* 定位窗口里点了“回到最新”：等最新窗口到了再滚到底（复核 M4） */
    /* 024 @ 提及 */
    char land_id[257];    /* 打开会话时落点要跳到的“最早未读 @”消息 id；空串没有。跳转失败（BRIDGE_OP_JUMP 失败）时回落到第一条未读 */
    int land_unread;      /* 打开前的未读数（回落到第一条未读时用） */
    char mention_after[257]; /* 会话内“@”按钮上一次跳到的消息 id（逐条往后；换会话清空） */
    char hl_id[257];      /* 刚跳到的消息（@、引用、置顶、搜索等，短暂高亮），空串没有 */
    double hl_until;
    bool jump_hl;         /* 当前这次跳转到位后高亮 */
    int unseen;           /* 不在最新处时新到的别人消息条数（“回到最新”按钮上的数字） */
    char visible_id[257]; /* 视口内最新一条服务端消息 id（015 已读上报），空串没有 */
    char toast[192];
    double toast_until;
    double now;
    router *rt;           /* 路由与登录状态（022 T020/T021）；演示模式下也有（固定主界面） */
    const char *app_version; /* 当前版本号（强制升级页显示），非 NULL */
    shell_layout lay;     /* 本帧外壳列宽（按窗口宽度收放） */
    bool at_latest;       /* 消息区视口含最新一条（已读上报条件） */
} ui_state;

extern ui_state g_ui;

/* shell.c */
void ui_toast(const char *t);
void page_shell(cui_ctx *ui);
void pages_schedule_wakeup(cui_ctx *ui);
void pages_set_dark(cui_ctx *ui, bool dark);
/* 进入会话：保存 / 换输入框草稿、计算未读分隔与落点、通知 bridge */
void page_open_chat(const char *room_id);
/* 全局搜索（022 T036，search_global.c）：query 为会话列表搜索框的内容；列表底部“查看全部”入口；弹窗每帧构建；无头场景取控件位置
 * （input / go / more / retry / footer / chat<k> / contact<k> / msg<k>） */
void gsearch_open(const char *query);
bool gsearch_is_open(void);
void gsearch_close(void);
bool gsearch_debug_has_ci(const char *h, const char *q);
void gsearch_build(cui_ctx *ui);
void gsearch_list_footer(cui_ctx *ui, const char *query);
bool gsearch_debug_rect(const char *what, cui_rect *out);
void gsearch_set_query(const char *q);
/* 打开与该用户的私聊（没有就新建后打开；好友页的流程，全局搜索的联系人结果用） */
void page_friends_message_user(const char *user_id);
/* 当前会话的时间线在打开之后才到（bridge_timeline_arrived）：定未读分隔与落点 */
void page_timeline_arrived(void);

/* rail.c：分组栏；底部“设置”打开应用菜单（主题、主色、语言、网络诊断、退出登录） */
void page_rail(cui_ctx *ui);
/* 应用菜单与退出确认的结果分发（app_frame 每帧调用一次） */
void rail_take_results(cui_ctx *ui);

/* auth.c：登录、注册、扫码登录整窗页（022 T021） */
void page_auth(cui_ctx *ui);
/* 登录 / 注册 / 扫码页内容所在的 id 作用域（随 route_gen 变化；无头场景按它取控件矩形） */
void auth_page_scope(const router *r, char *out, size_t cap);
/* auth.c：二维码在 260 白底里的模块边长与四周留白（静区 4 个模块）；n 为每边模块数（无头场景按它取像素） */
void auth_qr_geometry(int n, float *inset, float *cell);
/* auth.c：整窗页顶栏（品牌、语言、深浅色、网络诊断），登录页与强制升级页共用 */
void page_full_top(cui_ctx *ui);
/* system.c：强制升级页、网络诊断弹窗、退出中提示 */
void page_upgrade(cui_ctx *ui);
void page_netdiag(cui_ctx *ui);
void page_signing_out(cui_ctx *ui);
/* 应用菜单标签（overlay tag），auth.c / rail.c / system.c 共用 */
enum { TAG_APP_MENU = 100, TAG_LANG_MENU = 101, TAG_HISTORY_MENU = 102, TAG_LOGOUT_CONFIRM = 103, TAG_TERMS = 104,
       TAG_RESET_INFO = 105 };
/* 语言菜单条目（id：0 = 跟随系统，1 + UI_LANG_*），当前选择打勾；返回条目数（cap 至少 UI_LANG_COUNT + 1） */
int app_lang_menu(ov_item *items, int cap);
/* 菜单 id → 偏好里的语言标签（"" 跟随系统、"zh-Hans" …） */
const char *app_lang_tag(int id);
/* 西语固定版没有语言切换 */
bool app_lang_switchable(void);

/* chat_list.c */
bool chat_list_folder_match(int f, const vm_chat *c);
int chat_list_folder_badge(int f);
/* 分组名（内置分组走多语言键，自定义分组为服务端名称）；f 不存在时为 NULL */
const char *chat_list_folder_name(int f);
/* 选中分组（内置编号或绘制时的槽位编号 F_CUSTOM0 + 下标）与是否为当前选中 */
void chat_list_select_folder(int f);
bool chat_list_folder_active(int f);
void page_chat_list(cui_ctx *ui);
/* 会话右键菜单的结果分发（app_frame 每帧调用一次） */
void chat_list_take_results(void);
/* 删除聊天确认框（022 T030）：只删自己这边，或 leave_group 时退出群并删除；确认后 bridge_chat_delete */
void chat_list_confirm_delete(const vm_chat *c, bool leave_group);
void chat_list_open_mute_menu(const vm_chat *c, float x, float y);   /* 静音时长菜单（22 T-mute）；结果由 chat_list_take_results 处理 */
/* 对方已注销的提示文案（会话页横幅、输入区；chat.c） */
const char *peer_account_deleted_text(void);
/* FR-027：当前会话不能发的原因（E2EE / 运行模式未知），能发为 NULL */
const char *cp_send_block_text(void);
/* 无头场景用：FR-027 提示条（retry：带“重试”）与发送按钮的位置 */
bool chat_debug_send_bar(cui_rect *out, bool *retry);
bool chat_debug_send_btn(cui_rect *out);
bool chat_debug_linkbar(cui_rect *x_btn, char *title, size_t cap);   /* 输入栏链接预览条（022 T035） */
/* 无头场景用：会话内搜索弹窗里的位置（input / more / retry / row0..）与直接设搜索词（022 T035） */
bool chat_debug_search_rect(const char *what, cui_rect *out);
void page_chat_search_set(const char *query);
/* 无头场景 / 单测：发起投票弹窗里的位置（question add submit opt0 del0 multi single）、直接填表单（mode：-1 不改）、选项个数 */
bool chat_debug_poll_rect(const char *what, cui_rect *out);
void page_chat_poll_set(const char *question, const char *const *options, int n, int mode);
int page_chat_poll_options(void);
bool chat_debug_poll_opt(const char *id, int k, cui_rect *out);
enum { TAG_CHAT_MENU = 110, TAG_MSG_MENU = 111 };

/* 附件（022 T032 / T094）用到的平台能力：默认转平台层（文件对话框、在文件夹中显示、文件 / 图片剪贴板、数据目录、路径类别）；
 * 无头场景与单测换成替身（不弹系统对话框、不碰系统剪贴板与真实目录）。传 NULL 恢复默认 */
typedef struct chat_file_ops {
    int (*open_multi)(bool media, char ***out);   /* 选文件（多选；media 时只列图片与视频）：个数，0 取消，-1 打不开 */
    void (*paths_free)(char **paths, int n);
    bool (*save_as)(const char *name, char *out, size_t cap);   /* 另存为对话框：确认时写路径 */
    bool (*reveal)(const char *path);
    int (*clip_files)(char ***out);
    bool (*clip_has_image)(void);
    bool (*clip_save_image)(const char *dest);
    bool (*clip_set_files)(const char *const *paths, int n);
    bool (*clip_set_image)(const char *path);
    bool (*data_dir)(char *out, size_t cap);
    int (*file_kind)(const char *path, int64_t *size);   /* PLAT_FILE_*（platform.h） */
    bool (*open)(const char *path);   /* 用系统默认程序打开（NULL 视为不支持） */
    bool (*mark)(const char *path);   /* 给下载的文件打来源标记（隔离属性 / Zone.Identifier；NULL 不打） */
} chat_file_ops;
void page_chat_set_file_ops(const chat_file_ops *ops);
const chat_file_ops *page_chat_file_ops(void);   /* 当前生效的一套（好友页举报截图复用） */
/* 待发送托盘（无头场景 / 单测）：是否打开、条数、第 i 个路径、是否发原图；直接设正文 */
bool page_chat_tray_open(void);
int page_chat_tray_count(void);
const char *page_chat_tray_path(int i);
bool page_chat_tray_original(void);
void page_chat_tray_set_text(const char *text);
/* 托盘里的位置：send / cancel / add / original / remove<i> */
bool chat_debug_tray_rect(const char *what, cui_rect *out);
/* 拖放覆盖层两块区域（0 以图片发送，1 以文件发送）在窗口里的位置；覆盖层没显示时为假 */
bool chat_debug_drop_zone(int zone, cui_rect *out);

/* chat.c */
const char *chat_status(const vm_chat *c, bool *accent);
/* 正在输入的文案（D14）：私聊“正在输入…”，群聊“<名字> 正在输入…”（最多 2 个名字，超出 +N；名字解析不到时退回无名文案）；
 * 会话头部副标题与会话列表行共用。静态缓冲，下一次调用前有效 */
const char *chat_typing_text(const vm_chat *c);
void page_chat(cui_ctx *ui);
/* 输入框（T091 编辑器，草稿在这里而不在 ui_state）与消息文字选择回到初始状态；app_init 调用 */
void page_chat_reset(void);
/* 启动时清附件临时目录：超过 7 天的文件（粘贴的图片可能被失败的待发行引用），旧版 attach-copy / attach-paste 整个删掉
 * （022 T032 复核 M2 / 修复轮 L4） */
void page_chat_prune_temp(void);
/* 输入框当前正文（无头场景断言用） */
const char *page_chat_draft(void);
/* @ 候选（D13，无头场景断言用）：个数、选中下标、第 i 项插入的记号（含 @）、候选框与第 i 行的窗口矩形；没有为 0 / 空串 */
int page_chat_mention_count(void);
int page_chat_mention_selected(void);
const char *page_chat_mention_token(int i);
bool page_chat_mention_row_rect(int i, cui_rect *out);
/* 正在编辑的消息 id（没有为空串）与编辑是否在途（无头场景、单测断言用；022 T030） */
const char *page_chat_editing(void);
bool page_chat_edit_busy(void);
const char *page_chat_edit_preview(void);   /* 编辑条预览（原文首行）；不在编辑为空串 */
/* 换会话：旧会话防抖中的草稿立即写进核心，载入新会话的草稿（022 T022 / T030） */
void page_chat_switch(const char *from_room, const char *to_room);
/* 消息右键菜单的结果分发（重发 / 丢弃）；app_frame 每帧调用一次 */
void chat_take_results(void);
/* 正在看的会话被删除 / 退群后复位会话页状态并清草稿（chat_take_results 调用；无头场景也可直接调用） */
void chat_room_gone(const char *room);
/* 无头场景（cui_shot）用：上一帧消息行 / 重发圆圈、顶部翻页行（"older"）、回到最新按钮（"down"）的窗口坐标，消息列表滚动偏移 */
bool chat_debug_msg_rect(const char *id, cui_rect *row, cui_rect *retry);
bool chat_debug_rect(const char *what, cui_rect *out);
bool chat_debug_mention_pt(const char *id, int k, cui_vec2 *out);   /* 024：消息里第 k 个可点 @名字 的屏幕坐标 */
float chat_debug_scroll_y(void);
float chat_debug_scroll_ty(void);   /* 滚动目标（平滑滚动时 y 向它靠近） */
bool chat_debug_scroll_state_clean(void);
/* 多选（022 T030）：对所选撤回 / 删除的确认框（满足条件才打开）；多选头部按钮上一帧的窗口坐标
 * （0 关闭、1 撤回、2 删除、3 取消；不显示时返回 false） */
void chat_open_sel_confirm(bool recall);
bool chat_debug_selhead_btn(int i, cui_rect *out);
/* 022 T031：回应选择 / 置顶列表 / 已读详情 / 收藏列表弹窗（app_frame 在主界面每帧调用）；
 * 打开收藏列表（应用菜单）；弹窗是否打开（0 回应 1 置顶 2 已读 3 收藏）；已读详情切页签（0 已读 1 未读）；
 * 正在跳转的消息 id（没有为空串）；无头场景用的回应胶囊（i = -1 为添加按钮）与选择器第 i 格坐标 */
void page_chat_modals(cui_ctx *ui);
/* 022 T034 贴纸包（测试与截图用）：第 i 个可见贴纸格所属的包（recent 的包也给）、包栏位置（add / strip<i>）、贴纸页签滚动偏移；
 * 管理弹窗：是否打开、当前页签（0 我的 1 商店）、控件位置（seg / search / retry / empty_btn / row:<id> / btn:<id>）、直接打开 */
bool chat_debug_sticker_pack(int i, const char **pack);
bool chat_debug_sticker_footer(const char *what, cui_rect *out);
float page_chat_sticker_scroll(void);
bool page_chat_stkmgr_open(void);
int page_chat_stkmgr_tab(void);
bool chat_debug_stkmgr_rect(const char *what, cui_rect *out);
/* 022 T095 语音与视频（测试与截图用）：录音条位置（0 删除、1 发送、2 整条；不在录返回 false）、是否在录 / 按住录、
 * 某条语音是否在等下载后播放、清空播放与录音状态 */
bool chat_debug_rec_rect(int which, cui_rect *out);
bool page_chat_rec_active(void);
bool page_chat_rec_holding(void);
bool page_chat_voice_pending(const char *id);
void page_chat_media_reset(void);
/* 022 T033 图片查看器（无头场景 / 单测）：是否打开、当前消息 id、状态、缩放百分比、相册位置（*n 为张数）、平移偏移、
 * 正在要的原图 key（没有为空串）；控件位置：zoom_out / zoom_pct / zoom_in / save / copy / reveal / close / prev / next /
 * stage / image / thumb<相册下标> */
enum { VIEWER_CLOSED = 0, VIEWER_LOADING = 1, VIEWER_ORIGINAL = 2, VIEWER_FAILED = 3, VIEWER_VIDEO = 4, VIEWER_MISSING = 5 };
bool page_chat_viewer_open(void);
bool page_chat_open_viewer(const char *id);
const char *page_chat_viewer_msg(void);
int page_chat_viewer_state(void);
int page_chat_viewer_percent(void);
int page_chat_viewer_index(int *n);
void page_chat_viewer_pan(float *px, float *py);
const char *page_chat_viewer_pending(void);
bool chat_debug_viewer_rect(const char *what, cui_rect *out);
/* 022 T034 表情面板：是否打开、当前页签（0 表情 1 贴纸）、“最近使用”格数；位置：panel / tab0 / tab1 / body / anchor；
 * 表情格（utf8 为 NULL 按下标）、贴纸格（item 为贴纸 id） */
bool page_chat_emoji_open(void);
int page_chat_emoji_tab(void);
int page_chat_emoji_recent_cells(void);
bool chat_debug_emoji_rect(const char *what, cui_rect *out);
bool chat_debug_emoji_cell(const char *utf8, int i, bool recent, cui_rect *out);
bool chat_debug_sticker_cell(int i, cui_rect *out, const char **item);
bool chat_debug_sticker_off(int i);   /* 第 i 个贴纸是别的会话的（置灰不可发） */
void chat_open_favorites(void);
bool page_chat_modal_open(int which);
/* 行高缓存自检（022 T024，无头场景用）：缓存里的行高与当场重排不一致的行数，-1 缓存无效 */
int page_chat_debug_height_drift(cui_ctx *ui);
void page_chat_reads_tab(int tab);
const char *page_chat_jump_target(void);
void page_chat_jump(const char *id);
/* 024：跳到某条 @ 本人的消息并高亮；不发请求就知道失败（会话没打开、不可用）返回 false，不提示 */
bool page_chat_jump_mention(const char *id);
void page_land_fallback(void);   /* 024：落点（最早未读 @）定位失败：回落到第一条未读（或贴底） */   /* 跳到当前会话的某条消息（资料面板共享媒体、置顶、收藏用） */
bool chat_debug_react_rect(const char *id, int i, cui_rect *out);
bool chat_debug_picker_cell(int i, cui_rect *out);
/* 022 T030：引用回复与转发。当前引用的消息 id 与摘要（没有为空串）；开始引用；打开转发（单条 / 多选所选）；
 * 无头场景：转发弹窗里的位置（send / note / search / chip<k> / row:<room_id>）、设搜索词与附言、已选目标数；
 * 消息的引用块（which 0）/ 悬停回复按钮（which 1）位置 */
const char *page_chat_quote(void);
const char *page_chat_quote_preview(void);
void page_chat_start_quote(const char *id);
void page_chat_open_forward(const char *id);
void chat_open_forward_sel(void);
bool chat_debug_fwd_rect(const char *what, cui_rect *out);
void page_chat_forward_set(const char *query, const char *note);
int page_chat_forward_targets(void);
bool chat_debug_msg_part(const char *id, int which, cui_rect *out);
bool chat_debug_album_tile(const char *id, int k, cui_rect *out);   /* 相册消息第 k 格（022 B4） */

/* info_panel.c */
void page_info_panel(cui_ctx *ui);
/* 无头场景（022 T025）：上一帧资料面板内容区、快捷按钮与第 i 个资料行的窗口坐标；当前会话的资料行文字（返回行数） */
bool info_debug_body_rect(cui_rect *out);
cui_rect info_debug_quick_btn(int i);
cui_rect info_debug_row_rect(int i);
cui_rect info_debug_member_rect(int i);   /* 群成员行（第 i 个）；没有返回宽度 0 */
int info_debug_rows(const char **titles, const char **subs, int cap);
/* 资料面板下半部分（022 T031）：0 成员段、1 共享媒体页签行、2 页签内容、3 底部状态行（加载中 / 加载更多 / 重试） */
bool info_debug_section(int which, cui_rect *out);
int info_debug_thumb_reqs(void);   /* 上一帧请求缩略图的共享媒体格子数 */

/* settings.c / settings_pages.c（022 T050 本机部分、T053）：设置弹窗（分组导航 + 子页返回栈）。入口：分组栏“设置”菜单第一项。
 * 本机页：外观、聊天设置、语言、通知与声音（本机部分）、数据与存储、代理设置、关于（检查 / 下载 / 安装更新）、诊断日志。
 * 依赖服务端的页（资料、账号、改密码、登录记录、注销、隐私、设备、反馈、通知的服务端部分）由另外的代理实现：
 * 用 page_settings_register 登记构建函数后首页才显示对应入口（没登记的不显示）；NOTIFY_SERVER 嵌在“通知与声音”本机部分之上。 */
enum {
    SET_NONE = 0, SET_HOME, SET_APPEARANCE, SET_CHAT, SET_LANGUAGE, SET_NOTIFY, SET_DATA, SET_PROXY, SET_ABOUT, SET_LOGS,
    /* 入口位（page_settings_register） */
    SET_PROFILE, SET_ACCOUNT, SET_PASSWORD, SET_HISTORY, SET_DEACTIVATE, SET_PRIVACY, SET_DEVICES, SET_FEEDBACK, SET_NOTIFY_SERVER,
    /* 服务端用户设置的内置页（022 T050，settings_server.c）：翻译、隐私政策、例外名单与选人 */
    SET_TRANSLATE, SET_PRIVACY_POLICY, SET_PRIVACY_EXC, SET_PRIVACY_PICK, SET_AGREEMENT,
    SET_STORAGE, SET_AUTODL,   /* 022 T050：settings_storage.c 自己登记（settings_storage_register） */
    SET_SUBSCRIPTION,          /* 023：settings_subscription.c（来源 bridge_source.subscription 支持时才有入口） */
    SET_PAGE_COUNT
};
typedef void (*settings_build_fn)(cui_ctx *ui);
/* 登记入口位的页：title 为文案键（ui_msg_id），build 在设置弹窗的滚动区里构建内容（宽 420，用 CUI 组件）；NULL 取消登记 */
void page_settings_register(int page, int title, settings_build_fn build);
bool page_settings_registered(int page);
void page_settings_open(int page);     /* 打开设置（page 不是 SET_HOME 时返回栈为 首页 → page） */
void page_settings_push(int page);     /* 进入子页（设置已打开时） */
void page_settings_back(void);         /* 回上一级；在首页时关闭 */
void page_settings_close(void);
int page_settings_page(void);          /* 当前页，没打开为 SET_NONE */
void page_settings_reset(void);        /* 换账号 / 退出：关闭并丢掉草稿 */
void page_settings(cui_ctx *ui);       /* 主界面每帧调用（网络诊断弹窗打开时让位） */
/* 平台能力（文件夹 / 保存对话框、在访达中显示、启动安装程序、导出日志）：默认转平台层与核心；无头场景与单测换成替身，NULL 恢复默认 */
typedef struct settings_ops {
    bool (*pick_folder)(const char *title, char *out, size_t cap);
    bool (*save_file)(const char *default_name, char *out, size_t cap);
    bool (*reveal)(const char *path);
    bool (*launch_installer)(const char *path);
    int (*log_export)(const char *zip_path, int days);
    const char *platform;   /* NULL = 当前编译平台（bset_platform） */
    bool (*pick_image)(const char *title, char *out, size_t cap);   /* 选图片（头像、反馈截图）；NULL 用平台层打开对话框 */
    /* 头像裁剪：把 src 里以 (cx, cy)（占宽高比例）为中心、边长占短边 side 比例的正方形写成上传用的图片，路径放进 out；
     * NULL 用核心 cc_image_crop_square（写到应用数据目录的 avatar-crop.jpg） */
    bool (*crop_avatar)(const char *src, double cx, double cy, double side, char *out, size_t cap);
} settings_ops;
void page_settings_set_ops(const settings_ops *ops);
/* 安装已下载的更新（关于页与强制升级页共用；022 T053）：macOS / Linux 在访达 / 文件管理器中显示安装包；Windows 启动安装程序后
 * 退出应用；不支持的包或失败时提示 */
void page_settings_install_update(const char *path);
const char *page_settings_platform(void);   /* 当前生效的平台名（settings_ops.platform 或编译平台） */
/* 无头场景：设代理草稿与日志天数输入（NULL 不改）；上一帧控件矩形（row:<页名> / btn:* / theme<i> / accent<i> / …） */
void page_settings_set_text(const char *proxy, const char *log_days);
void page_settings_debug_errors(bool *proxy, bool *log_days);   /* 测试用：代理地址 / 日志天数是否显示字段错误 */
bool settings_debug_rect(const char *name, cui_rect *out);
bool page_settings_debug_crop_tex(void);   /* 测试用：头像裁剪预览纹理是否还在 */

/* friends.c（022 T040）：联系人、添加好友、好友申请、黑名单、我的二维码、用户资料、举报（一次只开一个弹窗）。
 * page_friends 在主界面每帧调用（拉好友与申请、分发结果、画当前弹窗）；page_friends_menu 是分组栏左上角菜单。 */
enum { FR_SCR_NONE, FR_SCR_CONTACTS, FR_SCR_ADD, FR_SCR_REQUESTS, FR_SCR_BLOCKED, FR_SCR_QR, FR_SCR_PROFILE, FR_SCR_REPORT };
void page_friends(cui_ctx *ui);
void page_friends_reset(void);
void page_friends_menu(cui_rect anchor);
void page_friends_open(int screen);
int page_friends_screen(void);
bool page_friends_open_profile(const char *user_id);
/* 群成员资料入口（不要求是好友）；can_add 为 false 时资料页不显示“加好友” */
bool page_friends_open_member(const char *user_id, const char *name, const char *username, bool can_add, bool can_message);   /* 不要求好友；can_message：非好友资料卡也显示“发消息”（群权限允许） */
enum { FR_ACT_REPORT = 1, FR_ACT_DELETE, FR_ACT_REMARK };   /* FR_ACT_REMARK：打开好友资料页改备注（只对好友） */
/* 会话资料面板（私聊）入口：FR_ACT_REPORT 进举报页（不要求是好友，name 为不是好友时的显示名）；
 * FR_ACT_DELETE 打开资料页并弹删除二次确认（只对好友）。不支持好友或条件不满足返回 false */
bool page_friends_profile_action(const char *user_id, const char *name, int act);
/* 群资料面板入口：举报群聊（进举报页；举报完成后关闭） */
bool page_friends_report_room(const char *room_id, const char *name);
/* 举报截图选择（无头场景 / 单测换成替身；NULL 恢复为 chat_file_ops 的选文件） */
void page_friends_set_picker(int (*pick)(char ***out), void (*free_fn)(char **p, int n));
/* 无头场景：设输入框（NULL 不改）、举报原因下标与是否附带最近消息、已选截图数、上一帧控件矩形
 * （act:* / row:<uid> / res:<uid> / add:<uid> / req:<rid> / acc:<rid> / rej:<rid> / wd:<rid> / unb:<uid> / fr-* …） */
void page_friends_set_text(const char *contacts_q, const char *add_kw, const char *add_msg, const char *remark, const char *report_detail);
void page_friends_report_set(int reason, bool recent);
/* 无头场景：举报截图逐张核对用的文件类型函数（同 chat_file_ops.file_kind；NULL 恢复，替身选择器时不核对） */
void page_friends_set_shot_kind(int (*fn)(const char *path, int64_t *size));
/* 发消息后正在等私聊出现 */
bool page_friends_waiting_chat(void);
int page_friends_report_shots(void);
bool friends_debug_rect(const char *name, cui_rect *out);

/* groups.c（022 T041）：群聊目录（我的群聊 / 群邀请 / 加入群聊）、发起群聊、群管理（资料、公告、群规、成员、添加成员 / 邀请、
 * 邀请链接、入群审核、操作日志、群权限、转让）；一次只开一个弹窗，带返回栈。群管理只对当前打开的群会话。
 * page_groups 在主界面每帧调用（分发结果、处理“本人已不在某群”、画当前弹窗）。 */
enum { GR_SCR_NONE, GR_SCR_DIR, GR_SCR_CREATE, GR_SCR_MANAGE, GR_SCR_EDIT, GR_SCR_ANN, GR_SCR_RULES, GR_SCR_RULE_EDIT, GR_SCR_MEMBERS,
       GR_SCR_ADD, GR_SCR_LINKS, GR_SCR_REQS, GR_SCR_LOGS, GR_SCR_PERMS, GR_SCR_TRANSFER,
       GR_SCR_BANS };
void page_groups(cui_ctx *ui);
/* folders.c：自定义会话分组管理（列表 / 新建 / 编辑 / 删除 / 排序 / 选择会话），弹窗；页面每帧调用 page_folders */
void page_folders(cui_ctx *ui);
void page_folders_reset(void);
void page_folders_open(void);                  /* 分组列表；来源不支持分组管理时不开 */
bool page_folders_edit(const char *folder_id); /* 直接编辑某个自定义分组；找不到 / 不支持返回 false */
int page_folders_screen(void);                 /* 0 无、1 列表、2 编辑、3 选指定会话、4 选排除会话 */
enum { TAG_RAIL_FOLDER = 152 };
/* qr.c：二维码绘制、保存为 PNG（另存为对话框走 page_chat_file_ops，测试可替换）与群二维码弹窗 */
void page_qrcode_draw_code(cui_ctx *ui, cui_rect b, const uint8_t *mods, int n);   /* 白底圆角卡 + 模块 + 中心标志 */
bool page_qrcode_save_image(const char *text, const char *default_name);          /* 取消不提示；成功 / 失败给提示条；返回是否写入 */
void page_qrcode_show(const char *title, const char *name, const char *text, const char *hint);
void page_qrcode(cui_ctx *ui);
void page_qrcode_reset(void);
bool page_qrcode_is_open(void);
bool page_qrcode_debug_save_rect(cui_rect *out);   /* 无头场景用 */
void page_groups_reset(void);
bool page_groups_open_invite(const char *url);              /* 消息里的群邀请链接：打开“加入群聊”页并预览（不支持群管理 / 链接无效返回 false） */
void page_groups_open(int screen);                        /* 只用于 DIR / CREATE；不支持群管理时不开 */
bool page_groups_manage(const char *room_id, int screen); /* 先打开该群会话；不在会话列表里返回 false */
int page_groups_screen(void);
const char *page_groups_room(void);
enum { GR_ACT_MANAGE = 1, GR_ACT_LEAVE, GR_ACT_DISSOLVE };
/* 资料面板（群）入口：管理、退出（群主改为提示先转让或解散）、解散（都带确认）。不是群或不支持返回 false */
bool page_groups_info_action(const char *room_id, int act);
/* 群里点某个成员（资料面板成员行、消息发送者）：在 anchor 旁弹成员菜单；role_hint 为成员表里找不到时的角色（BRIDGE_ROLE_*） */
bool page_groups_member_menu(const char *room_id, const char *user_id, const char *name, const char *username, int role_hint, cui_rect anchor);
/* 无头场景：设输入框、页签（-1 不改）、链接设置下标、已选人数、换头像选择器、上一帧控件矩形
 * （act:* / grp:<room> / inv*:<id> / pk:<uid> / mb:<uid> / rule*:<id> / lk*:<id> / rq*:<id> / log:<id> / perm:* / gr-* …） */
enum { GT_DQ, GT_JOIN, GT_CNAME, GT_CDESC, GT_CQ, GT_ENAME, GT_EDESC, GT_ANN, GT_RTITLE, GT_RCONTENT, GT_MQ, GT_AMSG };
void page_groups_set_text(int which, const char *text);
void page_groups_set_tab(int dir_tab, int req_tab);
void page_groups_link_set(int expiry_index, int limit_index, bool review);
int page_groups_picked(void);
void page_groups_set_avatar_picker(bool (*fn)(char *out, size_t cap));
bool groups_debug_rect(const char *name, cui_rect *out);

/* 会话内搜索跳转后正文要高亮的搜索词（离开该会话、重新搜索或没有时为 NULL；chat_tools.c） */
const char *cp_search_highlight(void);
