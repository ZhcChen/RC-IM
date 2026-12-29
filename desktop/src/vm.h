/* 界面视图模型（022 T087）：bridge 把核心快照（cc_chat_list_view / cc_timeline_view）转换成这里的只读结构，
 * 页面只读它们、不改；所有改动都通过 bridge 发命令，核心发布新快照后下一帧重取。
 *
 * 生命周期：vm 由 bridge 持有，在下一次 bridge_sync 发现代号变化时替换；页面不得跨帧保存其中的指针。
 * 字符串指向核心快照或假核心的字符串池（bridge 持有快照期间有效），可能为 NULL 的字段注明。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { VM_ROOM_SAVED, VM_ROOM_GROUP, VM_ROOM_PRIVATE };
/* 头像图片来源（对应核心图片管线 cc_image_ref：kind 为 CC_IMAGE_USER_AVATAR / CC_IMAGE_ROOM_AVATAR，0 表示没有头像来源；
 * version = key，key 为空时用 "url:" + url）。字符串指向核心快照 / 文档，帧内有效；页面经 draw_avatar_src 画，
 * 没有来源、加载中、失败时仍画首字母渐变 */
typedef struct {
    int kind;
    const char *owner, *key, *url;
} vm_avsrc;
/* VM_K_RECALLED：已删除但按权益保留原文（原文 + “已撤回”等标注）；VM_K_DELETED：已删除的占位（无原文，022 T030，
 * 分类见 chatly_core.h cc_msg_deleted_kind，vm_msg.del_kind 给出具体种类） */
enum { VM_K_TEXT, VM_K_IMAGE, VM_K_VOICE, VM_K_FILE, VM_K_SYSTEM, VM_K_DATE, VM_K_POLL, VM_K_RECALLED, VM_K_UNREAD, VM_K_DELETED };
/* 私聊对方操作记录的顶部提示（cc_peer_events_get 的 notice；022 T030） */
enum { VM_PEER_NONE, VM_PEER_FRIEND_REMOVED, VM_PEER_CHAT_DELETED, VM_PEER_HISTORY_CLEARED };
/* VM_ST_UNCERTAIN：不知道服务端收没收到（超时、连接中断），由用户决定重发或丢弃（022 T023，核心三态见 chatly_core.h T082） */
enum { VM_ST_NONE, VM_ST_PENDING, VM_ST_SENT, VM_ST_READ, VM_ST_FAILED, VM_ST_UNCERTAIN };
enum { VM_AT_NONE, VM_AT_IMAGE, VM_AT_VOICE, VM_AT_FILE };

typedef struct {
    const char *id;             /* room_id */
    int type;                   /* VM_ROOM_* */
    const char *name;           /* 列表与头部显示名 */
    const char *remark;         /* 备注（私聊），NULL 没有 */
    const char *nickname;       /* 私聊：对方昵称（资料面板，022 T025），NULL 没有 */
    int av;                     /* 头像渐变 1..7 */
    vm_avsrc avs;               /* 头像图片来源：私聊为对方、群为群头像；收藏会话没有 */
    bool pinned, online, muted, customer, mention, typing, notify;
    char typing_names[96];      /* typing 时的群聊输入者名字（最多 2 个，逗号分隔，超出加 " +N"；私聊、名字解析不到为空串；D14） */
    int translate_mode;         /* 接收自动翻译：0 跟随账号、1 开、2 关（cc_chat.translate_mode；022 T035） */
    char translate_peer_lang[8];/* 对方语言（可为空串） */
    char remark_buf[160];       /* 备注取自好友缓存时 remark / name 指向这里（会话行的 friend_remark 在改备注后不会更新）；否则不用 */
    char name_buf[160];         /* 对方已注销时 name 指向这里：“名字（已注销）”（同移动端） */
    bool peer_account_deleted;  /* 私聊：对方已注销账号（会话快照 peer_deleted，019），禁用输入 */
    int members, online_n;      /* 群：成员数、在线数（0 不显示） */
    const char *last_seen;      /* 私聊离线时的“最后在线”文案，NULL 没有（真实核心按 cc_presence_get 生成，存在 last_seen_buf） */
    const char *peer_id;        /* 私聊：对方 user_id（cc_chat.friend_user_id），NULL 没有（资料 / 在线状态按它取；022 T025） */
    const char *last_sender;    /* 群聊预览前的发送者，NULL 不显示 */
    const char *last_text;      /* 预览正文（非 NULL） */
    const char *last_time;      /* 预览时间（非 NULL） */
    bool last_out;
    int last_status;            /* VM_ST_* */
    int last_attach;            /* VM_AT_* */
    int unread;
    /* 024 @ 提及：未读且 @ 了本人的消息数（cc_chat.unread_mention_count）、其中最早一条的消息 ID（NULL 没有，指向核心快照）、
     * 已读水位（cc_chat.last_read_at_ms，0 未知；会话内“@”按钮据此判断某条 @ 是否还没读） */
    int mention_n;
    const char *mention_first;
    int64_t last_read_ms;
    const char *username, *phone, *bio;   /* 私聊资料，NULL 没有 */
    const char *description, *invite_link; /* 群资料，NULL 没有 */
    bool archived;              /* 已归档（022 T022：只在“归档”分组里显示） */
    bool marked_unread;         /* 被“标为未读”（没有未读数时显示圆点徽标） */
    const char *draft;          /* 草稿摘要（首行），NULL 没有；预览位置显示“[草稿] 摘要”；指向本行 draft_buf
                                 * （列表重建时拷贝，帧内改草稿不影响已拿到的行；T022/T023 复核 M2） */
    char draft_buf[161];        /* = CC_VIEW_DRAFT_PREVIEW + 1 */
    int64_t muted_until_ms;     /* 定时静音到期时间（墙钟毫秒），0 = 没有 / 一直静音；已到期的会话 muted 为 false */
    int notify_mode;            /* 服务端 notification_settings（0 全部、1 仅提及、2 静音） */
    char last_text_buf[200];    /* last_text 含服务端中文占位时的本地化结果存储 */
    char last_time_buf[24];     /* last_time 由时间戳格式化时的存储 */
    char last_seen_buf[64];     /* last_seen 由在线状态缓存格式化时的存储 */
} vm_chat;

