import Foundation
import SwiftUI
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 品牌资源的唯一入口。应用内凡是显示品牌 Logo 的地方都只用 `BrandLogo`，不直接按文件名取图
/// （`BrandAssetUsageTests` 扫描源码拦截）。
///
/// 图片 `Resources/Brand/brand_logo.png` 由 `scripts/brand/generate-brand-assets.swift` 从主源
/// `scripts/brand/master/` 生成，作为 Swift 包资源随 `Bundle.module` 分发：App 运行与 `swift test`
/// 的 ImageRenderer 快照读的是同一份文件。换 Logo 见 `docs/reference/operations/brand-assets.md`。
public enum BrandAssets {
    /// 包资源文件名（不含扩展名）。
    static let logoResourceName = "brand_logo"

    /// 应用内 Logo 圆角占边长比例（同 iOS 图标遮罩 0.2237；Android / 桌面端取同一值）。
    public static let cornerRatio: CGFloat = 0.2237

    /// 包资源里的 Logo 文件地址；缺失说明资源没打进包（Package.swift 的 resources 漏登记）。
    static var logoURL: URL? {
        Bundle.module.url(forResource: logoResourceName, withExtension: "png")
    }

    @MainActor static let logoImage: Image? = {
        guard let url = logoURL else { return nil }
        #if canImport(UIKit)
        return UIImage(contentsOfFile: url.path).map { Image(uiImage: $0) }
        #elseif canImport(AppKit)
        return NSImage(contentsOf: url).map { Image(nsImage: $0) }
        #else
        return nil
        #endif
    }()
}

/// 应用内品牌 Logo：与应用图标同一图形，按 `BrandAssets.cornerRatio` 裁连续圆角。
/// 登录 / 注册 / 启动过渡 / 关于 / 二维码中心等所有位置都用它。
public struct BrandLogo: View {
    var size: CGFloat

    public init(size: CGFloat) {
        self.size = size
    }

    public var body: some View {
        Group {
            if let image = BrandAssets.logoImage {
                image
                    .resizable()
                    .interpolation(.high)
                    .antialiased(true)
            } else {
                Color.clear
            }
        }
        .frame(width: size, height: size)
        .clipShape(BrandLogoShape(size: size))
        .accessibilityHidden(true)
    }
}

/// 与 `BrandLogo` 同形的圆角形状（例如二维码中心 Logo 外圈的白色底板）。
public struct BrandLogoShape: Shape {
    var size: CGFloat

    public init(size: CGFloat) {
        self.size = size
    }

    public func path(in rect: CGRect) -> Path {
        RoundedRectangle(cornerRadius: size * BrandAssets.cornerRatio, style: .continuous).path(in: rect)
    }
}
