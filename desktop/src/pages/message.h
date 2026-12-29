/* 消息行：排版结果与绘制（聊天页内部使用）。 */
#pragma once
#include <cui/cui.h>

#include "pages.h"
#include "bridge_tools.h"
#include "ui/text.h"

/* 消息正文字号与行高：设置 → 外观 → 字号（022 T050，CC_FONT_* → 13/15/17/19，行高 × 1.38；标准 15 → 20.7）。
 * app_frame 按偏好每帧设定（排版每帧重算，没有缓存要作废） */
extern float g_msg_font, g_msg_lh;
void msg_set_font_scale(int font_scale);
#define MSG_FS g_msg_font
#define TEXT_LH g_msg_lh
#define TR_LH 17.94f    /* 13px × 1.38 */

#define VOICE_BARS 34          /* = PLAT_VOICE_BARS */
#define VOICE_BAR_PITCH 4.5f   /* 波形柱间距（34 根共 153） */
typedef struct {
    const vm_msg *m;
    const vm_chat *c;
    int idx;
    float row_w, mt, h;        /* 行宽、上边距、canvas 总高 */
    float bx, bw, bh;          /* 气泡相对行的 x、宽、高 */
    bool tail, cont, group_in, show_avatar, show_name;
    para_t text, tr, quote_txt;
    bool quote;
    const char *meta;
    float meta_w;
    bool meta_newline;
    float name_y, quote_y, recall_y, text_y, tr_y, react_y, media_h, media_top;
    float label_w;             /* “译 / 原文”标签宽度 */
    const char *big[3];
    int big_len[3], nbig;
    float big_size;
    cui_vec2 mouse;
    bool hovered;
    bool sel_mode, selected, selectable;   /* 多选（022 T030）：行左侧勾选圈与选中底色 */
    /* 表情回应（022 T031）：回应条在气泡里的位置（相对气泡左上角，按内容宽度换行），悬停“添加回应”按钮 */
    cui_rect react_r[VM_REACT_MAX];
    int nreact_r;
    bool can_react, react_busy;
    /* 引用与转发（022 T030）：气泡顶部“转发自 …”一行；引用块可点（跳到原消息，原消息已删除时不可点）；悬停“回复”按钮 */
    bool fwd;
    float fwd_y;
    const char *fwd_label;
    bool quote_link, can_quote;
    /* 附件（022 T032）：图片缩略图（附件管线或本机文件；0 为没有：用演示素材或占位）；上传 / 下载状态与进度（页面在构建阶段
     * 按 bridge 填）；文件副标题（大小或进度） */
    /* 相册（022 B4）：多图消息（nalb ≥ 2）每张图的缩略图；图片区高 media_h，各格位置见 album_tile_rect */
    int nalb;
    cui_texture atex[VM_MEDIA_MAX];
    int aw[VM_MEDIA_MAX], ah[VM_MEDIA_MAX];
    cui_texture img_tex;
    int img_w, img_h;
    int att_state;             /* ATT_* */
    float att_frac;            /* 0..1；< 0 不知道 */
    char att_sub[64];
    /* 贴纸（022 T034）：无气泡，150 见方按比例放下（设计稿 .sticker-msg / ChatlyStickers.art(150)），下方时间胶囊；
     * 纹理同图片气泡（img_tex，缩略图优先） */
    bool stk;
    /* 语音与视频（022 T095）：语音气泡的播放状态、进度与时长文字（页面在构建阶段按播放控制填，见 chat_media.c）、波形
     * 柱高（按附件 key，同 iOS V4VoiceWaveform）；视频附件按媒体气泡显示（缩略图 + 播放图标 + 时长，布局同图片） */
    int voice_st;              /* VOICE_* */
    float voice_frac;          /* 已播放比例 0..1 */
    char voice_label[32];      /* “0:03 / 0:12” 或总时长 */
    float voice_bars[VOICE_BARS];
    bool voice_asr_on;         /* 是否显示语音气泡「转文字」胶囊 */
    int voice_asr_st;          /* BRIDGE_ASR_* */
    bool voice_asr_exp, voice_asr_cached;
    float voice_asr_prog;
    char voice_asr_btn[48];
    char voice_asr_status[160];
    para_t voice_tr;
    float voice_tr_y;
    cui_rect voice_asr_r;      /* 相对气泡内容区 (bx+10, mt+6) */
    cui_rect voice_copy_r;     /* 复制 / 重试链接（相对气泡内容区） */
    bool video_media;
    /* 投票（022 T035）：投票气泡的数据（bridge 缓存，本帧有效），NULL 为没有 poll_id 的演示投票 */
    const vm_poll *poll;
    /* 链接预览卡片（022 T035）：正文下方，y 相对内容区 */
    hl_range hl[16];     /* 搜索词与 @所有人 高亮区间（相对 mtext） */
    int nhl;
    /* 024：正文里能对应到群成员的 @名字（可点，点了弹成员菜单）：区间相对 mtext，成员信息由 bridge_mention_resolve 给出 */
    struct { int a, b; vm_mention_who who; } at[6];
    int nat;
    const char *mtext;   /* 正文（链接已用 \x01..\x02 标出，选中与排版共用这个串；没有排版过为 NULL） */
    float hdr_top, hdr_h;   /* 贴纸 / 大表情上方的转发、引用气泡（022 T035 后续）：顶部偏移与高度，没有为 0 */
    bool lp;
    float lp_y, lp_ih;   /* lp_ih：封面高度（没有封面或取不到为 0） */
    cui_texture lp_tex;
    int lp_tw, lp_th;
} mlay_t;
enum { VOICE_IDLE = 0, VOICE_LOADING = 1, VOICE_PLAYING = 2, VOICE_PAUSED = 3 };
enum { ATT_IDLE = 0, ATT_UPLOADING = 1, ATT_DOWNLOADING = 2, ATT_SAVED = 3 };

