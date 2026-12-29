/* 会话页：附件（022 T032 / T094）——平台能力表、待发送托盘、气泡动作、拖入覆盖层。 */
#include "chat_internal.h"

/* ======================================================================== */
/* 附件（022 T032 / T094）：平台能力表、待发送托盘、气泡动作                   */
/* ======================================================================== */

static int plat_open_multi_cb(bool media, char ***out) {
    plat_file_dialog d = { .title = media ? TR(v4AttachPhotoOrVideo) : TR(v4AttachFile) };
    if (media) {
        d.filter_name = TR(attachImage);
        d.filter = "png;jpg;jpeg;gif;webp;heic;heif;bmp;tif;tiff;mp4;mov;m4v;webm";
    }
    return plat_file_open_multi(NULL, &d, out);
}
static bool plat_save_as_cb(const char *name, char *out, size_t cap) {
    plat_file_dialog d = { .default_name = name };
    return plat_file_save(NULL, &d, out, cap);
}
static const chat_file_ops plat_fops = { plat_open_multi_cb, plat_paths_free, plat_save_as_cb, plat_reveal_file, plat_clipboard_get_files,
                                         plat_clipboard_has_image, plat_clipboard_save_image, plat_clipboard_set_files, plat_clipboard_set_image,
                                         plat_data_dir, plat_file_kind, plat_open_file, plat_mark_downloaded };
const chat_file_ops *cp_fops = &plat_fops;
void page_chat_set_file_ops(const chat_file_ops *ops) { cp_fops = ops ? ops : &plat_fops; }
const chat_file_ops *page_chat_file_ops(void) { return cp_fops; }

#define TRAY_MAX BRIDGE_ATTACH_MAX
static bool tray_open;
static char tray_room[257];
static char *tray_path[TRAY_MAX];
static int64_t tray_size[TRAY_MAX];
static int tray_n;
static char tray_text[1024];
static bool tray_original;   /* 发原图（core original）：“以文件发送”进来的默认开 */
static bool tray_media;      /* 托盘里“添加”再选时按图片或视频过滤 */
void cp_tray_close(void) {
    for (int i = 0; i < tray_n; i++) free(tray_path[i]);
    memset(tray_path, 0, sizeof tray_path);
    tray_n = 0;
    tray_open = false;
    tray_text[0] = 0;
    tray_original = tray_media = false;
    tray_room[0] = 0;
}
bool page_chat_tray_open(void) { return tray_open; }
int page_chat_tray_count(void) { return tray_n; }
const char *page_chat_tray_path(int i) { return i >= 0 && i < tray_n ? tray_path[i] : NULL; }
bool page_chat_tray_original(void) { return tray_original; }
void page_chat_tray_set_text(const char *text) { snprintf(tray_text, sizeof tray_text, "%s", text ? text : ""); }

static const char *path_base(const char *p) {
    const char *b = p;
    for (const char *s = p; *s; s++)
        if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}
static bool name_is_image(const char *p) {
    const char *dot = strrchr(path_base(p), '.');
    if (!dot) return false;
    static const char *const ext[] = { "png", "jpg", "jpeg", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff" };
    char e[8];
    size_t n = strlen(dot + 1);
    if (n >= sizeof e) return false;
    for (size_t i = 0; i <= n; i++) e[i] = (char)(dot[1 + i] >= 'A' && dot[1 + i] <= 'Z' ? dot[1 + i] + 32 : dot[1 + i]);
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++)
        if (strcmp(e, ext[i]) == 0) return true;
    return false;
}

/* 加入托盘（选择框、拖入、粘贴共用）：只收本机普通文件——目录、云端占位等虚拟文件按“虚拟文件”拒绝，读不到的提示；
 * 已在托盘里的跳过；超过 32 个时多出来的不收并提示上限（不静默截断）。换了会话的托盘先清掉。返回收下的个数 */
