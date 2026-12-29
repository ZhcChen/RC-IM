import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures

/// v4 组件快照（不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把画廊场景渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确；
/// - `V4_SNAPSHOT_DIR=<目录>` 时输出到指定目录，供与原型截图并排对照
///   （见 docs/reviews/assets/2026-11-20-v4-ios-components/capture-prototype.mjs）。
///
/// 图标由 `V4IconPaths` 路径表绘制（与 iOS 设备同一实现）；宿主测试没有 App 资产目录，资产回退被关掉，
/// 缺图标会显示占位而被对照发现。
@MainActor
final class V4ComponentSnapshotTests: XCTestCase {
    struct Variant {
        let name: String
        let theme: V4Theme
        var iconCompensation = true
    }

    static let scale: CGFloat = 2

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-components", isDirectory: true)
    }

    nonisolated static var iconDirectory: URL {
        URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent() // RedCodeFeaturesTests
            .deletingLastPathComponent() // Tests
            .deletingLastPathComponent() // ios-app
            .appendingPathComponent("App/Assets.xcassets/V4Icons", isDirectory: true)
    }

    /// 路径表与资产 SVG 逐项一致（防止重新导出图标后忘记运行 gen-v4-icon-paths.py）。
    func testIconPathTableMatchesAssetCatalog() throws {
        let names = try FileManager.default.contentsOfDirectory(atPath: Self.iconDirectory.path)
            .filter { $0.hasSuffix(".imageset") }
            .map { String($0.dropLast(".imageset".count)) }
        XCTAssertEqual(Set(names), Set(V4IconPaths.all.keys), "资产与路径表的图标名不一致")
        let pathPattern = try NSRegularExpression(pattern: #"<path\s+([^>]*?)/?>"#)
        let attrPattern = try NSRegularExpression(pattern: #"([A-Za-z-]+)="([^"]*)""#)
        for name in names {
            let svg = try String(contentsOf: Self.iconDirectory.appendingPathComponent("\(name).imageset/\(name).svg"), encoding: .utf8)
            let range = NSRange(svg.startIndex..., in: svg)
            let elements: [V4IconPaths.Element] = pathPattern.matches(in: svg, range: range).map { match in
                let body = String(svg[Range(match.range(at: 1), in: svg)!])
                var attrs: [String: String] = [:]
                for attr in attrPattern.matches(in: body, range: NSRange(body.startIndex..., in: body)) {
                    attrs[String(body[Range(attr.range(at: 1), in: body)!])] = String(body[Range(attr.range(at: 2), in: body)!])
                }
                let fill = attrs["fill"] ?? "none"
                return V4IconPaths.Element(d: attrs["d"] ?? "", filled: fill != "none" && !fill.isEmpty)
            }
            XCTAssertEqual(elements, V4IconPaths.all[name], "\(name) 与资产不一致，请运行 python3 ios-app/scripts/gen-v4-icon-paths.py")
        }
    }

    static let noAssetFallback = V4IconProvider { _ in nil }

    func testRenderGallerySnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)

        var rendered: [String] = []
        let base: [Variant] = [
            Variant(name: "light", theme: V4Theme(isDark: false)),
            Variant(name: "dark", theme: V4Theme(isDark: true)),
        ]
        for scene in V4GalleryScene.allCases {
            for variant in base {
                rendered.append(try render(scene, variant: variant, into: directory))
            }
        }
        // 主色与字号档：设置页 + 分段 + 底栏覆盖开关、复选、角标、选中态。
        let extras: [(V4GalleryScene, Variant)] = [
            (.settings, Variant(name: "light-violet", theme: V4Theme(isDark: false, accentID: "violet"))),
            (.settings, Variant(name: "dark-orange", theme: V4Theme(isDark: true, accentID: "orange"))),
            (.bottomBar, Variant(name: "light-green", theme: V4Theme(isDark: false, accentID: "green"))),
            (.bottomBar, Variant(name: "dark-rose", theme: V4Theme(isDark: true, accentID: "rose"))),
            (.settings, Variant(name: "light-font-small", theme: V4Theme(isDark: false, fontScale: .small))),
            (.settings, Variant(name: "light-font-extraLarge", theme: V4Theme(isDark: false, fontScale: .extraLarge))),
            // 关闭线宽补偿，用于量化补偿前后与原型的差异。
            (.icons, Variant(name: "light-nocomp", theme: V4Theme(isDark: false), iconCompensation: false)),
        ]
        for (scene, variant) in extras {
            rendered.append(try render(scene, variant: variant, into: directory))
        }
        XCTAssertEqual(rendered.count, V4GalleryScene.allCases.count * 2 + extras.count)
    }

    func testFontScaleChangesRenderedHeight() throws {
        let small = try XCTUnwrap(cgImage(.settings, theme: V4Theme(fontScale: .small)))
        let large = try XCTUnwrap(cgImage(.settings, theme: V4Theme(fontScale: .extraLarge)))
        XCTAssertGreaterThan(large.height, small.height, "字号档放大后行高增加")
        XCTAssertEqual(large.width, small.width)
    }

    // MARK: - 渲染

    private func cgImage(_ scene: V4GalleryScene, theme: V4Theme, iconCompensation: Bool = true) -> CGImage? {
        let view = V4GallerySceneView(scene)
            .v4Theme(theme)
            .environment(\.v4IconProvider, Self.noAssetFallback)
            .environment(\.v4IconStrokeCompensation, iconCompensation)
            .environment(\.v4StaticRendering, true)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = Self.scale
        renderer.isOpaque = true
        return renderer.cgImage
    }

    private func render(_ scene: V4GalleryScene, variant: Variant, into directory: URL) throws -> String {
        let image = try XCTUnwrap(cgImage(scene, theme: variant.theme, iconCompensation: variant.iconCompensation), "\(scene.rawValue) 渲染失败")
        XCTAssertEqual(CGFloat(image.width), V4GalleryScene.width * Self.scale, "\(scene.rawValue) 宽度")
        XCTAssertGreaterThan(image.height, 40)
        let name = "ios-\(scene.rawValue)-\(variant.name).png"
        let url = directory.appendingPathComponent(name)
        let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(destination, image, nil)
        XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
        return name
    }
}
