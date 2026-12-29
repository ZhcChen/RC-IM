/* 会话页内部头：chat*.c 共用的状态、常量、绘制数据与跨文件内部函数（外壳只用 pages.h）。
 * 文件划分：chat.c 头部 / 多选头部 / 置顶条、换会话与结果分发、消息列表与输入栏的整页构建（page_chat）；
 * chat_composer.c 输入框、草稿、编辑消息、引用条、@ 提示、粘贴；chat_menu.c 消息右键菜单、撤回 / 删除确认、回应与跳转入口；
 * chat_attach.c 附件（平台能力表、待发送托盘、气泡动作、拖入覆盖层）；chat_forward.c 转发目标弹窗；
 * chat_modals.c 回应选择、置顶列表、已读详情、收藏列表与弹窗总入口 page_chat_modals。 */
#ifndef CHATLY_PAGES_CHAT_INTERNAL_H
#define CHATLY_PAGES_CHAT_INTERNAL_H

#include "message.h"
#include "bridge_tools.h"
#include "pages.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/assets.h"
#include "ui/open_policy.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/editor_view.h"
#include "ui/icon.h"
#include "ui/selectable.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { cui_vec2 mouse; bool hovered; } hover_data;

/* ---- 跨文件共用的宏与类型 ---- */
#define COMPOSER_MAX 16384   /* 正文字节上限 */
#define COMPOSER_LINES 8     /* 最多显示 8 行，再多在框内滚动（desktop-flutter maxLines: 8） */
/* 草稿（022 T030）：以核心为准。打开会话时读出并记下账号代次；输入停顿 DRAFT_DEBOUNCE 秒、失焦、换会话、发送后写回
 * （bridge_draft_put，代次不符时核心拒绝、丢弃不重试）。编辑旧消息的正文不算草稿 */
#define DRAFT_DEBOUNCE 0.3
/* ---- 消息右键菜单：发送失败 / 不确定的待发行可重发或丢弃（022 T023）；多选、撤回、仅自己删除（022 T030，
 * 规则同 iOS V4MessageMenuBuilder：已删除的占位与保留原文的行只能删除；撤回与删除先确认） ---- */
enum { MM_RETRY = 1, MM_DISCARD = 2, MM_SELECT = 3, MM_RECALL = 4, MM_DELETE = 5, MM_EDIT = 6,
       /* 022 T031 */
       MM_REACT = 7, MM_PIN = 8, MM_UNPIN = 9, MM_FAV = 10, MM_UNFAV = 11, MM_READS = 12,
       /* 022 T030 */
       MM_REPLY = 13, MM_FORWARD = 14,
       /* 022 T032 */
       MM_POLL_REVOKE = 22, MM_POLL_CLOSE = 23, MM_TRANSLATE = 24, MM_TRANSLATE_REDO = 25, MM_TRANSLATE_HIDE = 26, MM_COPY_TEXT = 27,
       MM_UP_CANCEL = 15, MM_DOWNLOAD = 16, MM_DL_CANCEL = 17, MM_SAVE_AS = 18, MM_REVEAL = 19, MM_COPY_FILE = 20, MM_COPY_IMAGE = 21 };
#define TAG_ATTACH_MENU 119
#define TAG_RECALL_CONFIRM 115
#define TAG_HIDE_CONFIRM 116
#define TAG_SEL_RECALL_CONFIRM 117
#define TAG_SEL_HIDE_CONFIRM 118
/* 编辑条（设计稿 .dk-bar）：编辑图标、强调色竖线、“正在编辑消息” + 原文首行、关闭（= Esc） */
typedef struct { const char *preview, *icon, *title; float wrap_w; cui_vec2 mouse; bool hovered; } editbar_data;   /* 编辑条 / 引用条 */
/* @ 候选画布数据（D13）：n 条候选，选中项在 cp_mention_sel */
typedef struct { int n; float wrap_w; } mention_data;
#define CP_MENTION_ROWS 6
#define CP_MENTION_ROW_H 44.0f
#define BRIDGE_MENTION_TOKEN_CAP 134
/* 022 T031 弹窗里的位置（无头场景用）：置顶列表第一行与它的取消置顶按钮、收藏列表第一行、“加载更多”、已读详情页签 */
enum { DM_PIN0, DM_PIN0_UNPIN, DM_FAV0, DM_FAVS_MORE, DM_READS_TABS, DM_FAVLAST, DM_COUNT };

