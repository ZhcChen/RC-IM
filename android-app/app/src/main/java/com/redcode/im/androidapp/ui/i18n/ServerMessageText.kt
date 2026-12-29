package com.redcode.im.androidapp.ui.i18n

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.contacts.v4.isFriendRequestNotAllowed
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.isGroupMemberProfileRestricted

/**
 * 服务端返回的中文业务错误文案 -> 本地化资源的精确映射。
 * 命中则返回当前界面语言的文案，未命中保持服务端原文（网络类错误由 DisplayError 单独处理）。
 */
private val serverMessageResIds: Map<String, Int> = mapOf(
    // 019 FR-015：向已注销账号发送（403/40306）。
    "对方已注销账号，无法发送消息" to R.string.v4_019c_peer_account_deleted_send,
    "Esta cuenta fue eliminada, no puedes enviarle mensajes" to R.string.v4_019c_peer_account_deleted_send,
    "对方的隐私设置不允许添加好友" to R.string.v4_friend_request_privacy_denied,
    "La configuración de privacidad de este usuario no permite agregarlo como amigo" to R.string.v4_friend_request_privacy_denied,
    // 群关闭「成员可联系群主/管理员」时，普通成员经群打开与群主/管理员的私聊（POST /friends/{id}/chat，403）。
    "该群不允许成员私聊群主或管理员" to R.string.server_msg_group_contact_admins_disabled,
    "Este grupo no permite que los miembros escriban en privado al propietario o a los administradores" to R.string.server_msg_group_contact_admins_disabled,
    "用户名或密码错误" to R.string.server_msg_bad_credentials,
    // 019 FR-034：建群时成员全部被拒（403/40301）。
    "成员均因隐私或拉黑无法加入" to R.string.v4_019s_group_all_rejected,
    "用户名和密码不能为空" to R.string.server_msg_username_password_required,
    "账号和密码不能为空" to R.string.server_msg_account_password_required,
    "账号不能为空" to R.string.server_msg_account_required,
    "账户已被封禁，无法登录" to R.string.server_msg_account_banned,
    "账户已被禁用或锁定" to R.string.server_msg_account_disabled_or_locked,
    "账户已被临时锁定" to R.string.server_msg_account_temporarily_locked,
    "登录尝试过于频繁，请稍后再试" to R.string.server_msg_login_too_frequent,
    "请求过于频繁，请稍后再试" to R.string.server_msg_request_too_frequent,
    "密码错误" to R.string.server_msg_wrong_password,
    "旧密码错误" to R.string.server_msg_old_password_wrong,
    "新密码必须包含字母和数字" to R.string.server_msg_new_password_letters_digits,
    "新密码长度至少为 6 个字符" to R.string.server_msg_new_password_min_6,
    "密码长度至少为 6 个字符" to R.string.server_msg_password_min_6_spaced,
    "密码长度至少为6个字符" to R.string.server_msg_password_min_6_compact,
    "密码长度至少6位" to R.string.server_msg_password_min_6_digits,
    "账号必须同时包含字母和数字" to R.string.server_msg_account_letters_digits,
    "账号必须符合手机号格式（以1开头的11位数字）" to R.string.server_msg_account_phone_format,
    "账号必须符合邮箱格式" to R.string.server_msg_account_email_format,
    "用户名已存在" to R.string.server_msg_username_exists,
    "用户名已被使用" to R.string.server_msg_username_taken,
    "邮箱已被使用" to R.string.server_msg_email_taken,
    "邮箱格式不正确" to R.string.server_msg_email_invalid,
    "验证码错误或已过期" to R.string.server_msg_code_wrong_or_expired,
    "手机号和验证码不能为空" to R.string.server_msg_phone_code_required,
    "手机号、验证码和新密码均不能为空" to R.string.server_msg_phone_code_password_required,
    "手机号不能为空" to R.string.server_msg_phone_required,
    "验证码已发送" to R.string.server_msg_code_sent,
    "验证码登录功能已关闭，请使用密码登录" to R.string.server_msg_code_login_disabled,
    "邮箱注册功能已关闭，请使用账号注册" to R.string.server_msg_email_register_disabled,
    "邮箱登录功能已关闭，请使用账号登录" to R.string.server_msg_email_login_disabled,
    "刷新令牌无效，请重新登录" to R.string.server_msg_refresh_token_invalid,
    "刷新令牌已过期，请重新登录" to R.string.server_msg_refresh_token_expired,
    "令牌已过期，请重新登录" to R.string.server_msg_token_expired,
    "无效身份" to R.string.server_msg_invalid_identity,
    "权限不足" to R.string.server_msg_permission_denied,
    "用户不存在" to R.string.server_msg_user_not_found,
    "当前用户不存在" to R.string.server_msg_current_user_not_found,
    "用户不存在或已被删除" to R.string.server_msg_user_not_found_or_deleted,
    "无效的用户ID" to R.string.server_msg_invalid_user_id,
    "密码已重置，请使用新密码登录" to R.string.server_msg_password_reset_login,
    "仅可重置当前账号的密码" to R.string.server_msg_reset_own_password_only,
    "用户名、邮箱和密码不能为空" to R.string.server_msg_username_email_password_required,
    "该账号已存在但当前不可登录，请联系管理员" to R.string.server_msg_account_exists_cannot_login,
    "该好友请求已处理" to R.string.server_msg_friend_request_handled,
    "好友请求正在处理中" to R.string.server_msg_friend_request_processing,
    "没有权限处理该好友请求" to R.string.server_msg_friend_request_no_permission,
    "当前不允许撤回好友申请" to R.string.server_msg_friend_request_withdraw_disabled,
    "好友关系不存在" to R.string.server_msg_friendship_not_found,
    "好友不存在或已被停用" to R.string.server_msg_friend_not_found_or_disabled,
    "不是好友关系" to R.string.server_msg_not_friends,
    "不能添加自己为好友" to R.string.server_msg_cannot_add_self_friend,
    "不能删除自己为好友" to R.string.server_msg_cannot_remove_self_friend,
    "删除好友成功" to R.string.server_msg_friend_removed,
    "操作被阻止：双方存在拉黑关系" to R.string.server_msg_blocked_relationship,
    "未找到该拉黑关系" to R.string.server_msg_block_not_found,
    "不能给自己设置备注" to R.string.server_msg_cannot_remark_self,
    "不能与自己创建聊天" to R.string.server_msg_cannot_chat_self,
    "目标用户不存在或已被停用" to R.string.server_msg_target_user_not_found_or_disabled,
    "群成员已达到上限" to R.string.server_msg_group_member_limit,
    "只有群主和管理员可以发起投票" to R.string.server_msg_poll_create_owner_admin_only,
    "只有群主和管理员可以审核入群邀请" to R.string.server_msg_invite_review_owner_admin_only,
    "管理员不能撤回群主的消息" to R.string.server_msg_admin_cannot_recall_owner,
    "拒绝原因不能超过 200 字" to R.string.server_msg_reject_reason_too_long,
    "您不是该房间成员" to R.string.server_msg_not_room_member,
    "房间不存在" to R.string.server_msg_room_not_found,
    "无效的房间ID" to R.string.server_msg_invalid_room_id,
    "不能封禁群主或管理员" to R.string.server_msg_cannot_ban_owner_admin,
    "不能封禁自己" to R.string.server_msg_cannot_ban_self,
    "无法移除群主" to R.string.server_msg_cannot_remove_owner,
    "群主不能任命自己为管理员" to R.string.server_msg_owner_cannot_appoint_self,
    "管理员不能移除其他管理员" to R.string.server_msg_admin_cannot_remove_admin,
    "不能禁言自己" to R.string.server_msg_cannot_mute_self,
    "不能禁言群主或管理员" to R.string.server_msg_cannot_mute_owner_admin,
    "您已被禁言" to R.string.server_msg_you_are_muted,
    "当前群聊已开启全体禁言" to R.string.server_msg_group_all_muted,
    "群主不能退群，请先转让群主身份" to R.string.server_msg_owner_cannot_leave,
    "只有群主和管理员可以置顶/取消置顶消息" to R.string.server_msg_pin_owner_admin_only,
    "只有群主或管理员可以管理公告" to R.string.server_msg_announcement_owner_admin_only,
    "群公告不存在" to R.string.server_msg_announcement_not_found,
    "只有群聊支持公告" to R.string.server_msg_announcement_group_only,
    "不是群成员，无法操作公告" to R.string.server_msg_announcement_not_member,
    "公告内容不能为空" to R.string.server_msg_announcement_empty,
    "该群聊尚未设置头像" to R.string.server_msg_group_no_avatar,
    "该用户尚未设置头像" to R.string.server_msg_user_no_avatar,
    "消息不存在" to R.string.server_msg_message_not_found,
    "消息内容不能为空" to R.string.server_msg_message_empty,
    "消息已删除" to R.string.server_msg_message_deleted,
    "消息不属于当前房间" to R.string.server_msg_message_not_in_room,
    "消息不属于该房间" to R.string.server_msg_message_not_in_this_room,
    "引用的消息已被删除" to R.string.server_msg_quoted_message_deleted,
    "引用的消息不存在" to R.string.server_msg_quoted_message_not_found,
    "仅支持编辑自己发送的消息" to R.string.server_msg_edit_own_only,
    "仅支持编辑文本消息" to R.string.server_msg_edit_text_only,
    "仅支持删除自己发送的消息" to R.string.server_msg_delete_own_only,
    "系统消息不支持转发" to R.string.server_msg_forward_system_unsupported,
    "用户无权转发该消息" to R.string.server_msg_forward_no_permission,
    "投票消息不支持转发" to R.string.server_msg_forward_poll_unsupported,
    "未收藏该消息" to R.string.server_msg_message_not_favorited,
    "消息发送过于频繁：每10秒最多发送30条消息" to R.string.server_msg_message_rate_limit,
    "附件必须先完成上传提交，请重新上传附件" to R.string.server_msg_attachment_upload_incomplete,
    "原消息不存在或已被删除" to R.string.server_msg_original_message_not_found,
    "投票不存在" to R.string.server_msg_poll_not_found,
    "投票消息已撤回" to R.string.server_msg_poll_recalled,
    "投票已关闭" to R.string.server_msg_poll_closed,
    "投票选项无效" to R.string.server_msg_poll_option_invalid,
    "仅群聊支持投票" to R.string.server_msg_poll_group_only,
    "只有群成员可以操作投票" to R.string.server_msg_poll_members_only,
    "仅创建者可关闭" to R.string.server_msg_poll_creator_only_close,
    "投票内容或选项无效" to R.string.server_msg_poll_content_invalid,
    "举报内容不能为空" to R.string.server_msg_report_empty,
    "举报必须上传至少 1 张截图" to R.string.server_msg_report_screenshot_required,
    "举报截图 key 不合法" to R.string.server_msg_report_screenshot_key_invalid,
    "举报截图仅支持图片类型文件" to R.string.server_msg_report_screenshot_image_only,
    "举报截图尚未上传完成，请稍后重试" to R.string.server_msg_report_screenshot_upload_pending,
    "举报目标用户不存在" to R.string.server_msg_report_target_not_found,
    "不能举报自己" to R.string.server_msg_cannot_report_self,
    "用户不在该群聊，无法举报该群聊" to R.string.server_msg_report_not_in_group,
    "举报已提交，感谢你的反馈" to R.string.server_msg_report_submitted,
    "反馈内容不能为空" to R.string.server_msg_feedback_empty,
    "反馈提交成功，感谢您的支持！" to R.string.server_msg_feedback_submitted,
    "二维码已过期，请刷新后重试" to R.string.server_msg_qr_expired,
    "扫码会话不存在" to R.string.server_msg_qr_session_not_found,
    "扫码会话已处理，无法取消" to R.string.server_msg_qr_session_handled_cannot_cancel,
    "扫码会话已处理，请刷新二维码" to R.string.server_msg_qr_session_handled_refresh,
    "贴纸不存在" to R.string.server_msg_sticker_not_found,
    "贴纸包不存在" to R.string.server_msg_sticker_pack_not_found,
    "贴纸未激活" to R.string.server_msg_sticker_inactive,
    "贴纸包未激活" to R.string.server_msg_sticker_pack_inactive,
    "用户未添加此贴纸" to R.string.server_msg_sticker_not_added,
    "用户未添加此贴纸包" to R.string.server_msg_sticker_pack_not_added,
    "无效的贴纸ID" to R.string.server_msg_invalid_sticker_id,
    "无效的贴纸包ID" to R.string.server_msg_invalid_sticker_pack_id,
    "指定的不是贴纸包" to R.string.server_msg_not_sticker_pack,
    "表情项不存在" to R.string.server_msg_emoji_item_not_found,
    "无效的表情项ID" to R.string.server_msg_invalid_emoji_item_id,
    "设备不存在或已撤销" to R.string.server_msg_device_not_found_or_revoked,
    "设备不存在或不属于当前账号" to R.string.server_msg_device_not_found_or_foreign,
    "设备不能批准自身" to R.string.server_msg_device_cannot_approve_self,
    "设备批准签名验证失败" to R.string.server_msg_device_approval_signature_failed,
    "批准设备不存在" to R.string.server_msg_approving_device_not_found,
    "待批准设备不存在" to R.string.server_msg_pending_device_not_found,
    "可撤销设备不存在" to R.string.server_msg_revocable_device_not_found,
    "E2EE 设备不存在" to R.string.server_msg_e2ee_device_not_found,
    "目标用户未初始化 E2EE" to R.string.server_msg_target_e2ee_not_initialized,
    "没有可领取的 KeyPackage" to R.string.server_msg_no_keypackage_available,
    "房间尚未建立 E2EE epoch" to R.string.server_msg_room_no_e2ee_epoch,
    "KeyPackage 发布过于频繁：每分钟最多 60 次" to R.string.server_msg_keypackage_publish_rate_limit,
    "KeyPackage 领取过于频繁：每分钟最多 120 次" to R.string.server_msg_keypackage_claim_rate_limit,
    "暂无可用版本" to R.string.server_msg_no_version_available,
    "该版本暂无可下载的安装包" to R.string.server_msg_version_no_package,
    "版本不存在" to R.string.server_msg_version_not_found,
    "版本不存在或已停用" to R.string.server_msg_version_not_found_or_disabled,
    "下载地址生成失败" to R.string.server_msg_download_url_failed,
    "待翻译文本不能为空" to R.string.server_msg_translate_text_required,
    "不支持的目标语言，仅支持 zh / en / es" to R.string.server_msg_translate_target_unsupported,
    "不支持的源语言，仅支持 auto / zh / en / es" to R.string.server_msg_translate_source_unsupported,
    "对象不存在" to R.string.server_msg_object_not_found,
    "资源已存在" to R.string.server_msg_resource_exists,
    "只能查看自己或好友的个人资料" to R.string.server_msg_profile_self_or_friend_only,
    "无权查看该成员资料" to R.string.group_member_profile_restricted,
    "缺少搜索关键词" to R.string.server_msg_search_keyword_missing,
    "搜索内容不能为空" to R.string.server_msg_search_content_empty,
    "搜索关键字不能为空" to R.string.server_msg_search_keyword_empty,
    "头像地址生成失败" to R.string.server_msg_avatar_url_failed,
    "更新用户头像失败" to R.string.server_msg_avatar_update_failed,
    "更新密码失败" to R.string.server_msg_password_update_failed,
    "密码更新失败" to R.string.server_msg_password_update_failed_alt,
    "新消息加载失败" to R.string.server_msg_new_message_load_failed,
    "转发消息加载失败" to R.string.server_msg_forward_message_load_failed,
    "用户信息加载失败" to R.string.server_msg_user_info_load_failed,
    "编辑消息失败" to R.string.server_msg_edit_message_failed,
    "只有群主和管理员可以 @所有人" to R.string.server_msg_mention_all_forbidden,
    // 客户端 FileResourceCache 自己抛出的缓存异常
    "缓存文件大小不匹配" to R.string.cache_error_size_mismatch,
    "写入缓存文件失败" to R.string.cache_error_write_failed,
)

