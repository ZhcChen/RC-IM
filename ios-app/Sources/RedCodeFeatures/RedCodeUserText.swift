import Foundation
import RedCodeCore
import RedCodeNetworking

/// 面向用户展示的文案净化层。
///
/// 服务端 `message`、底层模块（Core / Networking / Storage）抛出的诊断错误里可能带中文原文；
/// 界面语言固定为西班牙语时不得把这些原文直接展示出来。所有 UI 路径统一经过这里：
/// 命中已知条目则本地化，含 CJK 字符的未知文案按错误类别回退到对应语言的通用提示。
public enum RedCodeUserText {
    /// 已知的中文原文 -> 本地化 key（客户端各层与服务端常见提示）。
    private static let knownMessages: [String: String] = [
        "未登录": "contacts_login_required",
        "用户未登录": "contacts_login_required",
        "账号格式不正确": "auth_account_invalid",
        "昵称不能为空": "mine_profile_nickname_empty",
        "密码不能为空": "enter_password",
        "新密码至少 6 位": "mine_auth_password_too_short",
        "新密码长度至少 6 位": "mine_auth_password_too_short",
        "账号不能为空": "settings_account_required",
        "验证码不能为空": "settings_code_required",
        "密码已重置，请使用新密码登录": "settings_password_reset_done",
        "反馈提交成功": "feedback_submitted",
        "密码已更新": "mine_password_changed",
        "昵称已更新": "settings_nickname_updated",
        "网络超时，请稍后重试": "network_request_timeout",
        "检查网络连接后重试": "network_unstable",
        "服务暂时不可用，请稍后重试": "error_server",
        "请稍后重试": "error_generic",
        // 群规则 / 人数上限（服务端 group_limits、group_management、message、poll）
        "只有群主和管理员可以 @所有人": "chat_mention_all_forbidden",
        "群成员已达到上限": "group_full",
        "只有群主和管理员可以发起投票": "group_poll_create_forbidden",
        "只有群主和管理员可以审核入群邀请": "group_invite_review_forbidden",
        "管理员不能撤回群主的消息": "group_recall_owner_forbidden",
        "只有群主和管理员可以置顶/取消置顶消息": "group_pin_forbidden",
        "拒绝原因不能超过 200 字": "group_reject_reason_too_long",
        "不能封禁群主或管理员": "group_ban_admin_forbidden",
        "仅支持删除自己发送的消息": "chat_delete_own_only",
        "投票不存在": "poll_not_found",
        // 好友申请（服务端 friend::withdraw_friend_request，后台开关关闭时 403）
        "当前不允许撤回好友申请": "contacts_request_withdraw_disabled",
        // 「群成员资料仅群主/管理员可见」（服务端 group_member_privacy，403 / 40305）：资料与加好友统一一条提示
        "无权查看该成员资料": "group_member_profile_restricted",
        "无权添加该成员为好友": "group_member_profile_restricted",
        // 非好友经群联系群主/管理员，但该群关闭了「成员可联系管理员」（POST /friends/{id}/chat 403）
        "该群不允许成员私聊群主或管理员": "group_contact_admins_restricted",
    ]

    /// 带数字参数的服务端模板：`可添加成员数量超出上限，仅剩 N 个名额`。
    private static let quotaPattern = try? NSRegularExpression(
        pattern: "^可添加成员数量超出上限，仅剩\\s*(\\d+)\\s*个名额$"
    )

    /// 服务端附件上传校验的带参数模板（api/src/handlers/message.rs）：
    /// 数字参数 -> `%d`，MIME 参数 -> `%@`。
    private static let uploadPatterns: [(regex: NSRegularExpression?, key: String, numeric: Bool)] = [
        (try? NSRegularExpression(pattern: "^文件大小超出限制，最大允许\\s*(\\d+)\\s*MB$"), "media_upload_limit_file", true),
        (try? NSRegularExpression(pattern: "^附件总大小超出限制，最大允许\\s*(\\d+)\\s*MB$"), "media_upload_limit_total", true),
        (try? NSRegularExpression(pattern: "^单条消息最多可发送\\s*(\\d+)\\s*个附件$"), "media_upload_limit_count", true),
        (try? NSRegularExpression(pattern: "^不支持的文件类型:\\s*(.+)$"), "media_upload_mime_unsupported", false),
    ]

