import XCTest
@testable import RedCodeFeatures

/// L10nMedia 表：zh-Hans / en 键集一致、占位符一致，且批次 C 源码里引用的键都能解析（不回退成 key 本身）。
final class MediaLocalizationTests: XCTestCase {
    private var featuresRoot: URL {
        URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("Sources/RedCodeFeatures")
    }

    private func loadStrings(_ language: String) throws -> [String: String] {
        let url = featuresRoot.appendingPathComponent("Resources/\(language).lproj/L10nMedia.strings")
        let dictionary = NSDictionary(contentsOf: url) as? [String: String]
        return try XCTUnwrap(dictionary, "无法解析 \(url.path)")
    }

    private func placeholders(_ text: String) -> [String] {
        let regex = try! NSRegularExpression(pattern: "%(\\d+\\$)?[@dlfs]+")
        return regex.matches(in: text, range: NSRange(text.startIndex..., in: text)).map { String(text[Range($0.range, in: text)!]) }.sorted()
    }

    func testChineseAndEnglishTablesHaveSameKeysAndPlaceholders() throws {
        let zh = try loadStrings("zh-Hans")
        let en = try loadStrings("en")
        XCTAssertEqual(Set(zh.keys), Set(en.keys))
        for (key, value) in zh {
            XCTAssertFalse(value.isEmpty, key)
            XCTAssertFalse((en[key] ?? "").isEmpty, key)
            XCTAssertEqual(placeholders(value), placeholders(en[key] ?? ""), "占位符不一致：\(key)")
        }
    }

    func testKeysDoNotCollideWithGeneralTable() throws {
        let general = try XCTUnwrap(NSDictionary(contentsOf: featuresRoot.appendingPathComponent("Resources/en.lproj/Localizable.strings")) as? [String: String])
        let media = try loadStrings("en")
        XCTAssertTrue(Set(general.keys).isDisjoint(with: Set(media.keys)), "与 Localizable 重复：\(Set(general.keys).intersection(Set(media.keys)))")
    }

    func testEveryKeyReferencedByBatchCSourcesResolvesInBothLanguages() throws {
        let files = [
            "VoiceMediaControllers.swift", "PollViews.swift", "PollController.swift", "ChatExtensionViews.swift",
            "ChatExtensionControllers.swift", "Chat/AttachmentContentView.swift", "Chat/ChatComposerPanels.swift",
        ] + ["Media", "Stickers"].flatMap { dir -> [String] in
            let names = (try? FileManager.default.contentsOfDirectory(atPath: featuresRoot.appendingPathComponent(dir).path)) ?? []
            return names.filter { $0.hasSuffix(".swift") }.map { "\(dir)/\($0)" }
        }
        let keyPattern = try NSRegularExpression(pattern: "\"([a-z][a-z0-9]*(?:_[a-z0-9]+)+|processing)\"")
        var keys = Set<String>()
        for file in files {
            let text = try String(contentsOf: featuresRoot.appendingPathComponent(file))
            for line in text.split(separator: "\n") where line.contains("L10n") || line.contains("Key") {
                let source = String(line)
                for match in keyPattern.matches(in: source, range: NSRange(source.startIndex..., in: source)) {
                    keys.insert(String(source[Range(match.range(at: 1), in: source)!]))
                }
            }
        }
        XCTAssertGreaterThan(keys.count, 80)
        for key in keys.sorted() {
            for language in [AppLanguage.simplifiedChinese, .english] {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(key) 在 \(language) 缺失")
            }
        }
    }
}
