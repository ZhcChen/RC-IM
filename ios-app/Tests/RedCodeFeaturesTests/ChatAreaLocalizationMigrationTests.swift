import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

final class ChatAreaLocalizationMigrationTests: XCTestCase {
    private let migratedKeys = [
        "chat_type_attachment", "chat_type_system", "chat_type_mixed", "chat_actions_unavailable",
        "chat_invalid_response", "chat_sticker_download_failed", "chat_sticker_load_failed",
        "chat_search_source_local", "chat_search_source_remote", "chat_search_content_hint",
        "chat_search_filter_room", "chat_search_all_rooms", "chat_search_filter_type", "chat_search_all_types",
        "chat_search_indexing", "chat_search_footer", "chat_search_no_results", "chat_search_enter_keyword",
        "chat_search_no_match", "chat_search_result_line", "chat_search_results_header",
        "media_transcribe_action", "media_transcribe_release_hint", "media_transcribe_unsupported",
        "media_transcribe_not_authorized", "media_transcribe_empty", "media_transcribe_failed",
        "media_transcribe_cancelled", "media_transcribing", "media_keyboard_input",
    ]

    func testMigratedKeysExistInChineseAndEnglish() {
        for key in migratedKeys {
            XCTAssertNotEqual(RedCodeL10n.string(key, language: .simplifiedChinese), key, "zh-Hans 缺 \(key)")
            XCTAssertNotEqual(RedCodeL10n.string(key, language: .english), key, "en 缺 \(key)")
        }
    }

    func testAttachmentFallbackNamesFollowSelectableLanguageAndNeverChinese() {
        let saved = RedCodeL10n.override
        defer { RedCodeL10n.override = saved }
        // 正常版：未选择时为西语；选择英文后跟随英文；选择简体 / 繁體中文后跟随中文。
        RedCodeL10n.override = nil
        XCTAssertEqual(ChatMessageType.image.attachmentFallbackName, "Imagen")
        XCTAssertEqual(ChatMessageType.mixed.attachmentFallbackName, "Archivo adjunto")
        XCTAssertEqual(ChatMessageType.system.attachmentFallbackName, "Mensaje del sistema")
        RedCodeL10n.override = .english
        XCTAssertEqual(ChatMessageType.image.attachmentFallbackName, RedCodeL10n.string("chat_type_image", language: .english))
        XCTAssertEqual(ChatMessageType.audio.attachmentFallbackName, "Voice")
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(ChatMessageType.audio.attachmentFallbackName, RedCodeL10n.string("chat_type_audio", language: .simplifiedChinese))
        RedCodeL10n.override = .traditionalChinese
        XCTAssertEqual(ChatMessageType.audio.attachmentFallbackName, RedCodeL10n.string("chat_type_audio", language: .traditionalChinese))
    }

    func testSearchResultLineFormatsSenderAndText() {
        XCTAssertEqual(RedCodeL10n.format("chat_search_result_line", "Ana", "hola", language: .english), "Ana: hola")
    }
}