/* ---- 跨文件共用的状态 ---- */
extern ed_view cp_composer;
extern bool cp_composer_ready;
extern char cp_editing_id[257];
extern cc_req cp_edit_req;
extern bool cp_want_focus;
extern char *cp_edit_src;
extern char cp_ebprev[CC_VIEW_DRAFT_PREVIEW + 1];
extern int cp_mention_dismissed;
extern char cp_draft_room[257];
extern uint64_t cp_draft_epoch;
extern bool cp_composer_had_focus;
extern char cp_quote_id[257], cp_quote_room[257];
extern char cp_quote_title[192];
extern char cp_quote_prev[256];
extern bool cp_react_open;
extern char cp_react_msg[257], cp_react_room[257];
extern bool cp_pins_open;
extern char cp_pins_room[257];
extern int cp_pin_cur;
extern bool cp_reads_open;
extern int cp_reads_tab;
extern char cp_reads_room[257];
extern bool cp_favs_open;
extern char cp_jump_id[257];
extern char cp_jump_room[257];
extern bool cp_fwd_open;
extern char cp_copy_key[257];
extern cui_rect cp_msgs_area;
extern bool cp_msgs_focus;
extern char cp_menu_msg[257], cp_menu_room[257];
extern const chat_file_ops *cp_fops;
extern cui_rect cp_dbg_mod[DM_COUNT];

/* ---- 跨文件共用的内部函数 ---- */
void cp_quote_clear(void);
void cp_composer_load_draft(const char *room);
char *cp_plain_dup(const char *s);
void cp_clear_editing(void);
void cp_end_edit(void);
void cp_cancel_edit(void);
bool cp_start_edit(const vm_msg *m);
void cp_edit_recheck(bool notify);
void cp_edit_watch(void);
void cp_fwd_close(void);
void cp_open_msg_menu(const vm_msg *m, float x, float y);
void cp_leave_edit_of(const char *id);
const vm_msg *cp_current_msg(const char *id);
void cp_confirm_recall(int tag, bool others, int count);
void cp_confirm_hide(int tag);
void cp_viewer_close_if(const char *id);   /* 查看器正在看这条时关闭（删除成功后） */
bool cp_confirm_still_valid(void);
bool cp_same_room(const char *room);
void cp_remember_room(char *dst, size_t cap);
void cp_open_react_picker(const vm_msg *m);
void cp_toggle_react(const char *msg_id, const char *key);
void cp_jump_to(const char *id);
void cp_jump_to_plain(const char *id);
void cp_msg_brief(const vm_msg *m, char *out, size_t cap);
void cp_start_quote(const vm_msg *m);
void cp_open_forward(const char *const *ids, int n, bool from_sel);
void cp_tray_close(void);
int cp_tray_add(const char *const *paths, int n, bool fresh_original);
void cp_pick_files(bool media);
void cp_att_copy_path(const char *path, bool image);
void cp_att_menu_action(const vm_msg *m, int id);
void cp_att_open(const vm_msg *m);   /* 文件气泡点击：直接打开，可执行 / 脚本类改为在文件夹中显示并提示 */
void cp_att_fill(mlay_t *L);
void cp_att_click(const mlay_t *L);
void cp_send_draft(cui_ctx *ui);
bool cp_sendtr_effective(int *tier);
void cp_sendtr_set(bool on);
bool cp_sendtr_result(const bridge_tool_result *r);
bool cp_tray_sendtr_result(const bridge_tool_result *r);
bool cp_fwd_sendtr_result(const bridge_tool_result *r);
void cp_translate_to_input(void);
void cp_fill_drop(void);
void cp_build_sendtr(cui_ctx *ui, float wrap_w, const vm_chat *c);
extern cui_rect cp_dbg_sendtr, cp_dbg_sendtr_fill;
bool cp_edit_last(void);
cui_rect cp_editbar_close(float w, float wrap_w);
void cp_paint_editbar(cui_ctx *ui, cui_rect r, void *user);
bool cp_paste_has_attach(void *user);
void cp_paste_image(void);
void cp_mention_reset(void);
int cp_mention_list(const vm_chat *c, int *at, int *end);   /* 候选个数（0 不显示）；at / end 为 @前缀区间 */
extern int cp_mention_sel;
extern cui_rect cp_mention_last;   /* 上一帧候选框（窗口坐标；w 为 0 表示没显示）：鼠标按在上面时输入框已失焦，候选先别收 */
bool cp_mention_in(cui_rect r, cui_vec2 p);
float cp_mention_height(int n);
int cp_mention_enter(ed_view *v, int mods, bool repeat, void *user);
int cp_mention_nav(ed_view *v, int key, int mods, bool repeat, void *user);
bool cp_mention_click(int i);
int cp_mention_hit(cui_rect r, float wrap_w, cui_vec2 mouse, int n);
cui_rect cp_mention_box(cui_rect r, float wrap_w, int n);
void cp_paint_mention(cui_ctx *ui, cui_rect r, void *user);
void cp_build_drop(cui_ctx *ui, const vm_chat *c);
float cp_list_h(int n, float cap);
void cp_build_forward(cui_ctx *ui);
void cp_build_tray(cui_ctx *ui);
bool cp_att_tmp_dir(const char *kind, char *out, size_t cap);
/* 022 T033 图片查看器（chat_viewer.c）：能否打开（图片附件、视频占位）、打开、关闭（作废原图请求）、每帧构建 */
bool cp_viewer_can_open(const vm_msg *m);
void cp_viewer_open(const vm_msg *m, int idx);   /* idx：多图消息里的第几张（0 开始） */
void cp_viewer_close(void);
void cp_build_viewer(cui_ctx *ui);
/* 022 T034 表情面板（chat_emoji.c）：输入栏表情按钮的位置（chat.c 每帧写）、开关、关闭、每帧构建 */
extern cui_rect cp_emoji_anchor;
void cp_emoji_toggle(void);
void cp_emoji_close(void);
bool cp_emoji_open(void);
void cp_build_emoji(cui_ctx *ui);
/* 022 T034 贴纸包管理弹窗（chat_stickers.c） */
void cp_stkmgr_show(void);
void cp_stkmgr_close(void);
void cp_build_stkmgr(cui_ctx *ui);
/* 022 T095 语音与视频（chat_media.c）：语音气泡填充 / 点击、视频本机文件（0 已有、1 下载中、-1 失败）、
 * 录音（按下、是否在录、取消、录音条）与每帧推进 */
