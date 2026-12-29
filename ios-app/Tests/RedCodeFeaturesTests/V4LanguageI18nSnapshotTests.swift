import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures

/// 界面语言扩展（011 FR-030 补充，简体 / 繁體中文）快照，不启动 Simulator：`ImageRenderer` 离屏渲染真实页面部件。
///
/// - 默认输出到临时目录，只校验能渲染与尺寸；
/// - `V4_I18N_SNAPSHOT_DIR=<目录>` 时输出到指定目录：`ios-language-system-<界面语言>.png`（默认「跟随系统」打勾）、
///   `ios-language-<界面语言>.png`（手动选了该语言）、
///   `ios-settings-zh-Hant.png` / `ios-mine-zh-Hant.png`（繁體中文界面）。
@MainActor
final class V4LanguageI18nSnapshotTests: XCTestCase {
    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_I18N_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-i18n", isDirectory: true)
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderLanguageAndTraditionalChineseSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let shots: [(name: String, language: AppLanguage, scene: V4SettingsScene.Scene)] = [
            ("ios-language-system-es", .spanish, .languageSystem),
            ("ios-language-system-zh-Hans", .simplifiedChinese, .languageSystem),
            ("ios-language-system-zh-Hant", .traditionalChinese, .languageSystem),
            ("ios-language-es", .spanish, .language),
            ("ios-language-zh-Hans", .simplifiedChinese, .language),
            ("ios-language-zh-Hant", .traditionalChinese, .language),
            ("ios-settings-zh-Hant", .traditionalChinese, .settings),
            ("ios-mine-zh-Hant", .traditionalChinese, .mine),
        ]
        for shot in shots {
            RedCodeL10n.override = shot.language
            let image = try XCTUnwrap(Self.cgImage(shot.scene, language: shot.language), "\(shot.name) 渲染失败")
            XCTAssertEqual(CGFloat(image.width), V4SettingsSnapshotTests.size.width * V4ChatSnapshotTests.scale)
            let url = directory.appendingPathComponent("\(shot.name).png")
            let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
            CGImageDestinationAddImage(destination, image, nil)
            XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(shot.name) 失败")
        }
    }

    /// 语言选项用原语显示、不随界面语言翻译：西语界面与繁體界面下，9 个语言行（不含随界面翻译的「跟随系统」行）像素一致。
    func testLanguageRowsIdenticalAcrossInterfaceLanguages() throws {
        func rows(_ language: AppLanguage) throws -> V4TestPixels {
            RedCodeL10n.override = language
            // 勾选固定在同一项，只比较界面语言不同带来的差异。
            let view = V4LanguageContent(languages: AppLanguage.selectable, selected: .spanish) { _ in }
                .frame(width: V4SettingsSnapshotTests.size.width, height: V4SettingsSnapshotTests.size.height, alignment: .top)
                .v4Theme(V4Theme(isDark: false))
                .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
                .environment(\.v4StaticRendering, true)
                .environment(\.locale, language.locale)
            let renderer = ImageRenderer(content: view)
            renderer.scale = 1
            renderer.isOpaque = true
            return try V4TestPixels(XCTUnwrap(renderer.cgImage))
        }
        let spanish = try rows(.spanish)
        let traditional = try rows(.traditionalChinese)
        // 分组标题、首行「跟随系统」与脚注随界面语言变化；其下 9 个语言行区域应完全一致。
        let rowsRect = CGRect(x: 0, y: 110, width: 300, height: 360)
        XCTAssertEqual(spanish.differingPixels(from: traditional, in: rowsRect), 0)
    }

    static func cgImage(_ scene: V4SettingsScene.Scene, language: AppLanguage) -> CGImage? {
        let view = V4SettingsScene(scene: scene)
            .v4Theme(V4Theme(isDark: false))
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.locale, language.locale)
        let renderer = ImageRenderer(content: view)
        renderer.scale = V4ChatSnapshotTests.scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}