/** 带参数的服务端文案模板：正则第一个捕获组为参数；可解析为整数时以数字代入（%1$d），否则以字符串代入（%1$s）。 */
private class ServerMessageTemplate(val pattern: Regex, @StringRes val resId: Int)

private val serverMessageTemplates: List<ServerMessageTemplate> = listOf(
    ServerMessageTemplate(Regex("^可添加成员数量超出上限，仅剩 (\\d+) 个名额$"), R.string.server_msg_group_add_exceeds_slots),
    ServerMessageTemplate(Regex("^文件大小超出限制，最大允许\\s*(\\d+)\\s*MB$"), R.string.server_msg_file_size_exceeded),
    ServerMessageTemplate(Regex("^附件总大小超出限制，最大允许\\s*(\\d+)\\s*MB$"), R.string.server_msg_total_size_exceeded),
    ServerMessageTemplate(Regex("^不支持的文件类型[:：]\\s*(.+)$"), R.string.server_msg_file_type_unsupported),
)

@StringRes
fun serverMessageRes(raw: String?): Int? = raw?.trim()?.let(serverMessageResIds::get)

/**
 * 按异常本地化服务端错误：HTTP 403 + 业务码 40305（「群成员资料仅群主/管理员可见」，资料卡/用户详情/好友申请）
 * 统一显示「无权查看该成员资料」，其余沿用 [localizeServerMessage]。
 */