int cp_tray_add(const char *const *paths, int n, bool fresh_original) {
    if (!bridge_can_attach(g_ui.b)) { overlay_toast(TR(attachDeferredUnavailable), 0); return 0; }
    if (tray_open && !cp_same_room(tray_room)) cp_tray_close();
    bool fresh = !tray_open;
    if (fresh) {
        cp_tray_close();
        cp_remember_room(tray_room, sizeof tray_room);
    }
    int added = 0;
    bool unreadable = false, virt = false, over = false;
    for (int i = 0; i < n; i++) {
        if (!paths[i] || !paths[i][0]) continue;
        int64_t sz = 0;
        int k = cp_fops->file_kind(paths[i], &sz);
        if (k != PLAT_FILE_REGULAR) {
            if (k == PLAT_FILE_NONE) unreadable = true;
            else virt = true;
            continue;
        }
        bool dup = false;
        for (int j = 0; j < tray_n && !dup; j++) dup = strcmp(tray_path[j], paths[i]) == 0;
        if (dup) continue;
        if (tray_n >= TRAY_MAX) { over = true; break; }
        size_t len = strlen(paths[i]);
        char *p = malloc(len + 1);
        if (!p) break;
        memcpy(p, paths[i], len + 1);
        tray_path[tray_n] = p;
        tray_size[tray_n++] = sz;
        added++;
    }
    char msg[256];
    if (over) {
        TRF(msg, mediaFailureTooManyLimit, UI_ARG_INT("limit", TRAY_MAX));
        overlay_toast(msg, 0);
    } else if (virt) overlay_toast(TR(attachDropVirtualUnsupported), 0);
    else if (unreadable) overlay_toast(TR(mediaFailureFileUnreadable), 0);
    if (tray_n) {
        if (fresh) tray_original = fresh_original;
        tray_open = true;
    } else cp_tray_close();
    return added;
}

void cp_pick_files(bool media) {
    if (!bridge_can_attach(g_ui.b)) { overlay_toast(TR(attachDeferredUnavailable), 0); return; }
    char **p = NULL;
    int n = cp_fops->open_multi(media, &p);
    if (n < 0) { overlay_toast(TR(attachPickFailed), 0); return; }
    if (n == 0) return;
    bool fresh = !tray_open;
    cp_tray_add((const char *const *)p, n, !media);
    cp_fops->paths_free(p, n);
    if (fresh && tray_open) tray_media = media;
}

/* 附件临时目录（022 T032 复核 M2）：<数据目录>/attach-tmp/<账号摘要>/<kind>（copy：“复制”前的下载；paste：粘贴的图片）。
 * 按账号分开。粘贴的图片会被失败的上传待发行引用（核心把待发行落库，重启后仍可重发），核心没有列出全部待发行本机路径的
 * 接口，所以启动时只删超过 7 天的（复核修复轮 L4；缺口登记在 T032 复核证据）；copy 每次下载前按 24 小时与总量上限再清。
 * 旧版的 <数据目录>/attach-copy、attach-paste 启动时整个删掉。 */
