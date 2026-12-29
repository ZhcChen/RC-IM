/* chatly_core 单测入口：core_tests [测试名…]（不给则全部运行）。夹具从可执行文件旁的 test-fixtures/ 读取。
 * 环境变量（desktop/tools/run-tests.sh 并行分片用）：
 * - CHATLY_TEST_SHARD=k/n：只跑序号 i % n == k 的测试（与测试名参数同时给时取交集）；
 * - CHATLY_TEST_TIMES=1：每个测试结束后输出一行 "[time] <ms> <测试名>"，供找出最慢的用例。 */
#include <stdlib.h>

#include "test.h"
#include "thread.h"

int t_checks, t_failures;
const char *t_fixtures_dir = "test-fixtures";

void test_sha1(void);
void test_base64(void);
void test_random(void);
void test_ws_accept(void);
void test_ws_header_roundtrip(void);
void test_ws_header_rejects(void);
void test_ws_mask(void);
void test_version(void);
void test_json_ws_fixture(void);
void test_ws_loopback(void);
void test_ws_handshake_failures(void);
void test_ws_timeout(void);
void test_ws_abort(void);
void test_core_http_and_events(void);
void test_core_ws_echo(void);
void test_core_destroy_aborts_inflight(void);
void test_time_parse(void);
void test_enums(void);
void test_ws_fixture_events(void);
void test_api_contract_fixtures(void);
void test_lossy_decoding(void);
void test_arena(void);
void test_ws_flood_honors_deadline(void);
void test_ws_protocol_violations(void);
void test_ws_trickle(void);
void test_ws_close_without_reply(void);
void test_utf8(void);
void test_ws_fragment_flood(void);
void test_ws_message_limit(void);
void test_net_http(void);
void test_ws_close_codes(void);
void test_ws_idle_beyond_timeout(void);
void test_kvlog_basic(void);
void test_kvlog_crash_every_offset(void);
void test_kvlog_bitflip(void);
void test_kvlog_format_guard(void);
void test_kvlog_compaction(void);
void test_store_account(void);
void test_store_10k_perf(void);
void test_crc32(void);
void test_kvlog_random_model(void);
void test_kvlog_read_error_keeps_data(void);
void test_kvlog_zero_header(void);
void test_kvlog_compaction_failure(void);
void test_kvlog_write_and_truncate_fail(void);
void test_store_lock(void);
void test_file_read_all_readonly(void);
void test_remove_tree_top_link(void);
void test_store_delete_no_tombstone(void);
void test_store_long_path(void);
void test_store_delete_leftover_tomb(void);
void test_prefs_defaults_roundtrip(void);
void test_prefs_auto_download(void);
void test_prefs_validation(void);
void test_prefs_lenient_load(void);
void test_prefs_unknown_keys(void);
void test_prefs_corrupt_file(void);
void test_prefs_write_failure_retry(void);
void test_account_prefs(void);
void test_core_prefs(void);
void test_prefs_peek(void);
void test_core_set_language(void);
void test_prefs_unreadable(void);
void test_prefs_edge_docs(void);
void test_account_prefs_limits(void);
void test_core_prefs_io(void);