void cp_voice_fill(mlay_t *L);
bool cp_voice_click(cui_ctx *ui, const mlay_t *L, const cui_canvas_result *res);
int cp_media_video_path(const vm_msg *m, const char **path, float *frac);
void cp_rec_press(cui_ctx *ui, cui_rect btn);
bool cp_rec_active(void);
void cp_rec_cancel(void);
void cp_build_rec_bar(cui_ctx *ui);
void cp_build_asr_bar(cui_ctx *ui, float wrap_w);
void cp_media_frame(cui_ctx *ui);

/* 022 T035 会话工具（chat_tools.c / chat_poll.c / chat_translate.c） */
void cp_open_head_menu(cui_rect anchor);
void cp_search_open(void);
bool cp_search_is_open(void);
void cp_build_search(cui_ctx *ui);
void cp_confirm_clear(void);
void cp_tools_take_results(void);
bool cp_tools_result(const bridge_tool_result *r);   /* 投票 / 翻译等模块先看结果：处理了返回 true */
void cp_open_link(const char *url);
void cp_open_entity(int kind, const char *text);   /* 消息里的片段：1 链接 2 邮箱（mailto:）3 银行卡 4 电话（复制并提示）*/   /* 消息里的链接：群邀请链接进应用内加群流程，其余 http / https 用系统浏览器 */
int cp_translate_menu_items(const vm_msg *m, ov_item *it);
void cp_translate_menu_action(const vm_msg *m, int id);
bool cp_link_card(const mlay_t *L, cui_ctx *ui, cui_vec2 mouse, bool hovered, bool clicked);
const char *cp_link_send_url(const char *text);
void cp_link_sent(void);
void cp_build_linkbar(cui_ctx *ui, float wrap_w, const vm_chat *c);
void cp_poll_open(void);
void cp_poll_reset(void);   /* 退出登录 / 换账号 */
void cp_tools_reset(void);
bool cp_poll_is_open(void);
void cp_build_poll(cui_ctx *ui);
bool cp_poll_row(const mlay_t *L, cui_ctx *ui, cui_vec2 mouse, bool hovered, bool clicked);
int cp_poll_menu_items(const vm_msg *m, ov_item *it);
void cp_poll_menu_action(const vm_msg *m, int id);
void cp_poll_take_results(void);

#endif