fun localizeServerError(error: Throwable): String? {
    if (error.isGroupMemberProfileRestricted()) return AppText.string(R.string.group_member_profile_restricted)
    // 011 FR-024：对方“加我方式”不允许（403 + 40303），按业务码本地化，不依赖服务端文案语言。
    if (error.isFriendRequestNotAllowed()) return AppText.string(R.string.v4_friend_request_privacy_denied)
    // T051：服务端返回的错误（带 HTTP 状态码）按业务码 / 原文语言 / 分类提示本地化（见 ServerErrorText）。
    val failure = error as? NetworkFailure
    // 客户端自己构造、已是当前语言的失败（如刷新令牌账号不一致、名片用户不存在）原样显示，不当服务端原文处理。
    if (failure?.clientLocalized == true) return failure.message
    val statusCode = failure?.statusCode
    // 服务端错误认不出（如 405 / 413 且原文不可直出）时返回 null 交给调用方兜底，与 iOS 一致；
    // 不再退回 localizeServerMessage（它会在 CJK 界面原样返回西语原文或 HTML）。
    if (failure != null && statusCode != null && statusCode >= 400) {
        return ServerErrorText.localize(statusCode, failure.code, failure.message)
    }
    return localizeServerMessage(error.message)
}

/**
 * 服务端错误（状态码 + 业务码 + 原文）-> 当前界面语言文案；认不出时用 [fallback]（缺省为通用失败文案），
 * 不回显原文。非服务端错误（无状态码）沿用 [localizeServerMessage]。
 */
