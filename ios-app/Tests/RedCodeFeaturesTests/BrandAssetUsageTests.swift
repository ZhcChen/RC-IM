import CoreGraphics
import Foundation
import ImageIO
import SwiftUI
import XCTest
@testable import RedCodeFeatures

/// 品牌 Logo 引用防回归：应用内只能通过 `BrandLogo` / `BrandAssets` 显示品牌 Logo，
/// 换 Logo（或为某个客户单独部署）时只需重新生成资源，不会漏掉散落在页面里的硬编码引用。
/// 换 Logo 流程见 docs/reference/operations/brand-assets.md。
@MainActor
final class BrandAssetUsageTests: XCTestCase {
    /// ios-app 包根目录（本文件位于 ios-app/Tests/RedCodeFeaturesTests/）。
    private static let packageRoot = URL(fileURLWithPath: #filePath)
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

    private static let entryFile = "Sources/RedCodeFeatures/Brand/BrandLogo.swift"

    private func swiftSources(under relative: String) throws -> [URL] {
        let root = Self.packageRoot.appendingPathComponent(relative)
        let enumerator = try XCTUnwrap(FileManager.default.enumerator(at: root, includingPropertiesForKeys: nil))
        return enumerator.compactMap { $0 as? URL }.filter { $0.pathExtension == "swift" }
    }

    /// 品牌图片资源名只允许出现在统一入口；旧 Logo 组件（主色圆 + 纸飞机的 V4LogoMark）不允许再出现。
    func testBrandResourcesOnlyReferencedFromEntry() throws {
        let entry = Self.packageRoot.appendingPathComponent(Self.entryFile).standardizedFileURL.path
        XCTAssertTrue(FileManager.default.fileExists(atPath: entry), "统一入口缺失：\(Self.entryFile)")
        let banned = ["brand_logo", "\"AppIcon\"", "V4LogoMark", "redcode-app-logo"]
        var offenders: [String] = []
        for file in try swiftSources(under: "Sources") + swiftSources(under: "App") {
            guard file.standardizedFileURL.path != entry else { continue }
            let text = try String(contentsOf: file, encoding: .utf8)
            for token in banned where text.contains(token) {
                offenders.append("\(file.lastPathComponent): \(token)")
            }
        }
        XCTAssertEqual(offenders, [], "品牌 Logo 只能经 BrandLogo / BrandAssets 引用")
    }

    /// 包资源里能读到生成的 Logo，且与 AppIcon 同源（同一主源生成，尺寸见 scripts/brand/brand.json）。
    func testLogoResourceIsBundled() throws {
        let url = try XCTUnwrap(BrandAssets.logoURL, "Resources/Brand/brand_logo.png 没有打进 Bundle.module")
        let source = try XCTUnwrap(CGImageSourceCreateWithURL(url as CFURL, nil))
        let image = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertEqual(image.width, image.height)
        XCTAssertGreaterThanOrEqual(image.width, 360, "Logo 最大显示 120pt@3x，位图不能小于 360px")
        let appIcon = Self.packageRoot.appendingPathComponent("App/Assets.xcassets/AppIcon.appiconset/icon-1024.png")
        XCTAssertTrue(FileManager.default.fileExists(atPath: appIcon.path))
    }

    /// 离屏渲染（与快照测试同一条路径）能画出 Logo：圆角外透明，中心上方是主题青色底。
    func testBrandLogoRendersOffscreen() throws {
        let renderer = ImageRenderer(content: BrandLogo(size: 96))
        renderer.scale = 1
        let pixels = try V4TestPixels(XCTUnwrap(renderer.cgImage))
        XCTAssertEqual(pixels.width, 96)
        XCTAssertLessThan(pixels.rgba(x: 0, y: 0).a, 0.05, "左上角应被圆角裁掉")
        let top = pixels.rgba(x: 48, y: 6)
        XCTAssertGreaterThan(top.a, 0.95)
        XCTAssertGreaterThan(top.g, top.r + 0.4, "Logo 底色应为青色（应用图标同款）")
    }
}