void test_net_cancel(void);
void test_api_headers(void);
void test_api_errors(void);
void test_api_envelope(void);
void test_api_transport(void);
void test_api_path_template(void);
void test_api_failure_log(void);
void test_core_api_cancel(void);
void test_net_proxy_modes(void);
void test_core_proxy_switch(void);
void test_net_proxy_system(void);
void test_net_download_to_file(void);
void test_net_upload_put(void);
void test_net_header_parsing(void);
void test_sha256(void);
void test_xfer_basics(void);
void test_xfer_put(void);
void test_xfer_multipart(void);
void test_xfer_download(void);
void test_auth_core_flow(void);
void test_auth_singleflight(void);
void test_auth_agreement(void);
void test_qr_coreimage_fixtures(void);
void test_qr_structure(void);
void test_qr_capacity(void);
void test_qr_penalty(void);
void test_log_redact(void);
void test_log_line_format(void);
void test_log_rotation(void);
void test_log_retention(void);
void test_log_threads(void);
void test_log_export_zip(void);
void test_log_line_hardening(void);
void test_log_odd_files(void);
void test_ws_peer_close(void);
void test_json_parse_valid(void);
void test_json_parse_invalid(void);
void test_json_writer(void);
void test_json_doubles_roundtrip(void);
void test_json_locale_independent(void);
void test_json_fixture_roundtrip(void);
void test_json_locale_concurrent(void);
void test_remember_fixture_blobs(void);
void test_remember_swift_store_file(void);
void test_remember_roundtrip_perms(void);
void test_remember_atomic_replace(void);
void test_remember_corrupt_files(void);
void test_remember_corrupt_blobs(void);
void test_remember_env_isolation(void);
void test_remember_normalization(void);
void test_remember_history(void);
void test_core_remember(void);
void test_default_data_dir(void);
void test_db_time_us(void);
void test_db_chats(void);
void test_db_msgs_dedup_paging(void);
void test_db_pending_confirm(void);
void test_db_confirm_crash(void);
void test_db_truncate(void);
void test_db_no_persist(void);
void test_db_read_mirror_no_persist(void);
void test_db_drafts(void);
void test_db_translations(void);
void test_db_caps(void);
void test_db_format_and_lock(void);
void test_db_crash_truncation(void);
void test_db_concurrency(void);
void test_db_core_user_prefs(void);
void test_db_perf(void);
void test_ws_backoff_policy(void);
void test_ws_session_core_flow(void);
void test_ws_session_reconnect(void);
void test_ws_session_restart_loop_not_instant(void);
void test_ws_session_heartbeat(void);
void test_ws_session_auth_refresh(void);
void test_ws_session_refresh_transient(void);
void test_ws_session_stop_conditions(void);
void test_ws_session_malicious(void);
void test_ws_session_reconnect_now(void);
void test_ws_session_qr_anonymous(void);
void test_ws_session_qr_secret(void);
void test_ws_session_core_ended(void);
void test_ws_session_destroy_inflight(void);
void test_ws_review_session_end_db(void);
void test_ws_review_logout_race(void);
void test_ws_review_refresh_cancel(void);
void test_ws_review_relogin_fast(void);
void test_ws_review_refreshed_flag(void);
void test_ws_review_policy_msg(void);
void test_ws_review_gaps(void);
void test_ws_review_event_cap(void);
void test_ws_review_stop_before(void);
void test_ws_review_resumed_resets(void);
void test_ws_join_partial_reject(void);
void test_ws_join_deadline_batch(void);
void test_ws_join_reconnect_drops(void);
void test_ws_join_session_switch(void);
void test_ws_join_readd_dup(void);
void test_ws_join_batch_dedup(void);
void test_ws_join_late_reply_orphan(void);
void test_ws_join_ambiguous_text(void);
void test_ws_join_orphan_resend_on_drop(void);
void test_ws_join_readd_resend(void);
void test_remember_limits(void);
void test_remember_nomem_keeps_password(void);
void test_private_write_concurrent(void);
void test_db_scrub_retry(void);
void test_db_wipe_files(void);
void test_db_chat_last_encrypted(void);
void test_db_tr_rules(void);
void test_db_confirm_no_orphan(void);
void test_db_outbox_transient(void);
void test_db_compact_after_delete(void);
void test_db_drafts_clear_fault(void);
void test_db_core_switch_account(void);
void test_db_core_end_passive(void);
void test_remember_order_persists(void);
void test_remember_load_truncates_history(void);
void test_remember_load_nomem(void);
void test_remember_partial_write_no_orphan(void);
void test_remember_pw_fail_then_retry(void);
void test_remember_retry_reports_truth(void);
void test_remember_unreadable_no_overwrite(void);
void test_remember_dangling_link(void);
void test_remember_record_fail_then_account_write(void);
void test_db_caches_clear_retry(void);
void test_db_scrub_pending_only(void);
void test_db_tr_index(void);
void test_db_compact_retry(void);
void test_db_chats_compact(void);
void test_db_drafts_backoff(void);
void test_db_r3_open_wipe_keeps_pending(void);
void test_db_r3_busy_mark_keeps_pending(void);
void test_db_r3_tr_unavailable(void);
void test_db_r3_flush_and_replace_compact(void);
void test_db_r3_chats_due(void);
void test_db_r3_idle_timer(void);
void test_db_r3_lru_compact(void);
void test_db_r3_encrypted_now(void);
void test_db_r4_logout_retry_full(void);
void test_db_r4_orphan_pending(void);
/* T017 */
void test_policy_edition(void);
void test_policy_parse(void);
void test_policy_expiry(void);
void test_policy_retention(void);
void test_policy_db_rewrite(void);
void test_policy_db_rewrite_preview_retry(void);
void test_policy_core_flow(void);
void test_policy_core_invalid_no_purge(void);
void test_policy_core_purge_disk(void);

