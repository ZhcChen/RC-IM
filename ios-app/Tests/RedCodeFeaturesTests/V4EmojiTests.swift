import Lottie
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 自绘表情（011 FR-013，T027 2b）：清单与导出资产一致、编码往返、大表情判定、最近使用与本机偏好、Lottie 可解码。
@MainActor
final class V4EmojiTests: XCTestCase {
    static let repo = URL(fileURLWithPath: #filePath)
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

    private struct Manifest: Decodable {
        struct Entry: Decodable {
            let codepoint: String
            let char: String
            let category: String
            let panel: Bool
            let file: String
            let bigFile: String
        }
        let emojis: [Entry]
    }

    private func manifest() throws -> Manifest {
        let data = try Data(contentsOf: Self.repo.appendingPathComponent("ui-v4/export/emoji/manifest.json"))
        return try JSONDecoder().decode(Manifest.self, from: data)
    }

    // MARK: 清单

    func testCatalogMatchesExportedManifest() throws {
        let manifest = try manifest()
        XCTAssertEqual(V4EmojiCatalog.entries.count, manifest.emojis.count)
        for exported in manifest.emojis {
            let entry = try XCTUnwrap(V4EmojiCatalog.entries.first { $0.char == exported.char }, exported.char)
            XCTAssertEqual(entry.category.rawValue, exported.category, exported.char)
            XCTAssertEqual(entry.inPanel, exported.panel, exported.char)
            XCTAssertEqual(V4EmojiCatalog.assetName(for: exported.char), exported.file)
            XCTAssertEqual(V4EmojiCatalog.assetName(for: exported.char, big: true), exported.bigFile)
        }
        // 面板 = v3 基础表情清单（消息里存的字符不变），😮 只用于快捷回应。
        XCTAssertEqual(V4EmojiCategory.allCases.flatMap(V4EmojiCatalog.panel).sorted(), redCodeBuiltInEmoji.sorted())
        XCTAssertFalse(V4EmojiCatalog.panel(.smileys).contains("😮"))
        XCTAssertTrue(V4EmojiCatalog.contains("😮"))
        XCTAssertTrue(V4EmojiCatalog.quickReactions.allSatisfy(V4EmojiCatalog.contains))
    }

    func testEveryEmojiHasStaticImagesAndLottieAssetsInTheApp() throws {
        let assets = Self.repo.appendingPathComponent("ios-app/App/Assets.xcassets")
        let fm = FileManager.default
        for entry in V4EmojiCatalog.entries {
            let name = try XCTUnwrap(V4EmojiCatalog.assetName(for: entry.char))
            let big = try XCTUnwrap(V4EmojiCatalog.assetName(for: entry.char, big: true))
            for suffix in ["", "@2x", "@3x"] {
                XCTAssertTrue(fm.fileExists(atPath: assets.appendingPathComponent("V4Emoji/\(name).imageset/\(name)\(suffix).png").path), name + suffix)
            }
            XCTAssertTrue(fm.fileExists(atPath: assets.appendingPathComponent("V4Emoji/\(big).imageset/\(big)@3x.png").path), big)
            // Lottie 数据资产与导出结果逐字节一致（导出脚本改动后需要同步复制）。
            let lottie = assets.appendingPathComponent("V4EmojiLottie/\(name).dataset/\(name).json")
            let exported = Self.repo.appendingPathComponent("ui-v4/export/emoji/lottie/\(name).json")
            XCTAssertEqual(try Data(contentsOf: lottie), try Data(contentsOf: exported), name)
        }
    }

    /// 73 个 Lottie 全部能被官方 lottie-ios 解码（T020 遗留：尚未在三端官方库实测）。
    func testAllLottieAnimationsDecodeWithOfficialLibrary() throws {
        for entry in V4EmojiCatalog.entries {
            let name = try XCTUnwrap(V4EmojiCatalog.lottieAssetName(for: entry.char))
            let data = try Data(contentsOf: Self.repo.appendingPathComponent("ui-v4/export/emoji/lottie/\(name).json"))
            let animation = try LottieAnimation.from(data: data)
            XCTAssertGreaterThan(animation.duration, 0.2, name)
            XCTAssertEqual(animation.size.width, 64, name)
        }
    }

    func testAssetLoaderReadsLottieThroughInjectedLoader() {
        let original = V4EmojiAssets.lottieLoader
        defer { V4EmojiAssets.lottieLoader = original; V4EmojiAssets.resetCache() }
        var requested: [String] = []
        V4EmojiAssets.lottieLoader = { name in
            requested.append(name)
            return try? Data(contentsOf: Self.repo.appendingPathComponent("ui-v4/export/emoji/lottie/\(name).json"))
        }
        V4EmojiAssets.resetCache()
        XCTAssertNotNil(V4EmojiAssets.animation(for: "👍"))
        XCTAssertNotNil(V4EmojiAssets.animation(for: "👍"))
        XCTAssertEqual(requested, ["v4_emoji_1f44d"], "解码结果缓存")
        XCTAssertNil(V4EmojiAssets.animation(for: "🦄"), "不是自绘表情")
    }

    // MARK: 编码

    func testAssetNamesStripVariationSelectorAndRoundTripToStoredCharacter() {
        XCTAssertEqual(V4EmojiCatalog.assetName(for: "✌️"), "v4_emoji_270c")
        XCTAssertEqual(V4EmojiCatalog.assetName(for: "❤"), "v4_emoji_2764", "不带 FE0F 的写法也认")
        XCTAssertEqual(V4EmojiCatalog.assetName(for: "😀", big: true), "v4_emoji_big_1f600")
        XCTAssertNil(V4EmojiCatalog.assetName(for: "a"))
        XCTAssertNil(V4EmojiCatalog.assetName(for: "🦄"))
        // 存进消息的始终是清单里的字符（与 v3 一致），读回时同一字符。
        for entry in V4EmojiCatalog.entries {
            XCTAssertEqual(V4EmojiCatalog.canonical(entry.char), entry.char)
            XCTAssertEqual(V4EmojiCatalog.canonical(V4EmojiCatalog.strippingVariation(entry.char)), entry.char)
        }
        XCTAssertEqual(V4EmojiCatalog.canonical("☀"), "☀️")
    }

    // MARK: 大表情

    func testEmojiOnlyDetectsOneToThreeEmojis() {
        XCTAssertNil(V4EmojiCatalog.emojiOnly(""))
        XCTAssertNil(V4EmojiCatalog.emojiOnly("   "))
        XCTAssertEqual(V4EmojiCatalog.emojiOnly("👍"), ["👍"])
        XCTAssertEqual(V4EmojiCatalog.emojiOnly(" 😂 "), ["😂"])
        XCTAssertEqual(V4EmojiCatalog.emojiOnly("😀 👍❤"), ["😀", "👍", "❤️"])
        XCTAssertNil(V4EmojiCatalog.emojiOnly("😀😀😀😀"), "4 个不放大")
        XCTAssertNil(V4EmojiCatalog.emojiOnly("hola 👍"), "含文字")
        XCTAssertNil(V4EmojiCatalog.emojiOnly("👍!"), "含标点")
        XCTAssertNil(V4EmojiCatalog.emojiOnly("🦄"), "不认识的 emoji")
        XCTAssertEqual(V4EmojiCatalog.emojiOnly("✌️✌"), ["✌️", "✌️"])
        XCTAssertEqual(V4EmojiCatalog.bigEmojiSize(count: 1), 120)
        XCTAssertEqual(V4EmojiCatalog.bigEmojiSize(count: 2), 88)
        XCTAssertEqual(V4EmojiCatalog.bigEmojiSize(count: 3), 72)
    }

    private func text(_ content: String, quote: ChatMessageQuote? = nil, parts: [ChatMessagePart] = []) -> ChatMessage {
        ChatMessage(
            id: "m", roomID: "r", senderID: "a", senderName: "A", content: content,
            messageType: .text, timestamp: Date(), quotedMessage: quote, parts: parts
        )
    }

    func testBubbleKindUsesBigEmojiOnlyForPlainEmojiText() {
        XCTAssertEqual(V4BubbleKind.resolve(text("👍")), .bigEmoji(["👍"]))
        XCTAssertEqual(V4BubbleKind.resolve(text("🎉🎉🎉")), .bigEmoji(["🎉", "🎉", "🎉"]))
        XCTAssertEqual(V4BubbleKind.resolve(text("🎉🎉🎉🎉")), .text)
        XCTAssertEqual(V4BubbleKind.resolve(text("ok 👍")), .text)
        XCTAssertEqual(V4BubbleKind.resolve(text("")), .text)
        let quote = ChatMessageQuote(id: "q", roomID: "r", senderID: "b", senderName: "B", content: "hola", messageType: .text, timestamp: Date())
        XCTAssertEqual(V4BubbleKind.resolve(text("👍", quote: quote)), .text, "引用回复保留气泡")
        let preview = ChatMessagePart(
            position: 0, partType: .text, text: "👍",
            extra: ChatMessagePart.Extra(pollID: nil, linkPreview: ChatLinkPreviewSnapshot(url: "https://a.com", title: "A"))
        )
        XCTAssertEqual(V4BubbleKind.resolve(text("👍", parts: [preview])), .text)
        XCTAssertTrue(V4BubbleKind.bigEmoji(["👍"]).isBubbleless)
        XCTAssertFalse(V4BubbleKind.text.isBubbleless)
    }

    // MARK: 最近使用与偏好

    private func defaults() -> UserDefaults {
        let name = UserDefaults.testSuiteName("v4-emoji-tests-")
        let defaults = UserDefaults(suiteName: name)!
        UserDefaults.removeTestSuite(name)
        return defaults
    }

    func testRecentsMoveToFrontKeepEightAndPersist() {
        let store = defaults()
        let recents = V4EmojiRecents(defaults: store)
        XCTAssertEqual(recents.emoji, V4EmojiCatalog.defaultRecent)
        recents.recordEmoji("🔥")
        XCTAssertEqual(recents.emoji.first, "🔥")
        XCTAssertEqual(recents.emoji.filter { $0 == "🔥" }.count, 1)
        recents.recordEmoji("❤")
        XCTAssertEqual(recents.emoji.first, "❤️", "按规范写法记录")
        for emoji in ["😀", "😃", "😄", "😁", "😆", "😅", "😉", "😎", "🤔"] { recents.recordEmoji(emoji) }
        XCTAssertEqual(recents.emoji.count, V4EmojiRecents.limit)
        recents.recordEmoji("🦄")
        XCTAssertEqual(recents.emoji.first, "🤔", "不认识的不记录")
        recents.recordSticker(packID: "p", itemID: "i1")
        recents.recordSticker(packID: "p", itemID: "i2")
        recents.recordSticker(packID: "p", itemID: "i1")
        XCTAssertEqual(recents.stickers, ["p/i1", "p/i2"])
        let reloaded = V4EmojiRecents(defaults: store)
        XCTAssertEqual(reloaded.emoji, recents.emoji)
        XCTAssertEqual(reloaded.stickers, ["p/i1", "p/i2"])
    }

    func testChatPreferencesDefaultOnAndPersist() {
        let store = defaults()
        let prefs = V4ChatPreferences(defaults: store)
        XCTAssertTrue(prefs.bigEmojiAnimation)
        XCTAssertTrue(prefs.linkPreviewDisplay)
        prefs.setBigEmojiAnimation(false)
        prefs.setLinkPreviewDisplay(false)
        let reloaded = V4ChatPreferences(defaults: store)
        XCTAssertFalse(reloaded.bigEmojiAnimation)
        XCTAssertFalse(reloaded.linkPreviewDisplay)
    }

    func testVoiceTimeLabelShowsTenths() {
        XCTAssertEqual(V4VoiceTime.label(elapsed: 0), "0:00,0")
        XCTAssertEqual(V4VoiceTime.label(elapsed: 3.46), "0:03,4")
        XCTAssertEqual(V4VoiceTime.label(elapsed: 75.9), "1:15,9")
        XCTAssertEqual(V4VoiceTime.label(elapsed: -2), "0:00,0")
    }

    func testEmojiStringsLocalizedInAllLanguages() {
        defer { RedCodeL10n.override = nil }
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for key in ["v4_emoji_tab_emoji", "v4_emoji_tab_stickers", "v4_emoji_recent", "chat_type_sticker",
                        "v4_attach_tab_photos", "v4_voice_lock", "v4_voice_hint", "v4_voice_locked_hint"]
                + V4EmojiCategory.allCases.map(\.titleKey) {
                XCTAssertNotEqual(RedCodeL10n.string(key), key, "\(language) \(key)")
            }
        }
    }
}
