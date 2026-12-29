import CoreGraphics
import Foundation
import SwiftUI

/// 图标线宽。
///
/// 原型 `.icon` 的线宽是屏幕固定 1.7pt（`vector-effect: non-scaling-stroke`），而导出的矢量资产
/// （viewBox 24、stroke-width 1.7）线宽随显示尺寸缩放：16pt 时只有 1.13pt、40pt 时 2.83pt。
/// 资产目录里的矢量图无法在运行时改线宽，所以 `V4Icon` 不直接画资产图，而是用同一份资产 SVG 生成的路径表
/// （`V4IconPaths`，`scripts/gen-v4-icon-paths.py`，单测校验与资产逐字一致）按目标尺寸缩放几何、
/// 以屏幕 1.7pt 描边——任何尺寸都与原型一致，不需要近似补偿。
public enum V4IconMetrics {
    /// 原型屏幕线宽（pt）。
    public static let targetStroke: CGFloat = V4Tokens.Icon.strokeWidth
    /// 资产设计尺寸（viewBox）。
    public static let designSize: CGFloat = V4Tokens.Icon.md

    /// 直接显示资产图时，给定尺寸下的实际线宽（pt）。
    public static func renderedStroke(size: CGFloat) -> CGFloat {
        targetStroke * size / designSize
    }

    /// 资产要达到原型线宽时在 viewBox 内需要的线宽（T019：20pt → 2.04）。
    public static func requiredAssetStroke(size: CGFloat) -> CGFloat {
        targetStroke * designSize / size
    }

    /// 直接显示资产图相对原型的线宽误差（比例，0 = 一致；16pt −33%、20pt −17%、40pt +67%）。
    public static func assetStrokeError(size: CGFloat) -> CGFloat {
        renderedStroke(size: size) / targetStroke - 1
    }

    /// `V4Icon` 实际描边宽度（pt）：补偿开启时恒为 1.7，关闭时同资产图（仅用于对照）。
    public static func strokeWidth(size: CGFloat, compensated: Bool = true) -> CGFloat {
        compensated ? targetStroke : renderedStroke(size: size)
    }
}

/// 图标尺寸档（tokens.css：xs 16 行内标记 · sm 20 搜索框/菜单/设置行 · md 24 工具栏/Tab/输入栏）。
public enum V4IconSize: Sendable, Equatable {
    case xs, sm, md
    case custom(CGFloat)

    public var points: CGFloat {
        switch self {
        case .xs: V4Tokens.Icon.xs
        case .sm: V4Tokens.Icon.sm
        case .md: V4Tokens.Icon.md
        case let .custom(value): value
        }
    }
}

/// 资产图来源：路径表里没有的名称回退到 App 资产目录 `V4Icons/<name>`（template 渲染，线宽随尺寸缩放）。
public struct V4IconProvider: Sendable {
    public let image: @Sendable (String) -> Image?

    public init(image: @escaping @Sendable (String) -> Image?) {
        self.image = image
    }

    public static let assetCatalog = V4IconProvider { name in
        Image("V4Icons/\(name)", bundle: .main)
    }
}

private struct V4IconProviderKey: EnvironmentKey {
    static let defaultValue = V4IconProvider.assetCatalog
}

private struct V4IconCompensationKey: EnvironmentKey {
    static let defaultValue = true
}

public extension EnvironmentValues {
    var v4IconProvider: V4IconProvider {
        get { self[V4IconProviderKey.self] }
        set { self[V4IconProviderKey.self] = newValue }
    }

    /// 是否按屏幕 1.7pt 描边（默认开；仅对照测试关闭，模拟直接显示资产图的线宽）。
    var v4IconStrokeCompensation: Bool {
        get { self[V4IconCompensationKey.self] }
        set { self[V4IconCompensationKey.self] = newValue }
    }
}

/// 解析后的图标几何（viewBox 24），进程内缓存。
final class V4IconGeometryCache: @unchecked Sendable {
    struct Part {
        let path: Path
        let filled: Bool
    }

    static let shared = V4IconGeometryCache()

    private let lock = NSLock()
    private var parsed: [String: [Part]] = [:]

    func parts(for name: String) -> [Part]? {
        lock.lock()
        defer { lock.unlock() }
        if let hit = parsed[name] { return hit }
        guard let elements = V4IconPaths.all[name] else { return nil }
        var parts: [Part] = []
        for element in elements {
            guard let cgPath = V4SVGPath.parse(element.d) else { return nil }
            parts.append(Part(path: Path(cgPath), filled: element.filled))
        }
        parsed[name] = parts
        return parts
    }
}

/// v4 线性图标：名称同 `ui-v4/export/icons`（snake_case）；颜色取前景色，任何尺寸线宽都是屏幕 1.7pt、
/// 圆头圆角（同原型 `.icon`）；`filled` 部件同时填充与描边。
public struct V4Icon: View {
    public let name: String
    public let size: CGFloat

    @Environment(\.v4IconProvider) private var provider
    @Environment(\.v4IconStrokeCompensation) private var compensates

    public init(_ name: String, size: V4IconSize = .md) {
        self.name = name
        self.size = size.points
    }

    public init(_ name: String, points: CGFloat) {
        self.name = name
        self.size = points
    }

    public var body: some View {
        Group {
            if let parts = V4IconGeometryCache.shared.parts(for: name) {
                let style = StrokeStyle(
                    lineWidth: V4IconMetrics.strokeWidth(size: size, compensated: compensates),
                    lineCap: .round,
                    lineJoin: .round
                )
                ZStack {
                    ForEach(parts.indices, id: \.self) { index in
                        let shape = V4IconPartShape(path: parts[index].path)
                        if parts[index].filled {
                            shape.fill()
                            shape.stroke(style: style)
                        } else {
                            shape.stroke(style: style)
                        }
                    }
                }
            } else {
                (provider.image(name) ?? Image(systemName: "questionmark.square.dashed"))
                    .renderingMode(.template)
                    .resizable()
                    .interpolation(.high)
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// viewBox 24 的路径按目标矩形等比缩放（描边宽度不随之缩放）。
struct V4IconPartShape: Shape {
    let path: Path

    func path(in rect: CGRect) -> Path {
        let scale = min(rect.width, rect.height) / V4IconMetrics.designSize
        let transform = CGAffineTransform(translationX: rect.minX, y: rect.minY).scaledBy(x: scale, y: scale)
        return path.applying(transform)
    }
}