/* 服务端自定义分组（022 T022；规则同 desktop-flutter ChatFolder.matches，位标记同服务端） */
enum { VM_FT_PRIVATE = 1, VM_FT_GROUP = 2, VM_FT_UNREAD = 4, VM_FT_CUSTOMER = 8, VM_FT_MUTED = 16 };
enum { VM_FX_MUTED = 1, VM_FX_READ = 2, VM_FX_ARCHIVED = 4 };
typedef struct {
    const char *id, *name;
    const char *emoji;          /* NULL 没有 */
    int include_types, exclude_flags; /* VM_FT_* / VM_FX_* */
    const char *const *include_ids, *const *exclude_ids;
    int n_include, n_exclude;
} vm_folder;

typedef struct {
    uint64_t generation;        /* 来源快照的代号；0 表示没有快照 */
    const vm_chat *rows;
    int count;
    /* 同步状态（022 T022：缓存先显，再由服务端确认） */
    bool loading;               /* 正在向服务端同步 */
    bool stale;                 /* 缓存还没被服务端确认（刚启动、断线后） */
    int32_t error;              /* 最近一次同步失败的码，0 没有 */
    int archived;               /* 已归档的行数 */
    const vm_folder *folders;   /* 服务端自定义分组（按 position 排好），没有时 count 0 */
    int nfolders;
} vm_chat_list;

/* 表情回应（022 T031）：key 为表情（UTF-8），n 人回应，mine 含本人 */
#define VM_REACT_MAX 8
typedef struct { const char *key; int n; bool mine; } vm_react;
/* 多图消息（相册）里的一个图片附件（022 B4）：字段含义同 vm_msg 的 att_*；指针指向核心快照，随时间线一起失效 */
#define VM_MEDIA_MAX 12
typedef struct {
    const char *key;      /* object key；上传中为空串 */
    const char *thumb;    /* thumbnail_key，NULL 没有 */
    const char *mime;     /* NULL 没有 */
    const char *local;    /* 本机文件，NULL 没有 */
    const char *name;     /* 文件名，NULL 没有 */
    int64_t size;         /* -1 未知 */
    int w, h;             /* 0 未知 */
} vm_album_item;