/* 图片附件的缩略图：本机文件（上传中的待发行，界面线程解码、缓存 16 张）或附件管线（cc_image_request，thumbnail_key 优先）。
 * 没有时返回 0。msg_thumbs_frame 每帧开头调用一次（本帧用过的本机缩略图不淘汰）。 */
cui_texture msg_image_tex(cui_ctx *ui, const char *room, const vm_msg *m, int *w, int *h);
cui_texture msg_local_thumb(cui_ctx *ui, const char *path, int max_px, int *w, int *h);
/* 同上，另给状态（IMGCACHE_LOADING / READY / FAILED）：后台解码中为 LOADING（返回 0，已请求稍后重画） */
cui_texture msg_local_thumb_ex(cui_ctx *ui, const char *path, int max_px, int *w, int *h, int *state);
void msg_thumbs_frame(void);
/* 新建界面上下文时调用（app_init）：缓存里的纹理属于旧上下文，只忘掉、不销毁 */
void msg_thumbs_forget(void);
/* 附件动作区相对消息行的位置：图片为中间的圆按钮（上传 / 下载中为取消），文件为左侧图标圆（下载 / 取消 / 在文件夹中显示）；
 * 没有为空矩形 */
cui_rect att_btn_rect(const mlay_t *L);
/* 点开查看器的区域（022 T033）：图片气泡的图片框、视频附件的文件卡片（整个气泡）；其余为空矩形 */
cui_rect media_rect(const mlay_t *L);
/* 相册（022 B4）：第 k 格相对消息行的位置（不是相册或越界为空矩形）；点击位置落在哪一格（不在任何格上取最近的第 0 格） */
cui_rect album_tile_rect(const mlay_t *L, int k);
int album_hit(const mlay_t *L, cui_vec2 pt);
/* 语音气泡（022 T095）：播放 / 暂停圆按钮、波形区、转文字按钮、复制/重试链接相对消息行的位置 */
cui_rect voice_btn_rect(const mlay_t *L);
cui_rect voice_wave_rect(const mlay_t *L);
cui_rect voice_asr_rect(const mlay_t *L);
cui_rect voice_copy_rect(const mlay_t *L);

/* 投票气泡（022 T035）：第 k 个选项行、加载失败时的“重试”行相对消息行的位置（没有为空矩形） */
#define LP_H 62.0f
#define LP_IMG_H 130.0f
cui_rect link_card_rect(const mlay_t *L);   /* 链接预览卡片相对消息行的位置（没有为空矩形，022 T035） */
#define POLL_OPT_H 40.0f
cui_rect poll_opt_rect(const mlay_t *L, int k);
cui_rect poll_retry_rect(const mlay_t *L);
/* 第 idx 条消息的排版；unread_from 为“未读消息”分隔插在哪条之前（-1 没有） */
mlay_t layout_msg(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl, int unread_from, int idx, float row_w);
/* 仅测量行高：不触发图片/缩略图/链接预览纹理请求与 LRU touch（用于全量高度缓存扫描） */
mlay_t layout_msg_measure(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl, int unread_from, int idx, float row_w);
/* cui_canvas 的绘制回调，user 为 mlay_t */
void paint_msg(cui_ctx *ui, cui_rect r, void *user);
/* 第 i 个回应胶囊相对消息行的位置（022 T031）；p 落在哪个胶囊上（没有为 -1） */
cui_rect react_rect(const mlay_t *L, int i);
int react_hit(const mlay_t *L, cui_vec2 p);
/* 悬停时气泡旁的“添加回应”按钮（022 T031：can_react 且不在多选时显示）、失败重发按钮相对消息行的位置 */
cui_rect react_add_rect(const mlay_t *L);
bool react_add_shown(const mlay_t *L);
cui_rect retry_rect(const mlay_t *L);
/* 引用块相对消息行的位置（没有显示引用块为空矩形；图片与大表情不显示引用块）；悬停“回复”按钮（022 T030：在“添加回应”按钮外侧） */
cui_rect quote_rect(const mlay_t *L);
cui_rect reply_btn_rect(const mlay_t *L);
cui_rect sender_avatar_rect(const mlay_t *L);                 /* 群聊对方消息的发送者头像 / 名字（行内相对坐标）；没有宽度为 0 */
cui_rect sender_name_rect(cui_ctx *ui, const mlay_t *L);
bool reply_btn_shown(const mlay_t *L);
/* 已删除消息的占位文案（022 T030：本人 / 对方撤回、管理员撤回、其他删除）与保留原文时的标注 */
const char *msg_deleted_label(const vm_msg *m);
const char *msg_retained_tag(const vm_msg *m);
/* 可选中的正文（022 T091）：普通文本消息返回 true，origin 为正文段落左上角相对消息画布的位置 */
bool msg_text_origin(const mlay_t *L, cui_vec2 *origin);
/* 024：鼠标（相对正文段落左上角）下的 @名字 下标（L->at），没有 -1 */
int msg_mention_at(cui_ctx *ui, const mlay_t *L, float x, float y);