#define ATT_TMP_AGE (24 * 3600)
#define ATT_PASTE_AGE (7 * 24 * 3600)
#define ATT_COPY_CAP (200LL * 1024 * 1024)
static unsigned fnv32(const char *s) {
    unsigned h = 2166136261u;
    for (; s && *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
bool cp_att_tmp_dir(const char *kind, char *out, size_t cap) {
    char dir[1024];
    const char *self = bridge_self_id(g_ui.b);
    if (!self || !self[0] || !cp_fops->data_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/attach-tmp/%08x/%s", dir, fnv32(self), kind);
    return true;
}
void page_chat_prune_temp(void) {
    char dir[1024], tmp[1100];
    if (!cp_fops->data_dir(dir, sizeof dir)) return;
    snprintf(tmp, sizeof tmp, "%s/attach-tmp", dir);
    plat_dir_prune(tmp, ATT_PASTE_AGE, -1, 0);
    static const char *const OLD[] = { "attach-copy", "attach-paste" };
    for (int i = 0; i < 2; i++) {
        if (snprintf(tmp, sizeof tmp, "%s/%s", dir, OLD[i]) >= (int)sizeof tmp) continue;
        if (plat_dir_prune(tmp, -1, 0, 0) >= 0) plat_rmdir_empty(tmp);
    }
}

static void tray_send(void) {
    if (!tray_n || !cp_same_room(tray_room)) { cp_tray_close(); return; }
    int a = 0, b = 0;
    bridge_utf8_trim(tray_text, (int)strlen(tray_text), &a, &b);   /* 正文与输入栏同一空白规则 */
    char text[sizeof tray_text];
    memcpy(text, tray_text + a, (size_t)(b - a));
    text[b - a] = 0;
    const char *qid = cp_quote_id[0] && cp_same_room(cp_quote_room) ? cp_quote_id : NULL;
    if (bridge_send_tr_busy(g_ui.b)) { overlay_toast(TR(reasonWaitPreviousSend), 0); return; }
    /* 发送前翻译：说明文字先译后发（失败不发原文）；文件名与附件本身不翻译不改；重试沿用已定稿的说明文字（核心的待发行里） */
    if (text[0] && cp_sendtr_effective(NULL) && bridge_send_tr_needed(text)) {
        bridge_send_tr_job j = { .kind = BRIDGE_STX_FILES, .text = text, .quote_id = qid, .paths = (const char *const *)tray_path,
                                 .npaths = tray_n, .image_original = tray_original };
        if (!bridge_send_tr_begin(g_ui.b, &j)) overlay_toast(TR(sendTranslationFailed), 0);
        return;   /* 结果到了再收尾（cp_tray_sendtr_result） */
    }
    if (!bridge_send_files(g_ui.b, (const char *const *)tray_path, tray_n, text, qid, tray_original)) {
        /* 托盘留着；上传记录全在上传时请用户等一等（T032 复核 L5） */
        overlay_toast(bridge_upload_busy(g_ui.b) ? TR(reasonWaitPreviousSend) : TR(attachDeferredUnavailable), 0);
        return;
    }
    if (qid) cp_quote_clear();
    cp_tray_close();
    g_ui.scroll_req = 3;
}

/* 说明文字先翻译再发的结果：成功（已交给核心上传 / 发送）收尾；失败托盘留着，提示走通用路径（核心没受理时同直接发送） */
bool cp_tray_sendtr_result(const bridge_tool_result *r) {
    if (r->status == BRIDGE_RES_OK) {
        if (tray_open && cp_same_room(r->key)) {
            if (cp_quote_id[0] && cp_same_room(cp_quote_room)) cp_quote_clear();
            cp_tray_close();
            g_ui.scroll_req = 3;
        }
        return true;
    }
    if (r->status == BRIDGE_RES_FAILED && r->submit_failed) {
        overlay_toast(bridge_upload_busy(g_ui.b) ? TR(reasonWaitPreviousSend) : TR(attachDeferredUnavailable), 0);
        return true;
    }
    return r->status == BRIDGE_RES_CANCELLED;
}

/* 复制（022 T032）：图片放图片（同时带文件），文件放文件；平台做不到时提示失败 */
void cp_att_copy_path(const char *path, bool image) {
    bool ok = image && cp_fops->clip_set_image(path);
    if (!ok) {
        const char *one = path;
        ok = cp_fops->clip_set_files(&one, 1);
    }
    overlay_toast(ok ? TR(msgactCopied) : TR(msgactCopyFailed), 0);
}
/* 本机已有的附件文件。下载记录里的文件已被移走或删掉时忘掉这条记录，回到“下载”（T032 复核 L6） */
static const char *att_have(const vm_msg *m) {
    const char *p = bridge_attachment_path(g_ui.b, m);
    if (p && cp_fops->file_kind(p, NULL) != PLAT_FILE_REGULAR) {
        bridge_download_forget(g_ui.b, m);
        return NULL;
    }
    return p;
}
static void att_copy(const vm_msg *m) {
    const char *have = att_have(m);
    bool img = m->kind == VM_K_IMAGE;
    if (have) { cp_att_copy_path(have, img); return; }
    const bridge_dl *dl = bridge_download_state(g_ui.b, m);
    if (dl && dl->state == BRIDGE_DL_RUNNING) {   /* 正在下载：完成后再复制（记下 key，结果按它对上；T032 复核 L8） */
        if (bridge_download_att(g_ui.b, m->id, m->att_idx, NULL, BRIDGE_DL_THEN_COPY)) snprintf(cp_copy_key, sizeof cp_copy_key, "%s", m->att_key);
        overlay_toast(TR(attachDownloading), 0);
        return;
    }
    /* 本机还没有：先下载到账号的临时目录 copy/<key 摘要>/<名字>，完成后再放进剪贴板（BRIDGE_DL_THEN_COPY） */
    char copy[1200], sub[1300], name[256], dest[1600];
    if (!m->att_key || !m->att_key[0] || !cp_att_tmp_dir("copy", copy, sizeof copy)) { overlay_toast(TR(msgactCopyFailed), 0); return; }
    plat_dir_prune(copy, ATT_TMP_AGE, ATT_COPY_CAP, 120);   /* 总量上限：从最旧的删起，两分钟内写过的（在下载的）不动 */
    snprintf(sub, sizeof sub, "%s/%08x", copy, fnv32(m->att_key));
    bridge_safe_file_name(m->fname, NULL, name, sizeof name);
    snprintf(dest, sizeof dest, "%s/%s", sub, name);
    if (!plat_mkdirs(sub) || !bridge_download_att(g_ui.b, m->id, m->att_idx, dest, BRIDGE_DL_THEN_COPY)) { overlay_toast(TR(msgactCopyFailed), 0); return; }
    snprintf(cp_copy_key, sizeof cp_copy_key, "%s", m->att_key);
}

void cp_att_menu_action(const vm_msg *m, int id) {
    if (id == MM_UP_CANCEL) bridge_upload_cancel(g_ui.b, m->id);
    else if (id == MM_DOWNLOAD && !bridge_download_att(g_ui.b, m->id, m->att_idx, NULL, BRIDGE_DL_THEN_NONE)) overlay_toast(TR(attachDownloadFailed), 0);
    else if (id == MM_DL_CANCEL) bridge_download_cancel_att(g_ui.b, m->id, m->att_idx);
    else if (id == MM_SAVE_AS) {
        /* 正在下载（含“复制”触发的）时另存为的路径会被丢掉：提示正在下载（菜单里也不显示；T032 复核 M1） */
        const bridge_dl *dl = bridge_download_state(g_ui.b, m);
        if (dl && dl->state == BRIDGE_DL_RUNNING) { overlay_toast(TR(attachDownloading), 0); return; }
        char id_copy[257], name[256], out[1024];
        int idx = m->att_idx;
        snprintf(id_copy, sizeof id_copy, "%s", m->id);
        bridge_safe_file_name(m->fname, NULL, name, sizeof name);
        if (!cp_fops->save_as(name, out, sizeof out)) return;   /* 取消 */
        vm_msg nview;
        const vm_msg *now = bridge_media_view(cp_current_msg(id_copy), idx, &nview);   /* 对话框期间时间线可能已重建 */
        dl = now ? bridge_download_state(g_ui.b, now) : NULL;
        if (dl && dl->state == BRIDGE_DL_RUNNING) { overlay_toast(TR(attachDownloading), 0); return; }
        if (!bridge_download_att(g_ui.b, id_copy, idx, out, BRIDGE_DL_THEN_NONE)) overlay_toast(TR(attachDownloadFailed), 0);
    } else if (id == MM_REVEAL) {
        const char *p = att_have(m);
        if (!p || !cp_fops->reveal(p)) overlay_toast(TR(attachOpenFolderFailed), 0);
    } else if (id == MM_COPY_FILE || id == MM_COPY_IMAGE) att_copy(m);
}

/* 文件气泡点击：本机已有时直接用系统默认程序打开；可执行与脚本类（open_policy）不直接运行，改为在文件夹中显示并提示 */
void cp_att_open(const vm_msg *m) {
    const char *p = att_have(m);
    if (!p) return;
    if (open_policy_blocked_open(m->fname, p) || !cp_fops->open) {
        if (!cp_fops->reveal(p)) overlay_toast(TR(attachOpenFolderFailed), 0);
        else overlay_toast(TR(v4AttOpenBlocked), 0);
        return;
    }
    /* 自动下载是核心写的文件，界面看不到写入时机：打开前补一次来源标记（已有则不动） */
    if (cp_fops->mark && !cp_fops->mark(p)) fprintf(stderr, "文件打来源标记失败：%s\n", p);
    if (!cp_fops->open(p)) overlay_toast(TR(v4AttOpenFailed), 0);
}

/* 气泡上的附件状态（每帧按 bridge 填）：上传中 / 下载中（进度）/ 本机已有 */
void cp_att_fill(mlay_t *L) {
    const vm_msg *m = L->m;
    L->att_state = ATT_IDLE;
    L->att_frac = -1;
    L->att_sub[0] = 0;
    if (!m->natt || (m->kind != VM_K_IMAGE && m->kind != VM_K_FILE)) return;
    int64_t done = 0, total = 0;
    char a[32], b[32];
    if (m->uploading) {
        L->att_state = ATT_UPLOADING;
        if (bridge_upload_progress(g_ui.b, m->id, &done, &total) && total > 0) L->att_frac = (float)((double)done / (double)total);
    } else {
        const bridge_dl *dl = bridge_download_state(g_ui.b, m);
        if (dl && dl->state == BRIDGE_DL_RUNNING) {
            L->att_state = ATT_DOWNLOADING;
            done = dl->done;
            total = dl->total > 0 ? dl->total : m->att_size;
            if (total > 0) L->att_frac = (float)((double)done / (double)total);
        } else if (bridge_attachment_path(g_ui.b, m)) L->att_state = ATT_SAVED;   /* 本机有文件：在文件夹中显示 */
    }
    if (L->att_state == ATT_UPLOADING || L->att_state == ATT_DOWNLOADING) {
        if (total > 0) {
            bridge_format_size(done, a, sizeof a);
            bridge_format_size(total, b, sizeof b);
            snprintf(L->att_sub, sizeof L->att_sub, "%s / %s", a, b);
        } else snprintf(L->att_sub, sizeof L->att_sub, "%s", L->att_state == ATT_UPLOADING ? TR(outgoingPreparing) : TR(attachDownloading));
    }
}
void cp_att_click(const mlay_t *L) {
    const vm_msg *m = L->m;
    if (L->att_state == ATT_UPLOADING) bridge_upload_cancel(g_ui.b, m->id);
    else if (L->att_state == ATT_DOWNLOADING) bridge_download_cancel_att(g_ui.b, m->id, m->att_idx);
    else if (L->att_state == ATT_SAVED) cp_att_open(m);
    else if (m->att_key && m->att_key[0]) cp_att_menu_action(m, MM_DOWNLOAD);
}

/* 拖放覆盖层（设计稿 .dk-drop：上下两块虚线区，“以图片发送”压缩、“以文件发送”保持原始）。CUI 的 Windows 后端不报拖动悬停，
 * 那里看不到覆盖层，放下时按图片 / 文件默认（不发原图）进托盘 */
typedef struct { int hot; cui_rect z[2]; } drop_data;
static cui_rect dbg_drop[2];
static bool drop_shown;
bool chat_debug_drop_zone(int zone, cui_rect *out) {
    if (zone < 0 || zone > 1 || !drop_shown) return false;
    if (out) *out = dbg_drop[zone];
    return true;
}
static void paint_drop(cui_ctx *ui, cui_rect r, void *user) {
    const drop_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), cui_alpha(P.bg, 0.92f));
    static const char *const ic[2] = { "image", "file" };
    for (int k = 0; k < 2; k++) {
        cui_rect z = RECT(r.x + d->z[k].x, r.y + d->z[k].y, d->z[k].w, d->z[k].h);
        bool hot = d->hot == k;
        cui_draw_rect(ui, z, CUI_CORNERS(16), hot ? P.accent_soft : cui_alpha(P.bg, 0));
        /* 虚线框：CUI 没有虚线描边，按 12 点一段画短条 */
        cui_color lc = P.accent;
        for (float x = z.x + 16; x < z.x + z.w - 16; x += 12) {
            float w = MIN(6.0f, z.x + z.w - 16 - x);
            cui_draw_rect(ui, RECT(x, z.y, w, 2), CUI_CORNERS(0), lc);
            cui_draw_rect(ui, RECT(x, z.y + z.h - 2, w, 2), CUI_CORNERS(0), lc);
        }
        for (float y = z.y + 16; y < z.y + z.h - 16; y += 12) {
            float h = MIN(6.0f, z.y + z.h - 16 - y);
            cui_draw_rect(ui, RECT(z.x, y, 2, h), CUI_CORNERS(0), lc);
            cui_draw_rect(ui, RECT(z.x + z.w - 2, y, 2, h), CUI_CORNERS(0), lc);
        }
        float cx = z.x + z.w * 0.5f, cy = z.y + z.h * 0.5f - 18;
        cui_draw_circle(ui, V2(cx, cy), 30, P.accent_soft);
        icon_c(ui, ic[k], RECT(cx - 12, cy - 12, 24, 24), 24, P.accent);
        const char *t = k == 0 ? TR(attachImage) : TR(attachFile);
        const char *sub = k == 0 ? TR(v4AttachDropImageSub) : TR(v4AttachDropFileSub);
        float tw = text_w(ui, F_SEMI, 17, t, -1);
        draw_str(ui, F_SEMI, 17, cx - tw * 0.5f, cy + 38, 24, P.text, t, -1);
        float sw = text_w(ui, F_REG, 13, sub, -1);
        if (sw > z.w - 32) sw = z.w - 32;
        draw_line_ell(ui, F_REG, 13, cx - sw * 0.5f, cy + 64, 18, P.text2, sub, sw);
    }
}
void cp_build_drop(cui_ctx *ui, const vm_chat *c) {
    bool can = c && !c->peer_account_deleted && bridge_can_attach(g_ui.b);
    bool dragging = can && cui_file_drag_active(ui);
    int nd = cui_dropped_file_count(ui);
    cui_vec2 mp = cui_mouse_pos(ui);
    int zone = -1;
    if (drop_shown)
        for (int k = 0; k < 2; k++)
            if (in_rect(mp, dbg_drop[k])) zone = k;
    if (nd > 0 && can) {
        const char **paths = calloc((size_t)nd, sizeof *paths);
        int k = 0;
        for (int i = 0; paths && i < nd; i++) {
            const char *p = cui_dropped_file(ui, i);
            if (p) paths[k++] = p;
        }
        if (paths && k) cp_tray_add(paths, k, zone == 1);   /* 放在“以文件发送”上：发原图 */
        if (!paths) overlay_toast(TR(mediaFailureFileUnreadable), 0);
        free(paths);
    } else if (nd > 0) overlay_toast(TR(attachDeferredUnavailable), 0);   /* 不能发附件：不静默丢掉（T032 复核 L7） */
    drop_shown = false;
    if (!dragging || nd > 0) return;
    static drop_data dd;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL) {
        cui_canvas_result r = cui_canvas(ui, "drop", CUI_FILL, CUI_FILL, paint_drop, &dd, sizeof dd);
        float pad = 16, gap = 12, h = MAX(60.0f, (r.rect.h - pad * 2 - gap) * 0.5f);
        dd.z[0] = RECT(pad, pad, MAX(60.0f, r.rect.w - pad * 2), h);
        dd.z[1] = RECT(pad, pad + h + gap, dd.z[0].w, h);
        for (int k = 0; k < 2; k++) dbg_drop[k] = RECT(r.rect.x + dd.z[k].x, r.rect.y + dd.z[k].y, dd.z[k].w, dd.z[k].h);
        dd.hot = in_rect(mp, dbg_drop[0]) ? 0 : in_rect(mp, dbg_drop[1]) ? 1 : -1;
        drop_shown = r.rect.w > 0;
    }
}