/* T079 视图快照 */
void test_snap_build_chats(void);
void test_snap_build_timeline(void);
void test_snap_publish_generation(void);
void test_snap_stress(void);
void test_snap_db_load(void);
void test_snap_core_api(void);
void test_snap_cache_unblocked_by_worker(void);
void test_snap_precache_never_drops_authoritative(void);
void test_snap_open_room_concurrent_cache_and_server(void);
void test_snap_r_window_has_more(void);
void test_snap_r_viewed_not_evicted(void);
void test_snap_r_closed_not_revived(void);
void test_snap_r_nomem(void);
void test_snap_r_fixture_api(void);
void test_snap_r2_review(void);
void test_snap_gen_order(void);
/* T074 扫码登录 */
void test_qrl_create_failures(void);
void test_qrl_poll_and_redeem(void);
void test_qrl_ws_accelerates(void);
void test_qrl_subscribe_secret(void);
void test_qrl_no_secret_legacy(void);
void test_qrl_expiry_renewal(void);
void test_qrl_consumed_push(void);
void test_qrl_push_redacted_then_get(void);
void test_qrl_push_no_code_single_get(void);
void test_qrl_cancel(void);
void test_qrl_cancel_confirmed_burns(void);
void test_qrl_redeem_failures(void);
void test_qrl_late_events(void);
void test_qr_login_core_flow(void);
void test_qr_login_core_interleave(void);
void test_qr_login_core_cancel_redeem(void);
void test_qr_login_matrix(void);
void test_qr_login_core_upgrade(void);
void test_update_rules(void);
void test_update_check_download(void);
void test_update_verify_failures(void);
void test_update_resume_cancel(void);
void test_update_schedule(void);
void test_update_required_and_repack(void);
void test_update_inflight_status(void);
/* T080 会话列表同步 */
void test_cs_cache_then_server(void);
void test_cs_fail_keeps_cache(void);
void test_cs_ops_optimistic(void);
void test_cs_ops_superseded_cancel(void);
void test_cs_logout_invalidates(void);
void test_cs_ws_events(void);
void test_cs_typing(void);
/* D14 输入状态 */
void test_typing_output(void);
void test_typing_privacy(void);
void test_typing_display(void);
void test_typing_capacity(void);
void test_cs_auto_download(void);
void test_cs_auto_download_room(void);
void test_cs_auto_download_long_path(void);
void test_cs_folders_archive_readall(void);
void test_cs_settings_runtime(void);
void test_cs_r_open_room_joined(void);
void test_cs_r_ws_events_more(void);
void test_cs_r_ops_more(void);
void test_cs_r_login_rooms_settings(void);
/* T083 已读与未读 */
void test_rs_conditions(void);
void test_rs_throttle_coalesce(void);
void test_rs_retry_recover(void);
void test_rs_retry_ws_ready(void);
void test_rs_switch_drops(void);
void test_rs_ws_watermarks(void);
void test_rs_marked_unread(void);
void test_rs_details(void);
void test_rs_relay_only(void);
void test_rs_detached_window(void);
void test_rs_retry_cleared(void);
void test_rs_applied_list(void);
void test_rs_unit_retry_policy(void);
void test_rs_unit_retry_targets(void);
void test_rs_unit_session(void);
void test_rs_unit_cross_activation(void);
void test_rs_unit_peer_index(void);
void test_rs_first_skip_edges(void);
void test_rs_target_skips_deleted(void);
void test_rs_applied_same_time(void);
void test_rs_applied_trailing_own_sys(void);
void test_cs_own_receipt_override(void);
void test_cs_receipt_r8(void);
void test_cs_receipt_r8_sync(void);
void test_cs_receipt_r8_tl_ahead(void);
void test_cs_receipt_r8_pending(void);
void test_rs_mark_read_ops(void);
void test_ws_join_settle_resync(void);
void test_ws_join_timeout_resync(void);
void test_ws_join_sync_coalesce(void);
/* T081 时间线同步 */
void test_tl_open_cache_then_server(void);
void test_tl_open_no_cache_and_short_page(void);
void test_tl_open_page_covers_unread(void);
void test_tl_older_paging(void);
void test_tl_older_failure_and_fallback(void);
void test_tl_jump_and_newer(void);
void test_tl_window_limit(void);
void test_tl_late_results(void);
void test_tl_cutoff(void);
void test_tl_realtime_and_seq_gap(void);
void test_tl_catchup_undecodable(void);
void test_tl_reconnect_overflow(void);
void test_tl_since_fallback(void);
void test_tl_unsynced_gap_noseq(void);
void test_tl_open_gap_catchup_fail(void);
void test_tl_edit_and_hooks(void);
void test_tl_normalize_ws(void);
void test_tl_rooms(void);
void test_tl_open_empty_page(void);
void test_tl_detached_incoming(void);
void test_tl_r_jump_overlap_no_hole(void);
void test_tl_r_cancel_queued_older(void);
void test_tl_r_superseded_loading(void);
void test_tl_close_cancels_inflight_open(void);
void test_tl_r_lru_follows_view(void);
void test_tl_r_lru_drop_held(void);
void test_tl_r_reload_keeps_local_id(void);
void test_tl_r_reopen_epoch(void);
void test_tl_r_empty_page_relay(void);
void test_tl_r_gap_stale_retry(void);
void test_tl_r_retry_two_rooms(void);
void test_tl_r_since_by_seq(void);
void test_tl_r_reset_after_publish(void);
void test_tl_r_overflow_short_page(void);
void test_tl_r_room_id_chars(void);
void test_tl_open_fail_autoretry(void);
void test_tl_priority_and_cancel_low_prio(void);
void test_send_text_ok(void);
void test_send_parts_and_validation(void);
void test_send_server_error_retry_discard(void);
void test_send_timeout_nonidempotent(void);
void test_send_timeout_idempotent_autoretry(void);
void test_send_broadcast_before_receipt(void);
void test_send_receipt_before_broadcast(void);
void test_send_cancel(void);
void test_send_session_switch(void);
void test_send_restore_after_restart(void);
void test_send_forward(void);
void test_send_original_text(void);
void test_send_relay_pending_in_memory(void);
void test_send_local_id(void);
void test_send_reauth_401(void);
void test_send_session_changed_in_flight(void);
void test_send_worker_not_blocked(void);
void test_send_unit_rules(void);
void test_send_unit_mode_gate(void);
void test_send_rooms_independent(void);
void test_send_reconcile_yields(void);
void test_send_join_backfill(void);
void test_send_mode_known_late(void);
void test_send_unit_threads_and_takeover(void);
void test_send_many_rooms_hung(void);
/* 023 T006 兑换码与我的订阅 */
void test_redeem_normalize(void);
void test_redeem_classify(void);
void test_redeem_retry_after_starts_at(void);
void test_redeem_plans_parse(void);
void test_redeem_unit_session(void);
void test_redeem_core_success(void);
void test_redeem_core_errors(void);
void test_redeem_core_timeout_cancel(void);
void test_redeem_core_session_switch(void);

