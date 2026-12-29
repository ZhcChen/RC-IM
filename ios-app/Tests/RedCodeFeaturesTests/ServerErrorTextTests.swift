import XCTest
import RedCodeCore
import RedCodeNetworking
@testable import RedCodeFeatures

/// T051：服务端错误语言——`X-App-Lang` 随界面语言、业务码映射全覆盖、未映射错误的分类提示与原文附注。
final class ServerErrorTextTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        ServerMessageLanguage.update(uiLanguageTag: "es")
        super.tearDown()
    }

    /// 服务端全部业务码（`api/src/error.rs` `AppError::error_code`，2026-12-01 v4）。新增码时这里与映射表同步。
    static let allServerCodes: [Int] = [
        40001, 40002, 40003, 40004,
        40301, 40302, 40303, 40304, 40305, 40306,
        40401, 40410, 40411,
        40901, 40902, 40903,
        41001, 41002, 41003, 41004,
        42201, 42202, 42601, 42901, 42902,
        50001, 50101, 50201, 50301, 50302,
    ]

    /// 在 `RedCodeUserText.networkMessage` 里先于映射表单独处理的码（各自已有专用文案）。
    static let handledBeforeTable: Set<Int> = [40303, 40305, 40306, 40411]

    // MARK: - 请求头

    func testHeaderValueFollowsUILanguageAndFallsBackToSpanish() {
        XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: "zh-CN"), "zh")
        XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: "zh-TW"), "zh")
        XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: "zh-Hant"), "zh")
        XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: "zh_Hans"), "zh")
        XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: "es"), "es")
        for tag in ["en", "fr", "de", "ja", "ru", "hi", "", "pt-BR"] {
            XCTAssertEqual(ServerMessageLanguage.headerValue(forUILanguageTag: tag), "es", tag)
        }
        // 每种可选界面语言都只会发服务端支持的两个值之一。
        for language in AppLanguage.allCases {
            let value = ServerMessageLanguage.headerValue(forUILanguageTag: language.languageTag)
            XCTAssertEqual(value, language.isChinese ? "zh" : "es", language.rawValue)
        }
    }

    @MainActor
    func testLanguageStoreUpdatesHeader() throws {
        let defaults = try XCTUnwrap(UserDefaults(suiteName: "ServerErrorTextTests.\(UUID().uuidString)"))
        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["en-US"] }, policy: .standard)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "es", "跟随系统解析为英语 -> es")
        store.select(.simplifiedChinese)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "zh")
        store.select(.traditionalChinese)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "zh")
        store.select(.french)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "es")
        store.select(.spanish)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "es")

        // 西语固定版：无论保存过什么语言都发 es。
        defaults.set("zh-CN", forKey: AppLanguageStore.defaultsKey)
        _ = AppLanguageStore(defaults: defaults, systemLanguages: { ["zh-Hans-CN"] }, policy: .spanishFixed)
        XCTAssertEqual(APIClient.appLanguageHeaderValue, "es")
    }

    // MARK: - 映射表覆盖（反向验证）

    func testEveryServerCodeIsMappedExactlyOnce() {
        let dedicated = Set(ServerErrorText.dedicatedKeys.keys)
        let category = Set(ServerErrorText.categoryKeys.keys)
        XCTAssertTrue(dedicated.isDisjoint(with: category), "同一个码不能既是专用又是分类")
        XCTAssertTrue(dedicated.isDisjoint(with: Self.handledBeforeTable))
        let covered = dedicated.union(category).union(Self.handledBeforeTable)
        XCTAssertEqual(covered, Set(Self.allServerCodes), "未覆盖：\(Set(Self.allServerCodes).subtracting(covered))")
    }

    func testAllMappedKeysExistInEveryLanguage() {
        let keys = Set(ServerErrorText.dedicatedKeys.values).union(ServerErrorText.categoryKeys.values).union([
            "error_with_server_detail", "error_unauthorized", "error_forbidden", "error_not_found", "error_conflict",
            "error_invalid_request", "error_upgrade_required", "error_rate_limited", "error_server",
        ])
        for language in AppLanguage.allCases {
            for key in keys {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(language.rawValue) 缺 \(key)")
            }
        }
        // 新增文案不能是英文占位：西语、中文与英文不同。
        for key in ["error_conflict", "error_invalid_request", "error_account_deleted", "error_upgrade_required"] {
            let english = RedCodeL10n.string(key, language: .english)
            for language in AppLanguage.allCases where language != .english {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), english, "\(language.rawValue) \(key)")
            }
        }
    }

    /// 语义固定的码：不论服务端原文是什么语言，三种界面都显示按码本地化的文案。
    func testDedicatedCodesIgnoreServerTextInEveryLanguage() {
        let cases: [(Int, Int, String)] = [
            (404, 40410, "error_account_deleted"),
            (410, 41001, "v4_groups_join_expired_title"),
            (410, 41004, "v4_groups_join_dissolved_title"),
            (409, 40903, "v4_groups_join_member_title"),
            (403, 40304, "v4_groups_join_banned_title"),
            (403, 40302, "error_forbidden"),
            (426, 42601, "error_upgrade_required"),
        ]
        for language in [AppLanguage.english, .simplifiedChinese, .spanish, .traditionalChinese, .japanese] {
            RedCodeL10n.override = language
            for (status, code, key) in cases {
                for raw in ["El enlace de invitación ha caducado", "邀请链接已过期"] {
                    let failure = NetworkFailure.http(statusCode: status, message: raw, serverCode: code)
                    XCTAssertEqual(RedCodeUserText.message(for: failure), RedCodeL10n.string(key), "\(language) \(code)")
                }
            }
        }
    }

    // MARK: - 未映射错误

    func testRawShownOnlyWhenItMatchesUILanguage() {
        let spanish = "No se puede eliminar a este miembro"
        let chinese = "不能移除该成员"

        RedCodeL10n.override = .spanish
        XCTAssertEqual(message(spanish, code: 40301, status: 403), spanish, "西语界面直出西语原文")

        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(message(chinese, code: 40301, status: 403), chinese, "简中界面直出中文原文")

        RedCodeL10n.override = .english
        XCTAssertEqual(
            message(spanish, code: 40301, status: 403),
            "You don't have permission to do this (\(spanish))",
            "英文界面：分类提示 + 西语原文"
        )
        XCTAssertEqual(
            message(chinese, code: 40301, status: 403),
            RedCodeL10n.string("error_forbidden"),
            "英文界面不附中文原文"
        )

        RedCodeL10n.override = .traditionalChinese
        XCTAssertEqual(
            message(chinese, code: 40401, status: 404),
            "請求的內容不存在或已被刪除（\(chinese)）",
            "繁中界面：繁体分类提示 + 简体原文"
        )

        RedCodeL10n.override = .french
        XCTAssertEqual(
            message(spanish, code: 42201, status: 400),
            "\(ServerErrorText.trimmingTerminalPunctuation(RedCodeL10n.string("error_invalid_request"))) (\(spanish))"
        )
    }

    func testCategoryFallsBackToStatusAndThenCallerFallback() {
        RedCodeL10n.override = .german
        XCTAssertEqual(message("HTTP 409", code: nil, status: 409), RedCodeL10n.string("error_conflict"))
        XCTAssertEqual(message("", code: nil, status: 503), RedCodeL10n.string("error_server"))
        XCTAssertEqual(
            RedCodeUserText.message(
                for: NetworkFailure.http(statusCode: 418, message: "HTTP 418"),
                fallback: "Speichern fehlgeschlagen"
            ),
            "Speichern fehlgeschlagen",
            "认不出的状态码用调用方兜底"
        )
    }

    func testKnownChineseMessagesStillWinOverCategory() {
        RedCodeL10n.override = .english
        XCTAssertEqual(
            message("群成员已达到上限", code: 40301, status: 403),
            RedCodeL10n.string("group_full"),
            "zh 请求头下中文文案表重新生效"
        )
    }

    func testClientSideFailuresWithoutStatusKeepPreviousRules() {
        RedCodeL10n.override = .english
        XCTAssertEqual(
            RedCodeUserText.message(for: NetworkFailure(kind: .decoding, message: "响应解析失败")),
            RedCodeL10n.string("error_generic")
        )
        XCTAssertEqual(
            RedCodeUserText.message(for: NetworkFailure(kind: .timeout, message: "x")),
            RedCodeL10n.string("network_request_timeout")
        )
    }

    // MARK: - 审查修复（F1 英文原文、F2 内部细节、F8 标点）

    /// 服务端英文字面量（`api/src` 中出现次数最多的几条）与西语译文的语言判定。
    func testRawLanguageHeuristic() {
        for english in [
            "Invalid user ID in token", "Room not found", "User is not a member of this room",
            "You are not a member of this room", "Invalid user ID", "Group settings not found",
            "Join request not found or already reviewed", "Room is not joinable", "Invalid pagination bounds",
            "Status is required", "User is not muted", "Room has no members",
        ] {
            XCTAssertEqual(ServerErrorText.rawLanguage(english), .english, english)
        }
        for spanish in [
            "Ya son amigos, no se puede añadir de nuevo", "No se puede eliminar a este miembro",
            "El grupo no existe", "Solo el propietario puede disolver el grupo", "¿Seguro?",
        ] {
            XCTAssertEqual(ServerErrorText.rawLanguage(spanish), .spanish, spanish)
        }
        XCTAssertEqual(ServerErrorText.rawLanguage("不能移除该成员"), .chinese)
        XCTAssertEqual(ServerErrorText.rawLanguage("Usuario bloqueado"), .unknown)
    }

    /// F1：西语界面（含西语固定版）不直出、也不附英文原文，只给西语分类提示。
    func testEnglishRawNeverShownOnSpanishUI() {
        let cases: [(String, Int, Int, String)] = [
            ("Room not found", 40401, 404, "error_not_found"),
            ("You are not a member of this room", 40301, 403, "error_forbidden"),
            ("Invalid user ID", 42201, 422, "error_invalid_request"),
            ("Invalid user ID in token", 40002, 401, "error_unauthorized"),
        ]
        RedCodeL10n.override = .spanish
        for (raw, code, status, key) in cases {
            XCTAssertEqual(message(raw, code: code, status: status), RedCodeL10n.string(key), raw)
        }
        // 英文界面直出英文原文；法语界面分类提示 + 英文原文；简中界面分类提示 + 英文原文。
        RedCodeL10n.override = .english
        XCTAssertEqual(message("Room not found", code: 40401, status: 404), "Room not found")
        RedCodeL10n.override = .french
        XCTAssertEqual(
            message("Room not found", code: 40401, status: 404),
            "\(ServerErrorText.trimmingTerminalPunctuation(RedCodeL10n.string("error_not_found"))) (Room not found)"
        )
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(message("Room not found", code: 40401, status: 404), "请求的内容不存在或已被删除（Room not found）")
        // 西语原文在西语界面照常直出（含无重音、无虚词命中的短句）。
        RedCodeL10n.override = .spanish
        XCTAssertEqual(message("Usuario bloqueado", code: 40301, status: 403), "Usuario bloqueado")
    }

    /// F2：5xx / 5xxxx 一律不直出也不附原文（S3、Redis 等内部错误）。
    func testServerFaultsNeverShowRaw() {
        let samples: [(String, Int?, Int)] = [
            ("上传文件到 S3 兼容对象存储 失败: dispatch failure", 50001, 500),
            ("Error al subir el archivo al almacenamiento", 50001, 500),
            ("Connection reset by peer", 50301, 503),
            ("缓存服务不可用", nil, 502),
        ]
        for language in [AppLanguage.simplifiedChinese, .spanish, .english, .traditionalChinese, .french] {
            RedCodeL10n.override = language
            for (raw, code, status) in samples {
                let text = message(raw, code: code, status: status)
                XCTAssertFalse(text.contains(raw), "\(language) \(raw) -> \(text)")
                let key = code == 50001 ? "error_generic" : "error_server"
                XCTAssertEqual(text, RedCodeL10n.string(key), "\(language) \(raw)")
            }
        }
    }

    /// F2：4xx 也可能带响应体或内部细节：XML、HTML、JSON、堆栈、路径、超长文本都不展示。
    func testLeakyRawNeverShownInAnyLanguage() {
        let leaks = [
            #"<?xml version="1.0"?><Error><Code>AccessDenied</Code><Message>Request has expired</Message></Error>"#,
            "<html><body><h1>413 Request Entity Too Large</h1></body></html>",
            #"{"error":"bad request","trace_id":"abc"}"#,
            "thread 'tokio-runtime-worker' panicked at src/handlers/chat.rs:42:5",
            "Error: NoSuchKey\n    at S3Client.send (/app/node_modules/sdk/index.js:10:5)",
            "No se pudo leer /var/lib/redcode/uploads/a.png",
            "sqlx::Error: RowNotFound",
            "No se puede " + String(repeating: "procesar ", count: 20),
        ]
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for raw in leaks {
                let text = message(raw, code: 40401, status: 404)
                XCTAssertEqual(text, RedCodeL10n.string("error_not_found"), "\(language) \(raw)")
            }
        }
    }

    /// F8：分类提示末尾的句号在拼接括号原文前去掉。
    func testDetailJoinDropsTerminalPunctuation() {
        XCTAssertEqual(ServerErrorText.trimmingTerminalPunctuation("没有权限执行此操作。"), "没有权限执行此操作")
        XCTAssertEqual(ServerErrorText.trimmingTerminalPunctuation("Try again."), "Try again")
        XCTAssertEqual(ServerErrorText.trimmingTerminalPunctuation("कृपया पुनः प्रयास करें।"), "कृपया पुनः प्रयास करें")
        RedCodeL10n.override = .german
        let text = message("Ya son amigos", code: 40901, status: 409)
        XCTAssertFalse(text.contains(". ("), text)
        XCTAssertTrue(text.hasSuffix("(Ya son amigos)"), text)
    }

    private func message(_ raw: String, code: Int?, status: Int) -> String {
        RedCodeUserText.message(for: NetworkFailure.http(statusCode: status, message: raw, serverCode: code))
    }
}