/* ---- 待发送托盘（022 T032，设计稿 modal:upload，宽 440）：每行缩略图（图片）或扩展名徽标、名称、大小、移除；
 * 有图片时“发送原图”开关；正文；添加、取消、发送 ---- */
typedef struct { char name[256]; char size[32]; char ext[8]; cui_texture tex; int tw, th; cui_vec2 mouse; bool hovered; } trayrow_data;
static cui_rect trayrow_x(float w) { return RECT(w - 52, 10, 36, 36); }
static void paint_trayrow(cui_ctx *ui, cui_rect r, void *user) {
    const trayrow_data *d = user;
    cui_rect xb = trayrow_x(r.w);
    bool on_x = d->hovered && in_rect(d->mouse, xb);
    if (d->hovered && !on_x) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    cui_rect th = RECT(r.x + 20, r.y + 6, 44, 44);
    if (d->tex && d->tw > 0 && d->th > 0) {
        float as = (float)d->tw / (float)d->th;
        cui_rect uv = as > 1 ? RECT((1 - 1 / as) * 0.5f, 0, 1 / as, 1) : RECT(0, (1 - as) * 0.5f, 1, as);
        cui_draw_image(ui, d->tex, th, uv, CUI_CORNERS(8), CUI_RGB(0xffffff));
    } else {
        cui_draw_rect(ui, th, CUI_CORNERS(8), P.accent_soft);
        if (d->ext[0]) {
            float w = text_w(ui, F_SEMI, 11, d->ext, -1);
            draw_str(ui, F_SEMI, 11, th.x + (th.w - w) * 0.5f, th.y, th.h, P.accent, d->ext, -1);
        } else icon_c(ui, "file", th, 22, P.accent);
    }
    float x = r.x + 76, right = r.x + xb.x - 8;
    draw_line_ell(ui, F_SEMI, 15, x, r.y + 8, 20, P.text, d->name, right - x);
    draw_line_ell(ui, F_REG, 13, x, r.y + 29, 18, P.text2, d->size, right - x);
    cui_rect xr = RECT(r.x + xb.x, r.y + xb.y, xb.w, xb.h);
    if (on_x) cui_draw_circle(ui, V2(xr.x + 18, xr.y + 18), 18, P.bg_hover);
    icon_c(ui, "close", xr, 18, P.icon);
}
enum { DT_SEND, DT_CANCEL, DT_ADD, DT_ORIG, DT_N };
static cui_rect dbg_tray[DT_N];
static cui_rect dbg_tray_x[TRAY_MAX];
bool chat_debug_tray_rect(const char *what, cui_rect *out) {
    static const char *const names[DT_N] = { "send", "cancel", "add", "original" };
    cui_rect r = RECT(0, 0, 0, 0);
    for (int i = 0; i < DT_N; i++)
        if (strcmp(what, names[i]) == 0) r = dbg_tray[i];
    if (strncmp(what, "remove", 6) == 0) {
        int k = atoi(what + 6);
        if (k >= 0 && k < TRAY_MAX && k < tray_n) r = dbg_tray_x[k];
    }
    if (out) *out = r;
    return r.w > 0;
}
void cp_build_tray(cui_ctx *ui) {
    memset(dbg_tray, 0, sizeof dbg_tray);
    memset(dbg_tray_x, 0, sizeof dbg_tray_x);
    if (tray_open && !cp_same_room(tray_room)) cp_tray_close();
    if (!tray_open) {
        if (tray_n) cp_tray_close();   /* Esc / 点遮罩关掉的：放下文件 */
        return;
    }
    bool any_img = false, all_img = tray_n > 0;
    for (int i = 0; i < tray_n; i++) {
        bool im = name_is_image(tray_path[i]);
        any_img = any_img || im;
        all_img = all_img && im;
    }
    if (!overlay_modal_begin(ui, "attach-tray", all_img ? TR(v4AttachPhotosTitle) : TR(v4AttachFilesTitle), 440, &tray_open, false)) return;
    int remove = -1;
    bool add = false, cancel = false, send = false;
    cui_column(ui, .width = CUI_FILL) {
        cui_scroll(ui, .id = "tray-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(tray_n, 336))) cui_column(ui, .width = CUI_FILL) {
            for (int i = 0; i < tray_n; i++) {
                cui_push_id(ui, tray_path[i]);
                trayrow_data *st = cui_state(ui, cui_make_id(ui, "row"), sizeof(trayrow_data));
                /* 名字拷进画布数据：绘制在帧末，这一帧里移除 / 关闭托盘会先释放路径（ASan 报过） */
                trayrow_data d = { .mouse = st->mouse, .hovered = st->hovered };
                snprintf(d.name, sizeof d.name, "%s", path_base(tray_path[i]));
                bridge_format_size(tray_size[i], d.size, sizeof d.size);
                if (name_is_image(tray_path[i])) d.tex = msg_local_thumb(ui, tray_path[i], 96, &d.tw, &d.th);
                const char *dot = strrchr(d.name, '.');
                if (dot && strlen(dot + 1) < sizeof d.ext) {
                    for (size_t k = 0; dot[1 + k]; k++) d.ext[k] = (char)(dot[1 + k] >= 'a' && dot[1 + k] <= 'z' ? dot[1 + k] - 32 : dot[1 + k]);
                }
                cui_canvas_result r = cui_canvas(ui, "row", CUI_FILL, CUI_PX(56), paint_trayrow, &d, sizeof d);
                st->mouse = r.mouse;
                st->hovered = r.hovered;
                cui_pop_id(ui);
                cui_rect xb = trayrow_x(r.rect.w);
                dbg_tray_x[i] = RECT(r.rect.x + xb.x, r.rect.y + xb.y, xb.w, xb.h);
                if (in_rect(r.mouse, xb)) {
                    if (r.hovered) overlay_tooltip(0x7a470000u + (unsigned)i, dbg_tray_x[i], TR(attachRemove));
                    if (r.clicked) remove = i;
                }
            }
        }
        if (any_img) {
            cui_column(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4, .gap = 2) {
                ui_switch_row(ui, "tray-orig", TR(outgoingSendOriginal), &tray_original, false);
                dbg_tray[DT_ORIG] = cui_last_rect(ui);
                cui_text_ex(ui, TR(outgoingSendOriginalHint), &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.text3, .width = CUI_FILL });
            }
        }
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 8) {
            ui_input(ui, "tray-text", tray_text, sizeof tray_text, &(ui_input_opts){ .placeholder = TR(v4FwdNote) });
        }
        cui_row(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 20, .pad_bottom = 16, .gap = 10, .align = CUI_ALIGN_CENTER) {
            if (ui_icon_button(ui, "tray-add", "plus", TR(attachAdd), tray_n >= TRAY_MAX)) add = true;   /* 再添加（标题已是“添加附件”） */
            dbg_tray[DT_ADD] = cui_last_rect(ui);
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1)) {}
            if (ui_button(ui, "tray-cancel", TR(msgactCancel), NULL, UI_BTN_TEXT, CUI_FIT, false)) cancel = true;
            dbg_tray[DT_CANCEL] = cui_last_rect(ui);
            if (ui_button(ui, "tray-send", TR(attachSend), "send", UI_BTN_ACCENT, CUI_FIT, tray_n == 0)) send = true;
            dbg_tray[DT_SEND] = cui_last_rect(ui);
        }
    }
    overlay_modal_end(ui);
    if (remove >= 0 && remove < tray_n) {
        free(tray_path[remove]);
        memmove(&tray_path[remove], &tray_path[remove + 1], sizeof tray_path[0] * (size_t)(tray_n - remove - 1));
        memmove(&tray_size[remove], &tray_size[remove + 1], sizeof tray_size[0] * (size_t)(tray_n - remove - 1));
        tray_path[--tray_n] = NULL;
        if (!tray_n) cp_tray_close();
    }
    if (cancel) cp_tray_close();
    else if (send) tray_send();
    else if (add) cp_pick_files(tray_media);   /* 系统选择框阻塞到选完；返回后 CUI 输入状态已重置 */
}
