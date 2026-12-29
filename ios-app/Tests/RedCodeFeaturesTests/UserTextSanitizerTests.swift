import XCTest
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
@testable import RedCodeFeatures

/// 界面语言固定西语时，服务端 / 底层中文原文不得直接出现在用户可见文案里。
final class UserTextSanitizerTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    private func assertNoCJK(_ text: String, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertFalse(RedCodeUserText.containsCJK(text), "含中文：\(text)", file: file, line: line)
    }

    func testDefaultLanguageIsSpanishAndErrorsNeverShowChinese() {
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .spanish)
        let errors: [Error] = [
            NetworkFailure(kind: .server, message: "服务器内部错误"),
            NetworkFailure(kind: .unknown, message: "密码错误"),
            NetworkFailure(kind: .unauthorized, message: "token 已过期"),
            NetworkFailure(kind: .forbidden, message: "无权限"),
            NetworkFailure(kind: .notFound, message: "群公告不存在"),
            NetworkFailure(kind: .decoding, message: "响应解析失败"),
            RedCodeError.validation("账号格式不正确"),
            RedCodeError.network("WebSocket 尚未连接"),
            RedCodeError.storage("Keychain 数据格式无效"),
            E2eeDirectMessageError("E2EE 附件密文校验失败"),
            E2eeSecureStateError.corrupted("E2EE 状态解密失败"),
        ]
        for error in errors {
            assertNoCJK(RedCodeUserText.message(for: error))
            XCTAssertFalse(RedCodeUserText.message(for: error).isEmpty)
        }
    }

    func testKnownMessagesAreLocalizedAndNonChineseTextPassesThrough() {
        XCTAssertEqual(
            RedCodeUserText.message(for: RedCodeError.authentication("未登录")),
            RedCodeL10n.string("contacts_login_required")
        )
        XCTAssertEqual(RedCodeUserText.sanitize("Invalid code"), "Invalid code")
        XCTAssertEqual(RedCodeUserText.sanitize("  "), RedCodeL10n.string("error_generic"))
        XCTAssertEqual(
            RedCodeUserText.message(for: NetworkFailure(kind: .offline, message: "x")),
            RedCodeL10n.string("network_unstable")
        )
    }

    func testPlaceholderSummaryAndDefaultNamesFollowLanguage() {
        XCTAssertEqual(RedCodeUserText.localizedSummary("[图片] [语音]"), "[Imagen] [Voz]")
        XCTAssertEqual(RedCodeUserText.localizedSummary("hola"), "hola")
        XCTAssertEqual(RedCodeUserText.localizedConversationName("群聊"), RedCodeL10n.string("chat_default_group"))
        XCTAssertEqual(RedCodeUserText.localizedConversationName("Equipo"), "Equipo")
        assertNoCJK(RedCodeUserText.localizedSummary("[图片][加密消息][无法解密的消息][多媒体消息][系统消息]"))
    }

    func testDefaultConversationNamesAreLocalizedForAllThreeDefaults() {
        RedCodeL10n.override = .spanish
        defer { RedCodeL10n.override = nil }
        XCTAssertEqual(RedCodeUserText.localizedConversationName("私聊"), RedCodeL10n.string("chat_default_private"))
        XCTAssertEqual(RedCodeUserText.localizedConversationName("群聊"), RedCodeL10n.string("chat_default_group"))
        XCTAssertEqual(RedCodeUserText.localizedConversationName("收藏"), RedCodeL10n.string("chat_favorite_chat"))
        XCTAssertEqual(RedCodeUserText.localizedConversationName("Equipo"), "Equipo")
        for name in ["私聊", "群聊", "收藏"] {
            assertNoCJK(RedCodeUserText.localizedConversationName(name))
        }
        XCTAssertEqual(RedCodeUserText.notificationTitle(chatDisplayName: "群聊", senderName: "Bob"), "Chat grupal")
        XCTAssertEqual(RedCodeUserText.notificationTitle(chatDisplayName: "Alice", senderName: "Bob"), "Alice")
        XCTAssertEqual(RedCodeUserText.notificationTitle(chatDisplayName: nil, senderName: "Bob"), "Bob")
        XCTAssertEqual(RedCodeUserText.notificationTitle(chatDisplayName: "", senderName: "Bob"), "Bob")
    }

    func testVoiceTranscriptionLanguageNamesHaveNoCJKInSpanish() {
        RedCodeL10n.override = .spanish
        defer { RedCodeL10n.override = nil }
        XCTAssertEqual(VoiceTranscriptionLanguage.chinese.displayName, "Chino")
        for language in VoiceTranscriptionLanguage.allCases { assertNoCJK(language.displayName) }
        XCTAssertEqual(VoiceTranscriptionLanguage.chinese.localeCandidates, ["zh-CN"])
    }

    func testGroupRuleMessagesAreLocalizedIncludingQuotaTemplate() {
        let cases: [(String, String)] = [
            ("群成员已达到上限", "group_full"),
            ("只有群主和管理员可以发起投票", "group_poll_create_forbidden"),
            ("只有群主和管理员可以审核入群邀请", "group_invite_review_forbidden"),
            ("管理员不能撤回群主的消息", "group_recall_owner_forbidden"),
            ("只有群主和管理员可以置顶/取消置顶消息", "group_pin_forbidden"),
            ("拒绝原因不能超过 200 字", "group_reject_reason_too_long"),
            ("不能封禁群主或管理员", "group_ban_admin_forbidden"),
            ("仅支持删除自己发送的消息", "chat_delete_own_only"),
            ("投票不存在", "poll_not_found"),
        ]
        for (raw, key) in cases {
            let expected = RedCodeL10n.string(key)
            XCTAssertNotEqual(expected, key)
            assertNoCJK(expected)
            XCTAssertEqual(RedCodeUserText.sanitize(raw), expected, raw)
            XCTAssertEqual(
                RedCodeUserText.message(for: NetworkFailure(kind: .forbidden, message: raw)), expected, raw)
            XCTAssertEqual(RedCodeUserText.message(for: NetworkFailure(kind: .unknown, message: raw)), expected, raw)
            for language in AppLanguage.allCases {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(language) 缺少 \(key)")
            }
        }
        let quota = RedCodeUserText.sanitize("可添加成员数量超出上限，仅剩 7 个名额")
        XCTAssertEqual(quota, RedCodeL10n.format("group_add_quota_exceeded", 7))
        XCTAssertTrue(quota.contains("7"))
        assertNoCJK(quota)
        XCTAssertEqual(
            RedCodeUserText.message(for: NetworkFailure(kind: .unknown, message: "可添加成员数量超出上限，仅剩 0 个名额")),
            RedCodeL10n.format("group_add_quota_exceeded", 0)
        )
        for language in AppLanguage.allCases {
            XCTAssertTrue(RedCodeL10n.format("group_add_quota_exceeded", 12, language: language).contains("12"), "\(language)")
        }
    }

    func testFriendRequestWithdrawDisabledMessageIsLocalized() {
        let raw = "当前不允许撤回好友申请"
        RedCodeL10n.override = .spanish
        defer { RedCodeL10n.override = nil }
        let spanish = "Actualmente no se permite retirar solicitudes de amistad"
        XCTAssertEqual(RedCodeL10n.string("contacts_request_withdraw_disabled"), spanish)
        XCTAssertEqual(RedCodeUserText.sanitize(raw), spanish)
        XCTAssertEqual(
            RedCodeUserText.message(for: NetworkFailure(kind: .forbidden, message: raw, statusCode: 403)), spanish)
        // 服务端对西语请求直接返回西语原文时保持不变。
        XCTAssertEqual(RedCodeUserText.sanitize(spanish), spanish)
        for language in AppLanguage.allCases {
            let text = RedCodeL10n.string("contacts_request_withdraw_disabled", language: language)
            XCTAssertNotEqual(text, "contacts_request_withdraw_disabled", "\(language)")
            if !language.isChinese && language != .japanese { assertNoCJK(text) }
        }
        XCTAssertEqual(RedCodeL10n.string("contacts_request_withdraw_disabled", language: .simplifiedChinese), raw)
    }

    func testAllNewKeysExistInEveryLanguage() {
        let keys = ["error_unauthorized", "error_forbidden", "error_not_found", "error_server", "error_e2ee",
                    "auth_account_invalid", "settings_account_required", "settings_code_required",
                    "settings_nickname_updated", "settings_password_reset_done", "settings_default_user_name",
                    "chat_default_private", "chat_default_group", "chat_encrypted_message",
                    "chat_encrypted_attachment", "chat_decrypt_failed", "push_hidden_preview",
                    "push_encrypted_placeholder", "chat_upload_state_incomplete", "chat_thumbnail_invalid",
                    "chat_upload_room_ended", "chat_message_mode_changed", "chat_quote_unsupported_e2ee",
                    "common_back", "diag_report_title", "diag_report_recent", "diag_report_no_records"]
        for language in AppLanguage.allCases {
            for key in keys {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(language) 缺少 \(key)")
            }
        }
        for key in keys where key != "settings_default_user_name" {
            assertNoCJK(RedCodeL10n.string(key, language: .spanish))
        }
    }

    // MARK: 好友通过系统消息

    func testFriendAddedNoticeIsLocalizedToSpanish() {
        let text = "你与 Alice 已成为好友，开始聊天吧！"
        XCTAssertEqual(
            RedCodeUserText.localizedFriendAddedNotice(text),
            "Ahora tú y Alice sois amigos. ¡Empieza a chatear!"
        )
        XCTAssertEqual(
            RedCodeUserText.localizedSummary(text),
            "Ahora tú y Alice sois amigos. ¡Empieza a chatear!"
        )
    }

    func testFriendAddedNoticeKeepsNamesWithSpacesAndSpecialCharacters() {
        for name in ["Ana María 张", "a%@b [x] $1", "O'Neil \"Q\"", "😀 Bob"] {
            let text = "你与 \(name) 已成为好友，开始聊天吧！"
            XCTAssertEqual(
                RedCodeUserText.localizedFriendAddedNotice(text),
                "Ahora tú y \(name) sois amigos. ¡Empieza a chatear!"
            )
        }
    }

    func testFriendAddedNoticeReturnsNilForNonMatching() {
        for text in ["你与 Alice 已成为好友", "Hola", "[图片]你与 A 已成为好友，开始聊天吧！", "你与  已成为好友，开始聊天吧！"] {
            XCTAssertNil(RedCodeUserText.localizedFriendAddedNotice(text), text)
        }
        XCTAssertEqual(RedCodeUserText.localizedSummary("Hola mundo"), "Hola mundo")
    }

    func testFriendAddedNoticeKeepsChineseInChineseUI() {
        let text = "你与 Alice 已成为好友，开始聊天吧！"
        XCTAssertEqual(RedCodeUserText.localizedFriendAddedNotice(text, language: .simplifiedChinese), text)
    }

    func testFriendAddedNoticeHasTranslationsForAllLanguages() {
        for language in AppLanguage.allCases {
            let text = RedCodeUserText.localizedFriendAddedNotice("你与 Bob 已成为好友，开始聊天吧！", language: language)
            XCTAssertNotNil(text)
            XCTAssertTrue(text?.contains("Bob") == true, "\(language)")
        }
    }
}