typedef struct {
    const char *id;
    int kind;                   /* VM_K_* */
    bool me;
    const char *sender_id;      /* 分组判断用（同一发送者的连续消息合并） */
    const char *sender;         /* 群聊里对方的名字（对方已注销时指向 sender_buf：“名字（已注销）”） */
    char sender_buf[128];
    int sender_av;
    vm_avsrc sender_avs;        /* 发送者头像图片来源（消息快照 sender_avatar_url；群聊对方消息用） */
    bool admin;
    const char *text;           /* 正文；\x01..\x02 为可点击片段（文本实体识别接入前由夹具标出） */
    const char *tr;             /* 对方/己方外语消息的译文，或发送前翻译的己方原文 */
    bool tr_is_orig;            /* true 表示 tr 为发送前翻译的“原文”，false 为“译” */
    const char *time;           /* 时间标签，日期分隔与系统消息为 NULL */
    int status;                 /* VM_ST_* */
    bool edited;
    bool has_quote, quote_me;
    int quote_kind;             /* VM_K_* */
    const char *quote_sender;   /* NULL 时用会话名 */
    const char *quote_text;     /* 非 NULL */
    char quote_buf[200];        /* quote_text / text 去占位后的存储 */
    char text_buf[600];
    const char *quote_id;       /* 被引用消息的 id（点引用块跳过去；022 T030），NULL 没有 */
    bool quote_deleted;         /* 被引用的消息已撤回 / 删除（引用块显示占位，不能跳） */
    bool forwarded;             /* 转发来的（cc_message.forward；022 T030） */
    const char *fwd_from;       /* 转发来源的发送者名（昵称，没有用户名），NULL 不知道 */
    bool encrypted;             /* 加密消息（encrypted_content / encryption_metadata）：不能转发 */
    vm_react reacts[VM_REACT_MAX]; /* 表情回应（cc_message.reactions，count > 0 的，按核心顺序；022 T031），nreact 个 */
    int nreact;
    bool pinned;                /* 已置顶（cc_message.is_pinned；022 T031） */
    const char *img;            /* 图片素材键（parcel / receipt） */
    /* 附件（022 T032）：第一个附件的字段（img / fname / fsize / duration 同样取自它），natt 为附件总数 */
    int natt;
    const char *att_key;        /* object key；上传中的待发行为空串 */
    const char *att_thumb;      /* thumbnail_key，NULL 没有 */
    const char *att_mime;       /* NULL 没有 */
    const char *att_local;      /* 本机文件（上传中的待发行，cc_attachment.local_path），NULL 没有 */
    int64_t att_size;           /* -1 未知 */
    int att_w, att_h;           /* 图片宽高，0 未知 */
    bool uploading;             /* 本人的附件待发行、附件还没传完（key 为空串）：气泡显示上传进度与取消 */
    /* 相册（022 B4）：图片消息（非贴纸）带 2 个以上附件时，按顺序记下全部附件（至多 VM_MEDIA_MAX 个；nmedia ≥ 2 才有意义）；
     * att_idx 是 att_* 描述的第几个附件（bridge_media_view 生成的视图里才非 0） */
    vm_album_item media[VM_MEDIA_MAX];
    int nmedia, att_idx;
    bool att_video;             /* 第一个附件是视频（022 T033：气泡按文件显示，查看器只给占位“暂不支持播放”，播放见 T095） */
    /* 贴纸（022 T034，部件 extra.sticker{pack_id,item_id}；api sticker_message.rs）：按无气泡大图显示，动画只显示静态帧（T096） */
    bool sticker;
    const char *stk_pack, *stk_item;
    char duration[16];          /* 语音时长 “0:12” */
    const char *fname;
    char fsize[24];             /* “248 KB” */
    const char *poll_opts[4];
    int poll_votes;
    const char *poll_id;        /* 投票消息的 poll_id（cc_part.poll_id；022 T035），NULL 没有 */
    /* 链接预览快照（部件 extra.link_preview；022 T035）：has_lp 时下面几项有效（可为空串） */
    bool has_lp;
    char lp_url[160], lp_title[120], lp_desc[200], lp_site[60];
    char lp_image[160];         /* 链接预览封面 object key（link_preview.image_key；封面经 CC_IMAGE_LINK_PREVIEW 请求） */
    bool danger;                /* 红色系统提示 */
    bool deleted;               /* 服务端标记删除（含撤回）：不计未读 */
    int del_kind;               /* CC_MSG_DEL_*（0 正常）：占位文案 / 保留原文的标注（022 T030） */
    bool mention_me;            /* 024：@ 了本人（cc_message_mentions_me：@所有人或被点名、发送者不是本人；已删除、系统消息不算） */
    const char *const *mention_ids; /* 024：被 @ 的成员 ID（cc_message.mentioned_user_ids，指向核心快照），NULL 没有 */
    int nmention_ids;
    int64_t created_ms;         /* 发送时间（Unix 毫秒），0 未知；024 与已读水位 vm_chat.last_read_ms 比较 */
    bool local;                 /* 本地待发行（id 为 local-…）：服务端还没确认，不参与已读上报 */
    const char *local_id;       /* 待发行或由待发行合并来的服务端行的本地 ID（cc_timeline_item.local_id），NULL 没有：
                                 * 发送成功后 id 从 local-… 换成服务端 ID，查看器按它认回同一条（T033/T034 复核 3） */
    char time_buf[24];          /* time 由时间戳格式化时的存储 */
} vm_msg;