fun localizeServerFailure(statusCode: Int?, code: Int?, raw: String?, fallback: String? = null): String? {
    if (statusCode != null && statusCode >= 400) {
        return ServerErrorText.localize(statusCode, code, raw) ?: fallback ?: AppText.string(R.string.error_unexpected_generic)
    }
    return localizeServerMessage(raw)
}

/** 带参数的中文服务端模板 -> 当前语言；未命中返回 null。 */
internal fun localizeTemplate(raw: String?): String? {
    val text = raw?.trim() ?: return null
    for (template in serverMessageTemplates) {
        val argument = template.pattern.find(text)?.groupValues?.getOrNull(1) ?: continue
        return AppText.string(template.resId, argument.toLongOrNull() ?: argument)
    }
    return null
}

fun localizeServerMessage(raw: String?): String? {
    serverMessageRes(raw)?.let { return AppText.string(it) }
    val text = raw?.trim() ?: return raw
    localizeTemplate(text)?.let { return it }
    // 兜底：非中日韩界面语言下，未映射的中文（服务端未收录文案或客户端自己 throw 的内部异常）不得原样露出，改为通用文案；非 CJK 文本保持原样。
    if (!AppText.isCjkUiLanguage() && containsCjk(text)) return AppText.string(R.string.error_unexpected_generic)
    // JDK / OkHttp / Android 的英文异常原文（如 UnknownHostException）在非 CJK 界面不得露出，改为西语等对应资源。
    if (!AppText.isCjkUiLanguage()) {
        localizeSystemExceptionText(text)?.let { return AppText.string(it) }
    }
    return raw
}

