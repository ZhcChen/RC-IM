import SwiftUI
#if os(iOS)
import UIKit
#endif

// 021 T017：iPadOS 26 起 App 可以窗口化，窗口未铺满时左上角有系统窗口控件（关闭 / 最小化 / 缩放）。
// 外壳顶栏是自绘的（隐藏了系统导航栏），系统不会替它避让，控件会压在顶栏左侧按钮上。
// 做法：读取 UIKit 的“按窗口角纵向避让”安全区（`safeArea(cornerAdaptation: .vertical)`），
// 比普通安全区多出来的高度作为顶部留白，整窗（左右两栏）一起下移，两栏顶栏保持对齐。
// 窗口铺满、iPhone、iOS 26 以下或 macOS 时多出的高度为 0，界面不变。

public extension View {
    /// 窗口控件存在时整窗下移让出顶部（见文件头说明）。
    func v4AvoidsWindowControls() -> some View {
        modifier(V4WindowControlsAvoidance())
    }
}

private struct V4WindowControlsAvoidance: ViewModifier {
    @State private var extraTop: CGFloat = 0
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        #if os(iOS)
        // 用 padding 而不是 safeAreaInset：导航栈推入的页面按 UIKit 窗口安全区排版，不认 SwiftUI 追加的安全区。
        content
            .padding(.top, extraTop)
            .background(alignment: .top) {
                theme.colors.bg.frame(height: extraTop).ignoresSafeArea(edges: .top).accessibilityHidden(true)
            }
            .background(V4WindowControlsProbe(extraTop: $extraTop).allowsHitTesting(false))
        #else
        content
        #endif
    }
}

#if os(iOS)
/// 量出窗口控件需要的额外顶部高度。挂在外壳背景上，量的是整窗区域。
private struct V4WindowControlsProbe: UIViewRepresentable {
    @Binding var extraTop: CGFloat

    func makeUIView(context: Context) -> ProbeView {
        let view = ProbeView()
        view.isUserInteractionEnabled = false
        view.onChange = { value in
            if abs(value - extraTop) > 0.5 { extraTop = value }
        }
        return view
    }

    func updateUIView(_ uiView: ProbeView, context: Context) {}

    final class ProbeView: UIView {
        var onChange: ((CGFloat) -> Void)?
        private var reported: CGFloat = -1

        override func layoutSubviews() {
            super.layoutSubviews()
            measure()
        }

        override func safeAreaInsetsDidChange() {
            super.safeAreaInsetsDidChange()
            measure()
        }

        static func extraTop(adapted: CGFloat, plain: CGFloat) -> CGFloat {
            max(0, (adapted - plain).rounded(.up))
        }

        private func measure() {
            var value: CGFloat = 0
            if #available(iOS 26.0, *) {
                let adapted = edgeInsets(for: .safeArea(cornerAdaptation: .vertical)).top
                // 探针挂在 padding 外层，量的始终是整窗区域，不受自身让位影响。
                value = Self.extraTop(adapted: adapted, plain: safeAreaInsets.top)
            }
            guard abs(value - reported) > 0.5 else { return }
            reported = value
            let callback = onChange
            DispatchQueue.main.async { callback?(value) }
        }
    }
}
#endif
