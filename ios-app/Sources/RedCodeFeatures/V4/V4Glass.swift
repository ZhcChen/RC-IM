import SwiftUI

/// Liquid Glass 自绘材质（FR-011，三端一致，不用 iOS 26 `glassEffect`）。对应原型 `.glass`：
/// ```
/// background: color-mix(--bg 80%) + backdrop-filter: blur(24px) saturate(180%)
/// border: 1px rgba(255,255,255,.55)        深色 .1
/// box-shadow: 0 10px 30px rgba(0,0,0,.12)  深色 .5
///             inset 0 1px 0 rgba(255,255,255,.7)  深色 .08
/// ```
/// iOS 实现：系统材质（`.ultraThinMaterial` / `.thinMaterial`，iOS 15）负责背景模糊与饱和度，
/// 其上叠半透明底色（--bg）与可选的半透明主色叠层，再加 1pt 描边、顶部高光与投影。
public struct V4GlassStyle: Sendable, Equatable {
    public enum Material: Sendable, Equatable {
        case ultraThin
        case thin
    }

    public var material: Material
    /// 半透明底色不透明度（相对 `V4Surfaces.glassFill`，1 = 原型 80%/78%）。
    public var fillStrength: Double
    /// 主色叠层不透明度（0 = 不叠）。
    public var accentTint: Double
    public var shadow: Bool

    public init(material: Material = .ultraThin, fillStrength: Double = 1, accentTint: Double = 0, shadow: Bool = true) {
        self.material = material
        self.fillStrength = fillStrength
        self.accentTint = accentTint
        self.shadow = shadow
    }

    /// 底栏、分组胶囊、悬浮按钮（原型 `.glass`）。
    public static let bar = V4GlassStyle()
    /// 底部菜单 / 弹窗面板：原型同样用 `.glass`（含投影）；保留独立入口便于以后单独调整。
    public static let panel = V4GlassStyle()
    /// 轻提示。
    public static let toast = V4GlassStyle()
}

public struct V4GlassBackground<S: InsettableShape>: View {
    let shape: S
    let style: V4GlassStyle

    @Environment(\.v4Theme) private var theme

    public init(_ shape: S, style: V4GlassStyle = .bar) {
        self.shape = shape
        self.style = style
    }

    public var body: some View {
        let surfaces = theme.surfaces
        ZStack {
            if style.shadow {
                // 投影只画在形状外（同 CSS box-shadow），不压暗半透明玻璃本身，也不把材质放进合成组。
                shape
                    .fill(Color.black)
                    .shadow(color: surfaces.glassShadow, radius: 15, x: 0, y: 10)
                    .mask(
                        Rectangle()
                            .padding(-60)
                            .overlay(shape.fill(Color.black).blendMode(.destinationOut))
                            .compositingGroup()
                    )
            }
            switch style.material {
            case .ultraThin: shape.fill(.ultraThinMaterial)
            case .thin: shape.fill(.thinMaterial)
            }
            shape.fill(surfaces.glassFill.opacity(style.fillStrength))
            if style.accentTint > 0 {
                shape.fill(theme.accent.accent.opacity(style.accentTint))
            }
            shape.strokeBorder(surfaces.glassBorder, lineWidth: 1)
            // 顶部 1pt 内高光：沿形状描边，只保留上缘（渐隐到 1/4 高度）。
            shape
                .inset(by: 1)
                .strokeBorder(
                    LinearGradient(
                        colors: [surfaces.glassHighlight, surfaces.glassHighlight.opacity(0)],
                        startPoint: .top,
                        endPoint: UnitPoint(x: 0.5, y: 0.25)
                    ),
                    lineWidth: 1
                )
        }
        .allowsHitTesting(false)
    }
}

public extension View {
    /// 给视图加 v4 玻璃背景（形状默认胶囊）。
    func v4Glass<S: InsettableShape>(_ shape: S, style: V4GlassStyle = .bar) -> some View {
        background(V4GlassBackground(shape, style: style))
    }

    func v4Glass(style: V4GlassStyle = .bar) -> some View {
        background(V4GlassBackground(Capsule(), style: style))
    }
}
