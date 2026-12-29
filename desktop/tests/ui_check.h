/* ui_tests 的断言宏（ui_tests.c 与 ui_bridge_tests.c 共用）。 */
#pragma once
#include <stdio.h>
#include <string.h>

extern int g_fail, g_checks;
#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_fail++;                                                            \
            fprintf(stderr, "  失败 %s:%d：%s\n", __FILE__, __LINE__, #cond);   \
        }                                                                        \
    } while (0)
#define CHECK_STR(a, b)                                                                       \
    do {                                                                                      \
        const char *a_ = (a), *b_ = (b);                                                      \
        g_checks++;                                                                           \
        if (!a_ || strcmp(a_, b_) != 0) {                                                     \
            g_fail++;                                                                         \
            fprintf(stderr, "  失败 %s:%d：%s\n    实际 [%s]\n    期望 [%s]\n", __FILE__, __LINE__, \
                    #a, a_ ? a_ : "(null)", b_);                                              \
        }                                                                                     \
    } while (0)

void test_jsonl(void);
/* 022 T041（ui_groups_tests.c） */
void test_bridge_t041_lists(void);
void test_bridge_t041_room_lists(void);
void test_bridge_t041_edit_ops(void);
void test_bridge_t041_members(void);
void test_bridge_d15_bans(void);
void test_bridge_d15_bans_more(void);
void test_bridge_d13_mention(void);
void test_unicode_mention(void);
void test_bridge_t041_links(void);
void test_bridge_t041_reviews(void);
void test_bridge_t041_leave(void);
void test_bridge_t041_failures(void);
void test_bridge_t041_privacy(void);
void test_bridge_member_message_perm(void);
void test_bridge_avatar_sources(void);
void test_bridge_remark_refreshes_chat_title(void);
void test_bridge_fr027_send_check(void);
void test_bridge_t035_poll(void);
void test_bridge_poll_many_one_frame(void);
void test_bridge_t035_search(void);
void test_bridge_t036_global_search(void);
void test_bridge_t035_translate(void);
void test_bridge_translate_target_from_settings(void);
void test_bridge_auto_translate_visible_and_filter(void);
void test_bridge_send_translation(void);
void test_bridge_send_translation_original(void);
void test_bridge_t035_link_clear(void);
void test_bridge_format(void);
void test_fake_fixture_errors(void);
void test_bridge_convert(void);
void test_bridge_generation(void);
void test_bridge_room_switch(void);
void test_bridge_status_skew(void);
void test_fake_core_flow(void);
/* 022 T022 / T023 */
void test_bridge_day_label(void);
void test_bridge_draft_summary(void);
void test_bridge_folder_match(void);
void test_bridge_unread_anchor(void);
void test_bridge_t022_list(void);
void test_bridge_folders(void);
void test_qr_png_save(void);
void test_bridge_t030_rules(void);
void test_bridge_t030_flow(void);
void test_bridge_t030_events(void);
void test_bridge_t030_review(void);
void test_bridge_t030_forbidden_notice(void);
void test_bridge_events(void);
void test_bridge_t023_timeline(void);
void test_bridge_drafts(void);
void test_bridge_review_fixes(void);
void test_bridge_edit(void);
void test_bridge_last_delivery(void);
void test_bridge_edit_review(void);
void test_bridge_t031_roles(void);
void test_bridge_t031_member_pin(void);
void test_bridge_link_badge(void);
void test_bridge_t031_profile(void);
void test_bridge_t031_reactions(void);
void test_bridge_t031_pins(void);
void test_bridge_t031_favorites(void);
void test_bridge_t031_reads(void);
void test_bridge_t031_jump(void);
void test_bridge_t031_lifetime(void);
void test_bridge_t031_review(void);
void test_bridge_room_switch_cancels_extras(void);
void test_bridge_t030_quote(void);
void test_bridge_t030_forward(void);
void test_bridge_t030_forward_sel(void);
void test_bridge_t030_forward_review(void);
void test_bridge_t030_forward_review2(void);
void test_bridge_t032_upload(void);
void test_bridge_t032_download(void);
void test_bridge_t032_mixed(void);
void test_bridge_placeholder_i18n(void);
void test_bridge_t032_review(void);
/* ui_comp_tests.c（022 T090 基础组件纯逻辑） */
void test_ov_place_point(void);
void test_ov_place_around(void);
void test_ov_menu_nav(void);
void test_ov_shortcut(void);
void test_ov_close(void);
void test_ov_tip(void);
void test_ov_redraw_gate(void);
void test_motion_logic(void);
void test_vlist_basic(void);
void test_vlist_large(void);
void test_vscrollbar(void);
void test_comp_logic(void);
/* ui_editor_tests.c（T091） */
void test_editor_grapheme(void);
void test_editor_delete(void);
void test_editor_move_select(void);
void test_editor_undo(void);
void test_editor_ime(void);
void test_editor_enter_rules(void);
void test_editor_up_edit_last(void);
void test_editor_clipboard(void);
void test_editor_wrap(void);
void test_editor_vertical(void);
void test_editor_mention(void);
void test_editor_misc(void);
void test_editor_review(void);
/* ui_image_tests.c（T092） */
void test_image_fit(void);
void test_image_orient(void);
void test_image_unpremultiply(void);
void test_image_decode_jpeg_orientation(void);
void test_image_decode_scaled_upright(void);
void test_image_decode_png_alpha(void);
void test_image_decode_huge(void);
void test_image_decode_formats(void);
void test_image_decode_errors(void);
void test_image_core_decoder(void);
void test_image_decode_threads(void);
/* ui_media_av_tests.c（T095 平台音视频层） */
void test_media_pure(void);
void test_media_probe(void);
void test_media_frame_thumb(void);
void test_media_aac_encode(void);
void test_media_player(void);
void test_imglru_budget(void);
void test_imglru_failures(void);
/* ui_router_tests.c（T020 / T021 路由、登录状态机、外壳列宽、已读上报） */
void test_router_start(void);
void test_router_login(void);
void test_router_login_failures(void);
void test_router_classify(void);
void test_router_server_message(void);
void test_router_register(void);
void test_router_qr(void);
void test_router_session_end(void);
void test_router_upgrade(void);
void test_router_diag_prefs(void);
void test_router_remembered(void);
void test_shell_layout(void);
void test_bridge_read_update(void);
/* T020/T021 独立复核 */
void test_router_hidden_diagnostics(void);
void test_router_ws_stop_reasons(void);
void test_router_logout_refused(void);
void test_router_qr_switch_signing_in(void);
void test_router_qr_start_failed(void);
void test_router_diag_reopen_prefs_fail(void);
void test_router_resolve_lang(void);
void test_router_redeem_zh_language(void);
void test_bridge_blocked_relabel(void);
/* 022 T040（ui_friends_tests.c） */
void test_bridge_t040_lists(void);
void test_bridge_t040_avatar_src(void);
void test_bridge_t040_ops(void);
void test_bridge_t040_qr_report_reset(void);
void test_bridge_t040_unsupported(void);
void test_bridge_t040_guards(void);
/* 022 T050 本机部分、T053（ui_settings_tests.c） */
void test_settings_proxy_parse(void);
void test_settings_font_and_bytes(void);
void test_settings_update_view(void);
void test_settings_install_and_logs(void);
void test_settings_router(void);
void test_bridge_t040_review(void);
void test_bridge_friend_withdraw_policy(void);
void test_bridge_t032_fixround(void);
/* ui_media_tests.c（022 T033 / T034） */
void test_viewer_logic(void);
void test_viewer_local_px(void);
void test_lthumb(void);
void test_open_policy(void);
void test_near_view(void);
void test_recent_format(void);
void test_sticker_json(void);
void test_bridge_media(void);
void test_bridge_asr_and_wav(void);
/* 待修清单延后低危项回归（ui_lowfix_tests.c） */
void test_lowfix_us_grow(void);
void test_lowfix_policy_race(void);
void test_lowfix_card_link(void);
void test_lowfix_idlist(void);
void test_lowfix_idlist_oom(void);
void test_lowfix_fake_folders_oom(void);
void test_lowfix_acct_tmp_files(void);
void test_lowfix_me_grow(void);
void test_lowfix_stkpack_bounds(void);
void test_lowfix_recent_sticker_cap(void);
void test_lowfix_debounce(void);
void test_lowfix_imglru_forget_failed(void);