typedef struct {
    uint64_t generation;
    uint64_t rev;               /* 每次重建 msgs 加一（同一 generation 内也会变）；界面用它判断行高缓存是否有效（T024） */
    const char *room_id;
    const vm_msg *msgs;
    int count;
    /* 窗口状态（022 T023，对应 cc_timeline_view） */
    bool has_more_before;       /* 更早还有：滚到顶部附近时向前翻页 */
    bool has_more_after;        /* 定位窗口（跳转后）：最新一条之后还有，“回到最新”要重新打开会话 */
    bool loading, loading_older, loading_newer;
    int32_t error;              /* 最近一次加载失败的码，0 没有 */
    int source;                 /* CC_VIEW_SRC_*：本地缓存先显，服务端页合并后为 SERVER（T022/T023 复核 H1） */
    bool stale;                 /* CC_VIEW_STALE：缓存还没被服务端确认或有缺口 */
    int peer_notice;            /* VM_PEER_*：私聊对方操作记录提示（有权益时由核心给出；022 T030） */
} vm_timeline;

/* ---- 资料面板（022 T025 / T031）：用户资料、在线状态、群资料与成员、共享媒体，均由 bridge 从核心缓存 JSON 转换 ---- */
enum { VM_LOAD_NONE, VM_LOAD_LOADING, VM_LOAD_READY, VM_LOAD_FAILED };
typedef struct {
    const char *id, *name, *username;
    int role;                   /* BRIDGE_ROLE_*（OWNER / ADMIN / MEMBER） */
    int av;                     /* 头像渐变 1..7（按 user_id 推导） */
    vm_avsrc avs;               /* 头像图片来源（成员的 avatar_object_key / avatar_url） */
    const char *remark;         /* 查看者对该成员的备注（服务端 friend_remark，空白当没有）；有则 name 就是它 */
} vm_member;
typedef struct {
    int state;                  /* VM_LOAD_*：私聊为用户资料，群为群资料 */
    /* 私聊（cc_user_profile_get）：NULL 没有 */
    const char *username, *phone, *bio;
    bool restricted;            /* 群成员资料受限（只剩 user_id） */
    /* 群（cc_group_info_get / cc_group_members_get） */
    const char *description, *announcement;
    int member_count;           /* 0 不知道 */
    int my_role;                /* BRIDGE_ROLE_* */
    const vm_member *members;   /* 按群主、管理员、成员排（核心顺序） */
    int nmembers;
} vm_profile;

/* 共享媒体（cc_room_media_load，不缓存，只在界面内存）：页签 0 图片与视频、1 文件、2 链接、3 语音（同 Android MediaTabs） */
enum { VM_MEDIA_MEDIA, VM_MEDIA_FILE, VM_MEDIA_LINK, VM_MEDIA_VOICE, VM_MEDIA_TABS };
typedef struct {
    const char *title, *sub;    /* 文件名 / “大小 · 日期”；链接为标题（没有用网址）/ 网址或日期；语音为“语音消息” / “时长 · 日期”；图片为 NULL */
    const char *message_id;
    int av;                     /* 图片格子缩略图没到时的占位渐变 */
    const char *att_key, *att_thumb;   /* 图片 / 视频：附件 key 与缩略图 key（NULL 没有）；缩略图走 CC_IMAGE_ATTACHMENT */
    int64_t att_size;           /* 附件字节数，-1 不知道 */
    bool video;
    const char *url;            /* 链接页签：网址 */
    char badge[8];              /* 链接页签：站点名 / 域名的首字母（没有为 "#"） */
} vm_media_item;
typedef struct {
    int state;                  /* VM_LOAD_* */
    bool available;             /* 服务端可提供（e2ee / relay_only 时为 false） */
    bool has_more;
    const vm_media_item *items;
    int count;
} vm_media;

/* 置顶消息（cc_pinned_get，pinned_at 倒序；022 T031） */
typedef struct { const char *id, *sender, *text; bool non_text; char time_buf[24]; } vm_pin;
typedef struct {
    int state;                  /* VM_LOAD_* */
    const vm_pin *items;
    int count;
} vm_pins;

/* 已读详情（cc_read_details；022 T031） */
typedef struct { const char *user_id, *name; int av; bool approximate; char time_buf[24]; } vm_reader;
typedef struct {
    int state;                  /* VM_LOAD_* */
    char msg_id[257];
    bool restricted;
    const char *reason;         /* restricted_reason 原文（not_sender / group_too_large / message_too_old），NULL 没有 */
    const vm_reader *readers;
    int nreaders;
    const vm_member *unread;    /* 群：成员里除本人与已读者之外的（成员已加载时），私聊：对方（未读时） */
    int nunread;
} vm_reads;

/* 收藏列表（cc_favorites_load，offset 分页；022 T031） */
typedef struct { const char *message_id, *room_id, *text; bool non_text; char time_buf[24]; } vm_fav;
typedef struct {
    int state;                  /* VM_LOAD_* */
    const vm_fav *items;
    int count;
    bool has_more;
    int total;
} vm_favs;