private val timeoutMarkers = listOf("sockettimeoutexception", "timed out", "timeout")

private val connectionMarkers = listOf(
    "unable to resolve host", "no address associated with hostname", "failed to connect",
    "connection refused", "connection reset", "connection closed", "connection aborted",
    "software caused connection abort", "network is unreachable", "broken pipe",
    "unexpected end of stream", "ssl handshake", "sslhandshakeexception", "sslexception",
    "certpathvalidator", "trust anchor", "java.net.", "javax.net.",
    "unknownhostexception", "connectexception", "socketexception",
)

/** 异常类名 / 包名开头的堆栈式文本，例如 `java.lang.IllegalStateException: x`、`FooException: x`。 */
private val exceptionLikeRegex = Regex(
    "^(?:(?:java|javax|kotlin|kotlinx|okhttp3|okio|android)\\.[\\w.$]+|[A-Za-z0-9_.$]+(?:Exception|Error))(?::|$)",
)

/**
 * 识别 JDK / OkHttp / Android 产生的英文网络与系统异常原文，返回应显示的文案资源；非此类文本返回 null。
 * 仅做保守匹配：正常西语句子、服务端文案不会命中。
 */
@StringRes
fun localizeSystemExceptionText(text: String): Int? {
    val lower = text.trim().lowercase()
    if (lower.isEmpty()) return null
    if (timeoutMarkers.any { lower.contains(it) }) return R.string.network_request_timeout
    if (connectionMarkers.any { lower.contains(it) }) return R.string.network_unstable
    val trimmed = text.trim()
    if (trimmed.all { it.code < 128 } && exceptionLikeRegex.containsMatchIn(trimmed)) return R.string.error_unexpected_generic
    return null
}

/** 是否含中日韩统一表意文字、日文假名或谚文等 CJK 字符。 */
fun containsCjk(text: String?): Boolean =
    text != null && text.any { ch ->
        val block = Character.UnicodeBlock.of(ch)
        block == Character.UnicodeBlock.CJK_UNIFIED_IDEOGRAPHS ||
            block == Character.UnicodeBlock.CJK_UNIFIED_IDEOGRAPHS_EXTENSION_A ||
            block == Character.UnicodeBlock.CJK_COMPATIBILITY_IDEOGRAPHS ||
            block == Character.UnicodeBlock.CJK_SYMBOLS_AND_PUNCTUATION ||
            block == Character.UnicodeBlock.HALFWIDTH_AND_FULLWIDTH_FORMS ||
            block == Character.UnicodeBlock.HIRAGANA ||
            block == Character.UnicodeBlock.KATAKANA ||
            block == Character.UnicodeBlock.HANGUL_SYLLABLES
    }