/* 022 T092 图片管线 */
void test_img_key(void);
void test_img_download_decode(void);
void test_img_failures(void);
void test_img_resign(void);
void test_img_link_preview(void);
void test_img_coalesce(void);
void test_img_cancel(void);
void test_img_eviction_lru(void);
void test_cache_core(void);
void test_cachemgmt_scan_clear(void);
void test_cachemgmt_item_dir(void);
void test_img_avatar_ttl(void);
void test_img_accounts(void);
void test_img_logout_cancels(void);
void test_img_no_decoder(void);
void test_img_decode_in_flight(void);
void test_qr_login_core_images(void);
void test_img_file_vanished(void);
void test_img_wipe_retry(void);
void test_img_wipe_busy(void);
void test_img_dir_vanished(void);
void test_img_bad_last_ok(void);
void test_img_stale_fallback(void);
void test_img_corrupt_pinned(void);
void test_img_sign_cache_rules(void);
void test_img_ttl_pinned(void);
void test_img_index_reload(void);

#define T(name) { #name, name }
/* 022 T084 撤回删除对账 */
void test_md_unit_mark(void);
void test_md_unit_quote_peer_kind(void);
void test_md_unit_session(void);
void test_md_recall_single(void);
void test_md_recall_batch(void);
void test_md_retained_zh(void);
void test_md_hide(void);
void test_md_history_cleared(void);
void test_md_peer_events(void);
void test_md_chat_delete(void);
void test_md_offline_reconcile(void);
void test_md_reconcile_retry(void);
void test_md_reconcile_retry_kinds(void);
void test_md_reconcile_pages(void);
void test_md_review_recall(void);
void test_md_reconcile_review(void);
void test_md_cancel(void);
void test_md_concurrent(void);
void test_edit_unit_patch(void);
void test_edit_check(void);
void test_edit_unit_session(void);
void test_edit_success(void);
void test_edit_original_text(void);
void test_edit_unit_patch_original(void);
void test_edit_closed_room(void);
void test_chat_row_delivery_skew(void);
void test_edit_out_of_window(void);
void test_edit_deleted_patch(void);
void test_edit_fail(void);
void test_edit_cancel(void);
void test_edit_concurrent(void);
void test_draft_basic(void);
void test_draft_lifecycle(void);
void test_draft_concurrent(void);
void test_chat_row_delivery(void);
void test_chat_row_pending_unit(void);
void test_chat_row_pending_receipt(void);
void test_chat_row_summary_server(void);
void test_mx_pure(void);
void test_mx_reaction_toggle(void);
void test_mx_reaction_ws(void);
void test_mx_session(void);
void test_mx_pins(void);
void test_mx_favorites(void);
void test_mx_mention_all(void);
void test_mention_hits(void);
void test_mention_decode_message(void);
void test_mention_decode_chat(void);
void test_mention_landing(void);
void test_mention_recount(void);
void test_mention_next(void);
void test_mention_match_member(void);
void test_rs_mentions(void);
void test_attach_pure(void);
void test_attach_imgcodec(void);
void test_attach_upload_direct(void);
void test_attach_upload_resign(void);
void test_attach_upload_fail_policy(void);
void test_attach_upload_multipart(void);
void test_attach_upload_image(void);
void test_attach_upload_session_switch(void);
void test_attach_download(void);
void test_attach_download_resume_cancel(void);
void test_attach_bg_queue_cap(void);
void test_attach_review_pure(void);
void test_attach_review_download(void);
void test_attach_review_upload(void);
void test_attach_review_image_precheck(void);
void test_attach_review_kill(void);
void test_attach_review_rename_restore(void);
void test_attach_thumbnail(void);
void test_attach_media_probe(void);
void test_attach_runtime_gate(void);
void test_attach_policy_rules(void);
void test_attach_restore(void);
void test_fr_remark_norm(void);
void test_fr_unit_limits(void);
void test_fr_context_json(void);
void test_fr_friends_cache(void);
void test_fr_session_isolation(void);
void test_fr_search(void);
void test_fr_requests(void);
void test_fr_remark_delete_chat(void);
void test_fr_blocked(void);
void test_fr_qr(void);
void test_fr_report(void);
void test_fr_ws(void);
void test_gp_pure(void);
void test_gp_unit_limits(void);
void test_gp_my_groups(void);
void test_gp_create(void);
void test_gp_manage(void);
void test_gp_leave_dissolve(void);
void test_gp_members(void);
void test_gp_invitations(void);
void test_gp_join_links(void);
void test_stk_object_key(void);
void test_stk_packs(void);
void test_stk_cache_limits(void);
void test_stk_send(void);
void test_stk_fallback(void);
void test_stk_cancel(void);
void test_stk_send_original(void);
void test_us_pure(void);
void test_us_unit(void);
void test_us_core(void);
void test_us_ws(void);
void test_ct_pure(void);
void test_ct_core(void);
void test_ct_poll_push(void);
void test_ac_pure(void);
void test_ac_core(void);
void test_gunzip_roundtrip(void);
void test_asr_pure_and_cache(void);
void test_tl_rec_retryable(void);
void test_tl_unc_and_json(void);
void test_passive_relogin_and_switch(void);
void test_pf_role_from(void);
void test_pf_unit_session(void);
void test_pf_user_friend_and_stranger(void);
void test_pf_user_fail(void);
void test_pf_presence(void);
void test_pf_group_load(void);
void test_pf_group_large(void);
void test_pf_cancel_and_isolation(void);
void test_pf_group_ws(void);
void test_pf_group_reconnect(void);
void test_pf_group_policy(void);
void test_pf_room_media(void);
void test_pf_concurrent(void);
void test_pf_reload_coalesce(void);
void test_pf_unit_limits(void);
static const struct {
    const char *name;
    void (*fn)(void);
} TESTS[] = {
    T(test_sha1), T(test_base64), T(test_random), T(test_ws_accept), T(test_ws_header_roundtrip),
    T(test_ws_header_rejects), T(test_ws_mask), T(test_version),
    T(test_json_ws_fixture), T(test_ws_loopback), T(test_ws_handshake_failures),
    T(test_ws_timeout), T(test_ws_abort), T(test_core_http_and_events), T(test_core_ws_echo),
    T(test_core_destroy_aborts_inflight), T(test_time_parse), T(test_enums), T(test_ws_fixture_events),
    T(test_api_contract_fixtures), T(test_lossy_decoding), T(test_arena),
    T(test_ws_flood_honors_deadline), T(test_ws_protocol_violations), T(test_ws_trickle),
    T(test_ws_close_without_reply), T(test_utf8), T(test_ws_fragment_flood), T(test_ws_message_limit), T(test_net_http), T(test_net_cancel), T(test_api_headers), T(test_api_errors), T(test_api_envelope), T(test_api_transport), T(test_api_path_template), T(test_api_failure_log), T(test_core_api_cancel), T(test_net_proxy_modes), T(test_core_proxy_switch), T(test_net_proxy_system), T(test_net_download_to_file), T(test_net_upload_put), T(test_net_header_parsing), T(test_sha256), T(test_xfer_basics), T(test_xfer_put), T(test_xfer_multipart), T(test_xfer_download), T(test_auth_core_flow), T(test_auth_singleflight), T(test_auth_agreement), T(test_qr_coreimage_fixtures), T(test_qr_structure), T(test_qr_capacity), T(test_qr_penalty), T(test_ws_close_codes), T(test_ws_idle_beyond_timeout),
    T(test_kvlog_basic), T(test_kvlog_crash_every_offset), T(test_kvlog_bitflip), T(test_kvlog_format_guard), T(test_kvlog_compaction), T(test_store_account), T(test_store_10k_perf), T(test_crc32), T(test_kvlog_random_model), T(test_kvlog_read_error_keeps_data), T(test_kvlog_zero_header), T(test_kvlog_compaction_failure), T(test_kvlog_write_and_truncate_fail), T(test_store_lock), T(test_file_read_all_readonly), T(test_remove_tree_top_link), T(test_store_delete_no_tombstone), T(test_store_long_path), T(test_store_delete_leftover_tomb), T(test_log_redact), T(test_log_line_format), T(test_log_rotation), T(test_log_retention), T(test_log_threads), T(test_log_export_zip), T(test_log_line_hardening), T(test_log_odd_files), T(test_prefs_defaults_roundtrip), T(test_prefs_auto_download), T(test_prefs_validation), T(test_prefs_lenient_load), T(test_prefs_unknown_keys), T(test_prefs_corrupt_file), T(test_prefs_write_failure_retry), T(test_account_prefs), T(test_core_prefs), T(test_prefs_peek), T(test_core_set_language), T(test_prefs_unreadable), T(test_prefs_edge_docs), T(test_account_prefs_limits), T(test_core_prefs_io), T(test_ws_peer_close),
    T(test_json_parse_valid), T(test_json_parse_invalid), T(test_json_writer), T(test_json_doubles_roundtrip),
    T(test_json_locale_independent), T(test_json_fixture_roundtrip), T(test_json_locale_concurrent),
    T(test_remember_fixture_blobs), T(test_remember_swift_store_file), T(test_remember_roundtrip_perms), T(test_remember_atomic_replace), T(test_remember_corrupt_files), T(test_remember_corrupt_blobs), T(test_remember_env_isolation), T(test_remember_normalization), T(test_remember_history), T(test_core_remember), T(test_default_data_dir),
    T(test_db_time_us), T(test_db_chats), T(test_db_msgs_dedup_paging), T(test_db_pending_confirm), T(test_db_confirm_crash), T(test_db_truncate), T(test_db_no_persist), T(test_db_read_mirror_no_persist), T(test_db_drafts), T(test_db_translations), T(test_db_caps), T(test_db_format_and_lock), T(test_db_crash_truncation), T(test_db_concurrency), T(test_db_core_user_prefs), T(test_db_perf),
    T(test_ws_backoff_policy), T(test_ws_session_core_flow), T(test_ws_session_reconnect), T(test_ws_session_restart_loop_not_instant), T(test_ws_session_heartbeat),
    T(test_ws_session_auth_refresh), T(test_ws_session_refresh_transient), T(test_ws_session_stop_conditions),
    T(test_ws_session_malicious), T(test_ws_session_reconnect_now), T(test_ws_session_qr_anonymous), T(test_ws_session_qr_secret),
    T(test_ws_session_core_ended), T(test_ws_session_destroy_inflight),
    T(test_remember_limits), T(test_remember_nomem_keeps_password), T(test_private_write_concurrent),
    T(test_db_scrub_retry), T(test_db_wipe_files), T(test_db_chat_last_encrypted), T(test_db_tr_rules), T(test_db_confirm_no_orphan), T(test_db_outbox_transient), T(test_db_compact_after_delete), T(test_db_drafts_clear_fault), T(test_db_core_switch_account), T(test_db_core_end_passive),
    T(test_remember_order_persists), T(test_remember_load_truncates_history), T(test_remember_load_nomem), T(test_remember_partial_write_no_orphan), T(test_remember_pw_fail_then_retry), T(test_remember_retry_reports_truth), T(test_remember_unreadable_no_overwrite), T(test_remember_dangling_link), T(test_remember_record_fail_then_account_write),
    
    T(test_db_caches_clear_retry), T(test_db_scrub_pending_only), T(test_db_tr_index), T(test_db_compact_retry), T(test_db_chats_compact), T(test_db_drafts_backoff),
    /* T076 复核 */
    T(test_ws_review_session_end_db), T(test_ws_review_logout_race), T(test_ws_review_refresh_cancel),
    T(test_ws_review_relogin_fast), T(test_ws_review_refreshed_flag), T(test_ws_review_policy_msg),
    T(test_ws_review_gaps), T(test_ws_review_event_cap), T(test_ws_review_stop_before), T(test_ws_review_resumed_resets), T(test_ws_join_partial_reject), T(test_ws_join_deadline_batch), T(test_ws_join_reconnect_drops),
    T(test_ws_join_session_switch), T(test_ws_join_readd_dup), T(test_ws_join_batch_dedup), T(test_ws_join_late_reply_orphan), T(test_ws_join_ambiguous_text),
    T(test_ws_join_orphan_resend_on_drop), T(test_ws_join_readd_resend),
    /* T078 第三轮复核 */
    T(test_db_r3_open_wipe_keeps_pending), T(test_db_r3_busy_mark_keeps_pending), T(test_db_r3_tr_unavailable), T(test_db_r3_flush_and_replace_compact),
    T(test_db_r3_chats_due), T(test_db_r3_idle_timer), T(test_db_r3_lru_compact), T(test_db_r3_encrypted_now),
    T(test_db_r4_logout_retry_full), T(test_db_r4_orphan_pending),
    /* T079 视图快照 */
    T(test_snap_build_chats), T(test_snap_build_timeline), T(test_snap_publish_generation), T(test_snap_stress),
    T(test_snap_db_load), T(test_snap_core_api), T(test_snap_cache_unblocked_by_worker),
    T(test_snap_precache_never_drops_authoritative), T(test_snap_open_room_concurrent_cache_and_server),
    T(test_snap_r_window_has_more), T(test_snap_r_viewed_not_evicted), T(test_snap_r_closed_not_revived),
    T(test_snap_r_nomem), T(test_snap_r_fixture_api), T(test_snap_r2_review), T(test_snap_gen_order),
    /* T017 */
    T(test_policy_edition), T(test_policy_parse), T(test_policy_expiry), T(test_policy_retention), T(test_policy_db_rewrite), T(test_policy_db_rewrite_preview_retry),
    T(test_policy_core_flow), T(test_policy_core_purge_disk), T(test_policy_core_invalid_no_purge),
    /* T074 扫码登录 */
    T(test_qrl_create_failures), T(test_qrl_poll_and_redeem), T(test_qrl_ws_accelerates), T(test_qrl_subscribe_secret), T(test_qrl_no_secret_legacy), T(test_qrl_expiry_renewal),
    T(test_qrl_consumed_push), T(test_qrl_push_redacted_then_get), T(test_qrl_push_no_code_single_get), T(test_qrl_cancel), T(test_qrl_cancel_confirmed_burns), T(test_qrl_redeem_failures), T(test_qrl_late_events),
    T(test_qr_login_core_flow), T(test_qr_login_core_interleave), T(test_qr_login_core_cancel_redeem), T(test_qr_login_matrix), T(test_qr_login_core_upgrade),
    /* T018 更新检查与下载 */
    T(test_update_rules), T(test_update_check_download), T(test_update_verify_failures), T(test_update_resume_cancel),
    T(test_update_schedule), T(test_update_required_and_repack), T(test_update_inflight_status),
    /* T080 会话列表同步 */
    T(test_cs_cache_then_server), T(test_cs_fail_keeps_cache), T(test_cs_ops_optimistic), T(test_cs_ops_superseded_cancel),
    T(test_cs_logout_invalidates), T(test_cs_ws_events), T(test_cs_typing), T(test_typing_output), T(test_typing_privacy), T(test_typing_display), T(test_typing_capacity), T(test_cs_auto_download), T(test_cs_auto_download_room), T(test_cs_auto_download_long_path), T(test_cs_folders_archive_readall), T(test_cs_settings_runtime),
    /* T080 复核修复 */
    T(test_cs_r_open_room_joined), T(test_cs_r_ws_events_more), T(test_cs_r_ops_more), T(test_cs_r_login_rooms_settings),
    /* T081 时间线同步 */
    T(test_tl_open_cache_then_server), T(test_tl_open_no_cache_and_short_page), T(test_tl_open_page_covers_unread), T(test_tl_older_paging),
    T(test_tl_older_failure_and_fallback), T(test_tl_jump_and_newer), T(test_tl_window_limit), T(test_tl_late_results),
    T(test_tl_cutoff), T(test_tl_realtime_and_seq_gap), T(test_tl_catchup_undecodable), T(test_tl_reconnect_overflow), T(test_tl_since_fallback),
    T(test_tl_unsynced_gap_noseq), T(test_tl_open_gap_catchup_fail), T(test_tl_edit_and_hooks), T(test_tl_normalize_ws),
    T(test_tl_rooms), T(test_tl_open_empty_page), T(test_tl_detached_incoming),
    /* T081 复核修复 */
    T(test_tl_r_jump_overlap_no_hole), T(test_tl_r_cancel_queued_older), T(test_tl_r_superseded_loading), T(test_tl_close_cancels_inflight_open), T(test_tl_r_lru_follows_view), T(test_tl_r_lru_drop_held), T(test_tl_r_reload_keeps_local_id),
    T(test_tl_r_reopen_epoch), T(test_tl_r_empty_page_relay), T(test_tl_r_gap_stale_retry), T(test_tl_r_retry_two_rooms), T(test_tl_r_since_by_seq),
    T(test_tl_r_reset_after_publish), T(test_tl_r_overflow_short_page), T(test_tl_r_room_id_chars),
    T(test_tl_open_fail_autoretry), T(test_tl_priority_and_cancel_low_prio),
    /* T092 */
    T(test_img_key), T(test_img_download_decode), T(test_img_failures), T(test_img_resign), T(test_img_link_preview), T(test_img_coalesce), T(test_img_cancel),
    T(test_img_eviction_lru), T(test_cache_core), T(test_cachemgmt_scan_clear), T(test_cachemgmt_item_dir), T(test_img_avatar_ttl), T(test_img_accounts), T(test_img_logout_cancels), T(test_img_no_decoder), T(test_img_decode_in_flight), T(test_qr_login_core_images),
    T(test_img_file_vanished), T(test_img_wipe_retry), T(test_img_wipe_busy), T(test_img_dir_vanished), T(test_img_bad_last_ok), T(test_img_stale_fallback), T(test_img_corrupt_pinned), T(test_img_sign_cache_rules), T(test_img_ttl_pinned), T(test_img_index_reload),
    /* T083 已读与未读 */
    T(test_rs_conditions), T(test_rs_throttle_coalesce), T(test_rs_retry_recover), T(test_rs_retry_ws_ready), T(test_rs_switch_drops),
    T(test_rs_ws_watermarks), T(test_rs_marked_unread), T(test_rs_details), T(test_rs_relay_only),
    T(test_rs_detached_window), T(test_rs_retry_cleared), T(test_rs_applied_list),
    T(test_rs_unit_retry_policy), T(test_rs_unit_retry_targets), T(test_rs_unit_session), T(test_rs_unit_cross_activation),
    T(test_rs_unit_peer_index), T(test_rs_first_skip_edges), T(test_rs_target_skips_deleted), T(test_rs_applied_same_time), T(test_rs_applied_trailing_own_sys),
    T(test_cs_own_receipt_override), T(test_cs_receipt_r8), T(test_cs_receipt_r8_sync), T(test_cs_receipt_r8_tl_ahead), T(test_cs_receipt_r8_pending), T(test_rs_mark_read_ops), T(test_ws_join_settle_resync), T(test_ws_join_timeout_resync), T(test_ws_join_sync_coalesce),
    /* T082 发送管线 */
    T(test_send_text_ok), T(test_send_parts_and_validation), T(test_send_server_error_retry_discard), T(test_send_timeout_nonidempotent), T(test_send_timeout_idempotent_autoretry),
    T(test_send_broadcast_before_receipt), T(test_send_receipt_before_broadcast), T(test_send_cancel), T(test_send_session_switch), T(test_send_restore_after_restart), T(test_send_forward), T(test_send_original_text), T(test_send_relay_pending_in_memory), T(test_send_local_id), T(test_send_reauth_401), T(test_send_session_changed_in_flight), T(test_send_worker_not_blocked), T(test_send_unit_rules), T(test_send_unit_mode_gate), T(test_send_rooms_independent),
    T(test_send_reconcile_yields), T(test_send_join_backfill),
    T(test_send_mode_known_late), T(test_send_unit_threads_and_takeover), T(test_send_many_rooms_hung),
    /* 023 T006 兑换码与我的订阅 */
    T(test_redeem_normalize), T(test_redeem_classify), T(test_redeem_retry_after_starts_at), T(test_redeem_plans_parse), T(test_redeem_unit_session), T(test_redeem_core_success), T(test_redeem_core_errors), T(test_redeem_core_timeout_cancel), T(test_redeem_core_session_switch),
    /* 022 T084 撤回删除对账 */
    T(test_md_unit_mark), T(test_md_unit_quote_peer_kind), T(test_md_unit_session), T(test_md_recall_single), T(test_md_recall_batch), T(test_md_retained_zh), T(test_md_hide), T(test_md_history_cleared), T(test_md_peer_events), T(test_md_chat_delete), T(test_md_offline_reconcile), T(test_md_reconcile_retry), T(test_md_reconcile_retry_kinds), T(test_md_reconcile_pages), T(test_md_review_recall), T(test_md_reconcile_review), T(test_md_cancel), T(test_md_concurrent),
    T(test_edit_unit_patch), T(test_edit_check), T(test_edit_unit_session), T(test_edit_success), T(test_edit_original_text), T(test_edit_unit_patch_original), T(test_edit_closed_room), T(test_edit_out_of_window), T(test_edit_deleted_patch), T(test_edit_fail), T(test_edit_cancel), T(test_edit_concurrent), T(test_draft_basic), T(test_draft_lifecycle), T(test_draft_concurrent), T(test_chat_row_delivery), T(test_chat_row_delivery_skew), T(test_chat_row_pending_unit), T(test_chat_row_pending_receipt), T(test_chat_row_summary_server), T(test_tl_rec_retryable), T(test_tl_unc_and_json), T(test_passive_relogin_and_switch),
    /* 022 T025 / T030 用户资料、在线状态、群成员、共享媒体 */
    T(test_pf_role_from), T(test_pf_unit_session), T(test_pf_user_friend_and_stranger), T(test_pf_user_fail), T(test_pf_presence), T(test_pf_group_load), T(test_pf_group_large), T(test_pf_cancel_and_isolation), T(test_pf_group_ws), T(test_pf_group_reconnect), T(test_pf_group_policy), T(test_pf_room_media), T(test_pf_concurrent), T(test_pf_reload_coalesce), T(test_pf_unit_limits),
    T(test_mx_pure), T(test_mx_reaction_toggle), T(test_mx_reaction_ws), T(test_mx_session), T(test_mx_pins),
    T(test_mx_favorites), T(test_mx_mention_all),
    /* 024 T030 @ 提及 */
    T(test_mention_hits), T(test_mention_decode_message), T(test_mention_decode_chat), T(test_mention_landing), T(test_mention_recount), T(test_mention_next), T(test_mention_match_member), T(test_rs_mentions),
    T(test_attach_pure), T(test_attach_imgcodec), T(test_attach_upload_direct), T(test_attach_upload_resign), T(test_attach_upload_fail_policy), T(test_attach_upload_multipart), T(test_attach_upload_image), T(test_attach_upload_session_switch), T(test_attach_download), T(test_attach_download_resume_cancel), T(test_attach_bg_queue_cap), T(test_attach_review_pure), T(test_attach_review_download), T(test_attach_review_upload), T(test_attach_review_image_precheck), T(test_attach_review_kill), T(test_attach_review_rename_restore), T(test_attach_thumbnail), T(test_attach_media_probe), T(test_attach_runtime_gate), T(test_attach_policy_rules), T(test_attach_restore),
    T(test_fr_remark_norm), T(test_fr_unit_limits), T(test_fr_context_json), T(test_fr_friends_cache), T(test_fr_session_isolation), T(test_fr_search), T(test_fr_requests), T(test_fr_remark_delete_chat), T(test_fr_blocked), T(test_fr_qr), T(test_fr_report), T(test_fr_ws),
    T(test_gp_pure), T(test_gp_unit_limits), T(test_gp_my_groups), T(test_gp_create), T(test_gp_manage), T(test_gp_leave_dissolve), T(test_gp_members), T(test_gp_invitations), T(test_gp_join_links),
    T(test_stk_object_key), T(test_stk_packs), T(test_stk_cache_limits), T(test_stk_send), T(test_stk_fallback),
    T(test_stk_cancel), T(test_stk_send_original),
    T(test_us_pure), T(test_us_unit), T(test_us_core), T(test_us_ws), T(test_ct_pure), T(test_ct_core), T(test_ct_poll_push), T(test_ac_pure), T(test_ac_core),
    T(test_gunzip_roundtrip), T(test_asr_pure_and_cache),
};