    /// 已知消息（含带参数模板）-> 本地化文案；未命中返回 nil。
    private static func knownLocalized(_ trimmed: String) -> String? {
        if let key = knownMessages[trimmed] { return RedCodeL10n.string(key) }
        let range = NSRange(trimmed.startIndex..., in: trimmed)
        if let match = quotaPattern?.firstMatch(in: trimmed, range: range),
           let numRange = Range(match.range(at: 1), in: trimmed),
           let count = Int(trimmed[numRange]) {
            return RedCodeL10n.format("group_add_quota_exceeded", count)
        }
        for pattern in uploadPatterns {
            guard let match = pattern.regex?.firstMatch(in: trimmed, range: range),
                  let argRange = Range(match.range(at: 1), in: trimmed) else { continue }
            let argument = String(trimmed[argRange])
            if pattern.numeric {
                guard let number = Int(argument) else { continue }
                return RedCodeL10n.format(pattern.key, number)
            }
            return RedCodeL10n.format(pattern.key, argument)
        }
        return nil
    }

    /// 服务端上传校验类提示（大小/总量/数量/类型）-> 当前语言；未命中返回 nil。
    public static func localizedUploadValidation(_ raw: String) -> String? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        let range = NSRange(trimmed.startIndex..., in: trimmed)
        guard uploadPatterns.contains(where: { $0.regex?.firstMatch(in: trimmed, range: range) != nil }) else { return nil }
        return knownLocalized(trimmed)
    }

    /// 本地预检失败 -> 含上限的本地化提示。
    public static func message(for violation: UploadPolicyViolation) -> String {
        switch violation {
        case .fileTooLarge(_, let maxMB): RedCodeL10n.format("media_upload_limit_file", maxMB)
        case .totalTooLarge(let maxMB): RedCodeL10n.format("media_upload_limit_total", maxMB)
        case .tooManyAttachments(let maxCount): RedCodeL10n.format("media_upload_limit_count", maxCount)
        case .encryptedFileTooLarge(let maxMB): RedCodeL10n.format("media_upload_limit_encrypted", maxMB)
        }
    }

    /// 消息摘要中的中文占位 token -> 本地化 key（服务端、本地缓存与 E2EE 外围占位均使用这些固定 token）。
    private static let placeholderKeys: [String: String] = [
        "[图片]": "chat_type_image",
        // 贴纸消息摘要（011 FR-020：会话列表 `is_sticker`、引用部件 `extra.sticker` 或早期正文；v4 本地化为“贴纸”）。
        stickerPlaceholder: "chat_type_sticker",
        "[语音]": "chat_type_audio",
        "[视频]": "chat_type_video",
        "[文件]": "chat_type_file",
        "[消息]": "chat_type_message",
        "[多媒体消息]": "chat_type_mixed",
        "[系统消息]": "chat_type_system",
        "[加密消息]": "chat_encrypted_message",
        "[加密附件]": "chat_encrypted_attachment",
        "[无法解密的消息]": "chat_decrypt_failed",
        ChatSummary.unsupportedMessageToken: "chat_unsupported_message",
    ]

    /// 底层缺省会话名 -> 本地化 key。
    private static let defaultNameKeys: [String: String] = [
        "私聊": "chat_default_private",
        "群聊": "chat_default_group",
        "收藏": "chat_favorite_chat",
        ChatSummary.unsupportedConversationName: "chat_unsupported_conversation",
    ]

    public static func containsCJK(_ text: String) -> Bool {
        text.unicodeScalars.contains { scalar in
            (0x4E00...0x9FFF).contains(scalar.value)
                || (0x3400...0x4DBF).contains(scalar.value)
                || (0x3000...0x303F).contains(scalar.value)
                || (0xFF00...0xFFEF).contains(scalar.value)
        }
    }

    /// 服务端中文原文是简体：只在简体中文界面直出；繁體中文界面与其它语言一样走本地化文案，避免繁简混排。
    private static var allowsRawChinese: Bool {
        RedCodeL10n.effectiveLanguage == .simplifiedChinese
    }

    // MARK: - 错误

    /// 任意错误 -> 当前界面语言的用户文案。
    public static func message(for error: Error, fallbackKey: String = "error_generic") -> String {
        message(for: error, fallback: RedCodeL10n.string(fallbackKey))
    }

    /// 同 `message(for:fallbackKey:)`，兜底文案由调用方给出（已本地化）。
    public static func message(for error: Error, fallback: String) -> String {
        let fallbackKey = fallback
        if let preflight = error as? UploadPolicyViolationError {
            return message(for: preflight.violation)
        }
        if let failure = error as? NetworkFailure {
            return networkMessage(failure, fallback: fallbackKey)
        }
        if let redCodeError = error as? RedCodeError {
            let raw: String
            switch redCodeError {
            case .configuration(let value), .authentication(let value), .network(let value),
                 .storage(let value), .validation(let value):
                raw = value
            }
            return sanitize(raw, fallback: fallbackKey)
        }
        if let urlError = error as? URLError {
            switch urlError.code {
            case .timedOut: return RedCodeL10n.string("network_request_timeout")
            case .cancelled: return fallbackKey
            default: return RedCodeL10n.string("network_unstable")
            }
        }
        let raw = (error as? LocalizedError)?.errorDescription ?? error.localizedDescription
        if String(describing: type(of: error)).hasPrefix("E2ee"), !knownMessageHit(raw) {
            return allowsRawChinese ? raw : RedCodeL10n.string("error_e2ee")
        }
        return sanitize(raw, fallback: fallbackKey)
    }

    /// 服务端 / 底层给出的字符串 -> 用户文案。非 CJK 原文（如英文服务端提示）原样返回。
    public static func sanitize(_ raw: String, fallbackKey: String = "error_generic") -> String {
        sanitize(raw, fallback: RedCodeL10n.string(fallbackKey))
    }

    public static func sanitize(_ raw: String, fallback: String) -> String {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty { return fallback }
        if let known = knownLocalized(trimmed) { return known }
        if allowsRawChinese || !containsCJK(trimmed) { return trimmed }
        return fallback
    }

    private static func knownMessageHit(_ raw: String) -> Bool {
        knownLocalized(raw.trimmingCharacters(in: .whitespacesAndNewlines)) != nil
    }

    /// 「群成员资料仅群主/管理员可见」的统一提示（点受限成员、资料卡/好友申请收到 40305 时使用）。
    public static var memberProfileRestrictedMessage: String {
        RedCodeL10n.string("group_member_profile_restricted")
    }

    /// 对方隐私设置不接受好友申请（40303）的统一提示。
    public static var friendRequestPolicyRejectedMessage: String {
        RedCodeL10n.string("v4_contacts_request_privacy_rejected")
    }

    /// 错误是否为服务端 40303（对方的“加我方式”不允许添加好友）。
    public static func isFriendRequestPolicyRejected(_ error: Error) -> Bool {
        (error as? NetworkFailure)?.isFriendRequestPolicyRejected == true
    }

    /// 错误是否为服务端 40305（同群普通成员资料/加好友受限）。
    public static func isMemberProfileRestricted(_ error: Error) -> Bool {
        (error as? NetworkFailure)?.isMemberProfileRestricted == true
    }

    private static func networkMessage(_ failure: NetworkFailure, fallback: String) -> String {
        // 业务错误码优先：40305 无论服务端文案（中文/西语/其它）一律映射为同一条本地化提示。
        if failure.isMemberProfileRestricted { return memberProfileRestrictedMessage }
        // 40303：对方隐私设置不接受好友申请（服务端中/西文案都换成本地化提示）。
        if failure.isFriendRequestPolicyRejected { return friendRequestPolicyRejectedMessage }
        // 019：40306 对方已注销账号、40411 二维码已失效。
        if failure.isPeerAccountDeleted { return RedCodeL10n.string("v4_error_peer_account_deleted") }
        if failure.isQRCodeInvalid { return RedCodeL10n.string("scan_error_qr_expired") }
        // 018 T091：封禁账号登录 / 扫码登录（403 + 服务端封禁文案）不再显示通用“没有权限”。
        if SessionEndReason.isAccountBanned(failure) { return SessionEndReason.bannedLoginMessage }
        // 429 限流（服务端 42901 / 42902）：统一本地化提示，不回显服务端原文（018 T104，审计 3-L1）。
        if failure.statusCode == 429 { return RedCodeL10n.string("error_rate_limited") }
        // T051：其余语义固定的业务码一律按码本地化，不依赖服务端文案语言。
        if let key = ServerErrorText.dedicatedKey(forCode: failure.serverCode) { return RedCodeL10n.string(key) }
        let trimmed = failure.message.trimmingCharacters(in: .whitespacesAndNewlines)
        if let known = knownLocalized(trimmed) { return known }
        // T051：服务端给出的错误（有 HTTP 状态码）：原文与界面同语言才直出，否则显示按业务码 / 状态码分类的
        // 本地化提示，并在原文可读时附在括号里。客户端自己构造的失败（无状态码）沿用下面的旧规则。
        if let statusCode = failure.statusCode {
            return ServerErrorText.message(
                raw: trimmed,
                code: failure.serverCode,
                statusCode: statusCode,
                language: RedCodeL10n.effectiveLanguage,
                fallback: fallback
            )
        }
        if allowsRawChinese, !trimmed.isEmpty { return trimmed }
        let hasUsableText = !trimmed.isEmpty && !containsCJK(trimmed) && !trimmed.hasPrefix("HTTP ")
        switch failure.kind {
        case .offline: return RedCodeL10n.string("network_unstable")
        case .timeout: return RedCodeL10n.string("network_request_timeout")
        case .unauthorized: return RedCodeL10n.string("error_unauthorized")
        case .forbidden: return RedCodeL10n.string("error_forbidden")
        case .notFound: return hasUsableText ? trimmed : RedCodeL10n.string("error_not_found")
        case .server: return hasUsableText ? trimmed : RedCodeL10n.string("error_server")
        case .cancelled, .decoding, .invalidResponse, .upgradeRequired, .unknown:
            return hasUsableText ? trimmed : fallback
        }
    }

    // MARK: - 消息摘要与缺省名

    /// 把摘要里的中文占位 token（如 `[图片]`）替换为当前语言（如 `[Imagen]`）；其余文本原样保留。
    public static func localizedSummary(_ text: String) -> String {
        if let friend = localizedFriendAddedNotice(text) { return friend }
        if let announcement = localizedGroupAnnouncementNotice(text) { return announcement }
        guard text.contains("[") else { return text }
        var result = text
        for (token, key) in placeholderKeys where result.contains(token) {
            result = result.replacingOccurrences(of: token, with: "[\(RedCodeL10n.string(key))]")
        }
        return result
    }

    /// 去掉摘要里的全部占位 token（`[图片]` 等）并整理空白；用于引用条“有说明文字就只显示文字”。
    /// 文本不含占位时原样返回（不裁剪），由调用方判断是否发生了替换。
    static func removingPlaceholderTokens(_ text: String) -> String {
        guard text.contains("[") else { return text }
        var result = text
        for token in placeholderKeys.keys where result.contains(token) {
            result = result.replacingOccurrences(of: token, with: " ")
        }
        return result
            .components(separatedBy: .whitespacesAndNewlines)
            .filter { !$0.isEmpty }
            .joined(separator: " ")
    }

    /// 服务端好友通过后自动发送的固定中文系统消息：`你与 {昵称} 已成为好友，开始聊天吧！`
    /// （api/src/handlers/friend.rs）。历史消息也以该中文原文存库，故由客户端按格式本地化。
    private static let friendAddedPattern = try? NSRegularExpression(
        pattern: "^你与 (.+) 已成为好友，开始聊天吧！$",
        options: [.dotMatchesLineSeparators]
    )

    /// 命中固定格式时返回当前语言的模板文案（zh 界面保持原文）；未命中返回 nil。
    /// 识别只依赖内容格式（消息类型 system 的内容同样走该格式），与消息类型无关。
    public static func localizedFriendAddedNotice(_ text: String, language: AppLanguage? = nil) -> String? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.hasPrefix("你与 ") else { return nil }
        let range = NSRange(trimmed.startIndex..., in: trimmed)
        guard let match = friendAddedPattern?.firstMatch(in: trimmed, range: range),
              let nameRange = Range(match.range(at: 1), in: trimmed) else { return nil }
        let effective = language ?? RedCodeL10n.effectiveLanguage
        if effective == .simplifiedChinese { return trimmed }
        let name = String(trimmed[nameRange])
        return String(format: RedCodeL10n.string("chat_system_friend_added", language: effective), name)
    }

    /// 服务端缺省会话名（`私聊` / `群聊` / `收藏`）-> 当前语言；真实会话名原样返回。
    public static func localizedConversationName(_ name: String) -> String {
        guard let key = defaultNameKeys[name] else { return name }
        return RedCodeL10n.string(key)
    }

    /// 本地通知标题：会话名（缺省名本地化）优先，缺失或为空时用发送者名。必须在发出通知前本地化。
    public static func notificationTitle(chatDisplayName: String?, senderName: String) -> String {
        guard let chatDisplayName, !chatDisplayName.isEmpty else { return senderName }
        return localizedConversationName(chatDisplayName)
    }

    /// 贴纸消息的摘要 token（早期服务端正文；现由 `is_sticker` / 部件 `extra.sticker` 识别后映射成它）。
    static let stickerPlaceholder = ChatSummary.stickerMessageToken

    /// 摘要中的占位 token 集合（含不同写法），供「是否仅为占位摘要」判断。
    static var placeholderTokens: Set<String> { Set(placeholderKeys.keys) }
}