/* ws_session.h（T083 join 生效后补同步）：大多数假 WS 服务端不回 joined，默认 5 s 时限一到就会补一次同步与补拉，
 * 让长用例的计数随机变化。全局放宽到 1 小时；专门测 joined / 时限的用例自己设置，结束时回到这里的值。 */
void cc_wss_test_join_timing(uint32_t settle_ms, uint32_t wait_ms);

int main(int argc, char **argv) {
    static char dir[1024];
    cc_wss_test_join_timing(0, T_JOIN_WAIT_MS);
    const char *env = getenv("CHATLY_TEST_FIXTURES");
    if (env && *env) {
        t_fixtures_dir = env;
    } else {
        /* 默认：可执行文件所在目录下的 test-fixtures */
        snprintf(dir, sizeof dir, "%s", argv[0]);
        char *slash = strrchr(dir, '/');
        char *bslash = strrchr(dir, '\\');
        if (bslash && (!slash || bslash > slash)) slash = bslash;
        if (slash) {
            snprintf(slash + 1, sizeof dir - (size_t)(slash + 1 - dir), "test-fixtures");
            t_fixtures_dir = dir;
        }
    }
    int shard_k = 0, shard_n = 1;
    const char *sh = getenv("CHATLY_TEST_SHARD");
    if (sh && *sh && (sscanf(sh, "%d/%d", &shard_k, &shard_n) != 2 || shard_n < 1 || shard_k < 0 || shard_k >= shard_n)) {
        fprintf(stderr, "CHATLY_TEST_SHARD 格式应为 k/n（0 <= k < n）：%s\n", sh);
        return 2;
    }
    const char *tm = getenv("CHATLY_TEST_TIMES");
    int times = tm && *tm && strcmp(tm, "0") != 0;
    int ran = 0, failed_tests = 0;
    for (size_t i = 0; i < sizeof TESTS / sizeof TESTS[0]; i++) {
        if ((int)(i % (size_t)shard_n) != shard_k) continue;
        int want = argc < 2;
        for (int a = 1; a < argc; a++)
            if (strcmp(argv[a], TESTS[i].name) == 0) want = 1;
        if (!want) continue;
        int before = t_failures;
        printf("%s\n", TESTS[i].name);
        fflush(stdout);
        uint64_t t0 = cc_now_ms();
        TESTS[i].fn();
        if (times) printf("[time] %llu %s\n", (unsigned long long)(cc_now_ms() - t0), TESTS[i].name);
        ran++;
        if (t_failures != before) failed_tests++;
    }
    printf("core_tests：%d 个测试，%d 个断言，%d 个测试失败（%d 个断言失败）\n", ran, t_checks, failed_tests, t_failures);
    return t_failures == 0 && ran > 0 ? 0 : 1;
}
